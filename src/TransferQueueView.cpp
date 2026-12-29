#include "TransferQueueView.h"
#include "DialogAppearance.h"
#include "DialogDpi.h"
#include "DialogIcon.h"
#include "Localize.h"
#include "Transfer.h"

#include <commctrl.h>
#include <algorithm>
#include <memory>
#include <vector>

namespace {
constexpr int listId = 561, removeId = 562;

struct alignas(DWORD) DialogTemplate {
    DLGTEMPLATE header{};
    WORD noMenu = 0, defaultClass = 0, emptyTitle = 0;
};

class QueueDialog;
std::shared_ptr<QueueDialog> openQueue;

class QueueDialog {
public:
    QueueDialog(HWND owner, TransferQueue& queue) : owner_(owner), queue_(queue) {}
    ~QueueDialog() { DeleteObject(font_); }

    bool Open() {
        DialogTemplate layout;
        layout.header.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_MAXIMIZEBOX;
        layout.header.cx = 360;
        layout.header.cy = 210;
        CreateDialogIndirectParamW(GetModuleHandleW(nullptr), &layout.header, owner_, Procedure,
                                   reinterpret_cast<LPARAM>(this));
        return dialog_ != nullptr;
    }

    void Present(bool activate) {
        Refresh();
        const bool visible = IsWindowVisible(dialog_) != FALSE;
        if (activate) {
            ShowWindow(dialog_, IsIconic(dialog_) ? SW_RESTORE : SW_SHOW);
            SetForegroundWindow(dialog_);
            if (!visible) SetFocus(list_);
        } else if (!visible || IsIconic(dialog_)) {
            ShowWindow(dialog_, SW_SHOWNOACTIVATE);
        }
    }

