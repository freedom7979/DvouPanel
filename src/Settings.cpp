#include "Settings.h"
#include "Localize.h"

#include <algorithm>
#include <cerrno>
#include <cwchar>
#include <limits>
#include <string_view>
#include <utility>

namespace {
constexpr DWORD maxSettingsBytes = 32 * 1024 * 1024;
constexpr std::size_t maxPathLength = 32767;
constexpr std::string_view utf8Bom("\xEF\xBB\xBF");
constexpr wchar_t defaultSettingsName[] = L"DvouPanel.ini";
constexpr wchar_t settingsLinkName[] = L"DvouPanel.settings-path";

std::wstring_view Trim(std::wstring_view text) {
    constexpr std::wstring_view whitespace = L" \t\r";
    const auto first = text.find_first_not_of(whitespace);
    if (first == text.npos) return {};
    return text.substr(first, text.find_last_not_of(whitespace) - first + 1);
}

bool IsKey(std::wstring_view value, std::wstring_view key) {
    return value.size() == key.size() &&
        CompareStringOrdinal(value.data(), static_cast<int>(value.size()),
                             key.data(), static_cast<int>(key.size()), TRUE) == CSTR_EQUAL;
}

std::vector<std::string> ReadToolbarCommands(std::wstring_view value) {
    std::vector<std::string> keys;
    while (!value.empty()) {
        const auto comma = value.find(L',');
        const auto token = Trim(value.substr(0, comma));
        if (token.size() <= 64 && token.find_first_not_of(L"abcdefghijklmnopqrstuvwxyz-0123456789") == token.npos) {
            const std::string key(token.begin(), token.end());
            if (ToolbarCommands::Find(key) && std::find(keys.begin(), keys.end(), key) == keys.end())
                keys.push_back(key);
        }
        value.remove_prefix(comma == value.npos ? value.size() : comma + 1);
    }
    return keys;
}

std::wstring WriteToolbarCommands(const std::vector<std::string>& keys) {
    std::wstring value;
    for (const auto& key : keys) {
        const auto* action = ToolbarCommands::Find(key);
        if (!action) continue;
        if (!value.empty()) value += L',';
        value.append(action->key.begin(), action->key.end());
    }
    return value;
}

ThemeMode ReadThemeMode(std::wstring_view value) {
    if (IsKey(value, L"Light")) return ThemeMode::Light;
    if (IsKey(value, L"Dark")) return ThemeMode::Dark;
    return ThemeMode::System;
}

PCWSTR ThemeModeName(ThemeMode mode) {
    if (mode == ThemeMode::Light) return L"Light";
    if (mode == ThemeMode::Dark) return L"Dark";
    return L"System";
}

SvgBackground ReadSvgBackground(std::wstring_view value) {
    if (IsKey(value, L"Dark")) return SvgBackground::Dark;
    if (IsKey(value, L"Checkerboard")) return SvgBackground::Checkerboard;
    return SvgBackground::White;
}

PCWSTR SvgBackgroundName(SvgBackground background) {
    if (background == SvgBackground::Dark) return L"Dark";
    if (background == SvgBackground::Checkerboard) return L"Checkerboard";
    return L"White";
}

std::optional<COLORREF> ReadAccentColor(std::wstring_view value) {
    if (value.size() != 7 || value.front() != L'#') return std::nullopt;
    unsigned rgb = 0;
    for (const wchar_t c : value.substr(1)) {
        unsigned digit = 0;
        if (c >= L'0' && c <= L'9') digit = c - L'0';
        else if (c >= L'A' && c <= L'F') digit = c - L'A' + 10;
        else if (c >= L'a' && c <= L'f') digit = c - L'a' + 10;
        else return std::nullopt;
        rgb = (rgb << 4) | digit;
    }
    return RGB(rgb >> 16, rgb >> 8, rgb);
}

std::optional<LONG> ReadNumber(std::wstring_view value) {
    if (value.empty() || value.size() > 11) return std::nullopt;
    const std::wstring text(value);
    wchar_t* end = nullptr;
    errno = 0;
    const LONG number = std::wcstol(text.c_str(), &end, 10);
    if (errno == ERANGE || end != text.c_str() + text.size()) return std::nullopt;
    return number;
}

bool ValidPath(std::wstring_view value) {
    return !value.empty() && value.size() <= maxPathLength &&
        value.find_first_of(L"\r\n") == value.npos && value.find(L'\0') == value.npos;
}

std::wstring ModuleDirectory() {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const auto length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (!length) return {};
        if (length < path.size()) {
            path.resize(length);
            const auto directoryEnd = path.find_last_of(L"\\/");
            if (directoryEnd == path.npos) return {};
            path.resize(directoryEnd + 1);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

std::wstring AbsoluteSettingsPath(const std::wstring& chosenPath) {
    std::wstring path(chosenPath);
    std::replace(path.begin(), path.end(), L'/', L'\\');
    if (path.size() >= 8 && IsKey(std::wstring_view(path).substr(0, 8), L"\\\\?\\UNC\\"))
        path = L"\\\\" + path.substr(8);
    else if (path.rfind(L"\\\\?\\", 0) == 0) path.erase(0, 4);
    if (!ValidPath(path) || path.find_first_of(L"\"<>|*?\t") != path.npos || path.back() == L'\\')
        return {};

    const bool drive = path.size() > 3 && path[1] == L':' && path[2] == L'\\' &&
        ((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) &&
        path.find(L':', 2) == path.npos;
    const bool share = path.rfind(L"\\\\", 0) == 0 && path.rfind(L"\\\\.\\", 0) != 0 &&
        path.find(L':') == path.npos;
    if (!drive && !share) return {};
    if (share) {
        const auto serverEnd = path.find(L'\\', 2);
        const auto shareEnd = serverEnd == path.npos ? path.npos : path.find(L'\\', serverEnd + 1);
        if (serverEnd == 2 || shareEnd == path.npos || shareEnd == serverEnd + 1) return {};
    }

    const DWORD needed = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
    if (!needed || needed > maxPathLength + 1) return {};
    std::wstring absolute(needed, L'\0');
    const DWORD used = GetFullPathNameW(path.c_str(), needed, absolute.data(), nullptr);
    if (!used || used >= needed || absolute[used - 1] == L'\\') return {};
    absolute.resize(used);
    return absolute;
}

std::wstring FilesystemPath(const std::wstring& path) {
    if (path.size() < MAX_PATH || path.rfind(L"\\\\?\\", 0) == 0) return path;
    if (path.rfind(L"\\\\", 0) == 0) return L"\\\\?\\UNC\\" + path.substr(2);
    return L"\\\\?\\" + path;
}

template<std::size_t Limit>
void ReadPath(std::array<std::wstring, Limit>& paths, std::wstring_view key,
              std::wstring_view prefix, std::wstring_view value) {
    if (key.size() <= prefix.size() || !IsKey(key.substr(0, prefix.size()), prefix)) return;
    const auto index = ReadNumber(key.substr(prefix.size()));
    if (index && *index > 0 && static_cast<std::size_t>(*index) <= Limit && ValidPath(value))
        paths[*index - 1] = value;
}

std::wstring ReadText(const std::wstring& path) {
    HANDLE file = CreateFileW(FilesystemPath(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};
    LARGE_INTEGER size{};
    std::string bytes;
    DWORD read = 0;
    if (GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart <= maxSettingsBytes) {
        bytes.resize(static_cast<std::size_t>(size.QuadPart));
        if (!ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr))
            read = 0;
    }
    CloseHandle(file);
    std::string_view utf8(bytes.data(), read);
    if (utf8.substr(0, utf8Bom.size()) == utf8Bom) utf8.remove_prefix(utf8Bom.size());
    if (utf8.empty()) return {};

    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(),
                                          static_cast<int>(utf8.size()), nullptr, 0);
    if (!length) return {};
    std::wstring text(length, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()),
                        text.data(), length);
    return text;
}

std::optional<WINDOWPLACEMENT> ReadPlacement(
    const std::array<std::optional<LONG>, 5>& values) {
    const auto& [left, top, width, height, maximized] = values;
    if (!left || !top || !width || !height || *width <= 0 || *height <= 0) return std::nullopt;
    const auto right = static_cast<long long>(*left) + *width;
    const auto bottom = static_cast<long long>(*top) + *height;
    if (right > (std::numeric_limits<LONG>::max)() || bottom > (std::numeric_limits<LONG>::max)())
        return std::nullopt;
    WINDOWPLACEMENT placement{};
    placement.length = sizeof(placement);
    placement.showCmd = maximized == 1 ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
    placement.ptMinPosition = {-1, -1};
    placement.ptMaxPosition = {-1, -1};
    placement.rcNormalPosition = {*left, *top, static_cast<LONG>(right), static_cast<LONG>(bottom)};
    return placement;
}

constexpr std::array<std::wstring_view, 5> placementKeys{
    L"Left", L"Top", L"Width", L"Height", L"Maximized"
};
constexpr std::array<std::wstring_view, 2> panelKeys{L"Left", L"Right"};

void AppendEntry(std::wstring& content, std::wstring_view key, std::wstring_view value) {
    content += key;
    content += L'=';
    content += value;
    content += L"\r\n";
}

void AppendHistory(std::wstring& content, std::wstring_view section, const std::wstring& prefix,
                   const std::vector<std::wstring>& history, std::size_t limit) {
    content += L"\r\n[";
    content += section;
    content += L"]\r\n";
    std::size_t position = 1;
    for (const auto& entry : history) {
        if (position > limit) break;
        if (ValidHistoryEntry(entry)) AppendEntry(content, prefix + std::to_wstring(position++), entry);
    }
}

HRESULT StageText(const std::wstring& path, const std::wstring& text, std::wstring& temporary) {
    const auto textLength = static_cast<int>(text.size());
    const int byteCount = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(),
                                              textLength, nullptr, 0, nullptr, nullptr);
    if (!byteCount) return HRESULT_FROM_WIN32(GetLastError());
    if (static_cast<std::size_t>(byteCount) > maxSettingsBytes - utf8Bom.size())
        return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    std::string bytes(utf8Bom);
    bytes.resize(utf8Bom.size() + byteCount);
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), textLength,
                             bytes.data() + utf8Bom.size(), byteCount, nullptr, nullptr))
        return HRESULT_FROM_WIN32(GetLastError());

    GUID id{};
    const HRESULT result = CoCreateGuid(&id);
    if (FAILED(result)) return result;
    wchar_t suffix[40]{};
    StringFromGUID2(id, suffix, ARRAYSIZE(suffix));
    temporary = path.substr(0, path.find_last_of(L"\\/") + 1) + L"~DvouPanel-" + suffix + L".tmp";
    HANDLE file = CreateFileW(FilesystemPath(temporary).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return HRESULT_FROM_WIN32(GetLastError());
    const auto length = static_cast<DWORD>(bytes.size());
    DWORD written = 0;
    DWORD error = ERROR_SUCCESS;
    if (!WriteFile(file, bytes.data(), length, &written, nullptr)) error = GetLastError();
    else if (written != length) error = ERROR_WRITE_FAULT;
    else if (!FlushFileBuffers(file)) error = GetLastError();
    CloseHandle(file);

    if (error) DeleteFileW(FilesystemPath(temporary).c_str());
    return HRESULT_FROM_WIN32(error);
}

