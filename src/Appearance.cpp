#include "Appearance.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <roapi.h>
#include <uxtheme.h>
#include <windows.ui.viewmanagement.h>
#include <windowsx.h>
#include <winstring.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cwchar>
#include <memory>
#include <new>
#include <string>
#include <tuple>
#include <utility>

namespace {
namespace View = ABI::Windows::UI::ViewManagement;
using ColorChangedHandler = ABI::Windows::Foundation::ITypedEventHandler<View::UISettings*, IInspectable*>;

struct Release {
    void operator()(IUnknown* object) const { object->Release(); }
};

template<typename T> using ComPtr = std::unique_ptr<T, Release>;

class RuntimeApartment {
public:
    RuntimeApartment() : result_(RoInitialize(RO_INIT_SINGLETHREADED)) {}
    ~RuntimeApartment() { if (SUCCEEDED(result_)) RoUninitialize(); }
    bool Available() const { return SUCCEEDED(result_) || result_ == RPC_E_CHANGED_MODE; }

private:
    HRESULT result_;
};

ComPtr<View::IUISettings3> OpenUiSettings() {
    constexpr wchar_t name[] = L"Windows.UI.ViewManagement.UISettings";
    HSTRING_HEADER header{};
    HSTRING className = nullptr;
    if (FAILED(WindowsCreateStringReference(name, ARRAYSIZE(name) - 1, &header, &className))) return {};
    IInspectable* raw = nullptr;
    if (FAILED(RoActivateInstance(className, &raw))) return {};
    const ComPtr<IInspectable> instance(raw);
    View::IUISettings3* settings = nullptr;
    instance->QueryInterface(IID_PPV_ARGS(&settings));
    return ComPtr<View::IUISettings3>(settings);
}

class ColorChanged final : public ColorChangedHandler {
public:
    explicit ColorChanged(HWND target) : target_(target) {}
    void Detach() { target_.store(nullptr); }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** object) override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (!IsEqualIID(id, IID_IUnknown) && !IsEqualIID(id, __uuidof(ColorChangedHandler)) &&
            !IsEqualIID(id, IID_IAgileObject)) return E_NOINTERFACE;
        *object = static_cast<ColorChangedHandler*>(this);
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG refs = --refs_;
        if (!refs) delete this;
        return refs;
    }

    HRESULT STDMETHODCALLTYPE Invoke(View::IUISettings*, IInspectable*) override {
        if (const auto target = target_.load()) PostMessageW(target, AppearanceChanged, 0, 0);
        return S_OK;
    }

private:
    std::atomic<ULONG> refs_{1};
    std::atomic<HWND> target_;
};

struct AppearanceWatch {
    RuntimeApartment runtime;
    ComPtr<View::IUISettings3> settings;
    ComPtr<ColorChanged> sink;
    EventRegistrationToken token{};
    bool subscribed = false;

    ~AppearanceWatch() {
        if (sink) sink->Detach();
        if (subscribed) settings->remove_ColorValuesChanged(token);
    }
};

std::unique_ptr<AppearanceWatch> watch;

ThemePalette palette{false, false, RGB(240, 240, 240), RGB(255, 255, 255), RGB(0, 0, 0),
    RGB(90, 90, 90), RGB(160, 160, 160), RGB(0, 120, 212), RGB(0, 89, 160), RGB(0, 120, 212),
    RGB(255, 255, 255)};

struct ThemeBrushes {
    HBRUSH background = nullptr;
    HBRUSH surface = nullptr;
    ~ThemeBrushes() {
        if (background) DeleteObject(background);
        if (surface) DeleteObject(surface);
    }
};
ThemeBrushes brushes;

double LinearChannel(double value) {
    value /= 255.0;
    return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
}

double Luminance(COLORREF color) {
    return 0.2126 * LinearChannel(GetRValue(color)) + 0.7152 * LinearChannel(GetGValue(color)) +
        0.0722 * LinearChannel(GetBValue(color));
}

double Contrast(COLORREF first, COLORREF second) {
    const auto a = Luminance(first), b = Luminance(second);
    return (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05);
}

