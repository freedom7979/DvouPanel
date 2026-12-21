#pragma once

#include <windows.h>

#include <string>

// The recursive search and the preview use the same text decoder.
HRESULT LoadViewerText(const std::wstring& filepath, std::wstring& contents);

// Open a read-only text preview and optionally find the first match.
HRESULT ShowTextViewer(HWND owner, const std::wstring& filepath,
                       const std::wstring& initialSearch = {});
