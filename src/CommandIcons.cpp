#include "CommandIcons.h"
#include "Commands.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <new>
#include <vector>

namespace {
constexpr int baseSize = 16;
constexpr int detailGrid = baseSize * 4;
constexpr int sampleScale = 4;
constexpr int samplesPerPixel = sampleScale * sampleScale;

class Painter {
public:
    Painter(HDC dc, int x, int y, int size, COLORREF foreground)
        : dc_(dc), x_(x), y_(y), size_(size), foreground_(foreground) {}

    template <int grid = baseSize, std::size_t n>
    void Stroke(const POINT (&path)[n]) {
        const auto points = Scale<grid>(path);
        Polyline(dc_, points.data(), static_cast<int>(n));
    }

    template <std::size_t n>
    void Curve(const POINT (&path)[n]) {
        static_assert(n >= 4 && (n - 1) % 3 == 0);
        const auto points = Scale<detailGrid>(path);
        PolyBezier(dc_, points.data(), static_cast<DWORD>(n));
    }

    void Box(int left, int top, int right, int bottom) {
        Stroke({{left, top}, {right, top}, {right, bottom}, {left, bottom}, {left, top}});
    }

    void Oval(int left, int top, int right, int bottom) {
        Ellipse(dc_, x_ + MulDiv(left, size_, detailGrid), y_ + MulDiv(top, size_, detailGrid),
                 x_ + MulDiv(right, size_, detailGrid), y_ + MulDiv(bottom, size_, detailGrid));
    }

    void Plus(int x, int y) {
        Stroke({{x - 3, y}, {x + 3, y}});
        Stroke({{x, y - 3}, {x, y + 3}});
    }

    void Cross(int x, int y) {
        Stroke({{x - 2, y - 2}, {x + 2, y + 2}});
        Stroke({{x + 2, y - 2}, {x - 2, y + 2}});
    }

    void Check(int x, int y) {
        Stroke({{x - 2, y}, {x, y + 2}, {x + 4, y - 3}});
    }

    void Right(int from, int to, int y) {
        Stroke({{from, y}, {to, y}});
        Stroke({{to - 3, y - 3}, {to, y}, {to - 3, y + 3}});
    }

    void Left(int from, int to, int y) {
        Stroke({{from, y}, {to, y}});
        Stroke({{to + 3, y - 3}, {to, y}, {to + 3, y + 3}});
    }

    void Folder() { Stroke({{2, 13}, {2, 4}, {6, 4}, {8, 6}, {14, 6}, {14, 13}, {2, 13}}); }

    void Document() {
        Stroke({{4, 14}, {4, 2}, {10, 2}, {13, 5}, {13, 14}, {4, 14}});
        Stroke({{10, 2}, {10, 5}, {13, 5}});
    }

    void Clipboard() {
        Stroke({{6, 4}, {3, 4}, {3, 14}, {13, 14}, {13, 4}, {10, 4}});
        Box(6, 2, 10, 5);
    }

    void Pane() {
        Box(2, 3, 14, 13);
        Stroke({{8, 3}, {8, 13}});
    }

    void Tab() {
        Stroke({{2, 12}, {2, 5}, {3, 4}, {6, 4}, {7, 5}, {7, 6}, {14, 6}, {14, 12}, {2, 12}});
    }

    void Eye() {
        Curve({{7, 32}, {14, 22}, {23, 17}, {32, 17}, {41, 17}, {50, 22}, {57, 32},
               {50, 42}, {41, 47}, {32, 47}, {23, 47}, {14, 42}, {7, 32}});
    }

    void Magnifier() {
        Oval(9, 9, 47, 47);
        Stroke<detailGrid>({{42, 42}, {55, 55}});
    }

    void RegistryMagnifier() {
        Magnifier();
        const auto color = SetDCBrushColor(dc_, foreground_);
        const auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
        const POINT blocks[]{{29, 19}, {19, 29}, {29, 29}};
        for (const auto& block : blocks) {
            const auto corners = Scale<detailGrid>({block, {block.x + 7, block.y + 7}});
            const RECT rect{corners[0].x, corners[0].y, corners[1].x, corners[1].y};
            FillRect(dc_, &rect, brush);
        }
        SetDCBrushColor(dc_, color);
    }

