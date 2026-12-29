#include "CommandToolbar.h"
#include "Appearance.h"
#include "CommandIcons.h"
#include "Commands.h"
#include "Localize.h"

#include <algorithm>

namespace {
using namespace Commands;
}

void CommandToolbar::Show(HWND owner, bool show, bool captions, const std::vector<std::string>& keys) {
    if (window_) DestroyWindow(window_);
    window_ = nullptr;
    buttons_.clear();
    visible_ = 0;
    captions_ = captions;
    if (!show) return;

    for (const auto& key : keys) {
        if (const auto* action = ToolbarCommands::Find(key))
            buttons_.push_back({action, ToolbarCommands::Caption(*action)});
    }
    if (buttons_.empty()) return;

    window_ = CreateWindowExW(0, TOOLBARCLASSNAMEW, L10n(L"Toolbar"),
        WS_CHILD | WS_TABSTOP | WS_CLIPSIBLINGS | CCS_NORESIZE | CCS_NOPARENTALIGN | CCS_NODIVIDER |
        TBSTYLE_FLAT | TBSTYLE_TOOLTIPS, 0, 0, 0, 0, owner,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(ToolbarControl)), GetModuleHandleW(nullptr), nullptr);
    if (!window_) {
        buttons_.clear();
        return;
    }

    SendMessageW(window_, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
    SendMessageW(window_, TB_SETEXTENDEDSTYLE, 0, TBSTYLE_EX_MIXEDBUTTONS | TBSTYLE_EX_DOUBLEBUFFER);
    const auto makeButton = [this](int command, std::wstring label, bool hidden = false) {
        TBBUTTON native{};
        native.idCommand = command;
        native.fsStyle = IsToggleCommand(command) ? BTNS_CHECK : BTNS_BUTTON;
        native.fsState = TBSTATE_ENABLED | (hidden ? TBSTATE_HIDDEN : 0);
        native.iBitmap = I_IMAGENONE;
        label.push_back(L'\0');
        native.iString = SendMessageW(window_, TB_ADDSTRINGW, 0, reinterpret_cast<LPARAM>(label.c_str()));
        return native;
    };
    std::vector<TBBUTTON> native;
    native.reserve(buttons_.size() + 1);
    for (const auto& button : buttons_)
        native.push_back(makeButton(button.action->command, captions_ ? ToolbarCommands::Label(*button.action, true) : button.caption));
    more_ = L10n(L"More commands");
    native.push_back(makeButton(ToolbarMore, more_, true));
    if (!SendMessageW(window_, TB_ADDBUTTONSW, native.size(), reinterpret_cast<LPARAM>(native.data()))) {
        DestroyWindow(window_);
        window_ = nullptr;
        buttons_.clear();
        return;
    }
    visible_ = buttons_.size();
}

void CommandToolbar::SetFont(HFONT font, UINT dpi) {
    if (!window_) return;
    dpi_ = dpi ? dpi : 96;
    font_ = font ? font : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    SendMessageW(window_, WM_SETFONT, reinterpret_cast<WPARAM>(font_), FALSE);
    SendMessageW(window_, TB_SETBUTTONSIZE, 0, MAKELPARAM(Px(captions_ ? 46 : 32), Height()));
    HDC dc = GetDC(window_);
    const auto oldFont = dc ? SelectObject(dc, font_) : nullptr;
    const auto width = [&](int command, const std::wstring& label) {
        SIZE text{};
        if (dc && captions_) GetTextExtentPoint32W(dc, label.c_str(), static_cast<int>(label.size()), &text);
        const int result = captions_ ? std::clamp(static_cast<int>(text.cx) + Px(14), Px(46), Px(150))
                                    : Px(IsToggleCommand(command) ? 44 : 32);
        TBBUTTONINFOW info{};
        info.cbSize = sizeof(info);
        info.dwMask = TBIF_SIZE;
        info.cx = static_cast<WORD>(result);
        SendMessageW(window_, TB_SETBUTTONINFOW, command, reinterpret_cast<LPARAM>(&info));
        return result;
    };
    for (auto& button : buttons_) button.width = width(button.action->command, button.caption);
    moreWidth_ = width(ToolbarMore, more_);
    if (dc) {
        if (oldFont) SelectObject(dc, oldFont);
        ReleaseDC(window_, dc);
    }
}

