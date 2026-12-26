#include "SvgGallery.h"
#include "DialogAppearance.h"
#include "DialogDpi.h"
#include "Localize.h"

#include <commctrl.h>
#include <d2d1_3.h>
#include <d3d11.h>
#include <dxgi.h>
#include <shlwapi.h>
#include <wrl/client.h>
#include <xmllite.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace {
using Microsoft::WRL::ComPtr;

constexpr UINT bitmapSize = 112;
constexpr DWORD maxFileBytes = 4 * 1024 * 1024;
constexpr size_t maxItems = 512;
constexpr UINT_PTR refreshTimer = 1;
constexpr int listId = 581, goToId = 582, subfoldersId = 583, backgroundId = 584;
constexpr PCWSTR backgroundLabels[]{L"White", L"Dark background", L"Checkerboard"};

using Pixels = std::vector<std::uint32_t>;

class SvgRenderer {
public:
    bool Initialize() {
        ComPtr<ID3D11Device> graphics;
        constexpr UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, nullptr, 0,
                                    D3D11_SDK_VERSION, graphics.GetAddressOf(), nullptr, nullptr)) &&
            FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, nullptr, 0,
                                    D3D11_SDK_VERSION, graphics.GetAddressOf(), nullptr, nullptr))) return false;
        ComPtr<IDXGIDevice> adapter;
        if (FAILED(graphics.As(&adapter))) return false;
        ComPtr<ID2D1Factory1> factory;
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), nullptr,
                                    reinterpret_cast<void**>(factory.GetAddressOf())))) return false;
        ComPtr<ID2D1Device> device;
        if (FAILED(factory->CreateDevice(adapter.Get(), device.GetAddressOf()))) return false;
        ComPtr<ID2D1DeviceContext> context;
        if (FAILED(device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, context.GetAddressOf())) ||
            FAILED(context.As(&context_))) return false;

        const auto format = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
        const auto size = D2D1::SizeU(bitmapSize, bitmapSize);
        auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, format, 96, 96);
        if (FAILED(context_->CreateBitmap(size, nullptr, 0, &props, target_.GetAddressOf()))) return false;
        props.bitmapOptions = D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
        if (FAILED(context_->CreateBitmap(size, nullptr, 0, &props, readback_.GetAddressOf()))) return false;
        context_->SetTarget(target_.Get());
        return true;
    }

    Pixels Render(const std::wstring& path) const {
        ComPtr<IStream> stream;
        if (FAILED(SHCreateStreamOnFileEx(path.c_str(), STGM_READ | STGM_SHARE_DENY_WRITE, 0, FALSE,
                                         nullptr, stream.GetAddressOf()))) return {};
        STATSTG stat{};
        if (FAILED(stream->Stat(&stat, STATFLAG_NONAME)) || stat.cbSize.QuadPart > maxFileBytes ||
            !ReadSafeXml(stream.Get())) return {};

        const float side = bitmapSize - 2 * padding;
        ComPtr<ID2D1SvgDocument> document;
        if (FAILED(context_->CreateSvgDocument(stream.Get(), D2D1::SizeF(side, side), document.GetAddressOf())) ||
            !FitToPreview(document.Get())) return {};

        const auto viewport = document->GetViewportSize();
        const float scale = side / std::max(viewport.width, viewport.height);
        const float left = (bitmapSize - viewport.width * scale) / 2;
        const float top = (bitmapSize - viewport.height * scale) / 2;
        context_->BeginDraw();
        context_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
        context_->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale) * D2D1::Matrix3x2F::Translation(left, top));
        context_->DrawSvgDocument(document.Get());
        if (FAILED(context_->EndDraw()) || FAILED(readback_->CopyFromBitmap(nullptr, target_.Get(), nullptr)))
            return {};

        Pixels pixels(bitmapSize * bitmapSize);
        D2D1_MAPPED_RECT mapped{};
        if (FAILED(readback_->Map(D2D1_MAP_OPTIONS_READ, &mapped))) return {};
        for (UINT y = 0; y < bitmapSize; ++y)
            std::memcpy(pixels.data() + y * bitmapSize, mapped.bits + y * mapped.pitch,
                        bitmapSize * sizeof(pixels[0]));
        readback_->Unmap();

        const auto hasArtwork = std::any_of(pixels.begin(), pixels.end(), [](auto pixel) { return pixel >> 24; });
        if (!hasArtwork) return {};
        return pixels;
    }