COLORREF Mix(COLORREF first, COLORREF second, int percent) {
    const auto interpolate = [percent](int a, int b) {
        return (a * (100 - percent) + b * percent + 50) / 100;
    };
    return RGB(interpolate(GetRValue(first), GetRValue(second)),
        interpolate(GetGValue(first), GetGValue(second)), interpolate(GetBValue(first), GetBValue(second)));
}

COLORREF ReadableAccent(COLORREF accent, COLORREF surface, COLORREF text) {
    for (int percent = 0; percent < 100; percent += 5) {
        const auto candidate = Mix(accent, text, percent);
        if (Contrast(candidate, surface) >= 4.5) return candidate;
    }
    return text;
}

std::optional<COLORREF> ReadColor(View::IUISettings3* settings, View::UIColorType type) {
    ABI::Windows::UI::Color native{};
    if (!settings || FAILED(settings->GetColorValue(type, &native))) return {};
    return RGB(native.R, native.G, native.B);
}

bool WindowsDark(View::IUISettings3* settings) {
    if (const auto color = ReadColor(settings, View::UIColorType_Foreground)) return Luminance(*color) > 0.5;
    DWORD light = 1, size = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
    return light == 0;
}

COLORREF WindowsAccent(View::IUISettings3* settings) {
    if (const auto color = ReadColor(settings, View::UIColorType_Accent)) return *color;
    DWORD color = 0;
    BOOL opaque = FALSE;
    if (SUCCEEDED(DwmGetColorizationColor(&color, &opaque)))
        return RGB((color >> 16) & 0xFF, (color >> 8) & 0xFF, color & 0xFF);
    return GetSysColor(COLOR_HIGHLIGHT);
}

bool BuildAtLeast(DWORD build) {
    OSVERSIONINFOEXW version{};
    version.dwOSVersionInfoSize = sizeof(version);
    version.dwBuildNumber = build;
    const auto condition = VerSetConditionMask(0, VER_BUILDNUMBER, VER_GREATER_EQUAL);
    return VerifyVersionInfoW(&version, VER_BUILDNUMBER, condition) != FALSE;
}

enum class AppMode { Default, AllowDark, ForceDark, ForceLight };

struct OptionalDarkTheme {
    using PreferredMode = AppMode (WINAPI*)(AppMode);
    using AllowWindow = bool (WINAPI*)(HWND, bool);
    using FlushMenus = void (WINAPI*)();
    PreferredMode preferredMode = nullptr;
    AllowWindow allowWindow = nullptr;
    FlushMenus flushMenus = nullptr;

    OptionalDarkTheme() {
        // These entry points complement the documented DWM and color APIs on
        // compatible Windows builds. Leave controls on their native fallback
        // when they are unavailable or the system requests high contrast.
        if (!BuildAtLeast(18362)) return;
        const HMODULE module = GetModuleHandleW(L"uxtheme.dll");
        if (!module) return;
        preferredMode = reinterpret_cast<PreferredMode>(GetProcAddress(module, MAKEINTRESOURCEA(135)));
        allowWindow = reinterpret_cast<AllowWindow>(GetProcAddress(module, MAKEINTRESOURCEA(133)));
        flushMenus = reinterpret_cast<FlushMenus>(GetProcAddress(module, MAKEINTRESOURCEA(136)));
    }
};

const OptionalDarkTheme& OptionalTheme() {
    static const OptionalDarkTheme native;
    return native;
}

bool ClassIs(HWND window, PCWSTR expected) {
    wchar_t current[64]{};
    return GetClassNameW(window, current, ARRAYSIZE(current)) && !_wcsicmp(current, expected);
}

bool SurfaceClass(HWND window) {
    return ClassIs(window, WC_EDITW) || ClassIs(window, WC_LISTBOXW) ||
        ClassIs(window, WC_COMBOBOXW) || ClassIs(window, L"ComboLBox");
}

constexpr UINT_PTR darkControlSubclass = 240;
constexpr wchar_t selectedColumnProperty[] = L"DvouPanel.SelectedColumn";

bool DrawsDark() { return palette.dark && !palette.highContrast; }

bool IsShellFileList(HWND window) {
    for (HWND parent = GetParent(window); parent; parent = GetParent(parent)) {
        if (ClassIs(parent, L"SHELLDLL_DefView")) return true;
    }
    return false;
}

