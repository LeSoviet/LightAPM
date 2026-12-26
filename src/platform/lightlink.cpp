/* LightLink implementation. Valid C (C99+) and C++ (compiled with gcc or g++/cl).
   Keep casts explicit and avoid C++-only syntax so the same file can be
   vendored as lightlink.c in the C app and lightlink.cpp in C++ apps. */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lightlink.h"

static char g_link_dir[MAX_PATH];
static char g_state_dir[MAX_PATH];
static volatile LONG g_cmd_counter = 0;

/* Dirty-check cache for the last published body (fields only, without the
   volatile header lines): publishing the same state again only rewrites the
   file as a heartbeat once this interval has elapsed since the last write. */
#define LL_HEARTBEAT_MS 2000LL
static char g_last_key[LIGHTLINK_KEY_MAX];
static char g_last_serial[LIGHTLINK_MAX_STATE_BYTES];
static ULONGLONG g_last_publish_tick_ms = 0;
static int g_last_valid = 0;

static void ll_copy(char* dst, size_t cap, const char* src)
{
    size_t n;
    if (!dst || cap == 0)
        return;
    if (!src)
        src = "";
    n = strlen(src);
    if (n >= cap)
        n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static int ll_join3(char* dst, size_t cap, const char* a, const char* b, const char* c)
{
    size_t la, lb, lc;
    if (!dst || cap == 0 || !a || !b || !c)
        return 0;
    la = strlen(a);
    lb = strlen(b);
    lc = strlen(c);
    if (la + lb + lc + 1 > cap)
        return 0;
    memcpy(dst, a, la);
    memcpy(dst + la, b, lb);
    memcpy(dst + la + lb, c, lc);
    dst[la + lb + lc] = '\0';
    return 1;
}

static int ll_is_dir(const char* path)
{
    DWORD attrs = GetFileAttributesA(path);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

static int ll_ensure_dir(const char* path)
{
    if (CreateDirectoryA(path, NULL))
        return 1;
    return GetLastError() == ERROR_ALREADY_EXISTS && ll_is_dir(path);
}

static int ll_ensure_tree(const char* path)
{
    char tmp[MAX_PATH];
    size_t len, i;
    if (!path)
        return 0;
    len = strlen(path);
    if (len == 0 || len >= MAX_PATH)
        return 0;
    memcpy(tmp, path, len + 1);
    for (i = 1; i < len; ++i) {
        if (tmp[i] == '\\' || tmp[i] == '/') {
            char saved = tmp[i];
            tmp[i] = '\0';
            if (!ll_ensure_dir(tmp))
                return 0;
            tmp[i] = saved;
        }
    }
    return ll_ensure_dir(tmp);
}

static int ll_build_base(void)
{
    char local[MAX_PATH];
    DWORD n;
    if (g_link_dir[0] && g_state_dir[0])
        return 1;
    n = GetEnvironmentVariableA("LOCALAPPDATA", local, MAX_PATH);
    if (n == 0 || n >= MAX_PATH)
        return 0;
    if (!ll_join3(g_link_dir, sizeof(g_link_dir), local, "\\LightSuite\\link", ""))
        return 0;
    if (!ll_join3(g_state_dir, sizeof(g_state_dir), g_link_dir, "\\state", ""))
        return 0;
    if (!ll_ensure_tree(g_link_dir) || !ll_ensure_dir(g_state_dir))
        return 0;
    return 1;
}

int lightlink_init(const char* app_key)
{
    char cmd_dir[MAX_PATH];
    if (!ll_build_base())
        return 0;
    if (app_key && app_key[0]) {
        char cmd_root[MAX_PATH];
        if (!ll_join3(cmd_root, sizeof(cmd_root), g_link_dir, "\\cmd", ""))
            return 0;
        if (!ll_ensure_dir(cmd_root))
            return 0;
        if (!ll_join3(cmd_dir, sizeof(cmd_dir), cmd_root, "\\", app_key))
            return 0;
        if (!ll_ensure_tree(cmd_dir))
            return 0;
    }
    return 1;
}

long long lightlink_now_ms(void)
{
    FILETIME ft;
    unsigned long long ticks;
    GetSystemTimeAsFileTime(&ft);
    ticks = ((unsigned long long)ft.dwHighDateTime << 32) | (unsigned long long)ft.dwLowDateTime;
    return (long long)(ticks / 10000ULL) - 11644473600000LL;
}

static int ll_valid_key(const char* key)
{
    size_t i, len;
    if (!key)
        return 0;
    len = strlen(key);
    if (len == 0 || len >= LIGHTLINK_KEY_MAX)
        return 0;
    for (i = 0; i < len; ++i) {
        char c = key[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'))
            return 0;
    }
    return 1;
}

static int ll_valid_cmd(const char* cmd)
{
    size_t i, len;
    if (!cmd)
        return 0;
    len = strlen(cmd);
    if (len == 0 || len >= LIGHTLINK_KEY_MAX)
        return 0;
    for (i = 0; i < len; ++i) {
        char c = cmd[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'))
            return 0;
    }
    return 1;
}

static void ll_sanitize(char* dst, size_t cap, const char* src)
{
    size_t out = 0;
    if (!dst || cap == 0)
        return;
    if (!src)
        src = "";
    while (*src && out + 1 < cap) {
        char c = *src++;
        if (c == '\r' || c == '\n')
            c = ' ';
        dst[out++] = c;
    }
    dst[out] = '\0';
}

static int ll_is_reserved(const char* key)
{
    return strcmp(key, "version") == 0 || strcmp(key, "app") == 0 || strcmp(key, "pid") == 0 ||
           strcmp(key, "updated") == 0;
}

void lightlink_state_clear(LightLinkState* state)
{
    if (!state)
        return;
    memset(state, 0, sizeof(*state));
}

static void ll_state_put(LightLinkState* state, const char* key, const char* value, int allow_reserved)
{
    int i;
    char clean[LIGHTLINK_VALUE_MAX];
    if (!state || !ll_valid_key(key))
        return;
    if (!allow_reserved && ll_is_reserved(key))
        return;
    ll_sanitize(clean, sizeof(clean), value);
    for (i = 0; i < state->count; ++i) {
        if (strcmp(state->fields[i].key, key) == 0) {
            ll_copy(state->fields[i].value, sizeof(state->fields[i].value), clean);
            return;
        }
    }
    if (state->count >= LIGHTLINK_MAX_FIELDS)
        return;
    ll_copy(state->fields[state->count].key, sizeof(state->fields[state->count].key), key);
    ll_copy(state->fields[state->count].value, sizeof(state->fields[state->count].value), clean);
    state->count++;
}

void lightlink_state_set(LightLinkState* state, const char* key, const char* value)
{
    ll_state_put(state, key, value, 0);
}

void lightlink_state_set_int(LightLinkState* state, const char* key, long long value)
{
    char buf[32];
    snprintf(buf, sizeof(buf), "%lld", value);
    ll_state_put(state, key, buf, 0);
}

int lightlink_publish(const char* app_key, const LightLinkState* state)
{
    char path[MAX_PATH];
    char tmp[MAX_PATH];
    char header[128];
    char* buf;
    size_t used = 0;
    size_t header_used;
    long long now;
    ULONGLONG tick_now;
    int i, ok;
    HANDLE file;
    DWORD written = 0;
    if (!app_key || !ll_valid_key(app_key) || !state)
        return 0;
    if (!lightlink_init(app_key))
        return 0;
    buf = (char*)malloc(LIGHTLINK_MAX_STATE_BYTES);
    if (!buf)
        return 0;
    buf[0] = '\0';
    for (i = 0; i < state->count && used + LIGHTLINK_KEY_MAX + LIGHTLINK_VALUE_MAX + 4 < LIGHTLINK_MAX_STATE_BYTES;
         ++i) {
        if (!ll_valid_key(state->fields[i].key) || ll_is_reserved(state->fields[i].key))
            continue;
        used += (size_t)snprintf(buf + used, LIGHTLINK_MAX_STATE_BYTES - used, "%s=%s\n",
                                 state->fields[i].key, state->fields[i].value);
    }
    now = lightlink_now_ms();
    /* Heartbeat gating uses the monotonic tick clock, not the wall clock
       above (which only stamps the header and can jump). */
    tick_now = GetTickCount64();
    /* Unchanged state: skip the write entirely until the heartbeat is due;
       the snapshot already on disk stays valid in the meantime. */
    if (g_last_valid && strcmp(g_last_key, app_key) == 0 && strcmp(g_last_serial, buf) == 0 &&
        tick_now - g_last_publish_tick_ms < (ULONGLONG)LL_HEARTBEAT_MS) {
        free(buf);
        return 1;
    }
    header_used = (size_t)snprintf(header, sizeof(header),
                                   "version=%d\napp=%s\npid=%lu\nupdated=%lld\n", LIGHTLINK_VERSION,
                                   app_key, (unsigned long)GetCurrentProcessId(), now);
    if (!ll_join3(path, sizeof(path), g_state_dir, "\\", app_key) ||
        !ll_join3(path, sizeof(path), path, ".state", "")) {
        free(buf);
        return 0;
    }
    {
        char tail[64];
        snprintf(tail, sizeof(tail), ".state.tmp%lu", (unsigned long)GetCurrentProcessId());
        if (!ll_join3(tmp, sizeof(tmp), g_state_dir, "\\", app_key) || !ll_join3(tmp, sizeof(tmp), tmp, tail, "")) {
            free(buf);
            return 0;
        }
    }
    file = CreateFileA(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        free(buf);
        return 0;
    }
    ok = WriteFile(file, header, (DWORD)header_used, &written, NULL) &&
         written == (DWORD)header_used &&
         WriteFile(file, buf, (DWORD)used, &written, NULL) && written == (DWORD)used;
    CloseHandle(file);
    if (!ok) {
        free(buf);
        DeleteFileA(tmp);
        return 0;
    }
    if (!MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        free(buf);
        DeleteFileA(tmp);
        return 0;
    }
    ll_copy(g_last_key, sizeof(g_last_key), app_key);
    ll_copy(g_last_serial, sizeof(g_last_serial), buf);
    g_last_publish_tick_ms = GetTickCount64();
    g_last_valid = 1;
    free(buf);
    return 1;
}

static char* ll_read_small_file(const char* path, DWORD max_bytes, DWORD* out_size)
{
    HANDLE file;
    DWORD size = 0, got = 0;
    char* buf;
    if (out_size)
        *out_size = 0;
    file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                       FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return NULL;
    size = GetFileSize(file, NULL);
    if (size == INVALID_FILE_SIZE || size > max_bytes) {
        CloseHandle(file);
        return NULL;
    }
    buf = (char*)malloc((size_t)size + 1);
    if (!buf) {
        CloseHandle(file);
        return NULL;
    }
    if (size > 0 && (!ReadFile(file, buf, size, &got, NULL) || got != size)) {
        free(buf);
        CloseHandle(file);
        return NULL;
    }
    CloseHandle(file);
    buf[size] = '\0';
    if (out_size)
        *out_size = size;
    return buf;
}

static void ll_parse_state_text(char* text, LightLinkState* out, int allow_reserved)
{
    char* line = text;
    if (!text || !out)
        return;
    while (line && *line) {
        char* next = strchr(line, '\n');
        char* eq;
        if (next)
            *next++ = '\0';
        {
            size_t len = strlen(line);
            while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == ' ' || line[len - 1] == '\t'))
                line[--len] = '\0';
        }
        eq = strchr(line, '=');
        if (eq && eq != line) {
            *eq = '\0';
            ll_state_put(out, line, eq + 1, allow_reserved);
        }
        line = next;
    }
}

int lightlink_read_state(const char* app_key, LightLinkState* out)
{
    char path[MAX_PATH];
    char* text;
    if (!app_key || !ll_valid_key(app_key) || !out)
        return 0;
    lightlink_state_clear(out);
    if (!ll_build_base())
        return 0;
    if (!ll_join3(path, sizeof(path), g_state_dir, "\\", app_key) || !ll_join3(path, sizeof(path), path, ".state", ""))
        return 0;
    text = ll_read_small_file(path, LIGHTLINK_MAX_STATE_BYTES, NULL);
    if (!text)
        return 0;
    ll_parse_state_text(text, out, 1);
    free(text);
    return out->count > 0;
}

const char* lightlink_get_value(const LightLinkState* state, const char* key)
{
    int i;
    if (!state || !key)
        return NULL;
    for (i = 0; i < state->count; ++i) {
        if (strcmp(state->fields[i].key, key) == 0)
            return state->fields[i].value;
    }
    return NULL;
}

long long lightlink_get_int(const LightLinkState* state, const char* key, long long fallback)
{
    const char* v = lightlink_get_value(state, key);
    char* end = NULL;
    long long parsed;
    if (!v || !*v)
        return fallback;
    parsed = strtoll(v, &end, 10);
    if (end == v)
        return fallback;
    return parsed;
}

int lightlink_get_bool(const LightLinkState* state, const char* key, int fallback)
{
    const char* v = lightlink_get_value(state, key);
    if (!v || !*v)
        return fallback;
    if (strcmp(v, "1") == 0 || strcmp(v, "true") == 0 || strcmp(v, "yes") == 0)
        return 1;
    if (strcmp(v, "0") == 0 || strcmp(v, "false") == 0 || strcmp(v, "no") == 0)
        return 0;
    return fallback;
}

int lightlink_send_command(const char* app_key, const char* cmd, const char* arg)
{
    char dir[MAX_PATH];
    char path[MAX_PATH];
    char tmp[MAX_PATH];
    char clean_arg[LIGHTLINK_MAX_ARG];
    char buf[LIGHTLINK_MAX_ARG + 128];
    HANDLE file;
    DWORD written = 0;
    size_t used;
    LONGLONG now;
    LONG seq;
    BOOL ok;
    if (!app_key || !ll_valid_key(app_key) || !ll_valid_cmd(cmd))
        return 0;
    if (!lightlink_init(app_key))
        return 0;
    if (!ll_join3(dir, sizeof(dir), g_link_dir, "\\cmd\\", app_key))
        return 0;
    ll_sanitize(clean_arg, sizeof(clean_arg), arg ? arg : "");
    now = (LONGLONG)lightlink_now_ms();
    seq = InterlockedIncrement(&g_cmd_counter);
    {
        char tail[96];
        snprintf(tail, sizeof(tail), "%020lld_%lu_%ld.cmd", now, (unsigned long)GetCurrentProcessId(), (long)seq);
        if (!ll_join3(path, sizeof(path), dir, "\\", tail) || !ll_join3(tmp, sizeof(tmp), path, ".tmp", ""))
            return 0;
    }
    used = (size_t)snprintf(buf, sizeof(buf), "cmd=%s\narg=%s\n", cmd, clean_arg);
    file = CreateFileA(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return 0;
    ok = WriteFile(file, buf, (DWORD)used, &written, NULL) && written == (DWORD)used;
    CloseHandle(file);
    if (!ok) {
        DeleteFileA(tmp);
        return 0;
    }
    if (!MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileA(tmp);
        return 0;
    }
    return 1;
}

int lightlink_poll_commands(const char* app_key, LightLinkCommandHandler handler, void* user)
{
    enum { kMaxBatch = 32 };
    char dir[MAX_PATH];
    char pattern[MAX_PATH];
    char names[kMaxBatch][64];
    int found = 0, i, delivered = 0;
    WIN32_FIND_DATAA data;
    HANDLE ff;
    if (!app_key || !ll_valid_key(app_key))
        return 0;
    if (!lightlink_init(app_key))
        return 0;
    if (!ll_join3(dir, sizeof(dir), g_link_dir, "\\cmd\\", app_key) || !ll_join3(pattern, sizeof(pattern), dir, "\\", "*.cmd"))
        return 0;
    ff = FindFirstFileA(pattern, &data);
    if (ff == INVALID_HANDLE_VALUE)
        return 0;
    do {
        if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        if ((int)strlen(data.cFileName) >= 64)
            continue;
        ll_copy(names[found], sizeof(names[found]), data.cFileName);
        found++;
    } while (found < kMaxBatch && FindNextFileA(ff, &data));
    FindClose(ff);

    for (i = 1; i < found; ++i) {
        char key[64];
        int j = i;
        ll_copy(key, sizeof(key), names[i]);
        while (j > 0 && strcmp(names[j - 1], key) > 0) {
            ll_copy(names[j], sizeof(names[j]), names[j - 1]);
            --j;
        }
        ll_copy(names[j], sizeof(names[j]), key);
    }

    for (i = 0; i < found; ++i) {
        char path[MAX_PATH];
        char* text;
        char cmd[LIGHTLINK_KEY_MAX] = "";
        char arg[LIGHTLINK_MAX_ARG] = "";
        if (!ll_join3(path, sizeof(path), dir, "\\", names[i]))
            continue;
        text = ll_read_small_file(path, 4096, NULL);
        if (text) {
            char* line = text;
            while (line && *line) {
                char* next = strchr(line, '\n');
                char* eq;
                size_t len;
                if (next)
                    *next++ = '\0';
                len = strlen(line);
                while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == ' ' || line[len - 1] == '\t'))
                    line[--len] = '\0';
                eq = strchr(line, '=');
                if (eq && eq != line) {
                    *eq = '\0';
                    if (strcmp(line, "cmd") == 0)
                        ll_copy(cmd, sizeof(cmd), eq + 1);
                    else if (strcmp(line, "arg") == 0)
                        ll_copy(arg, sizeof(arg), eq + 1);
                }
                line = next;
            }
            free(text);
        }
        DeleteFileA(path);
        if (cmd[0]) {
            delivered++;
            if (handler)
                handler(cmd, arg, user);
        }
    }
    return delivered;
}
