#include "FolderViews.h"
#include "Localize.h"

#include <algorithm>
#include <memory>

namespace {
struct ReleaseView {
    void operator()(IFolderView2* view) const { view->Release(); }
};

struct NativeStyle {
    FOLDERVIEWMODE mode;
    int pixels;
    PCWSTR label;
    PCWSTR key;
};

// Keep this indexed by FolderViewStyle. A negative size uses the mode's native default.
constexpr NativeStyle styles[] = {
    {FVM_ICON, 256, L"Extra large icons", L"ExtraLarge"},
    {FVM_ICON, 96, L"Large icons", L"Large"},
    {FVM_ICON, 48, L"Medium icons", L"Medium"},
    {FVM_ICON, 16, L"Small icons", L"Small"},
    {FVM_LIST, -1, L"List", L"List"},
    {FVM_DETAILS, -1, L"Details", L"Details"},
    {FVM_TILE, -1, L"Tiles", L"Tiles"},
    {FVM_CONTENT, -1, L"Content", L"Content"}
};

std::wstring ComparePath(std::wstring path) {
    std::replace(path.begin(), path.end(), L'/', L'\\');
    if (!_wcsnicmp(path.c_str(), L"\\\\?\\UNC\\", 8)) path.replace(0, 8, L"\\\\");
    else if (path.rfind(L"\\\\?\\", 0) == 0 && path.size() > 5 && path[5] == L':')
        path.erase(0, 4);
    if (path.rfind(L"shell:::", 0) == 0) path.erase(0, 6);
    while (!path.empty() && path.back() == L'\\') path.pop_back();
    return path;
}

FolderViewStyle ClassifyIcons(int pixels) {
    // Explorer can report intermediate sizes after icon zoom. Use the closest preset.
    if (pixels <= 0) return FolderViewStyle::Medium;
    for (unsigned index = 0; index < static_cast<unsigned>(FolderViewStyle::Small); ++index) {
        const int boundary = (styles[index].pixels + styles[index + 1].pixels) / 2;
        if (pixels > boundary) return static_cast<FolderViewStyle>(index);
    }
    return FolderViewStyle::Small;
}
}

HRESULT ChangeFolderView(IExplorerBrowser* browser, FolderViewStyle style) {
    if (!browser) return E_POINTER;
    const auto index = static_cast<unsigned>(style);
    if (index >= ARRAYSIZE(styles)) return E_INVALIDARG;
    IFolderView2* rawView = nullptr;
    const HRESULT result = browser->GetCurrentView(IID_PPV_ARGS(&rawView));
    if (FAILED(result)) return result;
    const std::unique_ptr<IFolderView2, ReleaseView> view(rawView);
    const auto& wanted = styles[index];
    return view->SetViewModeAndIconSize(wanted.mode, wanted.pixels);
}

HRESULT ReadFolderView(IExplorerBrowser* browser, FolderViewStyle& style) {
    if (!browser) return E_POINTER;
    IFolderView2* rawView = nullptr;
    HRESULT result = browser->GetCurrentView(IID_PPV_ARGS(&rawView));
    if (FAILED(result)) return result;
    const std::unique_ptr<IFolderView2, ReleaseView> view(rawView);
    FOLDERVIEWMODE mode = FVM_AUTO;
    int pixels = 0;
    result = view->GetViewModeAndIconSize(&mode, &pixels);
    if (FAILED(result)) return result;

    switch (mode) {
    case FVM_ICON:
    case FVM_THUMBNAIL:
        style = ClassifyIcons(pixels);
        break;
    case FVM_SMALLICON: style = FolderViewStyle::Small; break;
    case FVM_LIST: style = FolderViewStyle::List; break;
    case FVM_DETAILS: style = FolderViewStyle::Details; break;
    case FVM_TILE: style = FolderViewStyle::Tiles; break;
    case FVM_CONTENT: style = FolderViewStyle::Content; break;
    default: return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    }
    return S_OK;
}

PCWSTR FolderViewLabel(FolderViewStyle style) {
    return L10n(styles[static_cast<unsigned>(style)].label);
}

PCWSTR FolderViewKey(FolderViewStyle style) {
    return styles[static_cast<unsigned>(style)].key;
}

std::optional<FolderViewStyle> ParseFolderViewKey(std::wstring_view key) {
    for (unsigned i = 0; i < ARRAYSIZE(styles); ++i) {
        const std::wstring_view candidate(styles[i].key);
        if (key.size() == candidate.size() &&
            CompareStringOrdinal(key.data(), static_cast<int>(key.size()), candidate.data(),
                                 static_cast<int>(candidate.size()), TRUE) == CSTR_EQUAL)
            return static_cast<FolderViewStyle>(i);
    }
    return std::nullopt;
}

bool SameFolderViewPath(const std::wstring& left, const std::wstring& right) {
    const auto first = ComparePath(left);
    const auto second = ComparePath(right);
    return CompareStringOrdinal(first.c_str(), -1, second.c_str(), -1, TRUE) == CSTR_EQUAL;
}

std::optional<FolderViewStyle> FindFolderView(const std::vector<FolderViewRule>& rules,
                                            const std::wstring& folder) {
    const auto rule = std::find_if(rules.begin(), rules.end(), [&](const FolderViewRule& entry) {
        return SameFolderViewPath(folder, entry.folder);
    });
    if (rule == rules.end()) return std::nullopt;
    return rule->style;
}

void RememberFolderView(std::vector<FolderViewRule>& rules, const std::wstring& folder,
                        FolderViewStyle style) {
    if (folder.empty()) return;
    const auto rule = std::find_if(rules.begin(), rules.end(), [&](const FolderViewRule& entry) {
        return SameFolderViewPath(folder, entry.folder);
    });
    if (rule != rules.end()) rule->style = style;
    else if (rules.size() < MaximumFolderViews) rules.push_back({folder, style});
}
