#include <cstdio>
#include <ctime>
#include <string>
#include <vector>

#include "apm_engine.h"
#include "format.h"
#include "fps_ring.h"
#include "input_filter.h"
#include "session.h"
#include "settings.h"

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        ++g_checks;                                                          \
        if (!(cond)) {                                                       \
            ++g_failures;                                                    \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
        }                                                                    \
    } while (0)

static void test_engine_empty_state()
{
    ApmEngine engine;
    engine.advance(5000);
    ApmStats stats = engine.stats();
    CHECK(stats.current_apm == 0);
    CHECK(stats.keys_in_window == 0);
    CHECK(stats.clicks_in_window == 0);
    CHECK(stats.peak_apm == 0);
    CHECK(stats.average_apm == 0);
    CHECK(stats.total_keys == 0);
    CHECK(stats.total_clicks == 0);
    CHECK(stats.elapsed_ms == 5000);
}

static void test_engine_single_press_decays()
{
    ApmEngine engine;
    engine.record(ActionKind::Key, 0);
    ApmStats stats = engine.stats();
    CHECK(stats.current_apm == 10);
    CHECK(stats.peak_apm == 10);
    CHECK(stats.keys_in_window == 1);
    CHECK(stats.total_keys == 1);

    engine.advance(6000); // one time constant (6 s)
    stats = engine.stats();
    CHECK(stats.current_apm == 4); // 10 * e^-1 = 3.68
    CHECK(stats.peak_apm == 10);
    CHECK(stats.keys_in_window == 1);

    engine.advance(12000);
    CHECK(engine.stats().current_apm == 1); // 10 * e^-2 = 1.35
    engine.advance(30000);
    CHECK(engine.stats().current_apm == 0);

    engine.advance(60000);
    stats = engine.stats();
    CHECK(stats.current_apm == 0);
    CHECK(stats.keys_in_window == 0);
    CHECK(stats.peak_apm == 10);
    CHECK(stats.average_apm == 1);
    CHECK(stats.total_keys == 1);
}

static void test_engine_counts_and_totals()
{
    ApmEngine engine;
    engine.record(ActionKind::Key, 100);
    engine.record(ActionKind::Key, 110);
    engine.record(ActionKind::Click, 120);
    engine.advance(200);

    ApmStats stats = engine.stats();
    CHECK(stats.current_apm == 30);
    CHECK(stats.keys_in_window == 2);
    CHECK(stats.clicks_in_window == 1);
    CHECK(stats.total_keys == 2);
    CHECK(stats.total_clicks == 1);
    CHECK(stats.peak_apm == 30);
    CHECK(stats.elapsed_ms == 200);
    CHECK(stats.average_apm == 900);
}

static void test_engine_window_expiry()
{
    ApmEngine engine(1000);
    engine.record(ActionKind::Key, 100);
    engine.record(ActionKind::Click, 200);
    engine.record(ActionKind::Key, 500);
    engine.record(ActionKind::Click, 999);
    CHECK(engine.stats().keys_in_window == 2);
    CHECK(engine.stats().clicks_in_window == 2);

    engine.advance(1099);
    CHECK(engine.stats().keys_in_window == 2);
    CHECK(engine.stats().clicks_in_window == 2);

    engine.advance(1100);
    ApmStats stats = engine.stats();
    CHECK(stats.keys_in_window == 1);
    CHECK(stats.clicks_in_window == 2);

    engine.advance(1199);
    CHECK(engine.stats().keys_in_window == 1);
    CHECK(engine.stats().clicks_in_window == 2);

    engine.advance(1200);
    stats = engine.stats();
    CHECK(stats.keys_in_window == 1);
    CHECK(stats.clicks_in_window == 1);

    engine.advance(1500);
    stats = engine.stats();
    CHECK(stats.keys_in_window == 0);
    CHECK(stats.clicks_in_window == 1);

    engine.advance(1999);
    stats = engine.stats();
    CHECK(stats.current_apm == 0);
    CHECK(stats.keys_in_window == 0);
    CHECK(stats.clicks_in_window == 0);
    CHECK(stats.peak_apm >= 30 && stats.peak_apm <= 40);
    CHECK(stats.total_keys == 2);
    CHECK(stats.total_clicks == 2);
}

