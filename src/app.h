/*
 * app.h - shared declarations for the Windows parts of Tab & Power Shortcuts.
 */
#ifndef TPS_APP_H
#define TPS_APP_H

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00 /* Windows 10 / 11 */
#endif

#include <windows.h>
#include "core.h"
#include "version.h"

#define APP_NAME    L"Tab & Power Shortcuts"
/* Menus treat "&" as an accelerator marker; tooltips may too. */
#define APP_NAME_MENU L"Tab && Power Shortcuts"
#define APP_NAME_PLAIN L"Tab and Power Shortcuts"
#define APP_ID      L"TabPowerShortcuts"
#define APP_VERSION app_version()   /* "1.0.<patch>", see version.h */

/* Window messages */
#define WM_TPS_TRAY       (WM_APP + 1)  /* tray icon callback */
#define WM_TPS_HOOKACTION (WM_APP + 2)  /* wParam = TPS_ACT_*, from the keyboard hook */
#define WM_TPS_POWERDONE  (WM_APP + 3)  /* lParam = PowerOutcome*, receiver frees it */
#define WM_TPS_HIBERDONE  (WM_APP + 4)  /* wParam = launched ok, lParam = error code */
#define WM_TPS_ANOTHER    (WM_APP + 5)  /* a second copy was started */

/* Placed in dwExtraInfo of every key event we inject, so our own keyboard
 * hook can recognise (and ignore) them. */
#define TPS_INJECT_MARK ((ULONG_PTR)0x54505331u)

/* ---------------- settings.c ---------------- */
typedef struct {
    TpsHotkey hk[TPS_ACT_COUNT];   /* indexed by TPS_ACT_* */
    char browsers[1024];           /* UTF-8 program list for the tab shortcuts */
    char sheet_apps[1024];         /* UTF-8 program list for the sheet shortcuts */
    int sleep_method;              /* TPS_SLEEP_* */
    int delay_ms;                  /* wait after the keys are released */
    int battery_icon;              /* show a Bluetooth headset's battery in the icon */
    char battery_include[512];     /* UTF-8 list: only these devices; empty = automatic (headsets) */
    char battery_exclude[512];     /* UTF-8 list: never these devices */
    int battery_look;              /* TPS_LOOK_RING or TPS_LOOK_NUMBER */
    WCHAR problems[2048];          /* problems found while reading the file */
} Settings;

void settings_init_paths(void);
const WCHAR *settings_dir(void);
const WCHAR *settings_file(void);
const WCHAR *settings_log_file(void);
void settings_defaults(Settings *s);
void settings_load(Settings *s);           /* creates the file with defaults if missing */
int  settings_get_state(const WCHAR *key, int def);
void settings_set_state(const WCHAR *key, int value);
void settings_hotkey_text(const TpsHotkey *hk, WCHAR *buf, size_t n);
const WCHAR *settings_action_name(int action);
void settings_list_text(const char *list, WCHAR *buf, size_t n); /* a program list as UTF-16 */
int settings_selftest_migration(const WCHAR *path, BOOL utf16);
/* Saves the [Battery] choices made in the tray menu (drops the old Device= key). */
void settings_save_battery(int show_in_icon, const char *include, const char *exclude);
int settings_selftest_battery_lists(const WCHAR *path);
const WCHAR *app_version(void);

/* ---------------- hook.c ---------------- */
typedef struct {
    TpsBinding bind[TPS_MAX_BINDINGS];
    int nbind;
    char targets[TPS_TARGET_COUNT][1024]; /* per TPS_TARGET_*: UTF-8 program list, "*" = every program */
    HWND notify;         /* receives notify_msg with wParam = action */
    UINT notify_msg;
} HookConfig;

BOOL hook_start(const HookConfig *cfg, DWORD *error);
void hook_stop(void);
BOOL hook_is_running(void);
void hook_update(const HookConfig *cfg);
void hook_set_paused(BOOL paused);
void hook_send_keys(const TpsKey *keys, int n);

/* ---------------- bluetooth.c ---------------- */
#define BT_MAX_DEVICES 32
int bt_scan(TpsBtDevice *out, int max); /* present Bluetooth devices; returns the count */

/* ---------------- batteryicon.c ---------------- */
/* look: TPS_LOOK_RING or TPS_LOOK_NUMBER; light_taskbar: 1 when Windows uses a light taskbar */
HICON battery_icon_create(int percent, int paused, int size, int look, int light_taskbar);
BOOL battery_icon_read(HICON icon, int size, BYTE *bgra); /* size*size*4 bytes, top-down */

/* ---------------- power.c ---------------- */
enum {
    PR_OK = 0,
    PR_HIB_DISABLED,
    PR_HIB_REDUCED,
    PR_HIB_UNSUPPORTED,
    PR_SLEEP_UNSUPPORTED,
    PR_FAILED
};

void power_get_caps(TpsPowerCaps *caps);
BOOL power_enable_shutdown_privilege(void);
int  power_hibernate(DWORD *error);
int  power_sleep(int method, HWND wnd, DWORD *error, int *via);
const WCHAR *power_via_text(int via);
WCHAR *power_diagnostics(const Settings *s);   /* malloc'd, CRLF line breaks */
BOOL power_turn_on_hibernation(DWORD *exit_code, DWORD *error);
void power_error_text(DWORD error, WCHAR *buf, size_t n);

/* ---------------- main.c ---------------- */
void app_log(const WCHAR *fmt, ...);

#endif /* TPS_APP_H */
