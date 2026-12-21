#pragma once

#include <windows.h>

class Pane;

// Compare the directly visible filesystem entries by name, modified time and size.
// In hide mode, running the same command again restores both panels' full lists.
HRESULT ComparePanelFolders(Pane& left, Pane& right, bool hideIdentical);
