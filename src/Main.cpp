#include "Appearance.h"
#include "CommandHistoryDialog.h"
#include "CommandLine.h"
#include "CommandToolbar.h"
#include "Commands.h"
#include "Compare.h"
#include "EditorFont.h"
#include "EnteredPath.h"
#include "FileActions.h"
#include "FolderViews.h"
#include "History.h"
#include "Localize.h"
#include "LocationInput.h"
#include "MenuAppearance.h"
#include "PanelClipboard.h"
#include "PanelCompare.h"
#include "PanelSelection.h"
#include "Pane.h"
#include "PathBar.h"
#include "Places.h"
#include "Registry.h"
#include "RegistryPane.h"
#include "RegistrySearch.h"
#include "Search.h"
#include "Settings.h"
#include "SvgGallery.h"
#include "Sync.h"
#include "TabInput.h"
#include "ToolbarEditor.h"
#include "Transfer.h"
#include "TransferQueueView.h"
#include "ViewEditor.h"
#include "Viewer.h"
#include "resource.h"

#include <commctrl.h>
#include <commdlg.h>
#include <pathcch.h>
#include <shellapi.h>
#include <sherrors.h>
#include <algorithm>
#include <array>
#include <cwchar>
#include <memory>
#include <sstream>
#include <string_view>

namespace {
using namespace Commands;

constexpr wchar_t windowClass[] = L"DvouPanel.Main";
constexpr UINT navigationChanged = WM_APP + 1;
constexpr UINT locationChosen = WM_APP + 2;
constexpr UINT tabReordered = WM_APP + 3;
constexpr UINT tabMiddleClosed = WM_APP + 4;
constexpr UINT recentFoldersRequested = WM_APP + 5;
constexpr UINT toolbarOverflowRequested = WM_APP + 6;
constexpr UINT transferQueueChanged = WM_APP + 7;
constexpr UINT_PTR filterTimer = 15;
constexpr UINT_PTR windowsCompactTimer = 17;
constexpr FolderViewStyle viewStyles[]{FolderViewStyle::ExtraLarge, FolderViewStyle::Large,
    FolderViewStyle::Medium, FolderViewStyle::Small, FolderViewStyle::List, FolderViewStyle::Details,
    FolderViewStyle::Tiles, FolderViewStyle::Content};
static_assert(ARRAYSIZE(viewStyles) == ViewContent - ViewExtraLarge + 1);

int SelectionShortcut(WPARAM key, bool ctrl, bool alt, bool shift) {
    if (shift) return !ctrl && !alt && key == VK_F2 ? CompareFolders : 0;
    if (ctrl && alt) return 0;
    if (key == VK_ADD) return ctrl ? SelectAll : alt ? SelectByExtension : SelectGroup;
    if (key == VK_SUBTRACT && !alt) return ctrl ? DeselectAll : DeselectGroup;
    if (!ctrl && !alt && key == VK_MULTIPLY) return InvertSelection;
    if (!ctrl && !alt && key == VK_DIVIDE) return RestoreSelection;
    return 0;
}

std::wstring WindowText(HWND window) {
    std::wstring text(GetWindowTextLengthW(window) + 1, L'\0');
    const int count = GetWindowTextW(window, text.data(), static_cast<int>(text.size()));
    text.resize(count);
    return text;
}

std::wstring SystemError(HRESULT result) {
    wchar_t* message = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                   FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, result, LocalizedSystemMessageLanguage(),
                   reinterpret_cast<wchar_t*>(&message), 0, nullptr);
    std::wstring text = message ? message : L"";
    LocalFree(message);
    const auto last = text.find_last_not_of(L" \r\n\t");
    if (last == std::wstring::npos) text.clear();
    else text.resize(last + 1);
    if (text.empty()) {
        wchar_t code[20];
        swprintf_s(code, L"0x%08lX", static_cast<unsigned long>(result));
        text = code;
    }
    return text;
}

std::wstring StartFolder(REFKNOWNFOLDERID id) {
    PWSTR path = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, 0, nullptr, &path))) return ComputerFolder;
    std::wstring folder(path);
    CoTaskMemFree(path);
    return folder;
}

bool IsEditing(HWND window) {
    wchar_t name[64] = {};
    GetClassNameW(window, name, ARRAYSIZE(name));
    return !_wcsicmp(name, L"Edit") || !_wcsnicmp(name, L"RichEdit", 8);
}

std::wstring FileFilter(PCWSTR label, PCWSTR pattern) {
    std::wstring filter(label);
    filter.push_back(L'\0');
    filter += pattern;
    filter.append(2, L'\0');
    return filter;
}

void BrowseProgram(HWND dialog, int field) {
    std::wstring path(32768, L'\0');
    const auto current = WindowText(GetDlgItem(dialog, field));
    if (current.size() < path.size()) std::copy(current.begin(), current.end(), path.begin());
    OPENFILENAMEW picker{};
    picker.lStructSize = sizeof(picker);
    picker.hwndOwner = dialog;
    const auto filter = FileFilter(L10n(L"Programs (*.exe)"), L"*.exe");
    picker.lpstrFilter = filter.c_str();
    picker.lpstrFile = path.data();
    picker.nMaxFile = static_cast<DWORD>(path.size());
    picker.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&picker)) SetDlgItemTextW(dialog, field, path.c_str());
}

struct SettingsPrompt {
    Settings values;
    std::wstring path;
    std::vector<LanguageChoice> languages;
    COLORREF customAccent{};
    std::array<COLORREF, 16> customColors{};
};

constexpr std::array themeModes{ThemeMode::System, ThemeMode::Light, ThemeMode::Dark};

