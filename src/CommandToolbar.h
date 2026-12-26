#pragma once

#include "ToolbarCommands.h"

#include <commctrl.h>

class CommandToolbar {
public:
    HWND Window() const { return window_; }
    void Show(HWND owner, bool show, const std::vector<std::string>& keys);
    void SetFont(HFONT font, UINT dpi);
    int Height() const { return window_ ? Px(42) : 0; }
    void Layout(int x, int y, int width);
    void ShowOverflow(HWND owner) const;
    LRESULT Draw(const NMCUSTOMDRAW& draw) const;

    template<typename Available>
    void UpdateEnabled(Available available) {
        for (auto& button : buttons_) {
            const bool enabled = available(button.action->command);
            if (button.enabled == enabled) continue;
            button.enabled = enabled;
            SendMessageW(window_, TB_ENABLEBUTTON, button.action->command, MAKELPARAM(enabled, 0));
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

    HWND window_ = nullptr;
    HFONT font_ = nullptr;
    UINT dpi_ = 96;
    std::wstring more_;
    int moreWidth_ = 0;
    size_t visible_ = 0;
    std::vector<Button> buttons_;
};