HFONT ControlFont(HWND control) {
    const auto font = reinterpret_cast<HFONT>(SendMessageW(control, WM_GETFONT, 0, 0));
    return font ? font : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
}

int Scale(HWND control, int value) {
    const auto dpi = GetDpiForWindow(control);
    return MulDiv(value, dpi ? dpi : 96, 96);
}

void FillColor(HDC dc, const RECT& rect, COLORREF color) {
    SetDCBrushColor(dc, color);
    FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}

void DrawHeader(HWND window, HDC dc) {
    RECT bounds{};
    GetClientRect(window, &bounds);
    FillColor(dc, bounds, palette.background);
    POINT cursor{};
    const bool mouse = GetCursorPos(&cursor) && ScreenToClient(window, &cursor);
    const auto font = SelectObject(dc, ControlFont(window));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, palette.text);
    for (int i = 0, count = Header_GetItemCount(window); i < count; ++i) {
        RECT item{};
        if (!Header_GetItemRect(window, i, &item) || item.right <= item.left) continue;
        if (mouse && PtInRect(&item, cursor)) FillColor(dc, item, Mix(palette.background, palette.text, 9));
        RECT divider{item.right - 1, item.top, item.right, item.bottom};
        FillColor(dc, divider, palette.border);
        wchar_t title[260]{};
        HDITEMW data{};
        data.mask = HDI_TEXT | HDI_FORMAT;
        data.pszText = title;
        data.cchTextMax = ARRAYSIZE(title);
        if (!Header_GetItem(window, i, &data)) continue;
        const auto margin = Scale(window, 7);
        RECT text{item.left + margin, item.top, item.right - margin, item.bottom};
        if (data.fmt & (HDF_SORTUP | HDF_SORTDOWN)) {
            const LONG width = Scale(window, 4), middle = (item.top + item.bottom) / 2;
            const LONG x = text.right - width, y = middle + ((data.fmt & HDF_SORTUP) ? width / 2 : -width / 2);
            const LONG point = y + ((data.fmt & HDF_SORTUP) ? -width : width);
            const POINT arrow[]{{x - width, y}, {x + width, y}, {x, point}};
            const auto pen = SelectObject(dc, GetStockObject(NULL_PEN));
            const auto brush = SelectObject(dc, GetStockObject(DC_BRUSH));
            SetDCBrushColor(dc, palette.muted);
            Polygon(dc, arrow, ARRAYSIZE(arrow));
            SelectObject(dc, brush);
            SelectObject(dc, pen);
            text.right = x - width - margin;
        }
        if (text.right > text.left) {
            const UINT alignment = data.fmt & HDF_CENTER ? DT_CENTER :
                data.fmt & HDF_RIGHT ? DT_RIGHT : DT_LEFT;
            DrawTextW(dc, title, -1, &text, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX | alignment);
        }
    }
    FillColor(dc, {bounds.left, bounds.bottom - 1, bounds.right, bounds.bottom}, palette.border);
    SelectObject(dc, font);
}

void DrawGroupBox(HWND window, HDC dc) {
    RECT frame{};
    GetClientRect(window, &frame);
    std::wstring title(static_cast<size_t>(GetWindowTextLengthW(window)) + 1, L'\0');
    title.resize(GetWindowTextW(window, title.data(), static_cast<int>(title.size())));
    const auto font = SelectObject(dc, ControlFont(window));
    const int fontHeight = [&] {
        TEXTMETRICW metrics{};
        return GetTextMetricsW(dc, &metrics) ? metrics.tmHeight : Scale(window, 14);
    }();
    frame.top += fontHeight / 2;
    SetDCBrushColor(dc, palette.border);
    FrameRect(dc, &frame, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    if (!title.empty()) {
        RECT label{Scale(window, 9), 0, frame.right, fontHeight};
        DrawTextW(dc, title.c_str(), static_cast<int>(title.size()), &label, DT_CALCRECT | DT_SINGLELINE);
        RECT erase{label.left - Scale(window, 2), 0, label.right + Scale(window, 2), fontHeight};
        FillColor(dc, erase, palette.background);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, IsWindowEnabled(window) ? palette.text : palette.muted);
        DrawTextW(dc, title.c_str(), static_cast<int>(title.size()), &label, DT_SINGLELINE);
    }
    SelectObject(dc, font);
}

