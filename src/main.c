/*
 * main.c - Tab & Power Shortcuts: tray app, menu, shortcuts, power actions.
 *
 *   Ctrl+Alt+Right / Ctrl+Alt+Left  next / previous tab in Chrome
 *   Ctrl+Alt+H                      hibernate
 *   Ctrl+Alt+S                      sleep
 *
 * Command line:
 *   --sleep / --hibernate   do it once and exit (for desktop shortcuts)
 *   --diagnose [file]       write the power diagnostics to a file and exit
 *   --selftest [file]       non-destructive checks (used by CI)
 *   --battery-icons file    draw sample battery icons into a file (used by CI)
 */
#include "app.h"

#include <shellapi.h>
#include <wtsapi32.h>
#include <powrprof.h>
#include <dbt.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "../res/resource.h"

#ifndef DBT_DEVNODES_CHANGED
#define DBT_DEVNODES_CHANGED 0x0007
#endif
#ifndef MOD_NOREPEAT
#define MOD_NOREPEAT 0x4000
#endif
#ifndef NIF_SHOWTIP
#define NIF_SHOWTIP 0x00000080
#endif
#ifndef NOTIFYICON_VERSION_4
#define NOTIFYICON_VERSION_4 4
#endif
#ifndef NIN_SELECT
#define NIN_SELECT (WM_USER + 0)
#endif
#ifndef NIN_KEYSELECT
#define NIN_KEYSELECT (NIN_SELECT | 0x1)
#endif

#define COUNT_OF(a) (sizeof(a) / sizeof((a)[0]))

enum {
    IDM_NONE = 0,
    IDM_SLEEP_NOW = 100,
    IDM_HIBERNATE_NOW,
    IDM_PAUSE,
    IDM_AUTOSTART,
    IDM_TURN_ON_HIBERNATION,
    IDM_DIAGNOSTICS,
    IDM_EDIT_SETTINGS,
    IDM_RELOAD,
    IDM_ABOUT,
    IDM_EXIT
};

#define TRAY_ID 1
/* "Bluetooth devices battery notification" submenu */
#define IDM_BATT_SHOW 200
#define IDM_BATT_AUTO 201
#define IDM_BATT_PICK 300   /* + index into g_menu_devs */
#define IDM_BATT_HIDE 400   /* + index into g_menu_devs */
#define IDM_BATT_UNHIDE 500 /* + index into g_menu_hidden */
#define MAX_HIDDEN 16
#define TIMER_TRAY_RETRY 1
#define TIMER_BATTERY 2       /* regular battery check */
#define TIMER_BATTERY_SOON 3  /* one-off check shortly after a device change */
#define BATTERY_POLL_MS 30000

typedef struct {
    int action;
    int result;      /* PR_* */
    DWORD error;
    int via;         /* TPS_SLEEPVIA_* */
    BOOL keys_released;
} PowerOutcome;

typedef struct {
    int action;
    UINT vk;
    int delay_ms;
    int sleep_method;
    HWND wnd;
} PowerJob;

typedef void (*generic_fn)(void);

static HINSTANCE g_inst;
static HWND g_wnd, g_diag;
static UINT g_msg_taskbar_created;
static Settings g_set;
static BOOL g_paused, g_tray_added, g_one_shot;
static int g_tray_retries;
static BOOL g_registered[TPS_ACT_COUNT];
static HICON g_icon_on, g_icon_off, g_icon_big;
static HFONT g_mono_font;
static int g_batt_percent = -1;      /* battery level shown in the icon, -1 = none */
static WCHAR g_batt_name[128];       /* the device it belongs to */
static HICON g_batt_icon;            /* icon drawn for that level */
static int g_batt_icon_key = -1;     /* size/look/theme/level the icon was drawn for */
static int g_light_taskbar;          /* Windows uses a light taskbar */
static TpsBtDevice g_menu_devs[BT_MAX_DEVICES]; /* devices listed in the last battery menu */
static int g_menu_ndevs;
static char g_menu_hidden[MAX_HIDDEN][128];     /* Exclude items matching none of them */
static int g_menu_nhidden;
static volatile LONG g_power_busy, g_hiber_busy;
static CRITICAL_SECTION g_log_lock;
static BOOL g_log_ready;
static HPOWERNOTIFY g_display_notify;
static int g_display_state = -1;     /* 0 off, 1 on, 2 dimmed, -1 unknown */

/* GUID_CONSOLE_DISPLAY_STATE (declared here to avoid needing uuid.lib) */
static const GUID TPS_GUID_CONSOLE_DISPLAY_STATE =
    { 0x6fe69556, 0x704a, 0x47a0, { 0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47 } };

