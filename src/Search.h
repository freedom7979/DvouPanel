#pragma once

#include <windows.h>
#include <string>

// Reuse the modeless search window, or start a new window at directory.
using SearchItemCallback = void (*)(HWND, const std::wstring&);
void ShowSearch(HWND owner, const std::wstring& directory, const std::wstring& editor,
                SearchItemCallback goTo);
void UpdateSearchEditor(const std::wstring& editor);
bool TranslateSearchMessage(MSG& message);
void CloseSearch();
