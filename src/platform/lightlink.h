#ifndef LIGHTLINK_H
#define LIGHTLINK_H

/* LightLink: tiny file-based state + command bus shared by the Light apps.
   Header and implementation are valid C and C++, no dependencies beyond Win32.

   Layout under %LOCALAPPDATA%\LightSuite\link:
     state\<app_key>.state     last published snapshot (atomic rename)
     cmd\<app_key>\*.cmd       pending commands (atomic rename, name-sorted)

   State files are line based "key=value" UTF-8 text and always carry
   version, app, pid and updated (Unix milliseconds). Commands are
   "cmd=<name>" + "arg=<value>" files drained in order by the target app. */

#ifdef __cplusplus
extern "C" {
#endif

#define LIGHTLINK_VERSION 1
#define LIGHTLINK_MAX_FIELDS 40
#define LIGHTLINK_KEY_MAX 48
#define LIGHTLINK_VALUE_MAX 1024
#define LIGHTLINK_MAX_STATE_BYTES 16384
#define LIGHTLINK_MAX_ARG 512

typedef struct LightLinkField {
    char key[LIGHTLINK_KEY_MAX];
    char value[LIGHTLINK_VALUE_MAX];
} LightLinkField;

typedef struct LightLinkState {
    int count;
    LightLinkField fields[LIGHTLINK_MAX_FIELDS];
} LightLinkState;

typedef void (*LightLinkCommandHandler)(const char* cmd, const char* arg, void* user);

/* Creates the link directories for app_key (may be NULL for read-only use).
   Returns 1 on success. */
int lightlink_init(const char* app_key);

/* ---- state publishing (owner app) ---- */
void lightlink_state_clear(LightLinkState* state);
void lightlink_state_set(LightLinkState* state, const char* key, const char* value);
void lightlink_state_set_int(LightLinkState* state, const char* key, long long value);
/* Adds version/app/pid/updated and writes the snapshot atomically. */
int lightlink_publish(const char* app_key, const LightLinkState* state);

/* ---- state reading (hub / peers) ---- */
int lightlink_read_state(const char* app_key, LightLinkState* out);
const char* lightlink_get_value(const LightLinkState* state, const char* key);
long long lightlink_get_int(const LightLinkState* state, const char* key, long long fallback);
int lightlink_get_bool(const LightLinkState* state, const char* key, int fallback);

/* ---- commands ---- */
/* Writes one command for app_key. arg may be NULL. Returns 1 on success. */
int lightlink_send_command(const char* app_key, const char* cmd, const char* arg);
/* Drains pending commands for app_key in order, calling handler for each one
   (pending command files are removed even when handler is NULL). Returns the
   number of commands delivered. */
int lightlink_poll_commands(const char* app_key, LightLinkCommandHandler handler, void* user);

/* Unix epoch time in milliseconds. */
long long lightlink_now_ms(void);

#ifdef __cplusplus
}
#endif

#endif /* LIGHTLINK_H */
