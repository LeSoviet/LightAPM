#include "theme.h"

#include <cmath>

namespace {

bool dwm_set(HWND hwnd, DWORD attribute, DWORD value)
{
    using SetAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    static SetAttributeFn fn = []() -> SetAttributeFn {
        HMODULE module = LoadLibraryW(L"dwmapi.dll");
        if (!module)
            return nullptr;
        return reinterpret_cast<SetAttributeFn>(
            reinterpret_cast<void*>(GetProcAddress(module, "DwmSetWindowAttribute")));
    }();
    return fn && fn(hwnd, attribute, &value, sizeof(value)) == 0;
}

bool system_uses_light_theme()
{
    DWORD light = 1;
    DWORD size = sizeof(light);
    if (RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size) != ERROR_SUCCESS)
        return true;
    return light != 0;
}

bool read_accent_palette(BYTE palette[32])
{
    DWORD bytes = 32;
    return RegGetValueW(HKEY_CURRENT_USER,
                        L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent",
                        L"AccentPalette", RRF_RT_REG_BINARY, nullptr, palette, &bytes) == ERROR_SUCCESS &&
           bytes == 32;
}

} // namespace

Theme load_theme()
{
    Theme theme;
    theme.dark = !system_uses_light_theme();

    if (theme.dark) {
        theme.bg = RGB(32, 32, 32);
        theme.card = RGB(43, 43, 43);
        theme.border = RGB(58, 58, 58);
        theme.text = RGB(255, 255, 255);
        theme.text2 = RGB(196, 196, 196);
        theme.accent = RGB(96, 205, 255);
        theme.on_accent = RGB(0, 0, 0);
        theme.control = RGB(55, 55, 55);
        theme.hover = RGB(64, 64, 64);
        theme.pressed = RGB(50, 50, 50);
        theme.track = RGB(110, 110, 110);
        theme.thumb = RGB(69, 69, 69);
        theme.good = RGB(52, 211, 153);
        theme.warn = RGB(251, 191, 36);
    } else {
        theme.bg = RGB(243, 243, 243);
        theme.card = RGB(251, 251, 251);
        theme.border = RGB(229, 229, 229);
        theme.text = RGB(26, 26, 26);
        theme.text2 = RGB(96, 96, 96);
        theme.accent = RGB(0, 95, 184);
        theme.on_accent = RGB(255, 255, 255);
        theme.control = RGB(255, 255, 255);
        theme.hover = RGB(246, 246, 246);
        theme.pressed = RGB(238, 238, 238);
        theme.track = RGB(180, 180, 180);
        theme.thumb = RGB(255, 255, 255);
        theme.good = RGB(5, 150, 105);
        theme.warn = RGB(180, 83, 9);
    }

    BYTE palette[32];
    if (read_accent_palette(palette)) {
        const BYTE* color = palette + (theme.dark ? 1 : 4) * 4;
        theme.accent = RGB(color[0], color[1], color[2]);
    }
    return theme;
}

void apply_window_theme(HWND hwnd, const Theme& theme)
{
    if (!hwnd)
        return;
    const DWORD dark = theme.dark ? 1u : 0u;
    /* 20 = DWMWA_USE_IMMERSIVE_DARK_MODE (Win10 1809+). */
    dwm_set(hwnd, 20, dark);
    /* 35/36 = DWMWA_CAPTION_COLOR / DWMWA_TEXT_COLOR (Win11). */
    dwm_set(hwnd, 35, static_cast<DWORD>(theme.bg));
    dwm_set(hwnd, 36, static_cast<DWORD>(theme.text));
}

COLORREF blend_color(COLORREF a, COLORREF b, double t)
{
    if (t < 0.0)
        t = 0.0;
    if (t > 1.0)
        t = 1.0;
    auto mix = [t](int x, int y) {
        return static_cast<int>(std::lround(x * (1.0 - t) + y * t));
    };
    return RGB(mix(GetRValue(a), GetRValue(b)),
               mix(GetGValue(a), GetGValue(b)),
               mix(GetBValue(a), GetBValue(b)));
}
