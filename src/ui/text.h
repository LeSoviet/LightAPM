#pragma once

#include <cstdint>
#include <string>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

struct IDWriteBitmapRenderTarget;

struct UiFont {
    std::wstring face;
    float pixel_size = 0.0f;
    int weight = 400;
};

bool text_init();
void text_shutdown();

// Builds a DPI-scaled DirectWrite font descriptor, falling back to Segoe UI
// when the preferred variable family is unavailable (Windows 10).
UiFont make_ui_font(int logical_px, int weight, const wchar_t* preferred_face, int dpi);

// Icon font: Segoe Fluent Icons (Windows 11), then Segoe MDL2 Assets (Windows 10).
UiFont make_icon_font(int logical_px, int dpi);

IDWriteBitmapRenderTarget* text_create_render_target(HDC reference_dc, int width, int height);
void text_release_render_target(IDWriteBitmapRenderTarget* target);

void text_draw(IDWriteBitmapRenderTarget* target, HDC canvas_dc, int canvas_width,
               int canvas_height, const UiFont& font, const std::wstring& value,
               const RECT& rect, UINT format, COLORREF color);
SIZE text_measure(const UiFont& font, const std::wstring& value);