static const WCHAR WND_CLASS[] = L"TabPowerShortcuts.Main";
static const WCHAR DIAG_CLASS[] = L"TabPowerShortcuts.Diagnostics";
static const WCHAR RUN_KEY[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

/* ------------------------------------------------------------------ */
/* Logging                                                             */
/* ------------------------------------------------------------------ */

void app_log(const WCHAR *fmt, ...)
{
    WCHAR msg[1024], line[1100];
    char utf8[3400];
    SYSTEMTIME st;
    va_list ap;
    int n;
    HANDLE f;

    if (!g_log_ready)
        return;
    va_start(ap, fmt);
    _vsnwprintf(msg, COUNT_OF(msg) - 1, fmt, ap);
    va_end(ap);
    msg[COUNT_OF(msg) - 1] = 0;
    GetLocalTime(&st);
    _snwprintf(line, COUNT_OF(line) - 1, L"%04u-%02u-%02u %02u:%02u:%02u  %ls\r\n",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, msg);
    line[COUNT_OF(line) - 1] = 0;
    n = WideCharToMultiByte(CP_UTF8, 0, line, -1, utf8, (int)sizeof utf8, NULL, NULL);
    if (n <= 1)
        return;

    EnterCriticalSection(&g_log_lock);
    f = CreateFileW(settings_log_file(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                    OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD written;
        WriteFile(f, utf8, (DWORD)(n - 1), &written, NULL);
        CloseHandle(f);
    }
    LeaveCriticalSection(&g_log_lock);
}

static void rotate_log(void)
{
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (GetFileAttributesExW(settings_log_file(), GetFileExInfoStandard, &fa) &&
        (fa.nFileSizeHigh || fa.nFileSizeLow > 512 * 1024)) {
        WCHAR old[MAX_PATH];
        swprintf(old, MAX_PATH, L"%ls\\log.old.txt", settings_dir());
        MoveFileExW(settings_log_file(), old, MOVEFILE_REPLACE_EXISTING);
    }
}

/* ------------------------------------------------------------------ */
/* Small UI helpers                                                    */
/* ------------------------------------------------------------------ */

static int box(UINT flags, const WCHAR *fmt, ...)
{
    WCHAR text[4096];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf(text, COUNT_OF(text) - 1, fmt, ap);
    va_end(ap);
    text[COUNT_OF(text) - 1] = 0;
    return MessageBoxW(NULL, text, APP_NAME, flags | MB_SETFOREGROUND | MB_TOPMOST);
}

static void hotkey_text(int action, WCHAR *buf, size_t n)
{
    settings_hotkey_text(&g_set.hk[action], buf, n);
}

static int screen_dpi(void)
{
    HDC dc = GetDC(NULL);
    int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSY) : 96;
    if (dc)
        ReleaseDC(NULL, dc);
    return dpi > 0 ? dpi : 96;
}

/* ------------------------------------------------------------------ */
/* Tray icon                                                           */
/* ------------------------------------------------------------------ */

static void tray_fill(NOTIFYICONDATAW *nid)
{
    ZeroMemory(nid, sizeof *nid);
    nid->cbSize = sizeof *nid;
    nid->hWnd = g_wnd;
    nid->uID = TRAY_ID;
}

/* The battery badge while a headset is connected, otherwise the app icon. */
static HICON current_icon(void)
{
    if (g_batt_percent >= 0) {
        int size = GetSystemMetrics(SM_CXSMICON);
        int key = (size << 16) | (g_set.battery_look << 10) | (g_light_taskbar << 9) | ((g_paused ? 1 : 0) << 8) |
                  g_batt_percent;
        if (!g_batt_icon || key != g_batt_icon_key) {
            /* The shell keeps its own copy of the icon it shows, so the old
             * handle can go as soon as the new one exists. */
            HICON icon = battery_icon_create(g_batt_percent, g_paused, size, g_set.battery_look, g_light_taskbar);
            if (icon) {
                if (g_batt_icon)
                    DestroyIcon(g_batt_icon);
                g_batt_icon = icon;
                g_batt_icon_key = key;
            }
        }
        if (g_batt_icon)
            return g_batt_icon;
    }
    return g_paused ? g_icon_off : g_icon_on;
}

static void tray_set(DWORD message)
{
    NOTIFYICONDATAW nid;
    tray_fill(&nid);
    nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE | NIF_SHOWTIP;
    nid.uCallbackMessage = WM_TPS_TRAY;
    nid.hIcon = current_icon();
    if (g_batt_percent >= 0)
        swprintf(nid.szTip, COUNT_OF(nid.szTip), L"%ls%ls\n%.60ls: %d%%", APP_NAME_PLAIN,
                 g_paused ? L" (paused)" : L"", g_batt_name, g_batt_percent);
    else
        swprintf(nid.szTip, COUNT_OF(nid.szTip), L"%ls%ls", APP_NAME_PLAIN, g_paused ? L" (paused)" : L"");

    if (message == NIM_ADD) {
        if (Shell_NotifyIconW(NIM_ADD, &nid)) {
            nid.uVersion = NOTIFYICON_VERSION_4;
            Shell_NotifyIconW(NIM_SETVERSION, &nid);
            g_tray_added = TRUE;
            KillTimer(g_wnd, TIMER_TRAY_RETRY);
        } else {
            /* Explorer may not be ready yet (e.g. right after sign-in). */
            g_tray_added = FALSE;
            if (g_tray_retries++ < 60)
                SetTimer(g_wnd, TIMER_TRAY_RETRY, 2000, NULL);
        }
    } else if (g_tray_added) {
        Shell_NotifyIconW(NIM_MODIFY, &nid);
    }
}

static void tray_remove(void)
{
    NOTIFYICONDATAW nid;
    if (!g_tray_added)
        return;
    tray_fill(&nid);
    Shell_NotifyIconW(NIM_DELETE, &nid);
    g_tray_added = FALSE;
}

static void balloon(DWORD icon_flag, const WCHAR *title, const WCHAR *fmt, ...)
{
    NOTIFYICONDATAW nid;
    va_list ap;
    if (!g_tray_added)
        return;
    tray_fill(&nid);
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = icon_flag;
    lstrcpynW(nid.szInfoTitle, title, COUNT_OF(nid.szInfoTitle));
    va_start(ap, fmt);
    _vsnwprintf(nid.szInfo, COUNT_OF(nid.szInfo) - 1, fmt, ap);
    va_end(ap);
    nid.szInfo[COUNT_OF(nid.szInfo) - 1] = 0;
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

static HICON load_icon(int id, int size)
{
    return (HICON)LoadImageW(g_inst, MAKEINTRESOURCEW(id), IMAGE_ICON, size, size, LR_DEFAULTCOLOR);
}

static void load_icons(void)
{
    typedef HRESULT (WINAPI *LoadIconMetric_fn)(HINSTANCE, PCWSTR, int, HICON *);
    HMODULE comctl = LoadLibraryW(L"comctl32.dll");
    LoadIconMetric_fn lim = comctl ? (LoadIconMetric_fn)(generic_fn)GetProcAddress(comctl, "LoadIconMetric") : NULL;

    if (lim) { /* sharp tray icons at any display scaling */
        if (FAILED(lim(g_inst, MAKEINTRESOURCEW(IDI_APP), 0 /* LIM_SMALL */, &g_icon_on)))
            g_icon_on = NULL;
        if (FAILED(lim(g_inst, MAKEINTRESOURCEW(IDI_PAUSED), 0, &g_icon_off)))
            g_icon_off = NULL;
    }
    if (!g_icon_on)
        g_icon_on = load_icon(IDI_APP, GetSystemMetrics(SM_CXSMICON));
    if (!g_icon_off)
        g_icon_off = load_icon(IDI_PAUSED, GetSystemMetrics(SM_CXSMICON));
    g_icon_big = load_icon(IDI_APP, GetSystemMetrics(SM_CXICON));
}

/* ------------------------------------------------------------------ */
/* Bluetooth headset battery                                           */
/* ------------------------------------------------------------------ */

static void battery_refresh(void)
{
    TpsBtDevice devs[BT_MAX_DEVICES];
    WCHAR name[128] = L"";
    int pct = -1;

    if (g_set.battery_icon && !g_one_shot) {
        int n = bt_scan(devs, BT_MAX_DEVICES);
        int pick = tps_pick_battery_device(devs, n, g_set.battery_include, g_set.battery_exclude);
        if (pick >= 0) {
            pct = devs[pick].battery;
            if (!MultiByteToWideChar(CP_UTF8, 0, devs[pick].name, -1, name, COUNT_OF(name)))
                name[0] = 0;
            if (!name[0])
                lstrcpynW(name, L"Bluetooth device", COUNT_OF(name));
        }
    }
    if (pct == g_batt_percent && !wcscmp(name, g_batt_name))
        return;

    if (pct >= 0 && g_batt_percent < 0)
        app_log(L"Battery: %ls connected, %d%%", name, pct);
    else if (pct < 0)
        app_log(L"Battery: %ls is no longer shown (disconnected or turned off in settings)", g_batt_name);
    else if (wcscmp(name, g_batt_name) || pct / 10 != g_batt_percent / 10)
        app_log(L"Battery: %ls %d%%", name, pct);
    g_batt_percent = pct;
    lstrcpynW(g_batt_name, name, COUNT_OF(g_batt_name));
    tray_set(NIM_MODIFY);
}

/* Is the taskbar light? (Settings > Personalization > Colours) */
static int read_light_taskbar(void)
{
    DWORD value = 0, size = sizeof value;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"SystemUsesLightTheme", RRF_RT_REG_DWORD, NULL, &value, &size) != ERROR_SUCCESS)
        return 0; /* dark is the Windows 11 default */
    return value != 0;
}

/* Windows needs a moment after a (dis)connect before the values settle. */
static void battery_refresh_soon(DWORD ms)
{
    if (!g_one_shot && g_wnd)
        SetTimer(g_wnd, TIMER_BATTERY_SOON, ms, NULL);
}

static void menu_escape(const WCHAR *in, WCHAR *out, size_t n)
{
    size_t j = 0;
    for (; *in && j + 2 < n; in++) {
        if (*in == L'&')
            out[j++] = L'&'; /* "&&" shows a single "&" in menus */
        out[j++] = *in;
    }
    out[j] = 0;
}

/* ------------------------------------------------------------------ */
/* Start with Windows                                                  */
/* ------------------------------------------------------------------ */

static void exe_path(WCHAR *buf, DWORD n)
{
    DWORD len = GetModuleFileNameW(NULL, buf, n);
    if (!len || len >= n)
        buf[0] = 0;
}

static BOOL autostart_enabled(void)
{
    WCHAR value[MAX_PATH * 2], exe[MAX_PATH];
    DWORD size = sizeof value;
    if (RegGetValueW(HKEY_CURRENT_USER, RUN_KEY, APP_ID, RRF_RT_REG_SZ, NULL, value, &size) != ERROR_SUCCESS)
        return FALSE;
    exe_path(exe, MAX_PATH);
    CharLowerW(value);
    CharLowerW(exe);
    return exe[0] && wcsstr(value, exe) != NULL;
}

static BOOL autostart_set(BOOL on)
{
    HKEY key;
    LONG r;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL) != ERROR_SUCCESS)
        return FALSE;
    if (on) {
        WCHAR exe[MAX_PATH], cmd[MAX_PATH + 4];
        exe_path(exe, MAX_PATH);
        swprintf(cmd, COUNT_OF(cmd), L"\"%ls\"", exe);
        r = RegSetValueExW(key, APP_ID, 0, REG_SZ, (const BYTE *)cmd, (DWORD)((wcslen(cmd) + 1) * sizeof(WCHAR)));
    } else {
        r = RegDeleteValueW(key, APP_ID);
        if (r == ERROR_FILE_NOT_FOUND)
            r = ERROR_SUCCESS;
    }
    RegCloseKey(key);
    app_log(L"Start with Windows %ls: %ls", on ? L"on" : L"off", r == ERROR_SUCCESS ? L"ok" : L"failed");
    return r == ERROR_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Shortcuts                                                           */
/* ------------------------------------------------------------------ */

static void build_hook_config(HookConfig *hc)
{
    int a;
    ZeroMemory(hc, sizeof *hc);
    hc->notify = g_wnd;
    hc->notify_msg = WM_TPS_HOOKACTION;
    lstrcpynA(hc->targets[TPS_TARGET_BROWSERS], g_set.browsers, (int)sizeof hc->targets[0]);
    lstrcpynA(hc->targets[TPS_TARGET_SHEETS], g_set.sheet_apps, (int)sizeof hc->targets[0]);
    for (a = 1; a < TPS_ACT_COUNT && hc->nbind < TPS_MAX_BINDINGS; a++) {
        TpsBinding *b = &hc->bind[hc->nbind++];
        b->hk = g_set.hk[a];
        b->action = a;
        if (a != TPS_ACT_HIBERNATE && a != TPS_ACT_SLEEP) {
            b->needs_target = a == TPS_ACT_NEXT_TAB || a == TPS_ACT_PREV_TAB ? TPS_TARGET_BROWSERS
                                                                            : TPS_TARGET_SHEETS;
            b->repeat = 1;
            b->enabled = g_set.hk[a].vk != 0;
        } else {
            /* Power shortcuts normally use RegisterHotKey (works even when an
             * admin window is active). The hook only takes over if another
             * program already owns the combination. */
            b->needs_target = 0;
            b->repeat = 0;
            b->enabled = g_set.hk[a].vk != 0 && !g_registered[a];
        }
    }
}

