#include "text.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>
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

// Measure and layout caches (ported from LightMusic): text_draw/text_measure
// previously created and released an IDWriteTextLayout per call (~460/s at
// 4 Hz repaint). Width stays out of the layout key (integer origin
// compensation at draw time preserves alignment/phase); height stays in.
struct MeasureKey {
    std::wstring face;
    float pixel_size = 0.0f;
    int weight = 400;
    std::wstring text;
    bool operator==(const MeasureKey& o) const
    {
        return weight == o.weight && pixel_size == o.pixel_size && face == o.face &&
               text == o.text;
    }
};
struct MeasureKeyHash {
    size_t operator()(const MeasureKey& k) const
    {
        size_t h = std::hash<std::wstring>()(k.text);
        h ^= std::hash<std::wstring>()(k.face) + 0x9e3779b9u + (h << 6) + (h >> 2);
        h ^= std::hash<float>()(k.pixel_size) + 0x9e3779b9u + (h << 6) + (h >> 2);
        h ^= std::hash<int>()(k.weight) + 0x9e3779b9u + (h << 6) + (h >> 2);
        return h;
    }
};
constexpr size_t kMaxMeasureCache = 8192;
std::unordered_map<MeasureKey, SIZE, MeasureKeyHash> g_measure_cache;

struct LayoutKey {
    std::wstring face;
    float pixel_size = 0.0f;
    int weight = 400;
    int horizontal = 0;
    int vertical = 0;
    int height = 0;
    std::wstring text;
    bool operator==(const LayoutKey& o) const
    {
        return weight == o.weight && pixel_size == o.pixel_size &&
               horizontal == o.horizontal && vertical == o.vertical &&
               height == o.height && face == o.face && text == o.text;
    }
};
struct LayoutKeyHash {
    size_t operator()(const LayoutKey& k) const
    {
        size_t h = std::hash<std::wstring>()(k.text);
        auto mix = [&h](size_t v) { h ^= v + 0x9e3779b9u + (h << 6) + (h >> 2); };
        mix(std::hash<std::wstring>()(k.face));
        mix(std::hash<float>()(k.pixel_size));
        mix(std::hash<int>()(k.weight));
        mix(std::hash<int>()(k.horizontal));
        mix(std::hash<int>()(k.vertical));
        mix(std::hash<int>()(k.height));
        return h;
    }
};
struct LayoutEntry {
    IDWriteTextLayout* layout = nullptr;
    int rel_left = 0;
    int rel_top = 0;
    int rel_right = 0;
    int rel_bottom = 0;
    int created_width = 0;
};
constexpr size_t kMaxLayoutCache = 2048;
std::unordered_map<LayoutKey, LayoutEntry, LayoutKeyHash> g_layout_cache;

template <typename Map>
void evict_some_entries(Map& cache)
{
    size_t index = 0;
    for (auto it = cache.begin(); it != cache.end();) {
        if ((index++ & 3u) == 0)
            it = cache.erase(it);
        else
            ++it;
    }
}

