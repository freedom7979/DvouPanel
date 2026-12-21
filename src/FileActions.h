#pragma once

#include <windows.h>
#include <shlobj.h>

#include <string>

// S_FALSE means the file view has no selection.
HRESULT DeleteSelection(HWND owner, IExplorerBrowser* browser, bool permanent);
HRESULT EditSelectedFile(HWND owner, IExplorerBrowser* browser, const std::wstring& editor);
HRESULT EditFilePath(HWND owner, const std::wstring& path, const std::wstring& editor);
HRESULT GetSelectedFilePath(IExplorerBrowser* browser, std::wstring& path);
HRESULT GetSelectedFolderPath(IExplorerBrowser* browser, std::wstring& path);
HRESULT GetCommandTargetPath(IExplorerBrowser* browser, std::wstring& path);
HRESULT ShowSelectionProperties(IExplorerBrowser* browser);

HRESULT GetCurrentDirectoryPath(IExplorerBrowser* browser, std::wstring& directory);
HRESULT GetNewItemContext(IExplorerBrowser* browser, std::wstring& directory,
                          std::wstring& suggestedName, bool createFolder);
HRESULT CreateNamedFolder(const std::wstring& directory, const std::wstring& name);
HRESULT CreateNamedFile(const std::wstring& directory, const std::wstring& name, std::wstring& path);
