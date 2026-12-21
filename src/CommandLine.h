#pragma once

#include <windows.h>
#include <string>

HRESULT RunFolderCommand(const std::wstring& directory, const std::wstring& command);
