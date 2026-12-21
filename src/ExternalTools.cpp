#include "ExternalTools.h"

#include <shellapi.h>

#include <algorithm>
#include <memory>
#include <string_view>
#include <vector>

namespace {
constexpr size_t maxCommandLength = 32766; // CreateProcessW reserves one character for NUL.
constexpr std::wstring_view leftSlot = L"{left}";
constexpr std::wstring_view rightSlot = L"{right}";

struct FreeArguments {
    void operator()(wchar_t** args) const { LocalFree(args); }
};

struct Invocation {
    std::wstring program;
    std::vector<std::wstring> arguments;
    bool hasSlots = false;
};

HRESULT LastErrorResult() {
    const DWORD error = GetLastError();
    return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
}

std::wstring_view Trim(std::wstring_view value) {
    const auto first = value.find_first_not_of(L" \t");
    if (first == value.npos) return {};
    return value.substr(first, value.find_last_not_of(L" \t") - first + 1);
}

bool IsAbsoluteExecutable(std::wstring_view path) {
    if (path.size() < 5 ||
        CompareStringOrdinal(path.data() + path.size() - 4, 4, L".exe", 4, TRUE) != CSTR_EQUAL)
        return false;
    const bool extended = path.rfind(L"\\\\?\\", 0) == 0;
    if (extended) path.remove_prefix(4);
    if (path.size() < 5 || std::any_of(path.begin(), path.end(), [](wchar_t c) { return c < 32; }) ||
        path.find_first_of(L"\"<>|*?") != path.npos) return false;

    const wchar_t drive = path[0];
    const bool driveLetter = (drive >= L'A' && drive <= L'Z') || (drive >= L'a' && drive <= L'z');
    if (driveLetter && path[1] == L':' && (path[2] == L'\\' || path[2] == L'/')) return true;
    if (!extended) return (path.rfind(L"\\\\", 0) == 0 || path.rfind(L"//", 0) == 0) &&
        path[2] != L'.' && path[2] != L'\\' && path[2] != L'/';
    return CompareStringOrdinal(path.data(), 4, L"UNC\\", 4, TRUE) == CSTR_EQUAL ||
        (path.size() >= 7 && CompareStringOrdinal(path.data(), 7, L"Volume{", 7, TRUE) == CSTR_EQUAL);
}

bool BalancedQuotes(std::wstring_view arguments) {
    bool quote = false, escaped = false;
    for (wchar_t c : arguments) {
        if (c == L'\\') {
            escaped = !escaped;
            continue;
        }
        if (c == L'"' && !escaped) quote = !quote;
        escaped = false;
    }
    return !quote;
}

HRESULT ParseTool(const ExternalTool& tool, Invocation& parsed) {
    auto program = Trim(tool.program);
    if (program.empty()) return S_FALSE;
    if (program.size() >= 2 && program.front() == L'"' && program.back() == L'"')
        program = program.substr(1, program.size() - 2);
    if (!IsAbsoluteExecutable(program)) return E_INVALIDARG;
    if (program.size() > maxCommandLength || tool.arguments.size() > maxCommandLength)
        return HRESULT_FROM_WIN32(ERROR_BAD_LENGTH);
    if (tool.arguments.find_first_of(L"\r\n") != tool.arguments.npos ||
        tool.arguments.find(L'\0') != tool.arguments.npos || !BalancedQuotes(tool.arguments))
        return E_INVALIDARG;

    parsed.program = program;
    if (Trim(tool.arguments).empty()) return S_OK;
    // CommandLineToArgvW parses argv[0] differently, so supply a dummy executable.
    const auto command = L"DvouPanel " + tool.arguments;
    int count = 0;
    const std::unique_ptr<wchar_t*, FreeArguments> argv(CommandLineToArgvW(command.c_str(), &count));
    if (!argv) return LastErrorResult();
    bool left = false, right = false;
    for (int i = 1; i < count; ++i) {
        const auto& argument = parsed.arguments.emplace_back(argv.get()[i]);
        left |= argument.find(leftSlot) != argument.npos;
        right |= argument.find(rightSlot) != argument.npos;
    }
    if (left != right) return E_INVALIDARG;
    parsed.hasSlots = left;
    return S_OK;
}

bool ExpandArgument(std::wstring_view input, std::wstring_view left, std::wstring_view right,
                    std::wstring& output) {
    while (!input.empty()) {
        const auto brace = input.find(L'{');
        output += input.substr(0, brace);
        if (brace == input.npos) break;
        input.remove_prefix(brace);
        const bool leftMatch = input.substr(0, leftSlot.size()) == leftSlot;
        const bool rightMatch = input.substr(0, rightSlot.size()) == rightSlot;
        if (!leftMatch && !rightMatch) {
            output += L'{';
            input.remove_prefix(1);
            continue;
        }
        const auto value = leftMatch ? left : right;
        if (output.size() + value.size() > maxCommandLength) return false;
        output += value;
        input.remove_prefix(leftMatch ? leftSlot.size() : rightSlot.size());
    }
    return output.size() <= maxCommandLength;
}

bool AppendQuotedArgument(std::wstring& command, std::wstring_view argument) {
    if (command.size() + argument.size() + !command.empty() > maxCommandLength) return false;
    if (!command.empty()) command += L' ';
    // Quoting plain switches is unnecessary and some tools parse switches from the raw command line.
    if (!argument.empty() && argument.find_first_of(L" \t\"") == argument.npos) {
        command += argument;
        return true;
    }
    command += L'"';
    size_t slashes = 0;
    for (const wchar_t c : argument) {
        if (c == L'\\') {
            ++slashes;
            continue;
        }
        // A quote needs one escape in addition to doubling the preceding backslashes.
        command.append(c == L'"' ? 2 * slashes + 1 : slashes, L'\\');
        command += c;
        slashes = 0;
    }
    command.append(2 * slashes, L'\\');
    command += L'"';
    return command.size() <= maxCommandLength;
}
}

HRESULT ValidateExternalTool(const ExternalTool& tool) {
    Invocation parsed;
    return ParseTool(tool, parsed);
}

HRESULT LaunchExternalTool(const ExternalTool& tool, const std::wstring& left, const std::wstring& right) {
    Invocation parsed;
    const HRESULT validated = ParseTool(tool, parsed);
    if (validated != S_OK) return validated;
    if (left.empty() || right.empty() || left.find(L'\0') != left.npos || right.find(L'\0') != right.npos)
        return E_INVALIDARG;
    if (left.size() > maxCommandLength || right.size() > maxCommandLength)
        return HRESULT_FROM_WIN32(ERROR_BAD_LENGTH);

    std::wstring command;
    if (!AppendQuotedArgument(command, parsed.program)) return HRESULT_FROM_WIN32(ERROR_BAD_LENGTH);
    for (const auto& argument : parsed.arguments) {
        std::wstring expanded;
        if (!ExpandArgument(argument, left, right, expanded) || !AppendQuotedArgument(command, expanded))
            return HRESULT_FROM_WIN32(ERROR_BAD_LENGTH);
    }
    if (!parsed.hasSlots && (!AppendQuotedArgument(command, left) || !AppendQuotedArgument(command, right)))
        return HRESULT_FROM_WIN32(ERROR_BAD_LENGTH);

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(parsed.program.c_str(), command.data(), nullptr, nullptr, FALSE, 0,
                        nullptr, nullptr, &startup, &process))
        return LastErrorResult();
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return S_OK;
}
