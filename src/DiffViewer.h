#pragma once

#include <windows.h>

#include <string>

// Opens a read-only comparison. Binary files are compared by their bytes.
HRESULT ShowFileComparison(HWND owner, const std::wstring& left, const std::wstring& right,
                           bool* saved = nullptr);