LRESULT CALLBACK PaintedControl(HWND window, UINT message, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
    const auto draw = data ? DrawGroupBox : DrawHeader;
    if (DrawsDark()) {
        if (message == WM_PAINT) {
            PAINTSTRUCT paint{};
            if (const auto dc = BeginPaint(window, &paint)) draw(window, dc);
            EndPaint(window, &paint);
            return 0;
        }
        if (message == WM_PRINTCLIENT && w) {
            draw(window, reinterpret_cast<HDC>(w));
            return 0;
        }
        if (message == WM_ERASEBKGND) return TRUE;
    }
    if (message == WM_NCDESTROY) RemoveWindowSubclass(window, PaintedControl, id);
    return DefSubclassProc(window, message, w, l);
}

void ThemeListHeader(HWND list) {
    const HWND header = ListView_GetHeader(list);
    if (!header) return;
    DWORD_PTR unused = 0;
    const bool painted = GetWindowSubclass(header, PaintedControl, darkControlSubclass, &unused) != FALSE;
    if (DrawsDark() && !painted) {
        if (OptionalTheme().allowWindow) OptionalTheme().allowWindow(header, true);
        SetWindowTheme(header, L"DarkMode_ItemsView", nullptr);
        SetWindowSubclass(header, PaintedControl, darkControlSubclass, 0);
    } else if (!DrawsDark() && painted) {
        RemoveWindowSubclass(header, PaintedControl, darkControlSubclass);
        if (OptionalTheme().allowWindow) OptionalTheme().allowWindow(header, false);
        SetWindowTheme(header, nullptr, nullptr);
    }
}

void UpdateFileListHover(HWND list, UINT message, WPARAM buttons, LPARAM position) {
    if (message == WM_MOUSEMOVE && (buttons & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON))) return;
    int item = -1;
    if (message == WM_MOUSEMOVE) {
        LVHITTESTINFO hit{};
        hit.pt = {GET_X_LPARAM(position), GET_Y_LPARAM(position)};
        item = ListView_SubItemHitTest(list, &hit);
    }
    if (item == ListView_GetHotItem(list)) return;
    ListView_SetHotItem(list, item);
    if (item >= 0) {
        TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, list, 0};
        TrackMouseEvent(&tracking);
    }
}

LRESULT CALLBACK ListControl(HWND window, UINT message, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR shellList) {
    if (shellList && DrawsDark() && (message == WM_MOUSEMOVE || message == WM_MOUSELEAVE)) {
        const auto result = DefSubclassProc(window, message, w, l);
        // Use the native hot-item paint state without changing which clicks open files.
        UpdateFileListHover(window, message, w, l);
        return result;
    }
    // The Shell can cache a themed sort background again when changing groups or columns.
    // Check the native value before paint as well as messages sent by the Shell.
    if (shellList && DrawsDark() && (message == WM_PAINT || message == WM_PRINTCLIENT)) {
        ThemeListHeader(window);
        const auto column = SendMessageW(window, LVM_GETSELECTEDCOLUMN, 0, 0);
        if (static_cast<int>(column) >= 0) SendMessageW(window, LVM_SETSELECTEDCOLUMN, column, 0);
    }
    if (message == LVM_SETSELECTEDCOLUMN && DrawsDark()) {
        if (static_cast<int>(w) >= 0)
            SetPropW(window, selectedColumnProperty, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(w) + 1));
        else RemovePropW(window, selectedColumnProperty);
        // The native sorted-column stripe remains a light color under some themes.
        return DefSubclassProc(window, message, static_cast<WPARAM>(-1), l);
    }
    if (message == WM_NCDESTROY) {
        RemovePropW(window, selectedColumnProperty);
        RemoveWindowSubclass(window, ListControl, id);
    }
    return DefSubclassProc(window, message, w, l);
}

