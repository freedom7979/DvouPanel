#include "Viewer.h"
#include "DialogAppearance.h"
#include "DialogDpi.h"
#include "Localize.h"
#include "Markdown.h"

#include <commctrl.h>
#include <richedit.h>
#include <algorithm>
#include <cstring>
#include <new>
#include <string_view>

namespace {
constexpr LONG maximumFileSize = 16 * 1024 * 1024;
constexpr int textId = 501, searchId = 502, queryId = 503, nextId = 504, markdownId = 505;

Markdown::Colors MarkdownColors() {
    const auto& theme = CurrentTheme();
    return {theme.text, theme.highContrast ? theme.surface : theme.background, theme.accentText};
}

bool IsMarkdown(std::wstring_view path) {
    const auto dot = path.find_last_of(L'.');
    const auto separator = path.find_last_of(L"\\/");
    if (dot == path.npos || (separator != path.npos && dot < separator)) return false;
    const auto extension = path.substr(dot);
    const auto equal = [extension](PCWSTR expected) {
        return CompareStringOrdinal(extension.data(), static_cast<int>(extension.size()), expected, -1,
                                    TRUE) == CSTR_EQUAL;
    };
    return equal(L".md") || equal(L".markdown") || equal(L".mdown") || equal(L".mkd");
}

HRESULT WindowsError() {
    const DWORD code = GetLastError();
    return code ? HRESULT_FROM_WIN32(code) : E_FAIL;
}

HRESULT DecodeBytes(std::string_view bytes, std::wstring& text) {
    const bool littleEndian = bytes.substr(0, 2) == "\xFF\xFE";
    if (littleEndian || bytes.substr(0, 2) == "\xFE\xFF") {
        bytes.remove_prefix(2);
        if (bytes.size() % 2) return HRESULT_FROM_WIN32(ERROR_NO_UNICODE_TRANSLATION);
        text.resize(bytes.size() / 2);
        bool needLowSurrogate = false;
        for (size_t i = 0; i < text.size(); ++i) {
            const auto first = static_cast<unsigned char>(bytes[i * 2]);
            const auto second = static_cast<unsigned char>(bytes[i * 2 + 1]);
            const wchar_t value = static_cast<wchar_t>(littleEndian
                ? (second << 8) | first : (first << 8) | second);
            const bool lowSurrogate = value >= 0xDC00 && value <= 0xDFFF;
            if (lowSurrogate != needLowSurrogate)
                return HRESULT_FROM_WIN32(ERROR_NO_UNICODE_TRANSLATION);
            needLowSurrogate = value >= 0xD800 && value <= 0xDBFF;
            text[i] = value;
        }
        if (needLowSurrogate) return HRESULT_FROM_WIN32(ERROR_NO_UNICODE_TRANSLATION);
        return S_OK;
    }

    const bool utf8Bom = bytes.substr(0, 3) == "\xEF\xBB\xBF";
    if (utf8Bom) bytes.remove_prefix(3);
    if (bytes.empty()) return S_OK;
    const int size = static_cast<int>(bytes.size());
    UINT codePage = CP_UTF8;
    DWORD flags = MB_ERR_INVALID_CHARS;
    int length = MultiByteToWideChar(codePage, flags, bytes.data(), size, nullptr, 0);
    if (!length && !utf8Bom) {
        codePage = CP_ACP;
        flags = 0;
        length = MultiByteToWideChar(codePage, flags, bytes.data(), size, nullptr, 0);
    }
    if (!length) return WindowsError();
    text.resize(length);
    if (!MultiByteToWideChar(codePage, flags, bytes.data(), size, text.data(), length))
        return WindowsError();
    return S_OK;
}

HRESULT ReadViewerText(PCWSTR path, std::wstring& text) {
    struct FileHandle {
        HANDLE value;
        ~FileHandle() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    } file{CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr)};
    if (file.value == INVALID_HANDLE_VALUE) return WindowsError();

    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file.value, &size)) return WindowsError();
    if (size.QuadPart > maximumFileSize) return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    std::string bytes(static_cast<size_t>(size.QuadPart), '\0');
    DWORD read = 0;
    if (!bytes.empty() && !ReadFile(file.value, bytes.data(), static_cast<DWORD>(bytes.size()),
                                  &read, nullptr))
        return WindowsError();
    const HRESULT decoded = DecodeBytes(std::string_view(bytes.data(), read), text);
    if (FAILED(decoded)) return decoded;
    return text.find(L'\0') == text.npos ? S_OK : HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
}

DWORD CALLBACK StreamText(DWORD_PTR cookie, LPBYTE buffer, LONG size, LONG* written) {
    auto& remaining = *reinterpret_cast<std::string_view*>(cookie);
    const size_t count = std::min(static_cast<size_t>(size), remaining.size());
    std::memcpy(buffer, remaining.data(), count);
    remaining.remove_prefix(count);
    *written = static_cast<LONG>(count);
    return 0;
}