static void apply_settings(void)
{
    int a;
    DWORD err = 0;
    HookConfig hc;
    WCHAR hk[64];

    for (a = 0; a < TPS_ACT_COUNT; a++) {
        if (g_registered[a]) {
            UnregisterHotKey(g_wnd, a);
            g_registered[a] = FALSE;
        }
    }
    if (!g_paused) {
        for (a = TPS_ACT_HIBERNATE; a <= TPS_ACT_SLEEP; a++) {
            if (!g_set.hk[a].vk)
                continue;
            if (RegisterHotKey(g_wnd, a, g_set.hk[a].mods | MOD_NOREPEAT, g_set.hk[a].vk)) {
                g_registered[a] = TRUE;
            } else {
                err = GetLastError();
                hotkey_text(a, hk, COUNT_OF(hk));
                app_log(L"%ls is already registered by another program (error %lu); the keyboard hook handles it instead",
                        hk, err);
            }
        }
    }

    build_hook_config(&hc);
    hook_set_paused(g_paused);
    if (hook_is_running()) {
        hook_update(&hc);
    } else if (!hook_start(&hc, &err)) {
        box(MB_OK | MB_ICONERROR,
            L"Windows refused to install the keyboard hook (error %lu), so the tab and sheet shortcuts won't work.\n\n"
            L"Sleep and hibernate shortcuts still work.", err);
    }
}

static void restart_hook(const WCHAR *why)
{
    HookConfig hc;
    DWORD err = 0;
    if (!hook_is_running() || g_one_shot)
        return;
    build_hook_config(&hc);
    if (hook_start(&hc, &err))
        app_log(L"Keyboard hook reinstalled (%ls)", why);
    else
        app_log(L"Keyboard hook could not be reinstalled after %ls (error %lu)", why, err);
}

/* If keys were still held when the PC went to sleep, Windows can think they
 * are down after it wakes. Release any modifier that looks stuck. */
static void release_stuck_modifiers(void)
{
    static const WORD mods[] = { VK_LCONTROL, VK_RCONTROL, VK_LSHIFT, VK_RSHIFT,
                                 VK_LMENU, VK_RMENU, VK_LWIN, VK_RWIN };
    TpsKey keys[TPS_MAX_KEYS];
    int n = 0;
    size_t i;
    BOOL alt_or_win = FALSE;
    for (i = 0; i < COUNT_OF(mods); i++) {
        if (GetAsyncKeyState(mods[i]) & 0x8000) {
            if (mods[i] == VK_LMENU || mods[i] == VK_RMENU || mods[i] == VK_LWIN || mods[i] == VK_RWIN)
                alt_or_win = TRUE;
        }
    }
    if (alt_or_win) {
        keys[n].vk = TPS_VK_MASK; keys[n++].up = 0;
        keys[n].vk = TPS_VK_MASK; keys[n++].up = 1;
    }
    for (i = 0; i < COUNT_OF(mods); i++) {
        if (GetAsyncKeyState(mods[i]) & 0x8000) {
            keys[n].vk = mods[i];
            keys[n++].up = 1;
        }
    }
    if (n) {
        hook_send_keys(keys, n);
        app_log(L"Released %d stuck key(s) after waking up", alt_or_win ? n - 2 : n);
    }
}

/* ------------------------------------------------------------------ */
/* Power actions                                                       */
/* ------------------------------------------------------------------ */

static BOOL wait_for_key_release(UINT vk, DWORD timeout_ms)
{
    static const int mods[] = { VK_SHIFT, VK_CONTROL, VK_MENU, VK_LWIN, VK_RWIN };
    DWORD start = GetTickCount();
    for (;;) {
        BOOL held = FALSE;
        size_t i;
        for (i = 0; i < COUNT_OF(mods); i++)
            if (GetAsyncKeyState(mods[i]) & 0x8000)
                held = TRUE;
        if (vk && (GetAsyncKeyState((int)vk) & 0x8000))
            held = TRUE;
        if (!held)
            return TRUE;
        if (GetTickCount() - start >= timeout_ms)
            return FALSE;
        Sleep(15);
    }
}

static DWORD WINAPI power_thread(LPVOID param)
{
    PowerJob *job = (PowerJob *)param;
    PowerOutcome *o = (PowerOutcome *)calloc(1, sizeof *o);
    if (o) {
        o->action = job->action;
        o->keys_released = wait_for_key_release(job->vk, 5000);
        if (job->delay_ms > 0)
            Sleep((DWORD)job->delay_ms);
        if (job->action == TPS_ACT_HIBERNATE)
            o->result = power_hibernate(&o->error);
        else
            o->result = power_sleep(job->sleep_method, job->wnd, &o->error, &o->via);
        if (!PostMessageW(job->wnd, WM_TPS_POWERDONE, 0, (LPARAM)o)) {
            free(o);
            InterlockedExchange(&g_power_busy, 0);
        }
    } else {
        InterlockedExchange(&g_power_busy, 0);
    }
    free(job);
    return 0;
}

static void start_power(int action, UINT vk, int delay_ms)
{
    PowerJob *job;
    HANDLE t;
    if (InterlockedCompareExchange(&g_power_busy, 1, 0) != 0) {
        app_log(L"%ls ignored: a sleep/hibernate request is already in progress", settings_action_name(action));
        return;
    }
    job = (PowerJob *)calloc(1, sizeof *job);
    if (!job) {
        InterlockedExchange(&g_power_busy, 0);
        return;
    }
    job->action = action;
    job->vk = vk;
    job->delay_ms = delay_ms;
    job->sleep_method = g_set.sleep_method;
    job->wnd = g_wnd;
    app_log(L"%ls requested", settings_action_name(action));
    t = CreateThread(NULL, 0, power_thread, job, 0, NULL);
    if (t) {
        CloseHandle(t);
    } else {
        free(job);
        InterlockedExchange(&g_power_busy, 0);
    }
}

static void maybe_finish_one_shot(void)
{
    if (g_one_shot && !g_diag && !g_hiber_busy && !g_power_busy)
        DestroyWindow(g_wnd);
}

static void show_diagnostics(void);

static void offer_diagnostics(const WCHAR *text)
{
    if (box(MB_YESNO | MB_ICONWARNING, L"%ls\n\nOpen power diagnostics?", text) == IDYES)
        show_diagnostics();
}

static DWORD WINAPI hibernation_thread(LPVOID param)
{
    DWORD exit_code = 0, err = 0;
    BOOL ok = power_turn_on_hibernation(&exit_code, &err);
    if (!PostMessageW((HWND)param, WM_TPS_HIBERDONE, (WPARAM)ok, (LPARAM)(ok ? exit_code : err)))
        InterlockedExchange(&g_hiber_busy, 0);
    return 0;
}

static void start_turn_on_hibernation(void)
{
    HANDLE t;
    if (InterlockedCompareExchange(&g_hiber_busy, 1, 0) != 0)
        return;
    t = CreateThread(NULL, 0, hibernation_thread, g_wnd, 0, NULL);
    if (t)
        CloseHandle(t);
    else
        InterlockedExchange(&g_hiber_busy, 0);
}

static void ask_turn_on_hibernation(int why)
{
    const WCHAR *problem =
        why == TPS_HIB_REDUCED
            ? L"Hibernation is set to \"reduced\" on this PC. In that mode Windows only uses it for "
              L"Fast Startup, so the PC can't hibernate."
            : L"Hibernation is turned off on this PC, so it can't hibernate.";
    if (box(MB_YESNO | MB_ICONQUESTION,
            L"%ls\n\nTurn hibernation on now? Windows will ask for administrator permission.\n\n"
            L"This runs:\n    powercfg /hibernate on\n    powercfg /hibernate /type full\n\n"
            L"(The hibernation file takes about as much disk space as 40%% of your RAM.)",
            problem) == IDYES)
        start_turn_on_hibernation();
}

static void on_hibernation_done(BOOL launched, DWORD code)
{
    TpsPowerCaps caps;
    WCHAR hk[64], err[256];

    InterlockedExchange(&g_hiber_busy, 0);
    if (!launched) {
        if (code == ERROR_CANCELLED) {
            box(MB_OK | MB_ICONINFORMATION, L"Hibernation was not changed: administrator permission was not given.");
        } else {
            power_error_text(code, err, COUNT_OF(err));
            box(MB_OK | MB_ICONERROR, L"Could not run powercfg: %ls (error %lu).", err, code);
        }
    } else {
        power_get_caps(&caps);
        hotkey_text(TPS_ACT_HIBERNATE, hk, COUNT_OF(hk));
        if (tps_check_hibernate(&caps) == TPS_HIB_OK) {
            app_log(L"Hibernation is now available");
            box(MB_OK | MB_ICONINFORMATION, L"Hibernation is on.\n\nPress %ls any time to hibernate.", hk);
        } else {
            WCHAR msg[512];
            swprintf(msg, COUNT_OF(msg),
                     L"powercfg ran (exit code %lu), but Windows still reports that this PC can't hibernate.",
                     code);
            offer_diagnostics(msg);
        }
    }
    maybe_finish_one_shot();
}

