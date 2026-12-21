#pragma once

#include "Appearance.h"

#include <richedit.h>

namespace DialogAppearance {

inline void Apply(HWND dialog) {
    ThemeWindow(dialog);
    ThemeControls(dialog);
}

inline bool IsColorMessage(UINT message) {
    return message >= WM_CTLCOLORMSGBOX && message <= WM_CTLCOLORSTATIC;
}

inline INT_PTR Colors(UINT message, WPARAM wParam, LPARAM lParam) {
    return reinterpret_cast<INT_PTR>(ThemeColorControl(reinterpret_cast<HDC>(wParam),
        reinterpret_cast<HWND>(lParam), message));
}

struct DocumentPosition {
    CHARRANGE selection{};
    POINT scroll{};

    explicit DocumentPosition(HWND editor) {
        SendMessageW(editor, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&selection));
        SendMessageW(editor, EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&scroll));
    }

    void Restore(HWND editor) {
        SendMessageW(editor, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&selection));
        SendMessageW(editor, EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&scroll));
    }
};

inline void RichEdit(HWND editor) {
    if (!editor) return;
    const auto& palette = CurrentTheme();
    if (SendMessageW(editor, EM_GETTEXTMODE, 0, 0) & TM_PLAINTEXT) {
        // Plain text uses one format throughout the document, including its undo
        // history. A default color change updates the view without adding an edit.
        CHARFORMATW format{};
        format.cbSize = sizeof(format);
        format.dwMask = CFM_COLOR;
        format.crTextColor = palette.text;
        SendMessageW(editor, EM_SETCHARFORMAT, SCF_DEFAULT, reinterpret_cast<LPARAM>(&format));
    }
    SendMessageW(editor, EM_SETBKGNDCOLOR, FALSE, palette.surface);
}

}
