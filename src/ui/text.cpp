#include "text.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#include <initguid.h>
#include <dwrite.h>
#include <dwrite_1.h>

namespace {

IDWriteFactory* g_factory = nullptr;
IDWriteGdiInterop* g_gdi_interop = nullptr;
IDWriteFontCollection* g_font_collection = nullptr;
IDWriteRenderingParams* g_rendering_params = nullptr;

struct TextFormatEntry {
    std::wstring face;
    float pixel_size = 0.0f;
    int weight = 400;
    DWRITE_TEXT_ALIGNMENT horizontal = DWRITE_TEXT_ALIGNMENT_LEADING;
    DWRITE_PARAGRAPH_ALIGNMENT vertical = DWRITE_PARAGRAPH_ALIGNMENT_NEAR;
    IDWriteTextFormat* format = nullptr;
};

std::vector<TextFormatEntry> g_text_formats;

bool family_available(const wchar_t* face)
{
    if (!g_font_collection || !face)
        return false;
    UINT32 index = 0;
    BOOL exists = FALSE;
    return SUCCEEDED(g_font_collection->FindFamilyName(face, &index, &exists)) && exists;
}

bool create_text_format(const UiFont& font, DWRITE_TEXT_ALIGNMENT horizontal,
                        DWRITE_PARAGRAPH_ALIGNMENT vertical, IDWriteTextFormat** out)
{
    *out = nullptr;
    if (!g_factory || font.face.empty() || font.pixel_size <= 0.0f)
        return false;

    IDWriteTextFormat* format = nullptr;
    const HRESULT hr = g_factory->CreateTextFormat(
        font.face.c_str(), nullptr, static_cast<DWRITE_FONT_WEIGHT>(font.weight),
        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, font.pixel_size,
        L"en-us", &format);
    if (FAILED(hr) || !format)
        return false;

    format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    format->SetTextAlignment(horizontal);
    format->SetParagraphAlignment(vertical);
    *out = format;
    return true;
}

IDWriteTextFormat* get_text_format(const UiFont& font, DWRITE_TEXT_ALIGNMENT horizontal,
                                   DWRITE_PARAGRAPH_ALIGNMENT vertical)
{
    for (const TextFormatEntry& entry : g_text_formats) {
        if (entry.pixel_size == font.pixel_size && entry.weight == font.weight &&
            entry.horizontal == horizontal && entry.vertical == vertical &&
            entry.face == font.face)
            return entry.format;
    }
    IDWriteTextFormat* format = nullptr;
    if (!create_text_format(font, horizontal, vertical, &format))
        return nullptr;
    TextFormatEntry entry;
    entry.face = font.face;
    entry.pixel_size = font.pixel_size;
    entry.weight = font.weight;
    entry.horizontal = horizontal;
    entry.vertical = vertical;
    entry.format = format;
    g_text_formats.push_back(std::move(entry));
    return format;
}

class BitmapTextRenderer : public IDWriteTextRenderer {
public:
    BitmapTextRenderer(IDWriteBitmapRenderTarget* target, IDWriteRenderingParams* params,
                       COLORREF color)
        : target_(target), params_(params), color_(color)
    {
    }

    virtual ~BitmapTextRenderer() = default;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override
    {
        if (!object)
            return E_POINTER;
        if (IsEqualGUID(riid, IID_IUnknown) ||
            IsEqualGUID(riid, IID_IDWritePixelSnapping) ||
            IsEqualGUID(riid, IID_IDWriteTextRenderer)) {
            *object = static_cast<IDWriteTextRenderer*>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return ++references_;
    }

    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG remaining = --references_;
        if (remaining == 0)
            delete this;
        return remaining;
    }

    HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void*, BOOL* disabled) override
    {
        if (!disabled)
            return E_POINTER;
        *disabled = FALSE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetCurrentTransform(void*, DWRITE_MATRIX* transform) override
    {
        return target_->GetCurrentTransform(transform);
    }

    HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void*, FLOAT* pixels_per_dip) override
    {
        if (!pixels_per_dip)
            return E_POINTER;
        *pixels_per_dip = target_->GetPixelsPerDip();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DrawGlyphRun(void*, FLOAT baseline_x, FLOAT baseline_y,
                                           DWRITE_MEASURING_MODE measuring_mode,
                                           const DWRITE_GLYPH_RUN* glyph_run,
                                           const DWRITE_GLYPH_RUN_DESCRIPTION*,
                                           IUnknown*) override
    {
        return target_->DrawGlyphRun(baseline_x, baseline_y, measuring_mode, glyph_run,
                                     params_, color_, nullptr);
    }

    HRESULT STDMETHODCALLTYPE DrawUnderline(void*, FLOAT, FLOAT, const DWRITE_UNDERLINE*,
                                            IUnknown*) override
    {
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DrawStrikethrough(void*, FLOAT, FLOAT, const DWRITE_STRIKETHROUGH*,
                                                IUnknown*) override
    {
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DrawInlineObject(void*, FLOAT, FLOAT, IDWriteInlineObject*,
                                               BOOL, BOOL, IUnknown*) override
    {
        return S_OK;
    }

private:
    ULONG references_ = 1;
    IDWriteBitmapRenderTarget* target_;
    IDWriteRenderingParams* params_;
    COLORREF color_;
};

} // namespace

bool text_init()
{
    if (g_factory)
        return true;

    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, IID_IDWriteFactory,
                                   reinterpret_cast<IUnknown**>(&g_factory))) ||
        !g_factory) {
        g_factory = nullptr;
        return false;
    }
    if (FAILED(g_factory->GetGdiInterop(&g_gdi_interop)) || !g_gdi_interop) {
        g_factory->Release();
        g_factory = nullptr;
        g_gdi_interop = nullptr;
        return false;
    }
    g_factory->GetSystemFontCollection(&g_font_collection, FALSE);
    g_factory->CreateRenderingParams(&g_rendering_params);
    return true;
}

void text_shutdown()
{
    for (TextFormatEntry& entry : g_text_formats) {
        if (entry.format)
            entry.format->Release();
    }
    g_text_formats.clear();
    if (g_rendering_params) {
        g_rendering_params->Release();
        g_rendering_params = nullptr;
    }
    if (g_font_collection) {
        g_font_collection->Release();
        g_font_collection = nullptr;
    }
    if (g_gdi_interop) {
        g_gdi_interop->Release();
        g_gdi_interop = nullptr;
    }
    if (g_factory) {
        g_factory->Release();
        g_factory = nullptr;
    }
}

UiFont make_ui_font(int logical_px, int weight, const wchar_t* preferred_face, int dpi)
{
    UiFont font;
    font.weight = weight;
    font.pixel_size = static_cast<float>(logical_px) * static_cast<float>(dpi > 0 ? dpi : 96) / 96.0f;

    const wchar_t* face = preferred_face ? preferred_face : L"Segoe UI";
    if (!family_available(face))
        face = L"Segoe UI";
    font.face = face;
    return font;
}

UiFont make_icon_font(int logical_px, int dpi)
{
    UiFont font;
    font.weight = 400;
    font.pixel_size = static_cast<float>(logical_px) * static_cast<float>(dpi > 0 ? dpi : 96) / 96.0f;

    const wchar_t* face = L"Segoe Fluent Icons";
    if (!family_available(face))
        face = L"Segoe MDL2 Assets";
    if (!family_available(face))
        face = L"Segoe UI Symbol";
    if (!family_available(face))
        face = L"Segoe UI";
    font.face = face;
    return font;
}