void CommandToolbar::Layout(int x, int y, int width) {
    if (!window_) return;
    int total = 0;
    for (const auto& button : buttons_) total += button.width;
    const int budget = total > width ? width - moreWidth_ : width;
    size_t fit = 0;
    int used = 0;
    for (const auto& button : buttons_) {
        if (button.width > budget - used) break;
        used += button.width;
        ++fit;
    }
    if (fit != visible_) {
        const size_t first = std::min(fit, visible_), end = std::max(fit, visible_);
        for (size_t i = first; i < end; ++i)
            SendMessageW(window_, TB_HIDEBUTTON, buttons_[i].action->command, MAKELPARAM(i >= fit, 0));
        SendMessageW(window_, TB_HIDEBUTTON, ToolbarMore, MAKELPARAM(fit == buttons_.size(), 0));
        visible_ = fit;
    }
    SetWindowPos(window_, nullptr, x, y, width, Height(), SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void CommandToolbar::ShowOverflow(HWND owner) const {
    if (!window_ || visible_ >= buttons_.size()) return;
    RECT anchor{};
    if (!SendMessageW(window_, TB_GETRECT, ToolbarMore, reinterpret_cast<LPARAM>(&anchor))) return;
    MapWindowPoints(window_, nullptr, reinterpret_cast<POINT*>(&anchor), 2);
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    for (size_t i = visible_; i < buttons_.size(); ++i) {
        const auto& button = buttons_[i];
        const auto label = ToolbarCommands::Label(*button.action);
        const int command = button.action->command;
        const bool checked = IsToggleCommand(command) && SendMessageW(window_, TB_ISBUTTONCHECKED, command, 0);
        AppendMenuW(menu, MF_STRING | (button.enabled ? MF_ENABLED : MF_GRAYED) | (checked ? MF_CHECKED : 0),
                    command, label.c_str());
    }
    TPMPARAMS position{sizeof(position), anchor};
    TrackPopupMenuEx(menu, TPM_RIGHTBUTTON, anchor.left, anchor.bottom, owner, &position);
    DestroyMenu(menu);
}

const CommandToolbar::Button* CommandToolbar::FindButton(int command) const {
    const auto found = std::find_if(buttons_.begin(), buttons_.end(),
                                    [command](const auto& button) { return button.action->command == command; });
    return found == buttons_.end() ? nullptr : &*found;
}

void CommandToolbar::Tooltip(NMTBGETINFOTIPW& tip) const {
    if (!tip.pszText || tip.cchTextMax <= 0) return;
    if (tip.iItem == ToolbarMore) lstrcpynW(tip.pszText, more_.c_str(), tip.cchTextMax);
    else if (const auto* button = FindButton(tip.iItem)) {
        const auto text = captions_ ? ToolbarCommands::Label(*button->action, true) : button->caption;
        lstrcpynW(tip.pszText, text.c_str(), tip.cchTextMax);
    }
}

LRESULT CommandToolbar::Draw(const NMCUSTOMDRAW& draw) const {
    if (draw.dwDrawStage == CDDS_PREPAINT) {
        FillRect(draw.hdc, &draw.rc, ThemeBackgroundBrush());
        return CDRF_NOTIFYITEMDRAW;
    }
    if (draw.dwDrawStage != CDDS_ITEMPREPAINT) return CDRF_DODEFAULT;

    const auto command = static_cast<int>(draw.dwItemSpec);
    const auto* found = FindButton(command);
    if (!found && command != ToolbarMore) return CDRF_SKIPDEFAULT;

    const auto& theme = CurrentTheme();
    const bool disabled = (draw.uItemState & (CDIS_DISABLED | CDIS_GRAYED)) != 0;
    const bool hot = !disabled && (draw.uItemState & (CDIS_HOT | CDIS_SELECTED)) != 0;
    const auto color = disabled ? theme.muted : hot ? theme.onSelection : theme.text;
    const int saved = SaveDC(draw.hdc);
    RECT button = draw.rc;
    InflateRect(&button, -Px(1), -Px(1));
    SetDCBrushColor(draw.hdc, hot ? theme.selection : theme.background);
    FillRect(draw.hdc, &button, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));

    SelectObject(draw.hdc, font_);
    SetBkMode(draw.hdc, TRANSPARENT);
    SetTextColor(draw.hdc, color);
    const LONG size = Px(18);
    const bool checkable = IsToggleCommand(command);
    const LONG boxSize = Px(14), gap = Px(4);
    const LONG groupWidth = size + (checkable ? boxSize + gap : 0);
    const LONG groupLeft = button.left + (button.right - button.left - groupWidth) / 2;
    const LONG x = groupLeft + (checkable ? boxSize + gap : 0);
    const LONG y = captions_ ? button.top + Px(3) : (button.top + button.bottom - size) / 2;
    RECT image{x, y, x + size, y + size};
    if (command == ToolbarMore) DrawTextW(draw.hdc, L"»", 1, &image, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    else CommandIcons::Draw(draw.hdc, CommandIcons::IconForCommand(command), image, color);
    if (checkable) {
        const LONG top = image.top + (size - boxSize) / 2;
        const RECT box{groupLeft, top, groupLeft + boxSize, top + boxSize};
        const auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
        const bool checked = (draw.uItemState & CDIS_CHECKED) != 0 ||
            SendMessageW(window_, TB_ISBUTTONCHECKED, command, 0) != FALSE;
        const auto background = hot ? theme.selection : theme.background;
        SetDCBrushColor(draw.hdc, color);
        FillRect(draw.hdc, &box, brush);
        if (checked) {
            const auto pen = CreatePen(PS_SOLID, Px(2), background);
            if (pen) {
                const auto old = SelectObject(draw.hdc, pen);
                const POINT points[]{{box.left + Px(3), box.top + Px(7)},
                                     {box.left + Px(6), box.top + Px(10)},
                                     {box.left + Px(11), box.top + Px(4)}};
                Polyline(draw.hdc, points, ARRAYSIZE(points));
                SelectObject(draw.hdc, old);
                DeleteObject(pen);
            }
        } else {
            RECT interior = box;
            InflateRect(&interior, -std::max(1, Px(1)), -std::max(1, Px(1)));
            SetDCBrushColor(draw.hdc, background);
            FillRect(draw.hdc, &interior, brush);
        }
    }
    if (captions_) {
        const auto& caption = command == ToolbarMore ? more_ : found->caption;
        RECT label{button.left + Px(3), image.bottom + Px(1), button.right - Px(3), button.bottom - Px(2)};
        DrawTextW(draw.hdc, caption.c_str(), static_cast<int>(caption.size()), &label,
                  DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
    if (draw.uItemState & CDIS_FOCUS) DrawFocusRect(draw.hdc, &button);
    if (saved) RestoreDC(draw.hdc, saved);
    return CDRF_SKIPDEFAULT;
}
