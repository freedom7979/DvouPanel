#include "EnteredPath.h"

#include <windows.h>
#include <algorithm>
#include <optional>
#include <string_view>

namespace {
constexpr std::wstring_view outerWhitespace = L" \t\r\n\v\f\u00a0\u202f\ufeff";
constexpr std::wstring_view tokenBoundaries = L"%[]\\/:=\t\r\n\"";

bool QuotePair(wchar_t first, wchar_t last) {
    return (first == last && (first == L'"' || first == L'\'' || first == L'`')) ||
        (first == L'\u201e' && last == L'\u201c') || (first == L'\u201c' && last == L'\u201d') ||
        (first == L'\u201a' && last == L'\u2018') || (first == L'\u2018' && last == L'\u2019') ||
        (first == L'\u00ab' && last == L'\u00bb');
}

std::wstring_view StripQuotes(std::wstring_view text) {
    while (text.size() >= 2 && QuotePair(text.front(), text.back())) {
        text.remove_prefix(1);
        text.remove_suffix(1);
    }
    return text;
}

bool Letter(wchar_t value) {
    return (value >= L'A' && value <= L'Z') || (value >= L'a' && value <= L'z');
}

std::wstring_view Scheme(std::wstring_view text) {
    const auto colon = text.find(L':');
    if (colon == text.npos || colon <= 1 || !Letter(text.front())) return {};
    const auto candidate = text.substr(0, colon);
    return std::all_of(candidate.begin() + 1, candidate.end(), [](wchar_t c) {
        return Letter(c) || (c >= L'0' && c <= L'9') || c == L'+' || c == L'-' || c == L'.';
    }) ? candidate : std::wstring_view{};
}

bool RegistryScheme(std::wstring_view scheme) {
    return !scheme.empty() && CompareStringOrdinal(scheme.data(), static_cast<int>(scheme.size()),
        L"registry", -1, TRUE) == CSTR_EQUAL;
}

bool OpaqueLocation(std::wstring_view text, std::wstring_view scheme) {
    return text.substr(0, 3) == L"::{" || (!scheme.empty() && !RegistryScheme(scheme));
}

std::optional<std::wstring> EnvironmentValue(std::wstring_view name) {
    const std::wstring key(name);
    SetLastError(ERROR_SUCCESS);
    const DWORD capacity = GetEnvironmentVariableW(key.c_str(), nullptr, 0);
    if (!capacity) {
        if (GetLastError() == ERROR_SUCCESS) return std::wstring{};
        return std::nullopt;
    }
    std::wstring value(capacity, L'\0');
    SetLastError(ERROR_SUCCESS);
    const DWORD count = GetEnvironmentVariableW(key.c_str(), value.data(), capacity);
    if (count >= capacity || (!count && GetLastError() != ERROR_SUCCESS)) return std::nullopt;
    value.resize(count);
    return value;
}

std::wstring ExpandVariables(std::wstring_view text) {
    std::wstring expanded;
    expanded.reserve(text.size());
    for (size_t index = 0; index < text.size();) {
        const wchar_t opener = text[index];
        if (opener == L'%' || opener == L'[') {
            const auto end = text.find_first_of(tokenBoundaries, index + 1);
            if (end != text.npos && end > index + 1 && text[end] == (opener == L'%' ? L'%' : L']')) {
                const auto value = EnvironmentValue(text.substr(index + 1, end - index - 1));
                if (value) expanded += *value;
                else expanded.append(text.substr(index, end - index + 1));
                index = end + 1;
                continue;
            }
        }
        expanded += opener;
        ++index;
    }
    return expanded;
}

std::wstring SimplifySeparators(std::wstring_view text, bool translateForwardSlashes = true) {
    std::wstring path;
    path.reserve(text.size());
    for (wchar_t character : text) {
        const bool separator = character == L'\\' || (translateForwardSlashes && character == L'/');
        if (!separator) path += character;
        // Keep both leading separators for UNC and Win32 device paths.
        else if (path.size() <= 1 || path.back() != L'\\') path += L'\\';
    }
    return path;
}
}

std::wstring NormalizeEnteredPath(std::wstring text) {
    const auto first = text.find_first_not_of(outerWhitespace);
    if (first == text.npos) return {};
    const auto last = text.find_last_not_of(outerWhitespace);
    const auto input = StripQuotes(std::wstring_view(text).substr(first, last - first + 1));
    const auto scheme = Scheme(input);
    if (OpaqueLocation(input, scheme)) return std::wstring(input);
    if (RegistryScheme(scheme)) {
        const auto firstSeparator = scheme.size() + 1;
        // A slash is legal in a registry key name. Treat it as a separator only
        // when the user explicitly starts the registry path with a slash.
        const bool forwardSlashes = input.size() > firstSeparator && input[firstSeparator] == L'/';
        return SimplifySeparators(input, forwardSlashes);
    }

    const auto expanded = ExpandVariables(input);
    const auto path = StripQuotes(expanded);
    if (OpaqueLocation(path, Scheme(path))) return std::wstring(path);
    return SimplifySeparators(path);
}
