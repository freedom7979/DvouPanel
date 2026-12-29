#include "DiffViewer.h"
#include "DialogAppearance.h"
#include "DialogDpi.h"
#include "DialogIcon.h"
#include "EditorFont.h"
#include "Localize.h"
#include "Compare.h"
#include "DiffFileSave.h"
#include "RtfColors.h"

#include <commctrl.h>
#include <process.h>
#include <richedit.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {
constexpr size_t maximumVisibleLines = 75000;
constexpr size_t maximumVisibleText = 4 * 1024 * 1024;
constexpr int maximumEditDistance = 400;
constexpr int maximumWork = 5000000;
constexpr int leftControl = 571, rightControl = 572, previousControl = 573, nextControl = 574;
constexpr int editModeControl = 575, copyRightControl = 576, copyLeftControl = 577;
constexpr int saveLeftControl = 578, saveRightControl = 579;

struct Line {
    std::wstring_view text;
    size_t hash;

    bool operator==(const Line& other) const { return hash == other.hash && text == other.text; }
};

using Lines = std::vector<Line>;
using Match = std::pair<int, int>;

Lines SplitLines(std::wstring_view text) {
    Lines lines;
    for (size_t start = 0; start <= text.size();) {
        const auto ending = text.find_first_of(L"\r\n", start);
        const auto line = text.substr(start, ending == text.npos ? text.npos : ending - start);
        lines.push_back({line, std::hash<std::wstring_view>{}(line)});
        if (lines.size() > maximumVisibleLines || ending == text.npos) break;
        start = ending + 1;
        if (text[ending] == L'\r' && start < text.size() && text[start] == L'\n') ++start;
    }
    return lines;
}

bool LooksLikeText(const std::wstring& text) {
    return std::none_of(text.begin(), text.end(), [](wchar_t ch) {
        return ch < L' ' && ch != L'\t' && ch != L'\r' && ch != L'\n' && ch != L'\f';
    });
}

struct Span {
    int start;
    int end;
    int Size() const { return end - start; }
};

// Myers shortest-edit trace, bounded by the edit distance and a shared work budget.
bool ExactMatches(const Lines& left, Span lhs, const Lines& right, Span rhs,
                  int& work, const std::atomic_bool& canceled, std::vector<Match>& output) {
    if (!lhs.Size() || !rhs.Size()) return true;
    if (std::abs(lhs.Size() - rhs.Size()) > maximumEditDistance) return false;
    std::vector<std::vector<int>> trace;
    trace.reserve(maximumEditDistance + 1);
    for (int d = 0; d <= maximumEditDistance && !canceled.load(std::memory_order_relaxed); ++d) {
        std::vector<int> row(d * 2 + 1, -1);
        for (int k = -d; k <= d; k += 2) {
            if (--work < 0) return false;
            int x = 0;
            if (d) {
                const auto& prior = trace.back();
                const bool down = k == -d ||
                    (k != d && prior[k + d - 2] < prior[k + d]);
                x = down ? prior[k + d] : prior[k + d - 2] + 1;
            }
            int y = x - k;
            while (x < lhs.Size() && y < rhs.Size() && left[lhs.start + x] == right[rhs.start + y]) {
                if (--work < 0) return false;
                ++x;
                ++y;
            }
            row[k + d] = x;
            if (x != lhs.Size() || y != rhs.Size()) continue;

            const auto first = output.size();
            for (int level = d; level > 0; --level) {
                const auto& prior = trace[level - 1];
                const int diagonal = x - y;
                const bool down = diagonal == -level ||
                    (diagonal != level && prior[diagonal + level - 2] < prior[diagonal + level]);
                const int priorDiagonal = diagonal + (down ? 1 : -1);
                const int priorX = prior[priorDiagonal + level - 1];
                const int priorY = priorX - priorDiagonal;
                while (x > priorX && y > priorY) {
                    --x;
                    --y;
                    output.emplace_back(lhs.start + x, rhs.start + y);
                }
                x = priorX;
                y = priorY;
            }
            while (x > 0 && y > 0) {
                --x;
                --y;
                output.emplace_back(lhs.start + x, rhs.start + y);
            }
            std::reverse(output.begin() + first, output.end());
            return true;
        }
        trace.push_back(std::move(row));
    }
    return false;
}

// Unique lines make useful anchors when a file contains too many edits for an exact trace.
std::vector<Match> UniqueAnchors(const Lines& left, Span lhs, const Lines& right, Span rhs) {
    struct Occurrence {
        int left = -1;
        int right = -1;
        bool repeated = false;
    };
    std::unordered_map<std::wstring_view, Occurrence> seen;
    for (int i = lhs.start; i < lhs.end; ++i) {
        auto& occurrence = seen[left[i].text];
        occurrence.repeated |= occurrence.left != -1;
        occurrence.left = i;
    }
    for (int i = rhs.start; i < rhs.end; ++i) {
        const auto found = seen.find(right[i].text);
        if (found == seen.end()) continue;
        auto& occurrence = found->second;
        occurrence.repeated |= occurrence.right != -1;
        occurrence.right = i;
    }
    std::vector<Match> candidates;
    std::vector<int> previous;
    std::vector<int> tails;
    for (int i = lhs.start; i < lhs.end; ++i) {
        const auto& occurrence = seen.at(left[i].text);
        if (occurrence.repeated || occurrence.right < 0) continue;
        const auto slot = std::lower_bound(tails.begin(), tails.end(), occurrence.right,
            [&](int candidate, int line) { return candidates[candidate].second < line; });
        const int index = static_cast<int>(candidates.size());
        previous.push_back(slot == tails.begin() ? -1 : *(slot - 1));
        candidates.emplace_back(i, occurrence.right);
        if (slot == tails.end()) tails.push_back(index);
        else *slot = index;
    }
    std::vector<Match> matches;
    if (!tails.empty()) {
        for (int index = tails.back(); index >= 0; index = previous[index])
            matches.push_back(candidates[index]);
        std::reverse(matches.begin(), matches.end());
    }
    return matches;
}