static void test_engine_peak_and_average()
{
    ApmEngine engine;
    for (int i = 0; i < 10; ++i)
        engine.record(ActionKind::Key, 0);
    CHECK(engine.stats().current_apm == 100);
    CHECK(engine.stats().peak_apm == 100);

    engine.advance(1000);
    CHECK(engine.stats().current_apm >= 80 && engine.stats().current_apm <= 90);
    CHECK(engine.stats().peak_apm == 100);

    engine.advance(60000);
    ApmStats stats = engine.stats();
    CHECK(stats.current_apm == 0);
    CHECK(stats.peak_apm == 100);
    CHECK(stats.average_apm == 10);

    for (int i = 0; i < 20; ++i)
        engine.record(ActionKind::Click, 60000);
    stats = engine.stats();
    CHECK(stats.current_apm == 200);
    CHECK(stats.peak_apm == 200);

    engine.advance(120000);
    stats = engine.stats();
    CHECK(stats.current_apm == 0);
    CHECK(stats.peak_apm == 200);
    CHECK(stats.average_apm == 15);
    CHECK(stats.total_keys == 10);
    CHECK(stats.total_clicks == 20);
}

static void test_engine_sustained_rate()
{
    ApmEngine engine;
    for (int t = 0; t < 60000; t += 100)
        engine.record(ActionKind::Key, t);
    ApmStats stats = engine.stats();
    CHECK(stats.current_apm >= 590 && stats.current_apm <= 605);
    CHECK(stats.total_keys == 600);

    engine.advance(59900 + 6000);
    const int decayed = engine.stats().current_apm;
    CHECK(decayed >= 200 && decayed <= 240);
}

static void test_engine_monotonic_time()
{
    ApmEngine engine(1000);
    engine.record(ActionKind::Key, 500);
    engine.record(ActionKind::Click, 100);
    ApmStats stats = engine.stats();
    CHECK(engine.now_ms() == 500);
    CHECK(stats.current_apm == 20);
    CHECK(stats.elapsed_ms == 500);
    CHECK(stats.keys_in_window == 1);
    CHECK(stats.clicks_in_window == 1);

    engine.advance(100);
    CHECK(engine.now_ms() == 500);

    engine.advance(1500);
    CHECK(engine.stats().current_apm == 0);
    CHECK(engine.stats().keys_in_window == 0);
    CHECK(engine.stats().clicks_in_window == 0);
}

static void test_engine_event_capacity()
{
    ApmEngine engine(60000, 3);
    for (int i = 0; i < 5; ++i)
        engine.record(ActionKind::Key, 0);
    ApmStats stats = engine.stats();
    CHECK(stats.current_apm == 30);
    CHECK(stats.keys_in_window == 3);
    CHECK(stats.total_keys == 5);
    CHECK(stats.peak_apm == 30);
}

static void test_engine_samples()
{
    ApmEngine engine;
    engine.advance(1000);
    CHECK(engine.samples().size() == 1);
    CHECK(engine.samples().front() == 0);

    engine.record(ActionKind::Key, 1500);
    engine.advance(2000);
    CHECK(engine.samples().size() == 2);
    CHECK(engine.samples().back() == 9); // 10 * e^(-500/6000)

    engine.advance(2500);
    CHECK(engine.samples().size() == 2);

    engine.advance(3500);
    CHECK(engine.samples().size() == 3);
    CHECK(engine.samples().back() == 7); // 10 * e^(-2000/6000)

    engine.advance(5000);
    CHECK(engine.samples().size() == 5);
    CHECK(engine.samples().back() == 6); // 10 * e^(-3500/6000)

    engine.reset();
    engine.advance(1000000);
    CHECK(engine.samples().size() == ApmEngine::kDefaultMaxSamples);
    CHECK(engine.samples().back() == 0);
    engine.advance(1001000);
    CHECK(engine.samples().size() == ApmEngine::kDefaultMaxSamples);
}

