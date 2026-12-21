#include "CommandLine.h"

#include <algorithm>
#include <cwchar>
#include <vector>

namespace {
constexpr wchar_t folderVariable[] = L"DV0UPANEL_COMMAND_DIRECTORY";

HRESULT NetworkEnvironment(const std::wstring& directory, std::vector<wchar_t>& block) {
    LPWCH environment = GetEnvironmentStringsW();
    if (!environment) return HRESULT_FROM_WIN32(GetLastError());
    std::vector<std::wstring> values;
    for (const wchar_t* entry = environment; *entry; entry += std::wcslen(entry) + 1) {
        constexpr auto length = ARRAYSIZE(folderVariable) - 1;
        if (_wcsnicmp(entry, folderVariable, length) || entry[length] != L'=')
            values.emplace_back(entry);
    }
    FreeEnvironmentStringsW(environment);
    values.emplace_back(std::wstring(folderVariable) + L"=" + directory);
    std::sort(values.begin(), values.end(), [](const auto& a, const auto& b) {
        return _wcsicmp(a.c_str(), b.c_str()) < 0;
    });
    for (const auto& value : values) block.insert(block.end(), value.c_str(), value.c_str() + value.size() + 1);
    block.push_back(L'\0');
    return S_OK;
}
}

HRESULT RunFolderCommand(const std::wstring& directory, const std::wstring& command) {
    if (command.find_first_not_of(L" \t") == std::wstring::npos) return S_FALSE;
    if (directory.empty()) return HRESULT_FROM_WIN32(ERROR_DIRECTORY);
    wchar_t system[MAX_PATH]{};
    const auto length = GetSystemDirectoryW(system, ARRAYSIZE(system));
    if (!length || length >= ARRAYSIZE(system)) return HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
    const std::wstring executable = std::wstring(system) + L"\\cmd.exe";
    std::wstring arguments = L"\"" + executable + L"\" /D /V:OFF /S /K \"";
    PCWSTR workingDirectory = directory.c_str();
    std::vector<wchar_t> environment;

    // cmd cannot use a UNC current directory. Push it using an environment
    // expansion so metacharacters in the folder name stay inside quotes.
    const bool extended = directory.rfind(L"\\\\?\\", 0) == 0;
    const bool extendedNetwork = extended && !_wcsnicmp(directory.c_str() + 4, L"UNC\\", 4);
    if (extendedNetwork || (!extended && directory.rfind(L"\\\\", 0) == 0)) {
        const auto networkPath = extendedNetwork ? L"\\\\" + directory.substr(8) : directory;
        const HRESULT result = NetworkEnvironment(networkPath, environment);
        if (FAILED(result)) return result;
        arguments += L"pushd \"%" + std::wstring(folderVariable) + L"%\" && ";
        workingDirectory = system;
    }
    arguments += command + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(executable.c_str(), arguments.data(), nullptr, nullptr, FALSE,
                        CREATE_NEW_CONSOLE | CREATE_UNICODE_ENVIRONMENT,
                        environment.empty() ? nullptr : environment.data(), workingDirectory,
                        &startup, &process))
        return HRESULT_FROM_WIN32(GetLastError());
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return S_OK;
}