void evict_some_layouts()
{
    size_t index = 0;
    for (auto it = g_layout_cache.begin(); it != g_layout_cache.end();) {
        if ((index++ & 3u) == 0) {
            if (it->second.layout)
                it->second.layout->Release();
            it = g_layout_cache.erase(it);
        } else {
            ++it;
        }
    }
}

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
    for (auto& item : g_layout_cache) {
        if (item.second.layout)
            item.second.layout->Release();
    }
    g_layout_cache.clear();
    g_measure_cache.clear();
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

    LayoutKey key;
    key.face = font.face;
    key.pixel_size = font.pixel_size;
    key.weight = font.weight;
    key.horizontal = static_cast<int>(horizontal);
    key.vertical = static_cast<int>(vertical);
    key.height = layout_height;
    key.text = value;

    auto cached = g_layout_cache.find(key);
    if (cached == g_layout_cache.end()) {
        IDWriteTextLayout* layout = nullptr;
        const HRESULT hr = g_factory->CreateTextLayout(
            value.c_str(), static_cast<UINT32>(value.size()), text_format,
            static_cast<FLOAT>(layout_width), static_cast<FLOAT>(layout_height), &layout);
        if (FAILED(hr) || !layout)
            return;

        DWRITE_TEXT_METRICS metrics{};
        layout->GetMetrics(&metrics);
        LayoutEntry new_entry;
        new_entry.layout = layout;
        new_entry.created_width = layout_width;
        if (metrics.width <= 0.0f || metrics.height <= 0.0f) {
            new_entry.rel_left = 0;
            new_entry.rel_top = 0;
            new_entry.rel_right = layout_width;
            new_entry.rel_bottom = layout_height;
        } else {
            new_entry.rel_left = static_cast<int>(std::floor(metrics.left)) - 3;
            new_entry.rel_top = static_cast<int>(std::floor(metrics.top)) - 3;
            new_entry.rel_right =
                static_cast<int>(std::ceil(metrics.left + metrics.width)) + 3;
            new_entry.rel_bottom =
                static_cast<int>(std::ceil(metrics.top + metrics.height)) + 4;
        }
        if (g_layout_cache.size() >= kMaxLayoutCache)
            evict_some_layouts();
        cached = g_layout_cache.emplace(std::move(key), new_entry).first;
    }

    const LayoutEntry& layout_entry = cached->second;
    // Width compensation: integer origin shift preserving alignment.
    int draw_left = rect.left;
    if (horizontal == DWRITE_TEXT_ALIGNMENT_CENTER)
        draw_left += (layout_width - layout_entry.created_width) / 2;
    else if (horizontal == DWRITE_TEXT_ALIGNMENT_TRAILING)
        draw_left += layout_width - layout_entry.created_width;
    const int draw_top = rect.top;

    int box_left = std::clamp(draw_left + layout_entry.rel_left, 0, canvas_width);
    int box_top = std::clamp(draw_top + layout_entry.rel_top, 0, canvas_height);
    int box_right = std::clamp(draw_left + layout_entry.rel_right, 0, canvas_width);
    int box_bottom = std::clamp(draw_top + layout_entry.rel_bottom, 0, canvas_height);
    if (box_right <= box_left || box_bottom <= box_top)
        return;

    HDC target_dc = target->GetMemoryDC();

    /* Seed the render target with the pixels already on the canvas so
       anti-aliased glyphs blend over existing text and shapes instead of
       erasing them, then copy the glyph box back. No GdiFlush needed: the
       seed BitBlt, glyph draws and copy-back BitBlt are all GDI operations
       on the same DCs, executed in submission order. */
    const int box_width = box_right - box_left;
    const int box_height = box_bottom - box_top;
    BitBlt(target_dc, box_left, box_top, box_width, box_height,
           canvas_dc, box_left, box_top, SRCCOPY);

    BitmapTextRenderer renderer(target, g_rendering_params, color);
    layout_entry.layout->Draw(nullptr, &renderer, static_cast<FLOAT>(draw_left),
                              static_cast<FLOAT>(draw_top));
    BitBlt(canvas_dc, box_left, box_top, box_width, box_height,
           target_dc, box_left, box_top, SRCCOPY);
}

SIZE text_measure(const UiFont& font, const std::wstring& value)
{
    SIZE size{ 0, 0 };
    if (!g_factory || value.empty())
        return size;

    MeasureKey key;
    key.face = font.face;
    key.pixel_size = font.pixel_size;
    key.weight = font.weight;
    key.text = value;
    auto cached = g_measure_cache.find(key);
    if (cached != g_measure_cache.end())
        return cached->second;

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
    if (g_measure_cache.size() >= kMaxMeasureCache)
        evict_some_entries(g_measure_cache);
    g_measure_cache.emplace(std::move(key), size);
    return size;
}
