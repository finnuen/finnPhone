#pragma once

#include <windows.h>

// One palette for the window, taken from the app icon's blue. Every colour the
// interface draws comes from here, so the window and the phone agree.
namespace theme {

constexpr COLORREF kBackground = RGB(15, 23, 36);
constexpr COLORREF kSurface = RGB(22, 32, 47);
constexpr COLORREF kText = RGB(232, 239, 250);
constexpr COLORREF kMuted = RGB(147, 167, 196);
constexpr COLORREF kAccent = RGB(127, 178, 255);
constexpr COLORREF kSuccess = RGB(111, 211, 161);
constexpr COLORREF kWarning = RGB(230, 190, 110);
constexpr COLORREF kError = RGB(255, 138, 138);

// The icon's own blue, for the few places that want a fill rather than text.
constexpr COLORREF kBrand = RGB(75, 124, 227);

}  // namespace theme
