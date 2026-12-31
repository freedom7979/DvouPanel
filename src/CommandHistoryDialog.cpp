#include "CommandHistoryDialog.h"
#include "DialogAppearance.h"
#include "DialogDpi.h"
#include "DialogIcon.h"
#include "Localize.h"

#include <commctrl.h>
#include <algorithm>

namespace {
constexpr int listId = 620, removeId = 621;

struct alignas(DWORD) DialogTemplate {
    DLGTEMPLATE header{};
    WORD noMenu = 0, defaultClass = 0, emptyTitle = 0;
};

class HistoryDialog {
public:
    HistoryDialog(HWND anchor, std::vector<std::wstring>& entries, const std::wstring& current)
        : anchor_(anchor), entries_(entries), current_(current) {}
    ~HistoryDialog() { if (font_) DeleteObject(font_); }

    INT_PTR Show(HWND owner) {
        DialogTemplate layout;
        layout.header.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME;
        layout.header.cx = 300;
        layout.header.cy = 130;
        return DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &layout.header, owner, Procedure,
                                       reinterpret_cast<LPARAM>(this));
    }

private:
    HWND anchor_, dialog_ = nullptr, list_ = nullptr, insert_ = nullptr, remove_ = nullptr, close_ = nullptr;
    std::vector<std::wstring>& entries_;
    const std::wstring& current_;
    HFONT font_ = nullptr;
    DialogIcon icon_;
    UINT dpi_ = 96;

    int Px(int units) const { return MulDiv(units, dpi_, 96); }

    static INT_PTR CALLBACK Procedure(HWND dialog, UINT message, WPARAM w, LPARAM l) {
        auto* self = reinterpret_cast<HistoryDialog*>(GetWindowLongPtrW(dialog, DWLP_USER));
        if (message == WM_INITDIALOG) {
            self = reinterpret_cast<HistoryDialog*>(l);
            SetWindowLongPtrW(dialog, DWLP_USER, reinterpret_cast<LONG_PTR>(self));
            if (!self->Init(dialog)) EndDialog(dialog, 0);
            return FALSE;
        }
        return self ? self->Handle(message, w, l) : FALSE;
    }

    static LRESULT CALLBACK ListProcedure(HWND list, UINT message, WPARAM w, LPARAM l,
                                          UINT_PTR, DWORD_PTR) {
        if (message == WM_KEYDOWN && w == VK_DELETE) {
            if (!(l & (1L << 30)))
                SendMessageW(GetParent(list), WM_COMMAND, MAKEWPARAM(removeId, BN_CLICKED), 0);
            return 0;
        }
        return DefSubclassProc(list, message, w, l);
    }

    HWND Control(PCWSTR cls, PCWSTR title, DWORD style, int id, DWORD ex = 0) const {
        return CreateWindowExW(ex, cls, title, WS_CHILD | WS_VISIBLE | WS_TABSTOP | style, 0, 0,
            0, 0, dialog_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
            GetModuleHandleW(nullptr), nullptr);
    }

    void SetFont() {
        const auto font = DialogDpi::PointFont(dpi_, 10, L"Segoe UI");
        if (!font) return;
        for (auto control : {list_, insert_, remove_, close_})
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        if (font_) DeleteObject(font_);
        font_ = font;
    }

    bool Init(HWND dialog) {
        dialog_ = dialog;
        SetDialogDpiChangeBehavior(dialog_, DDC_DISABLE_ALL, DDC_DISABLE_ALL);
        Anchor();
        if (const UINT dpi = GetDpiForWindow(dialog_)) dpi_ = dpi;
        icon_.Apply(dialog_, dpi_);
        SetWindowTextW(dialog_, L10n(L"Command line history"));
        list_ = Control(WC_LISTBOXW, L"", LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | WS_HSCROLL | WS_VSCROLL,
                        listId, WS_EX_CLIENTEDGE);
        insert_ = Control(WC_BUTTONW, L10n(L"Insert into command line"), BS_DEFPUSHBUTTON, IDOK);
        remove_ = Control(WC_BUTTONW, L10n(L"Remove from history"), BS_PUSHBUTTON, removeId);
        close_ = Control(WC_BUTTONW, L10n(L"Close"), BS_PUSHBUTTON, IDCANCEL);
        if (!list_ || !insert_ || !remove_ || !close_ || !SetWindowSubclass(list_, ListProcedure, 1, 0))
            return false;
        SetFont();
        for (const auto& entry : entries_) {
            if (SendMessageW(list_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(entry.c_str())) < 0)
                return false;
        }
        if (!entries_.empty()) {
            const auto match = std::find(entries_.begin(), entries_.end(), current_);
            SendMessageW(list_, LB_SETCURSEL, match == entries_.end() ? 0 : match - entries_.begin(), 0);
        }
        SetHorizontalExtent();
        DialogAppearance::Apply(dialog_);
        Layout();
        UpdateButtons();
        SendMessageW(dialog_, DM_SETDEFID, IDOK, 0);
        SetFocus(entries_.empty() ? close_ : list_);
        return true;
    }