static void on_power_done(PowerOutcome *o)
{
    WCHAR err[256], msg[768];
    const WCHAR *what = settings_action_name(o->action);

    InterlockedExchange(&g_power_busy, 0);
    switch (o->result) {
    case PR_OK:
        if (!o->keys_released)
            release_stuck_modifiers();
        break;
    case PR_HIB_DISABLED:
        ask_turn_on_hibernation(TPS_HIB_DISABLED);
        break;
    case PR_HIB_REDUCED:
        ask_turn_on_hibernation(TPS_HIB_REDUCED);
        break;
    case PR_HIB_UNSUPPORTED:
        offer_diagnostics(L"Windows reports that this PC can't hibernate (hibernation is not supported "
                          L"or is blocked, for example by a group policy).");
        break;
    case PR_SLEEP_UNSUPPORTED:
        offer_diagnostics(L"Windows reports that no sleep mode is available on this PC.");
        break;
    default:
        power_error_text(o->error, err, COUNT_OF(err));
        swprintf(msg, COUNT_OF(msg), L"%ls failed: %ls (error %lu).", what, err, o->error);
        offer_diagnostics(msg);
        break;
    }
    free(o);
    maybe_finish_one_shot();
}

static void on_shortcut(int action)
{
    if (g_paused || g_one_shot)
        return;
    if (action == TPS_ACT_HIBERNATE || action == TPS_ACT_SLEEP) {
        /* The foreground app saw Ctrl+Alt go down but not the H/S key;
         * tap the mask key so releasing Alt doesn't open its menu. */
        if ((GetAsyncKeyState(VK_MENU) | GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN)) & 0x8000) {
            TpsKey mask[2];
            mask[0].vk = TPS_VK_MASK; mask[0].up = 0;
            mask[1].vk = TPS_VK_MASK; mask[1].up = 1;
            hook_send_keys(mask, 2);
        }
        start_power(action, g_set.hk[action].vk, g_set.delay_ms);
    }
}

/* ------------------------------------------------------------------ */
/* Diagnostics window                                                  */
/* ------------------------------------------------------------------ */

