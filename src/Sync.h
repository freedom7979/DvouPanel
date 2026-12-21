#pragma once

#include "ExternalTools.h"

#include <windows.h>
#include <string>

HRESULT ShowFolderSync(HWND owner, const std::wstring& left, const std::wstring& right,
                       const ExternalTool& comparison = {});
