#include "ShellLocations.h"

#include <windows.h>
#include <sddl.h>
#include <shlobj.h>
#include <shlwapi.h>

#include <algorithm>
#include <memory>
#include <string_view>
#include <type_traits>
#include <utility>

namespace {
constexpr wchar_t syncRootManager[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\SyncRootManager";
constexpr wchar_t oneDriveAccounts[] = L"SOFTWARE\\Microsoft\\OneDrive\\Accounts";
constexpr size_t maxWindowsString = 32768;

struct CloseRegistryKey {
    void operator()(HKEY key) const { RegCloseKey(key); }
};
struct CloseHandleToken {
    void operator()(HANDLE token) const { CloseHandle(token); }
};
struct FreeLocalString {
    void operator()(wchar_t* value) const { LocalFree(value); }
};
struct FreeShellString {
    void operator()(wchar_t* value) const { CoTaskMemFree(value); }
};
struct CloseSearch {
    void operator()(HANDLE search) const { FindClose(search); }
};

using RegistryKey = std::unique_ptr<std::remove_pointer_t<HKEY>, CloseRegistryKey>;

RegistryKey OpenKey(HKEY parent, PCWSTR path) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(parent, path, 0, KEY_READ, &key) != ERROR_SUCCESS) return {};
    return RegistryKey(key);
}

std::wstring RegistryText(HKEY key, PCWSTR subkey, PCWSTR name) {
    constexpr DWORD flags = RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ;
    DWORD bytes = 0;
    if (RegGetValueW(key, subkey, name, flags, nullptr, nullptr, &bytes) != ERROR_SUCCESS ||
        !bytes || bytes > maxWindowsString * sizeof(wchar_t)) return {};
    std::wstring result(bytes / sizeof(wchar_t) + 1, L'\0');
    if (RegGetValueW(key, subkey, name, flags, nullptr, result.data(), &bytes) != ERROR_SUCCESS) return {};
    result.resize(std::char_traits<wchar_t>::length(result.c_str()));
    return result;
}

template<class Callback>
void ForEachSubkey(HKEY parent, Callback callback) {
    wchar_t name[256]{};
    for (DWORD index = 0; ; ++index) {
        DWORD length = ARRAYSIZE(name);
        if (RegEnumKeyExW(parent, index, name, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) return;
        callback(name);
    }
}

std::wstring CurrentUserSid() {
    HANDLE raw = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw)) return {};
    const std::unique_ptr<void, CloseHandleToken> token(raw);
    DWORD bytes = 0;
    GetTokenInformation(token.get(), TokenUser, nullptr, 0, &bytes);
    if (bytes < sizeof(TOKEN_USER)) return {};
    std::vector<BYTE> buffer(bytes);
    if (!GetTokenInformation(token.get(), TokenUser, buffer.data(), bytes, &bytes)) return {};
    const auto* user = reinterpret_cast<const TOKEN_USER*>(buffer.data());
    PWSTR value = nullptr;
    if (!ConvertSidToStringSidW(user->User.Sid, &value)) return {};
    const std::unique_ptr<wchar_t, FreeLocalString> sid(value);
    return sid.get();
}

bool SameText(std::wstring_view first, std::wstring_view second) {
    return first.size() == second.size() &&
        CompareStringOrdinal(first.data(), static_cast<int>(first.size()),
                             second.data(), static_cast<int>(second.size()), TRUE) == CSTR_EQUAL;
}

bool StartsWith(std::wstring_view path, std::wstring_view prefix) {
    return path.size() >= prefix.size() && SameText(path.substr(0, prefix.size()), prefix);
}