void ApplyDialogAppearance(HWND dialog) {
    ThemeWindow(dialog);
    ThemeControls(dialog);
    RedrawWindow(dialog, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

struct ExternalToolsPrompt {
    ExternalTool comparison, synchronization;
};

INT_PTR CALLBACK ExternalToolsDialog(HWND dialog, UINT msg, WPARAM w, LPARAM l) {
    auto* prompt = reinterpret_cast<ExternalToolsPrompt*>(GetWindowLongPtrW(dialog, DWLP_USER));
    if (msg >= WM_CTLCOLORMSGBOX && msg <= WM_CTLCOLORSTATIC)
        return reinterpret_cast<INT_PTR>(ThemeColorControl(reinterpret_cast<HDC>(w),
                                                          reinterpret_cast<HWND>(l), msg));
    if (msg == AppearanceChanged) {
        ApplyDialogAppearance(dialog);
        return TRUE;
    }
    if (msg == WM_INITDIALOG) {
        prompt = reinterpret_cast<ExternalToolsPrompt*>(l);
        SetWindowLongPtrW(dialog, DWLP_USER, reinterpret_cast<LONG_PTR>(prompt));
        LocalizeDialog(dialog);
        for (const int field : {IDC_COMPARE_PROGRAM, IDC_SYNC_PROGRAM, IDC_COMPARE_ARGUMENTS, IDC_SYNC_ARGUMENTS})
            SendDlgItemMessageW(dialog, field, EM_SETLIMITTEXT, 32767, 0);
        SetDlgItemTextW(dialog, IDC_COMPARE_PROGRAM, prompt->comparison.program.c_str());
        SetDlgItemTextW(dialog, IDC_COMPARE_ARGUMENTS, prompt->comparison.arguments.c_str());
        SetDlgItemTextW(dialog, IDC_SYNC_PROGRAM, prompt->synchronization.program.c_str());
        SetDlgItemTextW(dialog, IDC_SYNC_ARGUMENTS, prompt->synchronization.arguments.c_str());
        ApplyDialogAppearance(dialog);
        return TRUE;
    }
    if (msg != WM_COMMAND || !prompt) return FALSE;
    const auto command = LOWORD(w);
    if (command == IDC_BROWSE_COMPARE_PROGRAM || command == IDC_BROWSE_SYNC_PROGRAM) {
        BrowseProgram(dialog, command == IDC_BROWSE_COMPARE_PROGRAM ? IDC_COMPARE_PROGRAM : IDC_SYNC_PROGRAM);
        return TRUE;
    }
    if (command == IDCANCEL) {
        EndDialog(dialog, IDCANCEL);
        return TRUE;
    }
    if (command != IDOK) return FALSE;
    const auto read = [dialog](int program, int arguments) {
        ExternalTool tool{WindowText(GetDlgItem(dialog, program)), WindowText(GetDlgItem(dialog, arguments))};
        const auto first = tool.program.find_first_not_of(L" \t");
        if (first == tool.program.npos) tool.program.clear();
        else tool.program = tool.program.substr(first, tool.program.find_last_not_of(L" \t") - first + 1);
        return tool;
    };
    auto comparison = read(IDC_COMPARE_PROGRAM, IDC_COMPARE_ARGUMENTS);
    auto synchronization = read(IDC_SYNC_PROGRAM, IDC_SYNC_ARGUMENTS);
    if (FAILED(ValidateExternalTool(comparison)) || FAILED(ValidateExternalTool(synchronization))) {
        MessageBoxW(dialog,
            L10n(L"Enter a full path to an .exe file. In the arguments, use both {left} and {right} or leave both out."),
            L10n(L"External tools"), MB_OK | MB_ICONWARNING);
        return TRUE;
    }
    prompt->comparison = std::move(comparison);
    prompt->synchronization = std::move(synchronization);
    EndDialog(dialog, IDOK);
    return TRUE;
}

void UpdateAccentSetting(HWND dialog, const SettingsPrompt& prompt) {
    const bool automatic = IsDlgButtonChecked(dialog, IDC_SYSTEM_ACCENT) == BST_CHECKED;
    EnableWindow(GetDlgItem(dialog, IDC_PICK_ACCENT), !automatic);
    const auto color = automatic ? ResolveTheme(ThemePreferences{}).accent : prompt.customAccent;
    SetDlgItemTextW(dialog, IDC_ACCENT_VALUE, FormatAccentColor(color).c_str());
}

void BrowseAccent(HWND dialog, SettingsPrompt& prompt) {
    CHOOSECOLORW picker{};
    picker.lStructSize = sizeof(picker);
    picker.hwndOwner = dialog;
    picker.rgbResult = prompt.customAccent;
    picker.lpCustColors = prompt.customColors.data();
    picker.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (ChooseColorW(&picker)) {
        prompt.customAccent = picker.rgbResult;
        UpdateAccentSetting(dialog, prompt);
    }
}

void BrowseSettings(HWND dialog, SettingsPrompt& prompt) {
    std::wstring path(32768, L'\0');
    if (prompt.path.size() < path.size())
        std::copy(prompt.path.begin(), prompt.path.end(), path.begin());
    OPENFILENAMEW picker{};
    picker.lStructSize = sizeof(picker);
    picker.hwndOwner = dialog;
    const auto filter = FileFilter(L10n(L"Settings files (*.ini)"), L"*.ini");
    picker.lpstrFilter = filter.c_str();
    picker.lpstrTitle = L10n(L"Choose the settings file");
    picker.lpstrFile = path.data();
    picker.nMaxFile = static_cast<DWORD>(path.size());
    picker.lpstrDefExt = L"ini";
    picker.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_OVERWRITEPROMPT;
    if (GetSaveFileNameW(&picker)) {
        prompt.path = path.c_str();
        SetDlgItemTextW(dialog, IDC_SETTINGS_PATH, prompt.path.c_str());
    }
}

void ShowEditorFontSetting(HWND dialog, const EditorFont& font) {
    std::wstring description = EditorFonts::Face(font, L10n(L"Default"));
    if (font.points) description += L", " + std::to_wstring(font.points) + L" pt";
    SetDlgItemTextW(dialog, IDC_EDITOR_FONT_VALUE, description.c_str());
    EnableWindow(GetDlgItem(dialog, IDC_RESET_EDITOR_FONT), !font.face.empty() || font.points != 0);
}

void ChooseEditorFont(HWND dialog, EditorFont& font) {
    const UINT dpi = GetDpiForWindow(dialog);
    LOGFONTW definition{};
    definition.lfHeight = -MulDiv(EditorFonts::Points(font, 10), dpi ? dpi : 96, 72);
    definition.lfWeight = FW_NORMAL;
    definition.lfCharSet = DEFAULT_CHARSET;
    lstrcpynW(definition.lfFaceName, EditorFonts::Face(font, L"Consolas"), LF_FACESIZE);
    CHOOSEFONTW picker{};
    picker.lStructSize = sizeof(picker);
    picker.hwndOwner = dialog;
    picker.lpLogFont = &definition;
    picker.Flags = CF_INITTOLOGFONTSTRUCT | CF_FORCEFONTEXIST | CF_LIMITSIZE | CF_NOSCRIPTSEL;
    picker.nSizeMin = MinimumEditorFontPoints;
    picker.nSizeMax = MaximumEditorFontPoints;
    if (ChooseFontW(&picker)) {
        font.face = definition.lfFaceName;
        font.points = (picker.iPointSize + 5) / 10;
        ShowEditorFontSetting(dialog, font);
    }
}

INT_PTR CALLBACK SettingsDialog(HWND dialog, UINT msg, WPARAM w, LPARAM l) {
    auto* prompt = reinterpret_cast<SettingsPrompt*>(GetWindowLongPtrW(dialog, DWLP_USER));
    if (msg >= WM_CTLCOLORMSGBOX && msg <= WM_CTLCOLORSTATIC)
        return reinterpret_cast<INT_PTR>(ThemeColorControl(reinterpret_cast<HDC>(w),
                                                          reinterpret_cast<HWND>(l), msg));
    if (msg == AppearanceChanged) {
        ApplyDialogAppearance(dialog);
        if (prompt) UpdateAccentSetting(dialog, *prompt);
        return TRUE;
    }
    if (msg == WM_INITDIALOG) {
        prompt = reinterpret_cast<SettingsPrompt*>(l);
        SetWindowLongPtrW(dialog, DWLP_USER, reinterpret_cast<LONG_PTR>(prompt));
        LocalizeDialog(dialog);
        const auto& config = prompt->values;
        CheckDlgButton(dialog, IDC_RESTORE, config.restoreSession ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dialog, IDC_SHOW_MENU_ICONS, config.showMenuIcons ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dialog, IDC_SHOW_TOOLBAR, config.showToolbar ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dialog, IDC_SHOW_TOOLBAR_CAPTIONS, config.showToolbarCaptions ? BST_CHECKED : BST_UNCHECKED);
        SendDlgItemMessageW(dialog, IDC_LANGUAGE, CB_ADDSTRING, 0,
                           reinterpret_cast<LPARAM>(L10n(L"Automatic (Windows)")));
        LRESULT selected = 0;
        for (const auto& language : prompt->languages) {
            const auto row = SendDlgItemMessageW(dialog, IDC_LANGUAGE, CB_ADDSTRING, 0,
                                                reinterpret_cast<LPARAM>(language.name.c_str()));
            if (row >= 0 && language.code == config.language) selected = row;
        }
        SendDlgItemMessageW(dialog, IDC_LANGUAGE, CB_SETCURSEL, selected, 0);
        SetDlgItemInt(dialog, IDC_RECENT_FOLDER_LIMIT, static_cast<UINT>(config.recentFolderLimit), FALSE);
        std::wstring list;
        for (const auto& path : config.favorites) list += path + L"\r\n";
        SendDlgItemMessageW(dialog, IDC_FAVORITES, EM_SETLIMITTEXT,
                            MaximumFavorites * (32767 + 2), 0);
        SetDlgItemTextW(dialog, IDC_FAVORITES, list.c_str());
        SetDlgItemTextW(dialog, IDC_SETTINGS_PATH, prompt->path.c_str());
        SendDlgItemMessageW(dialog, IDC_EDITOR_PATH, EM_SETLIMITTEXT, 32767, 0);
        SetDlgItemTextW(dialog, IDC_EDITOR_PATH, config.editor.c_str());
        ShowEditorFontSetting(dialog, config.editorFont);
        const PCWSTR themeNames[]{L10n(L"Follow Windows"), L10n(L"Light"), L10n(L"Dark")};
        for (auto* name : themeNames)
            SendDlgItemMessageW(dialog, IDC_THEME_MODE, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
        const auto mode = std::find(themeModes.begin(), themeModes.end(), config.appearance.mode);
        SendDlgItemMessageW(dialog, IDC_THEME_MODE, CB_SETCURSEL,
                            mode == themeModes.end() ? 0 : mode - themeModes.begin(), 0);
        CheckDlgButton(dialog, IDC_SYSTEM_ACCENT, config.appearance.accent ? BST_UNCHECKED : BST_CHECKED);
        prompt->customAccent = config.appearance.accent.value_or(ResolveTheme(ThemePreferences{}).accent);
        prompt->customColors.fill(RGB(255, 255, 255));
        UpdateAccentSetting(dialog, *prompt);
        ApplyDialogAppearance(dialog);
        return TRUE;
    }
    if (msg != WM_COMMAND || !prompt) return FALSE;
    if (LOWORD(w) == IDC_BROWSE_EDITOR) {
        BrowseProgram(dialog, IDC_EDITOR_PATH);
        return TRUE;
    }
    if (LOWORD(w) == IDC_PICK_EDITOR_FONT) {
        ChooseEditorFont(dialog, prompt->values.editorFont);
        return TRUE;
    }
    if (LOWORD(w) == IDC_RESET_EDITOR_FONT) {
        prompt->values.editorFont = {};
        ShowEditorFontSetting(dialog, prompt->values.editorFont);
        return TRUE;
    }
    if (LOWORD(w) == IDC_BROWSE_SETTINGS) {
        BrowseSettings(dialog, *prompt);
        return TRUE;
    }
    if (LOWORD(w) == IDC_SYSTEM_ACCENT) {
        UpdateAccentSetting(dialog, *prompt);
        return TRUE;
    }
    if (LOWORD(w) == IDC_PICK_ACCENT) {
        BrowseAccent(dialog, *prompt);
        return TRUE;
    }
    if (LOWORD(w) == IDC_CUSTOMIZE_TOOLBAR) {
        EditToolbar(dialog, prompt->values.toolbarCommands);
        return TRUE;
    }
    if (LOWORD(w) == IDC_EXTERNAL_TOOLS) {
        ExternalToolsPrompt tools{prompt->values.fileComparison, prompt->values.folderSynchronization};
        if (DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_EXTERNAL_TOOLS),
                            dialog, ExternalToolsDialog, reinterpret_cast<LPARAM>(&tools)) == IDOK) {
            prompt->values.fileComparison = std::move(tools.comparison);
            prompt->values.folderSynchronization = std::move(tools.synchronization);
        }
        return TRUE;
    }
    if (LOWORD(w) == IDCANCEL) {
        EndDialog(dialog, IDCANCEL);
        return TRUE;
    }
    if (LOWORD(w) != IDOK) return FALSE;
    const HWND recentLimitField = GetDlgItem(dialog, IDC_RECENT_FOLDER_LIMIT);
    const auto recentLimit = ParseRecentFolderLimit(WindowText(recentLimitField));
    if (!recentLimit) {
        MessageBoxW(dialog, L10n(L"Enter a whole number from 0 to 100 for recent folders."),
                    L10n(L"DvouPanel settings"), MB_OK | MB_ICONWARNING);
        SetFocus(recentLimitField);
        SendMessageW(recentLimitField, EM_SETSEL, 0, -1);
        return TRUE;
    }
    std::vector<std::wstring> favorites;
    std::wistringstream lines(WindowText(GetDlgItem(dialog, IDC_FAVORITES)));
    std::wstring line;
    while (std::getline(lines, line)) {
        const auto first = line.find_first_not_of(L" \t\r");
        if (first == std::wstring::npos) continue;
        const auto last = line.find_last_not_of(L" \t\r");
        line = line.substr(first, last - first + 1);
        if (favorites.size() == MaximumFavorites || line.size() >= 32767) {
            MessageBoxW(dialog, L10n(L"Shorten the long path or keep no more than 100 favorite folders."),
                        L"DvouPanel", MB_OK | MB_ICONWARNING);
            return TRUE;
        }
        favorites.push_back(std::move(line));
    }
    auto& config = prompt->values;
    config.restoreSession = IsDlgButtonChecked(dialog, IDC_RESTORE) == BST_CHECKED;
    config.showMenuIcons = IsDlgButtonChecked(dialog, IDC_SHOW_MENU_ICONS) == BST_CHECKED;
    config.showToolbar = IsDlgButtonChecked(dialog, IDC_SHOW_TOOLBAR) == BST_CHECKED;
    config.showToolbarCaptions = IsDlgButtonChecked(dialog, IDC_SHOW_TOOLBAR_CAPTIONS) == BST_CHECKED;
    config.favorites = std::move(favorites);
    config.recentFolderLimit = *recentLimit;
    const auto choice = SendDlgItemMessageW(dialog, IDC_LANGUAGE, CB_GETCURSEL, 0, 0);
    config.language = choice > 0 && static_cast<size_t>(choice) <= prompt->languages.size()
        ? prompt->languages[choice - 1].code : L"";
    const auto tone = SendDlgItemMessageW(dialog, IDC_THEME_MODE, CB_GETCURSEL, 0, 0);
    config.appearance.mode = tone >= 0 && static_cast<size_t>(tone) < themeModes.size()
        ? themeModes[tone] : ThemeMode::System;
    if (IsDlgButtonChecked(dialog, IDC_SYSTEM_ACCENT) == BST_CHECKED) config.appearance.accent.reset();
    else config.appearance.accent = prompt->customAccent;
    auto editor = WindowText(GetDlgItem(dialog, IDC_EDITOR_PATH));
    const auto first = editor.find_first_not_of(L" \t");
    if (first == editor.npos) editor = L"notepad.exe";
    else editor = editor.substr(first, editor.find_last_not_of(L" \t") - first + 1);
    if (editor.size() > 2 && editor.front() == L'"' && editor.back() == L'"')
        editor = editor.substr(1, editor.size() - 2);
    config.editor = std::move(editor);
    EndDialog(dialog, IDOK);
    return TRUE;
}

struct NewItemPrompt {
    bool createFolder;
    std::wstring directory;
    std::wstring name;
    std::wstring createdPath;

    PCWSTR Title() const { return createFolder ? L10n(L"New folder") : L10n(L"New file"); }
};

void SelectSuggestedName(HWND edit, const NewItemPrompt& prompt) {
    SetFocus(edit);
    const auto extension = prompt.name.find_last_of(L'.');
    const auto end = !prompt.createFolder && extension != prompt.name.npos && extension > 0
        ? static_cast<LPARAM>(extension) : -1;
    SendMessageW(edit, EM_SETSEL, 0, end);
}

INT_PTR CALLBACK NewItemDialog(HWND dialog, UINT msg, WPARAM w, LPARAM l) {
    auto* context = reinterpret_cast<NewItemPrompt*>(GetWindowLongPtrW(dialog, DWLP_USER));
    if (msg >= WM_CTLCOLORMSGBOX && msg <= WM_CTLCOLORSTATIC)
        return reinterpret_cast<INT_PTR>(ThemeColorControl(reinterpret_cast<HDC>(w),
                                                          reinterpret_cast<HWND>(l), msg));
    if (msg == AppearanceChanged) {
        ApplyDialogAppearance(dialog);
        return TRUE;
    }
    if (msg == WM_INITDIALOG) {
        context = reinterpret_cast<NewItemPrompt*>(l);
        SetWindowLongPtrW(dialog, DWLP_USER, reinterpret_cast<LONG_PTR>(context));
        LocalizeDialog(dialog);
        SetWindowTextW(dialog, context->Title());
        SetDlgItemTextW(dialog, IDC_NEW_ITEM_LABEL, context->createFolder
                        ? L10n(L"New folder name") : L10n(L"New file name"));
        HWND edit = GetDlgItem(dialog, IDC_FOLDER_NAME);
        SendMessageW(edit, EM_SETLIMITTEXT, 255, 0);
        SetWindowTextW(edit, context->name.c_str());
        ApplyDialogAppearance(dialog);
        SelectSuggestedName(edit, *context);
        return FALSE;
    }
    if (msg != WM_COMMAND || !context) return FALSE;
    if (LOWORD(w) == IDCANCEL) {
        EndDialog(dialog, IDCANCEL);
        return TRUE;
    }
    if (LOWORD(w) != IDOK) return FALSE;
    context->name = WindowText(GetDlgItem(dialog, IDC_FOLDER_NAME));
    const HRESULT result = context->createFolder
        ? CreateNamedFolder(context->directory, context->name)
        : CreateNamedFile(context->directory, context->name, context->createdPath);
    if (SUCCEEDED(result)) EndDialog(dialog, IDOK);
    else {
        const auto message = (context->createFolder ? L10n(L"Could not create the folder.\n\n")
                                                    : L10n(L"Could not create the file.\n\n")) + SystemError(result);
        MessageBoxW(dialog, message.c_str(), context->Title(), MB_OK | MB_ICONWARNING);
        SelectSuggestedName(GetDlgItem(dialog, IDC_FOLDER_NAME), *context);
    }
    return TRUE;
}

struct FolderTab {
    explicit FolderTab(std::wstring folder) : path(std::move(folder)) {}
    ~FolderTab() {
        pane.Close();
        if (host) DestroyWindow(host);
    }

    bool InRegistry() const { return Registry::IsPath(path); }
    bool Busy() const { return !InRegistry() && pane.Busy(); }
    bool HasFileView() const { return !InRegistry() && !pane.Busy(); }
    HWND ViewWindow() const { return InRegistry() ? registry.Window() : host; }
    bool OwnsView(HWND focused) const {
        return InRegistry() ? focused && focused == registry.Window() : pane.Owns(focused);
    }

    std::wstring path;
    Pane pane;
    RegistryPane registry;
    std::vector<std::wstring> registryHistory;
    size_t registryHistoryIndex = 0;
    HWND host = nullptr;
    UINT_PTR id = 0;
    bool initializing = false;
    std::wstring searchFolder;
    struct FreePidl { void operator()(ITEMIDLIST* value) const { CoTaskMemFree(value); } };
    std::unique_ptr<ITEMIDLIST, FreePidl> searchItem;
    std::wstring rememberedSelectionFolder;
    std::vector<std::wstring> rememberedSelection;
    std::wstring filterText;
    bool filterShown = false;
};

struct Side {
    FolderTab& Current() { return *folders[selected]; }
    const FolderTab& Current() const { return *folders[selected]; }

    std::vector<std::unique_ptr<FolderTab>> folders;
    size_t selected = 0;
    PathBar pathBar;
    HWND locations = nullptr, tabs = nullptr, plus = nullptr;
    HWND filter = nullptr, filterClose = nullptr;
    bool settingFilterText = false;
    std::array<HWND, 2> navigation{};
    std::vector<Place> places;
    LocationInput locationInput;
    RECT viewBounds{};
};

class MainWindow {
public:
    explicit MainWindow(Settings config) : settings_(std::move(config)) {}
    ~MainWindow() { DeleteObject(font_); }

    void SetStartFolders(LPWSTR* args, int count) {
        active_ = settings_.restoreSession && settings_.activePane == 1 ? 1 : 0;
        for (int i = 0; i < 2; ++i) {
            Side& side = sides_[i];
            if (settings_.restoreSession) {
                for (const auto& path : settings_.panels[i].tabs)
                    side.folders.push_back(std::make_unique<FolderTab>(path));
                if (!side.folders.empty())
                    side.selected = std::min(settings_.panels[i].selected, side.folders.size() - 1);
            }
            if (side.folders.empty())
                side.folders.push_back(std::make_unique<FolderTab>(
                    StartFolder(i == 0 ? FOLDERID_Documents : FOLDERID_Downloads)));
            if (args && count > i + 1) side.Current().path = args[i + 1];
        }
    }

    static LRESULT CALLBACK Procedure(HWND window, UINT msg, WPARAM w, LPARAM l) {
        auto* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            self = static_cast<MainWindow*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            self->window_ = window;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        return self ? self->Handle(msg, w, l) : DefWindowProcW(window, msg, w, l);
    }

    bool PreTranslate(MSG& msg) {
        if (msg.hwnd != window_ && !IsChild(window_, msg.hwnd)) return false;
        SyncFocus();
        if (msg.message == WM_XBUTTONDOWN || msg.message == WM_XBUTTONUP) {
            for (int i = 0; i < 2; ++i) {
                if (!sides_[i].Current().OwnsView(msg.hwnd)) continue;
                if (msg.message == WM_XBUTTONUP && !operating_) {
                    startupFocus_ = false;
                    Navigate(i, HIWORD(msg.wParam) == XBUTTON1 ? Back : Forward);
                }
                return true;
            }
        }
        const bool keyboard = msg.message >= WM_KEYFIRST && msg.message <= WM_KEYLAST;
        if (keyboard || msg.message == WM_LBUTTONDOWN || msg.message == WM_RBUTTONDOWN)
            startupFocus_ = false;
        if (!keyboard || operating_) return false;

        const bool ctrl = GetKeyState(VK_CONTROL) < 0;
        const bool alt = GetKeyState(VK_MENU) < 0;
        const bool shift = GetKeyState(VK_SHIFT) < 0;
        const HWND focused = GetFocus();
        Side& side = sides_[active_];
        const bool inView = side.Current().OwnsView(focused);
        const bool inRegistry = side.Current().InRegistry();
        const bool inAddress = focused == side.pathBar.Edit();
        const bool inCommand = focused == command_;
        const bool inFilter = focused == side.filter;
        const bool keyDown = msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN;
        if (keyDown) {
            const auto key = msg.wParam;
            const bool repeat = (msg.lParam & (1L << 30)) != 0;
            const bool dropOpen = SendMessageW(side.locations, CB_GETDROPPEDSTATE, 0, 0) != FALSE;
            if (alt && !ctrl && !shift && (key == VK_F1 || key == VK_F2)) {
                if (!repeat) OpenLocations(key == VK_F1 ? 0 : 1);
                return true;
            }
            if (dropOpen) return false;
            if (!ctrl && !alt && !shift && key == VK_F1) {
                if (!repeat) RunCommand(Help);
                return true;
            }
            if (ctrl && shift && !alt && key == VK_RETURN) {
                if (!repeat) RunCommand(InsertCommandPath);
                return true;
            }
            if (alt && !ctrl && !shift && key == VK_F7) {
                if (!repeat) RunCommand(FindInFolders);
                return true;
            }
            if (ctrl && !alt && shift && key == 'O') {
                if (!repeat) RunCommand(OpenInOtherPane);
                return true;
            }
            if (ctrl && !alt && !shift && key == 'S') {
                if (!repeat) RunCommand(OpenNameFilter);
                return true;
            }
            if ((inCommand || focused == commandHistoryButton_) && alt && !ctrl && !shift && key == VK_DOWN) {
                if (!repeat) RunCommand(CommandHistory);
                return true;
            }
            if (inCommand && !ctrl && !alt && !shift && (key == VK_UP || key == VK_DOWN)) {
                StepCommandHistory(key == VK_UP);
                return true;
            }
            if (!ctrl && !alt && !shift && side.Current().filterShown && key == VK_ESCAPE &&
                (inFilter || inView || focused == side.filterClose)) {
                if (!repeat) RunCommand(ClearNameFilter);
                return true;
            }
            if (inFilter && !ctrl && !alt && !shift && key == VK_RETURN) {
                if (!repeat) {
                    ApplyNameFilter(active_);
                    FocusSide(active_);
                }
                return true;
            }
            if (inCommand && !ctrl && !alt && !shift && (key == VK_RETURN || key == VK_ESCAPE)) {
                if (!repeat) {
                    if (key == VK_RETURN) RunCommand(ExecuteCommand);
                    else FocusSide(active_);
                }
                return true;
            }
            if (ctrl && !alt && !shift && key == 'E') {
                if (!repeat) RunCommand(FocusCommand);
                return true;
            }
            if (ctrl && !alt && (key == VK_TAB || (!shift && (key == 'T' || key == 'W' || key == 'L')))) {
                if (!repeat) {
                    if (key == 'T') RunCommand(AddTab);
                    else if (key == 'W') RunCommand(CloseTab);
                    else if (key == 'L') RunCommand(FocusAddress);
                    else RunCommand(shift ? PreviousTab : NextTab);
                }
                return true;
            }
            if (inAddress && !ctrl && !alt && !shift) {
                if (key == VK_RETURN) {
                    if (!repeat) RunCommand(OpenAddress);
                    return true;
                }
                if (key == VK_ESCAPE) {
                    const int index = active_;
                    FocusSide(index);
                    if (side.pathBar.Editing()) {
                        side.pathBar.EndEdit();
                        UpdateAddress(index);
                    }
                    return true;
                }
            }
            if (!IsEditing(focused)) {
                if (const int command = inView ? SelectionShortcut(key, ctrl, alt, shift) : 0) {
                    if (!repeat) RunCommand(command);
                    return true;
                }
                if (inView && !ctrl && !alt && key == VK_TAB) {
                    if (!repeat) RunCommand(SwitchPane);
                    return true;
                }
                if (inRegistry && inView && !ctrl && !alt) {
                    int registryCommand = 0;
                    if (!shift && key == VK_RETURN) {
                        if (!repeat) OpenRegistrySelection(active_);
                        return true;
                    }
                    if (!shift && key == VK_F2) registryCommand = RegistryRenameKey;
                    if (key == VK_F4) registryCommand = shift ? RegistryNewValue : RegistryEditValue;
                    if (!shift && key == VK_F7) registryCommand = RegistryNewKey;
                    if (key == VK_DELETE || (!shift && key == VK_F8)) registryCommand = RegistryDeleteItem;
                    if (registryCommand) {
                        if (!repeat) RunCommand(registryCommand);
                        return true;
                    }
                }
                constexpr int functionCommands[]{ViewFile, EditFile, Copy, Move, NewFolder};
                if (!ctrl && !alt && shift && key == VK_F4) {
                    if (!repeat) RunCommand(NewFile);
                    return true;
                }
                if (inView && alt && !ctrl && !shift && key == VK_RETURN) {
                    if (!repeat) RunCommand(Properties);
                    return true;
                }
                if (!ctrl && !alt && !shift && key >= VK_F3 && key <= VK_F7) {
                    if (!repeat) RunCommand(functionCommands[key - VK_F3]);
                    return true;
                }
                if (inView && !ctrl && !alt && (key == VK_DELETE || (!shift && key == VK_F8))) {
                    if (!repeat) RunCommand(shift ? RemovePermanently : RemoveFiles);
                    return true;
                }
                if (inView && !ctrl && !alt && !shift && key == VK_BACK) {
                    if (!repeat) RunCommand(Up);
                    return true;
                }
                if (alt && !ctrl && !shift && (key == VK_LEFT || key == VK_RIGHT || key == VK_UP)) {
                    RunCommand(key == VK_LEFT ? Back : key == VK_RIGHT ? Forward : Up);
                    return true;
                }
                if (inView && ctrl && !alt && !shift && key == 'R') {
                    RunCommand(Refresh);
                    return true;
                }
            }
        }
        if (inView && !inRegistry) return side.Current().pane.Translate(&msg) == S_OK;
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_TAB && !ctrl && !alt) {
            if ((inAddress || inCommand || inFilter) && !shift) FocusSide(active_);
            else SetFocus(GetNextDlgTabItem(window_, focused, shift));
            return true;
        }
        return false;
    }

    void SyncFocus() {
        if (compactFocus_ >= 0) return;
        HWND focused = GetFocus();
        if (!focused) return;
        for (int i = 0; i < 2; ++i) {
            const Side& side = sides_[i];
            if (side.Current().OwnsView(focused) || side.pathBar.Owns(focused) ||
                side.locations == focused || side.tabs == focused || side.plus == focused ||
                side.filter == focused || side.filterClose == focused ||
                std::find(side.navigation.begin(), side.navigation.end(), focused) !=
                    side.navigation.end()) {
                SetActive(i);
                return;
            }
        }
    }

    void UpdateToolbarCommands() {
        if (!toolbar_.Window()) return;
        toolbar_.UpdateCommands([this](int command) { return CommandAvailable(command); },
                                [this](int command) { return CommandChecked(command); });
    }

    void UpdateTransfers() {
        if (!transferQueueDirty_ || operating_) return;
        transferQueueDirty_ = false;
        RefreshTransferQueueView();
        for (const auto& job : transferQueue_.TakeCompleted()) {
            for (auto& side : sides_) {
                auto& tab = side.Current();
                if (tab.HasFileView() && (SameFolderViewPath(tab.path, job.destination) ||
                    (job.move && SameFolderViewPath(tab.path, job.source)))) tab.pane.Refresh();
            }
            if (FAILED(job.result) && job.result != HRESULT_FROM_WIN32(ERROR_CANCELLED))
                Error(L10n(L"Could not complete the transfer."), job.result);
        }
    }

    void UpdatePaneAppearance() {
        if (!paneAppearancePending_ || operating_) return;
        bool hasDirectView = false;
        for (const auto& side : sides_) {
            for (const auto& tab : side.folders) {
                if (!tab->pane.Browser()) continue;
                if (!tab->pane.CanReplaceBrowser()) return;
                hasDirectView |= tab->pane.HasDirectView();
            }
        }
        paneAppearancePending_ = false;
        if (!hasDirectView) return;

        const int focus = sides_[active_].Current().OwnsView(GetFocus()) ? active_ : -1;
        // DirectUI retains the previous palette while any of its old browsers is alive.
        for (auto& side : sides_) {
            for (auto& tab : side.folders) tab->pane.PrepareAppearance();
        }
        for (int i = 0; i < 2; ++i) {
            auto& tab = sides_[i].Current();
            if (tab.pane.ResumeAppearance() && !tab.InRegistry() && i == focus) compactFocus_ = i;
        }
    }

private:
    Settings settings_;
    HWND window_ = nullptr;
    std::array<Side, 2> sides_;
    HWND command_ = nullptr, commandHistoryButton_ = nullptr, tooltip_ = nullptr;
    HFONT font_ = nullptr;
    MenuAppearance menuAppearance_;
    CommandToolbar toolbar_;
    TransferQueue transferQueue_;
    UINT dpi_ = 96;
    UINT_PTR nextTabId_ = 0;
    int active_ = 0;
    int registrySearchSide_ = 0;
    int svgGallerySide_ = 0;
    int compactFocus_ = -1;
    bool operating_ = false;
    bool transferQueueDirty_ = false;
    bool startupFocus_ = true;
    bool changingDpi_ = false;
    bool windowsCompact_ = false;
    bool darkPaneMode_ = false;
    bool paneAppearancePending_ = false;
    int commandHistoryIndex_ = -1;
    std::wstring commandDraft_;
    bool choosingHistory_ = false;

    int Px(int units) const { return MulDiv(units, dpi_, 96); }

    HWND Control(PCWSTR cls, PCWSTR title, DWORD style, int id, DWORD ex = 0) {
        return CreateWindowExW(ex, cls, title, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0,
            window_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
            GetModuleHandleW(nullptr), nullptr);
    }

    void AddTooltip(HWND control, PCWSTR text) {
        if (!tooltip_) return;
        TTTOOLINFOW tool{};
        tool.cbSize = sizeof(tool);
        tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        tool.hwnd = window_;
        tool.uId = reinterpret_cast<UINT_PTR>(control);
        tool.lpszText = const_cast<PWSTR>(text);
        SendMessageW(tooltip_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
    }

    void SetFonts() {
        NONCLIENTMETRICSW metrics{};
        metrics.cbSize = sizeof(metrics);
        HFONT regular = SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics),
            &metrics, 0, dpi_) ? CreateFontIndirectW(&metrics.lfMessageFont) : nullptr;
        if (regular) {
            const auto apply = [regular](HWND control) {
                if (control) SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(regular), FALSE);
            };
            for (auto& side : sides_) {
                for (HWND control : {side.locations, side.tabs, side.plus, side.filter, side.filterClose}) apply(control);
                for (HWND button : side.navigation) apply(button);
                for (auto& tab : side.folders) apply(tab->registry.Window());
            }
            apply(command_);
            apply(tooltip_);
        }
        for (auto& side : sides_) {
            side.pathBar.SetFont(regular ? regular : font_, dpi_);
            for (auto& tab : side.folders) tab->registry.SetDpi(dpi_);
        }
        if (regular) {
            if (font_) DeleteObject(font_);
            font_ = regular;
        }
        toolbar_.SetFont(font_, dpi_);
    }

    bool CreateControls() {
        if (const UINT dpi = GetDpiForWindow(window_)) dpi_ = dpi;
        constexpr int buttonIds[]{NavRoot, NavUp};
        constexpr PCWSTR labels[]{L"\\", L".."};
        const PCWSTR descriptions[]{L10n(L"Root"), L10n(L"Up one level (Backspace)")};
        tooltip_ = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP,
                                   CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                                   window_, nullptr, GetModuleHandleW(nullptr), nullptr);
        for (int i = 0; i < 2; ++i) {
            Side& side = sides_[i];
            for (int n = 0; n < static_cast<int>(side.navigation.size()); ++n) {
                side.navigation[n] = Control(WC_BUTTONW, labels[n], WS_TABSTOP | BS_OWNERDRAW,
                                             buttonIds[n] + i * 10);
                if (!side.navigation[n]) return false;
                AddTooltip(side.navigation[n], descriptions[n]);
            }
            side.locations = Control(WC_COMBOBOXW, L"", WS_TABSTOP | WS_VSCROLL |
                                     CBS_DROPDOWNLIST | CBS_HASSTRINGS, Locations + i * 10);
            side.tabs = Control(WC_TABCONTROLW, L"", WS_TABSTOP | WS_CLIPSIBLINGS |
                               TCS_FOCUSNEVER, Tabs + i * 10);
            side.plus = Control(WC_BUTTONW, L"+", WS_TABSTOP | BS_OWNERDRAW, TabPlus + i * 10);
            if (!side.locations || !side.tabs || !side.plus ||
                !side.locationInput.Attach(side.locations, side.places) ||
                !side.pathBar.Create(window_, GetModuleHandleW(nullptr), Address + i * 10,
                                     L10n(L"Recent folders"))) return false;
            AddTooltip(side.pathBar.RecentButton(), L10n(L"Recent folders"));
            side.filter = Control(WC_EDITW, L"", WS_TABSTOP | ES_AUTOHSCROLL,
                                  FilterField + i * 10, WS_EX_CLIENTEDGE);
            side.filterClose = Control(WC_BUTTONW, L"×", WS_TABSTOP | BS_PUSHBUTTON, FilterClose + i * 10);
            if (!side.filter || !side.filterClose) return false;
            ShowWindow(side.filter, SW_HIDE);
            ShowWindow(side.filterClose, SW_HIDE);
            SendMessageW(side.filter, EM_SETLIMITTEXT, 255, 0);
            SendMessageW(side.filter, EM_SETCUEBANNER, TRUE,
                         reinterpret_cast<LPARAM>(L10n(L"Filter names in this folder (* or ?)")));
            AddTooltip(side.filterClose, L10n(L"Clear the quick filter (Esc)"));
            if (!AttachTabInput(side.tabs, tabReordered, tabMiddleClosed)) return false;
            AddTooltip(side.plus, L10n(L"New tab (Ctrl+T)"));
            SendMessageW(side.pathBar.Edit(), EM_SETCUEBANNER, FALSE,
                         reinterpret_cast<LPARAM>(L10n(L"Folder path")));
            SendMessageW(side.locations, CB_SETCUEBANNER, 0, reinterpret_cast<LPARAM>(L10n(L"Locations…")));
            for (size_t j = 0; j < side.folders.size(); ++j) UpdateTabLabel(i, j, true);
            TabCtrl_SetCurSel(side.tabs, static_cast<int>(side.selected));
        }
        command_ = Control(WC_EDITW, L"", WS_TABSTOP | ES_AUTOHSCROLL, CommandField, WS_EX_CLIENTEDGE);
        commandHistoryButton_ = Control(WC_BUTTONW, L10n(L"Command line history"), WS_TABSTOP | BS_OWNERDRAW,
                                        CommandHistoryButton);
        if (!command_ || !commandHistoryButton_) return false;
        EnableWindow(commandHistoryButton_, !settings_.commandHistory.empty());
        AddTooltip(commandHistoryButton_, L10n(L"Command line history (Alt+Down)"));
        toolbar_.Show(window_, settings_.showToolbar, settings_.showToolbarCaptions, settings_.toolbarCommands);
        SendMessageW(command_, EM_SETLIMITTEXT, 8000, 0);
        SendMessageW(command_, EM_SETCUEBANNER, TRUE,
                     reinterpret_cast<LPARAM>(L10n(L"Run a command in the active folder (Ctrl+E, Enter)")));

        UpdateRecentButtons();
        SetFonts();
        Layout();
        for (int i = 0; i < 2; ++i) {
            const HRESULT result = ShowTab(i);
            if (FAILED(result)) {
                Error(L10n(L"Windows could not create the Explorer pane."), result);
                return false;
            }
        }
        return true;
    }

    void Layout() {
        RECT area{};
        GetClientRect(window_, &area);
        const int pad = Px(5), gap = Px(2), row = Px(25);
        const int middle = area.right / 2;
        const int commandY = std::max(pad, static_cast<int>(area.bottom) - pad - row);
        int panelsY = pad;
        if (toolbar_.Window()) {
            toolbar_.Layout(pad, pad, std::max(1, static_cast<int>(area.right) - 2 * pad));
            panelsY += toolbar_.Height() + gap;
        }
        for (int i = 0; i < 2; ++i) {
            Side& side = sides_[i];
            const int left = i ? middle + pad / 2 : pad;
            const int right = i ? area.right - pad : middle - pad / 2;
            RECT comboRect{};
            GetWindowRect(side.locations, &comboRect);
            const int selectionHeight = static_cast<int>(SendMessageW(side.locations, CB_GETITEMHEIGHT, -1, 0));
            const int chrome = std::max(0L, comboRect.bottom - comboRect.top - selectionHeight);
            SendMessageW(side.locations, CB_SETITEMHEIGHT, 0, Px(20));
            SendMessageW(side.locations, CB_SETITEMHEIGHT, -1, std::max(1, row - chrome));
            const int navWidth = static_cast<int>(side.navigation.size()) * (row + gap);
            MoveWindow(side.locations, left, panelsY, std::max(1, right - left - navWidth), Px(410), TRUE);
            GetWindowRect(side.locations, &comboRect);
            const int alignedHeight = comboRect.bottom - comboRect.top;
            int navX = right;
            for (int n = static_cast<int>(side.navigation.size()) - 1; n >= 0; --n) {
                navX -= row;
                MoveWindow(side.navigation[n], navX, panelsY, row, alignedHeight, TRUE);
                navX -= gap;
            }
            SendMessageW(side.locations, CB_SETDROPPEDWIDTH,
                         std::max(Px(280), right - left), 0);
            const int tabY = panelsY + alignedHeight + gap;
            const int tabWidth = std::max(1, right - left - row - gap);
            MoveWindow(side.tabs, left, tabY, tabWidth, Px(27), FALSE);
            const int tabHeight = std::max(TabStripHeight(side.tabs, dpi_), alignedHeight);
            MoveWindow(side.tabs, left, tabY, tabWidth, tabHeight, TRUE);
            MoveWindow(side.plus, right - row, tabY + (tabHeight - alignedHeight) / 2, row, alignedHeight, TRUE);
            const int pathY = tabY + tabHeight;
            side.pathBar.Resize(left, pathY, std::max(1, right - left), alignedHeight, row);
            int top = pathY + alignedHeight + gap;
            if (side.Current().filterShown) {
                MoveWindow(side.filter, left, top, std::max(1, right - left - row - gap), alignedHeight, TRUE);
                SendMessageW(side.filter, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
                             MAKELPARAM(Px(5), Px(5)));
                MoveWindow(side.filterClose, right - row, top, row, alignedHeight, TRUE);
                top += alignedHeight + gap;
            }
            side.viewBounds = {left + 1, top, right - 1, std::max(top + 1, commandY - gap)};
            SizeHost(side);
        }
        const int historyX = static_cast<int>(area.right) - pad - row;
        MoveWindow(command_, pad, commandY, std::max(1, historyX - gap - pad), row, TRUE);
        MoveWindow(commandHistoryButton_, historyX, commandY, row, row, TRUE);
        SendMessageW(command_, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
                     MAKELPARAM(Px(5), Px(5)));
        InvalidateRect(window_, nullptr, TRUE);
    }

    void SizeHost(Side& side) {
        const RECT& box = side.viewBounds;
        FolderTab& tab = side.Current();
        const auto view = tab.ViewWindow();
        if (!view) return;
        MoveWindow(view, box.left, box.top, box.right - box.left, box.bottom - box.top, TRUE);
        if (tab.InRegistry()) return;
        RECT bounds{};
        GetClientRect(tab.host, &bounds);
        tab.pane.Resize(bounds);
    }

    void UpdateTabLabel(int i, size_t index, bool insert = false) {
        Side& side = sides_[i];
        std::wstring label = FolderLabel(side.folders[index]->path);
        if (label.size() > 28) label = label.substr(0, 25) + L"…";
        TCITEMW item{};
        item.mask = TCIF_TEXT;
        item.pszText = label.data();
        if (insert) TabCtrl_InsertItem(side.tabs, static_cast<int>(index), &item);
        else TabCtrl_SetItem(side.tabs, static_cast<int>(index), &item);
    }

    HRESULT CreateFileView(int i) {
        auto& side = sides_[i];
        auto& tab = side.Current();
        if (tab.host) return S_OK;
        const auto& box = side.viewBounds;
        tab.host = CreateWindowExW(0, WC_STATICW, L"", WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                                   box.left, box.top, box.right - box.left, box.bottom - box.top,
                                   window_, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!tab.host) return HRESULT_FROM_WIN32(GetLastError());
        tab.id = ++nextTabId_;
        const HRESULT result = tab.pane.Create(tab.host, window_, navigationChanged, tab.id,
                                               settings_.showHidden, settings_.compactView);
        if (FAILED(result)) {
            DestroyWindow(tab.host);
            tab.host = nullptr;
        }
        return result;
    }

    HRESULT CreateRegistryView(FolderTab& tab) {
        if (tab.registry.Window()) return S_OK;
        const auto result = tab.registry.Create(window_);
        if (SUCCEEDED(result) && font_)
            SendMessageW(tab.registry.Window(), WM_SETFONT, reinterpret_cast<WPARAM>(font_), FALSE);
        return result;
    }

    HRESULT ShowTab(int i) {
        Side& side = sides_[i];
        FolderTab& tab = side.Current();
        if (tab.InRegistry()) {
            if (!tab.registry.Window()) {
                auto result = CreateRegistryView(tab);
                if (FAILED(result)) return result;
                tab.path = Registry::Normalize(tab.path);
                if (tab.path.empty()) tab.path = Registry::Root;
                result = tab.registry.Refresh(tab.path, tab.filterText);
                if (FAILED(result)) {
                    tab.path = Registry::Root;
                    result = tab.registry.Refresh(tab.path);
                }
                if (FAILED(result)) return result;
                tab.registryHistory = {tab.path};
                UpdateTabLabel(i, side.selected);
            }
        } else if (!tab.host) {
            const auto result = CreateFileView(i);
            if (FAILED(result)) return result;
            tab.initializing = true;
            if (FAILED(tab.pane.Navigate(tab.path.c_str()))) UseFallback(tab);
        }
        SizeHost(side);
        tab.pane.ResumeAppearance();
        if (tab.InRegistry() || !tab.pane.ChangingLayout()) ShowWindow(tab.ViewWindow(), SW_SHOWNA);
        UpdateAddress(i);
        UpdateFilterBar(i);
        return S_OK;
    }

    void UseFallback(FolderTab& tab) {
        tab.initializing = false;
        if (_wcsicmp(tab.path.c_str(), ComputerFolder)) {
            tab.path = ComputerFolder;
            tab.pane.Navigate(tab.path.c_str());
        }
    }

    bool SelectTab(int i, size_t index, bool focus = true) {
        Side& side = sides_[i];
        if (index >= side.folders.size()) return false;
        if (index != side.selected) {
            ApplyNameFilter(i);
            KillTimer(window_, filterTimer + i);
            const size_t previous = side.selected;
            HWND old = side.Current().ViewWindow();
            side.selected = index;
            const HRESULT result = ShowTab(i);
            if (FAILED(result)) {
                side.selected = previous;
                TabCtrl_SetCurSel(side.tabs, static_cast<int>(previous));
                Error(L10n(L"Could not open the selected tab."), result);
                return false;
            }
            if (old) ShowWindow(old, SW_HIDE);
            TabCtrl_SetCurSel(side.tabs, static_cast<int>(index));
        }
        if (focus) {
            if (!side.Current().InRegistry() && side.Current().pane.ChangingLayout()) {
                SetActive(i);
                compactFocus_ = i;
            } else FocusSide(i);
        }
        return true;
    }

    void NewTab(int i, const std::wstring& path, bool focus = true) {
        Side& side = sides_[i];
        const size_t index = side.folders.size();
        if (index >= MaximumTabs) {
            Info(L10n(L"A pane can hold up to 100 tabs."));
            return;
        }
        side.folders.push_back(std::make_unique<FolderTab>(path));
        UpdateTabLabel(i, index, true);
        if (!SelectTab(i, index, focus)) {
            TabCtrl_DeleteItem(side.tabs, static_cast<int>(index));
            side.folders.pop_back();
        }
    }

    void RemoveTab(int i, size_t closing) {
        Side& side = sides_[i];
        if (side.folders.size() <= 1 || closing >= side.folders.size()) return;
        if (closing == side.selected && !SelectTab(i, closing > 0 ? closing - 1 : 1, i == active_))
            return;
        TabCtrl_DeleteItem(side.tabs, static_cast<int>(closing));
        side.folders.erase(side.folders.begin() + closing);
        if (closing < side.selected) --side.selected;
        TabCtrl_SetCurSel(side.tabs, static_cast<int>(side.selected));
    }

    void ReorderTab(int i, size_t from, size_t to) {
        Side& side = sides_[i];
        auto& folders = side.folders;
        if (from >= folders.size() || to >= folders.size() || from == to) return;
        const auto* selected = &side.Current();
        if (from < to) std::rotate(folders.begin() + from, folders.begin() + from + 1, folders.begin() + to + 1);
        else std::rotate(folders.begin() + to, folders.begin() + from, folders.begin() + from + 1);
        SendMessageW(side.tabs, WM_SETREDRAW, FALSE, 0);
        TabCtrl_DeleteAllItems(side.tabs);
        for (size_t j = 0; j < folders.size(); ++j) {
            if (folders[j].get() == selected) side.selected = j;
            UpdateTabLabel(i, j, true);
        }
        TabCtrl_SetCurSel(side.tabs, static_cast<int>(side.selected));
        SendMessageW(side.tabs, WM_SETREDRAW, TRUE, 0);
        RedrawWindow(side.tabs, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    }

    void StepTab(bool previous) {
        const Side& side = sides_[active_];
        const auto total = side.folders.size();
        SelectTab(active_, (side.selected + (previous ? total - 1 : 1)) % total);
    }

    void Error(PCWSTR description, HRESULT result) {
        std::wstring message(description);
        message += L"\n\n" + SystemError(result);
        MessageBoxW(window_, message.c_str(), L"DvouPanel", MB_OK | MB_ICONWARNING);
    }

    void Info(PCWSTR text) {
        MessageBoxW(window_, text, L"DvouPanel", MB_OK | MB_ICONINFORMATION);
    }

    void SetActive(int index) {
        if (active_ == index) return;
        active_ = index;
        for (int i = 0; i < 2; ++i) sides_[i].pathBar.SetActive(i == active_);
        InvalidateRect(window_, nullptr, TRUE);
    }

    void RefreshAppearance(bool initial = false) {
        if (!SetCurrentTheme(ResolveTheme(settings_.appearance)) && !initial) return;
        const bool dark = CurrentTheme().dark && !CurrentTheme().highContrast;
        if (!initial && darkPaneMode_ != dark) paneAppearancePending_ = true;
        darkPaneMode_ = dark;
        ThemeWindow(window_);
        ThemeControls(window_);
        for (int i = 0; i < 2; ++i) {
            auto& side = sides_[i];
            side.pathBar.SetActive(i == active_);
            side.pathBar.ApplyAppearance();
        }
        EnumThreadWindows(GetCurrentThreadId(), [](HWND window, LPARAM main) -> BOOL {
            if (window != reinterpret_cast<HWND>(main)) PostMessageW(window, AppearanceChanged, 0, 0);
            return TRUE;
        }, reinterpret_cast<LPARAM>(window_));
        menuAppearance_.Apply(window_, settings_.showMenuIcons);
        UpdatePaneAppearance();
        RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
    }

    void FocusSide(int index) {
        SetActive(index);
        auto& side = sides_[index];
        auto& tab = side.Current();
        if (tab.InRegistry()) SetFocus(tab.registry.Window());
        else if (FAILED(tab.pane.Focus())) SetFocus(side.pathBar.Window());
    }

    void UpdateAddress(int i) {
        Side& side = sides_[i];
        const auto& path = side.Current().path;
        side.pathBar.SetPath(path, DisplayFolderPath(path));
    }

    void FillLocations(int i) {
        Side& side = sides_[i];
        side.locationInput.Reset();
        side.places = BuildPlaces(settings_.favorites);
        SendMessageW(side.locations, CB_RESETCONTENT, 0, 0);
        for (size_t index = 0; index < side.places.size(); ++index) {
            const auto& place = side.places[index];
            const LRESULT item = SendMessageW(side.locations, CB_ADDSTRING, 0,
                                               reinterpret_cast<LPARAM>(place.name.c_str()));
            if (item >= 0) SendMessageW(side.locations, CB_SETITEMDATA, item, index);
        }
        SendMessageW(side.locations, CB_SETCURSEL, CB_ERR, 0);
    }

    void OpenLocations(int i) {
        HWND other = sides_[1 - i].locations;
        if (SendMessageW(other, CB_GETDROPPEDSTATE, 0, 0))
            SendMessageW(other, CB_SHOWDROPDOWN, FALSE, 0);
        SetActive(i);
        HWND combo = sides_[i].locations;
        SetFocus(combo);
        SendMessageW(combo, CB_SHOWDROPDOWN, TRUE, 0);
    }

    const std::wstring& LocationDestination(int side, const Place& place) const {
        const auto& other = sides_[1 - side].Current();
        if (!place.drive || other.pane.Busy()) return place.path;
        std::wstring_view path = other.path;
        if (path.rfind(L"\\\\?\\", 0) == 0) path.remove_prefix(4);
        if (path.size() >= 3 &&
            CompareStringOrdinal(path.data(), 3, place.path.c_str(), 3, TRUE) == CSTR_EQUAL)
            return other.path;
        return place.path;
    }

    bool CanTransfer() const {
        return !operating_ && sides_[0].Current().HasFileView() && sides_[1].Current().HasFileView();
    }

    bool CommandAvailable(int command) const {
        const auto& side = sides_[active_];
        const auto& tab = side.Current();
        const bool ready = !tab.Busy(), files = tab.HasFileView();
        switch (command) {
        case Copy: case Move: case CompareFiles: case SynchronizeFolders:
        case CompareFolders: case SelectNewerAndHideIdentical:
            return CanTransfer();
        case OpenInOtherPane: return ready && !sides_[1 - active_].Current().Busy();
        case RecentFolders: return ready && !settings_.recentFolders.empty();
        case CommandHistory: return !settings_.commandHistory.empty();
        case OpenNameFilter: return ready;
        case ClearNameFilter: return ready && tab.filterShown;
        case FocusCommand: case InsertCommandPath: case ManageFolderViews: case SvgThumbnails:
        case ViewFile: case EditFile: case NewFolder: case NewFile: case RemoveFiles: case RemovePermanently:
        case Properties:
            return files;
        case RegistryNewKey: case RegistryNewValue: return tab.InRegistry() && tab.registry.CanCreate();
        case RegistryRenameKey: return tab.InRegistry() && tab.registry.CanRename();
        case RegistryEditValue: return tab.InRegistry() && tab.registry.CanEdit();
        case RegistryDeleteItem: return tab.InRegistry() && tab.registry.CanDelete();
        case RegistryExport: return tab.InRegistry() && tab.registry.CanExport();
        case RestoreSelection: return files && HasRememberedSelection(tab);
        case CompactFolderView: return Pane::HasWindowsCompactView() || CanTransfer();
        case AddTab: return side.folders.size() < MaximumTabs;
        case CloseTab: case NextTab: case PreviousTab: return side.folders.size() > 1;
        }
        if ((command >= ViewExtraLarge && command <= ViewContent) ||
            (command >= SelectGroup && command <= CopyPathsAndDetails)) return files;
        return true;
    }

    bool CommandChecked(int command) const {
        switch (command) {
        case CompactFolderView: return Pane::HasWindowsCompactView() ? windowsCompact_ : settings_.compactView;
        case ShowHiddenItems: return settings_.showHidden;
        case SelectNewerAndHideIdentical:
            return sides_[0].Current().pane.HasComparisonFilter() || sides_[1].Current().pane.HasComparisonFilter();
        default: return false;
        }
    }

    bool BrowseRegistry(int i, const std::wstring& requested, bool remember = true, bool focus = true) {
        auto& side = sides_[i];
        auto& tab = side.Current();
        if (tab.pane.ChangingLayout()) return false;
        const auto path = Registry::Normalize(requested);
        const bool same = SameFolderViewPath(path, tab.path);
        HRESULT result = path.empty() ? E_INVALIDARG : CreateRegistryView(tab);
        if (SUCCEEDED(result)) result = tab.registry.Refresh(path, same ? tab.filterText : std::wstring{});
        if (FAILED(result)) {
            Error(L10n(L"Could not open this Registry key."), result);
            return false;
        }
        if (!same) {
            if (!tab.InRegistry()) {
                if (tab.host) ShowWindow(tab.host, SW_HIDE);
                tab.registryHistory.clear();
            }
            tab.path = path;
            tab.filterShown = false;
            tab.filterText.clear();
            KillTimer(window_, filterTimer + i);
            if (remember) {
                if (!tab.registryHistory.empty()) tab.registryHistory.resize(tab.registryHistoryIndex + 1);
                tab.registryHistory.push_back(path);
                tab.registryHistoryIndex = tab.registryHistory.size() - 1;
            }
            UpdateTabLabel(i, side.selected);
        }
        UpdateFilterBar(i);
        SizeHost(side);
        ShowWindow(tab.registry.Window(), SW_SHOWNA);
        UpdateAddress(i);
        if (focus) FocusSide(i);
        return true;
    }

    void OpenRegistrySelection(int i) {
        const auto key = sides_[i].Current().registry.SelectedKey();
        if (!key.empty()) BrowseRegistry(i, key);
        else if (sides_[i].Current().registry.CanEdit()) RunRegistryCommand(i, RegistryEditValue);
    }

    void Navigate(int i, int command) {
        auto& tab = sides_[i].Current();
        if (tab.InRegistry()) {
            if (command == ThisPC) NavigatePath(i, ComputerFolder, false);
            else if (command == Root) BrowseRegistry(i, Registry::Root);
            else if (command == Up) {
                const auto parent = Registry::Parent(tab.path);
                if (!parent.empty()) BrowseRegistry(i, parent);
                else FocusSide(i);
            } else if (command == Back || command == Forward) {
                const auto index = tab.registryHistoryIndex;
                if (command == Back && index == 0) {
                    const auto previous = tab.pane.Location();
                    if (!previous.empty()) NavigatePath(i, previous, false);
                } else {
                    const auto target = command == Back ? index - 1 : index + 1;
                    if (target < tab.registryHistory.size() && BrowseRegistry(i, tab.registryHistory[target], false))
                        tab.registryHistoryIndex = target;
                }
            }
            return;
        }
        Pane& pane = tab.pane;
        if (pane.ChangingLayout()) return;
        SetActive(i);
        HRESULT result = S_OK;
        switch (command) {
        case Back: result = pane.Back(); break;
        case Forward: result = pane.Forward(); break;
        case Up: result = pane.Up(); break;
        case ThisPC: result = pane.Navigate(ComputerFolder); break;
        case Root: {
            std::wstring directory;
            result = GetCurrentDirectoryPath(pane.Browser(), directory);
            if (SUCCEEDED(result)) {
                directory.push_back(L'\0');
                result = PathCchStripToRoot(directory.data(), directory.size());
                if (SUCCEEDED(result)) result = pane.Navigate(directory.c_str());
            }
            if (FAILED(result)) Error(L10n(L"Could not open the root of the current location."), result);
            break;
        }
        default: return;
        }
        FocusSide(i);
    }

    void NavigatePath(int i, const std::wstring& path, bool fromAddress, bool focus = true) {
        Side& side = sides_[i];
        auto& tab = side.Current();
        if (tab.pane.ChangingLayout()) return;
        if (Registry::IsPath(path) || !_wcsicmp(path.c_str(), L10n(L"Registry"))) {
            BrowseRegistry(i, Registry::IsPath(path) ? path : Registry::Root, true, focus);
            return;
        }
        const bool leavingRegistry = tab.InRegistry();
        PCWSTR destination = path.c_str();
        if (!_wcsicmp(destination, L10n(L"This PC"))) destination = ComputerFolder;
        else if (!_wcsicmp(destination, L10n(L"Network"))) destination = NetworkFolder;
        else if (!_wcsicmp(destination, L10n(L"Recycle Bin"))) destination = RecycleBinFolder;
        else if (fromAddress && DisplayFolderPath(side.Current().path) == path)
            destination = side.Current().path.c_str();
        const auto oldFolder = tab.pane.Location();
        auto result = leavingRegistry ? CreateFileView(i) : S_OK;
        if (SUCCEEDED(result)) {
            if (leavingRegistry && !oldFolder.empty() && SameFolderViewPath(oldFolder, destination))
                result = tab.pane.SetNameFilter({});
            else result = tab.pane.Navigate(destination);
        }
        if (FAILED(result)) {
            Error(L10n(L"Could not open this folder."), result);
            if (fromAddress) {
                side.pathBar.BeginEdit(false);
                SetWindowTextW(side.pathBar.Edit(), path.c_str());
                SendMessageW(side.pathBar.Edit(), EM_SETSEL, 0, -1);
            }
            return;
        }
        if (leavingRegistry) {
            tab.path = destination;
            tab.filterShown = false;
            tab.filterText.clear();
            KillTimer(window_, filterTimer + i);
            ShowWindow(tab.registry.Window(), SW_HIDE);
            ShowTab(i);
            UpdateTabLabel(i, side.selected);
        }
        if (focus) FocusSide(i);
    }

    void OpenFolderInOtherPane() {
        const auto& source = sides_[active_].Current();
        const int other = 1 - active_;
        if (source.Busy() || sides_[other].Current().Busy()) return;
        std::wstring folder;
        if (source.InRegistry()) folder = source.registry.SelectedKey();
        else GetSelectedFolderPath(source.pane.Browser(), folder);
        if (folder.empty()) folder = source.path;
        if (!SameFolderViewPath(folder, sides_[other].Current().path))
            NavigatePath(other, folder, false, false);
    }

    void UpdateFilterBar(int i) {
        auto& side = sides_[i];
        const auto& tab = side.Current();
        side.settingFilterText = true;
        SetWindowTextW(side.filter, tab.filterText.c_str());
        side.settingFilterText = false;
        const bool showing = (GetWindowLongPtrW(side.filter, GWL_STYLE) & WS_VISIBLE) != 0;
        if (showing != tab.filterShown) {
            if (tab.filterShown) Layout();
            ShowWindow(side.filter, tab.filterShown ? SW_SHOWNA : SW_HIDE);
            ShowWindow(side.filterClose, tab.filterShown ? SW_SHOWNA : SW_HIDE);
            if (!tab.filterShown) Layout();
        }
    }

    void ApplyNameFilter(int i) {
        auto& tab = sides_[i].Current();
        if (operating_ || tab.Busy()) return;
        KillTimer(window_, filterTimer + i);
        if (tab.InRegistry()) {
            tab.registry.SetFilter(tab.filterText);
            return;
        }
        const auto previous = tab.pane.NameFilter();
        if (previous == tab.filterText) return;
        const auto result = tab.pane.SetNameFilter(tab.filterText);
        if (FAILED(result)) {
            tab.filterText = previous;
            UpdateFilterBar(i);
            Error(L10n(L"Could not filter the file list."), result);
        }
    }

    void OpenFilter() {
        const int i = active_;
        auto& side = sides_[i];
        auto& tab = side.Current();
        if (tab.Busy()) return;
        std::wstring folder;
        if (!tab.InRegistry() && FAILED(GetCurrentDirectoryPath(tab.pane.Browser(), folder))) {
            Info(L10n(L"Open a file-system folder before using the quick filter."));
            return;
        }
        tab.filterShown = true;
        UpdateFilterBar(i);
        SetFocus(side.filter);
        SendMessageW(side.filter, EM_SETSEL, 0, -1);
    }

    void ClearFilter(int i) {
        auto& tab = sides_[i].Current();
        if (!tab.filterShown || tab.Busy()) return;
        tab.filterText.clear();
        ApplyNameFilter(i);
        if (tab.filterText.empty()) {
            tab.filterShown = false;
            UpdateFilterBar(i);
        }
        FocusSide(i);
    }

    void RunTransfer(bool move) {
        if (!CanTransfer()) return;
        const int source = active_;
        bool queuedBehindAnother = false;
        operating_ = true;
        const HRESULT result = transferQueue_.Enqueue(window_, transferQueueChanged,
            sides_[source].Current().pane.Browser(), sides_[1 - source].Current().pane.Browser(),
            move, queuedBehindAnother);
        operating_ = false;
        FocusSide(source);
        if (result == S_FALSE) Info(L10n(L"Select the items to transfer in the active pane."));
        else if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return;
        else if (result == HRESULT_FROM_WIN32(ERROR_DIRECTORY))
            Info(L10n(L"Open a local or network folder in the destination pane."));
        else if (result == COPYENGINE_E_SAME_FILE) Info(L10n(L"Both panes show the same folder."));
        else if (FAILED(result)) Error(L10n(L"Could not complete the transfer."), result);
        else if (queuedBehindAnother) ShowTransferQueueView(window_, transferQueue_, false);
    }

    Settings Snapshot() const {
        Settings snapshot;
        snapshot.restoreSession = settings_.restoreSession;
        snapshot.showHidden = settings_.showHidden;
        snapshot.compactView = settings_.compactView;
        snapshot.showMenuIcons = settings_.showMenuIcons;
        snapshot.showToolbar = settings_.showToolbar;
        snapshot.showToolbarCaptions = settings_.showToolbarCaptions;
        snapshot.toolbarCommands = settings_.toolbarCommands;
        snapshot.svgBackground = settings_.svgBackground;
        snapshot.language = settings_.language;
        snapshot.appearance = settings_.appearance;
        snapshot.favorites = settings_.favorites;
        snapshot.editor = settings_.editor;
        snapshot.editorFont = settings_.editorFont;
        snapshot.fileComparison = settings_.fileComparison;
        snapshot.folderSynchronization = settings_.folderSynchronization;
        snapshot.commandHistory = settings_.commandHistory;
        snapshot.recentFolders = settings_.recentFolders;
        snapshot.recentFolderLimit = settings_.recentFolderLimit;
        snapshot.folderViews = settings_.folderViews;
        snapshot.activePane = active_;
        WINDOWPLACEMENT placement{};
        placement.length = sizeof(placement);
        if (GetWindowPlacement(window_, &placement)) snapshot.window = placement;
        for (int i = 0; i < 2; ++i) {
            const auto& side = sides_[i];
            snapshot.panels[i].selected = side.selected;
            for (const auto& tab : side.folders) {
                auto location = tab->InRegistry() ? tab->path : tab->pane.Location();
                snapshot.panels[i].tabs.push_back(location.empty() ? tab->path : std::move(location));
            }
        }
        return snapshot;
    }

    bool SavePreferences(Settings updated, const std::wstring& chosenPath = {}) {
        const auto count = std::min(settings_.recentFolders.size(), updated.recentFolderLimit);
        updated.recentFolders.assign(settings_.recentFolders.begin(), settings_.recentFolders.begin() + count);
        const HRESULT result = chosenPath.empty() || !_wcsicmp(chosenPath.c_str(), SettingsPath().c_str())
            ? SaveSettings(updated) : MoveSettings(updated, chosenPath);
        if (FAILED(result)) {
            Error(L10n(L"Could not save settings to the selected file."), result);
            return false;
        }
        const bool changedAppearance = settings_.appearance.mode != updated.appearance.mode ||
            settings_.appearance.accent != updated.appearance.accent;
        const bool changedMenu = settings_.showMenuIcons != updated.showMenuIcons;
        const bool changedToolbar = settings_.showToolbar != updated.showToolbar ||
            settings_.showToolbarCaptions != updated.showToolbarCaptions ||
            settings_.toolbarCommands != updated.toolbarCommands;
        settings_ = std::move(updated);
        UpdateRecentButtons();
        if (changedToolbar) {
            toolbar_.Show(window_, settings_.showToolbar, settings_.showToolbarCaptions, settings_.toolbarCommands);
            toolbar_.SetFont(font_, dpi_);
            UpdateToolbarCommands();
            Layout();
        }
        if (changedAppearance) RefreshAppearance();
        if (changedMenu) menuAppearance_.Apply(window_, settings_.showMenuIcons);
        UpdateSearchEditor(settings_.editor);
        SetEditorFontPreference(settings_.editorFont);
        return true;
    }

    void Favorite() {
        const auto& path = sides_[active_].Current().path;
        auto updated = Snapshot();
        const auto duplicate = std::find_if(updated.favorites.begin(), updated.favorites.end(),
            [&](const std::wstring& favorite) { return !_wcsicmp(favorite.c_str(), path.c_str()); });
        if (duplicate != updated.favorites.end()) {
            Info(L10n(L"This folder is already in your favorites."));
        } else if (updated.favorites.size() >= MaximumFavorites) {
            Info(L10n(L"You can save up to 100 favorite folders."));
        } else {
            updated.favorites.push_back(path);
            SavePreferences(std::move(updated));
        }
    }

    void RefreshView() {
        auto& tab = sides_[active_].Current();
        if (tab.InRegistry()) {
            const auto result = tab.registry.Refresh(tab.path, tab.filterText);
            if (FAILED(result)) Error(L10n(L"Could not open this Registry key."), result);
        } else tab.pane.Refresh();
    }

    void RunRegistryCommand(int i, int command) {
        auto& tab = sides_[i].Current();
        if (operating_ || !tab.InRegistry()) return;
        SetActive(i);
        auto& view = tab.registry;
        operating_ = true;
        bool changed = false;
        HRESULT result = S_OK;
        switch (command) {
        case RegistryNewKey: if (view.CanCreate()) changed = view.NewKey(window_); break;
        case RegistryRenameKey: if (view.CanRename()) changed = view.RenameKey(window_); break;
        case RegistryNewValue: if (view.CanCreate()) changed = view.NewValue(window_); break;
        case RegistryEditValue: if (view.CanEdit()) changed = view.EditValue(window_); break;
        case RegistryDeleteItem: if (view.CanDelete()) changed = view.DeleteItem(window_); break;
        case RegistryExport: if (view.CanExport()) result = view.ExportSelection(window_); break;
        }
        operating_ = false;
        if (FAILED(result)) Error(L10n(L"Could not export the registry selection."), result);
        if (changed) {
            for (auto& side : sides_) {
                for (auto& other : side.folders) {
                    if (other.get() != &tab && other->InRegistry() && other->registry.Window() &&
                        SameFolderViewPath(other->path, tab.path))
                        other->registry.Refresh(other->path, other->filterText);
                }
            }
        }
        FocusSide(i);
    }

    void RefreshHiddenItems() {
        HRESULT failure = S_OK;
        for (auto& side : sides_) {
            for (auto& tab : side.folders) {
                if (!tab->host) continue;
                const HRESULT result = tab->pane.SetShowHidden(settings_.showHidden);
                if (FAILED(result)) failure = result;
            }
        }
        FocusSide(active_);
        if (FAILED(failure)) Error(L10n(L"Could not refresh the hidden-items view."), failure);
    }

    void RunFileCommand(int command) {
        auto& tab = sides_[active_].Current();
        if (!tab.HasFileView()) return;
        Pane& pane = tab.pane;
        auto* browser = pane.Browser();
        HRESULT result = S_OK;
        if (command == RemoveFiles || command == RemovePermanently) {
            operating_ = true;
            result = DeleteSelection(window_, browser, command == RemovePermanently);
            operating_ = false;
            if (result == S_OK) RefreshView();
            if (result == S_FALSE) Info(L10n(L"Select the items to delete."));
            else if (result != HRESULT_FROM_WIN32(ERROR_CANCELLED) && FAILED(result))
                Error(L10n(L"Could not delete the items."), result);
            return;
        }
        if (command == NewFolder || command == NewFile) {
            NewItemPrompt prompt{command == NewFolder, {}, {}, {}};
            result = GetNewItemContext(browser, prompt.directory, prompt.name, prompt.createFolder);
            if (FAILED(result)) {
                Error(prompt.createFolder ? L10n(L"A folder cannot be created at this location.")
                                          : L10n(L"A file cannot be created at this location."), result);
            } else if (DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_NEW_FOLDER),
                                       window_, NewItemDialog, reinterpret_cast<LPARAM>(&prompt)) == IDOK) {
                pane.Refresh();
                if (!prompt.createFolder) {
                    result = EditFilePath(window_, prompt.createdPath, settings_.editor);
                    if (FAILED(result)) Error(L10n(L"The file was created, but the editor could not be started."), result);
                }
            }
            return;
        }
        if (command == ViewFile) {
            std::wstring path;
            result = GetSelectedFilePath(browser, path);
            if (result == S_OK) {
                result = ShowTextViewer(window_, path);
                if (FAILED(result)) Error(L10n(L"Could not display the file as text."), result);
                return;
            }
        } else {
            result = EditSelectedFile(window_, browser, settings_.editor);
        }
        if (result == S_FALSE || result == HRESULT_FROM_WIN32(ERROR_MORE_DATA) ||
            result == HRESULT_FROM_WIN32(ERROR_DIRECTORY)) Info(L10n(L"Select one file."));
        else if (FAILED(result)) Error(L10n(L"Could not launch the editor."), result);
    }

    void LaunchCommand() {
        const auto text = WindowText(command_);
        if (text.find_first_not_of(L" \t") == std::wstring::npos) return;
        const auto& tab = sides_[active_].Current();
        if (!tab.HasFileView()) return;
        const auto& pane = tab.pane;
        std::wstring directory;
        HRESULT result = GetCurrentDirectoryPath(pane.Browser(), directory);
        if (FAILED(result)) {
            Info(L10n(L"Open a file-system folder in the active pane before running a command."));
            return;
        }
        result = RunFolderCommand(directory, text);
        if (FAILED(result)) Error(L10n(L"Could not run the command."), result);
        else if (result == S_OK) {
            if (RememberCommand(settings_.commandHistory, text)) EnableWindow(commandHistoryButton_, TRUE);
            SetWindowTextW(command_, L"");
        }
    }

    void ResetCommandHistoryStep() {
        commandHistoryIndex_ = -1;
        commandDraft_.clear();
    }

    void StepCommandHistory(bool older) {
        const auto& history = settings_.commandHistory;
        if (history.empty()) return;
        if (older) {
            if (commandHistoryIndex_ < 0) commandDraft_ = WindowText(command_);
            commandHistoryIndex_ = std::min(commandHistoryIndex_ + 1, static_cast<int>(history.size()) - 1);
        } else if (commandHistoryIndex_ >= 0) --commandHistoryIndex_;
        else return;
        const auto& text = commandHistoryIndex_ < 0 ? commandDraft_ : history[commandHistoryIndex_];
        choosingHistory_ = true;
        SetWindowTextW(command_, text.c_str());
        choosingHistory_ = false;
        SendMessageW(command_, EM_SETSEL, text.size(), text.size());
    }

    void ShowCommandHistory() {
        auto& history = settings_.commandHistory;
        if (history.empty()) return;
        const auto count = history.size();
        const bool fromButton = GetFocus() == commandHistoryButton_;
        operating_ = true;
        const auto text = ShowCommandHistoryDialog(window_, commandHistoryButton_, history, WindowText(command_));
        operating_ = false;
        if (history.size() != count) {
            ResetCommandHistoryStep();
            EnableWindow(commandHistoryButton_, !history.empty());
            const HRESULT result = SaveSettings(Snapshot());
            if (FAILED(result)) Error(L10n(L"Could not save the command history."), result);
        }
        if (!text.empty() || fromButton) SetFocus(command_);
        if (text.empty()) return;
        SetWindowTextW(command_, text.c_str());
        SendMessageW(command_, EM_SETSEL, text.size(), text.size());
    }

    std::wstring ChooseRecentFolder(HWND anchor, std::vector<std::wstring> values) {
        if (values.empty()) return {};
        HMENU menu = CreatePopupMenu();
        if (!menu) return {};
        for (size_t i = 0; i < values.size(); ++i) {
            std::wstring label = values[i];
            if (label.size() > 100) label = label.substr(0, 48) + L"…" + label.substr(label.size() - 48);
            std::wstring display;
            for (const wchar_t c : label) {
                if (c == L'&') display += L'&';
                display += c == L'\t' ? L' ' : c;
            }
            AppendMenuW(menu, MF_STRING, i + 1, display.c_str());
        }
        RECT bounds{};
        GetWindowRect(anchor, &bounds);
        const auto choice = static_cast<UINT>(TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTALIGN,
            bounds.right, bounds.bottom, window_, nullptr));
        DestroyMenu(menu);
        return choice && choice <= values.size() ? std::move(values[choice - 1]) : std::wstring{};
    }

    void UpdateRecentButtons() {
        for (auto& side : sides_) side.pathBar.SetRecentAvailable(!settings_.recentFolders.empty());
    }

    void ShowRecentFolders(int i) {
        auto& side = sides_[i];
        if (operating_ || side.Current().Busy() || settings_.recentFolders.empty()) return;
        SetActive(i);
        const auto folder = ChooseRecentFolder(side.pathBar.RecentButton(), settings_.recentFolders);
        if (!folder.empty()) NavigatePath(i, folder, false);
    }

    void OpenHelp() {
        std::wstring path(32768, L'\0');
        const auto length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (!length || length >= path.size()) {
            Error(L10n(L"Could not open the user guide."), HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND));
            return;
        }
        path.resize(length);
        path.resize(path.find_last_of(L"\\/") + 1);
        path += _wcsicmp(CurrentLanguageCode().c_str(), L"cs") == 0 ? L"README-cz.md" : L"README-en.md";
        const HRESULT result = ShowTextViewer(window_, path);
        if (FAILED(result)) Error(L10n(L"Could not open the user guide."), result);
    }

    void InsertPathInCommand() {
        std::wstring path;
        auto& tab = sides_[active_].Current();
        if (!tab.HasFileView()) return;
        auto& pane = tab.pane;
        const HRESULT result = GetCommandTargetPath(pane.Browser(), path);
        if (FAILED(result)) {
            Info(L10n(L"Select an item or open a file-system folder to insert its path."));
            return;
        }
        const auto current = WindowText(command_);
        auto argument = path.find_first_of(L" \t&|<>()^%") == path.npos
            ? path : L"\"" + path + L"\"";
        if (!current.empty() && current.back() != L' ' && current.back() != L'\t')
            argument.insert(argument.begin(), L' ');
        if (current.size() + argument.size() > 8000) {
            Info(L10n(L"The path is too long for the command line."));
            return;
        }
        SetFocus(command_);
        SendMessageW(command_, EM_SETSEL, current.size(), current.size());
        SendMessageW(command_, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(argument.c_str()));
    }

    void FindFiles() {
        if (sides_[active_].Current().InRegistry()) {
            FindRegistry();
            return;
        }
        std::wstring directory;
        auto& pane = sides_[active_].Current().pane;
        if (!pane.Busy()) GetCurrentDirectoryPath(pane.Browser(), directory);
        ShowSearch(window_, directory, settings_.editor, [](HWND owner, const std::wstring& path) {
            auto* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(owner, GWLP_USERDATA));
            if (self) self->GoToSearchResult(self->active_, path);
        });
    }

    void OpenSvgThumbnails() {
        const auto& tab = sides_[active_].Current();
        if (!tab.HasFileView()) return;
        std::wstring folder;
        if (FAILED(GetCurrentDirectoryPath(tab.pane.Browser(), folder)) || folder.empty()) {
            Info(L10n(L"Open a file-system folder to view SVG thumbnails."));
            return;
        }
        svgGallerySide_ = active_;
        if (!ShowSvgGallery(window_, folder, [](HWND owner, const std::wstring& path) {
            auto* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(owner, GWLP_USERDATA));
            if (self) self->GoToSearchResult(self->svgGallerySide_, path);
        }, settings_.svgBackground, [](HWND owner, SvgBackground background) {
            auto* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(owner, GWLP_USERDATA));
            if (!self || self->settings_.svgBackground == background) return;
            auto updated = self->Snapshot();
            updated.svgBackground = background;
            self->SavePreferences(std::move(updated));
        })) Info(L10n(L"SVG thumbnails unavailable."));
    }

    void FindRegistry() {
        registrySearchSide_ = active_;
        const auto& tab = sides_[active_].Current();
        ShowRegistrySearch(window_, tab.InRegistry() ? tab.path : Registry::Root,
            [](HWND owner, const std::wstring& key, const std::wstring* valueName) {
                auto* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(owner, GWLP_USERDATA));
                if (!self || self->operating_) return;
                const int index = self->registrySearchSide_;
                SetForegroundWindow(owner);
                if (!self->BrowseRegistry(index, key) || !valueName) return;
                auto& tab = self->sides_[index].Current();
                if (!tab.registry.Select(*valueName, false) && tab.filterShown) {
                    self->ClearFilter(index);
                    tab.registry.Select(*valueName, false);
                }
            });
    }

    void SelectSearchResult(FolderTab& tab) {
        IShellView* view = nullptr;
        const HRESULT result = tab.pane.Browser()->GetCurrentView(IID_PPV_ARGS(&view));
        if (SUCCEEDED(result)) {
            view->SelectItem(ILFindLastID(tab.searchItem.get()),
                SVSI_SELECT | SVSI_DESELECTOTHERS | SVSI_FOCUSED | SVSI_ENSUREVISIBLE | SVSI_SELECTIONMARK);
            view->Release();
        }
        tab.searchItem.reset();
        tab.searchFolder.clear();
    }

    void GoToSearchResult(int side, const std::wstring& path) {
        auto& tab = sides_[side].Current();
        if (operating_ || !tab.HasFileView()) return;
        PIDLIST_ABSOLUTE raw = nullptr;
        HRESULT result = SHParseDisplayName(path.c_str(), nullptr, &raw, 0, nullptr);
        if (SUCCEEDED(result) && raw) {
            tab.searchItem.reset(raw);
            const std::unique_ptr<ITEMIDLIST, FolderTab::FreePidl> parent(ILCloneFull(raw));
            PWSTR folder = nullptr;
            if (parent && ILRemoveLastID(parent.get()))
                result = SHGetNameFromIDList(parent.get(), SIGDN_FILESYSPATH, &folder);
            else result = E_INVALIDARG;
            if (SUCCEEDED(result) && folder) tab.searchFolder = folder;
            CoTaskMemFree(folder);
        }
        if (FAILED(result) || !tab.searchItem || tab.searchFolder.empty()) {
            tab.searchItem.reset();
            tab.searchFolder.clear();
            Error(L10n(L"Could not go to the search result."), FAILED(result) ? result : E_FAIL);
            return;
        }
        SetForegroundWindow(window_);
        FocusSide(side);
        if (SameFolderViewPath(tab.path, tab.searchFolder)) SelectSearchResult(tab);
        else {
            result = tab.pane.Navigate(tab.searchFolder.c_str());
            if (FAILED(result)) {
                tab.searchItem.reset();
                tab.searchFolder.clear();
                Error(L10n(L"Could not go to the search result."), result);
            }
        }
    }

    void CompareOrSync(bool synchronize) {
        if (!CanTransfer()) return;
        auto* left = sides_[0].Current().pane.Browser();
        auto* right = sides_[1].Current().pane.Browser();
        HRESULT result = S_OK;
        const bool external = synchronize ? !settings_.folderSynchronization.program.empty()
                                          : !settings_.fileComparison.program.empty();
        if (synchronize) {
            std::wstring leftFolder, rightFolder;
            const auto leftResult = GetCurrentDirectoryPath(left, leftFolder);
            const auto rightResult = GetCurrentDirectoryPath(right, rightFolder);
            if (external) {
                if (FAILED(leftResult) || FAILED(rightResult) || leftFolder.empty() || rightFolder.empty()) {
                    Info(L10n(L"Open a file system folder in each pane to use the external synchronization program."));
                    return;
                }
                result = LaunchExternalTool(settings_.folderSynchronization, leftFolder, rightFolder);
            } else {
                result = ShowFolderSync(window_, leftFolder, rightFolder, settings_.fileComparison);
            }
            if (!external && result == S_OK) {
                for (auto& side : sides_) side.Current().pane.Refresh();
                FocusSide(active_);
            }
        } else {
            result = ComparePanelFiles(window_, left, right, active_,
                                       external ? &settings_.fileComparison : nullptr);
        }
        if (FAILED(result) && result != HRESULT_FROM_WIN32(ERROR_CANCELLED))
            Error(external ? L10n(L"Could not start the external tool.") :
                  synchronize ? L10n(L"Could not synchronize the folders.")
                              : L10n(L"Could not compare the files."), result);
    }

    void ApplyFolderViewRule(FolderTab& tab) {
        const auto style = FindFolderView(settings_.folderViews, tab.path);
        if (style) ChangeFolderView(tab.pane.Browser(), *style);
    }

    void ManageViewRules() {
        auto& tab = sides_[active_].Current();
        if (!tab.HasFileView()) return;
        FolderViewStyle style = FolderViewStyle::Details;
        ReadFolderView(tab.pane.Browser(), style);
        auto updated = Snapshot();
        if (EditFolderViews(window_, updated.folderViews, tab.path, style) &&
            SavePreferences(std::move(updated)) && !tab.pane.Busy())
            ApplyFolderViewRule(tab);
    }

    void ToggleCompactView() {
        if (Pane::HasWindowsCompactView()) {
            if (FAILED(Pane::ToggleWindowsCompactView())) ShowExplorerOptions();
            RefreshWindowsCompactView();
            return;
        }
        if (!CanTransfer()) return;
        auto updated = Snapshot();
        updated.compactView = !updated.compactView;
        if (!SavePreferences(std::move(updated))) return;
        compactFocus_ = active_;
        HRESULT failure = S_OK;
        for (auto& side : sides_) {
            for (auto& tab : side.folders) {
                if (!tab->host) continue;
                const HRESULT result = tab->pane.SetCompactView(settings_.compactView);
                if (FAILED(result)) failure = result;
                else if (tab->pane.ChangingLayout()) ShowWindow(tab->host, SW_HIDE);
            }
        }
        RestoreFocusAfterCompact();
        if (FAILED(failure)) Error(L10n(L"Could not switch the layout of a pane."), failure);
    }

    void RefreshWindowsCompactView() {
        const bool compact = Pane::UsesWindowsCompactView();
        if (windowsCompact_ == compact) return;
        windowsCompact_ = compact;
        for (auto& side : sides_)
            for (auto& tab : side.folders) tab->pane.RefreshWindowsCompactView();
    }

    void ToggleHiddenItems() {
        auto updated = Snapshot();
        updated.showHidden = !updated.showHidden;
        if (SavePreferences(std::move(updated))) RefreshHiddenItems();
    }

    void RestoreFocusAfterCompact() {
        if (compactFocus_ < 0 || sides_[0].Current().pane.ChangingLayout() ||
            sides_[1].Current().pane.ChangingLayout()) return;
        const int index = compactFocus_;
        compactFocus_ = -1;
        if (GetActiveWindow() == window_ || IsChild(window_, GetFocus())) FocusSide(index);
        else SetActive(index);
    }

    void ShowExplorerOptions() {
        IOpenControlPanel* controlPanel = nullptr;
        HRESULT result = CoCreateInstance(CLSID_OpenControlPanel, nullptr, CLSCTX_INPROC_SERVER,
                                          IID_PPV_ARGS(&controlPanel));
        if (SUCCEEDED(result)) {
            result = controlPanel->Open(L"Microsoft.FolderOptions", nullptr, nullptr);
            controlPanel->Release();
        }
        if (FAILED(result)) Error(L10n(L"Could not open File Explorer Options."), result);
    }

    static bool HasRememberedSelection(const FolderTab& tab) {
        return !tab.rememberedSelectionFolder.empty() &&
            SameFolderViewPath(tab.path, tab.rememberedSelectionFolder);
    }

    void RunSelectionCommand(int command) {
        auto& tab = sides_[active_].Current();
        if (!tab.HasFileView()) return;
        auto* browser = tab.pane.Browser();
        HRESULT result = S_OK;
        PCWSTR failure = L10n(L"Could not change the selection.");
        std::vector<std::wstring> names;
        switch (command) {
        case SelectGroup: case DeselectGroup: {
            std::wstring mask;
            result = PromptSelectionMask(window_, command == SelectGroup, mask);
            if (result == S_OK)
                result = ChangePanelSelection(browser,
                    command == SelectGroup ? SelectionChange::Select : SelectionChange::Deselect, mask);
            break;
        }
        case SelectAll: case DeselectAll: case InvertSelection:
            result = ChangePanelSelection(browser, command == SelectAll ? SelectionChange::Select
                : command == DeselectAll ? SelectionChange::Deselect : SelectionChange::Invert);
            break;
        case SelectByExtension:
            result = SelectMatchingExtension(browser);
            if (result == S_FALSE) Info(L10n(L"Place the cursor on a file to select files with the same extension."));
            break;
        case RememberSelection:
            result = CapturePanelSelection(browser, names);
            if (SUCCEEDED(result)) {
                tab.rememberedSelection = std::move(names);
                tab.rememberedSelectionFolder = tab.path;
            }
            failure = L10n(L"Could not remember the selection.");
            break;
        case RestoreSelection:
            if (HasRememberedSelection(tab)) result = RestorePanelSelection(browser, tab.rememberedSelection);
            else Info(L10n(L"There is no remembered selection for this folder."));
            break;
        case SaveSelection:
            result = CapturePanelSelection(browser, names);
            if (SUCCEEDED(result)) result = SavePanelSelection(window_, names);
            failure = L10n(L"Could not save the selection.");
            break;
        case LoadSelection:
            result = LoadPanelSelection(window_, names);
            if (result == S_OK) result = RestorePanelSelection(browser, names);
            failure = L10n(L"Could not load the selection.");
            break;
        case CopyNames: case CopyPaths: case CopyDetails: case CopyPathsAndDetails: {
            constexpr PanelClipboardFormat formats[]{PanelClipboardFormat::Names, PanelClipboardFormat::Paths,
                PanelClipboardFormat::Details, PanelClipboardFormat::PathsAndDetails};
            result = CopyPanelSelection(window_, browser, formats[command - CopyNames]);
            if (result == S_FALSE) Info(L10n(L"Select the items to copy to the clipboard."));
            failure = L10n(L"Could not copy the selected items to the clipboard.");
            break;
        }
        }
        if (FAILED(result)) Error(failure, result);
    }

    void ComparePaneFolders(bool hideIdentical) {
        if (!CanTransfer()) return;
        const auto result = ComparePanelFolders(sides_[0].Current().pane, sides_[1].Current().pane, hideIdentical);
        if (result == HRESULT_FROM_WIN32(ERROR_DIRECTORY))
            Info(L10n(L"Open a file system folder in each pane to compare them."));
        else if (FAILED(result)) Error(L10n(L"Could not compare the folders."), result);
    }

    void RunCommand(int command) {
        if (operating_) return;
        Side& side = sides_[active_];
        if (command >= ViewExtraLarge && command <= ViewContent) {
            if (side.Current().HasFileView()) {
                auto& tab = side.Current();
                const auto style = viewStyles[command - ViewExtraLarge];
                const HRESULT result = ChangeFolderView(tab.pane.Browser(), style);
                if (FAILED(result)) Error(L10n(L"Could not set this view mode."), result);
                else RememberFolderView(settings_.folderViews, tab.path, style);
            }
            return;
        }
        if (command >= SelectGroup && command <= CopyPathsAndDetails) {
            RunSelectionCommand(command);
            return;
        }
        switch (command) {
        case Back: case Forward: case Up: case ThisPC: case Root: Navigate(active_, command); break;
        case Copy: case Move: RunTransfer(command == Move); break;
        case OpenTransferQueue: ShowTransferQueueView(window_, transferQueue_); break;
        case AddTab: NewTab(active_, side.Current().path); break;
        case CloseTab: RemoveTab(active_, side.selected); break;
        case NextTab: case PreviousTab: StepTab(command == PreviousTab); break;
        case LocationsLeft: case LocationsRight: OpenLocations(command == LocationsRight ? 1 : 0); break;
        case SwitchPane: FocusSide(1 - active_); break;
        case FocusAddress: side.pathBar.BeginEdit(true); break;
        case OpenAddress: {
            const auto path = NormalizeEnteredPath(WindowText(side.pathBar.Edit()));
            if (!path.empty()) NavigatePath(active_, path, true);
            break;
        }
        case FocusCommand: if (side.Current().HasFileView()) SetFocus(command_); break;
        case ExecuteCommand: LaunchCommand(); break;
        case OpenInOtherPane: OpenFolderInOtherPane(); break;
        case RecentFolders: ShowRecentFolders(active_); break;
        case CommandHistory: ShowCommandHistory(); break;
        case OpenNameFilter: OpenFilter(); break;
        case ClearNameFilter: ClearFilter(active_); break;
        case InsertCommandPath: InsertPathInCommand(); break;
        case FindInFolders: FindFiles(); break;
        case RegistryFind: FindRegistry(); break;
        case RegistryNewKey: case RegistryRenameKey: case RegistryNewValue:
        case RegistryEditValue: case RegistryDeleteItem: case RegistryExport:
            RunRegistryCommand(active_, command);
            break;
        case CompareFiles: case SynchronizeFolders: CompareOrSync(command == SynchronizeFolders); break;
        case CompareFolders: case SelectNewerAndHideIdentical:
            ComparePaneFolders(command == SelectNewerAndHideIdentical);
            break;
        case ViewFile: case EditFile: case NewFolder: case NewFile: case RemoveFiles: case RemovePermanently:
            RunFileCommand(command);
            break;
        case Refresh: RefreshView(); break;
        case ManageFolderViews: ManageViewRules(); break;
        case ExplorerFolderOptions: ShowExplorerOptions(); break;
        case CompactFolderView: ToggleCompactView(); break;
        case ShowHiddenItems: ToggleHiddenItems(); break;
        case SvgThumbnails: OpenSvgThumbnails(); break;
        case Help: OpenHelp(); break;
        case Properties: {
            if (!side.Current().HasFileView()) break;
            const HRESULT result = ShowSelectionProperties(side.Current().pane.Browser());
            if (result == S_FALSE) Info(L10n(L"Select the item whose properties you want to view."));
            else if (FAILED(result)) Error(L10n(L"Could not display the properties."), result);
            break;
        }
        case AddFavorite: Favorite(); break;
        case OpenSettings: {
            SettingsPrompt prompt{Snapshot(), SettingsPath(), AvailableLanguages()};
            if (DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_SETTINGS),
                                window_, SettingsDialog, reinterpret_cast<LPARAM>(&prompt)) == IDOK) {
                const bool changed = prompt.values.language != settings_.language;
                if (SavePreferences(std::move(prompt.values), prompt.path) && changed)
                    Info(L10n(L"The new language will be used the next time DvouPanel starts."));
            }
            break;
        }
        case Exit: SendMessageW(window_, WM_CLOSE, 0, 0); break;
        }
    }

    void TabNavigated(UINT_PTR id, HRESULT result) {
        for (int i = 0; i < 2; ++i) {
            Side& side = sides_[i];
            for (size_t j = 0; j < side.folders.size(); ++j) {
                FolderTab& tab = *side.folders[j];
                if (tab.id != id) continue;
                const bool changingLayout = tab.pane.ChangingLayout();
                if (tab.pane.ContinueLayoutChange(result)) return;
                if (tab.InRegistry()) {
                    RestoreFocusAfterCompact();
                    return;
                }
                if (SUCCEEDED(result)) {
                    tab.initializing = false;
                    auto location = tab.pane.Location();
                    if (!location.empty()) {
                        if (!SameFolderViewPath(tab.path, location)) {
                            tab.filterText.clear();
                            tab.filterShown = false;
                            if (j == side.selected) {
                                KillTimer(window_, filterTimer + i);
                                UpdateFilterBar(i);
                            }
                        }
                        tab.path = std::move(location);
                        PCWSTR afterRoot = nullptr;
                        if (!changingLayout && j == side.selected && settings_.recentFolderLimit &&
                            SUCCEEDED(PathCchSkipRoot(tab.path.c_str(), &afterRoot)) &&
                            RememberRecentFolder(settings_.recentFolders, tab.path, settings_.recentFolderLimit))
                            UpdateRecentButtons();
                    }
                    ApplyFolderViewRule(tab);
                    if (tab.searchItem && SameFolderViewPath(tab.path, tab.searchFolder)) {
                        if (j == side.selected && i == active_ && GetActiveWindow() == window_) FocusSide(i);
                        SelectSearchResult(tab);
                    }
                } else if (tab.initializing) {
                    UseFallback(tab);
                }
                tab.searchItem.reset();
                tab.searchFolder.clear();
                UpdateTabLabel(i, j);
                if (changingLayout && j == side.selected) ShowWindow(tab.host, SW_SHOWNA);
                if (j == side.selected) UpdateAddress(i);
                RestoreFocusAfterCompact();
                if (startupFocus_ && !sides_[0].Current().Busy() && !sides_[1].Current().Busy()) {
                    startupFocus_ = false;
                    FocusSide(active_);
                }
                return;
            }
        }
    }

    LRESULT Handle(UINT msg, WPARAM w, LPARAM l) {
        if (msg != AppearanceChanged && IsAppearanceChange(msg, l))
            PostMessageW(window_, AppearanceChanged, 0, 0);
        if (msg >= WM_CTLCOLORMSGBOX && msg <= WM_CTLCOLORSTATIC) {
            const auto control = reinterpret_cast<HWND>(l);
            const auto text = control == sides_[active_].pathBar.Edit()
                ? std::optional<COLORREF>(CurrentTheme().accentText) : std::nullopt;
            if (const auto brush = ThemeColorControl(reinterpret_cast<HDC>(w), control, msg, text))
                return reinterpret_cast<LRESULT>(brush);
        }
        switch (msg) {
        case WM_CREATE:
            windowsCompact_ = Pane::UsesWindowsCompactView();
            if (!CreateControls()) return -1;
            RefreshAppearance(true);
            UpdateToolbarCommands();
            WatchSystemAppearance(window_);
            if (Pane::HasWindowsCompactView()) SetTimer(window_, windowsCompactTimer, 500, nullptr);
            return 0;
        case AppearanceChanged:
            RefreshAppearance();
            return 0;
        case WM_MEASUREITEM:
            if (menuAppearance_.Measure(*reinterpret_cast<MEASUREITEMSTRUCT*>(l))) return TRUE;
            break;
        case WM_DRAWITEM: {
            const auto& draw = *reinterpret_cast<const DRAWITEMSTRUCT*>(l);
            if (draw.CtlType == ODT_BUTTON) {
                if (commandHistoryButton_ == draw.hwndItem) {
                    DrawPaneButton(draw, dpi_, PaneButtonGlyph::DownArrow);
                    return TRUE;
                }
                for (const auto& side : sides_) {
                    if (side.plus == draw.hwndItem || side.navigation[0] == draw.hwndItem ||
                        side.navigation[1] == draw.hwndItem) {
                        DrawPaneButton(draw, dpi_, PaneButtonGlyph::Caption);
                        return TRUE;
                    }
                }
            }
            if (menuAppearance_.Draw(draw)) return TRUE;
            break;
        }
        case WM_MENUCHAR: {
            LRESULT result = 0;
            if (menuAppearance_.Mnemonic(w, reinterpret_cast<HMENU>(l), result)) return result;
            break;
        }
        case WM_SIZE:
            if (w != SIZE_MINIMIZED && command_ && !changingDpi_) Layout();
            return 0;
        case WM_GETMINMAXINFO: {
            auto* info = reinterpret_cast<MINMAXINFO*>(l);
            info->ptMinTrackSize = {Px(810), Px(400)};
            MONITORINFO monitor{};
            monitor.cbSize = sizeof(monitor);
            if (GetMonitorInfoW(MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST), &monitor)) {
                info->ptMinTrackSize.x = std::min(info->ptMinTrackSize.x, monitor.rcWork.right - monitor.rcWork.left);
                info->ptMinTrackSize.y = std::min(info->ptMinTrackSize.y, monitor.rcWork.bottom - monitor.rcWork.top);
            }
            return 0;
        }
        case WM_DPICHANGED: {
            dpi_ = LOWORD(w);
            SetFonts();
            const auto* rect = reinterpret_cast<RECT*>(l);
            changingDpi_ = true;
            SetWindowPos(window_, nullptr, rect->left, rect->top,
                         rect->right - rect->left, rect->bottom - rect->top, SWP_NOZORDER | SWP_NOACTIVATE);
            changingDpi_ = false;
            menuAppearance_.Apply(window_, settings_.showMenuIcons);
            Layout();
            return 0;
        }
        case WM_ERASEBKGND: {
            const auto dc = reinterpret_cast<HDC>(w);
            RECT area{};
            GetClientRect(window_, &area);
            FillRect(dc, &area, ThemeBackgroundBrush());
            return TRUE;
        }
        case WM_PAINT: {
            PAINTSTRUCT paint{};
            HDC dc = BeginPaint(window_, &paint);
            RECT outline = sides_[active_].viewBounds;
            InflateRect(&outline, 1, 1);
            SetDCBrushColor(dc, CurrentTheme().accent);
            FrameRect(dc, &outline, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            EndPaint(window_, &paint);
            return 0;
        }
        case WM_INITMENUPOPUP: {
            const HMENU menu = reinterpret_cast<HMENU>(w);
            const auto& side = sides_[active_];
            const auto& tab = side.Current();
            if (Pane::HasWindowsCompactView() && GetMenuState(menu, CompactFolderView, MF_BYCOMMAND) != static_cast<UINT>(-1))
                RefreshWindowsCompactView();
            for (int i = 0, count = GetMenuItemCount(menu); i < count; ++i) {
                const int id = static_cast<int>(GetMenuItemID(menu, i));
                if (ToolbarCommands::Find(id))
                    EnableMenuItem(menu, i, MF_BYPOSITION | (CommandAvailable(id) ? MF_ENABLED : MF_GRAYED));
                if (IsToggleCommand(id)) CheckMenuItem(menu, i, MF_BYPOSITION | (CommandChecked(id) ? MF_CHECKED : MF_UNCHECKED));
            }
            if (GetMenuState(menu, ViewExtraLarge, MF_BYCOMMAND) != static_cast<UINT>(-1)) {
                FolderViewStyle style;
                const bool available = tab.HasFileView() && SUCCEEDED(ReadFolderView(tab.pane.Browser(), style));
                for (UINT id = ViewExtraLarge; id <= ViewContent; ++id) {
                    CheckMenuItem(menu, id, MF_BYCOMMAND | MF_UNCHECKED);
                    if (available && viewStyles[id - ViewExtraLarge] == style)
                        CheckMenuRadioItem(menu, ViewExtraLarge, ViewContent, id, MF_BYCOMMAND);
                }
            }
            return 0;
        }
        case WM_COMMAND: {
            if (operating_) return 0;
            const int id = LOWORD(w), event = HIWORD(w);
            if (id == ToolbarMore) {
                PostMessageW(window_, toolbarOverflowRequested, 0, 0);
                return 0;
            }
            if (id == CommandField) {
                if (event == EN_CHANGE && !choosingHistory_) ResetCommandHistoryStep();
                return 0;
            }
            if (id == CommandHistoryButton && event == BN_CLICKED) {
                RunCommand(CommandHistory);
                return 0;
            }
            for (int i = 0; i < 2; ++i) {
                Side& side = sides_[i];
                const int command = id - i * 10;
                if (command == FilterField) {
                    if (event == EN_SETFOCUS) SetActive(i);
                    if (event == EN_CHANGE && !side.settingFilterText && side.Current().filterShown) {
                        side.Current().filterText = WindowText(side.filter);
                        if (!SetTimer(window_, filterTimer + i, 180, nullptr)) ApplyNameFilter(i);
                    }
                    return 0;
                }
                if (command == FilterClose && event == BN_CLICKED) {
                    ClearFilter(i);
                    return 0;
                }
                if (command == Address) {
                    if (event == EN_SETFOCUS) SetActive(i);
                    if (event == EN_KILLFOCUS) {
                        side.pathBar.EndEdit();
                        UpdateAddress(i);
                    }
                    return 0;
                }
                if (command == Locations) {
                    if (event == CBN_DROPDOWN) {
                        SetActive(i);
                        FillLocations(i);
                    } else if (event == CBN_SELENDOK) {
                        const LRESULT item = SendMessageW(side.locations, CB_GETCURSEL, 0, 0);
                        if (item != CB_ERR)
                            PostMessageW(window_, locationChosen, i,
                                         SendMessageW(side.locations, CB_GETITEMDATA, item, 0));
                    } else if (event == CBN_SELENDCANCEL) {
                        SendMessageW(side.locations, CB_SETCURSEL, CB_ERR, 0);
                    } else if (event == CBN_CLOSEUP) {
                        side.locationInput.Reset();
                    }
                    return 0;
                }
                if (event == BN_CLICKED && (command == NavRoot || command == NavUp)) {
                    Navigate(i, command == NavRoot ? Root : Up);
                    return 0;
                }
                if (event == BN_CLICKED && command == TabPlus) {
                    SetActive(i);
                    NewTab(i, side.Current().path);
                    return 0;
                }
            }
            RunCommand(id);
            return 0;
        }
        case WM_TIMER:
            if (w == windowsCompactTimer) {
                RefreshWindowsCompactView();
                return 0;
            }
            if (w == filterTimer || w == filterTimer + 1) {
                ApplyNameFilter(static_cast<int>(w - filterTimer));
                return 0;
            }
            break;
        case WM_NOTIFY: {
            auto* notice = reinterpret_cast<NMHDR*>(l);
            if (notice->hwndFrom == toolbar_.Window()) {
                if (notice->code == NM_CUSTOMDRAW)
                    return toolbar_.Draw(*reinterpret_cast<const NMCUSTOMDRAW*>(l));
                if (notice->code == TBN_GETINFOTIPW) {
                    toolbar_.Tooltip(*reinterpret_cast<NMTBGETINFOTIPW*>(l));
                    return 0;
                }
            }
            if (!operating_ && notice->code == NM_DBLCLK) {
                for (int i = 0; i < 2; ++i) {
                    const auto& tab = sides_[i].Current();
                    if (tab.InRegistry() && notice->hwndFrom == tab.registry.Window()) {
                        if (reinterpret_cast<NMITEMACTIVATE*>(l)->iItem >= 0) OpenRegistrySelection(i);
                        return 0;
                    }
                }
            }
            if (!operating_ && (notice->code == PathBarNavigate || notice->code == PathBarRecent ||
                                notice->code == PathBarOpenOtherTab)) {
                for (int i = 0; i < 2; ++i) {
                    if (notice->hwndFrom != sides_[i].pathBar.Window()) continue;
                    if (notice->code == PathBarRecent) PostMessageW(window_, recentFoldersRequested, i, 0);
                    else {
                        const auto* destination = reinterpret_cast<const PathBarNavigation*>(notice);
                        if (notice->code == PathBarOpenOtherTab) {
                            const int other = 1 - i;
                            NewTab(other, destination->path, other == active_);
                        } else NavigatePath(i, destination->path, false);
                    }
                    break;
                }
                return 0;
            }
            if (!operating_ && notice->code == TCN_SELCHANGE) {
                for (int i = 0; i < 2; ++i) {
                    if (notice->hwndFrom == sides_[i].tabs)
                        SelectTab(i, static_cast<size_t>(TabCtrl_GetCurSel(sides_[i].tabs)));
                }
            }
            break;
        }
        case navigationChanged: TabNavigated(w, static_cast<HRESULT>(l)); return 0;
        case recentFoldersRequested:
            if (w < sides_.size()) ShowRecentFolders(static_cast<int>(w));
            return 0;
        case toolbarOverflowRequested:
            if (!operating_) toolbar_.ShowOverflow(window_);
            return 0;
        case transferQueueChanged:
            transferQueueDirty_ = true;
            return 0;
        case tabReordered:
        case tabMiddleClosed:
            if (!operating_ && (w == Tabs || w == Tabs + 10)) {
                const int i = w == Tabs ? 0 : 1;
                if (msg == tabReordered) ReorderTab(i, LOWORD(l), HIWORD(l));
                else RemoveTab(i, static_cast<size_t>(l));
            }
            return 0;
        case locationChosen: {
            auto& side = sides_[w];
            const auto index = static_cast<size_t>(l);
            SendMessageW(side.locations, CB_SETCURSEL, CB_ERR, 0);
            if (index < side.places.size())
                NavigatePath(static_cast<int>(w), LocationDestination(static_cast<int>(w), side.places[index]), false);
            return 0;
        }
        case WM_SETFOCUS:
            if (!startupFocus_ || (!sides_[0].Current().Busy() && !sides_[1].Current().Busy())) {
                startupFocus_ = false;
                FocusSide(active_);
            }
            return 0;
        case WM_CLOSE:
            if (!operating_) {
                if (transferQueue_.Pending()) {
                    ShowTransferQueueView(window_, transferQueue_);
                    return 0;
                }
                const HRESULT result = SaveSettings(Snapshot());
                if (SUCCEEDED(result) || MessageBoxW(window_,
                    (L10n(L"Could not save the settings. Exit anyway?\n\n") +
                     SystemError(result)).c_str(), L"DvouPanel", MB_YESNO | MB_ICONWARNING) == IDYES)
                    DestroyWindow(window_);
            }
            return 0;
        case WM_ENDSESSION:
            if (w) SaveSettings(Snapshot());
            return 0;
        case WM_DESTROY:
            StopWatchingSystemAppearance();
            CloseSearch();
            CloseRegistrySearch();
            CloseSvgGallery();
            CloseTransferQueueView();
            toolbar_.Show(window_, false, false, {});
            for (auto& side : sides_) {
                for (auto& tab : side.folders) {
                    tab->registry.Close();
                    tab->pane.Close();
                }
            }
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(window_, msg, w, l);
    }
};

