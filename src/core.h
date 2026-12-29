/*
 * core.h - platform-independent logic for Tab & Power Shortcuts.
 *
 * Nothing in here includes <windows.h>, so the logic can be unit-tested on
 * any OS (see tests/test_core.c). Key codes and modifier bits use the same
 * numeric values as Win32 virtual-key codes and RegisterHotKey MOD_* flags.
 */
#ifndef TPS_CORE_H
#define TPS_CORE_H

#include <stddef.h>

/* Modifier bits: same values as Win32 MOD_ALT, MOD_CONTROL, MOD_SHIFT, MOD_WIN */
#define TPS_MOD_ALT   0x0001u
#define TPS_MOD_CTRL  0x0002u
#define TPS_MOD_SHIFT 0x0004u
#define TPS_MOD_WIN   0x0008u

/* Win32 virtual-key codes used by the core */
#define TPS_VK_TAB      0x09u
#define TPS_VK_PRIOR    0x21u /* Page Up */
#define TPS_VK_NEXT     0x22u /* Page Down */
#define TPS_VK_SHIFT    0x10u
#define TPS_VK_CONTROL  0x11u
#define TPS_VK_MENU     0x12u
#define TPS_VK_LWIN     0x5Bu
#define TPS_VK_RWIN     0x5Cu
#define TPS_VK_LSHIFT   0xA0u
#define TPS_VK_RSHIFT   0xA1u
#define TPS_VK_LCONTROL 0xA2u
#define TPS_VK_RCONTROL 0xA3u
#define TPS_VK_LMENU    0xA4u
#define TPS_VK_RMENU    0xA5u
/* An unassigned key code. Tapping it while Alt or Win is held stops Windows
 * from treating a later Alt/Win release as a lone "tap" (which would open the
 * app's menu bar or the Start menu). AutoHotkey uses the same trick. */
#define TPS_VK_MASK     0xE8u

typedef struct {
    unsigned mods;  /* TPS_MOD_* bits */
    unsigned vk;    /* virtual-key code; 0 = shortcut turned off */
} TpsHotkey;

/* Parses text such as "Ctrl+Alt+Right". An empty (or all-blank) string is
 * valid and gives vk = 0 (turned off). Returns 1 on success; on failure
 * returns 0 and writes a short reason to err. */
int tps_parse_hotkey(const char *text, TpsHotkey *out, char *err, size_t errlen);

/* Writes "Ctrl+Alt+Right" (or "(off)") into buf. */
void tps_format_hotkey(const TpsHotkey *hk, char *buf, size_t len);

/* Writes the display name of a key ("Right", "H", "F5") into buf; returns buf. */
const char *tps_key_name(unsigned vk, char *buf, size_t len);

/* Actions */
enum {
    TPS_ACT_NONE = 0,
    TPS_ACT_NEXT_TAB,
    TPS_ACT_PREV_TAB,
    TPS_ACT_HIBERNATE,
    TPS_ACT_SLEEP,
    TPS_ACT_NEXT_SHEET,
    TPS_ACT_PREV_SHEET,
    TPS_ACT_COUNT
};

/* Which programs a binding works in */
enum {
    TPS_TARGET_ANY = 0,   /* everywhere */
    TPS_TARGET_BROWSERS,  /* tab switching */
    TPS_TARGET_SHEETS,    /* worksheet switching (Excel) */
    TPS_TARGET_COUNT
};

typedef struct {
    TpsHotkey hk;
    int action;        /* TPS_ACT_* */
    int needs_target;  /* TPS_TARGET_*: only act when one of those programs is in front */
    int repeat;        /* act again on keyboard auto-repeat while held */
    int enabled;       /* 0 = the keyboard hook ignores this binding */
} TpsBinding;

/* Logical (system) state of each modifier key: 1 = down */
typedef struct {
    unsigned char lctrl, rctrl, lalt, ralt, lshift, rshift, lwin, rwin;
} TpsMods;

typedef struct {
    unsigned short vk;
    unsigned char up;  /* 1 = key release */
} TpsKey;

#define TPS_MAX_KEYS 24
typedef struct {
    int swallow;               /* 1 = block the original key event */
    int action;                /* action for the app to run (power actions), or TPS_ACT_NONE */
    int nkeys;                 /* number of keys to inject, in order */
    TpsKey keys[TPS_MAX_KEYS];
} TpsResult;

#define TPS_MAX_BINDINGS 8
typedef struct {
    TpsBinding bind[TPS_MAX_BINDINGS];
    int nbind;
    int paused;
    /* key code -> (binding index + 1) for keys whose key-down we blocked, so
     * that their auto-repeats and key-up are blocked too */
    unsigned char held[256];
    /* Alt/Win keys we released and pressed again ourselves while the user was
     * still holding them; their real release must be masked (see TPS_VK_MASK) */
    unsigned char mask_on_release[256];
} TpsEngine;

/* Returns non-zero when one of the programs of that TPS_TARGET_* is the
 * active window. */
typedef int (*TpsTargetFn)(int which, void *ctx);

