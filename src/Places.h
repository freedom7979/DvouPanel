#pragma once

#include <string>
#include <vector>

struct Place {
    std::wstring name;
    std::wstring path;
    bool drive = false;
};

inline constexpr wchar_t ComputerFolder[] = L"::{20D04FE0-3AEA-1069-A2D8-08002B30309D}";
inline constexpr wchar_t NetworkFolder[] = L"::{F02C1A0D-BE21-4350-88B0-7367FC96EF3C}";
inline constexpr wchar_t RecycleBinFolder[] = L"::{645FF040-5081-101B-9F08-00AA002F954E}";

std::wstring DisplayFolderPath(const std::wstring& path);
std::wstring FolderLabel(const std::wstring& path);
std::vector<Place> BuildPlaces(const std::vector<std::wstring>& favorites);
