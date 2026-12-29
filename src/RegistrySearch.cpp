#include "RegistrySearch.h"
#include "DialogAppearance.h"
#include "DialogDpi.h"
#include "DialogIcon.h"
#include "Localize.h"
#include "Registry.h"
#include "RegistryIcons.h"

#include <commctrl.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

namespace {
constexpr int keyId = 550, queryId = 551, modeId = 552, listId = 553, goToId = 554;
constexpr UINT_PTR pollTimer = 1;
constexpr size_t resultLimit = 10000;

enum Field : unsigned { keyNames = 1, valueNames = 2, valueData = 4 };
constexpr unsigned modes[]{keyNames | valueNames, keyNames, valueNames, valueData,
                            keyNames | valueNames | valueData};

struct Match {
    std::wstring key;
    std::wstring name;
    std::wstring data;
    std::optional<DWORD> type;
};

struct SearchRun {
    std::atomic<bool> stop{false};
    std::mutex mutex;
    std::vector<Match> matches;
    size_t visited = 0, skipped = 0;
    bool done = false, failed = false, limited = false;
};

bool Contains(std::wstring_view text, std::wstring_view needle) {
    return !text.empty() && FindStringOrdinal(FIND_FROMSTART, text.data(), static_cast<int>(text.size()),
        needle.data(), static_cast<int>(needle.size()), TRUE) >= 0;
}

void SearchRegistry(const std::shared_ptr<SearchRun>& run, const std::wstring& key,
                    const std::wstring& needle, unsigned fields, const std::wstring& defaultName) {
    struct Branch { std::wstring key; unsigned depth; };
    std::vector<Match> found;
    size_t matched = 0, visited = 0, skipped = 0;
    ULONGLONG updated = GetTickCount64();
    const auto publish = [&](bool done, bool failed) {
        std::lock_guard lock(run->mutex);
        for (auto& match : found) run->matches.push_back(std::move(match));
        found.clear();
        run->visited = visited;
        run->skipped = skipped;
        run->done = done;
        run->failed = failed;
        run->limited = matched == resultLimit;
        updated = GetTickCount64();
    };
    try {
        std::vector<Branch> pending{{key, 0}};
        std::vector<Registry::Entry> entries;
        while (!pending.empty() && !run->stop.load() && matched < resultLimit) {
            const auto branch = std::move(pending.back());
            pending.pop_back();
            entries.clear();
            const auto result = Registry::Enumerate(branch.key, entries, &run->stop,
                                                     (fields & (valueNames | valueData)) != 0,
                                                     fields & valueData ? std::wstring_view(needle) : std::wstring_view{});
            if (run->stop.load()) break;
            if (FAILED(result)) {
                ++skipped;
                if (!branch.depth) { publish(true, true); return; }
            } else {
                ++visited;
                if (result == S_FALSE) ++skipped;
                for (auto& entry : entries) {
                    if (run->stop.load() || matched == resultLimit) break;
                    if (entry.key) {
                        if (branch.depth == 512) { ++skipped; continue; }
                        auto child = Registry::Child(branch.key, entry.name);
                        if (child.empty()) { ++skipped; continue; }
                        if ((fields & keyNames) && Contains(entry.name, needle)) {
                            found.push_back({child, entry.name, {}, {}});
                            ++matched;
                        }
                        pending.push_back({std::move(child), branch.depth + 1});
                    } else if (((fields & valueNames) && Contains(entry.name.empty() ? defaultName : entry.name, needle)) ||
                               entry.dataMatches) {
                        found.push_back({branch.key, std::move(entry.name), std::move(entry.data), entry.type});
                        ++matched;
                    }
                }
            }
            if (found.size() >= 128 || GetTickCount64() - updated >= 200) publish(false, false);
        }
        publish(true, false);
    } catch (...) {
        std::lock_guard lock(run->mutex);
        run->done = true;
        run->failed = true;
    }
}

std::wstring ReadText(HWND edit) {
    std::wstring text(GetWindowTextLengthW(edit) + 1, L'\0');
    text.resize(GetWindowTextW(edit, text.data(), static_cast<int>(text.size())));
    return text;
}

struct alignas(DWORD) DialogTemplate {
    DLGTEMPLATE header{};
    WORD noMenu = 0, defaultClass = 0, emptyTitle = 0;
};

class SearchDialog;
std::shared_ptr<SearchDialog> openSearch;

class SearchDialog {
public:
    SearchDialog(HWND owner, RegistrySearchItemCallback goTo) : owner_(owner), goTo_(goTo) {}
    ~SearchDialog() { DeleteObject(font_); }