HMENU CreateMainMenu() {
    HMENU bar = CreateMenu();
    const auto popup = [bar](PCWSTR title) {
        HMENU menu = CreatePopupMenu();
        AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(menu), title);
        return menu;
    };
    const auto item = [](HMENU menu, int id, PCWSTR text = nullptr) {
        if (!text) {
            const auto* action = ToolbarCommands::Find(id);
            if (!action) return;
            text = L10n(action->label);
        }
        AppendMenuW(menu, MF_STRING, id, text);
    };
    HMENU file = popup(L10n(L"&File"));
    item(file, ViewFile);
    item(file, EditFile);
    item(file, NewFile);
    item(file, Copy);
    item(file, Move);
    item(file, NewFolder);
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    item(file, RemoveFiles);
    item(file, RemovePermanently);
    item(file, Properties);
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    item(file, RegistryNewKey);
    item(file, RegistryRenameKey);
    item(file, RegistryNewValue);
    item(file, RegistryEditValue);
    item(file, RegistryDeleteItem);
    item(file, RegistryExport);
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    item(file, Exit);
    HMENU select = popup(L10n(L"Se&lect"));
    item(select, SelectGroup);
    item(select, DeselectGroup);
    item(select, SelectAll);
    item(select, DeselectAll);
    item(select, InvertSelection);
    item(select, SelectByExtension);
    AppendMenuW(select, MF_SEPARATOR, 0, nullptr);
    item(select, RememberSelection);
    item(select, RestoreSelection);
    item(select, SaveSelection);
    item(select, LoadSelection);
    AppendMenuW(select, MF_SEPARATOR, 0, nullptr);
    item(select, CopyNames);
    item(select, CopyPaths);
    item(select, CopyDetails);
    item(select, CopyPathsAndDetails);
    AppendMenuW(select, MF_SEPARATOR, 0, nullptr);
    item(select, CompareFolders);
    item(select, SelectNewerAndHideIdentical);
    HMENU nav = popup(L10n(L"&Go"));
    item(nav, LocationsLeft);
    item(nav, LocationsRight);
    item(nav, SwitchPane);
    item(nav, OpenInOtherPane);
    item(nav, RecentFolders);
    item(nav, FocusAddress);
    item(nav, OpenAddress);
    item(nav, FocusCommand);
    item(nav, CommandHistory);
    item(nav, InsertCommandPath);
    AppendMenuW(nav, MF_SEPARATOR, 0, nullptr);
    item(nav, Root);
    item(nav, Back);
    item(nav, Forward);
    item(nav, Up);
    item(nav, ThisPC);
    item(nav, Refresh);
    HMENU view = popup(L10n(L"&View"));
    for (UINT id = ViewExtraLarge; id <= ViewContent; ++id)
        item(view, id, FolderViewLabel(viewStyles[id - ViewExtraLarge]));
    AppendMenuW(view, MF_SEPARATOR, 0, nullptr);
    item(view, CompactFolderView, Pane::HasWindowsCompactView()
        ? L10n(L"&Compact view (Windows)") : L10n(L"&Compact view"));
    item(view, ShowHiddenItems);
    item(view, SvgThumbnails);
    item(view, OpenNameFilter);
    item(view, ClearNameFilter);
    item(view, ManageFolderViews);
    item(view, ExplorerFolderOptions);
    HMENU tabs = popup(L10n(L"&Tabs"));
    item(tabs, AddTab);
    item(tabs, CloseTab);
    item(tabs, NextTab);
    item(tabs, PreviousTab);
    HMENU tools = popup(L10n(L"T&ools"));
    item(tools, FindInFolders);
    item(tools, RegistryFind);
    AppendMenuW(tools, MF_SEPARATOR, 0, nullptr);
    item(tools, CompareFiles);
    item(tools, SynchronizeFolders);
    item(tools, OpenTransferQueue);
    HMENU settings = popup(L10n(L"&Settings"));
    item(settings, AddFavorite);
    item(settings, OpenSettings);
    HMENU help = popup(L10n(L"&Help"));
    item(help, Help);
    return bar;
}