static void test_engine_reset()
{
    ApmEngine engine;
    engine.record(ActionKind::Key, 100);
    engine.record(ActionKind::Click, 200);
    engine.advance(3000);
    engine.reset();

    ApmStats stats = engine.stats();
    CHECK(engine.now_ms() == 0);
    CHECK(engine.samples().empty());
    CHECK(stats.current_apm == 0);
    CHECK(stats.peak_apm == 0);
    CHECK(stats.average_apm == 0);
    CHECK(stats.total_keys == 0);
    CHECK(stats.total_clicks == 0);
    CHECK(stats.elapsed_ms == 0);
}

static void test_key_edge_filter()
{
    KeyEdgeFilter filter;
    CHECK(filter.press('A'));
    CHECK(!filter.press('A')); // OS auto-repeat while held
    CHECK(!filter.press('A'));
    CHECK(filter.press('B'));
    filter.release('A');
    CHECK(filter.press('A'));
    CHECK(!filter.press('B'));
    filter.release('B');
    CHECK(filter.press('B'));
    CHECK(!filter.press(0x1FF));
    filter.release(0x1FF);
    CHECK(!filter.press(0x1FF));
    filter.reset();
    CHECK(filter.press('A'));
    CHECK(filter.press('B'));
}

static void test_format_helpers()
{
    CHECK(format_with_commas(0) == L"0");
    CHECK(format_with_commas(999) == L"999");
    CHECK(format_with_commas(1000) == L"1,000");
    CHECK(format_with_commas(1234567) == L"1,234,567");
    CHECK(format_with_commas(-1234) == L"-1,234");

    CHECK(format_duration(0) == L"0:00");
    CHECK(format_duration(59999) == L"0:59");
    CHECK(format_duration(60000) == L"1:00");
    CHECK(format_duration(3599999) == L"59:59");
    CHECK(format_duration(3600000) == L"1:00:00");
    CHECK(format_duration(3723000) == L"1:02:03");
}