void MatchLines(const Lines& left, Span lhs, const Lines& right, Span rhs, bool allowAnchors,
                int& work, const std::atomic_bool& canceled, bool& approximate, std::vector<Match>& matches) {
    if (canceled.load(std::memory_order_relaxed)) return;
    while (lhs.Size() && rhs.Size() && left[lhs.start] == right[rhs.start])
        matches.emplace_back(lhs.start++, rhs.start++);
    const int leftEnd = lhs.end;
    while (lhs.Size() && rhs.Size() && left[lhs.end - 1] == right[rhs.end - 1]) {
        --lhs.end;
        --rhs.end;
    }

    if (lhs.Size() && rhs.Size() && !ExactMatches(left, lhs, right, rhs, work, canceled, matches)) {
        if (canceled.load(std::memory_order_relaxed)) return;
        const auto anchors = allowAnchors ? UniqueAnchors(left, lhs, right, rhs) : std::vector<Match>{};
        if (anchors.empty()) {
            approximate = true;
        } else {
            // Share the remaining work across the windows between anchors.
            for (const auto& [x, y] : anchors) {
                MatchLines(left, {lhs.start, x}, right, {rhs.start, y}, false, work, canceled, approximate, matches);
                matches.emplace_back(x, y);
                lhs.start = x + 1;
                rhs.start = y + 1;
            }
            MatchLines(left, lhs, right, rhs, false, work, canceled, approximate, matches);
        }
    }
    int y = rhs.end;
    for (int x = lhs.end; x < leftEnd; ++x, ++y) matches.emplace_back(x, y);
}

enum class Kind { Equal, Changed, LeftOnly, RightOnly };
struct Row { int left; int right; Kind kind; };

std::vector<Row> AlignedRows(std::vector<Match>& matches, int leftCount, int rightCount) {
    matches.emplace_back(leftCount, rightCount);
    std::vector<Row> rows;
    rows.reserve(std::max(leftCount, rightCount));
    int x = 0, y = 0;
    for (const auto& [nextX, nextY] : matches) {
        while (x < nextX && y < nextY) rows.push_back({x++, y++, Kind::Changed});
        while (x < nextX) rows.push_back({x++, -1, Kind::LeftOnly});
        while (y < nextY) rows.push_back({-1, y++, Kind::RightOnly});
        if (x < leftCount && y < rightCount) rows.push_back({x++, y++, Kind::Equal});
    }
    return rows;
}

struct Comparison {
    std::array<std::wstring, 2> paths;
    std::array<std::wstring, 2> text;
    std::array<DiffFiles::Document, 2> documents;
    std::array<Lines, 2> lines;
    std::vector<Row> rows;
    std::atomic_bool canceled{false};
    HANDLE worker = nullptr;
    HRESULT result = E_UNEXPECTED;
    bool exactBytes = false;
    bool binaryView = false;
    bool approximate = false;
    bool reachedLimit = false;
    DialogIcon progressIcon;
};

std::wstring LongPath(const std::wstring& path) {
    if (path.size() < MAX_PATH || path.rfind(L"\\\\?\\", 0) == 0) return path;
    if (path.rfind(L"\\\\", 0) == 0) return L"\\\\?\\UNC\\" + path.substr(2);
    return L"\\\\?\\" + path;
}

std::vector<Row> CompareLines(const Lines& left, const Lines& right, const std::atomic_bool& canceled,
                              bool& approximate) {
    const int leftCount = static_cast<int>(left.size());
    const int rightCount = static_cast<int>(right.size());
    int work = maximumWork;
    std::vector<Match> matches;
    MatchLines(left, {0, leftCount}, right, {0, rightCount}, true, work, canceled, approximate, matches);
    if (canceled.load(std::memory_order_relaxed)) return {};
    return AlignedRows(matches, leftCount, rightCount);
}

HRESULT Evaluate(Comparison& job) {
    const auto isFormatError = [](HRESULT result) {
        return result == HRESULT_FROM_WIN32(ERROR_BAD_FORMAT) ||
               result == HRESULT_FROM_WIN32(ERROR_NO_UNICODE_TRANSLATION) ||
               result == HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    };
    size_t characters = 0;
    for (size_t side = 0; side < job.paths.size(); ++side) {
        if (job.canceled.load(std::memory_order_relaxed)) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        const HRESULT result = DiffFiles::Load(LongPath(job.paths[side]), job.documents[side], job.text[side]);
        if (FAILED(result) && !isFormatError(result)) return result;
        job.reachedLimit |= result == HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
        job.binaryView |= isFormatError(result) || !LooksLikeText(job.text[side]);
        characters += job.text[side].size();
    }
    if (!job.binaryView && characters <= maximumVisibleText) {
        for (size_t side = 0; side < job.lines.size(); ++side) {
            job.lines[side] = SplitLines(job.text[side]);
            job.reachedLimit |= job.lines[side].size() > maximumVisibleLines;
        }
    } else {
        job.reachedLimit |= characters > maximumVisibleText;
    }
    job.binaryView |= job.reachedLimit;
    if (job.binaryView)
        return CompareFileContents(job.paths[0], job.paths[1], job.exactBytes, &job.canceled);

    job.rows = CompareLines(job.lines[0], job.lines[1], job.canceled, job.approximate);
    if (job.canceled.load(std::memory_order_relaxed)) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    if (job.rows.size() > maximumVisibleLines) {
        job.binaryView = job.reachedLimit = true;
    }
    if (job.binaryView)
        return CompareFileContents(job.paths[0], job.paths[1], job.exactBytes, &job.canceled);
    job.exactBytes = job.documents[0].bytes == job.documents[1].bytes;
    return S_OK;
}

HRESULT LastErrorResult() {
    const DWORD code = GetLastError();
    return code ? HRESULT_FROM_WIN32(code) : E_FAIL;
}

unsigned __stdcall Work(void* data) {
    auto& job = *static_cast<Comparison*>(data);
    try {
        job.result = Evaluate(job);
    } catch (const std::bad_alloc&) {
        job.result = E_OUTOFMEMORY;
    } catch (...) {
        job.result = E_FAIL;
    }
    return 0;
}

HRESULT CALLBACK Progress(HWND dialog, UINT notification, WPARAM button, LPARAM, LONG_PTR data) {
    auto& job = *reinterpret_cast<Comparison*>(data);
    if (notification == TDN_CREATED) {
        job.progressIcon.Apply(dialog);
        SendMessageW(dialog, TDM_SET_MARQUEE_PROGRESS_BAR, TRUE, 0);
        SendMessageW(dialog, TDM_SET_PROGRESS_BAR_MARQUEE, TRUE, 35);
    }
    if (notification == TDN_TIMER && WaitForSingleObject(job.worker, 0) == WAIT_OBJECT_0) {
        SendMessageW(dialog, TDM_ENABLE_BUTTON, IDCANCEL, TRUE);
        SendMessageW(dialog, TDM_CLICK_BUTTON, IDCANCEL, 0);
    }
    if (notification == TDN_BUTTON_CLICKED && button == IDCANCEL &&
        WaitForSingleObject(job.worker, 0) != WAIT_OBJECT_0) {
        job.canceled.store(true, std::memory_order_relaxed);
        CancelSynchronousIo(job.worker);
        SendMessageW(dialog, TDM_SET_ELEMENT_TEXT, TDE_MAIN_INSTRUCTION,
                    reinterpret_cast<LPARAM>(L10n(L"Canceling the comparison…")));
        SendMessageW(dialog, TDM_ENABLE_BUTTON, IDCANCEL, FALSE);
        return S_FALSE;
    }
    return S_OK;
}

