#pragma once

#include <windows.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

struct LanguageChoice {
    std::wstring code;
    std::wstring name;
};

inline bool IsLanguageCode(std::wstring_view code) {
    return !code.empty() && code.size() <= 32 &&
        std::all_of(code.begin(), code.end(), [](wchar_t ch) {
            return (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') ||
                (ch >= L'0' && ch <= L'9') || ch == L'-' || ch == L'_';
        });
}

// An empty preference follows the Windows display language.
void InitializeLanguage(std::wstring_view requestedCode);
std::wstring CurrentLanguageCode();
DWORD LocalizedSystemMessageLanguage();
std::vector<LanguageChoice> AvailableLanguages();
PCWSTR L10n(PCWSTR englishSource);
void LocalizeDialog(HWND dialog);
