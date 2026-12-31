#pragma once

namespace Commands {
enum Command {
    NavRoot = 100, NavUp = 102, Address = 104, Locations, Tabs, TabPlus, FilterField, FilterClose,
    Copy = 201, Move, CommandField, ToolbarControl, ToolbarMore,
    CommandHistoryButton = 206,
    AddTab = 301, CloseTab, NextTab, PreviousTab, LocationsLeft, LocationsRight,
    OpenSettings, Exit, AddFavorite, SwitchPane, Refresh, FocusAddress, Back, Forward, Up,
    ThisPC, OpenAddress, Root, ViewFile, EditFile, NewFolder, RemoveFiles, RemovePermanently,
    FocusCommand, ExecuteCommand,
    ViewExtraLarge = 340, ViewLarge, ViewMedium, ViewSmall, ViewList, ViewDetails, ViewTiles, ViewContent,
    ManageFolderViews, ExplorerFolderOptions, CompactFolderView, ShowHiddenItems,
    InsertCommandPath = 360, FindInFolders, CompareFiles = 363, SynchronizeFolders, NewFile, Properties, Help,
    SelectGroup = 370, DeselectGroup, SelectAll, DeselectAll, InvertSelection, SelectByExtension,
    RememberSelection, RestoreSelection, SaveSelection, LoadSelection,
    CopyNames, CopyPaths, CopyDetails, CopyPathsAndDetails, CompareFolders, SelectNewerAndHideIdentical,
    OpenInOtherPane, RecentFolders, CommandHistory, OpenNameFilter, ClearNameFilter,
    RegistryNewKey, RegistryRenameKey, RegistryNewValue, RegistryEditValue, RegistryDeleteItem, RegistryFind,
    SvgThumbnails, RegistryExport, OpenTransferQueue
};

constexpr bool IsToggleCommand(int command) {
    return command == CompactFolderView || command == ShowHiddenItems || command == SelectNewerAndHideIdentical;
}
}