private:
    static constexpr float padding = 6.0f;
    ComPtr<ID2D1DeviceContext5> context_;
    ComPtr<ID2D1Bitmap1> target_, readback_;

    static bool ReadSafeXml(IStream* stream) {
        ComPtr<IXmlReader> reader;
        if (FAILED(CreateXmlReader(__uuidof(IXmlReader), reinterpret_cast<void**>(reader.GetAddressOf()), nullptr)) ||
            FAILED(reader->SetProperty(XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit)) ||
            FAILED(reader->SetInput(stream))) return false;
        XmlNodeType node{};
        HRESULT result;
        do { result = reader->Read(&node); } while (result == S_OK);
        return result == S_FALSE && SUCCEEDED(stream->Seek({}, STREAM_SEEK_SET, nullptr));
    }

    static bool FitToPreview(ID2D1SvgDocument* document) {
        ComPtr<ID2D1SvgElement> root;
        document->GetRoot(root.GetAddressOf());
        if (!root || root->GetTagNameLength() != 3) return false;
        wchar_t name[4]{};
        if (FAILED(root->GetTagName(name, ARRAYSIZE(name))) || wcscmp(name, L"svg") != 0) return false;

        D2D1_SVG_VIEWBOX viewBox{};
        if (FAILED(root->GetAttributeValue(L"viewBox", D2D1_SVG_ATTRIBUTE_POD_TYPE_VIEWBOX, &viewBox,
                                           sizeof(viewBox))) || viewBox.width <= 0 || viewBox.height <= 0) {
            viewBox = {0, 0, 300.0f, 150.0f};
            D2D1_SVG_LENGTH dimension{};
            if (SUCCEEDED(root->GetAttributeValue(L"width", &dimension)) &&
                dimension.units == D2D1_SVG_LENGTH_UNITS_NUMBER && dimension.value > 0) viewBox.width = dimension.value;
            if (SUCCEEDED(root->GetAttributeValue(L"height", &dimension)) &&
                dimension.units == D2D1_SVG_LENGTH_UNITS_NUMBER && dimension.value > 0) viewBox.height = dimension.value;
            if (FAILED(root->SetAttributeValue(L"viewBox", D2D1_SVG_ATTRIBUTE_POD_TYPE_VIEWBOX, &viewBox,
                                               sizeof(viewBox)))) return false;
        }
        if (!std::isfinite(viewBox.width) || !std::isfinite(viewBox.height)) return false;
        // An absolute SVG canvas can be larger than the bitmap. Use its viewBox to fit the complete artwork.
        root->RemoveAttribute(L"width");
        root->RemoveAttribute(L"height");
        const float longest = std::max(viewBox.width, viewBox.height);
        const auto fitted = D2D1::SizeF(100.0f * (viewBox.width / longest), 100.0f * (viewBox.height / longest));
        return fitted.width > 0 && fitted.height > 0 && SUCCEEDED(document->SetViewportSize(fitted));
    }

};

struct Preview {
    std::wstring name, path;
    Pixels pixels;
};

struct Run {
    std::atomic<bool> stop{false};
    std::mutex mutex;
    std::vector<Preview> ready;
    bool done = false, limited = false, failed = false;
};

std::wstring Combine(const std::wstring& folder, const wchar_t* name) {
    return folder.back() == L'\\' ? folder + name : folder + L'\\' + name;
}

