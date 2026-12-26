#pragma once

#include <windows.h>

#include <string>
#include <string_view>
#include <vector>

namespace ToolbarCommands {
struct Action {
    int command;
    std::string_view key;
    PCWSTR label;
    PCWSTR caption = nullptr;
};

const std::vector<Action>& Available();
const Action* Find(int command);
const Action* Find(std::string_view key);
std::vector<std::string> Defaults();
std::wstring Label(const Action& action, bool includeShortcut = false);
std::wstring Caption(const Action& action);
}
