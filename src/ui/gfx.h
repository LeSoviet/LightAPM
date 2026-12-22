#pragma once

#include <cstdint>
#include <string>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "text.h"

// Off-screen 32-bit DIB surface with direct pixel access for anti-aliased
// rounded shapes and DirectWrite text. All drawing calls take pixel coordinates.
class Canvas {
public:
    Canvas() = default;
    ~Canvas();
    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;

    bool begin(HDC target, int width, int height, COLORREF background, int dpi);
    void end(int x, int y);
    void discard();

    int s(int logical) const { return MulDiv(logical, dpi_, 96); }
    int width() const { return w_; }
    int height() const { return h_; }
    HDC dc() const { return dc_; }
    void sync_gdi() { GdiFlush(); }

    void fill_rect(int l, int t, int r, int b, COLORREF color);
    void round_fill(int l, int t, int r, int b, int radius, COLORREF color);
    void boxed(int l, int t, int r, int b, int radius, COLORREF fill, COLORREF edge);

    void text(const UiFont& font, const std::wstring& value, RECT rect, UINT format, COLORREF color);
    SIZE text_size(const UiFont& font, const std::wstring& value);

private:
    void cleanup();

    HDC target_ = nullptr;
    HDC dc_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ old_bitmap_ = nullptr;
    uint32_t* pixels_ = nullptr;
    IDWriteBitmapRenderTarget* text_target_ = nullptr;
    int w_ = 0;
    int h_ = 0;
    int dpi_ = 96;
};
