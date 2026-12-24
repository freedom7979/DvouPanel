#include "Places.h"
#include "Localize.h"
#include "Registry.h"

#include <windows.h>
#include <shlobj.h>
#include <shlguid.h>
#include <initguid.h>
#include <propkey.h>

#include <algorithm>
#include <memory>
#include <string_view>

namespace {
constexpr wchar_t quickAccess[] = L"shell:::{679F85CB-0220-4080-B29B-5540CC05AAB6}";

struct Release {
    void operator()(IUnknown* object) const { object->Release(); }
};

struct FreeShellString {
    void operator()(wchar_t* value) const { CoTaskMemFree(value); }
};

template<class T> using ShellPtr = std::unique_ptr<T, Release>;
using ShellString = std::unique_ptr<wchar_t, FreeShellString>;

std::wstring_view WithoutTrailingSeparators(std::wstring_view path) {
    const auto last = path.find_last_not_of(L"\\/");
    return path.substr(0, last == std::wstring_view::npos ? 0 : last + 1);
}

bool SamePath(std::wstring_view first, std::wstring_view second) {
    first = WithoutTrailingSeparators(first);
    second = WithoutTrailingSeparators(second);
    return CompareStringOrdinal(first.data(), static_cast<int>(first.size()),
                                second.data(), static_cast<int>(second.size()), TRUE)
        == CSTR_EQUAL;
}

void Add(std::vector<Place>& places, std::wstring name, std::wstring path, bool drive = false) {
    if (path.empty() || std::any_of(places.begin(), places.end(), [&](const Place& place) {
            return SamePath(place.path, path);
        })) return;
    places.push_back({std::move(name), std::move(path), drive});
}

void AddKnownFolder(std::vector<Place>& places, REFKNOWNFOLDERID id, const wchar_t* name) {
    PWSTR rawPath = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &rawPath))) {
        ShellString path(rawPath);
        Add(places, name, path.get());
    }
}

bool IsPinnedFolder(IShellItem* item) {
    SFGAOF attributes = 0;
    if (FAILED(item->GetAttributes(SFGAO_FOLDER, &attributes)) || !(attributes & SFGAO_FOLDER))
        return false;
    IShellItem2* rawDetails = nullptr;
    if (FAILED(item->QueryInterface(IID_PPV_ARGS(&rawDetails)))) return false;
    ShellPtr<IShellItem2> details(rawDetails);
    BOOL pinned = FALSE;
    return SUCCEEDED(details->GetBool(PKEY_IsPinnedToNameSpaceTree, &pinned)) && pinned;
}

void AddQuickAccess(std::vector<Place>& places) {
    IShellItem* rawFolder = nullptr;
    if (FAILED(SHCreateItemFromParsingName(quickAccess, nullptr, IID_PPV_ARGS(&rawFolder)))) return;
    ShellPtr<IShellItem> folder(rawFolder);
    IEnumShellItems* rawItems = nullptr;
    if (FAILED(folder->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&rawItems)))) return;
    ShellPtr<IEnumShellItems> items(rawItems);
    IShellItem* rawItem = nullptr;
    while (items->Next(1, &rawItem, nullptr) == S_OK) {
        ShellPtr<IShellItem> item(rawItem);
        if (!IsPinnedFolder(item.get())) continue;
        PWSTR rawPath = nullptr;
        if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &rawPath))) continue;
        ShellString path(rawPath);
        PWSTR rawName = nullptr;
        item->GetDisplayName(SIGDN_NORMALDISPLAY, &rawName);
        ShellString name(rawName);
        const std::wstring displayName = name ? name.get() : FolderLabel(path.get());
        Add(places, displayName + L10n(L" (Quick access)"), path.get());
    }
}
}

std::wstring DisplayFolderPath(const std::wstring& path) {
    if (SamePath(path, Registry::Root)) return L10n(L"Registry");
    const PCWSTR parsingName = !_wcsnicmp(path.c_str(), L"shell:::", 8) ? path.c_str() + 6 : path.c_str();
    if (SamePath(parsingName, ComputerFolder)) return L10n(L"This PC");
    if (SamePath(parsingName, NetworkFolder)) return L10n(L"Network");
    if (SamePath(parsingName, RecycleBinFolder)) return L10n(L"Recycle Bin");
    if (SamePath(path, quickAccess)) return L10n(L"Quick access");
    if (path.rfind(L"::{", 0) != 0 && _wcsnicmp(path.c_str(), L"shell:", 6)) return path;
    IShellItem* rawItem = nullptr;
    if (SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&rawItem)))) {
        const ShellPtr<IShellItem> item(rawItem);
        PWSTR rawName = nullptr;
        item->GetDisplayName(SIGDN_NORMALDISPLAY, &rawName);
        const ShellString name(rawName);
        if (name && *name.get() && std::wstring_view(name.get()).rfind(L"::{", 0) != 0)
            return name.get();
    }
    return L10n(L"Windows location");
}

std::wstring FolderLabel(const std::wstring& path) {
    const auto display = DisplayFolderPath(path);
    if (display != path) return display;
    if (Registry::IsPath(path)) return Registry::Label(path);
    const auto trimmed = WithoutTrailingSeparators(path);
    const auto last = trimmed.find_last_of(L"\\/");
    if (last == std::wstring_view::npos) return std::wstring(trimmed);
    return std::wstring(trimmed.substr(last + 1));
}

std::vector<Place> BuildPlaces(const std::vector<std::wstring>& favorites) {
    std::vector<Place> places;
    Add(places, L10n(L"This PC"), ComputerFolder);
    const DWORD drives = GetLogicalDrives();
    for (unsigned index = 0; index < 26; ++index) {
        if (!(drives & (1u << index))) continue;
        const wchar_t root[]{static_cast<wchar_t>(L'A' + index), L':', L'\\', L'\0'};
        Add(places, root, root, true);
    }
    Add(places, L10n(L"Network"), NetworkFolder);
    Add(places, L10n(L"Recycle Bin"), RecycleBinFolder);
    Add(places, L10n(L"Registry"), Registry::Root);
    for (const auto& path : favorites)
        Add(places, FolderLabel(path) + L10n(L" (Favorites)"), path);
    AddQuickAccess(places);
    AddKnownFolder(places, FOLDERID_Desktop, L10n(L"Desktop"));
    AddKnownFolder(places, FOLDERID_Documents, L10n(L"Documents"));
    AddKnownFolder(places, FOLDERID_Downloads, L10n(L"Downloads"));
    AddKnownFolder(places, FOLDERID_Pictures, L10n(L"Pictures"));
    AddKnownFolder(places, FOLDERID_Music, L10n(L"Music"));
    AddKnownFolder(places, FOLDERID_Videos, L10n(L"Videos"));
    return places;
}
