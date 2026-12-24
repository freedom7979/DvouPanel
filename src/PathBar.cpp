#include "PathBar.h"
#include "Appearance.h"
#include "Localize.h"
#include "Registry.h"

#include <windowsx.h>

#include <algorithm>
#include <string_view>
#include <utility>

namespace {
constexpr wchar_t windowClass[] = L"DvouPanel.PathBar";
constexpr UINT_PTR clickTimer = 1;
constexpr int overflow = -1;

bool IsSeparator(wchar_t character) { return character == L'\\' || character == L'/'; }

bool IsDriveLetter(wchar_t character) {
    return (character >= L'A' && character <= L'Z') || (character >= L'a' && character <= L'z');
}

bool IsDriveRoot(std::wstring_view path, size_t start) {
    return path.size() >= start + 3 && IsDriveLetter(path[start]) &&
        path[start + 1] == L':' && IsSeparator(path[start + 2]);
}

size_t ShareRootEnd(std::wstring_view path, size_t start) {
    const auto serverEnd = path.find_first_of(L"\\/", start);
    if (serverEnd == path.npos || serverEnd == start || serverEnd + 1 == path.size() ||
        IsSeparator(path[serverEnd + 1])) return 0;
    const auto shareEnd = path.find_first_of(L"\\/", serverEnd + 1);
    return shareEnd == path.npos ? path.size() : shareEnd;
}

struct PathRoot {
    size_t end = 0;
    std::wstring label;
};

PathRoot SplitRoot(std::wstring_view path) {
    if (Registry::IsPath(path)) return {std::wstring_view(Registry::Root).size(), L10n(L"Registry")};
    if (IsDriveRoot(path, 0)) return {3, std::wstring(path.substr(0, 2))};
    if (path.rfind(L"\\\\?\\", 0) == 0) {
        if (IsDriveRoot(path, 4)) return {7, std::wstring(path.substr(4, 2))};
        if (path.size() >= 8 && !_wcsnicmp(path.data() + 4, L"UNC\\", 4)) {
            const auto end = ShareRootEnd(path, 8);
            if (end) return {end, L"\\\\" + std::wstring(path.substr(8, end - 8))};
        } else if (path.size() >= 11 && !_wcsnicmp(path.data() + 4, L"Volume{", 7)) {
            const auto separator = path.find(L'\\', 11);
            if (separator != path.npos && path[separator - 1] == L'}')
                return {separator + 1, std::wstring(path.substr(4, separator - 4))};
        }
        return {};
    }
    if (path.rfind(L"\\\\", 0) == 0 && path.rfind(L"\\\\.\\", 0) != 0) {
        const auto end = ShareRootEnd(path, 2);
        if (end) return {end, std::wstring(path.substr(0, end))};
    }
    return {};
}

std::wstring MenuText(std::wstring_view name) {
    std::wstring text;
    for (wchar_t character : name) {
        if (character == L'&') text += character;
        text += character;
    }
    return text;
}

HFONT PaintFont(HFONT font) {
    return font ? font : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
}

bool PaintFrame(HWND window, WPARAM region) {
    if (!IsWindowVisible(window)) return true;
    WINDOWINFO info{};
    info.cbSize = sizeof(info);
    if (!GetWindowInfo(window, &info)) return false;
    HDC dc = region > 1
        ? GetDCEx(window, reinterpret_cast<HRGN>(region), DCX_WINDOW | DCX_INTERSECTRGN)
        : GetWindowDC(window);
    if (!dc) return false;

    OffsetRect(&info.rcClient, -info.rcWindow.left, -info.rcWindow.top);
    OffsetRect(&info.rcWindow, -info.rcWindow.left, -info.rcWindow.top);
    ExcludeClipRect(dc, info.rcClient.left, info.rcClient.top, info.rcClient.right, info.rcClient.bottom);
    const auto& palette = CurrentTheme();
    const auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
    SetDCBrushColor(dc, palette.surface);
    FillRect(dc, &info.rcWindow, brush);
    SetDCBrushColor(dc, palette.border);
    FrameRect(dc, &info.rcWindow, brush);
    ReleaseDC(window, dc);
    return true;
}

void PositionControl(HWND window, int x, int y, int width, int height) {
    RECT current{};
    if (GetWindowRect(window, &current)) {
        MapWindowPoints(nullptr, GetParent(window), reinterpret_cast<POINT*>(&current), 2);
        const RECT desired{x, y, x + width, y + height};
        if (EqualRect(&current, &desired)) return;
    }
    MoveWindow(window, x, y, width, height, TRUE);
}
}

