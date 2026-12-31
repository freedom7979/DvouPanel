#pragma once

#include <windows.h>
#include <string>
#include <vector>

std::wstring ShowCommandHistoryDialog(HWND owner, HWND anchor, std::vector<std::wstring>& entries,
                                      const std::wstring& current);
