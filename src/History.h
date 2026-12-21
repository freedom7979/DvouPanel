#pragma once

#include "FolderViews.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

inline constexpr std::size_t MaximumCommandHistory = 40;
inline constexpr std::size_t DefaultRecentFolders = 20;
inline constexpr std::size_t MaximumRecentFolders = 100;

inline bool ValidHistoryEntry(std::wstring_view value) {
    return value.size() <= 32767 && value.find_first_not_of(L" \t") != value.npos &&
        value.find_first_of(L"\r\n") == value.npos && value.find(L'\0') == value.npos;
}

namespace HistoryDetail {
template<typename Equal>
inline bool Remember(std::vector<std::wstring>& entries, const std::wstring& value,
                     std::size_t limit, Equal equal) {
    if (!ValidHistoryEntry(value) || (!entries.empty() && entries.front() == value)) return false;
    std::wstring text(value);
    entries.erase(std::remove_if(entries.begin(), entries.end(), [&](const std::wstring& entry) {
        return equal(entry, text);
    }), entries.end());
    entries.insert(entries.begin(), std::move(text));
    if (entries.size() > limit) entries.resize(limit);
    return true;
}
}

inline bool RememberCommand(std::vector<std::wstring>& entries, const std::wstring& command) {
    if (command.size() > 8000) return false;
    return HistoryDetail::Remember(entries, command, MaximumCommandHistory,
        [](const std::wstring& first, const std::wstring& second) { return first == second; });
}

inline bool RememberRecentFolder(std::vector<std::wstring>& entries, const std::wstring& folder,
                                 std::size_t limit) {
    limit = (std::min)(limit, MaximumRecentFolders);
    const bool trimmed = entries.size() > limit;
    if (trimmed) entries.resize(limit);
    if (!limit) return trimmed;
    return HistoryDetail::Remember(entries, folder, limit, SameFolderViewPath) || trimmed;
}