    bool Open() {
        DialogTemplate layout;
        layout.header.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_MAXIMIZEBOX;
        layout.header.cx = 380;
        layout.header.cy = 245;
        CreateDialogIndirectParamW(GetModuleHandleW(nullptr), &layout.header, owner_, Procedure,
                                   reinterpret_cast<LPARAM>(this));
        return dialog_ != nullptr;
    }

    void Present(const std::wstring& key) {
        if (scope_ != key || ReadText(key_) != key) {
            ResetRun();
            scope_ = key;
            SetWindowTextW(key_, scope_.c_str());
            SetWindowTextW(status_, L"");
            ClearResults();
        }
        ShowWindow(dialog_, IsIconic(dialog_) ? SW_RESTORE : SW_SHOW);
        SetForegroundWindow(dialog_);
        if (!run_) SetFocus(query_);
    }

    void Close() { if (dialog_) DestroyWindow(dialog_); }

    bool Translate(MSG& message) const {
        return dialog_ && (message.hwnd == dialog_ || IsChild(dialog_, message.hwnd)) &&
               IsDialogMessageW(dialog_, &message);
    }

private:
    HWND owner_;
    RegistrySearchItemCallback goTo_;
    HWND dialog_ = nullptr, keyLabel_ = nullptr, key_ = nullptr, mode_ = nullptr;
    HWND query_ = nullptr, list_ = nullptr, status_ = nullptr, find_ = nullptr;
    HWND go_ = nullptr, close_ = nullptr;
    HFONT font_ = nullptr;
    DialogIcon icon_;
    UINT dpi_ = 96;
    std::wstring scope_;
    std::shared_ptr<SearchRun> run_;
    std::vector<Match> results_;

    static INT_PTR CALLBACK Procedure(HWND dialog, UINT msg, WPARAM w, LPARAM l) {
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
            if (self->run_) self->run_->stop.store(true);
            self->dialog_ = nullptr;
            if (openSearch.get() == self) openSearch.reset();
            return FALSE;
        }
        return self ? self->Handle(msg, w, l) : FALSE;
    }

    int Px(int units) const { return MulDiv(units, dpi_, 96); }

    HWND Control(PCWSTR cls, PCWSTR title, DWORD style, int id, DWORD ex = 0) const {
        return CreateWindowExW(ex, cls, title, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0,
            dialog_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    }

    void SetFont() {
        const auto font = DialogDpi::PointFont(dpi_, 10, L"Segoe UI");
        if (!font) return;
        for (auto control : {keyLabel_, key_, mode_, query_, list_, status_, find_, go_, close_})
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        SendMessageW(mode_, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), Px(21));
        DeleteObject(font_);
        font_ = font;
    }

