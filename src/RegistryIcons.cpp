#include "RegistryIcons.h"

#include <array>
#include <commctrl.h>
#include <shellapi.h>

namespace {
enum Icon { Folder, Text, Number, Binary, Value, Count };
constexpr int baseSize = 16;
using Pixels = std::array<std::array<DWORD, baseSize>, baseSize>;

void Fill(Pixels& pixels, int left, int top, int right, int bottom, DWORD color) {
    for (int y = top; y < bottom; ++y)
        for (int x = left; x < right; ++x)
            pixels[y][x] = color;
}

bool AddImage(HIMAGELIST images, int size, const Pixels& pixels) {
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = size;
    info.bmiHeader.biHeight = -size;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    const HBITMAP image = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!image) return false;
    auto* destination = static_cast<DWORD*>(bits);
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x)
            *destination++ = pixels[y * baseSize / size][x * baseSize / size];
    const int index = ImageList_Add(images, image, nullptr);
    DeleteObject(image);
    return index >= 0;
}

bool AddFolder(HIMAGELIST images, int size) {
    SHSTOCKICONINFO folder{};
    folder.cbSize = sizeof(folder);
    const UINT mode = size <= baseSize ? SHGSI_SMALLICON : SHGSI_LARGEICON;
    if (SUCCEEDED(SHGetStockIconInfo(SIID_FOLDER, SHGSI_ICON | mode, &folder))) {
        const int index = ImageList_AddIcon(images, folder.hIcon);
        DestroyIcon(folder.hIcon);
        if (index >= 0) return true;
    }

    Pixels pixels{};
    Fill(pixels, 1, 3, 7, 6, 0xFFA56510);
    Fill(pixels, 2, 4, 6, 6, 0xFFFFC352);
    Fill(pixels, 1, 5, 15, 14, 0xFFA56510);
    Fill(pixels, 2, 6, 14, 13, 0xFFFFD873);
    return AddImage(images, size, pixels);
}

bool AddValue(HIMAGELIST images, int size, DWORD color, const char* const (&mark)[5]) {
    Pixels pixels{};
    Fill(pixels, 3, 1, 10, 15, 0xFF687687);
    Fill(pixels, 4, 2, 9, 14, 0xFFF0F4FA);
    for (int y = 2; y <= 5; ++y) {
        Fill(pixels, 9, y, y + 9, y + 1, 0xFF687687);
        Fill(pixels, 9, y, y + 8, y + 1, 0xFFB4C0CF);
    }
    Fill(pixels, 9, 6, 14, 15, 0xFF687687);
    Fill(pixels, 9, 6, 13, 14, 0xFFF0F4FA);
    Fill(pixels, 1, 7, 15, 14, color);
    for (int y = 0; y < 5; ++y)
        for (int x = 0; mark[y][x]; ++x)
            if (mark[y][x] == '#') pixels[y + 8][x + 4] = 0xFFFFFFFF;
    return AddImage(images, size, pixels);
}
}

void RegistryIcons::Apply(HWND list, UINT dpi) {
    const int size = MulDiv(baseSize, dpi ? dpi : 96, 96);
    int width = 0, height = 0;
    const auto current = ListView_GetImageList(list, LVSIL_SMALL);
    if (current && ImageList_GetIconSize(current, &width, &height) && width == size && height == size) return;

    const auto images = ImageList_Create(size, size, ILC_COLOR32, Count, 0);
    if (!images) return;
    constexpr const char* text[]{".#..#...", "#.#.#...", "###.##..", "#.#.#.#.", "#.#.##.."};
    constexpr const char* number[]{"..#.#...", ".#####..", "..#.#...", ".#####..", "..#.#..."};
    constexpr const char* binary[]{"###..#..", "#.#.##..", "#.#..#..", "#.#..#..", "###.###."};
    constexpr const char* value[]{"........", "........", "........", "........", ".#.#.#.."};
    if (!AddFolder(images, size) || !AddValue(images, size, 0xFF943941, text) ||
        !AddValue(images, size, 0xFF275491, number) || !AddValue(images, size, 0xFF23705A, binary) ||
        !AddValue(images, size, 0xFF515E70, value)) {
        ImageList_Destroy(images);
        return;
    }

    // The control owns its current list. It returns ownership of a replaced list.
    if (const auto previous = ListView_SetImageList(list, images, LVSIL_SMALL)) ImageList_Destroy(previous);
}

int RegistryIcons::Index(bool key, DWORD type) {
    if (key) return Folder;
    switch (type) {
    case REG_SZ:
    case REG_EXPAND_SZ:
    case REG_MULTI_SZ:
    case REG_LINK: return Text;
    case REG_DWORD:
    case REG_DWORD_BIG_ENDIAN:
    case REG_QWORD: return Number;
    case REG_BINARY: return Binary;
    default: return Value;
    }
}
