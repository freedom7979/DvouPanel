#include "Search.h"
#include "DialogAppearance.h"
#include "DialogDpi.h"
#include "DialogIcon.h"
#include "Localize.h"
#include "FileActions.h"
#include "Viewer.h"

#include <commctrl.h>
#include <shlwapi.h>
#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <string_view>
#include <thread>
#include <vector>

namespace {
constexpr int queryId = 530, listId = 531, previewId = 532, editId = 533, modeId = 534, rootId = 535;
constexpr int goToId = 536, extensionId = 537;
constexpr UINT_PTR pollTimer = 1;

struct FindHandle {
    HANDLE value;
    ~FindHandle() { if (value != INVALID_HANDLE_VALUE) FindClose(value); }
};

struct Result {
    std::wstring name;
    std::wstring folder;
    FILETIME modified;
    bool directory;
};

struct SearchRun {
    std::atomic<bool> stop{false};
    std::mutex mutex;
    std::vector<Result> found;
    size_t visited = 0;
    size_t skipped = 0;
    bool done = false;
    bool failed = false;
};

std::wstring Join(const std::wstring& directory, std::wstring_view part) {
    return directory + (!directory.empty() && directory.back() == L'\\' ? L"" : L"\\") +
           std::wstring(part);
}

std::wstring ExtendedPath(const std::wstring& path) {
    if (path.rfind(L"\\\\?\\", 0) == 0) return path;
    if (path.rfind(L"\\\\", 0) == 0) return L"\\\\?\\UNC\\" + path.substr(2);
    return L"\\\\?\\" + path;
}

bool Contains(std::wstring_view text, std::wstring_view needle) {
    return !text.empty() && FindStringOrdinal(FIND_FROMSTART, text.data(),
        static_cast<int>(text.size()), needle.data(), static_cast<int>(needle.size()), TRUE) >= 0;
}

std::wstring_view Extension(std::wstring_view name) {
    const auto dot = name.find_last_of(L'.');
    return dot == name.npos ? std::wstring_view{} : name.substr(dot + 1);
}

std::vector<std::wstring> ParseExtensions(std::wstring_view text) {
    std::vector<std::wstring> extensions;
    while (!text.empty()) {
        const auto separator = text.find(L';');
        auto entry = text.substr(0, separator);
        text.remove_prefix(std::min(text.size(), entry.size() + 1));
        const auto first = entry.find_first_not_of(L" \t");
        if (first == entry.npos) continue;
        entry = entry.substr(first, entry.find_last_not_of(L" \t") - first + 1);
        if (entry.rfind(L"*.", 0) == 0) entry.remove_prefix(2);
        else if (entry.front() == L'.') entry.remove_prefix(1);
        if (!entry.empty()) extensions.emplace_back(entry);
    }
    return extensions;
}

bool MatchesExtension(std::wstring_view name, const std::vector<std::wstring>& extensions) {
    const auto extension = Extension(name);
    return !extension.empty() && std::any_of(extensions.begin(), extensions.end(), [&](const auto& wanted) {
        return CompareStringOrdinal(extension.data(), static_cast<int>(extension.size()),
            wanted.c_str(), static_cast<int>(wanted.size()), TRUE) == CSTR_EQUAL;
    });
}

void FormatModified(const FILETIME& modified, PWSTR text, int capacity) {
    if (!text || capacity <= 0) return;
    *text = L'\0';
    if (!modified.dwLowDateTime && !modified.dwHighDateTime) return;
    SYSTEMTIME utc{}, local{};
    if (!FileTimeToSystemTime(&modified, &utc) ||
        !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local)) return;
    const int length = GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &local, nullptr,
                                      text, capacity, nullptr);
    if (!length) *text = L'\0';
    if (!length || length >= capacity) return;
    text[length - 1] = L' ';
    if (!GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &local, nullptr,
                         text + length, capacity - length)) text[length - 1] = L'\0';
}

