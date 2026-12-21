#pragma once

#include "FolderViews.h"

bool EditFolderViews(HWND owner, std::vector<FolderViewRule>& rules,
                     const std::wstring& currentFolder, FolderViewStyle currentStyle);
