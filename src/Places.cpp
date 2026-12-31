#include "Places.h"
#include "Localize.h"
#include "Registry.h"
#include "ShellLocations.h"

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

struct LabeledPlace {
    Place place;
    PCWSTR suffix;
};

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

void Add(std::vector<LabeledPlace>& places, Place place, PCWSTR suffix = L"") {
    if (place.path.empty() || std::any_of(places.begin(), places.end(), [&](const LabeledPlace& entry) {
            return SamePath(entry.place.path, place.path);
        })) return;
    places.push_back({std::move(place), suffix});
}

void AddKnownFolder(std::vector<LabeledPlace>& places, REFKNOWNFOLDERID id, PCWSTR name) {
    PWSTR rawPath = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &rawPath))) {
        ShellString path(rawPath);
        Add(places, {name, path.get()});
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

void AddQuickAccess(std::vector<LabeledPlace>& places) {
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
        auto displayName = name ? std::wstring(name.get()) : FolderLabel(path.get());
        Add(places, {std::move(displayName), path.get()}, L10n(L" (Quick access)"));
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
    auto language = CurrentLanguageCode();
    std::replace(language.begin(), language.end(), L'_', L'-');
    wchar_t localeName[LOCALE_NAME_MAX_LENGTH]{};
    const PCWSTR locale = ResolveLocaleName(language.c_str(), localeName, ARRAYSIZE(localeName))
        ? localeName : LOCALE_NAME_USER_DEFAULT;
    std::vector<LabeledPlace> places;
    const auto sortFrom = [&](size_t first) {
        std::stable_sort(places.begin() + first, places.end(), [&](const LabeledPlace& a, const LabeledPlace& b) {
            const auto& left = a.place.name;
            const auto& right = b.place.name;
            const int order = CompareStringEx(locale, NORM_IGNORECASE, left.c_str(), -1,
                                               right.c_str(), -1, nullptr, nullptr, 0);
            return order ? order == CSTR_LESS_THAN : left < right;
        });
    };
    const auto addGroup = [&](std::vector<Place> group) {
        const auto first = places.size();
        for (auto& place : group) Add(places, std::move(place));
        sortFrom(first);
    };

    Add(places, {L10n(L"This PC"), ComputerFolder});
    const DWORD drives = GetLogicalDrives();
    for (unsigned index = 0; index < 26; ++index) {
        if (!(drives & (1u << index))) continue;
        const wchar_t root[]{static_cast<wchar_t>(L'A' + index), L':', L'\\', L'\0'};
        Add(places, {root, root, true});
    }
    addGroup(DiscoverOneDriveLocations());
    addGroup(DiscoverCrossDeviceLocations());

    const auto firstPinned = places.size();
    for (const auto& path : favorites)
        Add(places, {FolderLabel(path), path}, L10n(L" (Favorites)"));
    AddQuickAccess(places);
    sortFrom(firstPinned);

    const auto firstOther = places.size();
    Add(places, {L10n(L"Network"), NetworkFolder});
    Add(places, {L10n(L"Recycle Bin"), RecycleBinFolder});
    Add(places, {L10n(L"Registry"), Registry::Root});
    AddKnownFolder(places, FOLDERID_Desktop, L10n(L"Desktop"));
    AddKnownFolder(places, FOLDERID_Documents, L10n(L"Documents"));
    AddKnownFolder(places, FOLDERID_Downloads, L10n(L"Downloads"));
    AddKnownFolder(places, FOLDERID_Pictures, L10n(L"Pictures"));
    AddKnownFolder(places, FOLDERID_Music, L10n(L"Music"));
    AddKnownFolder(places, FOLDERID_Videos, L10n(L"Videos"));
    sortFrom(firstOther);

    std::vector<Place> result;
    result.reserve(places.size());
    for (auto& entry : places) {
        entry.place.name += entry.suffix;
        result.push_back(std::move(entry.place));
    }
    return result;
}