    void CircularArrow(bool mirrored = false) {
        const auto point = [mirrored](int x, int y) -> POINT {
            return {mirrored ? detailGrid - x : x, y};
        };
        const auto tip = point(49, 20);
        Curve({point(49, 44), point(44, 51), point(35, 55), point(26, 52),
               point(17, 49), point(11, 41), point(11, 32),
               point(11, 23), point(17, 15), point(26, 12),
               point(35, 9), point(44, 13), tip});
        Stroke<detailGrid>({point(49, 8), tip, point(37, 20)});
    }

    void Funnel() { Stroke({{2, 3}, {14, 3}, {10, 8}, {10, 12}, {6, 14}, {6, 8}, {2, 3}}); }

private:
    template <int grid, std::size_t n>
    std::array<POINT, n> Scale(const POINT (&path)[n]) const {
        std::array<POINT, n> pixels{};
        for (std::size_t i = 0; i < n; ++i)
            pixels[i] = {x_ + MulDiv(path[i].x, size_, grid), y_ + MulDiv(path[i].y, size_, grid)};
        return pixels;
    }

    HDC dc_;
    int x_, y_, size_;
    COLORREF foreground_;
};

void Paint(Painter& p, CommandIcon icon) {
    switch (icon) {
    case CommandIcon::None:
    case CommandIcon::Count:
        break;
    case CommandIcon::View:
        p.Eye();
        p.Oval(23, 23, 41, 41);
        break;
    case CommandIcon::Edit:
        p.Stroke({{3, 13}, {4, 9}, {11, 2}, {14, 5}, {7, 12}, {3, 13}});
        p.Stroke({{10, 3}, {13, 6}});
        break;
    case CommandIcon::AddFile:
        p.Document();
        p.Plus(8, 9);
        break;
    case CommandIcon::Copy:
        p.Stroke({{5, 11}, {2, 11}, {2, 2}, {9, 2}, {9, 5}});
        p.Box(5, 5, 13, 14);
        break;
    case CommandIcon::Move:
        p.Stroke({{8, 4}, {3, 4}, {3, 12}, {8, 12}});
        p.Right(6, 14, 8);
        break;
    case CommandIcon::AddFolder:
        p.Folder();
        p.Stroke({{6, 10}, {12, 10}});
        p.Stroke({{9, 7}, {9, 12}});
        break;
    case CommandIcon::Delete:
        p.Stroke({{2, 4}, {14, 4}});
        p.Stroke({{6, 4}, {6, 2}, {10, 2}, {10, 4}});
        p.Stroke({{4, 5}, {5, 14}, {11, 14}, {12, 5}});
        p.Stroke({{7, 6}, {7, 12}});
        p.Stroke({{9, 6}, {9, 12}});
        break;
    case CommandIcon::Properties:
        p.Document();
        p.Stroke({{8, 8}, {8, 11}, {10, 11}});
        p.Stroke({{8, 6}, {9, 6}});
        break;
    case CommandIcon::AddValue:
        p.Box(2, 4, 14, 12);
        p.Stroke({{4, 8}, {6, 8}});
        p.Plus(10, 8);
        break;
    case CommandIcon::Rename:
        p.Stroke({{6, 4}, {2, 4}, {2, 12}, {6, 12}});
        p.Stroke({{10, 4}, {14, 4}, {14, 12}, {10, 12}});
        p.Stroke({{6, 2}, {10, 2}});
        p.Stroke({{8, 2}, {8, 14}});
        p.Stroke({{6, 14}, {10, 14}});
        break;
    case CommandIcon::Exit:
        p.Stroke({{9, 3}, {3, 3}, {3, 13}, {9, 13}});
        p.Right(6, 14, 8);
        break;
    case CommandIcon::Select:
        p.Box(2, 3, 14, 13);
        p.Plus(8, 8);
        break;
    case CommandIcon::Deselect:
        p.Box(2, 3, 14, 13);
        p.Stroke({{5, 8}, {11, 8}});
        break;
    case CommandIcon::SelectAll:
        p.Box(2, 3, 14, 13);
        p.Check(7, 8);
        break;
    case CommandIcon::DeselectAll:
        p.Box(2, 3, 14, 13);
        p.Cross(8, 8);
        break;
    case CommandIcon::Invert:
        p.Right(2, 14, 5);
        p.Left(14, 2, 11);
        break;
    case CommandIcon::Extension:
        p.Document();
        p.Stroke({{6, 10}, {7, 10}});
        p.Stroke({{9, 10}, {11, 10}});
        break;
    case CommandIcon::Remember:
        p.Stroke({{5, 2}, {11, 2}, {11, 14}, {8, 11}, {5, 14}, {5, 2}});
        break;
    case CommandIcon::Restore:
        p.Curve({{15, 25}, {22, 17}, {33, 14}, {43, 17},
                 {51, 19}, {56, 25}, {56, 34}, {56, 44}, {48, 51}, {38, 51}});
        p.Stroke<detailGrid>({{15, 12}, {15, 25}, {28, 25}});
        break;
    case CommandIcon::Save:
        p.Stroke({{2, 2}, {11, 2}, {14, 5}, {14, 14}, {2, 14}, {2, 2}});
        p.Stroke({{5, 2}, {5, 6}, {11, 6}, {11, 2}});
        p.Stroke({{5, 14}, {5, 9}, {11, 9}, {11, 14}});
        break;
    case CommandIcon::OpenFolder:
        p.Stroke({{2, 13}, {2, 4}, {6, 4}, {8, 6}, {13, 6}, {13, 8}});
        p.Stroke({{2, 13}, {5, 8}, {15, 8}, {12, 13}, {2, 13}});
        break;
    case CommandIcon::Clipboard:
        p.Clipboard();
        p.Stroke({{6, 8}, {10, 8}});
        p.Stroke({{6, 11}, {10, 11}});
        break;
    case CommandIcon::ClipboardPath:
        p.Clipboard();
        p.Stroke({{5, 9}, {7, 11}, {11, 7}});
        break;
    case CommandIcon::Details:
        p.Box(2, 3, 14, 13);
        p.Stroke({{2, 6}, {14, 6}});
        p.Stroke({{2, 10}, {14, 10}});
        p.Stroke({{9, 3}, {9, 13}});
        break;
    case CommandIcon::Compare:
        p.Box(2, 3, 6, 13);
        p.Box(10, 3, 14, 13);
        p.Stroke({{4, 6}, {6, 6}});
        p.Stroke({{10, 10}, {12, 10}});
        break;
    case CommandIcon::Newer:
        p.Oval(17, 13, 55, 51);
        p.Stroke<detailGrid>({{36, 22}, {36, 32}, {44, 35}});
        p.Stroke<detailGrid>({{9, 44}, {9, 22}});
        p.Stroke<detailGrid>({{4, 27}, {9, 22}, {14, 27}});
        break;
    case CommandIcon::LeftPane:
        p.Pane();
        p.Stroke({{4, 6}, {6, 6}});
        p.Stroke({{4, 8}, {6, 8}});
        p.Stroke({{4, 10}, {6, 10}});
        break;
    case CommandIcon::RightPane:
        p.Pane();
        p.Stroke({{10, 6}, {12, 6}});
        p.Stroke({{10, 8}, {12, 8}});
        p.Stroke({{10, 10}, {12, 10}});
        break;
    case CommandIcon::SwitchPane:
        p.Stroke({{2, 12}, {2, 4}, {5, 4}});
        p.Stroke({{11, 12}, {14, 12}, {14, 4}});
        p.Right(5, 11, 6);
        p.Left(11, 5, 10);
        break;
    case CommandIcon::OtherPane:
        p.Stroke({{2, 12}, {2, 5}, {5, 5}, {7, 7}, {9, 7}});
        p.Stroke({{10, 4}, {14, 4}, {14, 12}, {10, 12}});
        p.Right(5, 12, 8);
        break;
    case CommandIcon::History:
        p.CircularArrow(true);
        p.Stroke<detailGrid>({{32, 21}, {32, 32}, {41, 36}});
        break;
    case CommandIcon::Path:
        p.Box(2, 4, 14, 12);
        p.Stroke({{4, 6}, {6, 8}, {4, 10}});
        p.Stroke({{8, 6}, {10, 8}, {8, 10}});
        break;
    case CommandIcon::OpenPath:
        p.Stroke({{14, 3}, {14, 9}, {2, 9}});
        p.Stroke({{6, 5}, {2, 9}, {6, 13}});
        break;
    case CommandIcon::Terminal:
        p.Box(2, 3, 14, 13);
        p.Stroke({{4, 6}, {6, 8}, {4, 10}});
        p.Stroke({{8, 10}, {12, 10}});
        break;
    case CommandIcon::Drive:
        p.Stroke({{2, 9}, {4, 4}, {12, 4}, {14, 9}});
        p.Box(2, 9, 14, 12);
        p.Stroke({{10, 10}, {12, 10}});
        break;
    case CommandIcon::Back:
        p.Left(13, 3, 8);
        break;
    case CommandIcon::Forward:
        p.Right(3, 13, 8);
        break;
    case CommandIcon::Up:
        p.Stroke({{8, 13}, {8, 3}});
        p.Stroke({{4, 7}, {8, 3}, {12, 7}});
        break;
    case CommandIcon::Computer:
        p.Box(2, 3, 14, 11);
        p.Stroke({{8, 11}, {8, 14}});
        p.Stroke({{5, 14}, {11, 14}});
        break;
    case CommandIcon::Refresh:
        p.CircularArrow();
        break;
    case CommandIcon::Grid:
        for (const int x : {2, 9})
            for (const int y : {2, 9})
                p.Box(x, y, x + 5, y + 5);
        break;
    case CommandIcon::List:
        for (const int y : {4, 8, 12}) {
            p.Stroke({{2, y}, {3, y}});
            p.Stroke({{6, y}, {14, y}});
        }
        break;
    case CommandIcon::Tiles:
        p.Box(2, 3, 6, 7);
        p.Box(2, 9, 6, 13);
        p.Stroke({{9, 4}, {14, 4}});
        p.Stroke({{9, 6}, {12, 6}});
        p.Stroke({{9, 10}, {14, 10}});
        p.Stroke({{9, 12}, {12, 12}});
        break;
    case CommandIcon::Compact:
        for (const int y : {5, 7, 9, 11})
            p.Stroke({{3, y}, {13, y}});
        break;
    case CommandIcon::Hidden:
        p.Eye();
        p.Stroke({{3, 13}, {13, 3}});
        break;
    case CommandIcon::Filter:
        p.Funnel();
        break;
    case CommandIcon::ClearFilter:
        p.Stroke({{2, 3}, {14, 3}, {11, 7}});
        p.Stroke({{2, 3}, {6, 8}, {6, 13}});
        p.Cross(11, 11);
        break;
    case CommandIcon::AddTab:
        p.Tab();
        p.Stroke({{6, 9}, {11, 9}});
        p.Stroke({{8, 7}, {8, 11}});
        break;
    case CommandIcon::CloseTab:
        p.Tab();
        p.Cross(9, 9);
        break;
    case CommandIcon::NextTab:
        p.Tab();
        p.Stroke({{8, 7}, {11, 9}, {8, 11}});
        break;
    case CommandIcon::PreviousTab:
        p.Tab();
        p.Stroke({{10, 7}, {7, 9}, {10, 11}});
        break;
    case CommandIcon::Search:
        p.Magnifier();
        break;
    case CommandIcon::RegistrySearch:
        p.RegistryMagnifier();
        break;
    case CommandIcon::Sync:
        p.Curve({{10, 32}, {10, 20}, {20, 10}, {32, 10}, {41, 10}, {49, 16}, {53, 25}});
        p.Stroke<detailGrid>({{55, 14}, {53, 25}, {42, 23}});
        p.Curve({{54, 32}, {54, 44}, {44, 54}, {32, 54}, {23, 54}, {15, 48}, {11, 39}});
        p.Stroke<detailGrid>({{9, 50}, {11, 39}, {22, 41}});
        break;
    case CommandIcon::Favorite:
        p.Stroke({{8, 2}, {10, 6}, {15, 6}, {11, 9}, {13, 14}, {8, 11}, {3, 14}, {5, 9}, {1, 6}, {6, 6}, {8, 2}});
        break;
    case CommandIcon::Settings:
        p.Stroke<detailGrid>({{25, 13}, {27, 7}, {37, 7}, {39, 13},
                            {45, 17}, {51, 15}, {57, 24}, {52, 29},
                            {52, 35}, {57, 40}, {51, 49}, {45, 47},
                            {39, 51}, {37, 57}, {27, 57}, {25, 51},
                            {19, 47}, {13, 49}, {7, 40}, {12, 35},
                            {12, 29}, {7, 24}, {13, 15}, {19, 17}, {25, 13}});
        p.Oval(22, 22, 42, 42);
        break;
    case CommandIcon::Help:
        p.Oval(8, 8, 56, 56);
        p.Curve({{23, 26}, {23, 20}, {28, 18}, {33, 18}, {39, 18}, {42, 22}, {42, 26},
                 {42, 32}, {33, 31}, {33, 38}});
        p.Stroke<detailGrid>({{32, 45}, {34, 45}});
        break;
    case CommandIcon::Gallery:
        p.Box(2, 3, 14, 13);
        p.Oval(36, 20, 48, 32);
        p.Stroke({{2, 11}, {6, 7}, {10, 11}, {12, 9}, {14, 11}});
        break;
    }
}

bool PaintStrokes(HDC dc, CommandIcon icon, int x, int y, int size, COLORREF foreground) {
    const LOGBRUSH brush{BS_SOLID, foreground, 0};
    const auto pen = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_ROUND | PS_JOIN_ROUND,
                                  std::max(1, MulDiv(size, 1, 13)), &brush, 0, nullptr);
    if (!pen) return false;
    const auto oldPen = SelectObject(dc, pen);
    const auto oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
    Painter painter(dc, x, y, size, foreground);
    Paint(painter, icon);
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(pen);
    return true;
}

