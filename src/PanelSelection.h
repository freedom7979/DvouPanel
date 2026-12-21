#pragma once

#include <windows.h>
#include <shlobj.h>

#include <string>
#include <string_view>
#include <vector>

enum class SelectionChange { Select, Deselect, Invert };

HRESULT ChangePanelSelection(IExplorerBrowser* browser, SelectionChange change,
                             std::wstring_view masks = L"*");
HRESULT SelectMatchingExtension(IExplorerBrowser* browser);
HRESULT CapturePanelSelection(IExplorerBrowser* browser, std::vector<std::wstring>& names);
HRESULT RestorePanelSelection(IExplorerBrowser* browser, const std::vector<std::wstring>& names);
HRESULT PromptSelectionMask(HWND owner, bool select, std::wstring& mask);
HRESULT SavePanelSelection(HWND owner, const std::vector<std::wstring>& names);
HRESULT LoadPanelSelection(HWND owner, std::vector<std::wstring>& names);