HRESULT Prepare(HWND owner, Comparison& job) {
    job.worker = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, Work, &job, 0, nullptr));
    if (!job.worker) return E_OUTOFMEMORY;
    HRESULT result = S_OK;
    if (WaitForSingleObject(job.worker, 130) == WAIT_TIMEOUT) {
        TASKDIALOGCONFIG dialog{};
        dialog.cbSize = sizeof(dialog);
        dialog.hwndParent = owner;
        dialog.dwFlags = TDF_CALLBACK_TIMER | TDF_SHOW_MARQUEE_PROGRESS_BAR |
                         TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
        dialog.dwCommonButtons = TDCBF_CANCEL_BUTTON;
        dialog.pszWindowTitle = L10n(L"Compare file contents");
        dialog.pszMainInstruction = L10n(L"Preparing the file comparison…");
        dialog.pfCallback = Progress;
        dialog.lpCallbackData = reinterpret_cast<LONG_PTR>(&job);
        result = TaskDialogIndirect(&dialog, nullptr, nullptr, nullptr);
        if (FAILED(result)) {
            job.canceled.store(true, std::memory_order_relaxed);
            CancelSynchronousIo(job.worker);
        }
    }
    WaitForSingleObject(job.worker, INFINITE);
    CloseHandle(job.worker);
    job.worker = nullptr;
    if (FAILED(result)) return result;
    return job.canceled.load(std::memory_order_relaxed) ? S_FALSE : job.result;
}

void AppendRtf(std::string& rtf, std::wstring_view text) {
    for (wchar_t character : text) {
        switch (character) {
        case L'\\': case L'{': case L'}':
            rtf += '\\';
            rtf += static_cast<char>(character);
            break;
        case L'\t':
            rtf += "\\tab ";
            break;
        case L'\f':
            rtf += "\\u9228?";
            break;
        default:
            if (character >= L' ' && character <= L'~') {
                rtf += static_cast<char>(character);
            } else {
                rtf += "\\u" + std::to_string(static_cast<short>(character)) + "?";
            }
        }
    }
}

void Highlight(std::string& rtf, unsigned color) {
    rtf += "\\highlight";
    rtf += static_cast<char>('0' + color);
    rtf += ' ';
}

std::pair<size_t, size_t> ChangedSpan(std::wstring_view line, std::wstring_view other) {
    size_t start = 0;
    while (start < line.size() && start < other.size() && line[start] == other[start]) ++start;
    if (start < line.size() && line[start] >= 0xDC00 && line[start] <= 0xDFFF && start) --start;
    size_t end = line.size(), otherEnd = other.size();
    while (end > start && otherEnd > start && line[end - 1] == other[otherEnd - 1]) {
        --end;
        --otherEnd;
    }
    if (end < line.size() && line[end] >= 0xDC00 && line[end] <= 0xDFFF) ++end;
    return {start, end};
}

std::string DiffColorTable() {
    const auto& theme = CurrentTheme();
    if (theme.highContrast)
        return RtfColors::Table({theme.text, theme.surface, theme.surface, theme.surface, theme.surface, theme.surface});
    if (theme.dark)
        return RtfColors::Table({theme.text, RGB(68, 51, 22), RGB(86, 39, 49), RGB(31, 66, 42),
                                 theme.background, RGB(106, 73, 24)});
    return RtfColors::Table({theme.text, RGB(255, 239, 185), RGB(255, 218, 224), RGB(221, 247, 226),
                             theme.background, RGB(253, 198, 86)});
}

std::string MakeRtf(const Comparison& job, int side, const EditorFont& font) {
    const int points = EditorFonts::Points(font, 10);
    std::string rtf = "{\\rtf1\\ansi\\uc1{\\fonttbl{\\f0\\fmodern ";
    EditorFonts::AppendRtfFace(rtf, EditorFonts::Face(font, L"Consolas"));
    rtf += ";}}" + DiffColorTable();
    // Both sides use the same fixed line spacing even if a glyph needs font fallback.
    rtf += "\\f0\\fs" + std::to_string(2 * points) + "\\sl-" + std::to_string(28 * points) + "\\slmult0\\cf1 ";
    bool first = true;
    for (const Row& row : job.rows) {
        if (!first) rtf += "\\par\n";
        first = false;
        const int index = side == 0 ? row.left : row.right;
        const unsigned color = index < 0 ? 5 : row.kind == Kind::Changed ? 2 :
            row.kind == Kind::LeftOnly ? 3 : row.kind == Kind::RightOnly ? 4 : 0;
        const char mark = row.kind == Kind::Equal ? ' ' :
            row.kind == Kind::Changed ? '~' : row.kind == Kind::LeftOnly ? '-' : '+';
        Highlight(rtf, color);
        rtf += mark;
        const auto number = index < 0 ? std::string{} : std::to_string(index + 1);
        rtf.append(6 - number.size(), ' ');
        rtf += number + "  ";
        if (index >= 0) {
            const auto line = job.lines[side][index].text;
            if (row.kind == Kind::Changed) {
                const auto other = job.lines[1 - side][side == 0 ? row.right : row.left].text;
                const auto [start, end] = ChangedSpan(line, other);
                AppendRtf(rtf, line.substr(0, start));
                Highlight(rtf, 6);
                AppendRtf(rtf, line.substr(start, end - start));
                Highlight(rtf, color);
                AppendRtf(rtf, line.substr(end));
            } else {
                AppendRtf(rtf, line);
            }
        }
        Highlight(rtf, 0);
    }
    return rtf + "}";
}

DWORD CALLBACK StreamRtf(DWORD_PTR data, LPBYTE buffer, LONG length, LONG* written) {
    auto& text = *reinterpret_cast<std::string_view*>(data);
    const size_t count = std::min(static_cast<size_t>(length), text.size());
    std::memcpy(buffer, text.data(), count);
    text.remove_prefix(count);
    *written = static_cast<LONG>(count);
    return 0;
}