class DibSurface {
public:
    DibSurface() = default;
    DibSurface(const DibSurface&) = delete;
    DibSurface& operator=(const DibSurface&) = delete;

    ~DibSurface() {
        if (dc_) DeleteDC(dc_);
        if (bitmap_) DeleteObject(bitmap_);
    }

    bool Resize(int size) {
        if (size == size_) return true;
        if (!dc_) dc_ = CreateCompatibleDC(nullptr);
        if (!dc_) return false;

        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = size;
        info.bmiHeader.biHeight = -size;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        void* bits = nullptr;
        const auto bitmap = CreateDIBSection(dc_, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bitmap) return false;
        if (!SelectObject(dc_, bitmap)) {
            DeleteObject(bitmap);
            return false;
        }
        if (bitmap_) DeleteObject(bitmap_);
        bitmap_ = bitmap;
        pixels_ = static_cast<DWORD*>(bits);
        size_ = size;
        return true;
    }

    HDC Dc() const { return dc_; }
    DWORD* Pixels() const { return pixels_; }

private:
    HDC dc_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    DWORD* pixels_ = nullptr;
    int size_ = 0;
};

class IconRasterizer {
public:
    bool Draw(HDC dc, CommandIcon icon, int x, int y, int size, COLORREF foreground) {
        auto& mask = masks_[static_cast<std::size_t>(icon)];
        if (mask.size != size && !BuildMask(icon, size, mask)) return false;
        // Keep only coverage in the cache so a theme or selection change can reuse it.
        GdiFlush();
        if (!color_.Resize(size)) return false;
        auto* pixel = color_.Pixels();
        const unsigned red = GetRValue(foreground), green = GetGValue(foreground), blue = GetBValue(foreground);
        for (const unsigned alpha : mask.coverage) {
            const auto premultiply = [alpha](unsigned channel) { return (channel * alpha + 127) / 255; };
            *pixel++ = (alpha << 24) | (premultiply(red) << 16) | (premultiply(green) << 8) | premultiply(blue);
        }
        constexpr BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        return GdiAlphaBlend(dc, x, y, size, size, color_.Dc(), 0, 0, size, size, blend) != FALSE;
    }

private:
    struct Mask {
        int size = 0;
        std::vector<BYTE> coverage;
    };