    void Anchor() const {
        RECT anchor{};
        if (!GetWindowRect(anchor_, &anchor)) {
            DialogDpi::CenterOnOwner(dialog_, GetWindow(dialog_, GW_OWNER), 540, 265);
            return;
        }
        MONITORINFO monitor{};
        monitor.cbSize = sizeof(monitor);
        if (!GetMonitorInfoW(MonitorFromWindow(anchor_, MONITOR_DEFAULTTONEAREST), &monitor)) return;
        const auto& work = monitor.rcWork;
        const UINT dpi = GetDpiForWindow(anchor_);
        const int rows = static_cast<int>(std::clamp<size_t>(entries_.size(), 3, 10));
        const LONG width = std::min(work.right - work.left, static_cast<LONG>(MulDiv(540, dpi, 96)));
        const LONG height = std::min(work.bottom - work.top,
                                     static_cast<LONG>(MulDiv(90 + 20 * rows, dpi, 96)));
        const LONG left = std::clamp(anchor.right - width, work.left, work.right - width);
        const LONG top = std::clamp(anchor.top - height, work.top, work.bottom - height);
        DialogDpi::ApplyBounds(dialog_, {left, top, left + width, top + height});
    }

    void SetHorizontalExtent() const {
        const HDC dc = GetDC(list_);
        if (!dc) return;
        const auto font = font_ ? font_ : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
        const auto old = SelectObject(dc, font);
        LONG width = 0;
        for (const auto& entry : entries_) {
            SIZE text{};
            if (GetTextExtentPoint32W(dc, entry.c_str(), static_cast<int>(entry.size()), &text))
                width = std::max(width, text.cx);
        }
        SelectObject(dc, old);
        ReleaseDC(list_, dc);
        SendMessageW(list_, LB_SETHORIZONTALEXTENT, width + Px(8), 0);
    }

    void Layout() const {
        RECT area{};
        GetClientRect(dialog_, &area);
        const int edge = Px(8), row = Px(27);
        const int insertWidth = Px(170), removeWidth = Px(145), closeWidth = Px(86);
        const int footer = area.bottom - edge - row;
        const int closeX = area.right - edge - closeWidth;
        MoveWindow(list_, edge, edge, std::max(1L, area.right - 2 * edge), std::max(1, footer - 2 * edge), TRUE);
        MoveWindow(remove_, edge, footer, removeWidth, row, TRUE);
        MoveWindow(insert_, closeX - edge - insertWidth, footer, insertWidth, row, TRUE);
        MoveWindow(close_, closeX, footer, closeWidth, row, TRUE);
    }

    LRESULT Selection() const { return SendMessageW(list_, LB_GETCURSEL, 0, 0); }

    void UpdateButtons() const {
        const bool selected = Selection() != LB_ERR;
        EnableWindow(insert_, selected);
        EnableWindow(remove_, selected);
    }

    void RemoveSelected() {
        const auto index = Selection();
        if (index < 0 || static_cast<size_t>(index) >= entries_.size()) return;
        if (SendMessageW(list_, LB_DELETESTRING, index, 0) == LB_ERR) return;
        entries_.erase(entries_.begin() + index);
        if (!entries_.empty()) SendMessageW(list_, LB_SETCURSEL,
            std::min<size_t>(index, entries_.size() - 1), 0);
        SetHorizontalExtent();
        UpdateButtons();
        SetFocus(entries_.empty() ? close_ : list_);
    }

    void InsertSelected() const {
        const auto index = Selection();
        if (index >= 0 && static_cast<size_t>(index) < entries_.size()) EndDialog(dialog_, index + 1);
    }

    INT_PTR Handle(UINT message, WPARAM w, LPARAM l) {
        if (DialogAppearance::IsColorMessage(message)) return DialogAppearance::Colors(message, w, l);
        switch (message) {
        case WM_COMMAND:
            switch (LOWORD(w)) {
            case IDOK: InsertSelected(); return TRUE;
            case IDCANCEL: EndDialog(dialog_, 0); return TRUE;
            case removeId: RemoveSelected(); return TRUE;
            case listId:
                if (HIWORD(w) == LBN_DBLCLK) InsertSelected();
                if (HIWORD(w) == LBN_SELCHANGE) UpdateButtons();
                return TRUE;
            }
            break;
        case AppearanceChanged:
            DialogAppearance::Apply(dialog_);
            return TRUE;
        case WM_SIZE:
            if (list_ && insert_ && remove_ && close_) Layout();
            return TRUE;
        case WM_GETMINMAXINFO:
            reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize = {Px(445), Px(145)};
            return TRUE;
        case WM_DPICHANGED:
            dpi_ = HIWORD(w);
            icon_.Apply(dialog_, dpi_);
            if (list_) {
                SetFont();
                SetHorizontalExtent();
            }
            DialogDpi::ApplyBounds(dialog_, *reinterpret_cast<const RECT*>(l));
            return TRUE;
        case WM_CLOSE: EndDialog(dialog_, 0); return TRUE;
        }
        return FALSE;
    }
};
}

std::wstring ShowCommandHistoryDialog(HWND owner, HWND anchor, std::vector<std::wstring>& entries,
                                      const std::wstring& current) {
    if (entries.empty()) return {};
    HistoryDialog dialog(anchor, entries, current);
    const auto choice = dialog.Show(owner);
    if (choice <= 0 || static_cast<size_t>(choice) > entries.size()) return {};
    return entries[choice - 1];
}