static void test_settings_parse_and_clamp()
{
    AppSettings defaults = settings_from_text("");
    CHECK(defaults.count_keyboard);
    CHECK(defaults.count_mouse);
    CHECK(defaults.ignore_injected);
    CHECK(defaults.overlay_visible);
    CHECK(!defaults.overlay_click_through);
    CHECK(defaults.overlay_show_breakdown);
    CHECK(!defaults.overlay_show_fps);
    CHECK(defaults.overlay_opacity == 85);
    CHECK(defaults.overlay_scale == 100);
    CHECK(defaults.overlay_anchor == kOverlayAnchorTopRight);
    CHECK(!overlay_position_is_set(defaults));

    const std::string text =
        "# comment\r\n"
        "theme=dark\r\n"
        "count_keyboard=0\r\n"
        "count_mouse=true\r\n"
        "ignore_injected=false\r\n"
        "overlay_visible=0\r\n"
        "overlay_click_through=1\r\n"
        "overlay_show_breakdown=0\r\n"
        "overlay_show_fps=1\r\n"
        "overlay_opacity=5\r\n"
        "overlay_scale=999\r\n"
        "overlay_anchor=7\r\n"
        "overlay_x=120\r\n"
        "overlay_y=not-a-number\r\n"
        "unknown_key=whatever\r\n";
    AppSettings parsed = settings_from_text(text);
    CHECK(!parsed.count_keyboard);
    CHECK(parsed.count_mouse);
    CHECK(!parsed.ignore_injected);
    CHECK(!parsed.overlay_visible);
    CHECK(parsed.overlay_click_through);
    CHECK(!parsed.overlay_show_breakdown);
    CHECK(parsed.overlay_show_fps);
    CHECK(parsed.overlay_opacity == kOverlayOpacityMin);
    CHECK(parsed.overlay_scale == kOverlayScaleMax);
    CHECK(parsed.overlay_anchor == kOverlayAnchorBottomRight);
    CHECK(!overlay_position_is_set(parsed));

    AppSettings with_position = defaults;
    with_position.overlay_anchor = kOverlayAnchorFree;
    with_position.overlay_x = 42;
    with_position.overlay_y = -7;
    std::string formatted = settings_to_text(with_position);
    AppSettings reparsed = settings_from_text(formatted);
    CHECK(overlay_position_is_set(reparsed));
    CHECK(reparsed.overlay_x == 42);
    CHECK(reparsed.overlay_y == -7);

    /* Legacy config without overlay_anchor keeps the saved free position. */
    const std::string legacy = "overlay_x=120\noverlay_y=80\n";
    AppSettings legacy_settings = settings_from_text(legacy);
    CHECK(legacy_settings.overlay_anchor == kOverlayAnchorFree);
    CHECK(legacy_settings.overlay_x == 120);
    CHECK(legacy_settings.overlay_y == 80);

    AppSettings full = parsed;
    full.overlay_anchor = kOverlayAnchorFree;
    full.overlay_x = 10;
    full.overlay_y = 20;
    AppSettings roundtrip = settings_from_text(settings_to_text(full));
    CHECK(roundtrip.count_keyboard == full.count_keyboard);
    CHECK(roundtrip.count_mouse == full.count_mouse);
    CHECK(roundtrip.ignore_injected == full.ignore_injected);
    CHECK(roundtrip.overlay_visible == full.overlay_visible);
    CHECK(roundtrip.overlay_click_through == full.overlay_click_through);
    CHECK(roundtrip.overlay_show_breakdown == full.overlay_show_breakdown);
    CHECK(roundtrip.overlay_show_fps == full.overlay_show_fps);
    CHECK(roundtrip.overlay_opacity == full.overlay_opacity);
    CHECK(roundtrip.overlay_scale == full.overlay_scale);
    CHECK(roundtrip.overlay_anchor == full.overlay_anchor);
    CHECK(roundtrip.overlay_x == full.overlay_x);
    CHECK(roundtrip.overlay_y == full.overlay_y);

    AppSettings anchored = defaults;
    anchored.overlay_anchor = kOverlayAnchorBottomLeft;
    anchored.overlay_x = 5;
    anchored.overlay_y = 6;
    AppSettings anchored_roundtrip = settings_from_text(settings_to_text(anchored));
    CHECK(anchored_roundtrip.overlay_anchor == kOverlayAnchorBottomLeft);
    CHECK(!overlay_position_is_set(anchored_roundtrip));
}

