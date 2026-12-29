#pragma once

#include <windows.h>

#include <atomic>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Registry {
inline constexpr wchar_t Root[] = L"registry:";

struct Entry {
    std::wstring name;
    bool key;
    DWORD type;
    std::wstring data;
    bool dataMatches = false;
};

bool IsPath(std::wstring_view path);
std::wstring Normalize(std::wstring_view path);
std::wstring Parent(std::wstring_view path);
std::wstring Child(std::wstring_view path, std::wstring_view name);
std::wstring Label(std::wstring_view path);
bool IsHive(std::wstring_view path);

HRESULT Enumerate(std::wstring_view path, std::vector<Entry>& entries,
                  const std::atomic<bool>* cancel = nullptr, bool includeValues = true,
                  std::wstring_view dataQuery = {});
PCWSTR TypeLabel(DWORD type);

HRESULT CreateKey(std::wstring_view parent, std::wstring_view name);
HRESULT RenameKey(std::wstring_view path, std::wstring_view name);
HRESULT DeleteKey(std::wstring_view path);

bool EditableType(DWORD type);
HRESULT ReadValue(std::wstring_view path, std::wstring_view name, DWORD& type, std::wstring& data);
HRESULT WriteValue(std::wstring_view path, std::wstring_view name, DWORD type, std::wstring_view data, bool create);
HRESULT DeleteValue(std::wstring_view path, std::wstring_view name);

// Without a value name, export the key and its subtree. An empty value name is the default value.
HRESULT Export(std::wstring_view path, std::optional<std::wstring_view> value, const std::wstring& filePath);
}