IDWriteBitmapRenderTarget* text_create_render_target(HDC reference_dc, int width, int height)
{
    if (!g_gdi_interop || !reference_dc || width <= 0 || height <= 0)
        return nullptr;

    IDWriteBitmapRenderTarget* target = nullptr;
    if (FAILED(g_gdi_interop->CreateBitmapRenderTarget(reference_dc, static_cast<UINT32>(width),
                                                       static_cast<UINT32>(height), &target)) ||
        !target)
        return nullptr;

    target->SetPixelsPerDip(1.0f);

    IDWriteBitmapRenderTarget1* target1 = nullptr;
    if (SUCCEEDED(target->QueryInterface(IID_IDWriteBitmapRenderTarget1,
                                         reinterpret_cast<void**>(&target1))) &&
        target1) {
        /* Modern grayscale smoothing matches Windows 11 UI text and avoids
           subpixel colour fringes that make small labels look harsh. */
        target1->SetTextAntialiasMode(DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        target1->Release();
    }
    return target;
}

void text_release_render_target(IDWriteBitmapRenderTarget* target)
{
    if (target)
        target->Release();
}

void text_draw(IDWriteBitmapRenderTarget* target, HDC canvas_dc, int canvas_width,
               int canvas_height, const UiFont& font, const std::wstring& value,
               const RECT& rect, UINT format, COLORREF color)
{
    if (!target || !g_factory || !g_rendering_params || !canvas_dc || value.empty())
        return;

    const int layout_width = rect.right - rect.left;
    const int layout_height = rect.bottom - rect.top;
    if (layout_width <= 0 || layout_height <= 0)
        return;

    DWRITE_TEXT_ALIGNMENT horizontal = DWRITE_TEXT_ALIGNMENT_LEADING;
    if (format & DT_CENTER)
        horizontal = DWRITE_TEXT_ALIGNMENT_CENTER;
    else if (format & DT_RIGHT)
        horizontal = DWRITE_TEXT_ALIGNMENT_TRAILING;
    const DWRITE_PARAGRAPH_ALIGNMENT vertical = (format & DT_VCENTER)
                                                    ? DWRITE_PARAGRAPH_ALIGNMENT_CENTER
                                                    : DWRITE_PARAGRAPH_ALIGNMENT_NEAR;

    IDWriteTextFormat* text_format = get_text_format(font, horizontal, vertical);
    if (!text_format)
        return;

    IDWriteTextLayout* layout = nullptr;
    const HRESULT hr = g_factory->CreateTextLayout(
        value.c_str(), static_cast<UINT32>(value.size()), text_format,
        static_cast<FLOAT>(layout_width), static_cast<FLOAT>(layout_height), &layout);
    if (FAILED(hr) || !layout)
        return;

    DWRITE_TEXT_METRICS metrics{};
    layout->GetMetrics(&metrics);

    int box_left = rect.left + static_cast<int>(std::floor(metrics.left)) - 3;
    int box_top = rect.top + static_cast<int>(std::floor(metrics.top)) - 3;
    int box_right = rect.left + static_cast<int>(std::ceil(metrics.left + metrics.width)) + 3;
    int box_bottom = rect.top + static_cast<int>(std::ceil(metrics.top + metrics.height)) + 4;
    if (metrics.width <= 0.0f || metrics.height <= 0.0f) {
        box_left = rect.left;
        box_top = rect.top;
        box_right = rect.right;
        box_bottom = rect.bottom;
    }
    box_left = std::clamp(box_left, 0, canvas_width);
    box_top = std::clamp(box_top, 0, canvas_height);
    box_right = std::clamp(box_right, 0, canvas_width);
    box_bottom = std::clamp(box_bottom, 0, canvas_height);
    if (box_right <= box_left || box_bottom <= box_top) {
        layout->Release();
        return;
    }

    GdiFlush();
    HDC target_dc = target->GetMemoryDC();

    /* Seed the render target with the pixels already on the canvas so
       anti-aliased glyphs blend over existing text and shapes instead of
       erasing them, then copy the glyph box back. */
    const int box_width = box_right - box_left;
    const int box_height = box_bottom - box_top;
    BitBlt(target_dc, box_left, box_top, box_width, box_height,
           canvas_dc, box_left, box_top, SRCCOPY);

    BitmapTextRenderer renderer(target, g_rendering_params, color);
    layout->Draw(nullptr, &renderer, static_cast<FLOAT>(rect.left), static_cast<FLOAT>(rect.top));
    GdiFlush();
    BitBlt(canvas_dc, box_left, box_top, box_width, box_height,
           target_dc, box_left, box_top, SRCCOPY);
    layout->Release();
}

SIZE text_measure(const UiFont& font, const std::wstring& value)
{
    SIZE size{ 0, 0 };
    if (!g_factory || value.empty())
        return size;

    IDWriteTextFormat* text_format =
        get_text_format(font, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    if (!text_format)
        return size;

    IDWriteTextLayout* layout = nullptr;
    if (SUCCEEDED(g_factory->CreateTextLayout(value.c_str(), static_cast<UINT32>(value.size()),
                                              text_format, 4096.0f, 4096.0f, &layout)) &&
        layout) {
        DWRITE_TEXT_METRICS metrics{};
        if (SUCCEEDED(layout->GetMetrics(&metrics))) {
            size.cx = static_cast<LONG>(std::ceil(metrics.widthIncludingTrailingWhitespace));
            size.cy = static_cast<LONG>(std::ceil(metrics.height));
        }
        layout->Release();
    }
    return size;
}
