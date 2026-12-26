#pragma once

#include <windows.h>

enum class CommandIcon : unsigned char {
    None, View, Edit, AddFile, Copy, Move, AddFolder, Delete, Properties, AddValue,
    Rename, Exit, Select, Deselect, SelectAll, DeselectAll, Invert, Extension,
    Remember, Restore, Save, OpenFolder, Clipboard, ClipboardPath, Details, Compare,
    Newer, LeftPane, RightPane, SwitchPane, OtherPane, History, Path, OpenPath,
    Terminal, Drive, Back, Forward, Up, Computer, Refresh, Grid, List, Tiles,
    Compact, Hidden, Filter, ClearFilter, AddTab, CloseTab, NextTab, PreviousTab,
    Search, RegistrySearch, Sync, Favorite, Settings, Help, Gallery, Count
};

namespace CommandIcons {
CommandIcon IconForCommand(UINT command);
void Draw(HDC dc, CommandIcon icon, const RECT& box, COLORREF foreground);
}