void ConfigureList(HWND window, bool dark, bool shellList) {
    DWORD_PTR unused = 0;
    const bool attached = GetWindowSubclass(window, ListControl, darkControlSubclass, &unused) != FALSE;
    if (dark) {
        if (!attached) SetWindowSubclass(window, ListControl, darkControlSubclass, shellList);
        const auto column = SendMessageW(window, LVM_GETSELECTEDCOLUMN, 0, 0);
        if (static_cast<int>(column) >= 0) SendMessageW(window, LVM_SETSELECTEDCOLUMN, column, 0);
    }
    if (!dark && attached) {
        RemoveWindowSubclass(window, ListControl, darkControlSubclass);
        const auto previous = reinterpret_cast<INT_PTR>(RemovePropW(window, selectedColumnProperty));
        if (previous) SendMessageW(window, LVM_SETSELECTEDCOLUMN, static_cast<WPARAM>(previous - 1), 0);
    }
}

BOOL CALLBACK ThemeChild(HWND window, LPARAM) {
    wchar_t name[64]{};
    if (!GetClassNameW(window, name, ARRAYSIZE(name))) return TRUE;
    const auto equal = [name](PCWSTR expected) { return !_wcsicmp(name, expected); };
    const bool dark = palette.dark && !palette.highContrast;
    if (OptionalTheme().allowWindow) OptionalTheme().allowWindow(window, dark);
    if (equal(WC_LISTVIEWW)) {
        const bool shellList = IsShellFileList(window);
        if (shellList) {
            SetWindowTheme(window, dark ? L"DarkMode_ItemsView" :
                           palette.highContrast ? nullptr : L"Explorer", nullptr);
            ListView_SetExtendedListViewStyleEx(window, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES, LVS_EX_FULLROWSELECT);
        } else SetWindowTheme(window, dark ? L"DarkMode_Explorer" : nullptr, nullptr);
        ConfigureList(window, dark, shellList);
        ListView_SetBkColor(window, palette.surface);
        ListView_SetTextBkColor(window, CLR_NONE);
        ListView_SetTextColor(window, palette.text);
        if (shellList) ThemeListHeader(window);
    } else if (equal(WC_TREEVIEWW)) {
        SetWindowTheme(window, dark ? L"DarkMode_Explorer" : nullptr, nullptr);
        TreeView_SetBkColor(window, palette.surface);
        TreeView_SetTextColor(window, palette.text);
    } else if (equal(WC_COMBOBOXW) || equal(WC_COMBOBOXEXW)) {
        SetWindowTheme(window, dark ? L"DarkMode_CFD" : nullptr, nullptr);
    } else if (equal(WC_HEADERW) && ClassIs(GetParent(window), WC_LISTVIEWW) && IsShellFileList(GetParent(window))) {
        ThemeListHeader(GetParent(window));
    } else if (equal(WC_HEADERW) || (equal(WC_BUTTONW) &&
               (GetWindowLongPtrW(window, GWL_STYLE) & BS_TYPEMASK) == BS_GROUPBOX)) {
        SetWindowTheme(window, dark ? L"DarkMode_Explorer" : nullptr, nullptr);
        if (dark) SetWindowSubclass(window, PaintedControl, darkControlSubclass, equal(WC_BUTTONW));
        else RemoveWindowSubclass(window, PaintedControl, darkControlSubclass);
    } else if (equal(WC_BUTTONW) || equal(WC_EDITW) || equal(WC_TABCONTROLW) ||
               equal(TOOLTIPS_CLASSW) || equal(L"SHELLDLL_DefView")) {
        SetWindowTheme(window, dark ? L"DarkMode_Explorer" : nullptr, nullptr);
    }
    return TRUE;
}

auto PaletteValues(const ThemePalette& p) {
    return std::tie(p.dark, p.highContrast, p.background, p.surface, p.text, p.muted, p.border,
                    p.accent, p.accentText, p.selection, p.onSelection);
}
}

