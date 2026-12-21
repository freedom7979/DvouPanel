#pragma once

#include <windows.h>

#include <algorithm>

namespace DialogDpi {

inline HFONT PointFont(UINT dpi, int points, PCWSTR face) {
    LOGFONTW definition{};
    definition.lfHeight = -MulDiv(points, dpi, 72);
    lstrcpynW(definition.lfFaceName, face, LF_FACESIZE);
    return CreateFontIndirectW(&definition);
}

inline void ApplyBounds(HWND dialog, const RECT& bounds) {
    SetWindowPos(dialog, nullptr, bounds.left, bounds.top, bounds.right - bounds.left,
                 bounds.bottom - bounds.top, SWP_NOZORDER | SWP_NOACTIVATE);
}

inline void CenterOnOwner(HWND dialog, HWND owner, int width, int height) {
    const HWND reference = IsWindow(owner) ? owner : dialog;
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (!GetMonitorInfoW(MonitorFromWindow(reference, MONITOR_DEFAULTTONEAREST), &monitor)) return;
    const UINT dpi = GetDpiForWindow(reference);
    const RECT& work = monitor.rcWork;
    const LONG scaledWidth = std::min<LONG>(MulDiv(width, dpi, 96), work.right - work.left);
    const LONG scaledHeight = std::min<LONG>(MulDiv(height, dpi, 96), work.bottom - work.top);
    const LONG left = work.left + (work.right - work.left - scaledWidth) / 2;
    const LONG top = work.top + (work.bottom - work.top - scaledHeight) / 2;
    ApplyBounds(dialog, {left, top, left + scaledWidth, top + scaledHeight});
}

}
