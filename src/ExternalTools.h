#pragma once

#include <windows.h>

#include <string>

struct ExternalTool {
    std::wstring program;
    std::wstring arguments;
};

// An empty program selects the built-in tool (S_FALSE).
// Arguments follow Windows argv syntax. If neither placeholder occurs, both
// paths are appended. Otherwise the template must provide {left} and {right}.
HRESULT ValidateExternalTool(const ExternalTool& tool);
HRESULT LaunchExternalTool(const ExternalTool& tool, const std::wstring& left,
                           const std::wstring& right);