HRESULT PublishText(const std::wstring& temporary, const std::wstring& path) {
    if (MoveFileExW(FilesystemPath(temporary).c_str(), FilesystemPath(path).c_str(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return S_OK;
    const DWORD error = GetLastError();
    DeleteFileW(FilesystemPath(temporary).c_str());
    return HRESULT_FROM_WIN32(error);
}

HRESULT WriteText(const std::wstring& path, const std::wstring& text) {
    std::wstring temporary;
    const HRESULT staged = StageText(path, text, temporary);
    return FAILED(staged) ? staged : PublishText(temporary, path);
}
}

std::wstring SettingsPath() {
    const auto directory = ModuleDirectory();
    if (directory.empty()) return {};
    const auto settingsLink = directory + settingsLinkName;
    auto stored = ReadText(settingsLink);
    while (!stored.empty() && (stored.back() == L'\r' || stored.back() == L'\n')) stored.pop_back();
    auto chosen = AbsoluteSettingsPath(stored);
    if (chosen.empty() || IsKey(chosen, AbsoluteSettingsPath(settingsLink)))
        return directory + defaultSettingsName;
    return chosen;
}

std::wstring FormatAccentColor(COLORREF color) {
    wchar_t result[8]{};
    swprintf_s(result, L"#%02X%02X%02X", static_cast<unsigned>(GetRValue(color)),
               static_cast<unsigned>(GetGValue(color)), static_cast<unsigned>(GetBValue(color)));
    return result;
}

std::optional<std::size_t> ParseRecentFolderLimit(std::wstring_view value) {
    if (value.find_first_not_of(L"0123456789") != value.npos) return {};
    const auto number = ReadNumber(value);
    if (!number || static_cast<std::size_t>(*number) > MaximumRecentFolders) return {};
    return static_cast<std::size_t>(*number);
}

Settings LoadSettings() {
    Settings settings;
    const auto path = SettingsPath();
    if (path.empty()) return settings;
    const auto text = ReadText(path);
    std::wstring_view remaining(text), section;
    std::array<std::array<std::wstring, MaximumTabs>, 2> tabs;
    std::array<std::wstring, MaximumFavorites> favorites;
    std::array<std::wstring, MaximumCommandHistory> commandHistory;
    std::array<std::wstring, MaximumRecentFolders> recentFolders;
    std::array<std::optional<LONG>, placementKeys.size()> placement;
    std::array<LONG, 2> selected{1, 1};
    while (!remaining.empty()) {
        const auto end = remaining.find(L'\n');
        auto rawLine = remaining.substr(0, end);
        const auto line = Trim(rawLine);
        remaining.remove_prefix(end == remaining.npos ? remaining.size() : end + 1);
        if (line.empty() || line.front() == L';' || line.front() == L'#') continue;
        if (line.front() == L'[' && line.back() == L']') {
            section = Trim(line.substr(1, line.size() - 2));
            continue;
        }
        const auto separator = line.find(L'=');
        if (separator == line.npos) continue;
        const auto key = Trim(line.substr(0, separator));
        const auto writtenValue = Trim(line.substr(separator + 1));
        auto value = writtenValue;
        if (value.size() >= 2 && value.front() == L'"' && value.back() == L'"')
            value = value.substr(1, value.size() - 2);
        if (IsKey(section, L"General")) {
            if (IsKey(key, L"RestoreSession")) settings.restoreSession = value != L"0";
            else if (IsKey(key, L"ShowHidden")) settings.showHidden = value == L"1";
            else if (IsKey(key, L"CompactView")) settings.compactView = value == L"1";
            else if (IsKey(key, L"ShowMenuIcons")) settings.showMenuIcons = value == L"1";
            else if (IsKey(key, L"ShowToolbar")) settings.showToolbar = value == L"1";
            else if (IsKey(key, L"ShowToolbarCaptions")) settings.showToolbarCaptions = value != L"0";
            else if (IsKey(key, L"ToolbarCommands")) settings.toolbarCommands = ReadToolbarCommands(value);
            else if (IsKey(key, L"SvgBackground")) settings.svgBackground = ReadSvgBackground(value);
            else if (IsKey(key, L"RecentFolderLimit"))
                settings.recentFolderLimit = ParseRecentFolderLimit(value).value_or(DefaultRecentFolders);
            else if (IsKey(key, L"ActivePane")) settings.activePane = IsKey(value, L"Right") ? 1 : 0;
            else if (IsKey(key, L"Editor") && ValidPath(value)) settings.editor = value;
            else if (IsKey(key, L"EditorFontFace") && value.size() < LF_FACESIZE &&
                     (value.empty() || ValidPath(value))) settings.editorFont.face = value;
            else if (IsKey(key, L"EditorFontPoints")) {
                const auto points = ReadNumber(value);
                if (points && (*points == 0 || (*points >= MinimumEditorFontPoints && *points <= MaximumEditorFontPoints)))
                    settings.editorFont.points = static_cast<int>(*points);
            }
            else if (IsKey(key, L"FileCompareProgram") && ValidPath(value)) settings.fileComparison.program = value;
            else if (IsKey(key, L"FileCompareArguments") && ValidPath(writtenValue))
                settings.fileComparison.arguments = writtenValue;
            else if (IsKey(key, L"FolderSyncProgram") && ValidPath(value)) settings.folderSynchronization.program = value;
            else if (IsKey(key, L"FolderSyncArguments") && ValidPath(writtenValue))
                settings.folderSynchronization.arguments = writtenValue;
            else if (IsKey(key, L"Language") && (value.empty() || IsLanguageCode(value))) settings.language = value;
            else if (IsKey(key, L"ThemeMode")) settings.appearance.mode = ReadThemeMode(value);
            else if (IsKey(key, L"AccentColor")) settings.appearance.accent = ReadAccentColor(value);
        } else if (IsKey(section, L"Window")) {
            for (std::size_t i = 0; i < placementKeys.size(); ++i)
                if (IsKey(key, placementKeys[i])) placement[i] = ReadNumber(value);
        } else if (IsKey(section, L"Favorites")) {
            ReadPath(favorites, key, L"Path", value);
        } else if (IsKey(section, L"CommandHistory") || IsKey(section, L"RecentFolders")) {
            // Replay exactly what was saved, including quotes and whitespace inside commands.
            if (rawLine.back() == L'\r') rawLine.remove_suffix(1);
            const auto entry = rawLine.substr(rawLine.find(L'=') + 1);
            if (IsKey(section, L"CommandHistory")) ReadPath(commandHistory, key, L"Entry", entry);
            else ReadPath(recentFolders, key, L"Path", entry);
        } else if (IsKey(section, L"FolderViews")) {
            const auto style = ParseFolderViewKey(key);
            if (style && ValidPath(value)) RememberFolderView(settings.folderViews, std::wstring(value), *style);
        } else {
            for (std::size_t i = 0; i < panelKeys.size(); ++i) {
                if (!IsKey(section, panelKeys[i])) continue;
                if (IsKey(key, L"Selected")) selected[i] = ReadNumber(value).value_or(1);
                else ReadPath(tabs[i], key, L"Tab", value);
            }
        }
    }
    settings.window = ReadPlacement(placement);
    for (std::size_t i = 0; i < tabs.size(); ++i) {
        auto& panel = settings.panels[i];
        for (std::size_t j = 0; j < tabs[i].size(); ++j) {
            if (tabs[i][j].empty()) continue;
            if (selected[i] == static_cast<LONG>(j + 1)) panel.selected = panel.tabs.size();
            panel.tabs.push_back(std::move(tabs[i][j]));
        }
    }
    for (auto& favorite : favorites)
        if (!favorite.empty()) settings.favorites.push_back(std::move(favorite));
    for (auto i = commandHistory.rbegin(); i != commandHistory.rend(); ++i)
        RememberCommand(settings.commandHistory, *i);
    if (settings.recentFolderLimit) {
        for (auto i = recentFolders.rbegin(); i != recentFolders.rend(); ++i)
            RememberRecentFolder(settings.recentFolders, *i, settings.recentFolderLimit);
    }
    return settings;
}

namespace {
HRESULT SaveSettingsTo(const Settings& settings, const std::wstring& path) {
    if (path.empty()) return HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
    std::wstring text = L"[General]\r\n";
    AppendEntry(text, L"RestoreSession", settings.restoreSession ? L"1" : L"0");
    AppendEntry(text, L"ShowHidden", settings.showHidden ? L"1" : L"0");
    AppendEntry(text, L"CompactView", settings.compactView ? L"1" : L"0");
    AppendEntry(text, L"ShowMenuIcons", settings.showMenuIcons ? L"1" : L"0");
    AppendEntry(text, L"ShowToolbar", settings.showToolbar ? L"1" : L"0");
    AppendEntry(text, L"ShowToolbarCaptions", settings.showToolbarCaptions ? L"1" : L"0");
    AppendEntry(text, L"ToolbarCommands", WriteToolbarCommands(settings.toolbarCommands));
    AppendEntry(text, L"SvgBackground", SvgBackgroundName(settings.svgBackground));
    const auto recentFolderLimit = (std::min)(settings.recentFolderLimit, MaximumRecentFolders);
    AppendEntry(text, L"RecentFolderLimit", std::to_wstring(recentFolderLimit));
    AppendEntry(text, L"ActivePane", settings.activePane == 1 ? L"Right" : L"Left");
    AppendEntry(text, L"Editor", ValidPath(settings.editor) ? settings.editor : L"notepad.exe");
    const auto& editorFont = settings.editorFont;
    AppendEntry(text, L"EditorFontFace", editorFont.face.size() < LF_FACESIZE && ValidPath(editorFont.face)
        ? editorFont.face : L"");
    AppendEntry(text, L"EditorFontPoints", std::to_wstring(
        editorFont.points >= MinimumEditorFontPoints && editorFont.points <= MaximumEditorFontPoints ? editorFont.points : 0));
    AppendEntry(text, L"FileCompareProgram", ValidPath(settings.fileComparison.program)
        ? settings.fileComparison.program : L"");
    AppendEntry(text, L"FileCompareArguments", ValidPath(settings.fileComparison.arguments)
        ? settings.fileComparison.arguments : L"");
    AppendEntry(text, L"FolderSyncProgram", ValidPath(settings.folderSynchronization.program)
        ? settings.folderSynchronization.program : L"");
    AppendEntry(text, L"FolderSyncArguments", ValidPath(settings.folderSynchronization.arguments)
        ? settings.folderSynchronization.arguments : L"");
    AppendEntry(text, L"Language", IsLanguageCode(settings.language) ? settings.language : L"");
    AppendEntry(text, L"ThemeMode", ThemeModeName(settings.appearance.mode));
    AppendEntry(text, L"AccentColor", settings.appearance.accent
        ? FormatAccentColor(*settings.appearance.accent) : L"System");

    if (settings.window) {
        text += L"\r\n[Window]\r\n";
        const auto& placement = *settings.window;
        const auto& bounds = placement.rcNormalPosition;
        const bool maximized = placement.showCmd == SW_SHOWMAXIMIZED ||
            (placement.showCmd == SW_SHOWMINIMIZED && (placement.flags & WPF_RESTORETOMAXIMIZED));
        const long long values[]{bounds.left, bounds.top,
            static_cast<long long>(bounds.right) - bounds.left,
            static_cast<long long>(bounds.bottom) - bounds.top, maximized};
        for (std::size_t i = 0; i < placementKeys.size(); ++i)
            AppendEntry(text, placementKeys[i], std::to_wstring(values[i]));
    }
    for (std::size_t i = 0; i < settings.panels.size(); ++i) {
        const auto& panel = settings.panels[i];
        text += L"\r\n[";
        text += panelKeys[i];
        text += L"]\r\n";
        const auto size = (std::min)(panel.tabs.size(), MaximumTabs);
        AppendEntry(text, L"Selected", std::to_wstring(panel.selected < size ? panel.selected + 1 : 1));
        for (std::size_t j = 0; j < size; ++j)
            if (ValidPath(panel.tabs[j])) AppendEntry(text, L"Tab" + std::to_wstring(j + 1), panel.tabs[j]);
    }
    text += L"\r\n[Favorites]\r\n";
    const auto size = (std::min)(settings.favorites.size(), MaximumFavorites);
    for (std::size_t i = 0; i < size; ++i)
        if (ValidPath(settings.favorites[i]))
            AppendEntry(text, L"Path" + std::to_wstring(i + 1), settings.favorites[i]);
    AppendHistory(text, L"CommandHistory", L"Entry", settings.commandHistory, MaximumCommandHistory);
    if (recentFolderLimit)
        AppendHistory(text, L"RecentFolders", L"Path", settings.recentFolders, recentFolderLimit);
    text += L"\r\n[FolderViews]\r\n";
    for (const auto& rule : settings.folderViews)
        if (ValidPath(rule.folder)) AppendEntry(text, FolderViewKey(rule.style), rule.folder);
    return WriteText(path, text);
}
}

HRESULT SaveSettings(const Settings& settings) {
    return SaveSettingsTo(settings, SettingsPath());
}

HRESULT MoveSettings(const Settings& settings, const std::wstring& chosenPath) {
    const auto directory = ModuleDirectory();
    if (directory.empty()) return HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
    const auto destination = AbsoluteSettingsPath(chosenPath);
    const auto linkPath = directory + settingsLinkName;
    if (destination.empty() || IsKey(destination, AbsoluteSettingsPath(linkPath)))
        return HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME);
    if (IsKey(destination, AbsoluteSettingsPath(SettingsPath())))
        return SaveSettingsTo(settings, destination);

    // Prepare the portable location marker before writing the new destination.
    // Keep the previous settings file available until the new marker is published.
    const bool useDefault = IsKey(destination, AbsoluteSettingsPath(directory + defaultSettingsName));
    std::wstring pendingLink;
    HRESULT result = StageText(linkPath, useDefault ? L"default\r\n" : destination + L"\r\n",
                               pendingLink);
    if (FAILED(result)) return result;
    result = SaveSettingsTo(settings, destination);
    if (FAILED(result)) {
        DeleteFileW(FilesystemPath(pendingLink).c_str());
        return result;
    }
    return PublishText(pendingLink, linkPath);
}
