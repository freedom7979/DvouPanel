#pragma once

#include <windows.h>
#include <richedit.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>

inline constexpr int MinimumEditorFontPoints = 6;
inline constexpr int MaximumEditorFontPoints = 72;

struct EditorFont {
    std::wstring face;
    int points = 0;
};

namespace EditorFonts {
inline EditorFont preference;

inline PCWSTR Face(const EditorFont& font, PCWSTR fallback) {
    return font.face.empty() ? fallback : font.face.c_str();
}

inline int Points(const EditorFont& font, int fallback) {
    return font.points ? font.points : fallback;
}

inline void ApplyPlainText(HWND editor, const EditorFont& font) {
    CHARFORMAT2W format{};
    format.cbSize = sizeof(format);
    format.dwMask = CFM_FACE | CFM_SIZE | CFM_BACKCOLOR;
    format.dwEffects = CFE_AUTOBACKCOLOR;
    format.yHeight = 20 * Points(font, 10); // Rich Edit measures character size in twips.
    lstrcpynW(format.szFaceName, Face(font, L"Consolas"), LF_FACESIZE);
    SendMessageW(editor, EM_SETCHARFORMAT, SCF_DEFAULT, reinterpret_cast<LPARAM>(&format));
}

inline void AppendRtfFace(std::string& rtf, std::wstring_view face) {
    for (wchar_t character : face) {
        if (character == L'\\' || character == L'{' || character == L'}') rtf += '\\';
        if (character >= L' ' && character <= L'~') rtf += static_cast<char>(character);
        else {
            const int code = static_cast<unsigned short>(character);
            rtf += "\\u" + std::to_string(code < 32768 ? code : code - 65536) + "?";
        }
    }
}
}

inline void SetEditorFontPreference(const EditorFont& requested) {
    EditorFont font = requested;
    if (font.face.size() >= LF_FACESIZE || std::any_of(font.face.begin(), font.face.end(), [](wchar_t ch) {
            return ch < L' ' || ch == L';';
        })) font.face.clear();
    if (font.points && (font.points < MinimumEditorFontPoints || font.points > MaximumEditorFontPoints))
        font.points = 0;
    EditorFonts::preference = std::move(font);
}

inline const EditorFont& CurrentEditorFontPreference() { return EditorFonts::preference; }
