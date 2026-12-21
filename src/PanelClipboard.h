#pragma once

#include <windows.h>
#include <shlobj.h>

enum class PanelClipboardFormat { Names, Paths, Details, PathsAndDetails };

// S_FALSE means that the view has no selected items.
HRESULT CopyPanelSelection(HWND owner, IExplorerBrowser* browser, PanelClipboardFormat format);
