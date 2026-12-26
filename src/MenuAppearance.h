#pragma once

#include "CommandIcons.h"

#include <windows.h>

#include <string>
#include <vector>

class MenuAppearance {
public:
    MenuAppearance() = default;
    ~MenuAppearance();
    MenuAppearance(const MenuAppearance&) = delete;
    MenuAppearance& operator=(const MenuAppearance&) = delete;
    void Apply(HWND owner, bool showIcons);
    bool Measure(MEASUREITEMSTRUCT& measure);
    bool Draw(const DRAWITEMSTRUCT& draw);
    bool Mnemonic(WPARAM key, HMENU menu, LRESULT& result) const;

private:
    struct Item {
        HMENU menu;
        UINT position, type;
        bool bar, submenu;
        CommandIcon icon;
        std::wstring caption, shortcut;
    };

    void ReadMenu(HMENU menu, bool bar);
    const Item* At(ULONG_PTR key) const;
    HFONT Font();
    int Px(int units) const { return MulDiv(units, dpi_, 96); }

    HWND owner_ = nullptr;
    HMENU root_ = nullptr;
    HBRUSH background_ = nullptr;
    HFONT font_ = nullptr;
    UINT dpi_ = 96;
    bool dark_ = false;
    bool showIcons_ = false;
    std::vector<Item> items_;
};