    bool BuildMask(CommandIcon icon, int size, Mask& mask) {
        const int supersampledSize = size * sampleScale;
        if (!geometry_.Resize(supersampledSize)) return false;
        auto* pixels = geometry_.Pixels();
        GdiFlush();
        std::fill_n(pixels, supersampledSize * supersampledSize, 0);
        constexpr int pixelCenter = sampleScale / 2;
        if (!PaintStrokes(geometry_.Dc(), icon, pixelCenter, pixelCenter, supersampledSize, RGB(255, 255, 255)))
            return false;
        GdiFlush();

        mask.coverage.resize(size * size);
        auto* coverage = mask.coverage.data();
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                const auto* sample = pixels + y * sampleScale * supersampledSize + x * sampleScale;
                int covered = 0;
                for (int row = 0; row < sampleScale; ++row)
                    for (int column = 0; column < sampleScale; ++column)
                        if ((sample[row * supersampledSize + column] & 0x00FFFFFFu) != 0) ++covered;
                *coverage++ = static_cast<BYTE>((covered * 255 + samplesPerPixel / 2) / samplesPerPixel);
            }
        }
        mask.size = size;
        return true;
    }

    DibSurface geometry_, color_;
    std::array<Mask, static_cast<std::size_t>(CommandIcon::Count)> masks_;
};

}

