#include "tray_panel.h"

#include <algorithm>
#include <string>

#include "app_version.h"
#include "format.h"
#include "gfx.h"

namespace {

constexpr wchar_t kTrayPanelClass[] = L"LightAPM.TrayPanel";
constexpr UINT_PTR kTimerPoll = 1;
constexpr UINT_PTR kTimerWatch = 2;

enum PanelHit {
    kHitNone = -1,
    kRowOpen = 1,
    kRowRefresh = 2,
    kRowAdmin = 3,
    kHitOverlay = 10,
    kHitReset = 11,
    kHitConfirmYes = 12,
    kHitConfirmNo = 13,
    kHitSensorInstall = 14,
    kHitScrollbar = 90,
};

struct PanelFonts {
    UiFont title;
    UiFont big;
    UiFont metric;
    UiFont body;
    UiFont body_strong;
    UiFont small;
    UiFont small_bold;
    UiFont button;
    UiFont icons;
    UiFont icons_small;
};

PanelFonts make_panel_fonts(int dpi)
{
    const wchar_t* display = L"Segoe UI Variable Display";
    const wchar_t* body = L"Segoe UI Variable Text";
    PanelFonts f;
    f.title = make_ui_font(15, 600, display, dpi);
    f.big = make_ui_font(26, 600, body, dpi);
    f.metric = make_ui_font(13, 600, body, dpi);
    f.body = make_ui_font(12, 400, body, dpi);
    f.body_strong = make_ui_font(13, 600, body, dpi);
    f.small = make_ui_font(11, 400, body, dpi);
    f.small_bold = make_ui_font(11, 600, body, dpi);
    f.button = make_ui_font(12, 600, body, dpi);
    f.icons = make_icon_font(12, dpi);
    f.icons_small = make_icon_font(10, dpi);
    return f;
}

COLORREF disabled_color(const Theme& t)
{
    return blend_color(t.bg, t.text2, 0.45);
}

COLORREF accent_hover_color(const Theme& t)
{
    return blend_color(t.accent, t.on_accent, 0.14);
}

bool point_in(const RECT& r, POINT pt)
{
    return pt.x >= r.left && pt.x < r.right && pt.y >= r.top && pt.y < r.bottom;
}

struct PanelState {
    HWND hwnd = nullptr;
    Canvas canvas; // reused across paints (was a fresh Canvas per paint)
    Theme theme;
    PanelFonts fonts;
    HICON icon = nullptr;
    int dpi = 96;
    int width = 0;
    int height = 0;
    int content_h = 0;
    int scroll_y = 0;
    int scroll_max = 0;
    TrayPanelState snap;
    int hover = kHitNone;
    int pressed = kHitNone;
    int dragging = kHitNone;
    int scroll_drag_off = 0;
    bool confirm_reset = false;
    bool armed = false;
    bool done = false;
    TrayPanelRow chosen = TrayPanelRow::None;
    TrayPanelCallbacks cb;

    RECT rc_tile{};
    RECT rc_header_title{};
    RECT rc_header_version{};
    RECT rc_header_chip{};
    RECT rc_card{};
    RECT rc_apm_value{};
    RECT rc_apm_label{};
    RECT rc_session{};
    RECT rc_counts{};
    RECT rc_cpu_label{};
    RECT rc_cpu_value{};
    RECT rc_gpu_label{};
    RECT rc_gpu_value{};
    RECT rc_sensor_label{};
    RECT rc_sensor_value{};
    RECT rc_sensor_install{};
    RECT rc_overlay_row{};
    RECT rc_overlay_switch{};
    RECT rc_reset{};
    RECT rc_confirm_yes{};
    RECT rc_confirm_no{};
    RECT rc_rows[3]{};

