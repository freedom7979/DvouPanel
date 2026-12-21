#pragma once

#include <windows.h>
#include <shobjidl.h>

// S_FALSE means the source view has no selection. ERROR_DIRECTORY means
// the destination is virtual. COPYENGINE_E_SAME_FILE means the two views
// show the same folder. ERROR_CANCELLED can follow a partial transfer.
HRESULT TransferSelection(HWND owner, IExplorerBrowser* source,
                          IExplorerBrowser* destination, bool move);
