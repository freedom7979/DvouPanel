#include "ToolbarEditor.h"
#include "DialogAppearance.h"
#include "DialogDpi.h"
#include "Localize.h"
#include "ToolbarCommands.h"

#include <algorithm>
#include <utility>

namespace {
using ToolbarCommands::Action;

enum ControlId {
    AvailableList = 711, ToolbarList, AddButton, RemoveButton, UpButton, DownButton,
    DefaultsButton, AvailableLabel, ToolbarLabel
};

struct alignas(DWORD) DialogTemplate {
    DLGTEMPLATE header{};
    WORD noMenu = 0, defaultClass = 0, emptyTitle = 0;
};

std::vector<const Action*> OrderedActions(const std::vector<std::string>& keys) {
    std::vector<const Action*> ordered;
    for (const auto& key : keys) {
        const auto* action = ToolbarCommands::Find(key);
        if (action && std::find(ordered.begin(), ordered.end(), action) == ordered.end())
            ordered.push_back(action);
    }
    return ordered;
}

class ToolbarEditor {
public:
    ToolbarEditor(HWND owner, const std::vector<std::string>& keys)
        : owner_(owner), actions_(OrderedActions(keys)) {}

    ~ToolbarEditor() { if (font_) DeleteObject(font_); }

    bool Open() {
        DialogTemplate layout;
        layout.header.style = DS_MODALFRAME | WS_POPUP | WS_CAPTION | WS_SYSMENU |
            WS_THICKFRAME | WS_CLIPCHILDREN;
        layout.header.cx = 360;
        layout.header.cy = 225;
        return DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &layout.header, owner_,
            Procedure, reinterpret_cast<LPARAM>(this)) == IDOK;
    }

    std::vector<std::string> Keys() const {
        std::vector<std::string> keys;
        keys.reserve(actions_.size());
        for (const auto* action : actions_) keys.emplace_back(action->key);
        return keys;
    }

private:
    HWND owner_, dialog_ = nullptr;
    std::vector<const Action*> actions_;
    HFONT font_ = nullptr;
    UINT dpi_ = 96;

    int Px(int value) const { return MulDiv(value, dpi_, 96); }

    HWND Item(int id) const { return GetDlgItem(dialog_, id); }