std::wstring ParagraphText(std::wstring_view text) {
    std::wstring normalized;
    normalized.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == L'\r' || text[i] == L'\n') {
            normalized += L'\r';
            if (text[i] == L'\r' && i + 1 < text.size() && text[i + 1] == L'\n') ++i;
        } else {
            normalized += text[i];
        }
    }
    return normalized;
}

std::wstring ReadEditor(HWND editor) {
    GETTEXTLENGTHEX length{GTL_PRECISE | GTL_NUMCHARS, 1200};
    const auto count = SendMessageW(editor, EM_GETTEXTLENGTHEX, reinterpret_cast<WPARAM>(&length), 0);
    if (count < 0) return {};
    std::wstring text(static_cast<size_t>(count) + 1, L'\0');
    GETTEXTEX reader{static_cast<DWORD>(text.size() * sizeof(wchar_t)), GT_DEFAULT, 1200, nullptr, nullptr};
    const auto read = SendMessageW(editor, EM_GETTEXTEX, reinterpret_cast<WPARAM>(&reader),
                                  reinterpret_cast<LPARAM>(text.data()));
    text.resize(read < 0 ? 0 : static_cast<size_t>(read));
    return ParagraphText(text);
}

std::vector<std::wstring_view> LineEndings(std::wstring_view text) {
    std::vector<std::wstring_view> endings;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] != L'\r' && text[i] != L'\n') continue;
        const auto count = text[i] == L'\r' && i + 1 < text.size() && text[i + 1] == L'\n' ? 2 : 1;
        endings.push_back(text.substr(i, count));
        i += count - 1;
    }
    return endings;
}

std::wstring PreserveLineEndings(std::wstring_view before, std::wstring_view after,
                                 std::wstring_view preferred) {
    const auto endings = LineEndings(before);
    const auto newLines = SplitLines(after);
    std::vector<std::wstring_view> mapped;
    // Homogeneous files just use their original convention. For mixed files,
    // retain the old endings of lines that have a counterpart in the edited text.
    if (std::any_of(endings.begin(), endings.end(), [&](std::wstring_view end) { return end != preferred; })) {
        const std::atomic_bool canceled{false};
        bool approximate = false;
        const auto oldLines = SplitLines(before);
        const auto rows = CompareLines(oldLines, newLines, canceled, approximate);
        mapped.resize(newLines.size(), preferred);
        for (const auto& row : rows)
            if (row.left >= 0 && row.right >= 0 && static_cast<size_t>(row.left) < endings.size())
                mapped[row.right] = endings[row.left];
    }
    std::wstring restored;
    restored.reserve(after.size());
    size_t line = 0;
    for (const wchar_t character : after) {
        if (character != L'\r') restored += character;
        else {
            restored += line < mapped.size() ? mapped[line] : preferred;
            ++line;
        }
    }
    return restored;
}

struct alignas(DWORD) EmptyDialog {
    DLGTEMPLATE header{};
    WORD noMenu = 0;
    WORD defaultClass = 0;
    WORD emptyTitle = 0;
};

struct DiffDialog {
    HWND owner = nullptr, dialog = nullptr;
    std::array<HWND, 2> editors{}, labels{};
    HWND summary = nullptr, previous = nullptr, next = nullptr, close = nullptr;
    HWND editMode = nullptr, copyRight = nullptr, copyLeft = nullptr, saveLeft = nullptr, saveRight = nullptr;
    std::array<std::string, 2> rtf;
    std::vector<int> changeRows;
    Comparison& job;
    EditorFont contentFont;
    DialogIcon icon;
    std::wstring info;
    UINT dpi = 96;
    HFONT font = nullptr;
    bool syncing = false;
    bool editing = false;
    bool savedAny = false;
    std::array<std::wstring, 2> baseline;
    int currentChange = -1;
    int activeEditor = 0;
    int wheelRemainder = 0;
    HRESULT error = S_OK;

    DiffDialog(HWND parent, Comparison& comparison)
        : owner(parent), job(comparison), contentFont(CurrentEditorFontPreference()) {}

    ~DiffDialog() {
        DeleteObject(font);
    }

    int Px(int units) const { return MulDiv(units, dpi, 96); }

    HWND Control(DWORD ex, PCWSTR cls, PCWSTR value, DWORD style, int id) const {
        return CreateWindowExW(ex, cls, value, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0,
            dialog, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    }

    void SetFonts() {
        const HFONT newFont = DialogDpi::PointFont(dpi, 9, L"Segoe UI");
        if (!newFont) return;
        for (const HWND control : {labels[0], labels[1], summary, previous, next, close,
                                   editMode, copyRight, copyLeft, saveLeft, saveRight})
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(newFont), TRUE);
        // Rich Edit receives per-monitor changes directly and keeps point sizes from RTF.
        DeleteObject(font);
        font = newFont;
    }

    void Layout() const {
        RECT area{};
        GetClientRect(dialog, &area);
        const int pad = Px(8), labelHeight = Px(25), buttons = Px(26), gap = Px(5);
        const int bottom = Px(35) + (editing ? buttons + gap : 0);
        const int middle = area.right / 2;
        const int contentY = pad + labelHeight;
        const int contentHeight = std::max(1, static_cast<int>(area.bottom) - contentY - bottom - pad);
        for (int side = 0; side < 2; ++side) {
            const int x = side == 0 ? pad : middle + gap;
            const int end = side == 0 ? middle - gap : area.right - pad;
            const int width = std::max(1, end - x);
            MoveWindow(labels[side], x, pad, width, labelHeight - gap, TRUE);
            MoveWindow(editors[side], x, contentY, width, contentHeight, TRUE);
        }
        const int buttonWidth = Px(93), differenceWidth = Px(128), y = contentY + contentHeight + pad;
        const int finalY = y + (editing ? buttons + gap : 0);
        const int closeX = area.right - pad - buttonWidth;
        const int nextX = closeX - gap - differenceWidth;
        const int previousX = nextX - gap - differenceWidth;
        MoveWindow(close, closeX, finalY, buttonWidth, buttons, TRUE);
        MoveWindow(next, nextX, finalY, differenceWidth, buttons, TRUE);
        MoveWindow(previous, previousX, finalY, differenceWidth, buttons, TRUE);
        MoveWindow(editMode, pad, finalY, Px(111), buttons, TRUE);
        const int summaryX = pad + Px(115);
        MoveWindow(summary, summaryX, finalY, std::max(1, (editing ? closeX : previousX) - summaryX - gap), Px(30), TRUE);
        if (editing) {
            const int directionWidth = Px(158), saveWidth = Px(98);
            MoveWindow(copyRight, pad, y, directionWidth, buttons, TRUE);
            MoveWindow(copyLeft, pad + directionWidth + gap, y, directionWidth, buttons, TRUE);
            const int saveRightX = area.right - pad - saveWidth;
            MoveWindow(saveLeft, saveRightX - gap - saveWidth, y, saveWidth, buttons, TRUE);
            MoveWindow(saveRight, saveRightX, y, saveWidth, buttons, TRUE);
        }
    }

