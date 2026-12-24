#pragma once

#include <windows.h>

namespace RegistryIcons {
void Apply(HWND list, UINT dpi);
int Index(bool key, DWORD type);
}