    bool Initialize(HWND dialog) {
        dialog_ = dialog;
        SetDialogDpiChangeBehavior(dialog, DDC_DISABLE_ALL, DDC_DISABLE_ALL);
        DialogDpi::CenterOnOwner(dialog, owner_, 720, 456);
        if (const UINT current = GetDpiForWindow(dialog)) dpi_ = current;
        SetWindowTextW(dialog, L10n(L"Customize toolbar"));

        constexpr DWORD listStyle = WS_TABSTOP | WS_VSCROLL | WS_HSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT;
        struct Control { int id; PCWSTR type, text; DWORD style, exStyle; };
        const Control controls[]{
            {AvailableLabel, L"STATIC", L"A&vailable commands", 0, 0},
            {AvailableList, L"LISTBOX", L"", listStyle, WS_EX_CLIENTEDGE},
            {ToolbarLabel, L"STATIC", L"Toolbar &buttons", 0, 0},
            {ToolbarList, L"LISTBOX", L"", listStyle, WS_EX_CLIENTEDGE},
            {AddButton, L"BUTTON", L"&Add →", WS_TABSTOP, 0},
            {RemoveButton, L"BUTTON", L"← &Remove", WS_TABSTOP, 0},
            {UpButton, L"BUTTON", L"Move &up", WS_TABSTOP, 0},
            {DownButton, L"BUTTON", L"Move &down", WS_TABSTOP, 0},
            {DefaultsButton, L"BUTTON", L"Restore de&faults", WS_TABSTOP, 0},
            {IDOK, L"BUTTON", L"OK", WS_TABSTOP | BS_DEFPUSHBUTTON, 0},
            {IDCANCEL, L"BUTTON", L"Cancel", WS_TABSTOP, 0}
        };
        for (const auto& control : controls) {
            if (!CreateWindowExW(control.exStyle, control.type, *control.text ? L10n(control.text) : L"",
                                 WS_CHILD | WS_VISIBLE | control.style, 0, 0, 0, 0, dialog,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(control.id)),
                                 GetModuleHandleW(nullptr), nullptr)) return false;
        }
        SendMessageW(dialog, DM_SETDEFID, IDOK, 0);
        UpdateFont();
        Layout();
        RenderLists(0, 0);
        DialogAppearance::Apply(dialog);
        SetFocus(Item(SelectedAction(AvailableList) ? AvailableList : ToolbarList));
        return true;
    }

    void UpdateFont() {
        const auto font = DialogDpi::PointFont(dpi_, 9, L"Segoe UI");
        if (!font) return;
        for (HWND child = GetWindow(dialog_, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT))
            SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        if (font_) DeleteObject(font_);
        font_ = font;
    }

    void Layout() const {
        RECT area{};
        GetClientRect(dialog_, &area);
        const int pad = Px(14), gap = Px(9), labelHeight = Px(20), buttonHeight = Px(29);
        const int middleWidth = Px(108);
        const int listWidth = std::max(0, (static_cast<int>(area.right) - 2 * pad - 2 * gap - middleWidth) / 2);
        const int middleX = pad + listWidth + gap;
        const int rightX = middleX + middleWidth + gap;
        const int listY = pad + labelHeight;
        const int bottom = static_cast<int>(area.bottom) - pad - buttonHeight;
        const int listHeight = std::max(0, bottom - gap - listY);
        const auto place = [&](int id, int x, int y, int width, int height) {
            MoveWindow(Item(id), x, y, width, height, TRUE);
        };
        place(AvailableLabel, pad, pad, listWidth, labelHeight);
        place(ToolbarLabel, rightX, pad, listWidth, labelHeight);
        place(AvailableList, pad, listY, listWidth, listHeight);
        place(ToolbarList, rightX, listY, listWidth, listHeight);
        place(AddButton, middleX, listY, middleWidth, buttonHeight);
        place(RemoveButton, middleX, listY + buttonHeight + gap, middleWidth, buttonHeight);
        place(UpButton, middleX, listY + 2 * buttonHeight + 3 * gap, middleWidth, buttonHeight);
        place(DownButton, middleX, listY + 3 * buttonHeight + 4 * gap, middleWidth, buttonHeight);
        const int buttonWidth = Px(90);
        place(DefaultsButton, pad, bottom, Px(150), buttonHeight);
        place(IDOK, static_cast<int>(area.right) - pad - 2 * buttonWidth - gap, bottom, buttonWidth, buttonHeight);
        place(IDCANCEL, static_cast<int>(area.right) - pad - buttonWidth, bottom, buttonWidth, buttonHeight);
    }

    int SelectedRow(int id) const {
        return static_cast<int>(SendMessageW(Item(id), LB_GETCURSEL, 0, 0));
    }

    const Action* SelectedAction(int id) const {
        const int row = SelectedRow(id);
        if (row < 0) return nullptr;
        const auto data = SendMessageW(Item(id), LB_GETITEMDATA, row, 0);
        return data == LB_ERR ? nullptr : reinterpret_cast<const Action*>(data);
    }

    int ToolbarIndex() const {
        const auto item = std::find(actions_.begin(), actions_.end(), SelectedAction(ToolbarList));
        return item == actions_.end() ? -1 : static_cast<int>(item - actions_.begin());
    }

    void RenderList(int id, int selected, bool available) const {
        const auto list = Item(id);
        SendMessageW(list, WM_SETREDRAW, FALSE, 0);
        const auto top = SendMessageW(list, LB_GETTOPINDEX, 0, 0);
        SendMessageW(list, LB_RESETCONTENT, 0, 0);
        HDC dc = GetDC(list);
        HGDIOBJ previousFont = dc && font_ ? SelectObject(dc, font_) : nullptr;
        LONG maxWidth = 0;
        const auto add = [&](const Action& action) {
            const auto label = ToolbarCommands::Label(action);
            const auto row = SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
            if (row < 0) return;
            SendMessageW(list, LB_SETITEMDATA, row, reinterpret_cast<LPARAM>(&action));
            SIZE width{};
            if (dc && GetTextExtentPoint32W(dc, label.c_str(), static_cast<int>(label.size()), &width))
                maxWidth = std::max(maxWidth, width.cx);
        };
        if (available) {
            for (const auto& action : ToolbarCommands::Available()) {
                if (std::find(actions_.begin(), actions_.end(), &action) == actions_.end()) add(action);
            }
        } else {
            for (const auto* action : actions_) add(*action);
        }
        if (previousFont) SelectObject(dc, previousFont);
        if (dc) ReleaseDC(list, dc);
        SendMessageW(list, LB_SETHORIZONTALEXTENT, maxWidth + Px(12), 0);
        const auto count = SendMessageW(list, LB_GETCOUNT, 0, 0);
        if (count > 0) {
            SendMessageW(list, LB_SETTOPINDEX, std::clamp(top, LRESULT{0}, count - 1), 0);
            SendMessageW(list, LB_SETCURSEL, std::clamp<LRESULT>(selected, 0, count - 1), 0);
        }
        SendMessageW(list, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(list, nullptr, TRUE);
    }

    void UpdateButtons() const {
        const int index = ToolbarIndex();
        EnableWindow(Item(AddButton), SelectedAction(AvailableList) != nullptr);
        EnableWindow(Item(RemoveButton), index >= 0);
        EnableWindow(Item(UpButton), index > 0);
        EnableWindow(Item(DownButton), index >= 0 && static_cast<size_t>(index + 1) < actions_.size());
    }

    void RenderLists(int available, int toolbar) const {
        RenderList(AvailableList, available, true);
        RenderList(ToolbarList, toolbar, false);
        UpdateButtons();
    }

    void Add() {
        const auto* action = SelectedAction(AvailableList);
        if (!action) return;
        const int row = SelectedRow(AvailableList);
        actions_.push_back(action);
        RenderLists(row, static_cast<int>(actions_.size()) - 1);
        SetFocus(Item(SelectedAction(AvailableList) ? AvailableList : ToolbarList));
    }

    void Remove() {
        const int index = ToolbarIndex();
        if (index < 0) return;
        actions_.erase(actions_.begin() + index);
        RenderLists(SelectedRow(AvailableList), index);
        SetFocus(Item(actions_.empty() ? AvailableList : ToolbarList));
    }

    void Move(int offset) {
        const int index = ToolbarIndex();
        const int next = index + offset;
        if (index < 0 || next < 0 || static_cast<size_t>(next) >= actions_.size()) return;
        std::swap(actions_[index], actions_[next]);
        RenderList(ToolbarList, next, false);
        UpdateButtons();
        SetFocus(Item(ToolbarList));
    }

    static INT_PTR CALLBACK Procedure(HWND dialog, UINT msg, WPARAM w, LPARAM l) {
        if (msg == WM_INITDIALOG) {
            auto* editor = reinterpret_cast<ToolbarEditor*>(l);
            SetWindowLongPtrW(dialog, DWLP_USER, reinterpret_cast<LONG_PTR>(editor));
            if (!editor->Initialize(dialog)) EndDialog(dialog, IDCANCEL);
            return FALSE;
        }
        if (DialogAppearance::IsColorMessage(msg)) return DialogAppearance::Colors(msg, w, l);
        auto* editor = reinterpret_cast<ToolbarEditor*>(GetWindowLongPtrW(dialog, DWLP_USER));
        return editor ? editor->Handle(msg, w, l) : FALSE;
    }

    INT_PTR Handle(UINT msg, WPARAM w, LPARAM l) {
        switch (msg) {
        case AppearanceChanged:
            DialogAppearance::Apply(dialog_);
            return TRUE;
        case WM_GETMINMAXINFO:
            reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize = {Px(520), Px(320)};
            return TRUE;
        case WM_SIZE:
            if (Item(IDCANCEL)) Layout();
            return TRUE;
        case WM_DPICHANGED:
            dpi_ = HIWORD(w);
            DialogDpi::ApplyBounds(dialog_, *reinterpret_cast<const RECT*>(l));
            if (Item(IDCANCEL)) {
                UpdateFont();
                Layout();
                RenderLists(SelectedRow(AvailableList), SelectedRow(ToolbarList));
            }
            return TRUE;
        case WM_COMMAND:
            switch (LOWORD(w)) {
            case AvailableList:
                if (HIWORD(w) == LBN_DBLCLK) Add();
                else if (HIWORD(w) == LBN_SELCHANGE) UpdateButtons();
                return TRUE;
            case ToolbarList:
                if (HIWORD(w) == LBN_DBLCLK) Remove();
                else if (HIWORD(w) == LBN_SELCHANGE) UpdateButtons();
                return TRUE;
            case AddButton: Add(); return TRUE;
            case RemoveButton: Remove(); return TRUE;
            case UpButton: Move(-1); return TRUE;
            case DownButton: Move(1); return TRUE;
            case DefaultsButton:
                actions_ = OrderedActions(ToolbarCommands::Defaults());
                RenderLists(0, 0);
                return TRUE;
            case IDOK:
            case IDCANCEL:
                EndDialog(dialog_, LOWORD(w));
                return TRUE;
            }
            break;
        case WM_CLOSE:
            EndDialog(dialog_, IDCANCEL);
            return TRUE;
        }
        return FALSE;
    }
};
}

bool EditToolbar(HWND owner, std::vector<std::string>& keys) {
    ToolbarEditor editor(owner, keys);
    if (!editor.Open()) return false;
    keys = editor.Keys();
    return true;
}
