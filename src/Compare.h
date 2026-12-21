#pragma once

#include <windows.h>
#include <shlobj.h>

#include <atomic>
#include <string>

struct ExternalTool;

// Compares bytes from read-only handles. S_OK means identical has been set.
HRESULT CompareFileContents(const std::wstring& leftPath, const std::wstring& rightPath,
                            bool& identical, const std::atomic_bool* cancel = nullptr);

// S_FALSE means the user cancelled or the dialog explained a selection problem.
HRESULT ComparePanelFiles(HWND owner, IExplorerBrowser* left, IExplorerBrowser* right, int activePane,
                          const ExternalTool* external = nullptr);