void Collect(const Run& run, const std::wstring& folder, bool subfolders, std::vector<Preview>& files) {
    WIN32_FIND_DATAW entry{};
    const auto find = FindFirstFileExW(Combine(folder, subfolders ? L"*" : L"*.svg").c_str(), FindExInfoBasic,
                                      &entry, FindExSearchNameMatch, nullptr, 0);
    if (find == INVALID_HANDLE_VALUE) return;
    const auto close = std::unique_ptr<void, decltype(&FindClose)>(find, FindClose);
    do {
        if (run.stop.load() || files.size() > maxItems) return;
        if (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (subfolders && !(entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
                wcscmp(entry.cFileName, L".") && wcscmp(entry.cFileName, L".."))
                Collect(run, Combine(folder, entry.cFileName), subfolders, files);
        } else {
            const auto* ext = PathFindExtensionW(entry.cFileName);
            if (_wcsicmp(ext, L".svg") == 0)
                files.push_back({entry.cFileName, Combine(folder, entry.cFileName), {}});
        }
    } while (FindNextFileW(find, &entry));
}

void Generate(std::shared_ptr<Run> run, std::wstring folder, bool subfolders) noexcept {
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    try {
        std::vector<Preview> files;
        Collect(*run, folder, subfolders, files);
        std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) {
            const auto comparison = StrCmpLogicalW(a.name.c_str(), b.name.c_str());
            return comparison == 0 ? a.path < b.path : comparison < 0;
        });
        const bool limited = files.size() > maxItems;
        if (limited) files.resize(maxItems);
        SvgRenderer renderer;
        const bool canRender = files.empty() || (SUCCEEDED(initialized) && renderer.Initialize());
        for (auto& file : files) {
            if (run->stop.load()) break;
            if (canRender) file.pixels = renderer.Render(file.path);
            const std::lock_guard lock(run->mutex);
            run->ready.push_back(std::move(file));
        }
        const std::lock_guard lock(run->mutex);
        run->limited = limited;
        run->failed = !canRender;
        run->done = true;
    } catch (const std::exception&) {
        const std::lock_guard lock(run->mutex);
        run->failed = true;
        run->done = true;
    }
    if (SUCCEEDED(initialized)) CoUninitialize();
}

int AddThumbnail(HIMAGELIST images, int size, const Pixels& pixels, SvgBackground background) {
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = size;
    info.bmiHeader.biHeight = -size;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    const HBITMAP image = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!image) return -1;
    auto* out = static_cast<std::uint32_t*>(bits);
    for (int y = 0; y < size; ++y) {
        const auto sourceY = y * bitmapSize / size;
        for (int x = 0; x < size; ++x) {
            const auto sourceX = x * bitmapSize / size;
            const auto pixel = pixels[sourceY * bitmapSize + sourceX];
            auto gray = background == SvgBackground::Dark ? 32U : 255U;
            if (background == SvgBackground::Checkerboard)
                gray = ((sourceX / 8 + sourceY / 8) % 2 == 0) ? 213U : 230U;
            // Direct2D stores premultiplied BGRA, so add only the visible share of the canvas.
            const auto add = (gray * (255 - (pixel >> 24)) + 127) / 255;
            *out++ = 0xFF000000U | ((pixel & 0x00FFFFFFU) + add * 0x010101U);
        }
    }
    const int index = ImageList_Add(images, image, nullptr);
    DeleteObject(image);
    return index;
}

struct alignas(DWORD) DialogTemplate {
    DLGTEMPLATE header{};
    WORD noMenu = 0, defaultClass = 0, emptyTitle = 0;
};

class Gallery;
std::shared_ptr<Gallery> openGallery;

class Gallery {
public:
    Gallery(HWND owner, SvgGalleryGoTo goTo, SvgBackground background, SvgGalleryBackgroundChanged backgroundChanged)
        : owner_(owner), goTo_(goTo), background_(background), backgroundChanged_(backgroundChanged) {}
    ~Gallery() { DeleteObject(font_); }

    bool Open() {
        DialogTemplate layout;
        layout.header.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_MAXIMIZEBOX;
        layout.header.cx = 360;
        layout.header.cy = 240;
        return CreateDialogIndirectParamW(GetModuleHandleW(nullptr), &layout.header, owner_, Procedure,
                                          reinterpret_cast<LPARAM>(this)) && dialog_;
    }

    void Present(const std::wstring& folder) {
        if (folder_ != folder) {
            folder_ = folder;
            SetWindowTextW(path_, folder_.c_str());
        }
        Start();
        ShowWindow(dialog_, IsIconic(dialog_) ? SW_RESTORE : SW_SHOW);
        SetForegroundWindow(dialog_);
        SetFocus(list_);
    }

    void Close() { if (dialog_) DestroyWindow(dialog_); }

    bool Translate(MSG& message) {
        if (!dialog_ || (message.hwnd != dialog_ && !IsChild(dialog_, message.hwnd))) return false;
        if (message.message == WM_KEYDOWN && message.wParam == VK_F5) {
            Start();
            return true;
        }
        return IsDialogMessageW(dialog_, &message);
    }

private:
    HWND owner_, dialog_ = nullptr, list_ = nullptr, path_ = nullptr, recursive_ = nullptr;
    HWND backgroundLabel_ = nullptr, backgroundCombo_ = nullptr;
    HWND status_ = nullptr, go_ = nullptr, close_ = nullptr;
    SvgGalleryGoTo goTo_;
    SvgBackground background_;
    SvgGalleryBackgroundChanged backgroundChanged_;
    UINT dpi_ = 96;
    HFONT font_ = nullptr;
    HIMAGELIST images_ = nullptr; // The list-view control owns the attached image list.
    int imageSize_ = 0;
    std::wstring folder_;
    std::shared_ptr<Run> run_;
    std::vector<Preview> previews_;
    bool incomplete_ = false;