static LRESULT CALLBACK diag_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE: {
        const CREATESTRUCTW *cs = (const CREATESTRUCTW *)lp;
        HWND edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", (const WCHAR *)cs->lpCreateParams,
                                    WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE |
                                    ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL,
                                    0, 0, 0, 0, h, (HMENU)(INT_PTR)1, g_inst, NULL);
        if (edit && g_mono_font)
            SendMessageW(edit, WM_SETFONT, (WPARAM)g_mono_font, TRUE);
        return 0;
    }
    case WM_SIZE:
        MoveWindow(GetDlgItem(h, 1), 0, 0, LOWORD(lp), HIWORD(lp), TRUE);
        return 0;
    case WM_SETFOCUS:
        SetFocus(GetDlgItem(h, 1));
        return 0;
    case WM_DESTROY:
        g_diag = NULL;
        if (g_one_shot)
            PostMessageW(g_wnd, WM_NULL, 0, 0);
        maybe_finish_one_shot();
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static void show_diagnostics(void)
{
    WCHAR *text;
    HCURSOR old;
    int dpi;

    if (g_diag) {
        ShowWindow(g_diag, SW_RESTORE);
        SetForegroundWindow(g_diag);
        return;
    }
    old = SetCursor(LoadCursorW(NULL, IDC_WAIT));
    text = power_diagnostics(&g_set);
    SetCursor(old);
    if (!text)
        return;

    dpi = screen_dpi();
    if (!g_mono_font)
        g_mono_font = CreateFontW(-MulDiv(10, dpi, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                  DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                  CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
    g_diag = CreateWindowExW(0, DIAG_CLASS, L"Power diagnostics - " APP_NAME, WS_OVERLAPPEDWINDOW,
                             CW_USEDEFAULT, CW_USEDEFAULT, MulDiv(820, dpi, 96), MulDiv(600, dpi, 96),
                             NULL, NULL, g_inst, text);
    free(text);
    if (g_diag) {
        ShowWindow(g_diag, SW_SHOW);
        SetForegroundWindow(g_diag);
    }
}

/* ------------------------------------------------------------------ */
/* Menu, about, welcome                                                */
/* ------------------------------------------------------------------ */

static void shortcuts_summary(WCHAR *buf, size_t n)
{
    WCHAR next[64], prev[64], hib[64], slp[64], browsers[512];
    WCHAR next_sheet[64], prev_sheet[64], sheet_apps[512];
    hotkey_text(TPS_ACT_NEXT_TAB, next, COUNT_OF(next));
    hotkey_text(TPS_ACT_PREV_TAB, prev, COUNT_OF(prev));
    hotkey_text(TPS_ACT_HIBERNATE, hib, COUNT_OF(hib));
    hotkey_text(TPS_ACT_SLEEP, slp, COUNT_OF(slp));
    hotkey_text(TPS_ACT_NEXT_SHEET, next_sheet, COUNT_OF(next_sheet));
    hotkey_text(TPS_ACT_PREV_SHEET, prev_sheet, COUNT_OF(prev_sheet));
    settings_list_text(g_set.browsers, browsers, COUNT_OF(browsers));
    settings_list_text(g_set.sheet_apps, sheet_apps, COUNT_OF(sheet_apps));
    swprintf(buf, n,
             L"    %ls  -  next tab\n"
             L"    %ls  -  previous tab\n"
             L"    %ls  -  hibernate\n"
             L"    %ls  -  sleep\n"
             L"    %ls  -  next Excel sheet\n"
             L"    %ls  -  previous Excel sheet\n\n"
             L"Tab switching works in: %.400ls\nSheet switching works in: %.400ls\n(in other programs those keys work as usual)",
             next, prev, hib, slp, next_sheet, prev_sheet, browsers, sheet_apps);
}

static const WCHAR *hibernate_status_text(void)
{
    TpsPowerCaps caps;
    power_get_caps(&caps);
    switch (tps_check_hibernate(&caps)) {
    case TPS_HIB_OK:
        return L"ready";
    case TPS_HIB_DISABLED:
        return L"turned off on this PC (use \"Turn on hibernation...\" in the tray menu)";
    case TPS_HIB_REDUCED:
        return L"set to \"reduced\" on this PC (use \"Turn on hibernation...\" in the tray menu)";
    default:
        return L"not supported on this PC (see Power diagnostics)";
    }
}

static void show_about(void)
{
    WCHAR summary[1800], battery_text[200];
    TpsPowerCaps caps;
    power_get_caps(&caps);
    if (!g_set.battery_icon)
        lstrcpynW(battery_text, L"off (ShowInIcon=0 in the settings)", COUNT_OF(battery_text));
    else if (g_batt_percent >= 0)
        swprintf(battery_text, COUNT_OF(battery_text), L"%.100ls, %d%%", g_batt_name, g_batt_percent);
    else
        lstrcpynW(battery_text, L"no connected Bluetooth device reports its battery right now",
                  COUNT_OF(battery_text));
    shortcuts_summary(summary, COUNT_OF(summary));
    box(MB_OK | MB_ICONINFORMATION,
        L"%ls %ls\n\n%ls\n\nSleep uses: %ls\nHibernate: %ls\nBluetooth devices battery notification: %ls\n\n"
        L"Settings: %ls\nLog: %ls\n\n"
        L"Tip: you can also run the program with --sleep or --hibernate (for example from a desktop shortcut).",
        APP_NAME, APP_VERSION, summary,
        power_via_text(tps_choose_sleep(&caps, g_set.sleep_method)), hibernate_status_text(),
        battery_text, settings_file(), settings_log_file());
}

static void show_welcome(void)
{
    WCHAR summary[1800];
    TpsPowerCaps caps;
    const WCHAR *note = L"";

    power_get_caps(&caps);
    switch (tps_check_hibernate(&caps)) {
    case TPS_HIB_DISABLED:
        note = L"\n\nNote: hibernation is turned off on this PC right now. The first time you use the "
               L"hibernate shortcut, you'll be offered to turn it on.";
        break;
    case TPS_HIB_REDUCED:
        note = L"\n\nNote: hibernation is set to \"reduced\" on this PC right now. The first time you use "
               L"the hibernate shortcut, you'll be offered to fix that.";
        break;
    case TPS_HIB_UNSUPPORTED:
        note = L"\n\nNote: Windows says this PC can't hibernate. See Power diagnostics in the tray menu.";
        break;
    default:
        break;
    }
    shortcuts_summary(summary, COUNT_OF(summary));
    if (box(MB_YESNO | MB_ICONINFORMATION,
            L"%ls is running. Its icon is in the notification area of the taskbar "
            L"(click the ^ arrow if you don't see it).\n\n%ls%ls\n\n"
            L"Start %ls automatically when you sign in to Windows?",
            APP_NAME, summary, note, APP_NAME) == IDYES)
        autostart_set(TRUE);
}

static void show_settings_problems(void)
{
    if (g_set.problems[0])
        box(MB_OK | MB_ICONWARNING,
            L"Some lines in the settings file were not understood:\n\n%ls\nFile: %ls",
            g_set.problems, settings_file());
}

static void append_info_item(HMENU m, int action)
{
    WCHAR text[160], hk[64];
    hotkey_text(action, hk, COUNT_OF(hk));
    swprintf(text, COUNT_OF(text), L"%ls\t%ls", settings_action_name(action), hk);
    AppendMenuW(m, MF_STRING | MF_GRAYED, IDM_NONE, text);
}

static void append_radio(HMENU menu, UINT id, const WCHAR *text, BOOL checked)
{
    MENUITEMINFOW mii;
    ZeroMemory(&mii, sizeof mii);
    mii.cbSize = sizeof mii;
    mii.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_STRING;
    mii.fType = MFT_STRING | MFT_RADIOCHECK;
    mii.fState = checked ? MFS_CHECKED : MFS_UNCHECKED;
    mii.wID = id;
    mii.dwTypeData = (LPWSTR)text;
    InsertMenuItemW(menu, (UINT)GetMenuItemCount(menu), TRUE, &mii);
}

/* "Bluetooth devices battery notification": which device the icon shows, and which it never shows. */
static void append_battery_menu(HMENU m)
{
    HMENU sub = CreatePopupMenu();
    TpsBtDevice devs[BT_MAX_DEVICES];
    BOOL automatic = tps_list_is_empty(g_set.battery_include);
    WCHAR wide[128], esc[260], text[320];
    char items[sizeof g_set.battery_exclude], *item, *next;
    int n, i;

    if (!sub)
        return;
    /* devices that report a battery level, plus any named in the lists */
    n = bt_scan(devs, BT_MAX_DEVICES);
    g_menu_ndevs = 0;
    for (i = 0; i < n; i++)
        if (devs[i].name[0] && (devs[i].battery >= 0 || tps_list_hits(g_set.battery_include, devs[i].name) ||
                                tps_list_hits(g_set.battery_exclude, devs[i].name)))
            g_menu_devs[g_menu_ndevs++] = devs[i];

    AppendMenuW(sub, MF_STRING | (g_set.battery_icon ? MF_CHECKED : 0), IDM_BATT_SHOW, L"Show the battery in the tray icon");
    AppendMenuW(sub, MF_SEPARATOR, 0, NULL);
    AppendMenuW(sub, MF_STRING | MF_GRAYED, IDM_NONE, L"Show the battery of");
    append_radio(sub, IDM_BATT_AUTO, L"Automatic: headphones and headsets", automatic);
    for (i = 0; i < g_menu_ndevs; i++) {
        const TpsBtDevice *d = &g_menu_devs[i];
        if (!MultiByteToWideChar(CP_UTF8, 0, d->name, -1, wide, COUNT_OF(wide)))
            wide[0] = 0;
        menu_escape(wide, esc, COUNT_OF(esc));
        if (d->connected == 1 && d->battery >= 0)
            swprintf(text, COUNT_OF(text), L"%ls\t%d%%", esc, d->battery);
        else
            swprintf(text, COUNT_OF(text), L"%ls\tnot connected", esc);
        append_radio(sub, IDM_BATT_PICK + i, text, !automatic && tps_list_hits(g_set.battery_include, d->name));
    }
    if (g_menu_ndevs == 0)
        AppendMenuW(sub, MF_STRING | MF_GRAYED, IDM_NONE, L"No Bluetooth device reports a battery level yet");

    AppendMenuW(sub, MF_SEPARATOR, 0, NULL);
    AppendMenuW(sub, MF_STRING | MF_GRAYED, IDM_NONE, L"Never show");
    for (i = 0; i < g_menu_ndevs; i++) {
        if (!MultiByteToWideChar(CP_UTF8, 0, g_menu_devs[i].name, -1, wide, COUNT_OF(wide)))
            wide[0] = 0;
        menu_escape(wide, esc, COUNT_OF(esc));
        AppendMenuW(sub, MF_STRING | (tps_list_hits(g_set.battery_exclude, g_menu_devs[i].name) ? MF_CHECKED : 0),
                    IDM_BATT_HIDE + i, esc);
    }
    /* Exclude entries that match none of the devices above (e.g. typed by hand) */
    g_menu_nhidden = 0;
    lstrcpynA(items, g_set.battery_exclude, (int)sizeof items);
    for (item = items; item && *item && g_menu_nhidden < MAX_HIDDEN; item = next) {
        char *end;
        BOOL matches = FALSE;
        next = strpbrk(item, ",;");
        if (next)
            *next++ = 0;
        while (*item == ' ' || *item == '\t')
            item++;
        end = item + strlen(item);
        while (end > item && (end[-1] == ' ' || end[-1] == '\t'))
            *--end = 0;
        if (!*item)
            continue;
        for (i = 0; i < g_menu_ndevs && !matches; i++)
            matches = tps_list_hits(item, g_menu_devs[i].name);
        if (matches)
            continue;
        lstrcpynA(g_menu_hidden[g_menu_nhidden], item, (int)sizeof g_menu_hidden[0]);
        if (!MultiByteToWideChar(CP_UTF8, 0, item, -1, wide, COUNT_OF(wide)))
            wide[0] = 0;
        menu_escape(wide, esc, COUNT_OF(esc));
        AppendMenuW(sub, MF_STRING | MF_CHECKED, IDM_BATT_UNHIDE + g_menu_nhidden, esc);
        g_menu_nhidden++;
    }
    AppendMenuW(sub, MF_SEPARATOR, 0, NULL);
    AppendMenuW(sub, MF_STRING, IDM_EDIT_SETTINGS, L"Edit settings...");
    AppendMenuW(m, MF_POPUP, (UINT_PTR)sub, L"Bluetooth devices battery notification");
}

static void battery_menu_command(int id)
{
    char include[sizeof g_set.battery_include], exclude[sizeof g_set.battery_exclude];
    int show = g_set.battery_icon;

    lstrcpynA(include, g_set.battery_include, (int)sizeof include);
    lstrcpynA(exclude, g_set.battery_exclude, (int)sizeof exclude);
    if (id == IDM_BATT_SHOW) {
        show = !show;
    } else if (id == IDM_BATT_AUTO) {
        include[0] = 0;
    } else if (id >= IDM_BATT_PICK && id < IDM_BATT_PICK + g_menu_ndevs) {
        /* only this device; and it can't be hidden at the same time */
        const char *name = g_menu_devs[id - IDM_BATT_PICK].name;
        tps_list_add("", name, include, sizeof include);
        tps_list_remove_hits(g_set.battery_exclude, name, exclude, sizeof exclude);
        show = 1;
    } else if (id >= IDM_BATT_HIDE && id < IDM_BATT_HIDE + g_menu_ndevs) {
        const char *name = g_menu_devs[id - IDM_BATT_HIDE].name;
        if (tps_list_hits(g_set.battery_exclude, name)) {
            tps_list_remove_hits(g_set.battery_exclude, name, exclude, sizeof exclude);
        } else {
            tps_list_add(g_set.battery_exclude, name, exclude, sizeof exclude);
            tps_list_remove_hits(g_set.battery_include, name, include, sizeof include);
        }
    } else if (id >= IDM_BATT_UNHIDE && id < IDM_BATT_UNHIDE + g_menu_nhidden) {
        tps_list_remove_hits(g_set.battery_exclude, g_menu_hidden[id - IDM_BATT_UNHIDE], exclude, sizeof exclude);
    } else {
        return;
    }
    settings_save_battery(show, include, exclude);
    settings_load(&g_set);
    app_log(L"Bluetooth devices battery notification settings changed from the tray menu");
    battery_refresh();
    tray_set(NIM_MODIFY);
}

static void show_menu(int x, int y)
{
    HMENU m = CreatePopupMenu();
    MENUITEMINFOW mii;
    TpsPowerCaps caps;
    UINT flags = TPM_RIGHTBUTTON | TPM_BOTTOMALIGN;

    if (!m)
        return;
    AppendMenuW(m, MF_STRING, IDM_ABOUT, APP_NAME_MENU);
    ZeroMemory(&mii, sizeof mii);
    mii.cbSize = sizeof mii;
    mii.fMask = MIIM_STATE;
    mii.fState = MFS_DEFAULT;
    SetMenuItemInfoW(m, IDM_ABOUT, FALSE, &mii);
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    if (g_batt_percent >= 0) {
        WCHAR name[260], text[320];
        menu_escape(g_batt_name, name, COUNT_OF(name));
        swprintf(text, COUNT_OF(text), L"%.100ls battery\t%d%%", name, g_batt_percent);
        AppendMenuW(m, MF_STRING | MF_GRAYED, IDM_NONE, text);
        AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    }
    append_info_item(m, TPS_ACT_NEXT_TAB);
    append_info_item(m, TPS_ACT_PREV_TAB);
    append_info_item(m, TPS_ACT_HIBERNATE);
    append_info_item(m, TPS_ACT_SLEEP);
    append_info_item(m, TPS_ACT_NEXT_SHEET);
    append_info_item(m, TPS_ACT_PREV_SHEET);
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, IDM_SLEEP_NOW, L"Sleep now");
    AppendMenuW(m, MF_STRING, IDM_HIBERNATE_NOW, L"Hibernate now");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING | (g_paused ? MF_CHECKED : 0), IDM_PAUSE, L"Pause shortcuts");
    AppendMenuW(m, MF_STRING | (autostart_enabled() ? MF_CHECKED : 0), IDM_AUTOSTART, L"Start with Windows");
    append_battery_menu(m);
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    power_get_caps(&caps);
    if (tps_check_hibernate(&caps) != TPS_HIB_OK)
        AppendMenuW(m, MF_STRING, IDM_TURN_ON_HIBERNATION, L"Turn on hibernation...");
    AppendMenuW(m, MF_STRING, IDM_DIAGNOSTICS, L"Power diagnostics...");
    AppendMenuW(m, MF_STRING, IDM_EDIT_SETTINGS, L"Edit settings...");
    AppendMenuW(m, MF_STRING, IDM_RELOAD, L"Reload settings");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, IDM_EXIT, L"Exit");

    flags |= GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN : TPM_LEFTALIGN;
    SetForegroundWindow(g_wnd);
    TrackPopupMenuEx(m, flags, x, y, g_wnd, NULL);
    PostMessageW(g_wnd, WM_NULL, 0, 0);
    DestroyMenu(m);
}