static void test_history_text()
{
    SessionRecord record;
    CHECK(!history_line_parse("1,2,3", record));
    CHECK(!history_line_parse("1,2,3,4,5,6,7,8,9,10", record));
    CHECK(!history_line_parse("1,2,-3,4,5,6", record));
    CHECK(!history_line_parse("1,2,3,4,5,x", record));
    CHECK(!history_line_parse("1,2,3,4,5,6x", record));
    CHECK(!history_line_parse("1,2,3,4,5,6,app,-1", record));
    CHECK(!history_line_parse("1,2,3,4,5,6,app,10,-1", record));
    CHECK(!history_line_parse("1,2,3,4,5,6,app,10,x", record));

    SessionRecord old_row;
    CHECK(history_line_parse("1790000000,185000,1234,567,145,62", old_row));
    CHECK(old_row.start_unix == 1790000000);
    CHECK(old_row.app.empty());
    CHECK(old_row.peak_10s_apm == 0);
    CHECK(old_row.peak_60s_apm == 0);

    SessionRecord app_row;
    CHECK(history_line_parse("1790000000,185000,1234,567,145,62,dota2.exe", app_row));
    CHECK(app_row.app == "dota2.exe");
    CHECK(app_row.peak_10s_apm == 0);
    CHECK(app_row.peak_60s_apm == 0);

    SessionRecord sustained_row;
    CHECK(history_line_parse("1790000000,185000,1234,567,145,62,dota2.exe,133", sustained_row));
    CHECK(sustained_row.peak_10s_apm == 133);
    CHECK(sustained_row.peak_60s_apm == 0);

    SessionRecord valid;
    valid.start_unix = 1790000000;
    valid.duration_ms = 185000;
    valid.keys = 1234;
    valid.clicks = 567;
    valid.peak_apm = 145;
    valid.average_apm = 62;
    valid.app = "dota2.exe";
    valid.peak_10s_apm = 120;
    valid.peak_60s_apm = 80;

    const std::string line = history_line_format(valid);
    CHECK(line == "1790000000,185000,1234,567,145,62,dota2.exe,120,80");
    SessionRecord parsed;
    CHECK(history_line_parse(line, parsed));
    CHECK(parsed.start_unix == valid.start_unix);
    CHECK(parsed.duration_ms == valid.duration_ms);
    CHECK(parsed.keys == valid.keys);
    CHECK(parsed.clicks == valid.clicks);
    CHECK(parsed.peak_apm == valid.peak_apm);
    CHECK(parsed.average_apm == valid.average_apm);
    CHECK(parsed.app == valid.app);
    CHECK(parsed.peak_10s_apm == valid.peak_10s_apm);
    CHECK(parsed.peak_60s_apm == valid.peak_60s_apm);

    SessionRecord dirty = valid;
    dirty.app = "C:\\Games\\a,b\nc.exe";
    const std::string dirty_line = history_line_format(dirty);
    CHECK(dirty_line == "1790000000,185000,1234,567,145,62,a_b_c.exe,120,80");
    SessionRecord dirty_parsed;
    CHECK(history_line_parse(dirty_line, dirty_parsed));
    CHECK(dirty_parsed.app == "a_b_c.exe");

    std::string text = "1790000000,185000,1234,567,145,62\n" +
                       history_line_format(valid) + "\n";
    std::vector<SessionRecord> mixed = history_from_text(text);
    CHECK(mixed.size() == 2);
    CHECK(mixed[0].app.empty());
    CHECK(mixed[1].app == "dota2.exe");

    text.clear();
    std::vector<SessionRecord> expected;
    for (int i = 0; i < 120; ++i) {
        SessionRecord r = valid;
        r.start_unix += i;
        r.duration_ms += i;
        r.keys += i;
        r.clicks += i;
        r.peak_apm += i;
        r.average_apm += i;
        expected.push_back(r);
    }
    for (const SessionRecord& r : expected)
        text += history_line_format(r) + "\n";
    text += "garbage\n";
    std::vector<SessionRecord> history = history_from_text(text);
    CHECK(history.size() == kMaxHistoryEntries);
    CHECK(history.back().start_unix == expected.back().start_unix);
    CHECK(history.back().app == "dota2.exe");
    CHECK(history.front().start_unix == expected[expected.size() - kMaxHistoryEntries].start_unix);
    CHECK(history_from_text(history_to_text(history)).size() == history.size());
    CHECK(history_from_text(history_to_text(history)).front().app == "dota2.exe");
    CHECK(history_from_text("").empty());
}

static void test_session_rules()
{
    CHECK(!session_is_relevant(0, 0, 0));
    CHECK(!session_is_relevant(0, 0, 600000));
    CHECK(!session_is_relevant(9, 0, 10000));
    CHECK(!session_is_relevant(10, 0, 9999));
    CHECK(session_is_relevant(10, 0, 10000));
    CHECK(session_is_relevant(5, 5, 10000));
    CHECK(!session_is_relevant(5, 4, 60000));
    CHECK(!session_is_relevant(-1, 12, 20000));

    CHECK(session_archived_duration_ms(0, 0) == 1000);
    CHECK(session_archived_duration_ms(0, 500) == 1000);
    CHECK(session_archived_duration_ms(0, 1000) == 1000);
    CHECK(session_archived_duration_ms(0, 15000) == 15000);
    CHECK(session_archived_duration_ms(1000, 2000) == 1000);
    CHECK(session_archived_duration_ms(1000, 12000) == 11000);

    CHECK(session_archived_average_apm(0, 0, 10000) == 0);
    CHECK(session_archived_average_apm(10, 0, 10000) == 60);
    CHECK(session_archived_average_apm(10, 5, 60000) == 15);
    CHECK(session_archived_average_apm(1, 0, 0) == 60);
    CHECK(session_archived_average_apm(10, 0, 1000) == 600);
}

