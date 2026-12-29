#pragma once

#include "Commands.h"
#include "ToolbarCommands.h"

#include <commctrl.h>

class CommandToolbar {
public:
    HWND Window() const { return window_; }
    void Show(HWND owner, bool show, bool captions, const std::vector<std::string>& keys);
    void SetFont(HFONT font, UINT dpi);
    int Height() const { return window_ ? Px(captions_ ? 42 : 30) : 0; }
    void Layout(int x, int y, int width);
    void ShowOverflow(HWND owner) const;
    void Tooltip(NMTBGETINFOTIPW& tip) const;
    LRESULT Draw(const NMCUSTOMDRAW& draw) const;

    template<typename Available, typename IsChecked>
    void UpdateCommands(Available available, IsChecked isChecked) {
        for (auto& button : buttons_) {
            const int command = button.action->command;
            const bool enabled = available(command);
            if (button.enabled != enabled) {
                button.enabled = enabled;
                SendMessageW(window_, TB_ENABLEBUTTON, command, MAKELPARAM(enabled, 0));
            }
            if (Commands::IsToggleCommand(command)) {
                const bool checked = isChecked(command);
                const bool native = SendMessageW(window_, TB_ISBUTTONCHECKED, command, 0) != FALSE;
                if (checked != native) SendMessageW(window_, TB_CHECKBUTTON, command, MAKELPARAM(checked, 0));
            }
        }
    }

private:
    struct Button {
        const ToolbarCommands::Action* action;
        std::wstring caption;
        int width = 0;
        bool enabled = true;
    };

    int Px(int units) const { return MulDiv(units, dpi_, 96); }
    const Button* FindButton(int command) const;

    HWND window_ = nullptr;
    HFONT font_ = nullptr;
    UINT dpi_ = 96;
    bool captions_ = true;
    std::wstring more_;
    int moreWidth_ = 0;
    size_t visible_ = 0;
    std::vector<Button> buttons_;
};