bool IsDirectory(const std::wstring& path) {
    if (path.empty() || PathIsRelativeW(path.c_str())) return false;
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring DirectoryName(const std::wstring& path) {
    const auto end = path.find_last_not_of(L"\\/");
    if (end == path.npos) return {};
    const auto slash = path.find_last_of(L"\\/", end);
    const auto start = slash == path.npos ? 0 : slash + 1;
    return path.substr(start, end - start + 1);
}

void Add(std::vector<Place>& places, std::wstring name, std::wstring path) {
    if (path.empty()) return;
    std::replace(path.begin(), path.end(), L'/', L'\\');
    while (path.size() > 3 && path.back() == L'\\') path.pop_back();
    if (!IsDirectory(path) || std::any_of(places.begin(), places.end(), [&](const Place& place) {
            return SameText(place.path, path);
        })) return;
    if (name.empty()) name = DirectoryName(path);
    if (!name.empty()) places.push_back({std::move(name), std::move(path)});
}

std::wstring SyncRootLabel(HKEY root) {
    auto label = RegistryText(root, nullptr, L"DisplayNameResource");
    if (label.empty() || label.front() != L'@') return label;
    wchar_t resolved[512]{};
    if (SUCCEEDED(SHLoadIndirectString(label.c_str(), resolved, ARRAYSIZE(resolved), nullptr))) return resolved;
    return {};
}

std::wstring OneDriveLabel(const std::wstring& path) {
    auto label = DirectoryName(path);
    if (label.empty()) return L"OneDrive";
    return StartsWith(label, L"OneDrive") ? label : L"OneDrive - " + label;
}

void AddRegisteredSyncRoots(std::vector<Place>& places, std::wstring_view provider) {
    const auto registered = OpenKey(HKEY_LOCAL_MACHINE, syncRootManager);
    if (!registered) return;
    const auto sid = CurrentUserSid();
    if (sid.empty()) return;
    // Explorer stores the current user's filesystem root under provider!SID!account.
    const auto prefix = std::wstring(provider) + L'!';
    ForEachSubkey(registered.get(), [&](PCWSTR name) {
        if (!StartsWith(name, prefix)) return;
        const auto root = OpenKey(registered.get(), name);
        if (!root) return;
        auto path = RegistryText(root.get(), L"UserSyncRoots", sid.c_str());
        if (path.empty()) return;
        auto label = SyncRootLabel(root.get());
        if (label.empty() && provider == L"OneDrive") label = OneDriveLabel(path);
        Add(places, std::move(label), std::move(path));
    });
}

std::wstring EnvironmentPath(PCWSTR name) {
    const DWORD length = GetEnvironmentVariableW(name, nullptr, 0);
    if (!length || length > maxWindowsString) return {};
    std::wstring value(length, L'\0');
    const DWORD copied = GetEnvironmentVariableW(name, value.data(), length);
    if (copied >= length) return {};
    value.resize(copied);
    return value;
}

void AddCrossDeviceFolders(std::vector<Place>& places) {
    PWSTR rawProfile = nullptr;
    const HRESULT result = SHGetKnownFolderPath(FOLDERID_Profile, KF_FLAG_DONT_VERIFY, nullptr, &rawProfile);
    const std::unique_ptr<wchar_t, FreeShellString> profile(rawProfile);
    if (FAILED(result) || !profile) return;
    const std::wstring root = std::wstring(profile.get()) + L"\\CrossDevice\\";
    WIN32_FIND_DATAW data{};
    const HANDLE found = FindFirstFileW((root + L'*').c_str(), &data);
    if (found == INVALID_HANDLE_VALUE) return;
    const std::unique_ptr<void, CloseSearch> search(found);
    do {
        constexpr DWORD directoryPlaceholder = FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT;
        if ((data.dwFileAttributes & directoryPlaceholder) != directoryPlaceholder ||
            (data.dwReserved0 & ~static_cast<DWORD>(IO_REPARSE_TAG_CLOUD_MASK)) != IO_REPARSE_TAG_CLOUD) continue;
        const std::wstring path = root + data.cFileName;
        // A plain or stale directory under CrossDevice is not sufficient evidence of a phone.
        if (IsDirectory(path + L"\\storage")) Add(places, data.cFileName, path);
    } while (FindNextFileW(search.get(), &data));
}
}

std::vector<Place> DiscoverOneDriveLocations() {
    std::vector<Place> places;
    AddRegisteredSyncRoots(places, L"OneDrive");
    if (const auto accounts = OpenKey(HKEY_CURRENT_USER, oneDriveAccounts)) {
        ForEachSubkey(accounts.get(), [&](PCWSTR name) {
            const auto path = RegistryText(accounts.get(), name, L"UserFolder");
            Add(places, OneDriveLabel(path), path);
        });
    }
    for (const PCWSTR name : {L"OneDrive", L"OneDriveConsumer", L"OneDriveCommercial"}) {
        const auto path = EnvironmentPath(name);
        Add(places, OneDriveLabel(path), path);
    }
    return places;
}

std::vector<Place> DiscoverCrossDeviceLocations() {
    std::vector<Place> places;
    AddRegisteredSyncRoots(places, L"CrossDevice");
    if (places.empty()) AddCrossDeviceFolders(places);
    return places;
}
