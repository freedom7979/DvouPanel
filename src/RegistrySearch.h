#pragma once

#include <windows.h>
#include <string>

// For a value match, valueName points to the exact name, which may be empty.
using RegistrySearchItemCallback = void (*)(HWND, const std::wstring& key, const std::wstring* valueName);

void ShowRegistrySearch(HWND owner, const std::wstring& key, RegistrySearchItemCallback goTo);
bool TranslateRegistrySearchMessage(MSG& message);
void CloseRegistrySearch();