    int s(int v) const { return MulDiv(v, dpi, 96); }
};

RECT shifted(const PanelState& st, RECT r)
{
    r.top -= st.scroll_y;
    r.bottom -= st.scroll_y;
    return r;
}

bool same_snapshot(const TrayPanelState& a, const TrayPanelState& b)
{
    return a.apm == b.apm && a.session_active == b.session_active &&
           a.chip_kind == b.chip_kind && a.chip_label == b.chip_label &&
           a.session_time == b.session_time && a.keys == b.keys && a.clicks == b.clicks &&
           a.cpu_temp_available == b.cpu_temp_available &&
           a.cpu_temp_deci_c == b.cpu_temp_deci_c &&
           a.gpu_temp_available == b.gpu_temp_available &&
           a.gpu_temp_deci_c == b.gpu_temp_deci_c &&
           a.overlay_visible == b.overlay_visible && a.elevated == b.elevated &&
           a.can_reset == b.can_reset &&
           a.sensor_text == b.sensor_text && a.sensor_kind == b.sensor_kind &&
           a.sensor_installable == b.sensor_installable;
}

bool refresh_snapshot(PanelState& st)
{
    if (!st.cb.snapshot)
        return false;
    TrayPanelState next = st.cb.snapshot();
    if (same_snapshot(st.snap, next))
        return false;
    st.snap = std::move(next);
    if (st.confirm_reset && !st.snap.can_reset)
        st.confirm_reset = false;
    return true;
}

void panel_layout(PanelState& st)
{
    const int pad = st.s(14);
    const int cpad = st.s(12);
    st.width = st.s(324);
    const int cx0 = pad + cpad;
    const int cx1 = st.width - pad - cpad;

    // Header: accent icon tile, wordmark + version, compact status chip.
    const int tile = st.s(32);
    st.rc_tile = RECT{ pad, pad, pad + tile, pad + tile };
    st.rc_header_chip = RECT{ st.width - pad - st.s(72), pad + st.s(4), st.width - pad,
                              pad + st.s(28) };
    const int hx = pad + tile + st.s(10);
    const int hr = st.rc_header_chip.left - st.s(8);
    st.rc_header_title = RECT{ hx, pad, hr, pad + st.s(18) };
    st.rc_header_version = RECT{ hx, pad + st.s(17), hr, pad + st.s(33) };

    // Main readings card: APM + session, CPU/GPU temperature cells, sensor row.
    const int card_top = pad + st.s(32) + st.s(12);
    int y = card_top + cpad;
    st.rc_apm_value = RECT{ cx0, y, cx0 + st.s(132), y + st.s(30) };
    st.rc_apm_label = RECT{ cx0, y + st.s(29), cx0 + st.s(132), y + st.s(44) };
    st.rc_session = RECT{ cx0 + st.s(138), y + st.s(1), cx1, y + st.s(17) };
    st.rc_counts = RECT{ cx0 + st.s(138), y + st.s(20), cx1, y + st.s(36) };
    const int divider_y = y + st.s(50);

    const int ty = divider_y + st.s(10);
    const int cell_w = (cx1 - cx0 - st.s(12)) / 2;
    st.rc_cpu_label = RECT{ cx0, ty, cx0 + cell_w, ty + st.s(16) };
    st.rc_cpu_value = RECT{ cx0, ty + st.s(18), cx0 + cell_w, ty + st.s(38) };
    const int gx = cx0 + cell_w + st.s(12);
    st.rc_gpu_label = RECT{ gx, ty, gx + cell_w, ty + st.s(16) };
    st.rc_gpu_value = RECT{ gx, ty + st.s(18), gx + cell_w, ty + st.s(38) };

    const int sy = ty + st.s(44);
    st.rc_sensor_label = RECT{ cx0, sy, cx0 + st.s(64), sy + st.s(24) };
    st.rc_sensor_value = RECT{ cx0 + st.s(68), sy, cx1, sy + st.s(24) };
    st.rc_sensor_install = RECT{ cx1 - st.s(58), sy + st.s(1), cx1, sy + st.s(23) };

    st.rc_card = RECT{ pad, card_top, st.width - pad, sy + st.s(24) + cpad };

    // Overlay visibility switch.
    const int row_y = st.rc_card.bottom + st.s(10);
    st.rc_overlay_row = RECT{ pad, row_y, st.width - pad, row_y + st.s(36) };
    st.rc_overlay_switch = RECT{ st.width - pad - st.s(12) - st.s(36), row_y + st.s(8),
                                 st.width - pad - st.s(12), row_y + st.s(28) };

    // Reset session with inline confirmation.
    const int reset_y = st.rc_overlay_row.bottom + st.s(8);
    st.rc_reset = RECT{ cx0, reset_y, cx1, reset_y + st.s(32) };
    st.rc_confirm_yes = RECT{ st.rc_reset.right - st.s(126), reset_y + st.s(4),
                              st.rc_reset.right - st.s(66), reset_y + st.s(28) };
    st.rc_confirm_no = RECT{ st.rc_reset.right - st.s(60), reset_y + st.s(4),
                             st.rc_reset.right - st.s(4), reset_y + st.s(28) };

    // Action rows below the controls.
    int ry = st.rc_reset.bottom + st.s(10);
    for (int i = 0; i < 3; ++i) {
        st.rc_rows[i] = RECT{ pad - st.s(4), ry, st.width - pad + st.s(4), ry + st.s(38) };
        ry += st.s(38);
    }
    st.content_h = ry + st.s(10);
    st.height = st.content_h;
    st.scroll_max = 0;
    st.scroll_y = 0;
}

RECT scroll_thumb(const PanelState& st)
{
    const int top = st.s(4);
    const int bottom = st.height - st.s(4);
    int th = static_cast<int>(static_cast<long long>(bottom - top) * st.height /
                              (st.content_h > 0 ? st.content_h : 1));
    if (th < st.s(28))
        th = st.s(28);
    if (th > bottom - top)
        th = bottom - top;
    const int travel = (bottom - top) - th;
    const int ty = top + (st.scroll_max > 0
                              ? static_cast<int>(static_cast<long long>(travel) * st.scroll_y /
                                                 st.scroll_max)
                              : 0);
    return RECT{ st.width - st.s(7), ty, st.width - st.s(3), ty + th };
}

int panel_hit(const PanelState& st, POINT pt)
{
    if (st.scroll_max > 0 && pt.x >= st.width - st.s(10))
        return kHitScrollbar;
    POINT cp{ pt.x, pt.y + st.scroll_y };
    if (st.confirm_reset) {
        if (point_in(st.rc_confirm_yes, cp))
            return kHitConfirmYes;
        if (point_in(st.rc_confirm_no, cp))
            return kHitConfirmNo;
        return kHitNone;
    }
    if (st.snap.sensor_installable && point_in(st.rc_sensor_install, cp))
        return kHitSensorInstall;
    if (point_in(st.rc_overlay_row, cp))
        return kHitOverlay;
    if (st.snap.can_reset && point_in(st.rc_reset, cp))
        return kHitReset;
    if (point_in(st.rc_rows[0], cp))
        return kRowRefresh;
    if (!st.snap.elevated && point_in(st.rc_rows[1], cp))
        return kRowAdmin;
    if (point_in(st.rc_rows[2], cp))
        return kRowOpen;
    return kHitNone;
}

void scroll_set(PanelState& st, int y)
{
    st.scroll_y = std::clamp(y, 0, st.scroll_max);
}

void scroll_drag(PanelState& st, int mouse_y)
{
    const int top = st.s(4);
    const int bottom = st.height - st.s(4);
    const RECT th = scroll_thumb(st);
    const int th_h = th.bottom - th.top;
    const int travel = (bottom - top) - th_h;
    if (travel <= 0 || st.scroll_max <= 0) {
        st.scroll_y = 0;
        return;
    }
    const int ny = std::clamp(mouse_y - st.scroll_drag_off - top, 0, travel);
    st.scroll_y = static_cast<int>(static_cast<long long>(ny) * st.scroll_max / travel);
}

void paint_panel(PanelState& st, HDC target, int w, int h)
{
    const Theme& theme = st.theme;
    const PanelFonts& fonts = st.fonts;
    Canvas& c = st.canvas;
    if (!c.begin(target, w, h, theme.card, st.dpi))
        return;
    auto S = [&c](int v) { return c.s(v); };
    c.boxed(0, 0, w, h, S(12), theme.card, theme.border);

    const RECT tile = shifted(st, st.rc_tile);
    if (st.icon) {
        DrawIconEx(c.dc(), tile.left, tile.top, st.icon, tile.right - tile.left,
                   tile.bottom - tile.top, 0, nullptr, DI_NORMAL);
        c.sync_gdi();
    } else {
        c.round_fill(tile.left, tile.top, tile.right, tile.bottom, S(8), theme.accent);
    }

    c.text(fonts.body_strong, L"LightAPM", shifted(st, st.rc_header_title),
           DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX, theme.text);
    c.text(fonts.small, L"v" LIGHTAPM_VERSION_WIDE, shifted(st, st.rc_header_version),
           DT_LEFT | DT_NOPREFIX, theme.text2);

    const RECT chip = shifted(st, st.rc_header_chip);
    const int kind = st.snap.chip_kind;
    const COLORREF chip_bg =
        kind == 1 ? blend_color(theme.card, theme.accent, theme.dark ? 0.24 : 0.14)
                  : kind == 2 ? blend_color(theme.card, theme.warn, theme.dark ? 0.22 : 0.16)
                              : blend_color(theme.card, theme.text, theme.dark ? 0.10 : 0.06);
    const COLORREF chip_fg = kind == 1 ? theme.accent : kind == 2 ? theme.warn : theme.text2;
    c.round_fill(chip.left, chip.top, chip.right, chip.bottom, (chip.bottom - chip.top) / 2,
                 chip_bg);
    c.text(fonts.small_bold, st.snap.chip_label, chip, DT_CENTER | DT_NOPREFIX, chip_fg);

    // Main readings card.
    const RECT card = shifted(st, st.rc_card);
    c.boxed(card.left, card.top, card.right, card.bottom, S(8), theme.bg, theme.border);

    c.text(fonts.big, std::to_wstring(st.snap.apm), shifted(st, st.rc_apm_value),
           DT_LEFT | DT_NOPREFIX, kind == 2 ? theme.warn : theme.accent);
    c.text(fonts.small, L"APM", shifted(st, st.rc_apm_label), DT_LEFT | DT_NOPREFIX, theme.text2);
    c.text(fonts.small_bold, L"Session " + st.snap.session_time, shifted(st, st.rc_session),
           DT_RIGHT | DT_END_ELLIPSIS | DT_NOPREFIX, theme.text);
    c.text(fonts.small,
           format_with_commas(st.snap.keys) + L" keys  \u00B7  " +
               format_with_commas(st.snap.clicks) + L" clicks",
           shifted(st, st.rc_counts), DT_RIGHT | DT_END_ELLIPSIS | DT_NOPREFIX, theme.text2);

    const RECT cpu_l = shifted(st, st.rc_cpu_label);
    const RECT cpu_v = shifted(st, st.rc_cpu_value);
    const int div_y = cpu_l.top - S(8);
    c.round_fill(cpu_l.left - S(2), div_y, cpu_v.right + S(2), div_y + 1, 0, theme.border);
    c.text(fonts.small, L"CPU temp", cpu_l, DT_LEFT | DT_NOPREFIX, theme.text2);
    c.text(fonts.metric,
           st.snap.cpu_temp_available ? format_temperature(st.snap.cpu_temp_deci_c) : L"--",
           cpu_v, DT_LEFT | DT_NOPREFIX,
           st.snap.cpu_temp_available ? theme.accent : theme.text2);
    c.text(fonts.small, L"GPU temp", shifted(st, st.rc_gpu_label), DT_LEFT | DT_NOPREFIX,
           theme.text2);
    c.text(fonts.metric,
           st.snap.gpu_temp_available ? format_temperature(st.snap.gpu_temp_deci_c) : L"--",
           shifted(st, st.rc_gpu_value), DT_LEFT | DT_NOPREFIX,
           st.snap.gpu_temp_available ? theme.accent : theme.text2);

    // CPU sensor status row (with an inline Install pill when PawnIO is missing).
    c.text(fonts.small, L"CPU sensor", shifted(st, st.rc_sensor_label), DT_LEFT | DT_NOPREFIX,
           theme.text2);
    const COLORREF sensor_col = st.snap.sensor_kind == 1
                                    ? theme.accent
                                    : (st.snap.sensor_kind == 2 ? theme.warn : theme.text2);
    RECT sensor_val = shifted(st, st.rc_sensor_value);
    if (st.snap.sensor_installable)
        sensor_val.right = shifted(st, st.rc_sensor_install).left - S(6);
    c.text(fonts.small_bold, st.snap.sensor_text, sensor_val,
           DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX, sensor_col);
    if (st.snap.sensor_installable) {
        const RECT pill = shifted(st, st.rc_sensor_install);
        const bool hot = st.hover == kHitSensorInstall || st.pressed == kHitSensorInstall;
        c.round_fill(pill.left, pill.top, pill.right, pill.bottom, (pill.bottom - pill.top) / 2,
                     hot ? accent_hover_color(theme) : theme.accent);
        c.text(fonts.small_bold, L"Install", pill, DT_CENTER | DT_NOPREFIX, theme.on_accent);
    }

    // Overlay visibility switch row.
    {
        const RECT row = shifted(st, st.rc_overlay_row);
        const bool hot = st.hover == kHitOverlay;
        c.boxed(row.left, row.top, row.right, row.bottom, S(6),
                hot ? theme.hover : theme.bg, theme.border);
        c.text(fonts.body, L"Show overlay",
               RECT{ row.left + S(12), row.top, st.rc_overlay_switch.left - S(8), row.bottom },
               DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX, theme.text);
        const RECT sw = shifted(st, st.rc_overlay_switch);
        const bool on = st.snap.overlay_visible;
        const int rad = (sw.bottom - sw.top) / 2;
        c.boxed(sw.left, sw.top, sw.right, sw.bottom, rad,
                on ? theme.accent : theme.control, on ? theme.accent : theme.track);
        const int knob = (sw.bottom - sw.top) - S(6);
        const int ky = sw.top + S(3);
        const int kx = on ? sw.right - S(3) - knob : sw.left + S(3);
        c.round_fill(kx, ky, kx + knob, ky + knob, knob / 2,
                     on ? theme.on_accent : theme.text2);
    }

    // Reset session button; transforms inline into "Are you sure? [Yes] [No]".
    const RECT rb = shifted(st, st.rc_reset);
    if (st.confirm_reset) {
        c.boxed(rb.left, rb.top, rb.right, rb.bottom, S(6), theme.control, theme.border);
        const RECT yes = shifted(st, st.rc_confirm_yes);
        const RECT no = shifted(st, st.rc_confirm_no);
        c.text(fonts.body, L"Are you sure?",
               RECT{ rb.left + S(10), rb.top, yes.left - S(4), rb.bottom },
               DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX, theme.text);
        const bool yes_hot = st.hover == kHitConfirmYes || st.pressed == kHitConfirmYes;
        c.round_fill(yes.left, yes.top, yes.right, yes.bottom, S(5),
                     yes_hot ? accent_hover_color(theme) : theme.accent);
        c.text(fonts.button, L"Yes", yes, DT_CENTER | DT_NOPREFIX, theme.on_accent);
        const bool no_hot = st.hover == kHitConfirmNo || st.pressed == kHitConfirmNo;
        c.boxed(no.left, no.top, no.right, no.bottom, S(5),
                no_hot ? theme.hover : theme.bg, no_hot ? theme.accent : theme.border);
        c.text(fonts.button, L"No", no, DT_CENTER | DT_NOPREFIX, theme.text);
    } else {
        const bool enabled = st.snap.can_reset;
        const bool hot = enabled && st.hover == kHitReset;
        const bool down = enabled && st.pressed == kHitReset;
        c.boxed(rb.left, rb.top, rb.right, rb.bottom, S(6),
                !enabled ? theme.control : (down ? theme.pressed : (hot ? theme.hover : theme.bg)),
                theme.border);
        c.text(fonts.button, L"Reset session", rb, DT_CENTER | DT_NOPREFIX,
               enabled ? theme.text : disabled_color(theme));
    }

    // Action rows. Suite-wide tray-panel rule: bottom row is always "Open Light<app>".
    static const wchar_t* const kRowLabels[3] = {
        L"Refresh", L"Run as administrator", L"Open LightAPM" };
    static const wchar_t* const kRowGlyphs[3] = { L"\uE72C", L"\uE7EF", L"\uE8A7" };
    const int row_ids[3] = { kRowRefresh, kRowAdmin, kRowOpen };
    for (int i = 0; i < 3; ++i) {
        const RECT r = shifted(st, st.rc_rows[i]);
        const bool admin_status = i == 1 && st.snap.elevated;
        const bool hot = !admin_status && st.hover == row_ids[i];
        if (hot) {
            c.round_fill(r.left, r.top + S(1), r.right, r.bottom - S(1), S(6), theme.hover);
        }
        const wchar_t* label = admin_status ? L"Running as administrator" : kRowLabels[i];
        const wchar_t* glyph = admin_status ? L"\uE73E" : kRowGlyphs[i];
        c.text(fonts.icons, glyph,
               RECT{ r.left + S(10), r.top, r.left + S(34), r.bottom }, DT_CENTER | DT_NOPREFIX,
               admin_status ? theme.accent : theme.text2);
        c.text(fonts.body, label,
               RECT{ r.left + S(40), r.top, r.right - S(10), r.bottom },
               DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX, theme.text);
    }

    // Thin scrollbar only when the work area clamps the panel height.
    if (st.scroll_max > 0) {
        c.round_fill(w - S(6), S(4), w - S(2), h - S(4), S(2),
                     blend_color(theme.card, theme.border, 0.6));
        const RECT th = scroll_thumb(st);
        c.round_fill(th.left, th.top, th.right, th.bottom, S(2),
                     blend_color(theme.text2, theme.card, 0.35));
    }
    c.end(0, 0);
}

void close_panel(PanelState& st)
{
    if (st.done)
        return;
    st.done = true;
    if (st.hwnd)
        PostMessageW(st.hwnd, WM_CLOSE, 0, 0);
}

void activate_hit(PanelState& st, int hit)
{
    switch (hit) {
    case kHitOverlay:
        if (st.cb.toggle_overlay)
            st.cb.toggle_overlay();
        break;
    case kHitReset:
        if (st.snap.can_reset)
            st.confirm_reset = true;
        break;
    case kHitSensorInstall:
        if (st.snap.sensor_installable && st.cb.install_sensor)
            st.cb.install_sensor();
        break;
    case kRowOpen:
        st.chosen = TrayPanelRow::Open;
        st.done = true;
        PostMessageW(st.hwnd, WM_CLOSE, 0, 0);
        return;
    case kRowRefresh:
        if (st.cb.refresh)
            st.cb.refresh();
        break;
    case kRowAdmin:
        if (!st.snap.elevated && st.cb.run_as_admin) {
            st.cb.run_as_admin();
            close_panel(st);
        }
        return;
    default:
        return;
    }
    refresh_snapshot(st);
    if (st.hwnd)
        InvalidateRect(st.hwnd, nullptr, FALSE);
}

LRESULT CALLBACK panel_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    PanelState* st = reinterpret_cast<PanelState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lparam);
        st = static_cast<PanelState*>(cs->lpCreateParams);
        st->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        return TRUE;
    }
    if (!st)
        return DefWindowProcW(hwnd, msg, wparam, lparam);

    switch (msg) {
    case WM_NCHITTEST:
        return HTCLIENT;
    case WM_SETCURSOR:
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        return TRUE;
    case WM_ERASEBKGND:
        return 1;
    case WM_ACTIVATE:
        if (st->armed && LOWORD(wparam) == WA_INACTIVE && !st->done) {
            st->done = true;
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (st->armed && !st->done && reinterpret_cast<HWND>(lparam) != hwnd) {
            st->done = true;
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
        }
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        paint_panel(*st, dc, rc.right - rc.left, rc.bottom - rc.top);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_PRINT:
    case WM_PRINTCLIENT: {
        RECT rc{};
        GetClientRect(hwnd, &rc);
        paint_panel(*st, reinterpret_cast<HDC>(wparam), rc.right - rc.left, rc.bottom - rc.top);
        return 0;
    }
    case WM_MOUSEMOVE: {
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        POINT pt{ static_cast<short>(LOWORD(lparam)), static_cast<short>(HIWORD(lparam)) };
        if (st->dragging == kHitScrollbar) {
            scroll_drag(*st, pt.y);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        const int hit = panel_hit(*st, pt);
        if (hit != st->hover) {
            st->hover = hit;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONDOWN: {
        POINT pt{ static_cast<short>(LOWORD(lparam)), static_cast<short>(HIWORD(lparam)) };
        const int hit = panel_hit(*st, pt);
        if (st->confirm_reset) {
            st->pressed = hit;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (hit == kHitScrollbar) {
            const RECT th = scroll_thumb(*st);
            if (point_in(th, pt)) {
                st->scroll_drag_off = pt.y - th.top;
            } else {
                st->scroll_drag_off = (th.bottom - th.top) / 2;
                scroll_drag(*st, pt.y);
            }
            st->dragging = kHitScrollbar;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        st->pressed = hit;
        if (hit != kHitNone)
            InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_LBUTTONUP: {
        POINT pt{ static_cast<short>(LOWORD(lparam)), static_cast<short>(HIWORD(lparam)) };
        RECT cr{};
        GetClientRect(hwnd, &cr);
        if (!point_in(cr, pt)) {
            close_panel(*st);
            return 0;
        }
        if (st->dragging == kHitScrollbar) {
            st->dragging = kHitNone;
            return 0;
        }
        const int hit = panel_hit(*st, pt);
        const int pressed = st->pressed;
        st->pressed = kHitNone;
        if (st->confirm_reset) {
            const bool yes = hit == kHitConfirmYes;
            st->confirm_reset = false;
            if (yes && st->cb.reset_session)
                st->cb.reset_session();
            refresh_snapshot(*st);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (hit != kHitNone && hit == pressed) {
            activate_hit(*st, hit);
        } else {
            st->hover = hit;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_RBUTTONUP:
    case WM_MBUTTONUP: {
        POINT pt{ static_cast<short>(LOWORD(lparam)), static_cast<short>(HIWORD(lparam)) };
        RECT cr{};
        GetClientRect(hwnd, &cr);
        if (!point_in(cr, pt))
            close_panel(*st);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        POINT pt{ static_cast<short>(LOWORD(lparam)), static_cast<short>(HIWORD(lparam)) };
        ScreenToClient(hwnd, &pt);
        const int delta = GET_WHEEL_DELTA_WPARAM(wparam);
        if (st->confirm_reset)
            return 0;
        if (st->scroll_max > 0) {
            scroll_set(*st, st->scroll_y + (delta > 0 ? -st->s(48) : st->s(48)));
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_TIMER:
        if (wparam == kTimerPoll) {
            if (refresh_snapshot(*st))
                InvalidateRect(hwnd, nullptr, FALSE);
        } else if (wparam == kTimerWatch) {
            if (st->armed && !st->done && GetForegroundWindow() != hwnd &&
                GetCapture() != hwnd) {
                st->done = true;
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
            }
        }
        return 0;
    case WM_KEYDOWN:
        if (wparam == VK_ESCAPE) {
            if (st->confirm_reset) {
                st->confirm_reset = false;
                InvalidateRect(hwnd, nullptr, FALSE);
            } else {
                st->done = true;
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
            }
        } else if (st->scroll_max > 0) {
            if (wparam == VK_UP || wparam == VK_PRIOR)
                scroll_set(*st, st->scroll_y - (wparam == VK_PRIOR ? st->s(200) : st->s(48)));
            else if (wparam == VK_DOWN || wparam == VK_NEXT)
                scroll_set(*st, st->scroll_y + (wparam == VK_NEXT ? st->s(200) : st->s(48)));
            else if (wparam == VK_HOME)
                scroll_set(*st, 0);
            else if (wparam == VK_END)
                scroll_set(*st, st->scroll_max);
            else
                return 0;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_CLOSE:
        st->done = true;
        ReleaseCapture();
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, kTimerPoll);
        KillTimer(hwnd, kTimerWatch);
        st->done = true;
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

bool register_panel_class()
{
    static bool registered = false;
    if (registered)
        return true;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = panel_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kTrayPanelClass;
    if (!RegisterClassExW(&wc))
        return false;
    registered = true;
    return true;
}

} // namespace

TrayPanelRow show_tray_panel(const Theme& theme, HICON icon, int dpi,
                             const TrayPanelCallbacks& callbacks)
{
    static bool open = false;
    if (open || !callbacks.snapshot)
        return TrayPanelRow::None;
    if (!register_panel_class())
        return TrayPanelRow::None;

    PanelState st;
    st.theme = theme;
    st.icon = icon;
    st.dpi = dpi > 0 ? dpi : 96;
    st.fonts = make_panel_fonts(st.dpi);
    st.cb = callbacks;
    st.hover = kHitNone;
    st.pressed = kHitNone;
    st.dragging = kHitNone;
    panel_layout(st);
    st.snap = st.cb.snapshot();

    POINT anchor{};
    GetCursorPos(&anchor);
    RECT work{};
    HMONITOR mon = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, &mi)) {
        work = mi.rcWork;
    } else if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) {
        work = RECT{ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    }
    int max_h = (work.bottom - work.top) - st.s(24);
    if (max_h < st.s(200))
        max_h = work.bottom - work.top;
    if (st.height > max_h) {
        st.height = max_h;
        st.scroll_max = st.content_h - st.height;
        st.scroll_y = 0;
    }

    HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, kTrayPanelClass, L"LightAPM",
                                WS_POPUP | WS_CLIPCHILDREN, 0, 0, st.width, st.height, nullptr,
                                nullptr, GetModuleHandleW(nullptr), &st);
    if (!hwnd)
        return TrayPanelRow::None;
    open = true;
    apply_window_theme(hwnd, theme);
    if (HRGN rgn = CreateRoundRectRgn(0, 0, st.width + 1, st.height + 1, st.s(24), st.s(24)))
        SetWindowRgn(hwnd, rgn, TRUE);

    const int margin = st.s(8);
    int x = work.right - st.width - margin;
    int y = work.bottom - st.height - margin;
    if (x < work.left)
        x = work.left;
    if (x + st.width > work.right)
        x = work.right - st.width;
    if (y < work.top)
        y = work.top;
    if (y + st.height > work.bottom)
        y = work.bottom - st.height;

    SetWindowPos(hwnd, HWND_TOPMOST, x, y, st.width, st.height, SWP_SHOWWINDOW);
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);
    SetCapture(hwnd);
    st.armed = true;
    SetTimer(hwnd, kTimerPoll, 200, nullptr);
    SetTimer(hwnd, kTimerWatch, 200, nullptr);
    InvalidateRect(hwnd, nullptr, FALSE);
    UpdateWindow(hwnd);

    MSG msg{};
    bool saw_quit = false;
    UINT quit_code = 0;
    while (!st.done) {
        const BOOL got = GetMessageW(&msg, nullptr, 0, 0);
        if (got <= 0) {
            if (got == 0) {
                saw_quit = true;
                quit_code = static_cast<UINT>(msg.wParam);
            }
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    ReleaseCapture();
    if (IsWindow(hwnd))
        DestroyWindow(hwnd);
    open = false;
    if (saw_quit)
        PostQuitMessage(static_cast<int>(quit_code));
    return st.chosen;
}