void tps_engine_init(TpsEngine *e);
void tps_engine_reset_state(TpsEngine *e);
void tps_engine_set_bindings(TpsEngine *e, const TpsBinding *b, int n);

/* Handles one keyboard event that we did not inject ourselves.
 * vk: virtual-key code; is_up: 1 for key release;
 * mods: logical modifier state just before this event;
 * target: called (only when needed) to ask whether the target app is active. */
void tps_engine_key(TpsEngine *e, unsigned vk, int is_up, const TpsMods *mods,
                    TpsTargetFn target, void *ctx, TpsResult *out);

/* Builds the keys that switch to the next (dir > 0) or previous (dir < 0)
 * tab, i.e. Ctrl+Tab / Ctrl+Shift+Tab, given which modifiers are held. */
void tps_build_tab_switch(TpsEngine *e, int dir, const TpsMods *mods, TpsResult *out);

/* The same for worksheets: Ctrl+PageDown (dir > 0) or Ctrl+PageUp (dir < 0). */
void tps_build_sheet_switch(TpsEngine *e, int dir, const TpsMods *mods, TpsResult *out);

unsigned tps_mods_bits(const TpsMods *m);
int tps_is_modifier_vk(unsigned vk);

/* Program list such as "chrome.exe, msedge.exe" (comma or semicolon
 * separated, case-insensitive, ".exe" optional). "*" matches everything.
 * exe_path may be a full path or a bare file name. */
int tps_name_in_list(const char *list, const char *exe_path);
int tps_list_matches_all(const char *list);

/* ---- Power method decisions ---- */
typedef struct {
    int aoac;              /* Modern Standby (S0 low power idle) */
    int s1, s2, s3;        /* classic sleep states */
    int s4;                /* hibernate supported */
    int hiberfile_present; /* hibernation turned on */
    int hiberfile_type;    /* 0 = not reported, 1 = reduced (Fast Startup only), 2 = full */
} TpsPowerCaps;

/* SleepMethod setting */
enum { TPS_SLEEP_AUTO = 0, TPS_SLEEP_STANDBY, TPS_SLEEP_SUSPEND, TPS_SLEEP_DISPLAYOFF };
/* How a sleep request will be carried out */
enum { TPS_SLEEPVIA_NONE = 0, TPS_SLEEPVIA_STANDBY, TPS_SLEEPVIA_SUSPEND, TPS_SLEEPVIA_DISPLAYOFF };
/* Hibernate readiness */
enum { TPS_HIB_OK = 0, TPS_HIB_DISABLED, TPS_HIB_REDUCED, TPS_HIB_UNSUPPORTED };

#define TPS_HIBERFILE_REDUCED 1
#define TPS_HIBERFILE_FULL    2

int tps_choose_sleep(const TpsPowerCaps *caps, int method);
int tps_check_hibernate(const TpsPowerCaps *caps);
/* Returns a TPS_SLEEP_* value, or -1 if the text is not recognised. */
int tps_parse_sleep_method(const char *text);

/* ---- Bluetooth battery ---- */
typedef struct {
    char name[128];  /* UTF-8, as shown in Windows Settings */
    int connected;   /* 1 = connected, 0 = not connected, -1 = unknown */
    int battery;     /* 0..100, or -1 if Windows has no level for it */
    int is_audio;    /* Bluetooth class of device is audio/video (headset) */
} TpsBtDevice;

#define TPS_BATTERY_LOW 20  /* at or below this the icon turns red */

/* Is any item of a comma/semicolon separated list (case-insensitive) part
 * of name? An empty list matches every name. */
int tps_name_matches_any(const char *list, const char *name);

/* Like tps_name_matches_any, but an empty list matches nothing. */
int tps_list_hits(const char *list, const char *name);
/* Has the list no items? */
int tps_list_is_empty(const char *list);
/* out = list with name added at the end (commas and semicolons in the name
 * can't be stored, so its longest part between them is used). Unchanged if
 * an item already equals it, or if it doesn't fit. out must not be list. */
void tps_list_add(const char *list, const char *name, char *out, size_t outlen);
/* out = list without the items that are part of name, so that name no
 * longer matches. out must not be list. */
void tps_list_remove_hits(const char *list, const char *name, char *out, size_t outlen);

/* Which device's battery to show. Only connected devices with a level
 * count, and never one that the exclude list hits. With an include list,
 * the first item that such a device matches wins, whatever kind of device
 * it is; without one, the first connected headset (audio device). Returns
 * an index into devs, or -1. */
int tps_pick_battery_device(const TpsBtDevice *devs, int n, const char *include, const char *exclude);

/* Battery icon look ([Battery] Style=) */
enum { TPS_LOOK_RING = 0, TPS_LOOK_NUMBER };
/* "ring" or "number" (empty = ring). Returns -1 if not recognised. */
int tps_parse_battery_look(const char *text);

/* Colour of the battery badge */
enum { TPS_BADGE_NORMAL = 0, TPS_BADGE_LOW, TPS_BADGE_PAUSED };
int tps_badge_style(int percent, int paused);

#endif /* TPS_CORE_H */