struct alignas(DWORD) DialogTemplate {
    DLGTEMPLATE header{};
    WORD noMenu = 0;
    WORD defaultClass = 0;
    WORD emptyTitle = 0;
};

struct Viewer {
    HWND owner = nullptr, dialog = nullptr;
    HWND text = nullptr, search = nullptr, query = nullptr, next = nullptr, status = nullptr,
         markdownMode = nullptr;
    HFONT font = nullptr;
    UINT dpi = 96;
    bool searchOpen = false;
    bool markdown = false, rendered = false;
    HRESULT error = S_OK;
    std::wstring title, contents, initialSearch;
    std::string renderedText;

    ~Viewer() {
        DeleteObject(font);
    }

    int Px(int units) const { return MulDiv(units, dpi, 96); }

    HWND MakeControl(DWORD ex, PCWSTR cls, PCWSTR titleText, DWORD style, int id) const {
        return CreateWindowExW(ex, cls, titleText, WS_CHILD | style, 0, 0, 0, 0, dialog,
                               reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                               GetModuleHandleW(nullptr), nullptr);
    }

    void SetFonts() {
        const HFONT newFont = DialogDpi::PointFont(dpi, 10, L"Segoe UI");
        if (!newFont) return;
        for (HWND control : {search, query, next, status, markdownMode})
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(newFont), TRUE);
        DeleteObject(font);
        font = newFont;
    }

    void Layout() const {
        RECT area{};
        GetClientRect(dialog, &area);
        const int edge = Px(8), row = Px(26), fixed = Px(93);
        const int textY = edge * 2 + row;
        const int nextX = area.right - edge * 2 - fixed * 2;
        MoveWindow(search, edge, edge, fixed, row, TRUE);
        int queryX = edge * 2 + fixed;
        if (markdownMode) {
            const int modeWidth = Px(134);
            MoveWindow(markdownMode, queryX, edge, modeWidth, row, TRUE);
            queryX += modeWidth + edge;
        }
        MoveWindow(query, queryX, edge, std::max(1, nextX - queryX - edge), row, TRUE);
        MoveWindow(next, nextX, edge, fixed, row, TRUE);
        MoveWindow(status, nextX + fixed + edge, edge, fixed, row, TRUE);
        MoveWindow(text, edge, textY, std::max(1, static_cast<int>(area.right) - edge * 2),
                   std::max(1, static_cast<int>(area.bottom) - textY - edge), TRUE);
    }

    void SetSearch(bool show) {
        searchOpen = show;
        if (!show) SetFocus(text);
        for (HWND item : {query, next, status}) ShowWindow(item, show ? SW_SHOWNA : SW_HIDE);
        if (show) {
            SetFocus(query);
            SendMessageW(query, EM_SETSEL, 0, -1);
        }
    }

    bool FindNext() const {
        wchar_t needle[1024]{};
        if (!GetWindowTextW(query, needle, ARRAYSIZE(needle))) return false;
        CHARRANGE selection{};
        SendMessageW(text, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&selection));
        FINDTEXTEXW find{};
        find.lpstrText = needle;
        find.chrg = {selection.cpMax, -1};
        const auto searchRange = [&] {
            return SendMessageW(text, EM_FINDTEXTEXW, FR_DOWN, reinterpret_cast<LPARAM>(&find));
        };
        auto match = searchRange();
        if (match < 0 && selection.cpMax > 0) {
            find.chrg = {0, selection.cpMax};
            match = searchRange();
        }
        SetWindowTextW(status, match < 0 ? L10n(L"Not found") : L"");
        if (match < 0) return false;
        SendMessageW(text, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&find.chrgText));
        SendMessageW(text, EM_SCROLLCARET, 0, 0);
        return true;
    }

    HRESULT LoadDocument(bool render, DialogAppearance::DocumentPosition* position = nullptr) {
        std::string sourceRtf;
        std::string_view bytes;
        WPARAM flags = SF_TEXT | SF_UNICODE;
        try {
            if (markdown) {
                if (!render) sourceRtf = Markdown::RenderSource(contents, MarkdownColors());
                bytes = render ? renderedText : sourceRtf;
                flags = SF_RTF;
            } else {
                bytes = {reinterpret_cast<const char*>(contents.data()), contents.size() * sizeof(wchar_t)};
            }
        } catch (const std::bad_alloc&) {
            return E_OUTOFMEMORY;
        }

        SendMessageW(text, WM_SETREDRAW, FALSE, 0);
        SendMessageW(text, EM_SETREADONLY, FALSE, 0);
        if (markdown) SendMessageW(text, EM_SETTARGETDEVICE, 0, render ? 0 : 1);
        EDITSTREAM stream{reinterpret_cast<DWORD_PTR>(&bytes), 0, StreamText};
        SendMessageW(text, EM_STREAMIN, flags, reinterpret_cast<LPARAM>(&stream));
        SendMessageW(text, EM_SETREADONLY, TRUE, 0);
        DialogAppearance::RichEdit(text);
        if (position) {
            SendMessageW(text, EM_GETLINECOUNT, 0, 0);
            position->Restore(text);
        } else SendMessageW(text, EM_SETSEL, 0, 0);
        SendMessageW(text, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(text, nullptr, TRUE);
        if (stream.dwError) return HRESULT_FROM_WIN32(stream.dwError);
        rendered = render;
        if (markdownMode)
            SetWindowTextW(markdownMode, rendered ? L10n(L"Markdown source") : L10n(L"Markdown preview"));
        return S_OK;
    }

    void RefreshAppearance() {
        DialogAppearance::Apply(dialog);
        if (!text) return;
        if (markdown) {
            Markdown::ApplyColors(renderedText, MarkdownColors());
            DialogAppearance::DocumentPosition position(text);
            LoadDocument(rendered, &position);
        } else DialogAppearance::RichEdit(text);
    }

    static LRESULT CALLBACK ControlProcedure(HWND control, UINT msg, WPARAM w, LPARAM l,
                                              UINT_PTR, DWORD_PTR data) {
        auto& self = *reinterpret_cast<Viewer*>(data);
        if (msg == WM_GETDLGCODE && control == self.query && l) {
            const auto* key = reinterpret_cast<const MSG*>(l);
            if (key->wParam == VK_RETURN)
                return DefSubclassProc(control, msg, w, l) | DLGC_WANTMESSAGE;
        }
        if (msg == WM_KEYDOWN) {
            if (w == VK_F3 || (w == 'F' && GetKeyState(VK_CONTROL) < 0)) {
                self.SetSearch(true);
                return 0;
            }
            if (w == VK_RETURN && control == self.query) {
                self.FindNext();
                return 0;
            }
        }
        if (msg == WM_CHAR && (w == 6 || (control == self.query && w == VK_RETURN))) return 0;
        return DefSubclassProc(control, msg, w, l);
    }

    HRESULT Init(HWND window) {
        dialog = window;
        // The layout and control fonts are managed here instead of by the dialog template.
        SetDialogDpiChangeBehavior(dialog, DDC_DISABLE_ALL, DDC_DISABLE_ALL);
        DialogDpi::CenterOnOwner(dialog, owner, 900, 620);
        dpi = GetDpiForWindow(dialog);
        SetWindowTextW(dialog, title.c_str());
        search = MakeControl(0, WC_BUTTONW, L10n(L"Find (F3)"), WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, searchId);
        query = MakeControl(WS_EX_CLIENTEDGE, WC_EDITW, L"", WS_TABSTOP | ES_AUTOHSCROLL, queryId);
        next = MakeControl(0, WC_BUTTONW, L10n(L"Find next"), WS_TABSTOP | BS_PUSHBUTTON, nextId);
        if (markdown)
            markdownMode = MakeControl(0, WC_BUTTONW, L"", WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, markdownId);
        status = MakeControl(0, WC_STATICW, L"", SS_CENTERIMAGE | SS_ENDELLIPSIS, -1);
        text = MakeControl(WS_EX_CLIENTEDGE, MSFTEDIT_CLASS, L"",
                           WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | WS_HSCROLL |
                           ES_MULTILINE | ES_AUTOHSCROLL | ES_AUTOVSCROLL | ES_NOHIDESEL, textId);
        if (!text || !search || !query || !next || !status || (markdown && !markdownMode)) return WindowsError();
        for (HWND item : {search, query, next, text, markdownMode}) {
            if (item && !SetWindowSubclass(item, ControlProcedure, 1, reinterpret_cast<DWORD_PTR>(this)))
                return WindowsError();
        }
        SendMessageW(query, EM_SETLIMITTEXT, 1023, 0);
        SendMessageW(query, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L10n(L"Search text")));
        if (!markdown) {
            SendMessageW(text, EM_SETTEXTMODE, TM_PLAINTEXT, 0);
            CHARFORMATW format{};
            format.cbSize = sizeof(format);
            format.dwMask = CFM_FACE | CFM_SIZE;
            format.yHeight = 200; // 10 points in Rich Edit's DPI-independent units.
            lstrcpynW(format.szFaceName, L"Consolas", LF_FACESIZE);
            SendMessageW(text, EM_SETCHARFORMAT, SCF_DEFAULT, reinterpret_cast<LPARAM>(&format));
        }
        SendMessageW(text, EM_EXLIMITTEXT, 0, maximumFileSize);
        SendMessageW(text, EM_SETUNDOLIMIT, 0, 0);
        SetFonts();
        DialogAppearance::Apply(dialog);
        const HRESULT result = LoadDocument(markdown);
        if (FAILED(result)) return result;

        Layout();
        if (initialSearch.empty()) SetFocus(text);
        else {
            SetWindowTextW(query, initialSearch.c_str());
            SetSearch(true);
            if (!FindNext() && rendered && SUCCEEDED(LoadDocument(false))) FindNext();
        }
        return S_OK;
    }

    static INT_PTR CALLBACK Procedure(HWND dialog, UINT msg, WPARAM w, LPARAM l) {
        if (msg == WM_INITDIALOG) {
            auto* self = reinterpret_cast<Viewer*>(l);
            SetWindowLongPtrW(dialog, DWLP_USER, reinterpret_cast<LONG_PTR>(self));
            self->error = self->Init(dialog);
            if (FAILED(self->error)) EndDialog(dialog, 0);
            return FALSE;
        }
        auto* self = reinterpret_cast<Viewer*>(GetWindowLongPtrW(dialog, DWLP_USER));
        if (!self) return FALSE;
        if (DialogAppearance::IsColorMessage(msg)) return DialogAppearance::Colors(msg, w, l);
        switch (msg) {
        case AppearanceChanged:
            try { self->RefreshAppearance(); }
            catch (const std::bad_alloc&) {}
            return TRUE;
        case WM_COMMAND:
            if (LOWORD(w) == searchId) {
                self->SetSearch(true);
                return TRUE;
            }
            if (LOWORD(w) == nextId) {
                self->FindNext();
                return TRUE;
            }
            if (LOWORD(w) == markdownId) {
                if (SUCCEEDED(self->LoadDocument(!self->rendered))) {
                    if (self->searchOpen) self->FindNext();
                    SetFocus(self->text);
                }
                return TRUE;
            }
            if (LOWORD(w) == queryId && HIWORD(w) == EN_CHANGE) {
                SetWindowTextW(self->status, L"");
                return TRUE;
            }
            if (LOWORD(w) == IDCANCEL) {
                if (self->searchOpen) self->SetSearch(false);
                else EndDialog(dialog, 0);
                return TRUE;
            }
            break;
        case WM_CLOSE:
            EndDialog(dialog, 0);
            return TRUE;
        case WM_SIZE:
            if (self->text && w != SIZE_MINIMIZED) self->Layout();
            return TRUE;
        case WM_DPICHANGED: {
            self->dpi = HIWORD(w);
            const RECT& box = *reinterpret_cast<const RECT*>(l);
            if (self->text) self->SetFonts();
            DialogDpi::ApplyBounds(dialog, box);
            if (self->text) self->Layout();
            return TRUE;
        }
        case WM_GETMINMAXINFO: {
            auto* info = reinterpret_cast<MINMAXINFO*>(l);
            info->ptMinTrackSize = {self->Px(self->markdown ? 575 : 430), self->Px(250)};
            return TRUE;
        }
        }
        return FALSE;
    }
};
}