static void test_app_name_helpers()
{
    CHECK(sanitize_app_name("") == "");
    CHECK(sanitize_app_name("C:\\Games\\Dota 2\\dota2.exe") == "dota2.exe");
    CHECK(sanitize_app_name("/usr/bin/game") == "game");
    CHECK(sanitize_app_name("  game.exe  ") == "game.exe");
    CHECK(sanitize_app_name("a,b\nc") == "a_b_c");

    const std::string long_name(60, 'a');
    const std::string bounded = sanitize_app_name(long_name);
    CHECK(bounded.size() == kMaxAppNameChars);
    CHECK(app_display_text("") == "Session");
    CHECK(app_display_text("   ") == "Session");
    CHECK(app_display_text("dota2.exe") == "dota2.exe");
    CHECK(app_display_text("C:\\Games\\dota2.exe") == "dota2.exe");
    const std::string display = app_display_text(bounded);
    CHECK(display.size() == kMaxAppDisplayChars);
    CHECK(display.size() >= 3 && display.substr(display.size() - 3) == "...");
    CHECK(sanitize_app_name("abc") == "abc");
}

static void test_records_summary()
{
    std::vector<SessionRecord> empty;
    RecordsSummary none = records_summarize(empty, 1790000000);
    CHECK(!none.has_sessions);
    CHECK(none.session_count == 0);
    CHECK(none.best_peak_apm == 0);
    CHECK(none.top_apps.empty());
    CHECK(none.week_actions == 0);
    for (int64_t value : none.daily_actions)
        CHECK(value == 0);

    std::tm base{};
    base.tm_year = 126;
    base.tm_mon = 11;
    base.tm_mday = 22;
    base.tm_hour = 12;
    base.tm_min = 0;
    base.tm_sec = 0;
    base.tm_isdst = -1;
    const int64_t now_unix = static_cast<int64_t>(std::mktime(&base));
    CHECK(now_unix > 0);

    std::vector<SessionRecord> history(4);
    history[0].start_unix = now_unix;
    history[0].duration_ms = 30000;
    history[0].keys = 100;
    history[0].clicks = 50;
    history[0].peak_apm = 300;
    history[0].average_apm = 120;
    history[0].peak_10s_apm = 220;
    history[0].peak_60s_apm = 110;
    history[0].app = "dota2.exe";

    history[1].start_unix = now_unix - 86400;
    history[1].duration_ms = 20000;
    history[1].keys = 40;
    history[1].clicks = 10;
    history[1].peak_apm = 250;
    history[1].average_apm = 100;
    history[1].app = "dota2.exe";

    history[2].start_unix = now_unix - 3 * 86400;
    history[2].duration_ms = 15000;
    history[2].keys = 10;
    history[2].clicks = 0;
    history[2].peak_apm = 400;
    history[2].average_apm = 80;
    history[2].peak_10s_apm = 150;
    history[2].peak_60s_apm = 70;
    history[2].app = "cs2.exe";

    history[3].start_unix = now_unix - 10 * 86400;
    history[3].duration_ms = 10000;
    history[3].keys = 5;
    history[3].clicks = 5;
    history[3].peak_apm = 100;
    history[3].average_apm = 50;
    history[3].peak_10s_apm = 90;
    history[3].peak_60s_apm = 40;
    history[3].app = "old.exe";

    RecordsSummary summary = records_summarize(history, now_unix, 2);
    CHECK(summary.has_sessions);
    CHECK(summary.session_count == 4);
    CHECK(summary.best_peak_apm == 400);
    CHECK(summary.best_peak_app == "cs2.exe");
    CHECK(summary.best_peak_start_unix == history[2].start_unix);
    CHECK(summary.best_average_apm == 120);
    CHECK(summary.best_10s_apm == 220);
    CHECK(summary.best_60s_apm == 110);
    CHECK(summary.total_actions == 220);
    CHECK(summary.total_duration_ms == 75000);
    CHECK(summary.top_apps.size() == 2);
    CHECK(summary.top_apps[0].app == "cs2.exe");
    CHECK(summary.top_apps[0].best_peak_apm == 400);
    CHECK(summary.top_apps[0].best_average_apm == 80);
    CHECK(summary.top_apps[1].app == "dota2.exe");
    CHECK(summary.top_apps[1].sessions == 2);
    CHECK(summary.top_apps[1].actions == 200);
    CHECK(summary.daily_actions[6] == 150);
    CHECK(summary.daily_actions[5] == 50);
    CHECK(summary.daily_actions[3] == 10);
    CHECK(summary.daily_actions[0] == 0);
    CHECK(summary.week_actions == 210);

    std::tm local_now{};
    const time_t now_time = static_cast<time_t>(now_unix);
    if (const std::tm* local = std::localtime(&now_time))
        local_now = *local;
    CHECK(summary.daily_weekdays[6] == local_now.tm_wday);
}

