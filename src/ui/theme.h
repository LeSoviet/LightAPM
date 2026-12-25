#pragma once

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

struct Theme {
    bool dark = false;
    COLORREF bg = RGB(32, 32, 32);
    COLORREF card = RGB(43, 43, 43);
    COLORREF border = RGB(58, 58, 58);
    COLORREF text = RGB(255, 255, 255);
    COLORREF text2 = RGB(196, 196, 196);
    COLORREF accent = RGB(96, 205, 255);
    COLORREF on_accent = RGB(0, 0, 0);
    COLORREF control = RGB(55, 55, 55);
    COLORREF hover = RGB(62, 62, 62);
    COLORREF pressed = RGB(50, 50, 50);
    COLORREF track = RGB(110, 110, 110);
    COLORREF thumb = RGB(69, 69, 69);
    COLORREF good = RGB(52, 211, 153);
    COLORREF warn = RGB(251, 191, 36);
    COLORREF bad = RGB(185, 28, 28);
};

// Always follows the user's Windows light/dark setting and accent colour.
Theme load_theme();
void apply_window_theme(HWND hwnd, const Theme& theme);

// Linear mix: t = 0 returns a, t = 1 returns b.
COLORREF blend_color(COLORREF a, COLORREF b, double t);