int Run(HINSTANCE instance, int show, const Settings& saved) {
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES |
        ICC_TAB_CLASSES | ICC_BAR_CLASSES};
    InitCommonControlsEx(&controls);
    SetCurrentTheme(ResolveTheme(saved.appearance));
    MainWindow app(saved);
    int count = 0;
    LPWSTR* args = CommandLineToArgvW(GetCommandLineW(), &count);
    app.SetStartFolders(args, count);
    LocalFree(args);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = MainWindow::Procedure;
    wc.hInstance = instance;
    wc.hIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_DVOUPANEL), IMAGE_ICON,
        GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_SHARED));
    wc.hIconSm = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_DVOUPANEL), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = windowClass;
    const UINT systemDpi = GetDpiForSystem();
    int width = MulDiv(1366, systemDpi, 96), height = MulDiv(768, systemDpi, 96);
    RECT workArea{};
    int x = CW_USEDEFAULT, y = CW_USEDEFAULT;
    if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0)) {
        const int availableWidth = workArea.right - workArea.left;
        const int availableHeight = workArea.bottom - workArea.top;
        width = std::min(width, availableWidth);
        height = std::min(height, availableHeight);
        x = workArea.left + (availableWidth - width) / 2;
        y = workArea.top + (availableHeight - height) / 2;
    }
    const bool registered = RegisterClassExW(&wc) != 0;
    HMENU menu = registered ? CreateMainMenu() : nullptr;
    HWND window = registered ? CreateWindowExW(0, windowClass, L"DvouPanel",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, x, y, width, height,
        nullptr, menu, instance, &app) : nullptr;
    int result = 1;
    if (window) {
        if (saved.restoreSession && saved.window) {
            auto placement = *saved.window;
            const auto restoreShow = placement.showCmd;
            placement.showCmd = SW_HIDE;
            if (SetWindowPlacement(window, &placement) && show != SW_HIDE)
                show = static_cast<int>(restoreShow);
        }
        ShowWindow(window, show);
        UpdateWindow(window);
        MSG msg{};
        BOOL next = 0;
        while ((next = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
            if (!TranslateSearchMessage(msg) && !TranslateRegistrySearchMessage(msg) &&
                !TranslateSvgGalleryMessage(msg) && !TranslateTransferQueueViewMessage(msg) && !app.PreTranslate(msg)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            app.SyncFocus();
            app.UpdatePaneAppearance();
            app.UpdateTransfers();
            app.UpdateToolbarCommands();
        }
        result = next == 0 ? static_cast<int>(msg.wParam) : 1;
    }
    if (menu) DestroyMenu(menu);
    if (registered) UnregisterClassW(windowClass, instance);
    return result;
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    const auto saved = LoadSettings();
    InitializeLanguage(saved.language);
    SetEditorFontPreference(saved.editorFont);
    const HRESULT init = OleInitialize(nullptr);
    if (FAILED(init)) {
        MessageBoxW(nullptr, L10n(L"Could not start Windows Shell services."),
                    L"DvouPanel", MB_OK | MB_ICONERROR);
        return 1;
    }
    const int result = Run(instance, show, saved);
    OleUninitialize();
    return result;
}