    bool Init(HWND dialog) {
        dialog_ = dialog;
        SetDialogDpiChangeBehavior(dialog, DDC_DISABLE_ALL, DDC_DISABLE_ALL);
        DialogDpi::CenterOnOwner(dialog, owner_, 940, 565);
        dpi_ = GetDpiForWindow(dialog);
        icon_.Apply(dialog, dpi_);
        SetWindowTextW(dialog, L10n(L"Search Registry"));
        keyLabel_ = Control(WC_STATICW, L10n(L"Registry key"), SS_CENTERIMAGE | SS_NOPREFIX, 0);
        key_ = Control(WC_EDITW, L"", WS_TABSTOP | ES_AUTOHSCROLL, keyId, WS_EX_CLIENTEDGE);
        mode_ = Control(WC_COMBOBOXW, L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, modeId);
        query_ = Control(WC_EDITW, L"", WS_TABSTOP | ES_AUTOHSCROLL, queryId, WS_EX_CLIENTEDGE);
        find_ = Control(WC_BUTTONW, L10n(L"Find"), WS_TABSTOP | BS_DEFPUSHBUTTON, IDOK);
        list_ = Control(WC_LISTVIEWW, L"", WS_TABSTOP | LVS_REPORT | LVS_OWNERDATA |
                        LVS_SINGLESEL | LVS_SHOWSELALWAYS, listId, WS_EX_CLIENTEDGE);
        status_ = Control(WC_STATICW, L"", SS_ENDELLIPSIS | SS_CENTERIMAGE | SS_NOPREFIX, 0);
        go_ = Control(WC_BUTTONW, L10n(L"Go to key"), WS_TABSTOP | BS_PUSHBUTTON, goToId);
        close_ = Control(WC_BUTTONW, L10n(L"Close"), WS_TABSTOP | BS_PUSHBUTTON, IDCANCEL);
        if (!keyLabel_ || !key_ || !mode_ || !query_ || !find_ || !list_ || !status_ || !go_ || !close_)
            return false;
        SetFont();
        SendMessageW(key_, EM_SETLIMITTEXT, 32767, 0);
        SendMessageW(query_, EM_SETLIMITTEXT, 1023, 0);
        SendMessageW(query_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L10n(L"Search text")));
        for (auto caption : {L"Key and value names", L"Key names", L"Value names", L"Value data", L"Names and value data"})
            SendMessageW(mode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L10n(caption)));
        SendMessageW(mode_, CB_SETCURSEL, 0, 0);
        ListView_SetExtendedListViewStyle(list_, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        RegistryIcons::Apply(list_, dpi_);
        const PCWSTR labels[]{L10n(L"Name"), L10n(L"Type"), L10n(L"Registry key"), L10n(L"Data")};
        const int widths[]{170, 116, 365, 250};
        for (size_t i = 0; i < ARRAYSIZE(labels); ++i) {
            LVCOLUMNW column{};
            column.mask = LVCF_TEXT | LVCF_WIDTH;
            column.cx = Px(widths[i]);
            column.pszText = const_cast<PWSTR>(labels[i]);
            ListView_InsertColumn(list_, static_cast<int>(i), &column);
        }
        EnableWindow(go_, FALSE);
        SendMessageW(dialog_, DM_SETDEFID, IDOK, 0);
        DialogAppearance::Apply(dialog_);
        Layout();
        return true;
    }

    void Layout() const {
        RECT area{};
        GetClientRect(dialog_, &area);
        const int edge = Px(8), row = Px(27), button = Px(110), modeWidth = Px(200), label = Px(105);
        const int footer = area.bottom - edge - row;
        const int width = area.right - edge * 2;
        MoveWindow(keyLabel_, edge, edge, label, row, TRUE);
        MoveWindow(key_, edge + label, edge, std::max(1, width - label), row, TRUE);
        const int queryY = edge + row + Px(4);
        MoveWindow(mode_, edge, queryY, modeWidth, Px(154), TRUE);
        MoveWindow(query_, 2 * edge + modeWidth, queryY, std::max(1, width - modeWidth - button - 2 * edge), row, TRUE);
        MoveWindow(find_, edge + width - button, queryY, button, row, TRUE);
        const int listY = queryY + row + edge;
        MoveWindow(list_, edge, listY, std::max(1, width), std::max(1, footer - edge - listY), TRUE);
        const int closeX = edge + width - button, goX = closeX - button - edge;
        MoveWindow(status_, edge, footer, std::max(1, goX - 2 * edge), row, TRUE);
        MoveWindow(go_, goX, footer, button, row, TRUE);
        MoveWindow(close_, closeX, footer, button, row, TRUE);
    }

    const Match* Selection() const {
        const int index = ListView_GetNextItem(list_, -1, LVNI_SELECTED);
        return index >= 0 && static_cast<size_t>(index) < results_.size() ? &results_[index] : nullptr;
    }

    void GoToSelection() {
        const auto* match = Selection();
        if (!match || !goTo_ || !IsWindow(owner_)) return;
        const std::wstring key = match->key, name = match->name;
        goTo_(owner_, key, match->type ? &name : nullptr);
    }

    void ClearResults() {
        results_.clear();
        ListView_SetItemCountEx(list_, 0, 0);
        EnableWindow(go_, FALSE);
    }

    void ResetRun() {
        if (run_) run_->stop.store(true);
        KillTimer(dialog_, pollTimer);
        run_.reset();
        SetWindowTextW(find_, L10n(L"Find"));
        for (auto control : {key_, mode_, query_, find_}) EnableWindow(control, TRUE);
    }

    void Start() {
        if (run_) {
            run_->stop.store(true);
            EnableWindow(find_, FALSE);
            SetWindowTextW(status_, L10n(L"Stopping search…"));
            return;
        }
        const auto needle = ReadText(query_);
        if (needle.empty()) { SetFocus(query_); return; }
        auto key = Registry::Normalize(ReadText(key_));
        if (key.empty()) {
            SetWindowTextW(status_, L10n(L"Enter a Registry key path."));
            SetFocus(key_);
            return;
        }
        scope_ = key;
        SetWindowTextW(key_, scope_.c_str());
        const auto mode = SendMessageW(mode_, CB_GETCURSEL, 0, 0);
        const unsigned fields = mode >= 0 && static_cast<size_t>(mode) < ARRAYSIZE(modes) ? modes[mode] : modes[0];
        ClearResults();
        try {
            run_ = std::make_shared<SearchRun>();
            SetWindowTextW(status_, L10n(L"Searching Registry keys…"));
            SetWindowTextW(find_, L10n(L"Stop"));
            for (auto control : {key_, mode_, query_}) EnableWindow(control, FALSE);
            if (!SetTimer(dialog_, pollTimer, 100, nullptr)) {
                ResetRun();
                SetWindowTextW(status_, L10n(L"Could not start the search."));
                return;
            }
            std::thread(SearchRegistry, run_, std::move(key), needle, fields,
                        std::wstring(L10n(L"(Default)"))).detach();
        } catch (...) {
            ResetRun();
            SetWindowTextW(status_, L10n(L"Could not start the search."));
        }
    }

    void Poll() {
        if (!run_) return;
        std::vector<Match> found;
        size_t visited, skipped;
        bool done, failed, limited;
        {
            std::lock_guard lock(run_->mutex);
            found.swap(run_->matches);
            visited = run_->visited;
            skipped = run_->skipped;
            done = run_->done;
            failed = run_->failed;
            limited = run_->limited;
        }
        if (!found.empty()) {
            for (auto& match : found) results_.push_back(std::move(match));
            ListView_SetItemCountEx(list_, static_cast<int>(results_.size()), LVSICF_NOSCROLL);
        }
        std::wstring status;
        if (done) {
            if (failed) status = L10n(L"Search failed. ");
            else if (run_->stop.load()) status = L10n(L"Stopped. ");
            else if (limited) status = L10n(L"Result limit reached. ");
            else status = L10n(L"Done. ");
        } else if (run_->stop.load()) status = L10n(L"Stopping… ");
        status += L10n(L"Matches: ") + std::to_wstring(results_.size()) +
                  L10n(L", keys checked: ") + std::to_wstring(visited);
        if (skipped) status += L10n(L", skipped ") + std::to_wstring(skipped);
        SetWindowTextW(status_, status.c_str());
        if (done) ResetRun();
    }

    void DisplayItem(NMLVDISPINFOW& info) {
        auto& item = info.item;
        if (item.iItem < 0 || static_cast<size_t>(item.iItem) >= results_.size()) return;
        const auto& match = results_[item.iItem];
        if ((item.mask & LVIF_IMAGE) && item.iSubItem == 0)
            item.iImage = RegistryIcons::Index(!match.type, match.type.value_or(REG_NONE));
        if (!(item.mask & LVIF_TEXT) || !item.pszText || item.cchTextMax <= 0) return;
        PCWSTR text = L"";
        switch (item.iSubItem) {
        case 0: text = match.name.empty() ? L10n(L"(Default)") : match.name.c_str(); break;
        case 1: text = match.type ? Registry::TypeLabel(*match.type) : L10n(L"Registry key"); break;
        case 2: text = match.key.c_str(); break;
        case 3: text = match.data.c_str(); break;
        }
        lstrcpynW(item.pszText, text, item.cchTextMax);
    }

    INT_PTR Handle(UINT msg, WPARAM w, LPARAM l) {
        if (DialogAppearance::IsColorMessage(msg)) return DialogAppearance::Colors(msg, w, l);
        switch (msg) {
        case AppearanceChanged:
            DialogAppearance::Apply(dialog_);
            return TRUE;
        case WM_COMMAND:
            switch (LOWORD(w)) {
            case IDOK:
                if (GetFocus() == list_) GoToSelection();
                else Start();
                return TRUE;
            case goToId: GoToSelection(); return TRUE;
            case IDCANCEL: Close(); return TRUE;
            }
            break;
        case WM_TIMER:
            if (w == pollTimer) { Poll(); return TRUE; }
            break;
        case WM_NOTIFY: {
            const auto* header = reinterpret_cast<NMHDR*>(l);
            if (header->hwndFrom != list_) break;
            if (header->code == LVN_GETDISPINFOW) DisplayItem(*reinterpret_cast<NMLVDISPINFOW*>(l));
            else if (header->code == LVN_ITEMCHANGED || header->code == LVN_ODSTATECHANGED)
                EnableWindow(go_, Selection() && goTo_);
            else if (header->code == NM_DBLCLK || header->code == NM_RETURN) GoToSelection();
            return TRUE;
        }
        case WM_SIZE:
            if (list_ && w != SIZE_MINIMIZED) Layout();
            return TRUE;
        case WM_GETMINMAXINFO:
            reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize = {Px(570), Px(315)};
            return TRUE;
        case WM_DPICHANGED: {
            const UINT previous = dpi_;
            dpi_ = HIWORD(w);
            icon_.Apply(dialog_, dpi_);
            if (list_) {
                SetFont();
                RegistryIcons::Apply(list_, dpi_);
                for (int i = 0; i < 4; ++i)
                    ListView_SetColumnWidth(list_, i, MulDiv(ListView_GetColumnWidth(list_, i), dpi_, previous));
            }
            DialogDpi::ApplyBounds(dialog_, *reinterpret_cast<const RECT*>(l));
            if (list_) Layout();
            return TRUE;
        }
        case WM_CLOSE: Close(); return TRUE;
        }
        return FALSE;
    }
};
}

void ShowRegistrySearch(HWND owner, const std::wstring& key, RegistrySearchItemCallback goTo) {
    try {
        if (!openSearch) {
            const auto search = std::make_shared<SearchDialog>(owner, goTo);
            openSearch = search;
            if (!search->Open()) openSearch.reset();
        }
        if (openSearch) { openSearch->Present(key.empty() ? Registry::Root : key); return; }
    } catch (const std::bad_alloc&) {}
    MessageBoxW(owner, L10n(L"Could not open the search window."), L"DvouPanel", MB_OK | MB_ICONWARNING);
}

bool TranslateRegistrySearchMessage(MSG& message) {
    const auto search = openSearch;
    return search && search->Translate(message);
}

void CloseRegistrySearch() {
    const auto search = openSearch;
    if (search) search->Close();
}