void Scan(const std::shared_ptr<SearchRun>& run, const std::wstring& root,
          const std::wstring& needle, const std::vector<std::wstring>& extensions, bool searchContents) {
    std::vector<Result> found;
    size_t visited = 0, skipped = 0;
    const bool wildcard = !searchContents && needle.find_first_of(L"*?") != needle.npos;
    ULONGLONG updated = GetTickCount64();
    const auto publish = [&](bool done, bool failed) {
        std::lock_guard lock(run->mutex);
        for (auto& result : found) run->found.push_back(std::move(result));
        found.clear();
        run->visited = visited;
        run->skipped = skipped;
        run->done = done;
        run->failed = failed;
    };
    try {
        std::vector<std::wstring> pending{L""};
        const auto searchRoot = ExtendedPath(root);
        while (!pending.empty() && !run->stop.load()) {
            std::wstring relative = std::move(pending.back());
            pending.pop_back();
            const auto directory = relative.empty() ? searchRoot : Join(searchRoot, relative);
            WIN32_FIND_DATAW item{};
            const auto pattern = Join(directory, L"*");
            FindHandle handle{FindFirstFileExW(pattern.c_str(), FindExInfoBasic,
                &item, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH)};
            if (handle.value == INVALID_HANDLE_VALUE &&
                (GetLastError() == ERROR_INVALID_PARAMETER || GetLastError() == ERROR_NOT_SUPPORTED))
                handle.value = FindFirstFileExW(pattern.c_str(), FindExInfoBasic,
                    &item, FindExSearchNameMatch, nullptr, 0);
            if (handle.value == INVALID_HANDLE_VALUE) {
                if (GetLastError() != ERROR_FILE_NOT_FOUND) {
                    ++skipped;
                    if (relative.empty()) {
                        publish(true, true);
                        return;
                    }
                }
                continue;
            }
            do {
                if (run->stop.load()) break;
                const std::wstring_view name(item.cFileName);
                if (name == L"." || name == L"..") continue;
                const bool isDirectory = (item.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                const bool reparsePoint = (item.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
                if (isDirectory && !reparsePoint)
                    pending.push_back(relative.empty() ? std::wstring(name) : Join(relative, name));
                if (reparsePoint && (isDirectory || searchContents)) ++skipped;
                ++visited;
                bool match = false;
                if (extensions.empty() || (!isDirectory && MatchesExtension(name, extensions))) {
                    if (wildcard) match = PathMatchSpecW(item.cFileName, needle.c_str()) != FALSE;
                    else if (!searchContents) match = needle.empty() || Contains(name, needle);
                    else if (!isDirectory && !reparsePoint) {
                        std::wstring text;
                        if (SUCCEEDED(LoadViewerText(Join(directory, name), text))) match = Contains(text, needle);
                        else ++skipped;
                    }
                }
                if (match) found.push_back({std::wstring(name), relative, item.ftLastWriteTime, isDirectory});
                if (found.size() >= 128 || GetTickCount64() - updated >= 200) {
                    publish(false, false);
                    updated = GetTickCount64();
                }
            } while (FindNextFileW(handle.value, &item));
            if (!run->stop.load() && GetLastError() != ERROR_NO_MORE_FILES) ++skipped;
        }
        publish(true, false);
    } catch (...) {
        std::lock_guard lock(run->mutex);
        run->visited = visited;
        run->skipped = skipped;
        run->done = true;
        run->failed = true;
    }
}

std::wstring ReadText(HWND edit) {
    std::wstring text(GetWindowTextLengthW(edit) + 1, L'\0');
    const auto length = GetWindowTextW(edit, text.data(), static_cast<int>(text.size()));
    text.resize(length);
    return text;
}

bool ResolveDirectory(std::wstring text, std::wstring& directory) {
    const auto first = text.find_first_not_of(L" \t");
    if (first == text.npos) return false;
    text = text.substr(first, text.find_last_not_of(L" \t") - first + 1);
    if (text.size() >= 2 && text.front() == L'"' && text.back() == L'"')
        text = text.substr(1, text.size() - 2);
    std::replace(text.begin(), text.end(), L'/', L'\\');
    std::wstring_view path(text);
    if (path.rfind(L"\\\\?\\", 0) == 0) {
        path.remove_prefix(4);
        if (path.rfind(L"UNC\\", 0) == 0) {
            text = L"\\\\" + text.substr(8);
            path = text;
        }
    }
    const bool drive = path.size() >= 3 && path[1] == L':' && path[2] == L'\\';
    const bool network = path.rfind(L"\\\\", 0) == 0 && path.rfind(L"\\\\.\\", 0) != 0;
    if (!drive && !network) return false;
    const auto length = GetFullPathNameW(text.c_str(), 0, nullptr, nullptr);
    if (!length || length > 32767) return false;
    std::wstring absolute(length, L'\0');
    const auto written = GetFullPathNameW(text.c_str(), length, absolute.data(), nullptr);
    if (!written || written >= length) return false;
    absolute.resize(written);
    directory = std::move(absolute);
    return true;
}

struct alignas(DWORD) DialogTemplate {
    DLGTEMPLATE header{};
    WORD noMenu = 0;
    WORD defaultClass = 0;
    WORD emptyTitle = 0;
};

class SearchDialog;
std::shared_ptr<SearchDialog> openSearch;

class SearchDialog {
public:
    SearchDialog(HWND owner, std::wstring directory, std::wstring editor, SearchItemCallback goTo)
        : owner_(owner), directory_(std::move(directory)), editor_(std::move(editor)), goToItem_(goTo) {}

    ~SearchDialog() {
        if (run_) run_->stop.store(true);
        DeleteObject(font_);
    }

    bool Open() {
        DialogTemplate layout;
        layout.header.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME |
                              WS_MAXIMIZEBOX | WS_MINIMIZEBOX;
        layout.header.cx = 360;
        layout.header.cy = 235;
        CreateDialogIndirectParamW(GetModuleHandleW(nullptr), &layout.header, nullptr,
                                   Procedure, reinterpret_cast<LPARAM>(this));
        if (!dialog_) return false;
        Present();
        SetFocus(query_);
        return true;
    }

    void Present() const {
        ShowWindow(dialog_, IsIconic(dialog_) ? SW_RESTORE : SW_SHOW);
        SetForegroundWindow(dialog_);
    }

    void UpdateEditor(const std::wstring& editor) { editor_ = editor; }

    bool Translate(MSG& message) const {
        return dialog_ && (message.hwnd == dialog_ || IsChild(dialog_, message.hwnd)) &&
               IsDialogMessageW(dialog_, &message);
    }

    void Close() {
        if (run_) run_->stop.store(true);
        if (dialog_) DestroyWindow(dialog_);
    }

    static INT_PTR CALLBACK Procedure(HWND dialog, UINT msg, WPARAM w, LPARAM l) {
        // A nested F3 dialog can outlive a close of the main window.
        const auto lifetime = openSearch;
        auto* self = reinterpret_cast<SearchDialog*>(GetWindowLongPtrW(dialog, DWLP_USER));
        if (msg == WM_INITDIALOG) {
            self = reinterpret_cast<SearchDialog*>(l);
            SetWindowLongPtrW(dialog, DWLP_USER, reinterpret_cast<LONG_PTR>(self));
            if (!self->Init(dialog)) self->Close();
            return FALSE;
        }
        if (self && msg == WM_NCDESTROY) {
            SetWindowLongPtrW(dialog, DWLP_USER, 0);
            self->dialog_ = nullptr;
            if (self->run_) self->run_->stop.store(true);
            if (openSearch.get() == self) openSearch.reset();
            return FALSE;
        }
        return self ? self->Handle(msg, w, l) : FALSE;
    }

private:
    HWND owner_;
    std::wstring directory_, editor_;
    SearchItemCallback goToItem_;
    HWND dialog_ = nullptr, rootLabel_ = nullptr, root_ = nullptr, mode_ = nullptr;
    HWND query_ = nullptr, extensionLabel_ = nullptr, extension_ = nullptr;
    HWND list_ = nullptr, status_ = nullptr, start_ = nullptr;
    HWND preview_ = nullptr, edit_ = nullptr, goTo_ = nullptr, close_ = nullptr;
    HFONT font_ = nullptr;
    DialogIcon icon_;
    UINT dpi_ = 96;
    std::wstring currentNeedle_;
    std::wstring currentDirectory_;
    bool currentContents_ = false;
    std::shared_ptr<SearchRun> run_;
    std::vector<Result> results_;

    int Px(int units) const { return MulDiv(units, dpi_, 96); }

    HWND Control(PCWSTR cls, PCWSTR title, DWORD style, int id, DWORD ex = 0) const {
        return CreateWindowExW(ex, cls, title, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0,
            dialog_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
            GetModuleHandleW(nullptr), nullptr);
    }

    void SetFont() {
        const auto font = DialogDpi::PointFont(dpi_, 10, L"Segoe UI");
        if (!font) return;
        for (HWND control : {rootLabel_, root_, mode_, query_, extensionLabel_, extension_,
                             list_, status_, start_, preview_, edit_, goTo_, close_})
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        SendMessageW(mode_, CB_SETITEMHEIGHT, 0, Px(22));
        SendMessageW(mode_, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), Px(21));
        DeleteObject(font_);
        font_ = font;
    }

    bool Init(HWND dialog) {
        dialog_ = dialog;
        SetDialogDpiChangeBehavior(dialog, DDC_DISABLE_ALL, DDC_DISABLE_ALL);
        DialogDpi::CenterOnOwner(dialog, owner_, 800, 540);
        dpi_ = GetDpiForWindow(dialog);
        icon_.Apply(dialog, dpi_);
        SetWindowTextW(dialog, L10n(L"Find files"));
        rootLabel_ = Control(WC_STATICW, L10n(L"Folder"), SS_CENTERIMAGE | SS_NOPREFIX, 0);
        root_ = Control(WC_EDITW, directory_.c_str(), WS_TABSTOP | ES_AUTOHSCROLL, rootId, WS_EX_CLIENTEDGE);
        mode_ = Control(WC_COMBOBOXW, L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, modeId);
        query_ = Control(WC_EDITW, L"", WS_TABSTOP | ES_AUTOHSCROLL, queryId, WS_EX_CLIENTEDGE);
        extensionLabel_ = Control(WC_STATICW, L10n(L"Extension"), SS_CENTERIMAGE | SS_NOPREFIX, 0);
        extension_ = Control(WC_EDITW, L"", WS_TABSTOP | ES_AUTOHSCROLL, extensionId, WS_EX_CLIENTEDGE);
        start_ = Control(WC_BUTTONW, L10n(L"Find"), WS_TABSTOP | BS_DEFPUSHBUTTON, IDOK);
        list_ = Control(WC_LISTVIEWW, L"", WS_TABSTOP | LVS_REPORT | LVS_OWNERDATA |
                        LVS_SINGLESEL | LVS_SHOWSELALWAYS, listId, WS_EX_CLIENTEDGE);
        status_ = Control(WC_STATICW, L"", SS_ENDELLIPSIS | SS_CENTERIMAGE | SS_NOPREFIX, 0);
        preview_ = Control(WC_BUTTONW, L10n(L"View (F3)"), WS_TABSTOP | BS_PUSHBUTTON, previewId);
        edit_ = Control(WC_BUTTONW, L10n(L"Edit (F4)"), WS_TABSTOP | BS_PUSHBUTTON, editId);
        goTo_ = Control(WC_BUTTONW, L10n(L"Go to file"), WS_TABSTOP | BS_PUSHBUTTON, goToId);
        close_ = Control(WC_BUTTONW, L10n(L"Close"), WS_TABSTOP | BS_PUSHBUTTON, IDCANCEL);
        if (!rootLabel_ || !root_ || !mode_ || !query_ || !extensionLabel_ || !extension_ || !start_ || !list_ ||
            !status_ || !preview_ || !edit_ || !goTo_ || !close_) return false;
        SetFont();
        SendMessageW(root_, EM_SETLIMITTEXT, 32767, 0);
        SendMessageW(query_, EM_SETLIMITTEXT, 1023, 0);
        SendMessageW(extension_, EM_SETLIMITTEXT, 1023, 0);
        SendMessageW(extension_, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(L"jpg; png"));
        SendMessageW(mode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L10n(L"By name")));
        SendMessageW(mode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L10n(L"File contents")));
        SendMessageW(mode_, CB_SETCURSEL, 0, 0);
        SetQueryCue();
        ListView_SetExtendedListViewStyle(list_, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
        const PCWSTR captions[]{L10n(L"Name"), L10n(L"Folder"), L10n(L"Date modified"), L10n(L"Extension")};
        constexpr int widths[]{220, 180, 155, 90};
        LVCOLUMNW column{};
        column.mask = LVCF_TEXT | LVCF_WIDTH;
        for (size_t i = 0; i < ARRAYSIZE(captions); ++i) {
            column.cx = Px(widths[i]);
            column.pszText = const_cast<PWSTR>(captions[i]);
            ListView_InsertColumn(list_, static_cast<int>(i), &column);
        }
        EnableWindow(preview_, FALSE);
        EnableWindow(edit_, FALSE);
        EnableWindow(goTo_, FALSE);
        SendMessageW(dialog_, DM_SETDEFID, IDOK, 0);
        DialogAppearance::Apply(dialog_);
        Layout();
        return true;
    }

    void SetQueryCue() const {
        const bool contents = SendMessageW(mode_, CB_GETCURSEL, 0, 0) == 1;
        SendMessageW(query_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(
            contents ? L10n(L"Search text") : L10n(L"Name or mask")));
    }

    void Layout() const {
        RECT area{};
        GetClientRect(dialog_, &area);
        const int edge = Px(8), row = Px(27), button = Px(110), modeWidth = Px(160);
        const int footer = area.bottom - edge - row;
        const int width = area.right - edge * 2;
        MoveWindow(rootLabel_, edge, edge, Px(48), row, TRUE);
        MoveWindow(root_, edge + Px(51), edge, width - Px(51), row, TRUE);
        const int queryY = edge + row + Px(4);
        const int queryX = edge * 2 + modeWidth;
        const int extensionWidth = Px(95), extensionLabelWidth = Px(75);
        const int startX = edge + width - button;
        const int extensionX = startX - edge - extensionWidth;
        const int extensionLabelX = extensionX - extensionLabelWidth;
        MoveWindow(mode_, edge, queryY, modeWidth, Px(130), TRUE);
        MoveWindow(query_, queryX, queryY, std::max(1, extensionLabelX - edge - queryX), row, TRUE);
        MoveWindow(extensionLabel_, extensionLabelX, queryY, extensionLabelWidth, row, TRUE);
        MoveWindow(extension_, extensionX, queryY, extensionWidth, row, TRUE);
        MoveWindow(start_, startX, queryY, button, row, TRUE);
        const int listY = queryY + row + edge;
        MoveWindow(list_, edge, listY, width, std::max(1, footer - edge - listY), TRUE);
        RECT listArea{};
        GetClientRect(list_, &listArea);
        const int fixedColumns = ListView_GetColumnWidth(list_, 0) + ListView_GetColumnWidth(list_, 2) +
            ListView_GetColumnWidth(list_, 3);
        ListView_SetColumnWidth(list_, 1, std::max(Px(130), static_cast<int>(listArea.right) - fixedColumns));
        const int closeX = edge + width - button;
        const int editX = closeX - button - edge;
        const int previewX = editX - button - edge;
        const int goToWidth = Px(138);
        const int goToX = previewX - goToWidth - edge;
        MoveWindow(status_, edge, footer, std::max(1, goToX - 2 * edge), row, TRUE);
        MoveWindow(goTo_, goToX, footer, goToWidth, row, TRUE);
        MoveWindow(preview_, previewX, footer, button, row, TRUE);
        MoveWindow(edit_, editX, footer, button, row, TRUE);
        MoveWindow(close_, closeX, footer, button, row, TRUE);
    }

    const Result* Selection() const {
        const auto index = ListView_GetNextItem(list_, -1, LVNI_SELECTED);
        return index >= 0 && static_cast<size_t>(index) < results_.size() ? &results_[index] : nullptr;
    }

    void GoToSelection() {
        const auto* result = Selection();
        if (!result || !goToItem_ || !IsWindow(owner_)) return;
        const auto folder = result->folder.empty() ? currentDirectory_ : Join(currentDirectory_, result->folder);
        goToItem_(owner_, Join(folder, result->name));
    }

    void OpenSelection(bool edit) {
        const auto* result = Selection();
        if (!result || result->directory) return;
        const auto folder = result->folder.empty() ? currentDirectory_ : Join(currentDirectory_, result->folder);
        const HRESULT opened = edit ? EditFilePath(dialog_, Join(folder, result->name), editor_) :
            ShowTextViewer(dialog_, Join(ExtendedPath(folder), result->name), currentContents_ ? currentNeedle_ : L"");
        if (FAILED(opened) && dialog_)
            MessageBoxW(dialog_, edit ? L10n(L"Could not open the selected file in the configured editor.")
                                     : L10n(L"The selected file could not be opened as text."),
                        L10n(L"Search"), MB_OK | MB_ICONWARNING);
    }

    void Start() {
        if (run_) {
            run_->stop.store(true);
            EnableWindow(start_, FALSE);
            SetWindowTextW(status_, L10n(L"Stopping search…"));
            return;
        }
        const auto needle = ReadText(query_);
        auto extensions = ParseExtensions(ReadText(extension_));
        const bool searchContents = SendMessageW(mode_, CB_GETCURSEL, 0, 0) == 1;
        if (needle.empty() && (searchContents || extensions.empty())) {
            SetFocus(query_);
            return;
        }
        if (!ResolveDirectory(ReadText(root_), currentDirectory_)) {
            SetWindowTextW(status_, L10n(L"Enter the full path to a folder."));
            SetFocus(root_);
            return;
        }
        currentNeedle_ = needle;
        currentContents_ = searchContents;
        results_.clear();
        ListView_SetItemCountEx(list_, 0, 0);
        EnableWindow(preview_, FALSE);
        EnableWindow(edit_, FALSE);
        EnableWindow(goTo_, FALSE);
        try {
            run_ = std::make_shared<SearchRun>();
            SetWindowTextW(status_, L10n(L"Searching subfolders…"));
            SetWindowTextW(start_, L10n(L"Stop"));
            EnableWindow(root_, FALSE);
            EnableWindow(mode_, FALSE);
            EnableWindow(query_, FALSE);
            EnableWindow(extension_, FALSE);
            if (!SetTimer(dialog_, pollTimer, 100, nullptr)) {
                run_->done = true;
                run_->failed = true;
                Poll();
                return;
            }
            std::thread(Scan, run_, currentDirectory_, currentNeedle_, std::move(extensions), currentContents_).detach();
        } catch (...) {
            if (run_) {
                run_->done = true;
                run_->failed = true;
                Poll();
            } else {
                SetWindowTextW(status_, L10n(L"Could not start the search."));
            }
        }
    }

    void Poll() {
        if (!run_) return;
        std::vector<Result> found;
        size_t visited, skipped;
        bool done, failed;
        {
            std::lock_guard lock(run_->mutex);
            found.swap(run_->found);
            visited = run_->visited;
            skipped = run_->skipped;
            done = run_->done;
            failed = run_->failed;
        }
        if (!found.empty()) {
            for (auto& result : found) results_.push_back(std::move(result));
            ListView_SetItemCountEx(list_, static_cast<int>(results_.size()), LVSICF_NOSCROLL);
        }
        const bool cancelled = run_->stop.load();
        std::wstring status = done ? (failed ? L10n(L"Search failed. ") : cancelled ? L10n(L"Stopped. ") : L10n(L"Done. ")) :
                                   cancelled ? L10n(L"Stopping… ") : L"";
        status += L10n(L"Found ") + std::to_wstring(results_.size()) + L10n(L" of ") + std::to_wstring(visited);
        if (skipped) status += L10n(L", skipped ") + std::to_wstring(skipped);
        SetWindowTextW(status_, status.c_str());
        if (!done) return;
        KillTimer(dialog_, pollTimer);
        run_.reset();
        SetWindowTextW(start_, L10n(L"Find"));
        EnableWindow(start_, TRUE);
        EnableWindow(root_, TRUE);
        EnableWindow(mode_, TRUE);
        EnableWindow(query_, TRUE);
        EnableWindow(extension_, TRUE);
    }

    INT_PTR Handle(UINT msg, WPARAM w, LPARAM l) {
        if (DialogAppearance::IsColorMessage(msg)) return DialogAppearance::Colors(msg, w, l);
        switch (msg) {
        case AppearanceChanged:
            DialogAppearance::Apply(dialog_);
            return TRUE;
        case WM_COMMAND:
            if (LOWORD(w) == IDOK) { Start(); return TRUE; }
            if (LOWORD(w) == previewId || LOWORD(w) == editId) {
                OpenSelection(LOWORD(w) == editId);
                return TRUE;
            }
            if (LOWORD(w) == goToId) { GoToSelection(); return TRUE; }
            if (LOWORD(w) == modeId && HIWORD(w) == CBN_SELCHANGE) { SetQueryCue(); return TRUE; }
            if (LOWORD(w) == IDCANCEL) { Close(); return TRUE; }
            break;
        case WM_TIMER:
            if (w == pollTimer) { Poll(); return TRUE; }
            break;
        case WM_NOTIFY: {
            const auto* header = reinterpret_cast<NMHDR*>(l);
            if (header->hwndFrom != list_) break;
            if (header->code == LVN_GETDISPINFOW) {
                auto& item = reinterpret_cast<NMLVDISPINFOW*>(l)->item;
                if ((item.mask & LVIF_TEXT) && item.iItem >= 0 &&
                    static_cast<size_t>(item.iItem) < results_.size()) {
                    auto& result = results_[item.iItem];
                    switch (item.iSubItem) {
                    case 0: item.pszText = result.name.data(); break;
                    case 1: item.pszText = result.folder.empty() ? const_cast<PWSTR>(L".") : result.folder.data(); break;
                    case 2: FormatModified(result.modified, item.pszText, item.cchTextMax); break;
                    case 3: {
                        const auto extension = result.directory ? std::wstring_view{} : Extension(result.name);
                        item.pszText = const_cast<PWSTR>(extension.empty() ? L"" : extension.data());
                        break;
                    }
                    }
                }
            } else if (header->code == LVN_ITEMCHANGED || header->code == LVN_ODSTATECHANGED) {
                const auto* selection = Selection();
                EnableWindow(preview_, selection && !selection->directory);
                EnableWindow(edit_, selection && !selection->directory);
                EnableWindow(goTo_, selection != nullptr && goToItem_);
            } else if (header->code == NM_DBLCLK) {
                OpenSelection(false);
            } else if (header->code == LVN_KEYDOWN) {
                const auto key = reinterpret_cast<NMLVKEYDOWN*>(l)->wVKey;
                if (key == VK_F3 || key == VK_F4) OpenSelection(key == VK_F4);
            }
            return TRUE;
        }
        case WM_SIZE:
            if (list_ && w != SIZE_MINIMIZED) Layout();
            return TRUE;
        case WM_GETMINMAXINFO:
            reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize = {Px(665), Px(305)};
            return TRUE;
        case WM_DPICHANGED: {
            const UINT previous = dpi_;
            dpi_ = HIWORD(w);
            icon_.Apply(dialog_, dpi_);
            if (list_) {
                SetFont();
                for (const int column : {0, 2, 3}) {
                    const int width = ListView_GetColumnWidth(list_, column);
                    ListView_SetColumnWidth(list_, column, MulDiv(width, dpi_, previous));
                }
            }
            const auto bounds = *reinterpret_cast<const RECT*>(l);
            DialogDpi::ApplyBounds(dialog_, bounds);
            if (list_) Layout();
            return TRUE;
        }
        case WM_CLOSE:
            Close();
            return TRUE;
        }
        return FALSE;
    }
};
}

void ShowSearch(HWND owner, const std::wstring& directory, const std::wstring& editor,
                SearchItemCallback goTo) {
    try {
        if (openSearch) {
            openSearch->UpdateEditor(editor);
            openSearch->Present();
            return;
        }
        const auto search = std::make_shared<SearchDialog>(owner, directory, editor, goTo);
        openSearch = search;
        if (search->Open()) return;
        openSearch.reset();
    } catch (const std::bad_alloc&) {}
    MessageBoxW(owner, L10n(L"Could not open the search window."), L"DvouPanel", MB_OK | MB_ICONWARNING);
}

void UpdateSearchEditor(const std::wstring& editor) {
    if (openSearch) openSearch->UpdateEditor(editor);
}

bool TranslateSearchMessage(MSG& message) {
    const auto search = openSearch;
    return search && search->Translate(message);
}

void CloseSearch() {
    const auto search = openSearch;
    if (search) search->Close();
}
