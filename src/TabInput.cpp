#include "TabInput.h"
#include "Appearance.h"

#include <commctrl.h>
#include <windowsx.h>

#include <algorithm>
#include <cstdlib>
#include <new>

namespace {
constexpr UINT_PTR subclassId = 1;
constexpr UINT_PTR scrollbarSubclassId = 2;
constexpr UINT_PTR scrollTimer = 1;
constexpr UINT scrollInterval = 230;

enum class Gesture { None, LeftButton, MiddleButton };

struct TabInput {
    UINT reorderMessage;
    UINT closeMessage;
    Gesture gesture = Gesture::None;
    int item = -1;
    int hotItem = -1;
    POINT pressed{};
    bool dragging = false;
    int scrollDirection = 0;
    RECT marker{};
};

struct DropPosition {
    int index = -1;
    RECT marker{};
};

POINT MousePoint(LPARAM position) {
    return {GET_X_LPARAM(position), GET_Y_LPARAM(position)};
}

int HitItem(HWND tab, POINT point) {
    TCHITTESTINFO hit{point, 0};
    return TabCtrl_HitTest(tab, &hit);
}

HWND ScrollButtons(HWND tab, RECT& bounds) {
    HWND buttons = FindWindowExW(tab, nullptr, UPDOWN_CLASSW, nullptr);
    if (!buttons || !IsWindowVisible(buttons) || !GetWindowRect(buttons, &bounds)) return nullptr;
    MapWindowPoints(nullptr, tab, reinterpret_cast<POINT*>(&bounds), 2);
    return buttons;
}

bool DrawDarkTabs() {
    const auto& palette = CurrentTheme();
    return palette.dark && !palette.highContrast;
}

void FillColor(HDC dc, const RECT& area, COLORREF color) {
    const auto previous = SetDCBrushColor(dc, color);
    FillRect(dc, &area, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    if (previous != CLR_INVALID) SetDCBrushColor(dc, previous);
}

COLORREF MixColor(COLORREF first, COLORREF second, int percent) {
    const auto mix = [percent](int a, int b) {
        return (a * (100 - percent) + b * percent + 50) / 100;
    };
    return RGB(mix(GetRValue(first), GetRValue(second)),
        mix(GetGValue(first), GetGValue(second)), mix(GetBValue(first), GetBValue(second)));
}

void SetHotItem(HWND tab, TabInput& state, int item) {
    if (item == state.hotItem) return;
    state.hotItem = item;
    if (DrawDarkTabs()) InvalidateRect(tab, nullptr, FALSE);
}

void PaintScrollButtons(HWND window, HDC dc) {
    RECT area{};
    GetClientRect(window, &area);
    const auto& palette = CurrentTheme();
    FillColor(dc, area, palette.background);
    const int middle = area.right / 2;
    FillColor(dc, {middle, 0, middle + 1, area.bottom}, palette.border);
    int first = 0, last = 0;
    SendMessageW(window, UDM_GETRANGE32, reinterpret_cast<WPARAM>(&first),
                 reinterpret_cast<LPARAM>(&last));
    const auto position = static_cast<int>(SendMessageW(window, UDM_GETPOS32, 0, 0));
    const int delta = std::max(2, MulDiv(3, GetDpiForWindow(window), USER_DEFAULT_SCREEN_DPI));
    for (const int direction : {-1, 1}) {
        const int x = direction < 0 ? middle / 2 : middle + (area.right - middle) / 2;
        const int y = area.bottom / 2;
        const bool atLimit = direction < 0 ? position == first : position == last;
        const auto pen = CreatePen(PS_SOLID, 1, atLimit ? palette.muted : palette.text);
        if (!pen) continue;
        const auto old = SelectObject(dc, pen);
        const POINT chevron[] = {{x - direction * delta, y - delta},
                                 {x + direction * delta, y},
                                 {x - direction * delta, y + delta}};
        Polyline(dc, chevron, ARRAYSIZE(chevron));
        SelectObject(dc, old);
        DeleteObject(pen);
    }
}

LRESULT CALLBACK ScrollButtonsSubclass(HWND window, UINT message, WPARAM w, LPARAM l,
                                      UINT_PTR id, DWORD_PTR) {
    if (message == WM_NCDESTROY) RemoveWindowSubclass(window, ScrollButtonsSubclass, id);
    if (DrawDarkTabs()) {
        if (message == WM_ERASEBKGND) return 1;
        if (message == WM_PAINT) {
            PAINTSTRUCT paint{};
            if (const HDC dc = BeginPaint(window, &paint)) PaintScrollButtons(window, dc);
            EndPaint(window, &paint);
            return 0;
        }
        if (message == WM_PRINTCLIENT) {
            if (w) PaintScrollButtons(window, reinterpret_cast<HDC>(w));
            return 0;
        }
    }
    return DefSubclassProc(window, message, w, l);
}

void PaintDarkTabs(HWND tab, HDC dc, const TabInput& state) {
    const int saved = SaveDC(dc);
    if (!saved) return;
    RECT client{}, buttons{};
    GetClientRect(tab, &client);
    const auto& palette = CurrentTheme();
    if (const HWND scroll = ScrollButtons(tab, buttons)) {
        DWORD_PTR subclassData = 0;
        if (!GetWindowSubclass(scroll, ScrollButtonsSubclass, scrollbarSubclassId, &subclassData) &&
            SetWindowSubclass(scroll, ScrollButtonsSubclass, scrollbarSubclassId, 0))
            InvalidateRect(scroll, nullptr, FALSE);
        client.right = std::min(client.right, buttons.left);
    }
    IntersectClipRect(dc, client.left, client.top, client.right, client.bottom);
    FillColor(dc, client, palette.background);
    auto font = reinterpret_cast<HFONT>(SendMessageW(tab, WM_GETFONT, 0, 0));
    SelectObject(dc, font ? font : GetStockObject(DEFAULT_GUI_FONT));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, palette.text);

    const auto selected = TabCtrl_GetCurSel(tab);
    const auto focused = GetFocus() == tab ? TabCtrl_GetCurFocus(tab) : -1;
    const auto dpi = GetDpiForWindow(tab);
    const auto px = [dpi](int value) { return MulDiv(value, dpi, USER_DEFAULT_SCREEN_DPI); };
    const auto gap = px(6);
    const auto inactiveFill = MixColor(palette.background, palette.border, 24);
    const auto hoveredFill = MixColor(palette.background, palette.border, 40);
    const auto selectedFill = MixColor(palette.background, palette.border, 55);
    const auto inactiveEdge = MixColor(palette.border, palette.text, 8);
    const auto selectedEdge = MixColor(palette.border, palette.text, 25);
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SelectObject(dc, GetStockObject(DC_PEN));
    const auto count = TabCtrl_GetItemCount(tab);
    for (int i = 0; i < count; ++i) {
        RECT area{}, visible{};
        if (!TabCtrl_GetItemRect(tab, i, &area) || !IntersectRect(&visible, &client, &area))
            continue;
        const bool active = i == selected;
        const bool hot = i == state.hotItem && !state.dragging;
        RECT shape = area;
        shape.right -= px(2);
        if (!active) shape.top += px(2);
        if (const int tabClip = SaveDC(dc)) {
            IntersectClipRect(dc, shape.left, shape.top, shape.right, shape.bottom);
            SetDCBrushColor(dc, active ? selectedFill : hot ? hoveredFill : inactiveFill);
            SetDCPenColor(dc, active || hot ? selectedEdge : inactiveEdge);
            RoundRect(dc, shape.left, shape.top, shape.right, shape.bottom + px(6), px(6), px(6));
            RestoreDC(dc, tabClip);
        }
        wchar_t label[256]{};
        TCITEMW item{};
        item.mask = TCIF_TEXT;
        item.pszText = label;
        item.cchTextMax = ARRAYSIZE(label);
        if (TabCtrl_GetItem(tab, i, &item)) {
            RECT text = area;
            InflateRect(&text, -gap, 0);
            DrawTextW(dc, label, -1, &text,
                      DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        }
        if (i == focused && !(GetWindowLongPtrW(tab, GWL_STYLE) & TCS_FOCUSNEVER))
            DrawFocusRect(dc, &area);
    }
    if (!IsRectEmpty(&state.marker)) FillColor(dc, state.marker, palette.accent);
    RestoreDC(dc, saved);
}

DropPosition PositionForDrop(HWND tab, int source, POINT point) {
    RECT client{}, sourceBounds{}, buttons{};
    GetClientRect(tab, &client);
    if (!TabCtrl_GetItemRect(tab, source, &sourceBounds)) return {};
    if (ScrollButtons(tab, buttons)) client.right = std::min(client.right, buttons.left);
    client.top = std::max(client.top, sourceBounds.top);
    client.bottom = std::min(client.bottom, sourceBounds.bottom);
    if (!PtInRect(&client, point)) return {};

    int slot = -1;
    LONG lineX = 0;
    const int count = TabCtrl_GetItemCount(tab);
    for (int i = 0; i < count; ++i) {
        RECT item{};
        if (!TabCtrl_GetItemRect(tab, i, &item) || item.right <= client.left || item.left >= client.right)
            continue;
        if (point.x < item.left + (item.right - item.left) / 2) {
            slot = i;
            lineX = item.left;
            break;
        }
        slot = i + 1;
        lineX = item.right;
    }
    if (slot < 0) return {};
    const int destination = slot > source ? slot - 1 : slot;
    if (destination == source) return {destination, {}};
    lineX = std::clamp(lineX, client.left + 1, std::max(client.left + 1, client.right - 2));
    return {destination, {lineX - 1, client.top, lineX + 2, client.bottom}};
}

void MarkDrop(HWND tab, TabInput& state, RECT marker) {
    if (EqualRect(&state.marker, &marker)) return;
    state.marker = marker;
    InvalidateRect(tab, nullptr, FALSE);
}

void StopScroll(HWND tab, TabInput& state) {
    if (!state.scrollDirection) return;
    KillTimer(tab, scrollTimer);
    state.scrollDirection = 0;
}

void UpdateScroll(HWND tab, TabInput& state, POINT point) {
    RECT buttons{};
    int direction = 0;
    if (ScrollButtons(tab, buttons) && PtInRect(&buttons, point))
        direction = point.x < buttons.left + (buttons.right - buttons.left) / 2 ? -1 : 1;
    if (direction == state.scrollDirection) return;
    StopScroll(tab, state);
    if (direction && SetTimer(tab, scrollTimer, scrollInterval, nullptr))
        state.scrollDirection = direction;
}

void ScrollTabs(HWND tab, int direction) {
    RECT bounds{};
    const HWND buttons = ScrollButtons(tab, bounds);
    if (!buttons || !direction) return;
    int first = 0, last = 0;
    SendMessageW(buttons, UDM_GETRANGE32, reinterpret_cast<WPARAM>(&first),
                 reinterpret_cast<LPARAM>(&last));
    const int position = static_cast<int>(SendMessageW(buttons, UDM_GETPOS32, 0, 0));
    const int next = std::clamp(position + direction, first, last);
    if (position == next) return;
    SendMessageW(buttons, UDM_SETPOS32, 0, next);
    SendMessageW(tab, WM_HSCROLL, MAKEWPARAM(SB_THUMBPOSITION, next), reinterpret_cast<LPARAM>(buttons));
}

void ClearGesture(HWND tab, TabInput& state) {
    state.gesture = Gesture::None;
    state.item = -1;
    state.dragging = false;
    StopScroll(tab, state);
    MarkDrop(tab, state, {});
}

void FinishGesture(HWND tab, TabInput& state) {
    ClearGesture(tab, state);
    if (GetCapture() == tab) ReleaseCapture();
}

bool StartGesture(HWND tab, TabInput& state, Gesture gesture, LPARAM position) {
    const POINT point = MousePoint(position);
    const int item = HitItem(tab, point);
    if (item < 0) return false;
    SetCapture(tab);
    if (GetCapture() != tab) return false;
    state.gesture = gesture;
    state.item = item;
    state.pressed = point;
    return true;
}

bool DragStarted(HWND tab, POINT origin, POINT point) {
    const UINT dpi = GetDpiForWindow(tab);
    return std::abs(point.x - origin.x) >= GetSystemMetricsForDpi(SM_CXDRAG, dpi) ||
           std::abs(point.y - origin.y) >= GetSystemMetricsForDpi(SM_CYDRAG, dpi);
}

LRESULT CALLBACK TabSubclass(HWND tab, UINT message, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
    auto& state = *reinterpret_cast<TabInput*>(data);
    switch (message) {
    case WM_LBUTTONDOWN:
        if (state.gesture != Gesture::None) return 0;
        if (TabCtrl_GetItemCount(tab) > 1 && StartGesture(tab, state, Gesture::LeftButton, l))
            return 0;
        break;
    case WM_MBUTTONDOWN:
        if (state.gesture != Gesture::None || StartGesture(tab, state, Gesture::MiddleButton, l))
            return 0;
        break;
    case WM_MOUSEMOVE:
        if (state.gesture == Gesture::LeftButton) {
            const POINT point = MousePoint(l);
            if (!state.dragging) state.dragging = DragStarted(tab, state.pressed, point);
            if (state.dragging) {
                const auto drop = PositionForDrop(tab, state.item, point);
                MarkDrop(tab, state, drop.marker);
                UpdateScroll(tab, state, point);
                SetCursor(LoadCursorW(nullptr, drop.index < 0 && !state.scrollDirection ? IDC_NO : IDC_ARROW));
            }
            return 0;
        }
        if (DrawDarkTabs()) {
            const auto hot = HitItem(tab, MousePoint(l));
            if (hot >= 0 && state.hotItem < 0) {
                TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, tab, 0};
                TrackMouseEvent(&tracking);
            }
            SetHotItem(tab, state, hot);
        }
        break;
    case WM_MOUSELEAVE:
        SetHotItem(tab, state, -1);
        break;
    case WM_LBUTTONUP:
        if (state.gesture == Gesture::LeftButton) {
            const int source = state.item;
            const POINT point = MousePoint(l);
            const bool dragging = state.dragging || DragStarted(tab, state.pressed, point);
            const int destination = dragging ? PositionForDrop(tab, source, point).index : -1;
            const bool click = !dragging && HitItem(tab, point) == source;
            FinishGesture(tab, state);
            if (destination >= 0 && destination != source) {
                SendMessageW(GetParent(tab), state.reorderMessage, GetDlgCtrlID(tab),
                             MAKELPARAM(source, destination));
            } else if (click) {
                // A plain click still follows the control's normal selection notifications.
                DefSubclassProc(tab, WM_LBUTTONDOWN, w | MK_LBUTTON, l);
                if (IsWindow(tab)) return DefSubclassProc(tab, message, w, l);
            }
            return 0;
        }
        break;
    case WM_MBUTTONUP:
        if (state.gesture == Gesture::MiddleButton) {
            const int item = state.item;
            const bool click = HitItem(tab, MousePoint(l)) == item;
            FinishGesture(tab, state);
            if (click) SendMessageW(GetParent(tab), state.closeMessage, GetDlgCtrlID(tab), item);
            return 0;
        }
        break;
    case WM_TIMER:
        if (w == scrollTimer && state.scrollDirection) {
            ScrollTabs(tab, state.scrollDirection);
            return 0;
        }
        break;
    case WM_PAINT: {
        if (DrawDarkTabs()) {
            PAINTSTRUCT paint{};
            if (const HDC dc = BeginPaint(tab, &paint)) PaintDarkTabs(tab, dc, state);
            EndPaint(tab, &paint);
            return 0;
        }
        const LRESULT result = DefSubclassProc(tab, message, w, l);
        if (!IsRectEmpty(&state.marker)) {
            HDC dc = w ? reinterpret_cast<HDC>(w) : GetDC(tab);
            if (dc) {
                FillColor(dc, state.marker, CurrentTheme().accent);
                if (!w) ReleaseDC(tab, dc);
            }
        }
        return result;
    }
    case WM_ERASEBKGND:
        if (DrawDarkTabs()) return 1;
        break;
    case WM_PRINTCLIENT:
        if (DrawDarkTabs()) {
            if (w) PaintDarkTabs(tab, reinterpret_cast<HDC>(w), state);
            return 0;
        }
        break;
    case WM_CAPTURECHANGED:
        ClearGesture(tab, state);
        break;
    case WM_CANCELMODE:
    case TCM_DELETEITEM:
    case TCM_DELETEALLITEMS:
    case TCM_INSERTITEMA:
    case TCM_INSERTITEMW:
        if (state.gesture != Gesture::None) FinishGesture(tab, state);
        SetHotItem(tab, state, -1);
        break;
    case WM_KEYDOWN:
        if (w == VK_ESCAPE && state.gesture != Gesture::None) {
            FinishGesture(tab, state);
            return 0;
        }
        break;
    case WM_NCDESTROY:
        ClearGesture(tab, state);
        RemoveWindowSubclass(tab, TabSubclass, id);
        delete &state;
        break;
    }
    return DefSubclassProc(tab, message, w, l);
}
}

bool AttachTabInput(HWND tab, UINT reorderMessage, UINT closeMessage) {
    auto* state = new (std::nothrow) TabInput{reorderMessage, closeMessage};
    if (!state) return false;
    if (SetWindowSubclass(tab, TabSubclass, subclassId, reinterpret_cast<DWORD_PTR>(state))) return true;
    delete state;
    return false;
}

int TabStripHeight(HWND tab, UINT dpi) {
    LONG bottom = 0;
    for (int i = 0, count = TabCtrl_GetItemCount(tab); i < count; ++i) {
        RECT item{};
        if (TabCtrl_GetItemRect(tab, i, &item)) bottom = std::max(bottom, item.bottom);
    }
    if (bottom > 0) return static_cast<int>(bottom);
    return MulDiv(27, dpi ? dpi : USER_DEFAULT_SCREEN_DPI, USER_DEFAULT_SCREEN_DPI);
}