    void PrepareAlignedScroll() const {
        // Rich Edit initially formats only part of long documents. Complete the layout
        // so that either editor can follow a jump directly to a distant scroll position.
        for (const HWND editor : editors) SendMessageW(editor, EM_GETLINECOUNT, 0, 0);
    }

    void MatchScroll(HWND source) {
        const HWND target = source == editors[0] ? editors[1] : editors[0];
        if (editing || syncing || !source || !target) return;
        POINT wanted{}, current{};
        SendMessageW(source, EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&wanted));
        SendMessageW(target, EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&current));
        if (wanted.y == current.y) return;
        current.y = wanted.y;
        syncing = true;
        SendMessageW(target, EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&current));
        syncing = false;
    }

    void ScrollWheel(HWND editor, int delta) {
        wheelRemainder -= delta;
        const int steps = wheelRemainder / WHEEL_DELTA;
        wheelRemainder %= WHEEL_DELTA;
        if (!steps) return;

        UINT lines = 3;
        SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
        if (!lines) return;

        // Use Rich Edit's synchronous scrolling messages. A native wheel animation
        // updates the viewport after WM_MOUSEWHEEL returns and can leave the other side behind.
        if (lines != WHEEL_PAGESCROLL) {
            RECT area{};
            SendMessageW(editor, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&area));
            const POINTL bottom{area.left, std::max(area.top, area.bottom - 1)};
            const auto character = SendMessageW(editor, EM_CHARFROMPOS, 0, reinterpret_cast<LPARAM>(&bottom));
            const auto last = SendMessageW(editor, EM_EXLINEFROMCHAR, 0, character);
            const auto first = SendMessageW(editor, EM_GETFIRSTVISIBLELINE, 0, 0);
            if (lines <= static_cast<UINT>(std::max<LRESULT>(1, last - first))) {
                SendMessageW(editor, EM_LINESCROLL, 0, steps * static_cast<int>(lines));
                return;
            }
        }

        for (int page = 0; page < std::abs(steps); ++page) {
            const auto moved = SendMessageW(editor, EM_SCROLL, steps > 0 ? SB_PAGEDOWN : SB_PAGEUP, 0);
            if (!LOWORD(moved)) break;
        }
    }

    void Jump(bool forward) {
        const int count = static_cast<int>(changeRows.size());
        if (!count) return;
        currentChange = currentChange < 0 ? (forward ? 0 : count - 1) :
            (currentChange + (forward ? 1 : count - 1)) % count;
        const int alignAt = std::max(0, changeRows[currentChange] - 2);
        const LRESULT top = SendMessageW(editors[0], EM_GETFIRSTVISIBLELINE, 0, 0);
        SendMessageW(editors[0], EM_LINESCROLL, 0, alignAt - top);
        SetWindowTextW(summary, (L10n(L"Difference ") + std::to_wstring(currentChange + 1) + L10n(L" of ") +
            std::to_wstring(count) + L"    " + info).c_str());
    }

    bool CanEdit(int side) const {
        return job.documents[side].editable &&
               !DiffFiles::SameFile(job.documents[0], job.documents[1]);
    }

    static void SetTextMode(HWND editor, WPARAM mode) {
        if (SendMessageW(editor, EM_GETTEXTMODE, 0, 0) & mode) return;
        // Rich Edit only changes document mode when its buffer is empty.
        SetWindowTextW(editor, L"");
        SendMessageW(editor, EM_EMPTYUNDOBUFFER, 0, 0);
        SendMessageW(editor, EM_SETTEXTMODE, mode | TM_MULTILEVELUNDO, 0);
    }

    HRESULT SetRtf(int side) const {
        HWND editor = editors[side];
        std::string_view stream(rtf[side]);
        EDITSTREAM input{reinterpret_cast<DWORD_PTR>(&stream), 0, StreamRtf};
        SendMessageW(editor, EM_SETREADONLY, FALSE, 0);
        SendMessageW(editor, EM_SETUNDOLIMIT, 0, 0);
        SetTextMode(editor, TM_RICHTEXT);
        SendMessageW(editor, EM_STREAMIN, SF_RTF, reinterpret_cast<LPARAM>(&input));
        SendMessageW(editor, EM_SETREADONLY, TRUE, 0);
        DialogAppearance::RichEdit(editor);
        SendMessageW(editor, EM_SETSEL, 0, 0);
        return input.dwError ? HRESULT_FROM_WIN32(input.dwError) : S_OK;
    }

    void RefreshAppearance() {
        DialogAppearance::Apply(dialog);
        if (!editors[0] || !editors[1]) return;
        if (editing) {
            for (const HWND editor : editors) DialogAppearance::RichEdit(editor);
            return;
        }

        const auto colors = DiffColorTable();
        for (auto& document : rtf) RtfColors::Replace(document, colors);
        std::array positions{DialogAppearance::DocumentPosition(editors[0]),
                             DialogAppearance::DocumentPosition(editors[1])};
        const bool wasSyncing = syncing;
        syncing = true;
        for (int side = 0; side < 2; ++side) {
            SendMessageW(editors[side], WM_SETREDRAW, FALSE, 0);
            SetRtf(side);
        }
        PrepareAlignedScroll();
        for (int side = 0; side < 2; ++side) {
            positions[side].Restore(editors[side]);
            SendMessageW(editors[side], WM_SETREDRAW, TRUE, 0);
            InvalidateRect(editors[side], nullptr, TRUE);
        }
        syncing = wasSyncing;
    }

    void DescribeDiff() {
        changeRows.clear();
        bool priorDifferent = false;
        for (size_t row = 0; row < job.rows.size(); ++row) {
            const bool different = job.rows[row].kind != Kind::Equal;
            if (different && !priorDifferent) changeRows.push_back(static_cast<int>(row));
            priorDifferent = different;
        }
        currentChange = -1;
        if (changeRows.empty()) {
            info = job.documents[0].bytes == job.documents[1].bytes ? L10n(L"The files have identical contents.")
                : L10n(L"The text matches. The encoding or line endings differ.");
        } else {
            info = L10n(L"~ changed    − left only    + right only");
            if (job.approximate) info += L10n(L"    Some lines are aligned by position.");
        }
        rtf = {MakeRtf(job, 0, contentFont), MakeRtf(job, 1, contentFont)};
    }

    void RefreshDiff() {
        for (int side = 0; side < 2; ++side)
            job.lines[side] = SplitLines(job.text[side]);
        job.approximate = false;
        job.rows = CompareLines(job.lines[0], job.lines[1], job.canceled, job.approximate);
        DescribeDiff();
    }

    int CaretLine(HWND editor) const {
        CHARRANGE cursor{};
        SendMessageW(editor, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&cursor));
        return static_cast<int>(SendMessageW(editor, EM_EXLINEFROMCHAR, 0, cursor.cpMin));
    }

    void SetEditorLine(HWND editor, int line) const {
        const auto location = SendMessageW(editor, EM_LINEINDEX, line, 0);
        if (location < 0) return;
        SendMessageW(editor, EM_SETSEL, location, location);
        SendMessageW(editor, EM_SCROLLCARET, 0, 0);
    }

    void ShowEditControls() {
        for (HWND button : {copyRight, copyLeft, saveLeft, saveRight})
            ShowWindow(button, editing ? SW_SHOWNA : SW_HIDE);
        for (HWND button : {previous, next}) ShowWindow(button, editing ? SW_HIDE : SW_SHOWNA);
        EnableWindow(copyRight, CanEdit(1));
        EnableWindow(copyLeft, CanEdit(0));
        EnableWindow(saveLeft, CanEdit(0));
        EnableWindow(saveRight, CanEdit(1));
        EnableWindow(previous, !changeRows.empty());
        EnableWindow(next, !changeRows.empty());
        SendMessageW(editMode, BM_SETCHECK, editing ? BST_CHECKED : BST_UNCHECKED, 0);
        Layout();
    }

    void BeginEdit() {
        if (!CanEdit(0) && !CanEdit(1)) {
            MessageBoxW(dialog, L10n(L"Editing requires writable regular files with distinct paths."),
                        L10n(L"Edit mode"), MB_OK | MB_ICONINFORMATION);
            ShowEditControls();
            return;
        }
        int row = currentChange >= 0 ? changeRows[currentChange] : CaretLine(editors[activeEditor]);
        if (row < 0 || static_cast<size_t>(row) >= job.rows.size()) row = 0;
        wheelRemainder = 0;
        editing = true;
        for (int side = 0; side < 2; ++side) {
            const HWND editor = editors[side];
            baseline[side] = ParagraphText(job.text[side]);
            SendMessageW(editor, EM_SETREADONLY, FALSE, 0);
            SetTextMode(editor, TM_PLAINTEXT);
            const SETTEXTEX mode{ST_DEFAULT, 1200};
            SendMessageW(editor, EM_SETTEXTEX, reinterpret_cast<WPARAM>(&mode),
                         reinterpret_cast<LPARAM>(baseline[side].c_str()));
            EditorFonts::ApplyPlainText(editor, contentFont);
            DialogAppearance::RichEdit(editor);
            SendMessageW(editor, EM_SETUNDOLIMIT, 100, 0);
            SendMessageW(editor, EM_EMPTYUNDOBUFFER, 0, 0);
            SendMessageW(editor, EM_SETREADONLY, !CanEdit(side), 0);
            int line = job.rows.empty() ? 0 : (side ? job.rows[row].right : job.rows[row].left);
            SetEditorLine(editor, std::max(0, line));
        }
        SetWindowTextW(summary, L10n(L"Use Save to write your changes."));
        ShowEditControls();
        SetFocus(editors[activeEditor]);
    }

    bool SaveEditor(int side) {
        const auto content = ReadEditor(editors[side]);
        if (content == baseline[side]) return true;
        if (!CanEdit(side)) return false;
        if (SplitLines(content).size() > maximumVisibleLines || content.size() > maximumVisibleText) {
            MessageBoxW(dialog, L10n(L"The edited text exceeded the comparison limit."), L10n(L"Save file"),
                        MB_OK | MB_ICONWARNING);
            return false;
        }
        auto& document = job.documents[side];
        auto restored = PreserveLineEndings(job.text[side], content, document.newline);
        std::wstring backup;
        const HRESULT result = DiffFiles::Save(document, restored, backup);
        if (FAILED(result)) {
            std::wstring reason = result == HRESULT_FROM_WIN32(ERROR_FILE_INVALID)
                ? L10n(L"The file has changed on disk. Your edits are still in the editor.")
                : result == HRESULT_FROM_WIN32(ERROR_NO_UNICODE_TRANSLATION)
                ? L10n(L"Some characters cannot be saved in the file's original encoding.")
                : L10n(L"Could not save the file. Error code: ") +
                    std::to_wstring(static_cast<unsigned long>(result));
            if (!backup.empty()) reason += L10n(L"\n\nPrevious copy: ") + backup;
            MessageBoxW(dialog, reason.c_str(), L10n(L"Save file"), MB_OK | MB_ICONWARNING);
            return false;
        }
        savedAny |= result == S_OK;
        baseline[side] = content;
        job.lines[side].clear();
        job.text[side] = std::move(restored);
        if (!backup.empty())
            MessageBoxW(dialog, (L10n(L"The file has been saved. Previous copy: ") + backup).c_str(),
                        L10n(L"Save file"), MB_OK | MB_ICONINFORMATION);
        SetWindowTextW(summary, side ? L10n(L"Right file saved.") : L10n(L"Left file saved."));
        return true;
    }

    bool ConfirmPendingEdits() {
        if (!editing) return true;
        const bool left = ReadEditor(editors[0]) != baseline[0];
        const bool right = ReadEditor(editors[1]) != baseline[1];
        if (!left && !right) return true;
        const int result = MessageBoxW(dialog, L10n(L"Save your changes to the compared files?"),
                                       L10n(L"Unsaved changes"), MB_YESNOCANCEL | MB_DEFBUTTON3 | MB_ICONQUESTION);
        if (result == IDNO) return true;
        return result == IDYES && (!left || SaveEditor(0)) && (!right || SaveEditor(1));
    }

    void ToggleEdit() {
        if (!editing) {
            BeginEdit();
            return;
        }
        if (!ConfirmPendingEdits()) {
            ShowEditControls();
            return;
        }
        editing = false;
        RefreshDiff();
        for (int side = 0; side < 2; ++side) SetRtf(side);
        SetWindowTextW(summary, info.c_str());
        ShowEditControls();
        PrepareAlignedScroll();
        SetFocus(editors[activeEditor]);
    }

    void CopyLine(int source) {
        if (!editing || !CanEdit(1 - source)) return;
        const std::array documents{ReadEditor(editors[0]), ReadEditor(editors[1])};
        if (documents[0].size() + documents[1].size() > maximumVisibleText) return;
        const std::array lines{SplitLines(documents[0]), SplitLines(documents[1])};
        if (lines[0].size() > maximumVisibleLines || lines[1].size() > maximumVisibleLines) return;
        const int caret = CaretLine(editors[source]);
        if (caret < 0 || static_cast<size_t>(caret) >= lines[source].size()) return;

        const auto onSide = [](const Row& row, int side) { return side ? row.right : row.left; };
        bool approximate = false;
        const auto rows = CompareLines(lines[0], lines[1], job.canceled, approximate);
        auto aligned = std::find_if(rows.begin(), rows.end(), [&](const Row& row) {
            return onSide(row, source) == caret;
        });
        if (aligned == rows.end()) return;
        const int targetSide = 1 - source;
        const HWND target = editors[targetSide];
        int at = onSide(*aligned, targetSide);
        const bool replace = at >= 0;
        if (!replace) {
            for (++aligned; aligned != rows.end(); ++aligned) {
                at = onSide(*aligned, targetSide);
                if (at >= 0) break;
            }
        }
        std::wstring line(lines[source][caret].text);
        if (at >= 0) {
            const auto first = SendMessageW(target, EM_LINEINDEX, at, 0);
            if (first < 0) return;
            const auto last = replace ? first + SendMessageW(target, EM_LINELENGTH, first, 0) : first;
            if (!replace) line += L'\r';
            SendMessageW(target, EM_SETSEL, first, last);
        } else {
            const auto end = documents[targetSide].size();
            if (end && documents[targetSide].back() != L'\r') line.insert(line.begin(), L'\r');
            SendMessageW(target, EM_SETSEL, end, end);
        }
        SendMessageW(target, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(line.c_str()));
        SetWindowTextW(summary, source ? L10n(L"Line copied to the left.") : L10n(L"Line copied to the right."));
    }

    static LRESULT CALLBACK EditorProc(HWND window, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
        auto& self = *reinterpret_cast<DiffDialog*>(data);
        const int side = window == self.editors[0] ? 0 : 1;
        if (msg == WM_SETFOCUS) self.activeEditor = side;
        if (self.editing && msg == WM_KEYDOWN && w == 'S' && GetKeyState(VK_CONTROL) < 0) {
            SendMessageW(self.dialog, WM_COMMAND, side ? saveRightControl : saveLeftControl, 0);
            return 0;
        }
        if (self.editing && msg == WM_CHAR && w == 19) return 0;
        if (!self.editing && msg == WM_MOUSEWHEEL && !(GET_KEYSTATE_WPARAM(w) & (MK_SHIFT | MK_CONTROL))) {
            self.ScrollWheel(window, GET_WHEEL_DELTA_WPARAM(w));
            return 0;
        }
        const auto result = DefSubclassProc(window, msg, w, l);
        if (msg == WM_DPICHANGED_AFTERPARENT && side == 1 && !self.editing) {
            self.PrepareAlignedScroll();
            self.MatchScroll(self.editors[self.activeEditor]);
        }
        if (msg == WM_VSCROLL || msg == WM_MOUSEWHEEL || msg == WM_KEYDOWN ||
            msg == WM_LBUTTONUP || (msg == WM_MOUSEMOVE && (w & MK_LBUTTON)) ||
            (msg == WM_TIMER && GetCapture() == window) || msg == EM_SCROLL ||
            msg == EM_LINESCROLL || msg == EM_SCROLLCARET || msg == EM_SETSCROLLPOS)
            self.MatchScroll(window);
        return result;
    }

    HRESULT Init(HWND window) {
        dialog = window;
        SetDialogDpiChangeBehavior(dialog, DDC_DISABLE_ALL, DDC_DISABLE_ALL);
        DialogDpi::CenterOnOwner(dialog, owner, 1250, 750);
        dpi = GetDpiForWindow(dialog);
        icon.Apply(dialog, dpi);
        SetWindowTextW(dialog, L10n(L"File comparison"));
        for (int side = 0; side < 2; ++side) {
            const std::wstring label = (side == 0 ? L10n(L"Left  ") : L10n(L"Right  ")) + job.paths[side];
            labels[side] = Control(WS_EX_CLIENTEDGE, WC_EDITW, label.c_str(), ES_AUTOHSCROLL | ES_READONLY | WS_TABSTOP, 0);
            const int id = side == 0 ? leftControl : rightControl;
            // Reserve the same viewport height when only one side needs a horizontal scrollbar.
            HWND edit = Control(WS_EX_CLIENTEDGE, MSFTEDIT_CLASS, L"",
                                WS_TABSTOP | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE |
                                ES_AUTOHSCROLL | ES_AUTOVSCROLL | ES_DISABLENOSCROLL |
                                ES_NOHIDESEL | ES_WANTRETURN, id);
            if (!labels[side] || !edit) return LastErrorResult();
            editors[side] = edit;
            SendMessageW(edit, EM_SETTARGETDEVICE, 0, 1);
            SendMessageW(edit, EM_EXLIMITTEXT, 0, maximumVisibleText * 2);
            const HRESULT result = SetRtf(side);
            if (FAILED(result)) return result;
            if (!SetWindowSubclass(edit, EditorProc, 1, reinterpret_cast<DWORD_PTR>(this)))
                return LastErrorResult();
        }
        summary = Control(0, WC_STATICW, info.c_str(), SS_NOPREFIX, 0);
        previous = Control(0, WC_BUTTONW, L10n(L"Previous difference"), BS_PUSHBUTTON | WS_TABSTOP, previousControl);
        next = Control(0, WC_BUTTONW, L10n(L"Next difference"), BS_PUSHBUTTON | WS_TABSTOP, nextControl);
        close = Control(0, WC_BUTTONW, L10n(L"Close"), BS_DEFPUSHBUTTON | WS_TABSTOP, IDCANCEL);
        editMode = Control(0, WC_BUTTONW, L10n(L"Edit mode"), BS_AUTOCHECKBOX | WS_TABSTOP, editModeControl);
        copyRight = Control(0, WC_BUTTONW, L10n(L"Copy line to the right"), BS_PUSHBUTTON | WS_TABSTOP, copyRightControl);
        copyLeft = Control(0, WC_BUTTONW, L10n(L"Copy line to the left"), BS_PUSHBUTTON | WS_TABSTOP, copyLeftControl);
        saveLeft = Control(0, WC_BUTTONW, L10n(L"Save left"), BS_PUSHBUTTON | WS_TABSTOP, saveLeftControl);
        saveRight = Control(0, WC_BUTTONW, L10n(L"Save right"), BS_PUSHBUTTON | WS_TABSTOP, saveRightControl);
        if (!summary || !previous || !next || !close || !editMode ||
            !copyRight || !copyLeft || !saveLeft || !saveRight) return LastErrorResult();
        DialogAppearance::Apply(dialog);
        SetFonts();
        ShowEditControls();
        PrepareAlignedScroll();
        SetFocus(editors[0]);
        return S_OK;
    }

    static INT_PTR CALLBACK DialogProc(HWND window, UINT msg, WPARAM w, LPARAM l) {
        if (msg == WM_INITDIALOG) {
            auto* self = reinterpret_cast<DiffDialog*>(l);
            SetWindowLongPtrW(window, DWLP_USER, reinterpret_cast<LONG_PTR>(self));
            try {
                self->error = self->Init(window);
            } catch (const std::bad_alloc&) {
                self->error = E_OUTOFMEMORY;
            }
            if (FAILED(self->error)) EndDialog(window, 0);
            return FALSE;
        }
        auto* self = reinterpret_cast<DiffDialog*>(GetWindowLongPtrW(window, DWLP_USER));
        if (!self) return FALSE;
        if (DialogAppearance::IsColorMessage(msg)) return DialogAppearance::Colors(msg, w, l);
        switch (msg) {
        case AppearanceChanged:
            try { self->RefreshAppearance(); }
            catch (const std::bad_alloc&) {}
            return TRUE;
        case WM_COMMAND: {
            const int command = LOWORD(w);
            try {
                if (command == IDCANCEL) {
                    if (self->ConfirmPendingEdits()) EndDialog(window, 0);
                } else if (command == previousControl || command == nextControl) {
                    self->Jump(command == nextControl);
                } else if (command == editModeControl) {
                    self->ToggleEdit();
                } else if (command == copyRightControl || command == copyLeftControl) {
                    self->CopyLine(command == copyLeftControl ? 1 : 0);
                } else if (self->editing && (command == saveLeftControl || command == saveRightControl)) {
                    self->SaveEditor(command == saveRightControl ? 1 : 0);
                } else {
                    return FALSE;
                }
            } catch (const std::bad_alloc&) {
                MessageBoxW(window, L10n(L"There is not enough memory for this operation."), L10n(L"Compare files"),
                            MB_OK | MB_ICONWARNING);
            }
            return TRUE;
        }
        case WM_CLOSE:
            SendMessageW(window, WM_COMMAND, IDCANCEL, 0);
            return TRUE;
        case WM_SIZE:
            if (self->close && w != SIZE_MINIMIZED) self->Layout();
            return TRUE;
        case WM_DPICHANGED: {
            self->dpi = HIWORD(w);
            self->icon.Apply(window, self->dpi);
            const auto& bounds = *reinterpret_cast<const RECT*>(l);
            if (self->close) self->SetFonts();
            DialogDpi::ApplyBounds(window, bounds);
            if (self->close) self->Layout();
            return TRUE;
        }
        case WM_GETMINMAXINFO: {
            auto& sizing = *reinterpret_cast<MINMAXINFO*>(l);
            sizing.ptMinTrackSize = {self->Px(600), self->Px(280)};
            return TRUE;
        }
        }
        return FALSE;
    }
};