    static INT_PTR CALLBACK Procedure(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam) {
        const auto lifetime = openGallery;
        auto* self = reinterpret_cast<Gallery*>(GetWindowLongPtrW(dialog, DWLP_USER));
        if (message == WM_INITDIALOG) {
            self = reinterpret_cast<Gallery*>(lParam);
            SetWindowLongPtrW(dialog, DWLP_USER, reinterpret_cast<LONG_PTR>(self));
            if (!self->Init(dialog)) self->Close();
            return FALSE;
        }
        if (self && message == WM_NCDESTROY) {
            self->ResetRun();
            self->dialog_ = nullptr;
            self->images_ = nullptr;
            SetWindowLongPtrW(dialog, DWLP_USER, 0);
            if (lifetime.get() == self) openGallery.reset();
            return FALSE;
        }
        return self ? self->Handle(message, wParam, lParam) : FALSE;
    }

    int Px(int units) const { return MulDiv(units, dpi_, 96); }

    HWND Control(PCWSTR cls, PCWSTR title, DWORD style, int id = 0, DWORD ex = 0) const {
        return CreateWindowExW(ex, cls, title, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, dialog_,
                               reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    }

    bool Init(HWND dialog) {
        dialog_ = dialog;
        SetDialogDpiChangeBehavior(dialog, DDC_DISABLE_ALL, DDC_DISABLE_ALL);
        DialogDpi::CenterOnOwner(dialog, owner_, 890, 590);
        if (const UINT current = GetDpiForWindow(dialog)) dpi_ = current;
        SetWindowTextW(dialog, L10n(L"SVG thumbnails"));
        path_ = Control(WC_STATICW, L"", SS_NOPREFIX | SS_PATHELLIPSIS | SS_CENTERIMAGE);
        backgroundLabel_ = Control(WC_STATICW, L10n(L"Background"), SS_NOPREFIX | SS_CENTERIMAGE);
        backgroundCombo_ = Control(WC_COMBOBOXW, L"", WS_TABSTOP | CBS_DROPDOWNLIST, backgroundId);
        recursive_ = Control(WC_BUTTONW, L10n(L"Include subfolders"), WS_TABSTOP | BS_AUTOCHECKBOX, subfoldersId);
        list_ = Control(WC_LISTVIEWW, L"", WS_TABSTOP | LVS_ICON | LVS_SINGLESEL | LVS_SHOWSELALWAYS |
                        LVS_AUTOARRANGE | LVS_NOLABELWRAP, listId, WS_EX_CLIENTEDGE);
        status_ = Control(WC_STATICW, L"", SS_NOPREFIX | SS_ENDELLIPSIS | SS_CENTERIMAGE);
        go_ = Control(WC_BUTTONW, L10n(L"Go to file"), WS_TABSTOP | BS_PUSHBUTTON, goToId);
        close_ = Control(WC_BUTTONW, L10n(L"Close"), WS_TABSTOP | BS_PUSHBUTTON, IDCANCEL);
        if (!path_ || !backgroundLabel_ || !backgroundCombo_ || !recursive_ || !list_ || !status_ || !go_ || !close_)
            return false;
        for (const auto label : backgroundLabels)
            SendMessageW(backgroundCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L10n(label)));
        SendMessageW(backgroundCombo_, CB_SETCURSEL, static_cast<WPARAM>(background_), 0);
        ListView_SetExtendedListViewStyle(list_, LVS_EX_DOUBLEBUFFER | LVS_EX_INFOTIP | LVS_EX_LABELTIP);
        SetFont();
        ResizeImages();
        EnableWindow(go_, FALSE);
        if (!goTo_) ShowWindow(go_, SW_HIDE);
        DialogAppearance::Apply(dialog);
        Layout();
        return true;
    }

    void SetFont() {
        const auto font = DialogDpi::PointFont(dpi_, 9, L"Segoe UI");
        if (!font) return;
        for (const auto control : {list_, path_, backgroundLabel_, backgroundCombo_, recursive_, status_, go_, close_})
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        DeleteObject(font_);
        font_ = font;
    }

