#include "PanelCompare.h"
#include "FileActions.h"
#include "Pane.h"
#include "PanelSelection.h"

#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {
struct FileInfo {
    std::wstring name;
    FILETIME modified;
    DWORD sizeHigh, sizeLow;
};

struct NameLess {
    bool operator()(const std::wstring& left, const std::wstring& right) const {
        return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    }
};

using FileGroups = std::map<std::wstring, std::vector<FileInfo>, NameLess>;

std::wstring FilePattern(std::wstring folder) {
    if (folder.size() + 2 >= MAX_PATH && folder.rfind(L"\\\\?\\", 0) != 0) {
        if (folder.rfind(L"\\\\", 0) == 0) folder = L"\\\\?\\UNC\\" + folder.substr(2);
        else folder = L"\\\\?\\" + folder;
    }
    if (!folder.empty() && folder.back() != L'\\') folder += L'\\';
    return folder + L'*';
}

HRESULT ReadFiles(const Pane& pane, FileGroups& files) {
    std::wstring folder;
    HRESULT result = GetCurrentDirectoryPath(pane.Browser(), folder);
    if (FAILED(result)) return result;

    WIN32_FIND_DATAW data{};
    const HANDLE search = FindFirstFileExW(FilePattern(std::move(folder)).c_str(),
                                          FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, 0);
    if (search == INVALID_HANDLE_VALUE) {
        const auto error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND ? S_OK : HRESULT_FROM_WIN32(error);
    }
    do {
        if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
            pane.ShowsFileAttributes(data.dwFileAttributes))
            files[data.cFileName].push_back({data.cFileName, data.ftLastWriteTime,
                                             data.nFileSizeHigh, data.nFileSizeLow});
    } while (FindNextFileW(search, &data));
    const auto error = GetLastError();
    FindClose(search);
    return error == ERROR_NO_MORE_FILES ? S_OK : HRESULT_FROM_WIN32(error);
}

struct Comparison {
    std::vector<std::wstring> selected[2], identical[2];
};

void MatchFiles(const FileGroups& left, const FileGroups& right, Comparison& comparison) {
    for (const auto& entry : left) {
        const auto& leftFiles = entry.second;
        const auto match = right.find(entry.first);
        if (match == right.end()) {
            for (const auto& item : leftFiles) comparison.selected[0].push_back(item.name);
            continue;
        }
        const auto& rightFiles = match->second;
        // A case-sensitive directory can contain several forms of the same name.
        // Keep ambiguous files visible and selected on both sides.
        if (leftFiles.size() != 1 || rightFiles.size() != 1) {
            for (const auto& item : leftFiles) comparison.selected[0].push_back(item.name);
            for (const auto& item : rightFiles) comparison.selected[1].push_back(item.name);
            continue;
        }
        const auto& first = leftFiles.front();
        const auto& second = rightFiles.front();
        const auto date = CompareFileTime(&first.modified, &second.modified);
        if (date == 0 && first.sizeHigh == second.sizeHigh && first.sizeLow == second.sizeLow) {
            comparison.identical[0].push_back(first.name);
            comparison.identical[1].push_back(second.name);
        } else {
            if (date >= 0) comparison.selected[0].push_back(first.name);
            if (date <= 0) comparison.selected[1].push_back(second.name);
        }
    }
    for (const auto& entry : right) {
        if (left.find(entry.first) != left.end()) continue;
        for (const auto& item : entry.second) comparison.selected[1].push_back(item.name);
    }
}

HRESULT ApplyComparison(Pane& left, Pane& right, Comparison& comparison, bool hideIdentical) {
    HRESULT result = left.SetComparisonResult(
        hideIdentical ? std::move(comparison.identical[0]) : std::vector<std::wstring>{},
        std::move(comparison.selected[0]));
    if (FAILED(result)) return result;
    result = right.SetComparisonResult(
        hideIdentical ? std::move(comparison.identical[1]) : std::vector<std::wstring>{},
        std::move(comparison.selected[1]));
    if (FAILED(result) && hideIdentical) left.SetComparisonResult({}, {});
    return result;
}
}

HRESULT ComparePanelFolders(Pane& left, Pane& right, bool hideIdentical) {
    if (left.Busy() || right.Busy()) return E_UNEXPECTED;
    Comparison comparison;
    if (hideIdentical && (left.HasComparisonFilter() || right.HasComparisonFilter())) {
        HRESULT result = CapturePanelSelection(left.Browser(), comparison.selected[0]);
        if (SUCCEEDED(result)) result = CapturePanelSelection(right.Browser(), comparison.selected[1]);
        return FAILED(result) ? result : ApplyComparison(left, right, comparison, false);
    }

    FileGroups files[2];
    HRESULT result = ReadFiles(left, files[0]);
    if (SUCCEEDED(result)) result = ReadFiles(right, files[1]);
    if (FAILED(result)) return result;
    MatchFiles(files[0], files[1], comparison);
    return ApplyComparison(left, right, comparison, hideIdentical);
}