PathBar::~PathBar() {
    if (recentHost_) RemoveWindowSubclass(recentHost_, RecentHostProcedure, editId_);
    if (recent_) DestroyWindow(recent_);
    if (bar_) DestroyWindow(bar_);
    if (edit_) DestroyWindow(edit_);
    if (underlineFont_) DeleteObject(underlineFont_);
}

bool PathBar::Create(HWND parent, HINSTANCE instance, int editId, PCWSTR recentLabel) {
    WNDCLASSEXW type{};
    type.cbSize = sizeof(type);
    type.style = CS_DBLCLKS;
    type.lpfnWndProc = Procedure;
    type.hInstance = instance;
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    type.lpszClassName = windowClass;
    if (!RegisterClassExW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

    editId_ = editId;
    edit_ = CreateWindowExW(0, WC_EDITW, L"",
                            WS_CHILD | WS_TABSTOP | WS_BORDER | WS_CLIPSIBLINGS | ES_AUTOHSCROLL,
                            0, 0, 0, 0, parent,
                            reinterpret_cast<HMENU>(static_cast<INT_PTR>(editId_)), instance, nullptr);
    if (!edit_) return false;
    if (!SetWindowSubclass(edit_, EditProcedure, 1, reinterpret_cast<DWORD_PTR>(this))) {
        DestroyWindow(std::exchange(edit_, nullptr));
        return false;
    }
    SendMessageW(edit_, EM_SETLIMITTEXT, 32767, 0);
    bar_ = CreateWindowExW(0, windowClass, L"",
                           WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPSIBLINGS,
                           0, 0, 0, 0, parent, nullptr, instance, this);
    if (!bar_) return false;
    recent_ = CreateWindowExW(0, WC_BUTTONW, recentLabel,
                              WS_CHILD | WS_VISIBLE | WS_DISABLED | WS_TABSTOP | BS_OWNERDRAW,
                              0, 0, 0, 0, parent, nullptr, instance, nullptr);
    if (!recent_ || !SetWindowSubclass(parent, RecentHostProcedure, editId_,
                                       reinterpret_cast<DWORD_PTR>(this))) return false;
    recentHost_ = parent;
    return true;
}

void PathBar::SetPath(const std::wstring& parsingPath, const std::wstring& displayPath) {
    CancelClick();
    if (parsingPath_ != parsingPath || displayPath_ != displayPath) {
        parsingPath_ = parsingPath;
        displayPath_ = displayPath;
        hovered_ = -1;
        SetWindowTextW(bar_, displayPath_.c_str());
        BuildSegments();
        Relayout();
    }
    if (!editing_) SetWindowTextW(edit_, displayPath_.c_str());
}

void PathBar::SetFont(HFONT font, UINT dpi) {
    font_ = font;
    dpi_ = dpi ? dpi : USER_DEFAULT_SCREEN_DPI;
    if (underlineFont_) DeleteObject(std::exchange(underlineFont_, nullptr));
    LOGFONTW definition{};
    if (GetObjectW(PaintFont(font_), sizeof(definition), &definition)) {
        definition.lfUnderline = TRUE;
        underlineFont_ = CreateFontIndirectW(&definition);
    }
    SendMessageW(edit_, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
    SendMessageW(edit_, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
                 MAKELPARAM(Px(5), Px(5)));
    Relayout();
}

void PathBar::SetActive(bool active) {
    if (active_ == active) return;
    active_ = active;
    if (bar_) InvalidateRect(bar_, nullptr, FALSE);
    if (edit_) InvalidateRect(edit_, nullptr, TRUE);
}

void PathBar::ApplyAppearance() {
    constexpr UINT flags = RDW_INVALIDATE | RDW_FRAME | RDW_ERASE;
    if (bar_) RedrawWindow(bar_, nullptr, nullptr, flags);
    if (edit_) RedrawWindow(edit_, nullptr, nullptr, flags);
    if (recent_) InvalidateRect(recent_, nullptr, FALSE);
}

void PathBar::Resize(int x, int y, int width, int height, int recentWidth) {
    const int button = std::clamp(recentWidth > 0 ? recentWidth : height, 0, std::max(0, width - 1));
    const int path = width - button;
    PositionControl(edit_, x, y, path, height);
    PositionControl(bar_, x, y, path, height);
    PositionControl(recent_, x + path, y, button, height);
}

void PathBar::SetRecentAvailable(bool available) {
    if (recent_ && (IsWindowEnabled(recent_) != FALSE) != available) EnableWindow(recent_, available);
}

void PathBar::BeginEdit(bool selectAll) {
    CancelClick();
    if (!editing_) {
        editing_ = true;
        SetWindowTextW(edit_, displayPath_.c_str());
        ShowWindow(bar_, SW_HIDE);
        ShowWindow(edit_, SW_SHOWNA);
        SetFocus(edit_);
    } else SetFocus(edit_);
    if (selectAll) SendMessageW(edit_, EM_SETSEL, 0, -1);
}

void PathBar::EndEdit() {
    if (!editing_) return;
    editing_ = false;
    ShowWindow(edit_, SW_HIDE);
    SetWindowTextW(edit_, displayPath_.c_str());
    ShowWindow(bar_, SW_SHOWNA);
}

void PathBar::BuildSegments() {
    segments_.clear();
    const auto root = SplitRoot(parsingPath_);
    if (!root.end) {
        if (!displayPath_.empty()) segments_.push_back({displayPath_, parsingPath_.size()});
        return;
    }
    segments_.push_back({root.label, root.end});
    size_t start = root.end;
    while (start < parsingPath_.size()) {
        while (start < parsingPath_.size() && IsSeparator(parsingPath_[start])) ++start;
        if (start == parsingPath_.size()) break;
        auto end = parsingPath_.find_first_of(L"\\/", start);
        if (end == parsingPath_.npos) end = parsingPath_.size();
        segments_.push_back({parsingPath_.substr(start, end - start), end});
        start = end;
    }
}

void PathBar::Relayout() {
    CancelClick();
    pressed_ = hovered_ = -1;
    boxes_.clear();
    if (!bar_) return;
    RECT available{};
    GetClientRect(bar_, &available);
    const int left = Px(3), separator = Px(13);
    const int limit = available.right - Px(25);
    if (segments_.empty() || limit <= left) {
        focused_ = -1;
        InvalidateRect(bar_, nullptr, FALSE);
        return;
    }
    HDC dc = GetDC(bar_);
    if (!dc) return;
    const auto originalFont = SelectObject(dc, PaintFont(font_));
    std::vector<int> widths;
    widths.reserve(segments_.size());
    for (const auto& segment : segments_) {
        SIZE size{};
        GetTextExtentPoint32W(dc, segment.label.data(), static_cast<int>(segment.label.size()), &size);
        widths.push_back(size.cx + Px(12));
    }
    SelectObject(dc, originalFont);
    ReleaseDC(bar_, dc);

    int remaining = limit - left;
    size_t first = widths.size();
    while (first && widths[first - 1] + (first == widths.size() ? 0 : separator) <= remaining) {
        remaining -= widths[first - 1] + (first == widths.size() ? 0 : separator);
        --first;
    }
    int x = left;
    const int overflowWidth = Px(23);
    if (first && widths.size() > 1 && left + overflowWidth + separator < limit) {
        size_t visible = first;
        remaining -= overflowWidth + separator;
        while (remaining < 0 && visible + 1 < widths.size()) {
            remaining += widths[visible] + separator;
            ++visible;
        }
        first = std::min(visible, widths.size() - 1);
        boxes_.push_back({overflow, {x, Px(1), x + overflowWidth, available.bottom - Px(1)}});
        x += overflowWidth + separator;
    } else if (first == widths.size()) first = widths.size() - 1;
    for (size_t i = first; i < widths.size() && x < limit; ++i) {
        const int right = std::min(x + widths[i], limit);
        boxes_.push_back({static_cast<int>(i), {x, Px(1), right, available.bottom - Px(1)}});
        x = right + separator;
    }
    if (focused_ >= static_cast<int>(boxes_.size())) focused_ = -1;
    InvalidateRect(bar_, nullptr, FALSE);
}

void PathBar::Paint(HDC dc) const {
    const auto& palette = CurrentTheme();
    const auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
    const auto state = SaveDC(dc);
    if (!state) return;
    RECT area{};
    GetClientRect(bar_, &area);
    SetDCBrushColor(dc, palette.surface);
    FillRect(dc, &area, brush);
    SetDCBrushColor(dc, palette.border);
    FrameRect(dc, &area, brush);
    HPEN pen = CreatePen(PS_SOLID, std::max(1, Px(1)), palette.muted);
    if (pen) SelectObject(dc, pen);
    SetBkMode(dc, TRANSPARENT);
    const COLORREF textColor = active_ ? palette.accentText : palette.text;
    for (size_t i = 0; i < boxes_.size(); ++i) {
        const auto& box = boxes_[i];
        const bool hot = hovered_ == static_cast<int>(i) || pressed_ == static_cast<int>(i);
        SelectObject(dc, hot && underlineFont_ ? underlineFont_ : PaintFont(font_));
        SetTextColor(dc, textColor);
        RECT text = box.area;
        text.left += Px(6);
        text.right -= Px(6);
        const auto label = box.segment == overflow ? std::wstring_view(L"…") :
            std::wstring_view(segments_[box.segment].label);
        DrawTextW(dc, label.data(), static_cast<int>(label.size()), &text,
                  DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        if (GetFocus() == bar_ && focused_ == static_cast<int>(i)) DrawFocusRect(dc, &box.area);
        if (pen && i + 1 < boxes_.size()) {
            const int x = (box.area.right + boxes_[i + 1].area.left) / 2;
            const int y = area.bottom / 2;
            const POINT arrow[] = {{x - Px(2), y - Px(3)}, {x + Px(1), y}, {x - Px(2), y + Px(3)}};
            Polyline(dc, arrow, ARRAYSIZE(arrow));
        }
    }
    RestoreDC(dc, state);
    if (pen) DeleteObject(pen);
}

void PathBar::PaintRecentButton(const DRAWITEMSTRUCT& draw) const {
    const auto& palette = CurrentTheme();
    const auto state = SaveDC(draw.hDC);
    if (!state) return;
    const bool disabled = (draw.itemState & ODS_DISABLED) != 0;
    const bool pressed = (draw.itemState & ODS_SELECTED) != 0;
    const auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
    SetDCBrushColor(draw.hDC, pressed ? palette.selection : palette.surface);
    FillRect(draw.hDC, &draw.rcItem, brush);
    SetDCBrushColor(draw.hDC, palette.border);
    FrameRect(draw.hDC, &draw.rcItem, brush);

    if (draw.rcItem.right - draw.rcItem.left >= Px(10)) {
        const int x = (draw.rcItem.left + draw.rcItem.right) / 2;
        const int y = (draw.rcItem.top + draw.rcItem.bottom) / 2;
        const POINT triangle[] = {{x - Px(4), y - Px(2)}, {x + Px(4), y - Px(2)}, {x, y + Px(3)}};
        SetDCBrushColor(draw.hDC, disabled ? palette.muted : pressed ? palette.onSelection : palette.text);
        SelectObject(draw.hDC, brush);
        SelectObject(draw.hDC, GetStockObject(NULL_PEN));
        Polygon(draw.hDC, triangle, ARRAYSIZE(triangle));
    }
    if ((draw.itemState & (ODS_FOCUS | ODS_NOFOCUSRECT)) == ODS_FOCUS) {
        RECT focus = draw.rcItem;
        InflateRect(&focus, -Px(2), -Px(2));
        DrawFocusRect(draw.hDC, &focus);
    }
    RestoreDC(draw.hDC, state);
}

int PathBar::HitTest(POINT point) const {
    const auto found = std::find_if(boxes_.begin(), boxes_.end(),
                                    [point](const Box& box) { return PtInRect(&box.area, point); });
    return found == boxes_.end() ? -1 : static_cast<int>(found - boxes_.begin());
}

void PathBar::CancelClick() {
    if (pending_ < 0) return;
    KillTimer(bar_, clickTimer);
    pending_ = -1;
}

void PathBar::NotifyNavigation(int segment) const {
    if (segment < 0 || static_cast<size_t>(segment + 1) >= segments_.size()) return;
    const auto destination = parsingPath_.substr(0, segments_[segment].endOffset);
    PathBarNavigation notice{{bar_, static_cast<UINT_PTR>(editId_), PathBarNavigate}, destination.c_str()};
    SendMessageW(GetParent(bar_), WM_NOTIFY, notice.hdr.idFrom, reinterpret_cast<LPARAM>(&notice));
}

void PathBar::Activate(int index) {
    if (index < 0 || index >= static_cast<int>(boxes_.size())) return;
    const auto& box = boxes_[index];
    if (box.segment != overflow) {
        NotifyNavigation(box.segment);
        return;
    }
    if (boxes_.size() < 2) return;
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    for (int i = 0; i < boxes_[1].segment; ++i)
        AppendMenuW(menu, MF_STRING, i + 1, MenuText(segments_[i].label).c_str());
    POINT anchor{box.area.left, box.area.bottom};
    ClientToScreen(bar_, &anchor);
    const UINT command = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN,
                                         anchor.x, anchor.y, bar_, nullptr);
    DestroyMenu(menu);
    if (command) NotifyNavigation(static_cast<int>(command - 1));
}

LRESULT CALLBACK PathBar::Procedure(HWND window, UINT msg, WPARAM w, LPARAM l) {
    auto* self = reinterpret_cast<PathBar*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        self = static_cast<PathBar*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        self->bar_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    return self ? self->Handle(msg, w, l) : DefWindowProcW(window, msg, w, l);
}

LRESULT CALLBACK PathBar::EditProcedure(HWND window, UINT msg, WPARAM w, LPARAM l,
                                        UINT_PTR subclass, DWORD_PTR data) {
    if (msg == WM_NCPAINT && PaintFrame(window, w)) return 0;
    if (msg == WM_NCDESTROY) {
        reinterpret_cast<PathBar*>(data)->edit_ = nullptr;
        RemoveWindowSubclass(window, EditProcedure, subclass);
    }
    return DefSubclassProc(window, msg, w, l);
}

LRESULT CALLBACK PathBar::RecentHostProcedure(HWND window, UINT msg, WPARAM w, LPARAM l,
                                              UINT_PTR subclass, DWORD_PTR data) {
    auto& self = *reinterpret_cast<PathBar*>(data);
    if (msg == WM_DRAWITEM && l) {
        const auto& draw = *reinterpret_cast<const DRAWITEMSTRUCT*>(l);
        if (draw.hwndItem == self.recent_) {
            self.PaintRecentButton(draw);
            return TRUE;
        }
    }
    if (msg == WM_COMMAND && HIWORD(w) == BN_CLICKED && l && reinterpret_cast<HWND>(l) == self.recent_) {
        const auto button = self.recent_;
        const NMHDR notice{self.bar_, static_cast<UINT_PTR>(self.editId_), PathBarRecent};
        SendMessageW(button, BM_SETSTATE, TRUE, 0);
        SendMessageW(window, WM_NOTIFY, notice.idFrom, reinterpret_cast<LPARAM>(&notice));
        if (IsWindow(button)) SendMessageW(button, BM_SETSTATE, FALSE, 0);
        return 0;
    }
    if (msg == WM_NCDESTROY) {
        self.recentHost_ = self.recent_ = nullptr;
        RemoveWindowSubclass(window, RecentHostProcedure, subclass);
    }
    return DefSubclassProc(window, msg, w, l);
}

LRESULT PathBar::Handle(UINT msg, WPARAM w, LPARAM l) {
    const POINT mouse{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        if (const HDC dc = BeginPaint(bar_, &paint)) Paint(dc);
        EndPaint(bar_, &paint);
        return 0;
    }
    case WM_PRINTCLIENT:
        if (w) Paint(reinterpret_cast<HDC>(w));
        return 0;
    case WM_ERASEBKGND: return 1;
    case WM_SIZE: Relayout(); return 0;
    case WM_GETDLGCODE: return DLGC_WANTARROWS | DLGC_WANTCHARS;
    case WM_SETFOCUS:
        if (!boxes_.empty() && focused_ < 0) focused_ = static_cast<int>(boxes_.size()) - 1;
        InvalidateRect(bar_, nullptr, FALSE);
        return 0;
    case WM_KILLFOCUS:
        CancelClick();
        InvalidateRect(bar_, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDOWN:
        SetFocus(bar_);
        focused_ = pressed_ = HitTest(mouse);
        if (pressed_ < 0) BeginEdit(true);
        else SetCapture(bar_);
        InvalidateRect(bar_, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        const int pressed = std::exchange(pressed_, -1);
        if (GetCapture() == bar_) ReleaseCapture();
        if (pressed >= 0 && pressed == HitTest(mouse)) {
            CancelClick();
            if (boxes_[pressed].segment != static_cast<int>(segments_.size()) - 1) {
                pending_ = pressed;
                // Keep the first click tentative until Windows has ruled out a double-click.
                if (!SetTimer(bar_, clickTimer, GetDoubleClickTime(), nullptr)) {
                    pending_ = -1;
                    Activate(pressed);
                }
            }
        }
        InvalidateRect(bar_, nullptr, FALSE);
        return 0;
    }
    case WM_LBUTTONDBLCLK:
        pressed_ = -1;
        if (GetCapture() == bar_) ReleaseCapture();
        BeginEdit(true);
        return 0;
    case WM_CAPTURECHANGED:
        pressed_ = -1;
        InvalidateRect(bar_, nullptr, FALSE);
        return 0;
    case WM_MOUSEMOVE: {
        if (!trackingMouse_) {
            TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, bar_, 0};
            trackingMouse_ = TrackMouseEvent(&tracking) != FALSE;
        }
        const int box = HitTest(mouse);
        if (hovered_ != box) {
            hovered_ = box;
            InvalidateRect(bar_, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        trackingMouse_ = false;
        hovered_ = -1;
        InvalidateRect(bar_, nullptr, FALSE);
        return 0;
    case WM_TIMER:
        if (w == clickTimer) {
            const int pending = pending_;
            CancelClick();
            Activate(pending);
            return 0;
        }
        break;
    case WM_KEYDOWN:
        if (w == VK_F2 || (w == VK_RETURN &&
                (focused_ < 0 || focused_ + 1 == static_cast<int>(boxes_.size())))) {
            BeginEdit(true);
            return 0;
        }
        if (w == VK_RETURN || w == VK_SPACE) {
            CancelClick();
            Activate(focused_);
            return 0;
        }
        if (!boxes_.empty() && (w == VK_LEFT || w == VK_RIGHT || w == VK_HOME || w == VK_END)) {
            const auto last = static_cast<int>(boxes_.size()) - 1;
            if (w == VK_HOME) focused_ = 0;
            else if (w == VK_END) focused_ = last;
            else focused_ = std::clamp(focused_ + (w == VK_LEFT ? -1 : 1), 0, last);
            InvalidateRect(bar_, nullptr, FALSE);
            return 0;
        }
        break;
    case WM_GETFONT: return reinterpret_cast<LRESULT>(font_);
    case WM_NCDESTROY: {
        CancelClick();
        const auto window = std::exchange(bar_, nullptr);
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        return DefWindowProcW(window, msg, w, l);
    }
    }
    return DefWindowProcW(bar_, msg, w, l);
}
