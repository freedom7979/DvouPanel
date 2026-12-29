#pragma once

#include "EditorFont.h"
#include "RtfColors.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace Markdown {
struct Colors {
    COLORREF text = RGB(38, 44, 53);
    COLORREF code = RGB(233, 237, 243);
    COLORREF link = RGB(0, 74, 142);
};

namespace Detail {
using View = std::wstring_view;

inline bool Space(wchar_t character) { return character == L' ' || character == L'\t'; }

inline View Trim(View text) {
    const auto first = text.find_first_not_of(L" \t");
    if (first == text.npos) return {};
    return text.substr(first, text.find_last_not_of(L" \t") - first + 1);
}

class Lines {
public:
    explicit Lines(View text) : remaining_(text) {}

    bool More() const { return !remaining_.empty(); }
    View Peek() const { return remaining_.substr(0, remaining_.find_first_of(L"\r\n")); }

    View Take() {
        const auto line = Peek();
        remaining_.remove_prefix(line.size());
        if (remaining_.substr(0, 2) == L"\r\n") remaining_.remove_prefix(2);
        else if (!remaining_.empty()) remaining_.remove_prefix(1);
        return line;
    }

private:
    View remaining_;
};

inline void Escape(std::string& rtf, View text) {
    for (const wchar_t character : text) {
        switch (character) {
        case L'\\': case L'{': case L'}':
            rtf += '\\';
            rtf += static_cast<char>(character);
            break;
        case L'\t': rtf += "\\tab "; break;
        default:
            if (character >= L' ' && character <= L'~') {
                rtf += static_cast<char>(character);
            } else if (character >= L' ') {
                const int code = static_cast<unsigned short>(character);
                rtf += "\\u" + std::to_string(code < 32768 ? code : code - 65536) + "?";
            }
        }
    }
}

// Bound each failed scan so a long line of unmatched markup stays responsive.
inline size_t Close(View text, View marker, size_t start) {
    constexpr size_t maximumSpan = 512;
    const auto window = text.substr(start, maximumSpan);
    auto end = window.find(marker);
    while (end != window.npos) {
        if (!end || window[end - 1] != L'\\') return start + end;
        end = window.find(marker, end + marker.size());
    }
    return text.npos;
}

inline size_t Run(View text, wchar_t character) {
    const auto other = text.find_first_not_of(character);
    return other == text.npos ? text.size() : other;
}

inline void Inline(std::string& rtf, View text, unsigned depth = 0) {
    if (depth == 6) {
        Escape(rtf, text);
        return;
    }
    for (size_t i = 0; i < text.size();) {
        if (text[i] == L'\\' && i + 1 < text.size() &&
            View(L"\\`*_{}[]()#+-.!|~>").find(text[i + 1]) != View::npos) {
            Escape(rtf, text.substr(i + 1, 1));
            i += 2;
            continue;
        }
        if (text[i] == L'`') {
            const auto length = Run(text.substr(i), L'`');
            const auto end = length <= 8 ? Close(text, text.substr(i, length), i + length) : text.npos;
            if (end != text.npos && end > i + length) {
                rtf += "{\\f1\\highlight2 ";
                Escape(rtf, text.substr(i + length, end - i - length));
                rtf += '}';
                i = end + length;
                continue;
            }
            Escape(rtf, text.substr(i, length));
            i += length;
            continue;
        }
        const bool image = text.substr(i, 2) == L"![";
        const size_t label = i + (image ? 2 : 1);
        if (text[i] == L'[' || image) {
            const auto endLabel = Close(text, L"](", label);
            if (endLabel != text.npos) {
                const auto endTarget = Close(text, L")", endLabel + 2);
                if (endTarget != text.npos) {
                    if (!image) rtf += "{\\cf3\\ul ";
                    Inline(rtf, text.substr(label, endLabel - label), depth + 1);
                    if (!image) rtf += '}';
                    i = endTarget + 1;
                    continue;
                }
            }
        }
        if (text[i] == L'*' || text[i] == L'_' || text.substr(i, 2) == L"~~") {
            const wchar_t character = text[i];
            const bool insideWord = character == L'_' && i && !Space(text[i - 1]) &&
                View(L"([{").find(text[i - 1]) == View::npos;
            size_t length = text.size() > i + 1 && text[i + 1] == character ? 2 : 1;
            const bool nested = character != L'~' && length == 2 &&
                text.size() > i + 2 && text[i + 2] == character;
            if (nested) length = 3;
            if (!insideWord && text.size() > i + length && !Space(text[i + length])) {
                const auto end = Close(text, text.substr(i, length), i + length);
                if (end != text.npos && end > i + length && !Space(text[end - 1])) {
                    rtf += character == L'~' ? "{\\strike " : nested ? "{\\b\\i " :
                        length == 2 ? "{\\b " : "{\\i ";
                    Inline(rtf, text.substr(i + length, end - i - length), depth + 1);
                    rtf += '}';
                    i = end + length;
                    continue;
                }
            }
        }
        Escape(rtf, text.substr(i, 1));
        ++i;
    }
}

inline size_t AtxHeading(View text) {
    const size_t size = Run(text, L'#');
    return size >= 1 && size <= 6 && (text.size() == size || Space(text[size])) ? size : 0;
}

inline size_t SetextHeading(View text) {
    if (text.empty()) return 0;
    if ((text.front() == L'=' || text.front() == L'-') && Run(text, text.front()) == text.size())
        return text.front() == L'=' ? 1 : 2;
    return 0;
}

inline bool Rule(View text) {
    if (text.empty() || View(L"-*_").find(text.front()) == View::npos) return false;
    unsigned count = 0;
    for (const wchar_t ch : text) {
        if (ch == text.front()) ++count;
        else if (!Space(ch)) return false;
    }
    return count >= 3;
}

inline size_t ListMarker(View text) {
    if (text.size() >= 2 && View(L"-+*").find(text.front()) != View::npos && Space(text[1])) return 2;
    const auto end = text.find_first_not_of(L"0123456789");
    if (end > 0 && end <= 9 && end + 1 < text.size() &&
        (text[end] == L'.' || text[end] == L')') && Space(text[end + 1]))
        return end + 2;
    return 0;
}

inline std::vector<View> Cells(View row) {
    if (row.empty()) return {};
    if (row.front() == L'|') row.remove_prefix(1);
    if (row.size() > 1 && row.back() == L'|' && row[row.size() - 2] != L'\\') row.remove_suffix(1);
    std::vector<View> cells;
    for (size_t start = 0;;) {
        auto end = row.find(L'|', start);
        while (end != row.npos && end && row[end - 1] == L'\\') end = row.find(L'|', end + 1);
        cells.push_back(Trim(row.substr(start, end == row.npos ? end : end - start)));
        if (end == row.npos) return cells;
        if (cells.size() >= 12) return {};
        start = end + 1;
    }
}

inline bool TableSeparator(View line, size_t columns) {
    if (columns < 2) return false;
    const auto cells = Cells(line);
    if (cells.size() != columns) return false;
    return std::all_of(cells.begin(), cells.end(), [](View cell) {
        if (!cell.empty() && cell.front() == L':') cell.remove_prefix(1);
        if (!cell.empty() && cell.back() == L':') cell.remove_suffix(1);
        return cell.size() >= 3 && Run(cell, L'-') == cell.size();
    });
}

inline void TableRow(std::string& rtf, const std::vector<View>& cells, size_t columns, bool heading) {
    rtf += "\\trowd\\trgaph90";
    for (size_t col = 0; col < columns; ++col) {
        const size_t edge = columns == 2 && !col ? 2700 : (col + 1) * 9500 / columns;
        rtf += "\\clbrdrb\\brdrs\\brdrw7";
        if (heading) rtf += "\\clcbpat2";
        rtf += "\\cellx" + std::to_string(edge);
    }
    rtf += '\n';
    for (size_t col = 0; col < columns; ++col) {
        rtf += "\\pard\\intbl ";
        if (heading) rtf += "\\b ";
        if (col < cells.size()) Inline(rtf, cells[col]);
        if (heading) rtf += "\\b0 ";
        rtf += "\\cell ";
    }
    rtf += "\\row\n";
}

inline void Heading(std::string& rtf, View text, size_t level, int bodyPoints) {
    constexpr unsigned sizes[]{42, 34, 28, 24, 22, 21};
    const unsigned size = (sizes[level - 1] * bodyPoints + 5) / 11;
    rtf += "{\\pard\\sb195\\sa95\\keepn\\b\\fs" + std::to_string(size) + " ";
    Inline(rtf, text);
    rtf += "\\par}\n";
}

inline std::string Document(const Colors& colors, const EditorFont& font, bool source) {
    // RTF keeps the preview native and inert. Links and images never load content.
    std::string rtf = "{\\rtf1\\ansi\\uc1\\deff0{\\fonttbl{\\f0 ";
    EditorFonts::AppendRtfFace(rtf, EditorFonts::Face(font, L"Segoe UI"));
    rtf += ";}{\\f1 ";
    EditorFonts::AppendRtfFace(rtf, source ? EditorFonts::Face(font, L"Consolas") : L"Consolas");
    rtf += ";}}" + RtfColors::Table({colors.text, colors.code, colors.link});
    rtf += "\\f0\\fs" + std::to_string(2 * EditorFonts::Points(font, 11)) + "\\cf1 ";
    return rtf;
}
}