ThemePalette ResolveTheme(const ThemePreferences& preferences) {
    HIGHCONTRASTW contrast{};
    contrast.cbSize = sizeof(contrast);
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
        (contrast.dwFlags & HCF_HIGHCONTRASTON)) {
        const COLORREF background = GetSysColor(COLOR_BTNFACE), surface = GetSysColor(COLOR_WINDOW);
        const COLORREF text = GetSysColor(COLOR_WINDOWTEXT), accent = GetSysColor(COLOR_HIGHLIGHT);
        return {Luminance(surface) < Luminance(text), true, background, surface, text,
                GetSysColor(COLOR_GRAYTEXT), GetSysColor(COLOR_WINDOWFRAME), accent,
                ReadableAccent(accent, surface, text), accent, GetSysColor(COLOR_HIGHLIGHTTEXT)};
    }

    RuntimeApartment runtime;
    auto temporary = runtime.Available() && !watch ? OpenUiSettings() : ComPtr<View::IUISettings3>{};
    auto* settings = watch ? watch->settings.get() : temporary.get();
    const bool dark = preferences.mode == ThemeMode::Dark ||
        (preferences.mode == ThemeMode::System && WindowsDark(settings));
    const COLORREF accent = preferences.accent ? *preferences.accent : WindowsAccent(settings);
    const COLORREF background = dark ? RGB(32, 32, 32) : GetSysColor(COLOR_BTNFACE);
    const COLORREF surface = dark ? RGB(25, 25, 25) : GetSysColor(COLOR_WINDOW);
    const COLORREF text = dark ? RGB(245, 245, 245) : GetSysColor(COLOR_WINDOWTEXT);
    const COLORREF muted = dark ? RGB(176, 176, 176) : RGB(94, 94, 94);
    const COLORREF border = dark ? RGB(87, 87, 87) : GetSysColor(COLOR_3DSHADOW);
    const COLORREF onSelection = Contrast(accent, RGB(0, 0, 0)) > Contrast(accent, RGB(255, 255, 255))
        ? RGB(0, 0, 0) : RGB(255, 255, 255);
    return {dark, false, background, surface, text, muted, border, accent,
            ReadableAccent(accent, surface, text), accent, onSelection};
}

const ThemePalette& CurrentTheme() { return palette; }

bool SetCurrentTheme(const ThemePalette& appearance) {
    if (brushes.background && brushes.surface && PaletteValues(palette) == PaletteValues(appearance))
        return false;
    const bool changeNativeMode = !brushes.background || palette.dark != appearance.dark ||
        palette.highContrast != appearance.highContrast;
    palette = appearance;
    if (const auto brush = CreateSolidBrush(palette.background)) {
        if (brushes.background) DeleteObject(brushes.background);
        brushes.background = brush;
    }
    if (const auto brush = CreateSolidBrush(palette.surface)) {
        if (brushes.surface) DeleteObject(brushes.surface);
        brushes.surface = brush;
    }
    if (changeNativeMode) {
        const auto& native = OptionalTheme();
        if (native.preferredMode) native.preferredMode(palette.highContrast ? AppMode::Default :
            palette.dark ? AppMode::ForceDark : AppMode::ForceLight);
        if (native.flushMenus) native.flushMenus();
    }
    return true;
}

void WatchSystemAppearance(HWND main) {
    StopWatchingSystemAppearance();
    auto subscription = std::make_unique<AppearanceWatch>();
    if (!subscription->runtime.Available()) return;
    subscription->settings = OpenUiSettings();
    if (!subscription->settings) return;
    subscription->sink.reset(new (std::nothrow) ColorChanged(main));
    if (subscription->sink) {
        subscription->subscribed = SUCCEEDED(subscription->settings->add_ColorValuesChanged(
            subscription->sink.get(), &subscription->token));
    }
    watch = std::move(subscription);
}

void StopWatchingSystemAppearance() { watch.reset(); }

bool IsAppearanceChange(UINT message, LPARAM) {
    return message == WM_THEMECHANGED || message == WM_SETTINGCHANGE || message == WM_SYSCOLORCHANGE ||
        message == WM_DWMCOLORIZATIONCOLORCHANGED || message == AppearanceChanged;
}

