#pragma once

#include <windows.h>
#include <string>

enum class SvgBackground { White, Dark, Checkerboard };
using SvgGalleryGoTo = void (*)(HWND owner, const std::wstring& file);
using SvgGalleryBackgroundChanged = void (*)(HWND owner, SvgBackground background);

bool ShowSvgGallery(HWND owner, const std::wstring& folder, SvgGalleryGoTo goTo,
                    SvgBackground background = SvgBackground::White,
                    SvgGalleryBackgroundChanged backgroundChanged = nullptr);
bool TranslateSvgGalleryMessage(MSG& message);
void CloseSvgGallery();