CommandIcon CommandIcons::IconForCommand(UINT command) {
    using namespace Commands;
    switch (command) {
    case ViewFile: return CommandIcon::View;
    case EditFile:
    case RegistryEditValue: return CommandIcon::Edit;
    case NewFile: return CommandIcon::AddFile;
    case Copy: return CommandIcon::Copy;
    case Move: return CommandIcon::Move;
    case NewFolder:
    case RegistryNewKey: return CommandIcon::AddFolder;
    case RemoveFiles:
    case RemovePermanently:
    case RegistryDeleteItem: return CommandIcon::Delete;
    case Properties: return CommandIcon::Properties;
    case RegistryNewValue: return CommandIcon::AddValue;
    case RegistryRenameKey: return CommandIcon::Rename;
    case Exit: return CommandIcon::Exit;
    case SelectGroup: return CommandIcon::Select;
    case DeselectGroup: return CommandIcon::Deselect;
    case SelectAll: return CommandIcon::SelectAll;
    case DeselectAll: return CommandIcon::DeselectAll;
    case InvertSelection: return CommandIcon::Invert;
    case SelectByExtension: return CommandIcon::Extension;
    case RememberSelection: return CommandIcon::Remember;
    case RestoreSelection: return CommandIcon::Restore;
    case SaveSelection:
    case RegistryExport: return CommandIcon::Save;
    case LoadSelection: return CommandIcon::OpenFolder;
    case CopyNames: return CommandIcon::Clipboard;
    case CopyPaths:
    case CopyPathsAndDetails: return CommandIcon::ClipboardPath;
    case CopyDetails:
    case ViewDetails: return CommandIcon::Details;
    case CompareFiles:
    case CompareFolders: return CommandIcon::Compare;
    case SelectNewerAndHideIdentical: return CommandIcon::Newer;
    case LocationsLeft: return CommandIcon::LeftPane;
    case LocationsRight: return CommandIcon::RightPane;
    case SwitchPane: return CommandIcon::SwitchPane;
    case OpenInOtherPane: return CommandIcon::OtherPane;
    case RecentFolders:
    case CommandHistory: return CommandIcon::History;
    case FocusAddress:
    case InsertCommandPath: return CommandIcon::Path;
    case OpenAddress: return CommandIcon::OpenPath;
    case FocusCommand:
    case ExecuteCommand: return CommandIcon::Terminal;
    case Root:
    case NavRoot: return CommandIcon::Drive;
    case Back: return CommandIcon::Back;
    case Forward: return CommandIcon::Forward;
    case Up:
    case NavUp: return CommandIcon::Up;
    case ThisPC: return CommandIcon::Computer;
    case Refresh: return CommandIcon::Refresh;
    case ViewExtraLarge:
    case ViewLarge:
    case ViewMedium:
    case ViewSmall: return CommandIcon::Grid;
    case ViewList:
    case OpenTransferQueue: return CommandIcon::List;
    case ViewTiles:
    case ViewContent: return CommandIcon::Tiles;
    case CompactFolderView: return CommandIcon::Compact;
    case ShowHiddenItems: return CommandIcon::Hidden;
    case OpenNameFilter: return CommandIcon::Filter;
    case ClearNameFilter: return CommandIcon::ClearFilter;
    case ManageFolderViews: return CommandIcon::Save;
    case ExplorerFolderOptions:
    case OpenSettings: return CommandIcon::Settings;
    case AddTab: return CommandIcon::AddTab;
    case CloseTab: return CommandIcon::CloseTab;
    case NextTab: return CommandIcon::NextTab;
    case PreviousTab: return CommandIcon::PreviousTab;
    case FindInFolders: return CommandIcon::Search;
    case RegistryFind: return CommandIcon::RegistrySearch;
    case SynchronizeFolders: return CommandIcon::Sync;
    case AddFavorite: return CommandIcon::Favorite;
    case Help: return CommandIcon::Help;
    case SvgThumbnails: return CommandIcon::Gallery;
    default: return CommandIcon::None;
    }
}

void CommandIcons::Draw(HDC dc, CommandIcon icon, const RECT& box, COLORREF foreground) {
    if (icon == CommandIcon::None || icon >= CommandIcon::Count) return;
    const int size = std::min(box.right - box.left, box.bottom - box.top);
    if (size <= 0) return;
    const int x = box.left + (box.right - box.left - size) / 2;
    const int y = box.top + (box.bottom - box.top - size) / 2;
    constexpr int maxRasterSize = 256;
    if (size <= maxRasterSize) {
        thread_local IconRasterizer rasterizer;
        try {
            if (rasterizer.Draw(dc, icon, x, y, size, foreground)) return;
        } catch (const std::bad_alloc&) {
        }
    }
    PaintStrokes(dc, icon, x, y, size, foreground);
}
