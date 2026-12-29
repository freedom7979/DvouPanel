#pragma once

#include "Appearance.h"
#include "EditorFont.h"
#include "ExternalTools.h"
#include "FolderViews.h"
#include "History.h"
#include "SvgGallery.h"
#include "ToolbarCommands.h"

#include <windows.h>

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

inline constexpr std::size_t MaximumTabs = 100;
inline constexpr std::size_t MaximumFavorites = 100;

struct PanelSettings {
    std::vector<std::wstring> tabs;
    std::size_t selected = 0;
};

struct Settings {
    std::array<PanelSettings, 2> panels;
    int activePane = 0;
    std::optional<WINDOWPLACEMENT> window;
    bool restoreSession = true;
    bool showHidden = false;
    bool compactView = true;
    bool showMenuIcons = true;
    bool showToolbar = true;
    bool showToolbarCaptions = true;
    SvgBackground svgBackground = SvgBackground::White;
    std::vector<std::string> toolbarCommands = ToolbarCommands::Defaults();
    std::vector<std::wstring> favorites;
    std::vector<std::wstring> commandHistory;
    std::size_t recentFolderLimit = DefaultRecentFolders;
    std::vector<std::wstring> recentFolders;
    std::wstring editor = L"notepad.exe";
    EditorFont editorFont;
    ExternalTool fileComparison;
    ExternalTool folderSynchronization;
    std::wstring language;
    ThemePreferences appearance;
    std::vector<FolderViewRule> folderViews;
};

std::wstring SettingsPath();
Settings LoadSettings();
std::optional<std::size_t> ParseRecentFolderLimit(std::wstring_view value);
HRESULT SaveSettings(const Settings& settings);
HRESULT MoveSettings(const Settings& settings, const std::wstring& chosenPath);
std::wstring FormatAccentColor(COLORREF color);
