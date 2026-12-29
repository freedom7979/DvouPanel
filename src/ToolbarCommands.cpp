#include "ToolbarCommands.h"
#include "Commands.h"
#include "Localize.h"

#include <algorithm>

namespace ToolbarCommands {
const std::vector<Action>& Available() {
    using namespace Commands;
    static const std::vector<Action> actions{
        {ViewFile, "view-file", L"&View file\tF3"},
        {EditFile, "edit-file", L"&Edit file\tF4"},
        {NewFile, "new-file", L"&New file…\tShift+F4"},
        {Copy, "copy", L"&Copy to the other pane\tF5", L"Copy"},
        {Move, "move", L"&Move to the other pane\tF6", L"Move"},
        {NewFolder, "new-folder", L"New &folder\tF7"},
        {RemoveFiles, "remove-files", L"&Delete\tDel / F8"},
        {RemovePermanently, "remove-permanently", L"Delete &permanently\tShift+Del"},
        {Properties, "properties", L"P&roperties…\tAlt+Enter"},
        {RegistryNewKey, "registry-new-key", L"New registry &key…\tF7"},
        {RegistryRenameKey, "registry-rename-key", L"&Rename registry key…\tF2"},
        {RegistryNewValue, "registry-new-value", L"New registry &value…\tShift+F4"},
        {RegistryEditValue, "registry-edit-value", L"Edit re&gistry value…\tF4"},
        {RegistryDeleteItem, "registry-delete-item", L"Delete registr&y item…\tDel / F8"},
        {RegistryExport, "registry-export", L"&Export registry selection…"},
        {Exit, "exit", L"E&xit\tAlt+F4"},
        {SelectGroup, "select-group", L"&Select group…\tNum+"},
        {DeselectGroup, "deselect-group", L"&Deselect group…\tNum-"},
        {SelectAll, "select-all", L"Select &all\tCtrl+Num+"},
        {DeselectAll, "deselect-all", L"Deselect a&ll\tCtrl+Num-"},
        {InvertSelection, "invert-selection", L"&Invert selection\tNum*"},
        {SelectByExtension, "select-by-extension", L"Select all with the same &extension\tAlt+Num+"},
        {RememberSelection, "remember-selection", L"&Remember selection"},
        {RestoreSelection, "restore-selection", L"Res&tore selection\tNum/"},
        {SaveSelection, "save-selection", L"Save selection to &file…"},
        {LoadSelection, "load-selection", L"L&oad selection from file…"},
        {CopyNames, "copy-names", L"Copy selected &names to clipboard"},
        {CopyPaths, "copy-paths", L"Copy names with &paths to clipboard"},
        {CopyDetails, "copy-details", L"Copy names and detai&ls to clipboard"},
        {CopyPathsAndDetails, "copy-paths-and-details", L"Copy paths and details to clip&board"},
        {CompareFolders, "compare-folders", L"&Compare folders\tShift+F2"},
        {SelectNewerAndHideIdentical, "select-newer-and-hide-identical", L"Select ne&wer and hide identical files"},
        {LocationsLeft, "locations-left", L"&Left locations\tAlt+F1"},
        {LocationsRight, "locations-right", L"&Right locations\tAlt+F2"},
        {SwitchPane, "switch-pane", L"&Switch panes\tTab"},
        {OpenInOtherPane, "open-in-other-pane", L"Open &folder in the other pane\tCtrl+Shift+O"},
        {RecentFolders, "recent-folders", L"R&ecent folders…"},
        {FocusAddress, "focus-address", L"Enter &path\tCtrl+L"},
        {OpenAddress, "open-address", L"&Open the entered path\tEnter"},
        {FocusCommand, "focus-command", L"Co&mmand line\tCtrl+E"},
        {CommandHistory, "command-history", L"Command line &history…"},
        {InsertCommandPath, "insert-command-path", L"&Insert full path into command line\tCtrl+Shift+Enter"},
        {Root, "root", L"Current drive &root"},
        {Back, "back", L"&Back\tAlt+←"},
        {Forward, "forward", L"For&ward\tAlt+→"},
        {Up, "up", L"&Up one level\tBackspace / Alt+↑", L"Up"},
        {ThisPC, "this-pc", L"&This PC"},
        {Refresh, "refresh", L"&Refresh\tCtrl+R"},
        {ViewExtraLarge, "view-extra-large", L"Extra large icons"},
        {ViewLarge, "view-large", L"Large icons"},
        {ViewMedium, "view-medium", L"Medium icons"},
        {ViewSmall, "view-small", L"Small icons"},
        {ViewList, "view-list", L"List"},
        {ViewDetails, "view-details", L"Details"},
        {ViewTiles, "view-tiles", L"Tiles"},
        {ViewContent, "view-content", L"Content"},
        {CompactFolderView, "compact-folder-view", L"&Compact view"},
        {ShowHiddenItems, "show-hidden-items", L"Show &hidden items"},
        {SvgThumbnails, "svg-thumbnails", L"S&VG thumbnails…", L"SVG thumbnails"},
        {OpenNameFilter, "open-name-filter", L"&Quick name filter\tCtrl+S"},
        {ClearNameFilter, "clear-name-filter", L"Clear quick &filter\tEsc"},
        {ManageFolderViews, "manage-folder-views", L"&Saved DvouPanel views…"},
        {ExplorerFolderOptions, "explorer-folder-options", L"Windows File Explorer &Options…"},
        {AddTab, "add-tab", L"&New tab\tCtrl+T"},
        {CloseTab, "close-tab", L"&Close tab\tCtrl+W"},
        {NextTab, "next-tab", L"&Next tab\tCtrl+Tab"},
        {PreviousTab, "previous-tab", L"&Previous tab\tCtrl+Shift+Tab"},
        {FindInFolders, "find-in-folders", L"&Find…\tAlt+F7", L"Find"},
        {RegistryFind, "registry-find", L"Find in the &Registry…"},
        {CompareFiles, "compare-files", L"&Compare file contents…"},
        {SynchronizeFolders, "synchronize-folders", L"&Synchronize folders…"},
        {OpenTransferQueue, "open-transfer-queue", L"Transfer &queue…"},
        {AddFavorite, "add-favorite", L"&Add current folder to favorites"},
        {OpenSettings, "open-settings", L"&Settings…"},
        {Help, "help", L"Open &user guide\tF1"},
    };
    return actions;
}

const Action* Find(int command) {
    const auto& actions = Available();
    const auto found = std::find_if(actions.begin(), actions.end(),
                                    [command](const auto& action) { return action.command == command; });
    return found == actions.end() ? nullptr : &*found;
}

const Action* Find(std::string_view key) {
    const auto& actions = Available();
    const auto found = std::find_if(actions.begin(), actions.end(),
                                    [key](const auto& action) { return action.key == key; });
    return found == actions.end() ? nullptr : &*found;
}

std::vector<std::string> Defaults() {
    return {"back", "forward", "up", "refresh", "view-file", "edit-file", "copy", "move", "new-folder",
            "remove-files", "find-in-folders", "svg-thumbnails", "add-tab"};
}

std::wstring Label(const Action& action, bool includeShortcut) {
    const std::wstring_view caption = L10n(action.label);
    std::wstring label;
    for (size_t i = 0; i < caption.size(); ++i) {
        if (caption[i] == L'&' && i + 1 < caption.size()) {
            if (caption[i + 1] != L'&') continue;
            ++i;
        }
        if (caption[i] == L'\t') {
            if (!includeShortcut) break;
            label += L"  ";
        } else label += caption[i];
    }
    return label;
}

std::wstring Caption(const Action& action) {
    return action.caption ? L10n(action.caption) : Label(action);
}
}
