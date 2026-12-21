#pragma once

#include <windows.h>

// Messages to the parent use the tab control ID as WPARAM. The reorder message
// packs the source and final indices in LOWORD and HIWORD. The close message
// carries the clicked item's index in LPARAM.
bool AttachTabInput(HWND tab, UINT reorderMessage, UINT closeMessage);

// Height through the bottom of the native tabs, excluding the page area beneath them.
int TabStripHeight(HWND tab, UINT dpi);
