#include "MenuAppearance.h"
#include "Appearance.h"

#include <algorithm>
#include <cwctype>

namespace {
SIZE CaptionSize(HDC dc, const std::wstring& text) {
    RECT rect{};
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &rect, DT_CALCRECT | DT_SINGLELINE);
    return {rect.right - rect.left, rect.bottom - rect.top};
}

wchar_t MnemonicLetter(const std::wstring& caption) {
    for (size_t i = 0; i + 1 < caption.size(); ++i) {
        if (caption[i] == L'&') {
            if (caption[i + 1] != L'&') return static_cast<wchar_t>(std::towupper(caption[i + 1]));
            ++i;
        }
    }
    return L'\0';
}
}

MenuAppearance::~MenuAppearance() {
    if (background_) DeleteObject(background_);
    if (font_) DeleteObject(font_);
}

void MenuAppearance::ReadMenu(HMENU menu, bool bar) {
    for (int position = 0; position < GetMenuItemCount(menu); ++position) {
        MENUITEMINFOW info{};
        info.cbSize = sizeof(info);
        info.fMask = MIIM_FTYPE | MIIM_SUBMENU | MIIM_STRING | MIIM_ID;
        if (!GetMenuItemInfoW(menu, position, TRUE, &info) || (info.fType & MFT_SEPARATOR)) continue;
        std::wstring label(info.cch + 1, L'\0');
        info.dwTypeData = label.data();
        info.cch = static_cast<UINT>(label.size());
        if (!GetMenuItemInfoW(menu, position, TRUE, &info)) continue;
        label.resize(info.cch);
        const auto tab = label.find(L'\t');
        items_.push_back({menu, static_cast<UINT>(position), info.fType, bar, info.hSubMenu != nullptr,
            bar ? CommandIcon::None : CommandIcons::IconForCommand(info.wID),
            label.substr(0, tab), tab == label.npos ? L"" : label.substr(tab + 1)});
        if (info.hSubMenu) ReadMenu(info.hSubMenu, false);
    }
}

void MenuAppearance::Apply(HWND owner, bool showIcons) {
    owner_ = owner;
    if (!root_) root_ = GetMenu(owner_);
    if (!root_) return;
    const auto& theme = CurrentTheme();
    const bool dark = theme.dark && !theme.highContrast;
    if ((dark || showIcons) && items_.empty()) ReadMenu(root_, true);
    if (dark) {
        if (!background_) background_ = CreateSolidBrush(theme.background);
    }
    if (dark_ != dark || showIcons_ != showIcons) {
        dark_ = dark;
        showIcons_ = showIcons;
        // Keep the native menu handles, strings, accelerators and command IDs.
        for (size_t i = 0; i < items_.size(); ++i) {
            const auto& item = items_[i];
            const bool ownerDraw = dark || (showIcons && !item.bar);
            MENUITEMINFOW info{};
            info.cbSize = sizeof(info);
            info.fMask = MIIM_FTYPE | MIIM_DATA;
            info.fType = item.type | (ownerDraw ? MFT_OWNERDRAW : 0);
            info.dwItemData = ownerDraw ? i + 1 : 0;
            SetMenuItemInfoW(item.menu, item.position, TRUE, &info);
        }
        MENUINFO style{};
        style.cbSize = sizeof(style);
        style.fMask = MIM_BACKGROUND | MIM_APPLYTOSUBMENUS;
        style.hbrBack = dark ? background_ : nullptr;
        SetMenuInfo(root_, &style);
    }
    DrawMenuBar(owner_);
}

const MenuAppearance::Item* MenuAppearance::At(ULONG_PTR key) const {
    return (dark_ || showIcons_) && key && key <= items_.size() ? &items_[key - 1] : nullptr;
}

HFONT MenuAppearance::Font() {
    const UINT dpi = GetDpiForWindow(owner_);
    if (!font_ || dpi_ != dpi) {
        dpi_ = dpi ? dpi : 96;
        NONCLIENTMETRICSW metrics{};
        metrics.cbSize = sizeof(metrics);
        if (SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, dpi_)) {
            if (HFONT font = CreateFontIndirectW(&metrics.lfMenuFont)) {
                if (font_) DeleteObject(font_);
                font_ = font;
            }
        }
    }
    return font_ ? font_ : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
}

bool MenuAppearance::Measure(MEASUREITEMSTRUCT& measure) {
    if (measure.CtlType != ODT_MENU) return false;
    const auto* item = At(measure.itemData);
    if (!item) return false;
    HDC dc = GetDC(owner_);
    if (!dc) return false;
    const auto oldFont = SelectObject(dc, Font());
    const auto label = CaptionSize(dc, item->caption);
    const auto shortcut = CaptionSize(dc, item->shortcut);
    measure.itemWidth = label.cx + (item->bar ? Px(8) : shortcut.cx + Px(59));
    if (showIcons_ && !item->bar) measure.itemWidth += Px(20);
    measure.itemHeight = std::max(label.cy + Px(item->bar ? 2 : 8),
                                  static_cast<LONG>(Px(item->bar ? 19 : 23)));
    SelectObject(dc, oldFont);
    ReleaseDC(owner_, dc);
    return true;
}