HRESULT CALLBACK BinaryResultIcon(HWND window, UINT notification, WPARAM, LPARAM, LONG_PTR data) {
    if (notification == TDN_CREATED) reinterpret_cast<DialogIcon*>(data)->Apply(window);
    return S_OK;
}

HRESULT BinaryResult(HWND owner, const Comparison& job) {
    const auto description = std::wstring(job.reachedLimit
        ? L10n(L"The files exceed the text preview limit.")
        : L10n(L"The files were compared byte by byte.")) +
        L10n(L"\n\nLeft: ") + job.paths[0] + L10n(L"\nRight: ") + job.paths[1];
    DialogIcon icon;
    TASKDIALOGCONFIG dialog{};
    dialog.cbSize = sizeof(dialog);
    dialog.hwndParent = owner;
    dialog.dwCommonButtons = TDCBF_OK_BUTTON;
    dialog.pszWindowTitle = L10n(L"Compare file contents");
    dialog.pszMainInstruction = job.exactBytes ? L10n(L"The files have identical contents.")
        : L10n(L"The files have different contents.");
    dialog.pszContent = description.c_str();
    dialog.pszMainIcon = TD_INFORMATION_ICON;
    dialog.pfCallback = BinaryResultIcon;
    dialog.lpCallbackData = reinterpret_cast<LONG_PTR>(&icon);
    return TaskDialogIndirect(&dialog, nullptr, nullptr, nullptr);
}

HRESULT OpenDiff(HWND owner, Comparison& job, bool* saved) {
    DiffDialog viewer(owner, job);
    viewer.DescribeDiff();
    const HMODULE richEdit = LoadLibraryExW(L"Msftedit.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!richEdit) return LastErrorResult();
    EmptyDialog dialog;
    dialog.header.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_MAXIMIZEBOX;
    dialog.header.cx = 495;
    dialog.header.cy = 270;
    const auto result = DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &dialog.header, owner,
                                               DiffDialog::DialogProc, reinterpret_cast<LPARAM>(&viewer));
    if (saved) *saved = viewer.savedAny;
    const HRESULT error = result == -1 ? LastErrorResult() : viewer.error;
    FreeLibrary(richEdit);
    return error;
}
}

HRESULT ShowFileComparison(HWND owner, const std::wstring& left, const std::wstring& right,
                           bool* saved) {
    if (saved) *saved = false;
    try {
        Comparison job;
        job.paths = {left, right};
        const HRESULT result = Prepare(owner, job);
        if (result != S_OK) return result;
        return job.binaryView ? BinaryResult(owner, job) : OpenDiff(owner, job, saved);
    } catch (const std::bad_alloc&) {
        return E_OUTOFMEMORY;
    }
}