static void on_menu(int id)
{
    TpsPowerCaps caps;
    if (id >= IDM_BATT_SHOW) {
        battery_menu_command(id);
        return;
    }
    switch (id) {
    case IDM_SLEEP_NOW:
        start_power(TPS_ACT_SLEEP, 0, g_set.delay_ms > 1000 ? g_set.delay_ms : 1000);
        break;
    case IDM_HIBERNATE_NOW:
        start_power(TPS_ACT_HIBERNATE, 0, g_set.delay_ms > 1000 ? g_set.delay_ms : 1000);
        break;
    case IDM_PAUSE:
        g_paused = !g_paused;
        app_log(L"Shortcuts %ls", g_paused ? L"paused" : L"resumed");
        apply_settings();
        tray_set(NIM_MODIFY);
        break;
    case IDM_AUTOSTART:
        if (!autostart_set(!autostart_enabled()))
            box(MB_OK | MB_ICONERROR, L"Could not change the \"Start with Windows\" setting.");
        break;
    case IDM_TURN_ON_HIBERNATION:
        power_get_caps(&caps);
        if (tps_check_hibernate(&caps) == TPS_HIB_UNSUPPORTED)
            offer_diagnostics(L"Windows reports that this PC can't hibernate.");
        else
            ask_turn_on_hibernation(tps_check_hibernate(&caps));
        break;
    case IDM_DIAGNOSTICS:
        show_diagnostics();
        break;
    case IDM_EDIT_SETTINGS: {
        WCHAR args[MAX_PATH + 4];
        swprintf(args, COUNT_OF(args), L"\"%ls\"", settings_file());
        if ((INT_PTR)ShellExecuteW(NULL, L"open", L"notepad.exe", args, NULL, SW_SHOWNORMAL) <= 32)
            ShellExecuteW(NULL, L"open", settings_file(), NULL, NULL, SW_SHOWNORMAL);
        break;
    }
    case IDM_RELOAD:
        settings_load(&g_set);
        apply_settings();
        battery_refresh();
        tray_set(NIM_MODIFY); /* Style may have changed */
        if (g_set.problems[0])
            show_settings_problems();
        else
            balloon(NIIF_INFO, APP_NAME, L"Settings reloaded.");
        app_log(L"Settings reloaded");
        break;
    case IDM_ABOUT:
        show_about();
        break;
    case IDM_EXIT:
        DestroyWindow(g_wnd);
        break;
    }
}

/* ------------------------------------------------------------------ */
/* Main window                                                         */
/* ------------------------------------------------------------------ */