    void Refresh() {
        const auto* selected = Selection();
        const UINT_PTR selectedId = selected ? selected->id : 0;
        auto jobs = queue_.Jobs();
        SendMessageW(list_, WM_SETREDRAW, FALSE, 0);
        ListView_SetItemState(list_, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
        jobs_.swap(jobs);
        ListView_SetItemCountEx(list_, static_cast<int>(jobs_.size()), LVSICF_NOSCROLL);
        const auto current = std::find_if(jobs_.begin(), jobs_.end(),
                                         [selectedId](const TransferJobInfo& job) { return job.id == selectedId; });
        if (selected && current != jobs_.end()) {
            const auto index = static_cast<int>(current - jobs_.begin());
            ListView_SetItemState(list_, index, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            ListView_EnsureVisible(list_, index, FALSE);
        }
        SendMessageW(list_, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(list_, nullptr, FALSE);
        const bool active = std::any_of(jobs_.begin(), jobs_.end(), [](const auto& job) { return job.active; });
        SetWindowTextW(status_, jobs_.empty() ? L10n(L"No transfers in the queue.") :
                       active ? L10n(L"Cancel active transfers in the Windows progress window.") : L"");
        UpdateRemove();
    }

    void Close() { if (dialog_) DestroyWindow(dialog_); }

    bool Translate(MSG& message) const {
        return dialog_ && (message.hwnd == dialog_ || IsChild(dialog_, message.hwnd)) &&
               IsDialogMessageW(dialog_, &message);
    }

private:
    HWND owner_;
    TransferQueue& queue_;
    HWND dialog_ = nullptr, list_ = nullptr, status_ = nullptr, remove_ = nullptr, close_ = nullptr;
    HFONT font_ = nullptr;
    DialogIcon icon_;
    UINT dpi_ = 96;
    std::vector<TransferJobInfo> jobs_;

    static INT_PTR CALLBACK Procedure(HWND dialog, UINT msg, WPARAM w, LPARAM l) {
        const auto lifetime = openQueue;
        auto* self = reinterpret_cast<QueueDialog*>(GetWindowLongPtrW(dialog, DWLP_USER));
        if (msg == WM_INITDIALOG) {
            self = reinterpret_cast<QueueDialog*>(l);
            SetWindowLongPtrW(dialog, DWLP_USER, reinterpret_cast<LONG_PTR>(self));
            if (!self->Init(dialog)) { self->Close(); return FALSE; }
            return FALSE;
        }
        if (self && msg == WM_NCDESTROY) {
            SetWindowLongPtrW(dialog, DWLP_USER, 0);
            self->dialog_ = nullptr;
            if (openQueue.get() == self) openQueue.reset();
            return FALSE;
        }
        return self ? self->Handle(msg, w, l) : FALSE;
    }

    int Px(int units) const { return MulDiv(units, dpi_, 96); }

    HWND Control(PCWSTR cls, PCWSTR title, DWORD style, int id, DWORD ex = 0) const {
        return CreateWindowExW(ex, cls, title, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, dialog_,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    }

    void SetFont() {
        const auto font = DialogDpi::PointFont(dpi_, 10, L"Segoe UI");
        if (!font) return;
        for (auto control : {list_, status_, remove_, close_})
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        DeleteObject(font_);
        font_ = font;
    }

    bool Init(HWND dialog) {
        dialog_ = dialog;
        SetDialogDpiChangeBehavior(dialog, DDC_DISABLE_ALL, DDC_DISABLE_ALL);
        DialogDpi::CenterOnOwner(dialog, owner_, 875, 395);
        dpi_ = GetDpiForWindow(dialog);
        icon_.Apply(dialog, dpi_);
        SetWindowTextW(dialog, L10n(L"Transfer queue"));
        list_ = Control(WC_LISTVIEWW, L"", WS_TABSTOP | LVS_REPORT | LVS_OWNERDATA | LVS_SINGLESEL |
                        LVS_SHOWSELALWAYS | LVS_NOSORTHEADER, listId, WS_EX_CLIENTEDGE);
        status_ = Control(WC_STATICW, L"", SS_ENDELLIPSIS | SS_CENTERIMAGE | SS_NOPREFIX, 0);
        remove_ = Control(WC_BUTTONW, L10n(L"Remove from queue"), WS_TABSTOP | BS_PUSHBUTTON, removeId);
        close_ = Control(WC_BUTTONW, L10n(L"Close"), WS_TABSTOP | BS_PUSHBUTTON, IDCANCEL);
        if (!list_ || !status_ || !remove_ || !close_) return false;
        SetFont();
        ListView_SetExtendedListViewStyle(list_, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
        const PCWSTR labels[]{L10n(L"Status"), L10n(L"Operation"), L10n(L"Source"), L10n(L"Destination")};
        const int widths[]{116, 105, 300, 322};
        for (size_t i = 0; i < ARRAYSIZE(labels); ++i) {
            LVCOLUMNW column{};
            column.mask = LVCF_TEXT | LVCF_WIDTH;
            column.cx = Px(widths[i]);
            column.pszText = const_cast<PWSTR>(labels[i]);
            ListView_InsertColumn(list_, static_cast<int>(i), &column);
        }
        EnableWindow(remove_, FALSE);
        DialogAppearance::Apply(dialog_);
        Layout();
        return true;
    }

    void Layout() const {
        RECT area{};
        GetClientRect(dialog_, &area);
        const int edge = Px(8), row = Px(27), closeWidth = Px(90), removeWidth = Px(155);
        const int footer = area.bottom - edge - row;
        const int closeX = area.right - edge - closeWidth, removeX = closeX - edge - removeWidth;
        MoveWindow(list_, edge, edge, std::max(1L, area.right - 2 * edge), std::max(1, footer - 2 * edge), TRUE);
        MoveWindow(status_, edge, footer, std::max(1, removeX - 2 * edge), row, TRUE);
        MoveWindow(remove_, removeX, footer, removeWidth, row, TRUE);
        MoveWindow(close_, closeX, footer, closeWidth, row, TRUE);
    }

    const TransferJobInfo* Selection() const {
        const int index = ListView_GetNextItem(list_, -1, LVNI_SELECTED);
        return index >= 0 && static_cast<size_t>(index) < jobs_.size() ? &jobs_[index] : nullptr;
    }

    void UpdateRemove() const {
        const auto* job = Selection();
        EnableWindow(remove_, job && !job->active);
    }

    void RemoveWaiting() {
        const auto* job = Selection();
        if (job && !job->active) queue_.RemoveWaiting(job->id);
        RefreshTransferQueueView();
    }

    void DisplayItem(NMLVDISPINFOW& info) const {
        auto& item = info.item;
        if (item.iItem < 0 || static_cast<size_t>(item.iItem) >= jobs_.size() ||
            !(item.mask & LVIF_TEXT) || !item.pszText || item.cchTextMax <= 0) return;
        const auto& job = jobs_[item.iItem];
        PCWSTR text = L"";
        switch (item.iSubItem) {
        case 0: text = job.active ? L10n(L"In progress") : L10n(L"Waiting"); break;
        case 1: text = job.move ? L10n(L"Move") : L10n(L"Copy"); break;
        case 2: text = job.source.c_str(); break;
        case 3: text = job.destination.c_str(); break;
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
            case removeId: RemoveWaiting(); return TRUE;
            case IDCANCEL: Close(); return TRUE;
            }
            break;
        case WM_NOTIFY: {
            const auto* header = reinterpret_cast<NMHDR*>(l);
            if (header->hwndFrom != list_) break;
            if (header->code == LVN_GETDISPINFOW) DisplayItem(*reinterpret_cast<NMLVDISPINFOW*>(l));
            else if (header->code == LVN_ITEMCHANGED || header->code == LVN_ODSTATECHANGED) UpdateRemove();
            return TRUE;
        }
        case WM_SIZE:
            if (list_ && w != SIZE_MINIMIZED) Layout();
            return TRUE;
        case WM_GETMINMAXINFO:
            reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize = {Px(570), Px(240)};
            return TRUE;
        case WM_DPICHANGED: {
            const UINT previous = dpi_;
            dpi_ = HIWORD(w);
            icon_.Apply(dialog_, dpi_);
            if (list_) {
                SetFont();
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

void ShowTransferQueueView(HWND owner, TransferQueue& queue, bool activate) {
    try {
        if (!openQueue) {
            const auto view = std::make_shared<QueueDialog>(owner, queue);
            openQueue = view;
            if (!view->Open()) openQueue.reset();
        }
        const auto view = openQueue;
        if (view) { view->Present(activate); return; }
    } catch (const std::bad_alloc&) {}
    MessageBoxW(owner, L10n(L"Could not open the transfer queue."), L"DvouPanel", MB_OK | MB_ICONWARNING);
}

void RefreshTransferQueueView() {
    const auto view = openQueue;
    if (!view) return;
    try { view->Refresh(); } catch (const std::bad_alloc&) {}
}

bool TranslateTransferQueueViewMessage(MSG& message) {
    const auto view = openQueue;
    return view && view->Translate(message);
}

void CloseTransferQueueView() {
    const auto view = openQueue;
    if (view) view->Close();
}
