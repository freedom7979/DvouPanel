#pragma once

#include <windows.h>
#include <shlobj.h>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

enum class FolderViewStyle {
    ExtraLarge, Large, Medium, Small, List, Details, Tiles, Content
};

struct FolderViewRule {
    std::wstring folder;
    FolderViewStyle style;
};

inline constexpr std::size_t MaximumFolderViews = 2000;

HRESULT ChangeFolderView(IExplorerBrowser* browser, FolderViewStyle style);
HRESULT ReadFolderView(IExplorerBrowser* browser, FolderViewStyle& style);
PCWSTR FolderViewLabel(FolderViewStyle style);
PCWSTR FolderViewKey(FolderViewStyle style);
std::optional<FolderViewStyle> ParseFolderViewKey(std::wstring_view key);
bool SameFolderViewPath(const std::wstring& left, const std::wstring& right);
std::optional<FolderViewStyle> FindFolderView(const std::vector<FolderViewRule>& rules,
                                            const std::wstring& folder);
void RememberFolderView(std::vector<FolderViewRule>& rules, const std::wstring& folder,
                        FolderViewStyle style);