HRESULT LoadViewerText(const std::wstring& filepath, std::wstring& contents) {
    contents.clear();
    try {
        return ReadViewerText(filepath.c_str(), contents);
    } catch (const std::bad_alloc&) {
        return E_OUTOFMEMORY;
    }
}

HRESULT ShowTextViewer(HWND owner, const std::wstring& filepath, const std::wstring& initialSearch) {
    try {
        Viewer viewer;
        viewer.owner = owner;
        viewer.initialSearch = initialSearch;
        const auto separator = filepath.find_last_of(L"\\/");
        viewer.title = filepath.substr(separator == filepath.npos ? 0 : separator + 1) + L10n(L" – View");
        const HRESULT result = LoadViewerText(filepath, viewer.contents);
        if (FAILED(result)) return result;
        viewer.markdown = IsMarkdown(filepath);
        if (viewer.markdown) viewer.renderedText = Markdown::Render(viewer.contents, MarkdownColors());

        HMODULE richEdit = LoadLibraryExW(L"Msftedit.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!richEdit) return WindowsError();
        DialogTemplate layout;
        layout.header.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_MAXIMIZEBOX;
        layout.header.cx = 400;
        layout.header.cy = 270;
        const auto dialogResult = DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &layout.header,
                                                          owner, Viewer::Procedure,
                                                          reinterpret_cast<LPARAM>(&viewer));
        const HRESULT dialogError = dialogResult == -1 ? WindowsError() : viewer.error;
        FreeLibrary(richEdit);
        return dialogError;
    } catch (const std::bad_alloc&) {
        return E_OUTOFMEMORY;
    }
}