static LRESULT CALLBACK wnd_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == g_msg_taskbar_created && g_msg_taskbar_created) {
        /* Explorer restarted: put the icon back */
        g_tray_added = FALSE;
        g_tray_retries = 0;
        if (!g_one_shot)
            tray_set(NIM_ADD);
        return 0;
    }

    switch (msg) {
    case WM_TPS_TRAY:
        switch (LOWORD(lp)) {
        case WM_CONTEXTMENU:
        case NIN_SELECT:
        case NIN_KEYSELECT:
            show_menu((short)LOWORD(wp), (short)HIWORD(wp));
            break;
        }
        return 0;

    case WM_HOTKEY:
        on_shortcut((int)wp);
        return 0;

    case WM_TPS_HOOKACTION:
        on_shortcut((int)wp);
        return 0;

    case WM_TPS_POWERDONE:
        on_power_done((PowerOutcome *)lp);
        return 0;

    case WM_TPS_HIBERDONE:
        on_hibernation_done((BOOL)wp, (DWORD)lp);
        return 0;

    case WM_TPS_ANOTHER:
        balloon(NIIF_INFO, APP_NAME, L"Already running. Right-click this icon for options.");
        return 0;

    case WM_COMMAND:
        on_menu(LOWORD(wp));
        return 0;

    case WM_TIMER:
        if (wp == TIMER_TRAY_RETRY) {
            KillTimer(h, TIMER_TRAY_RETRY);
            if (!g_tray_added)
                tray_set(NIM_ADD);
        } else if (wp == TIMER_BATTERY) {
            battery_refresh();
        } else if (wp == TIMER_BATTERY_SOON) {
            KillTimer(h, TIMER_BATTERY_SOON);
            battery_refresh();
        }
        return 0;

    case WM_SETTINGCHANGE:
        /* the light/dark theme changed: redraw the ring for the new taskbar */
        if (lp && !lstrcmpiW((LPCWSTR)lp, L"ImmersiveColorSet")) {
            int light = read_light_taskbar();
            if (light != g_light_taskbar) {
                g_light_taskbar = light;
                if (g_batt_percent >= 0)
                    tray_set(NIM_MODIFY);
            }
        }
        return 0;

    case WM_DEVICECHANGE:
        /* Sent to every top-level window when devices come and go, e.g.
         * when a Bluetooth headset connects or disconnects. */
        if (wp == DBT_DEVNODES_CHANGED)
            battery_refresh_soon(2000);
        return TRUE;

    case WM_POWERBROADCAST:
        if (wp == PBT_APMSUSPEND) {
            app_log(L"Windows is suspending");
        } else if (wp == PBT_APMRESUMEAUTOMATIC) {
            app_log(L"Windows resumed");
            restart_hook(L"resume");
            battery_refresh_soon(3000);
        } else if (wp == PBT_POWERSETTINGCHANGE && lp) {
            /* Waking from Modern Standby doesn't always send a resume
             * message, but the display always comes back on. Windows can
             * silently drop a keyboard hook while the PC sleeps, so put it
             * back then. */
            const POWERBROADCAST_SETTING *ps = (const POWERBROADCAST_SETTING *)lp;
            if (!memcmp(&ps->PowerSetting, &TPS_GUID_CONSOLE_DISPLAY_STATE, sizeof(GUID)) &&
                ps->DataLength >= sizeof(DWORD)) {
                DWORD state;
                memcpy(&state, ps->Data, sizeof state);
                if (state == 1 && g_display_state == 0) {
                    restart_hook(L"display on");
                    battery_refresh_soon(3000);
                }
                g_display_state = (int)state;
            }
        }
        return TRUE;

    case WM_WTSSESSION_CHANGE:
        if (wp == WTS_SESSION_UNLOCK) {
            restart_hook(L"unlock");
            battery_refresh_soon(3000);
        }
        return 0;

    case WM_QUERYENDSESSION:
        return TRUE;

    case WM_ENDSESSION:
        if (wp)
            hook_stop();
        return 0;

    case WM_DESTROY:
        tray_remove();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static BOOL create_main_window(void)
{
    WNDCLASSEXW wc;

    ZeroMemory(&wc, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = g_inst;
    wc.hIcon = g_icon_big;
    wc.hIconSm = g_icon_on;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = WND_CLASS;
    if (!RegisterClassExW(&wc))
        return FALSE;

    ZeroMemory(&wc, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = diag_proc;
    wc.hInstance = g_inst;
    wc.hIcon = g_icon_big;
    wc.hIconSm = g_icon_on;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = DIAG_CLASS;
    RegisterClassExW(&wc);

    /* A hidden top-level window (not message-only): it must receive the
     * TaskbarCreated broadcast and WM_POWERBROADCAST. */
    g_wnd = CreateWindowExW(WS_EX_TOOLWINDOW, WND_CLASS, APP_NAME, WS_POPUP, 0, 0, 0, 0,
                            NULL, NULL, g_inst, NULL);
    return g_wnd != NULL;
}

static int message_loop(void)
{
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (g_diag && msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE &&
            (msg.hwnd == g_diag || IsChild(g_diag, msg.hwnd))) {
            DestroyWindow(g_diag);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return (int)msg.wParam;
}

/* ------------------------------------------------------------------ */
/* Command-line modes                                                  */
/* ------------------------------------------------------------------ */

static BOOL write_utf8_file(const WCHAR *path, const WCHAR *text)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, text, -1, NULL, 0, NULL, NULL);
    char *u8;
    HANDLE f;
    DWORD written = 0;
    BOOL ok = FALSE;
    if (n <= 0)
        return FALSE;
    u8 = (char *)malloc((size_t)n);
    if (!u8)
        return FALSE;
    WideCharToMultiByte(CP_UTF8, 0, text, -1, u8, n, NULL, NULL);
    f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        ok = WriteFile(f, u8, (DWORD)(n - 1), &written, NULL);
        CloseHandle(f);
    }
    free(u8);
    return ok;
}

static int run_diagnose(const WCHAR *out_path)
{
    WCHAR *text;
    settings_load(&g_set);
    text = power_diagnostics(&g_set);
    if (!text)
        return 1;
    if (out_path) {
        write_utf8_file(out_path, text);
    } else {
        box(MB_OK, L"%ls", text);
    }
    free(text);
    return 0;
}

typedef struct {
    WCHAR text[16384];
    int failures;
} Report;

static void rep(Report *r, BOOL ok, const WCHAR *fmt, ...)
{
    WCHAR line[1024];
    va_list ap;
    size_t used = wcslen(r->text);
    va_start(ap, fmt);
    _vsnwprintf(line, COUNT_OF(line) - 1, fmt, ap);
    va_end(ap);
    line[COUNT_OF(line) - 1] = 0;
    if (!ok)
        r->failures++;
    _snwprintf(r->text + used, COUNT_OF(r->text) - used - 1, L"%ls %ls\r\n", ok ? L"ok  " : L"FAIL", line);
    r->text[COUNT_OF(r->text) - 1] = 0;
}

static void note(Report *r, const WCHAR *fmt, ...)
{
    WCHAR line[1024];
    va_list ap;
    size_t used = wcslen(r->text);
    va_start(ap, fmt);
    _vsnwprintf(line, COUNT_OF(line) - 1, fmt, ap);
    va_end(ap);
    line[COUNT_OF(line) - 1] = 0;
    _snwprintf(r->text + used, COUNT_OF(r->text) - used - 1, L"info %ls\r\n", line);
    r->text[COUNT_OF(r->text) - 1] = 0;
}

/* Non-destructive checks that the program works on this Windows (CI). */
static int run_selftest(const WCHAR *out_path)
{
    static Report r;
    TpsPowerCaps caps;
    TpsHotkey hk;
    char err[128];
    HWND w;
    int a;
    DWORD e = 0;
    HookConfig hc;
    WCHAR *diag;
    Settings defaults;

    memset(&r, 0, sizeof r);
    note(&r, L"%ls %ls self-test", APP_NAME, APP_VERSION);

    rep(&r, tps_parse_hotkey("Ctrl+Alt+Right", &hk, err, sizeof err) && hk.vk == VK_RIGHT &&
                hk.mods == (MOD_CONTROL | MOD_ALT),
        L"shortcut parser (Ctrl+Alt+Right -> MOD_CONTROL|MOD_ALT, VK_RIGHT)");

    settings_defaults(&defaults);
    rep(&r, defaults.hk[TPS_ACT_HIBERNATE].vk == 'H' && defaults.hk[TPS_ACT_SLEEP].vk == 'S' &&
                defaults.hk[TPS_ACT_PREV_TAB].vk == VK_LEFT &&
                defaults.hk[TPS_ACT_NEXT_SHEET].vk == VK_END && defaults.hk[TPS_ACT_NEXT_SHEET].mods == MOD_CONTROL &&
                defaults.hk[TPS_ACT_PREV_SHEET].vk == VK_HOME && defaults.hk[TPS_ACT_PREV_SHEET].mods == MOD_CONTROL,
        L"default shortcuts");

    settings_load(&g_set);
    rep(&r, g_set.problems[0] == 0, L"settings file loads without problems (%ls)", settings_file());

    {
        SYSTEM_POWER_CAPABILITIES spc;
        rep(&r, GetPwrCapabilities(&spc) != FALSE, L"GetPwrCapabilities");
    }
    power_get_caps(&caps);
    note(&r, L"power: aoac=%d s1=%d s2=%d s3=%d s4=%d hiberfile=%d type=%d", caps.aoac, caps.s1, caps.s2,
         caps.s3, caps.s4, caps.hiberfile_present, caps.hiberfile_type);
    note(&r, L"sleep would use: %ls", power_via_text(tps_choose_sleep(&caps, TPS_SLEEP_AUTO)));
    rep(&r, GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtPowerInformation") != NULL,
        L"ntdll!NtPowerInformation is available");
    rep(&r, power_enable_shutdown_privilege(), L"shutdown privilege can be enabled");

    w = CreateWindowExW(0, L"STATIC", L"selftest", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, g_inst, NULL);
    rep(&r, w != NULL, L"create a window");
    for (a = 1; a < TPS_ACT_COUNT && w; a++) {
        WCHAR text[64];
        BOOL ok = RegisterHotKey(w, 100 + a, defaults.hk[a].mods | MOD_NOREPEAT, defaults.hk[a].vk);
        settings_hotkey_text(&defaults.hk[a], text, COUNT_OF(text));
        if (ok) {
            UnregisterHotKey(w, 100 + a);
            note(&r, L"RegisterHotKey(%ls): free", text);
        } else {
            note(&r, L"RegisterHotKey(%ls): taken by another program (error %lu) - the hook would handle it",
                 text, GetLastError());
        }
    }
    if (w)
        DestroyWindow(w);

    g_wnd = NULL;
    ZeroMemory(&hc, sizeof hc);
    lstrcpynA(hc.targets[TPS_TARGET_BROWSERS], "chrome.exe", (int)sizeof hc.targets[0]);
    hc.bind[0].hk = defaults.hk[TPS_ACT_NEXT_TAB];
    hc.bind[0].action = TPS_ACT_NEXT_TAB;
    hc.bind[0].needs_target = TPS_TARGET_BROWSERS;
    hc.bind[0].repeat = 1;
    hc.bind[0].enabled = 1;
    hc.nbind = 1;
    rep(&r, hook_start(&hc, &e), L"install the low-level keyboard hook (error %lu)", e);
    hook_stop();

    {
        TpsBtDevice devs[BT_MAX_DEVICES];
        int n = bt_scan(devs, BT_MAX_DEVICES);
        rep(&r, n >= 0 && n <= BT_MAX_DEVICES, L"Bluetooth battery scan runs (%d device(s) found)", n);
        rep(&r, defaults.battery_icon == 1 && g_set.battery_icon == 1, L"battery notification is on by default");
    }
    {
        /* Draw battery icons the way the tray gets them (through a real
         * HICON) and check the pixels. */
        static const int sizes[] = { 16, 20, 24, 32 };
        static const int values[] = { 5, 42, 100 };
        static BYTE px[32 * 32 * 4];
        int checked = 0, bad = 0, paused, light;
        size_t si, vi;
        for (si = 0; si < COUNT_OF(sizes); si++) {
            for (vi = 0; vi < COUNT_OF(values); vi++) {
                for (paused = 0; paused < 2; paused++) {
                    for (light = 0; light < 2; light++) {
                        int sz = sizes[si], v = values[vi], ok;
                        const BYTE *centre, *top, *right, *bottom;
                        HICON icon = battery_icon_create(v, paused, sz, TPS_LOOK_RING, light);
                        checked++;
                        if (!icon || !battery_icon_read(icon, sz, px)) {
                            bad++;
                            note(&r, L"ring icon %d%% at %dpx could not be drawn", v, sz);
                            if (icon)
                                DestroyIcon(icon);
                            continue;
                        }
                        centre = px + ((size_t)(sz / 2) * sz + sz / 2) * 4;
                        top = px + ((size_t)(2 * sz / 24) * sz + 12 * sz / 24) * 4;
                        right = px + ((size_t)(12 * sz / 24) * sz + 22 * sz / 24) * 4;
                        bottom = px + ((size_t)(22 * sz / 24) * sz + 12 * sz / 24) * 4;
                        ok = px[3] == 0 && centre[3] == 255 &&
                             (paused ? abs(centre[2] - centre[0]) < 40 : centre[0] > centre[2] + 60) &&
                             top[3] >= 140 &&                          /* the level starts at the top */
                             (v >= 35 ? right[3] >= 140 : right[3] < 110) && /* ...and runs clockwise */
                             (v >= 50 ? bottom[3] >= 140 : bottom[3] < 110);
                        if (!ok) {
                            bad++;
                            note(&r, L"ring icon %d%% at %dpx (paused %d, light %d) looks wrong: corner %d, centre "
                                     L"%d/%d/%d/%d, top %d, right %d, bottom %d",
                                 v, sz, paused, light, px[3], centre[2], centre[1], centre[0], centre[3], top[3],
                                 right[3], bottom[3]);
                        }
                        DestroyIcon(icon);
                    }
                }
                {
                    /* the "number" look */
                    int sz = sizes[si], white = 0, fill = 0, i;
                    HICON icon = battery_icon_create(values[vi], 0, sz, TPS_LOOK_NUMBER, 0);
                    checked++;
                    if (!icon || !battery_icon_read(icon, sz, px)) {
                        bad++;
                        if (icon)
                            DestroyIcon(icon);
                        continue;
                    }
                    for (i = 0; i < sz * sz; i++) {
                        const BYTE *q = &px[i * 4];
                        if (q[3] != 255)
                            continue;
                        if (q[0] > 200 && q[1] > 200 && q[2] > 200)
                            white++;
                        else
                            fill++;
                    }
                    if (px[3] != 0 || white < 4 || fill < sz * 2) {
                        bad++;
                        note(&r, L"number icon %d%% at %dpx looks wrong: %d white, %d fill pixels", values[vi], sz,
                             white, fill);
                    }
                    DestroyIcon(icon);
                }
            }
        }
        rep(&r, bad == 0, L"battery icons draw correctly (%d checked)", checked);
    }

    {
        WCHAR tmp_dir[MAX_PATH], path[MAX_PATH];
        int plain, wide;
        GetTempPathW(MAX_PATH, tmp_dir);
        swprintf(path, MAX_PATH, L"%lstps-migration-test.ini", tmp_dir);
        plain = settings_selftest_migration(path, FALSE);
        wide = settings_selftest_migration(path, TRUE);
        rep(&r, plain == 1, L"old settings file gets the [Battery] section exactly once (%d)", plain);
        rep(&r, wide == 1, L"... also when the file was saved as UTF-16 (%d)", wide);
        swprintf(path, MAX_PATH, L"%lstps-battery-lists-test.ini", tmp_dir);
        rep(&r, settings_selftest_battery_lists(path),
            L"battery notification Include/Exclude save and load (an old Device= counts as Include)");
    }

    diag = power_diagnostics(&g_set);
    rep(&r, diag && wcsstr(diag, L"powercfg") != NULL, L"power diagnostics text");
    if (diag) {
        size_t used = wcslen(r.text);
        _snwprintf(r.text + used, COUNT_OF(r.text) - used - 1, L"\r\n%ls\r\n", diag);
        r.text[COUNT_OF(r.text) - 1] = 0;
        free(diag);
    }

    note(&r, L"%d failure(s)", r.failures);
    if (out_path)
        write_utf8_file(out_path, r.text);
    else
        box(MB_OK, L"%ls", r.text);
    return r.failures ? 1 : 0;
}

/* Writes a sheet of battery icons as raw BGRA ("TPSI", width, height,
 * pixels) for a visual check in CI. Rows: 16/20/24/28/32 px. Columns: ring
 * for a dark taskbar at 90/50/15 % and paused, the same for a light
 * taskbar, then the number look at 85 %. */
static int run_battery_icons(const WCHAR *out_path)
{
    static const int sizes[] = { 16, 20, 24, 28, 32 };
    static const struct { int value, paused, look, light; } cols[] = {
        { 90, 0, TPS_LOOK_RING, 0 }, { 50, 0, TPS_LOOK_RING, 0 }, { 15, 0, TPS_LOOK_RING, 0 }, { 64, 1, TPS_LOOK_RING, 0 },
        { 90, 0, TPS_LOOK_RING, 1 }, { 50, 0, TPS_LOOK_RING, 1 }, { 15, 0, TPS_LOOK_RING, 1 }, { 64, 1, TPS_LOOK_RING, 1 },
        { 85, 0, TPS_LOOK_NUMBER, 0 },
    };
    const int cell = 36, w = cell * (int)COUNT_OF(cols), h = cell * (int)COUNT_OF(sizes);
    BYTE *sheet;
    static BYTE px[32 * 32 * 4];
    size_t si, ci;
    HANDLE f;
    DWORD written, dims[2];
    BOOL ok = TRUE;

    if (!out_path)
        return 1;
    sheet = (BYTE *)calloc((size_t)w * h * 4, 1);
    if (!sheet)
        return 1;
    for (si = 0; si < COUNT_OF(sizes); si++) {
        for (ci = 0; ci < COUNT_OF(cols); ci++) {
            int sz = sizes[si], y;
            HICON icon = battery_icon_create(cols[ci].value, cols[ci].paused, sz, cols[ci].look, cols[ci].light);
            if (!icon || !battery_icon_read(icon, sz, px)) {
                ok = FALSE;
            } else {
                for (y = 0; y < sz; y++)
                    memcpy(sheet + (((size_t)si * cell + 2 + y) * w + ci * cell + 2) * 4, px + (size_t)y * sz * 4,
                           (size_t)sz * 4);
            }
            if (icon)
                DestroyIcon(icon);
        }
    }
    f = CreateFileW(out_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        free(sheet);
        return 1;
    }
    dims[0] = (DWORD)w;
    dims[1] = (DWORD)h;
    WriteFile(f, "TPSI", 4, &written, NULL);
    WriteFile(f, dims, sizeof dims, &written, NULL);
    WriteFile(f, sheet, (DWORD)((size_t)w * h * 4), &written, NULL);
    CloseHandle(f);
    free(sheet);
    return ok ? 0 : 1;
}

static int run_one_shot(int action)
{
    settings_load(&g_set);
    load_icons();
    g_one_shot = TRUE;
    if (!create_main_window())
        return 1;
    app_log(L"One-shot %ls from the command line", settings_action_name(action));
    start_power(action, 0, g_set.delay_ms > 300 ? g_set.delay_ms : 300);
    return message_loop();
}

static int run_tray_app(void)
{
    HANDLE mutex = CreateMutexW(NULL, FALSE, L"Local\\TabPowerShortcuts.SingleInstance");
    int rc;

    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND other = FindWindowW(WND_CLASS, NULL);
        if (other)
            PostMessageW(other, WM_TPS_ANOTHER, 0, 0);
        CloseHandle(mutex);
        return 0;
    }

    app_log(L"Starting %ls %ls", APP_NAME, APP_VERSION);
    settings_load(&g_set);
    load_icons();
    if (!create_main_window()) {
        box(MB_OK | MB_ICONERROR, L"Could not create the main window (error %lu).", GetLastError());
        return 1;
    }

    g_msg_taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    if (g_msg_taskbar_created)
        ChangeWindowMessageFilterEx(g_wnd, g_msg_taskbar_created, MSGFLT_ALLOW, NULL);
    tray_set(NIM_ADD);
    WTSRegisterSessionNotification(g_wnd, NOTIFY_FOR_THIS_SESSION);
    g_display_notify = RegisterPowerSettingNotification(g_wnd, &TPS_GUID_CONSOLE_DISPLAY_STATE,
                                                        DEVICE_NOTIFY_WINDOW_HANDLE);

    apply_settings();
    g_light_taskbar = read_light_taskbar();
    battery_refresh();
    SetTimer(g_wnd, TIMER_BATTERY, BATTERY_POLL_MS, NULL);
    show_settings_problems();

    if (!settings_get_state(L"FirstRunDone", 0)) {
        settings_set_state(L"FirstRunDone", 1);
        show_welcome();
    }

    rc = message_loop();

    hook_stop();
    if (g_batt_icon)
        DestroyIcon(g_batt_icon);
    if (g_display_notify)
        UnregisterPowerSettingNotification(g_display_notify);
    WTSUnRegisterSessionNotification(g_wnd);
    if (g_mono_font)
        DeleteObject(g_mono_font);
    app_log(L"Exiting");
    if (mutex)
        CloseHandle(mutex);
    return rc;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmdline, int show)
{
    int argc = 0, rc;
    LPWSTR *argv;
    (void)prev;
    (void)cmdline;
    (void)show;

    g_inst = inst;
    InitializeCriticalSection(&g_log_lock);
    settings_init_paths();
    g_log_ready = TRUE;

    argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && argc >= 2) {
        const WCHAR *arg = argv[1];
        const WCHAR *file = argc >= 3 ? argv[2] : NULL;
        if (!lstrcmpiW(arg, L"--selftest")) {
            rc = run_selftest(file);
        } else if (!lstrcmpiW(arg, L"--diagnose")) {
            rc = run_diagnose(file);
        } else if (!lstrcmpiW(arg, L"--battery-icons")) {
            rc = run_battery_icons(file);
        } else if (!lstrcmpiW(arg, L"--sleep")) {
            rotate_log();
            rc = run_one_shot(TPS_ACT_SLEEP);
        } else if (!lstrcmpiW(arg, L"--hibernate")) {
            rotate_log();
            rc = run_one_shot(TPS_ACT_HIBERNATE);
        } else {
            box(MB_OK | MB_ICONINFORMATION,
                L"%ls %ls\n\nUsage:\n"
                L"  (no arguments)   run in the notification area\n"
                L"  --sleep          sleep now and exit\n"
                L"  --hibernate      hibernate now and exit\n"
                L"  --diagnose FILE  write power diagnostics to FILE\n"
                L"  --selftest FILE  run self-checks, write results to FILE",
                APP_NAME, APP_VERSION);
            rc = 0;
        }
        LocalFree(argv);
        return rc;
    }
    if (argv)
        LocalFree(argv);

    rotate_log();
    return run_tray_app();
}
