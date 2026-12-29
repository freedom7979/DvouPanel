#pragma once

#include <windows.h>
#include "resource.h"

class DialogIcon {
public:
    DialogIcon() = default;
    DialogIcon(const DialogIcon&) = delete;
    DialogIcon& operator=(const DialogIcon&) = delete;

    ~DialogIcon() {
        if (small_) DestroyIcon(small_);
        if (large_) DestroyIcon(large_);
    }

    void Apply(HWND dialog, UINT dpi = 0) {
        if (!dpi) dpi = GetDpiForWindow(dialog);
        if (!dpi) dpi = 96;
        if (dpi == dpi_) return;
        Set(dialog, ICON_SMALL, SM_CXSMICON, SM_CYSMICON, dpi, small_);
        Set(dialog, ICON_BIG, SM_CXICON, SM_CYICON, dpi, large_);
        dpi_ = dpi;
    }

private:
    static void Set(HWND dialog, WPARAM slot, int width, int height, UINT dpi, HICON& owned) {
        const auto icon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),
            MAKEINTRESOURCEW(IDI_DVOUPANEL), IMAGE_ICON, GetSystemMetricsForDpi(width, dpi),
            GetSystemMetricsForDpi(height, dpi), 0));
        if (!icon) return;
        SendMessageW(dialog, WM_SETICON, slot, reinterpret_cast<LPARAM>(icon));
        if (owned) DestroyIcon(owned);
        owned = icon;
    }

    HICON small_ = nullptr, large_ = nullptr;
    UINT dpi_ = 0;
};