inline void ApplyColors(std::string& rtf, const Colors& colors) {
    RtfColors::Replace(rtf, RtfColors::Table({colors.text, colors.code, colors.link}));
}

inline std::string Render(std::wstring_view text, const Colors& colors = {}, const EditorFont& font = {}) {
    using namespace Detail;
    Lines lines(text);
    std::string rtf = Document(colors, font, false);
    const int bodyPoints = EditorFonts::Points(font, 11);
    const auto codeLine = "{\\pard\\li220\\sa0\\f1\\fs" +
        std::to_string(2 * EditorFonts::Points(font, 10)) + "\\highlight2 ";
    bool paragraph = false;
    wchar_t fence = 0;
    size_t fenceWidth = 0;
    const auto finishParagraph = [&] {
        if (paragraph) rtf += "\\par}\n";
        paragraph = false;
    };
    while (lines.More()) {
        const View raw = lines.Take();
        const View line = Trim(raw);
        const size_t indent = line.empty() ? raw.size() : static_cast<size_t>(line.data() - raw.data());
        if (fence) {
            const size_t end = Run(line, fence);
            if (indent <= 3 && end >= fenceWidth && end == line.size()) {
                fence = 0;
            } else {
                rtf += codeLine;
                Escape(rtf, raw);
                rtf += "\\par}\n";
            }
            continue;
        }
        if (line.empty()) {
            finishParagraph();
            continue;
        }
        if (indent <= 3 && (line.front() == L'`' || line.front() == L'~') && Run(line, line.front()) >= 3) {
            finishParagraph();
            fence = line.front();
            fenceWidth = Run(line, fence);
            continue;
        }
        if (const auto level = AtxHeading(line); level && indent <= 3) {
            finishParagraph();
            auto title = Trim(line.substr(level));
            const auto lastText = title.find_last_not_of(L'#');
            if (lastText != title.npos && lastText + 1 < title.size() && Space(title[lastText]))
                title = Trim(title.substr(0, lastText + 1));
            Heading(rtf, title, level, bodyPoints);
            continue;
        }
        if (lines.More() && line.find(L'|') != line.npos) {
            const auto cells = Cells(line);
            if (TableSeparator(Trim(lines.Peek()), cells.size())) {
                finishParagraph();
                TableRow(rtf, cells, cells.size(), true);
                lines.Take();
                while (lines.More()) {
                    const auto next = Trim(lines.Peek());
                    if (next.empty() || next.find(L'|') == next.npos) break;
                    const auto body = Cells(next);
                    if (body.empty()) break;
                    lines.Take();
                    TableRow(rtf, body, cells.size(), false);
                }
                continue;
            }
        }
        if (lines.More() && !paragraph && !Rule(line) &&
            line.front() != L'>' && !ListMarker(line)) {
            if (const auto level = SetextHeading(Trim(lines.Peek()))) {
                Heading(rtf, line, level, bodyPoints);
                lines.Take();
                continue;
            }
        }
        if (Rule(line)) {
            finishParagraph();
            rtf += "{\\pard\\sb50\\sa80\\brdrb\\brdrs\\brdrw10\\brdrcf2 \\par}\n";
            continue;
        }
        if (line.front() == L'>') {
            finishParagraph();
            rtf += "{\\pard\\li330\\brdrl\\brdrs\\brdrw20\\brdrcf2\\sa65 ";
            Inline(rtf, Trim(line.substr(Run(line, L'>'))));
            rtf += "\\par}\n";
            continue;
        }
        if (const auto marker = ListMarker(line)) {
            finishParagraph();
            const auto left = 400 + std::min<size_t>(indent, 16) * 100;
            rtf += "{\\pard\\li" + std::to_string(left) + "\\fi-240\\sa45 ";
            auto item = Trim(line.substr(marker));
            if (item.substr(0, 4) == L"[ ] ") {
                Escape(rtf, L"☐  ");
                item.remove_prefix(4);
            } else if (item.substr(0, 4) == L"[x] " || item.substr(0, 4) == L"[X] ") {
                Escape(rtf, L"☑  ");
                item.remove_prefix(4);
            } else if (line.front() >= L'0' && line.front() <= L'9') {
                Escape(rtf, line.substr(0, marker));
            } else {
                Escape(rtf, L"•  ");
            }
            Inline(rtf, item);
            rtf += "\\par}\n";
            continue;
        }
        if (!paragraph && indent >= 4) {
            rtf += codeLine;
            Escape(rtf, raw.substr(4));
            rtf += "\\par}\n";
            continue;
        }
        rtf += paragraph ? " " : "{\\pard\\sa155 ";
        paragraph = true;
        Inline(rtf, line);
        if (raw.size() >= 2 && raw.substr(raw.size() - 2) == L"  ") rtf += "\\line ";
    }
    finishParagraph();
    rtf += '}';
    return rtf;
}

inline std::string RenderSource(std::wstring_view text, const Colors& colors = {}, const EditorFont& font = {}) {
    std::string rtf = Detail::Document(colors, font, true);
    rtf += "\\pard\\f1\\fs" + std::to_string(2 * EditorFonts::Points(font, 10)) + " ";
    for (size_t start = 0; start < text.size();) {
        const auto end = text.find_first_of(L"\r\n", start);
        Detail::Escape(rtf, text.substr(start, end == text.npos ? end : end - start));
        if (end == text.npos) break;
        rtf += "\\par\n";
        start = end + 1;
        if (text[end] == L'\r' && start < text.size() && text[start] == L'\n') ++start;
    }
    rtf += '}';
    return rtf;
}
}