    void Layout() const {
        RECT client{};
        GetClientRect(dialog_, &client);
        const int edge = Px(10), line = Px(27), gap = Px(6), button = Px(112);
        const int usable = client.right - edge * 2;
        const int footer = client.bottom - edge - line;
        const int controls = edge + line, listTop = controls + line + gap;
        const int label = Px(85), subfolders = Px(165);
        MoveWindow(path_, edge, edge, std::max(0, usable), line, TRUE);
        MoveWindow(backgroundLabel_, edge, controls, label, line, TRUE);
        MoveWindow(backgroundCombo_, edge + label, controls + Px(2), Px(125), line * 5, TRUE);
        MoveWindow(recursive_, client.right - edge - subfolders, controls, subfolders, line, TRUE);
        MoveWindow(list_, edge, listTop, std::max(0, usable), std::max(0, footer - listTop - gap), TRUE);
        MoveWindow(close_, client.right - edge - button, footer, button, line, TRUE);
        MoveWindow(go_, client.right - edge - button * 2 - gap, footer, button, line, TRUE);
        MoveWindow(status_, edge, footer, std::max(0, usable - (goTo_ ? button * 2 : button) - gap * 2), line, TRUE);
    }

    void ResizeImages() {
        const int size = Px(bitmapSize);
        const auto images = ImageList_Create(size, size, ILC_COLOR32, 4, 8);
        if (!images) return;
        SendMessageW(list_, WM_SETREDRAW, FALSE, 0);
        const auto previous = ListView_SetImageList(list_, images, LVSIL_NORMAL);
        if (previous) ImageList_Destroy(previous);
        images_ = images;
        imageSize_ = size;
        ListView_SetIconSpacing(list_, Px(147), Px(142));
        for (size_t i = 0; i < previews_.size(); ++i) {
            const auto& pixels = previews_[i].pixels;
            LVITEMW item{};
            item.mask = LVIF_IMAGE;
            item.iItem = static_cast<int>(i);
            const int index = pixels.empty() ? -1 : AddThumbnail(images_, size, pixels, background_);
            item.iImage = index < 0 ? I_IMAGENONE : index;
            ListView_SetItem(list_, &item);
        }
        SendMessageW(list_, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(list_, nullptr, TRUE);
    }

    void ChangeBackground() {
        const auto index = SendMessageW(backgroundCombo_, CB_GETCURSEL, 0, 0);
        if (index < 0 || index >= static_cast<LRESULT>(ARRAYSIZE(backgroundLabels))) return;
        const auto selected = static_cast<SvgBackground>(index);
        if (selected == background_) return;
        background_ = selected;
        ResizeImages();
        if (backgroundChanged_) backgroundChanged_(owner_, background_);
    }

    void ResetRun() {
        if (!run_) return;
        run_->stop.store(true);
        KillTimer(dialog_, refreshTimer);
        run_.reset();
    }

    void Start() {
        ResetRun();
        ListView_DeleteAllItems(list_);
        previews_.clear();
        if (images_) ImageList_RemoveAll(images_);
        incomplete_ = false;
        EnableWindow(go_, FALSE);
        SetWindowTextW(status_, L10n(L"Loading SVG thumbnails…"));
        try {
            run_ = std::make_shared<Run>();
            if (SetTimer(dialog_, refreshTimer, 45, nullptr)) {
                const bool recursive = IsDlgButtonChecked(dialog_, subfoldersId) == BST_CHECKED;
                std::thread(Generate, run_, folder_, recursive).detach();
                return;
            }
        } catch (const std::exception&) {}
        ResetRun();
        SetWindowTextW(status_, L10n(L"SVG thumbnails unavailable."));
    }

    void Poll() {
        if (!run_) return;
        std::vector<Preview> ready;
        bool done, failed, limited;
        {
            const std::lock_guard lock(run_->mutex);
            ready.swap(run_->ready);
            done = run_->done;
            failed = run_->failed;
            limited = run_->limited;
        }
        if (!ready.empty()) {
            SendMessageW(list_, WM_SETREDRAW, FALSE, 0);
            for (auto& preview : ready) {
                LVITEMW item{};
                item.mask = LVIF_TEXT | LVIF_IMAGE;
                item.iItem = static_cast<int>(previews_.size());
                item.pszText = preview.name.data();
                const int index = !images_ || preview.pixels.empty() ? -1 :
                    AddThumbnail(images_, imageSize_, preview.pixels, background_);
                item.iImage = index < 0 ? I_IMAGENONE : index;
                incomplete_ |= index < 0;
                if (ListView_InsertItem(list_, &item) >= 0) previews_.push_back(std::move(preview));
            }
            SendMessageW(list_, WM_SETREDRAW, TRUE, 0);
            InvalidateRect(list_, nullptr, TRUE);
        }
        if (done) {
            ResetRun();
            PCWSTR summary = L"";
            if (failed) summary = L"SVG thumbnails unavailable.";
            else if (previews_.empty()) summary = L"No SVG files in this folder.";
            else if (limited) summary = L"Showing the first 512 SVG files.";
            else if (incomplete_) summary = L"Some SVG thumbnails could not be displayed.";
            SetWindowTextW(status_, *summary ? L10n(summary) : summary);
        }
    }

    void GoToSelection() const {
        const int index = ListView_GetNextItem(list_, -1, LVNI_SELECTED);
        if (goTo_ && index >= 0 && static_cast<size_t>(index) < previews_.size()) {
            const auto path = previews_[index].path;
            goTo_(owner_, path);
        }
    }

    INT_PTR Handle(UINT message, WPARAM wParam, LPARAM lParam) {
        if (DialogAppearance::IsColorMessage(message)) return DialogAppearance::Colors(message, wParam, lParam);
        switch (message) {
        case AppearanceChanged:
            DialogAppearance::Apply(dialog_);
            return TRUE;
        case WM_COMMAND:
            switch (LOWORD(wParam)) {
            case backgroundId:
                if (HIWORD(wParam) == CBN_SELCHANGE) ChangeBackground();
                return TRUE;
            case subfoldersId: Start(); return TRUE;
            case goToId: case IDOK: GoToSelection(); return TRUE;
            case IDCANCEL: Close(); return TRUE;
            }
            break;
        case WM_NOTIFY: {
            const auto* header = reinterpret_cast<const NMHDR*>(lParam);
            if (header->hwndFrom != list_) break;
            if (header->code == LVN_ITEMCHANGED)
                EnableWindow(go_, ListView_GetSelectedCount(list_) != 0);
            if (header->code == LVN_ITEMACTIVATE) GoToSelection();
            if (header->code == LVN_GETINFOTIPW) {
                auto* tip = reinterpret_cast<NMLVGETINFOTIPW*>(lParam);
                if (tip->iItem >= 0 && static_cast<size_t>(tip->iItem) < previews_.size())
                    lstrcpynW(tip->pszText, previews_[tip->iItem].path.c_str(), tip->cchTextMax);
            }
            return TRUE;
        }
        case WM_TIMER:
            if (wParam == refreshTimer) Poll();
            return TRUE;
        case WM_SIZE:
            if (list_) Layout();
            return TRUE;
        case WM_GETMINMAXINFO:
            reinterpret_cast<MINMAXINFO*>(lParam)->ptMinTrackSize = {Px(415), Px(280)};
            return TRUE;
        case WM_DPICHANGED:
            dpi_ = HIWORD(wParam);
            DialogDpi::ApplyBounds(dialog_, *reinterpret_cast<const RECT*>(lParam));
            if (list_) {
                SetFont();
                ResizeImages();
                Layout();
            }
            return TRUE;
        case WM_CLOSE: Close(); return TRUE;
        }
        return FALSE;
    }
};
}

bool ShowSvgGallery(HWND owner, const std::wstring& folder, SvgGalleryGoTo goTo,
                    SvgBackground background, SvgGalleryBackgroundChanged backgroundChanged) {
    if (folder.empty()) return false;
    try {
        if (!openGallery) {
            const auto gallery = std::make_shared<Gallery>(owner, goTo, background, backgroundChanged);
            openGallery = gallery;
            if (!gallery->Open()) openGallery.reset();
        }
        if (openGallery) {
            openGallery->Present(folder);
            return true;
        }
    } catch (const std::exception&) {}
    return false;
}

bool TranslateSvgGalleryMessage(MSG& message) {
    const auto gallery = openGallery;
    return gallery && gallery->Translate(message);
}

void CloseSvgGallery() {
    const auto gallery = openGallery;
    if (gallery) gallery->Close();
}