static void test_engine_sustained_windows()
{
    ApmEngine steady;
    for (int i = 1; i <= 15; ++i)
        steady.record(ActionKind::Key, static_cast<int64_t>(i) * 1000);
    ApmStats stats = steady.stats();
    CHECK(stats.peak_10s_apm == 60);
    CHECK(stats.peak_60s_apm == 15);
    CHECK(stats.average_apm == 60);

    ApmEngine burst;
    for (int i = 0; i < 10; ++i)
        burst.record(ActionKind::Click, static_cast<int64_t>(i) * 100);
    stats = burst.stats();
    CHECK(stats.peak_10s_apm == 60);
    CHECK(stats.peak_60s_apm == 10);

    steady.reset();
    stats = steady.stats();
    CHECK(stats.peak_10s_apm == 0);
    CHECK(stats.peak_60s_apm == 0);
}

static void test_fps_stamp_ring()
{
    FpsStampRing ring;
    const uint64_t freq = 1000; // ticks per second
    CHECK(ring.fps(0, freq) == 0.0);
    ring.push(1000);
    CHECK(ring.fps(1000, freq) == 0.0);
    ring.push(1250);
    CHECK(ring.fps(1250, freq) == 4.0);
    ring.push(1500);
    ring.push(1750);
    ring.push(2000);
    CHECK(ring.fps(2000, freq) == 4.0);
    CHECK(ring.fps(6100, freq) == 0.0); // Older than 4 s is stale.
    CHECK(ring.fps(2000, 0) == 0.0);

    ring.clear();
    for (int i = 0; i < static_cast<int>(FpsStampRing::kCapacity) + 52; ++i)
        ring.push(static_cast<uint64_t>(i) * 10 + 1); // 100 Hz, wraps the ring.
    CHECK(ring.fps(2100 * 10, freq) == 100.0);
}

int main()
{
    test_engine_empty_state();
    test_engine_single_press_decays();
    test_engine_counts_and_totals();
    test_engine_window_expiry();
    test_engine_peak_and_average();
    test_engine_sustained_rate();
    test_engine_sustained_windows();
    test_engine_monotonic_time();
    test_engine_event_capacity();
    test_engine_samples();
    test_engine_reset();
    test_key_edge_filter();
    test_format_helpers();
    test_settings_parse_and_clamp();
    test_history_text();
    test_session_rules();
    test_app_name_helpers();
    test_records_summary();
    test_fps_stamp_ring();

    if (g_failures == 0) {
        std::printf("TEST_OK %d checks\n", g_checks);
        return 0;
    }
    std::printf("TEST_FAILED %d/%d checks failed\n", g_failures, g_checks);
    return 1;
}
