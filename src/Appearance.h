#pragma once

#include <windows.h>

#include <optional>

enum class ThemeMode { System, Light, Dark };
enum class PaneButtonGlyph { Caption, DownArrow };

struct ThemePreferences {
    ThemeMode mode = ThemeMode::System;
    std::optional<COLORREF> accent;
};

struct ThemePalette {
    bool dark;
    bool highContrast;
    COLORREF background, surface, text, muted, border;
    COLORREF accent, accentText, selection, onSelection;
};

inline constexpr UINT AppearanceChanged = WM_APP + 12;

ThemePalette ResolveTheme(const ThemePreferences& preferences);
const ThemePalette& CurrentTheme();
bool SetCurrentTheme(const ThemePalette& palette);
void WatchSystemAppearance(HWND main);
void StopWatchingSystemAppearance();
bool IsAppearanceChange(UINT message, LPARAM lParam);

void ThemeWindow(HWND window);
void ThemeControls(HWND parent);
HBRUSH ThemeBackgroundBrush();
HBRUSH ThemeColorControl(HDC dc, HWND control, UINT message,
                        std::optional<COLORREF> textOverride = {});
void DrawPaneButton(const DRAWITEMSTRUCT& draw, UINT dpi, PaneButtonGlyph glyph);