bool MenuAppearance::Draw(const DRAWITEMSTRUCT& draw) {
    if (draw.CtlType != ODT_MENU) return false;
    const auto* item = At(draw.itemData);
    if (!item) return false;
    const auto& theme = CurrentTheme();
    const bool disabled = (draw.itemState & (ODS_DISABLED | ODS_GRAYED)) != 0;
    const bool selected = !disabled && (draw.itemState & (ODS_SELECTED | ODS_HOTLIGHT)) != 0;
    const auto background = dark_ ? (selected ? theme.selection : theme.background)
        : GetSysColor(selected ? COLOR_HIGHLIGHT : COLOR_MENU);
    const auto foreground = dark_ ? (disabled ? theme.muted : selected ? theme.onSelection : theme.text)
        : GetSysColor(disabled ? COLOR_GRAYTEXT : selected ? COLOR_HIGHLIGHTTEXT : COLOR_MENUTEXT);
    const int saved = SaveDC(draw.hDC);
    SelectObject(draw.hDC, Font());
    SetDCBrushColor(draw.hDC, background);
    FillRect(draw.hDC, &draw.rcItem, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    SetTextColor(draw.hDC, foreground);
    SetBkMode(draw.hDC, TRANSPARENT);
    const UINT prefix = draw.itemState & ODS_NOACCEL ? DT_HIDEPREFIX : 0;
    RECT label = draw.rcItem;
    label.left += Px(item->bar ? 5 : showIcons_ ? 44 : 24);
    label.right -= Px(item->bar ? 5 : 22);
    DrawTextW(draw.hDC, item->caption.c_str(), static_cast<int>(item->caption.size()),
              &label, DT_VCENTER | DT_SINGLELINE | DT_LEFT | prefix);
    DrawTextW(draw.hDC, item->shortcut.c_str(), static_cast<int>(item->shortcut.size()),
              &label, DT_VCENTER | DT_SINGLELINE | DT_RIGHT | DT_NOPREFIX);
    if (showIcons_ && item->icon != CommandIcon::None) {
        const LONG left = draw.rcItem.left + Px(24);
        const LONG top = (draw.rcItem.top + draw.rcItem.bottom - Px(16)) / 2;
        CommandIcons::Draw(draw.hDC, item->icon, {left, top, left + Px(16), top + Px(16)}, foreground);
    }
    if (!item->bar && ((draw.itemState & ODS_CHECKED) || item->submenu)) {
        HPEN pen = CreatePen(PS_SOLID, std::max(1, Px(1)), foreground);
        if (pen) {
            const auto prior = SelectObject(draw.hDC, pen);
            const LONG y = (label.top + label.bottom) / 2;
            if (draw.itemState & ODS_CHECKED) {
                const LONG x = draw.rcItem.left + Px(7);
                const POINT check[]{{x, y}, {x + Px(3), y + Px(3)}, {x + Px(9), y - Px(4)}};
                Polyline(draw.hDC, check, ARRAYSIZE(check));
            }
            if (item->submenu) {
                const LONG x = draw.rcItem.right - Px(11);
                const POINT arrow[]{{x, y - Px(4)}, {x + Px(4), y}, {x, y + Px(4)}};
                Polyline(draw.hDC, arrow, ARRAYSIZE(arrow));
            }
            SelectObject(draw.hDC, prior);
            DeleteObject(pen);
        }
    }
    if (saved) RestoreDC(draw.hDC, saved);
    return true;
}

bool MenuAppearance::Mnemonic(WPARAM key, HMENU menu, LRESULT& result) const {
    if (!dark_ && (!showIcons_ || menu == root_)) return false;
    const auto letter = std::towupper(static_cast<wchar_t>(LOWORD(key)));
    int first = -1, next = -1, count = 0;
    bool pastHighlight = false;
    bool known = false;
    for (const auto& item : items_) {
        if (item.menu != menu) continue;
        known = true;
        const auto state = GetMenuState(menu, item.position, MF_BYPOSITION);
        if (!(state & (MF_DISABLED | MF_GRAYED)) && MnemonicLetter(item.caption) == letter) {
            if (!count++) first = item.position;
            if (pastHighlight && next < 0) next = item.position;
        }
        if (state & MF_HILITE) pastHighlight = true;
    }
    result = !count ? MAKELRESULT(0, MNC_IGNORE)
        : count == 1 ? MAKELRESULT(first, MNC_EXECUTE) : MAKELRESULT(next < 0 ? first : next, MNC_SELECT);
    return known;
}