void ThemeWindow(HWND window) {
    if (!window) return;
    const BOOL dark = palette.dark && !palette.highContrast;
    if (OptionalTheme().allowWindow) OptionalTheme().allowWindow(window, dark != FALSE);
    constexpr DWORD immersiveDarkMode = 20;
    if (FAILED(DwmSetWindowAttribute(window, immersiveDarkMode, &dark, sizeof(dark)))) {
        constexpr DWORD olderImmersiveDarkMode = 19;
        DwmSetWindowAttribute(window, olderImmersiveDarkMode, &dark, sizeof(dark));
    }
    constexpr DWORD captionColor = 35, captionTextColor = 36;
    constexpr COLORREF system = 0xFFFFFFFF;
    const COLORREF caption = dark ? palette.background : system;
    const COLORREF text = dark ? palette.text : system;
    DwmSetWindowAttribute(window, captionColor, &caption, sizeof(caption));
    DwmSetWindowAttribute(window, captionTextColor, &text, sizeof(text));
}

void ThemeControls(HWND parent) {
    if (!parent) return;
    EnumChildWindows(parent, ThemeChild, 0);
    RedrawWindow(parent, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
}

HBRUSH ThemeBackgroundBrush() {
    return brushes.background ? brushes.background : GetSysColorBrush(COLOR_BTNFACE);
}

HBRUSH ThemeColorControl(HDC dc, HWND control, UINT message, std::optional<COLORREF> textOverride) {
    const bool surface = message == WM_CTLCOLOREDIT || message == WM_CTLCOLORLISTBOX ||
        (message == WM_CTLCOLORSTATIC && SurfaceClass(control));
    if (dc) {
        SetTextColor(dc, !IsWindowEnabled(control) ? palette.muted : textOverride.value_or(palette.text));
        SetBkColor(dc, surface ? palette.surface : palette.background);
        SetBkMode(dc, surface ? OPAQUE : TRANSPARENT);
    }
    return surface ? (brushes.surface ? brushes.surface : GetSysColorBrush(COLOR_WINDOW))
                   : ThemeBackgroundBrush();
}

void DrawPaneButton(const DRAWITEMSTRUCT& draw, UINT dpi, PaneButtonGlyph glyph) {
    const auto dc = draw.hDC;
    const auto state = SaveDC(dc);
    if (!state) return;
    const auto px = [dpi](int value) { return MulDiv(value, dpi, USER_DEFAULT_SCREEN_DPI); };
    const bool disabled = (draw.itemState & ODS_DISABLED) != 0;
    const bool pressed = (draw.itemState & ODS_SELECTED) != 0;
    const auto ink = disabled ? palette.muted : pressed ? palette.onSelection : palette.text;
    const auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
    SetDCBrushColor(dc, pressed ? palette.selection : palette.surface);
    FillRect(dc, &draw.rcItem, brush);
    SetDCBrushColor(dc, palette.border);
    FrameRect(dc, &draw.rcItem, brush);

    if (glyph == PaneButtonGlyph::Caption) {
        wchar_t label[16]{};
        GetWindowTextW(draw.hwndItem, label, ARRAYSIZE(label));
        const auto font = reinterpret_cast<HFONT>(SendMessageW(draw.hwndItem, WM_GETFONT, 0, 0));
        SelectObject(dc, font ? font : GetStockObject(DEFAULT_GUI_FONT));
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, ink);
        RECT area = draw.rcItem;
        DrawTextW(dc, label, -1, &area, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    } else if (draw.rcItem.right - draw.rcItem.left >= px(10)) {
        const int x = (draw.rcItem.left + draw.rcItem.right) / 2;
        const int y = (draw.rcItem.top + draw.rcItem.bottom) / 2;
        const POINT triangle[] = {{x - px(4), y - px(2)}, {x + px(4), y - px(2)}, {x, y + px(3)}};
        SetDCBrushColor(dc, ink);
        SelectObject(dc, brush);
        SelectObject(dc, GetStockObject(NULL_PEN));
        Polygon(dc, triangle, ARRAYSIZE(triangle));
    }
    if ((draw.itemState & (ODS_FOCUS | ODS_NOFOCUSRECT)) == ODS_FOCUS) {
        RECT focus = draw.rcItem;
        InflateRect(&focus, -px(2), -px(2));
        DrawFocusRect(dc, &focus);
    }
    RestoreDC(dc, state);
}
