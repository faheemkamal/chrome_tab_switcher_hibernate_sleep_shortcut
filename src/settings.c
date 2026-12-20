/*
 * settings.c - settings.ini handling.
 *
 * The file lives in %APPDATA%\TabPowerShortcuts\settings.ini, or next to the
 * .exe if a settings.ini already exists there (portable mode).
 */
#include "app.h"

#include <shlobj.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

static WCHAR g_dir[MAX_PATH];
static WCHAR g_ini[MAX_PATH];
static WCHAR g_log[MAX_PATH];

static const char DEFAULT_FILE[] =
    "; ==================================================================\r\n"
    ";  Tab & Power Shortcuts - settings\r\n"
    "; ==================================================================\r\n"
    ";  After editing: save this file, then right-click the tray icon and\r\n"
    ";  choose \"Reload settings\".\r\n"
    ";\r\n"
    ";  Shortcut format: modifiers + key, for example\r\n"
    ";      Ctrl+Alt+Right     Ctrl+Shift+F12     Win+Alt+H\r\n"
    ";  Modifiers: Ctrl, Alt, Shift, Win\r\n"
    ";  Keys: A-Z, 0-9, F1-F24, Left, Right, Up, Down, PageUp, PageDown,\r\n"
    ";        Home, End, Insert, Delete, Space, Tab, Enter, Esc, Backspace,\r\n"
    ";        Numpad0-Numpad9, or VKxx (a hexadecimal virtual-key code).\r\n"
    ";  Leave a shortcut empty to turn it off, e.g.  Sleep=\r\n"
    "\r\n"
    "[Shortcuts]\r\n"
    "NextTab=Ctrl+Alt+Right\r\n"
    "PreviousTab=Ctrl+Alt+Left\r\n"
    "Hibernate=Ctrl+Alt+H\r\n"
    "Sleep=Ctrl+Alt+S\r\n"
    "\r\n"
    "[Tabs]\r\n"
    "; Programs in which NextTab / PreviousTab switch tabs (comma-separated).\r\n"
    "; In every other program the keys are passed through unchanged.\r\n"
    "; Examples: chrome.exe, msedge.exe, brave.exe, vivaldi.exe, firefox.exe\r\n"
    "; Use * to switch tabs in any program (sends Ctrl+Tab / Ctrl+Shift+Tab).\r\n"
    "Browsers=chrome.exe\r\n"
    "\r\n"
    "[Power]\r\n"
    "; SleepMethod:\r\n"
    ";   auto       - Modern Standby PCs (most laptops made since about 2019):\r\n"
    ";                sleeps the same way as Start > Power > Sleep.\r\n"
    ";                Older PCs with classic S3 sleep: classic sleep.\r\n"
    ";   standby    - always use the Modern Standby method\r\n"
    ";   suspend    - always use classic sleep (SetSuspendState). Note: on\r\n"
    ";                Modern Standby PCs Windows turns this into HIBERNATE.\r\n"
    ";   displayoff - only turn the screen off\r\n"
    "SleepMethod=auto\r\n"
    "; Milliseconds to wait after you let go of the keys before sleeping or\r\n"
    "; hibernating, so the key releases can't wake the PC straight back up.\r\n"
    "Delay=500\r\n";

/* Default text for each action's shortcut */
static const char *const DEFAULT_HOTKEY[TPS_ACT_COUNT] = {
    "", "Ctrl+Alt+Right", "Ctrl+Alt+Left", "Ctrl+Alt+H", "Ctrl+Alt+S"
};
static const WCHAR *const HOTKEY_KEY[TPS_ACT_COUNT] = {
    L"", L"NextTab", L"PreviousTab", L"Hibernate", L"Sleep"
};

static BOOL file_exists(const WCHAR *path)
{
    DWORD a = GetFileAttributesW(path);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

void settings_init_paths(void)
{
    WCHAR exe[MAX_PATH], portable[MAX_PATH], base[MAX_PATH];
    WCHAR *slash;
    DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH);

    if (n > 0 && n < MAX_PATH) {
        slash = wcsrchr(exe, L'\\');
        if (slash) {
            *slash = 0;
            swprintf(portable, MAX_PATH, L"%ls\\settings.ini", exe);
            if (file_exists(portable)) {
                lstrcpynW(g_dir, exe, MAX_PATH);
                goto have_dir;
            }
        }
    }

    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_APPDATA | CSIDL_FLAG_CREATE, NULL,
                                   SHGFP_TYPE_CURRENT, base))) {
        swprintf(g_dir, MAX_PATH, L"%ls\\%ls", base, APP_ID);
    } else {
        /* very unlikely: fall back to the folder of the exe */
        GetModuleFileNameW(NULL, g_dir, MAX_PATH);
        slash = wcsrchr(g_dir, L'\\');
        if (slash)
            *slash = 0;
    }
    CreateDirectoryW(g_dir, NULL);

have_dir:
    swprintf(g_ini, MAX_PATH, L"%ls\\settings.ini", g_dir);
    swprintf(g_log, MAX_PATH, L"%ls\\log.txt", g_dir);
}

const WCHAR *app_version(void)
{
    static WCHAR v[32];
    if (!v[0])
        swprintf(v, 32, L"%d.%d.%d", TPS_VER_MAJOR, TPS_VER_MINOR, TPS_VER_PATCH);
    return v;
}

const WCHAR *settings_dir(void) { return g_dir; }
const WCHAR *settings_file(void) { return g_ini; }
const WCHAR *settings_log_file(void) { return g_log; }

const WCHAR *settings_action_name(int action)
{
    switch (action) {
    case TPS_ACT_NEXT_TAB: return L"Next tab";
    case TPS_ACT_PREV_TAB: return L"Previous tab";
    case TPS_ACT_HIBERNATE: return L"Hibernate";
    case TPS_ACT_SLEEP: return L"Sleep";
    default: return L"";
    }
}

void settings_hotkey_text(const TpsHotkey *hk, WCHAR *buf, size_t n)
{
    char tmp[64];
    tps_format_hotkey(hk, tmp, sizeof tmp);
    if (!MultiByteToWideChar(CP_UTF8, 0, tmp, -1, buf, (int)n) && n)
        buf[0] = 0;
}

void settings_browsers_text(const Settings *s, WCHAR *buf, size_t n)
{
    if (!MultiByteToWideChar(CP_UTF8, 0, s->browsers, -1, buf, (int)n) && n)
        buf[0] = 0;
    if (n)
        buf[n - 1] = 0;
}

void settings_defaults(Settings *s)
{
    int a;
    char err[8];
    memset(s, 0, sizeof *s);
    for (a = 1; a < TPS_ACT_COUNT; a++)
        tps_parse_hotkey(DEFAULT_HOTKEY[a], &s->hk[a], err, sizeof err);
    strcpy(s->browsers, "chrome.exe");
    s->sleep_method = TPS_SLEEP_AUTO;
    s->delay_ms = 500;
}

static void write_default_file(void)
{
    HANDLE f = CreateFileW(g_ini, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD written;
        WriteFile(f, DEFAULT_FILE, (DWORD)(sizeof DEFAULT_FILE - 1), &written, NULL);
        CloseHandle(f);
        app_log(L"Created %ls", g_ini);
    }
}

/* Reads a value, dropping a trailing " ; comment" and surrounding blanks. */
static void read_value(const WCHAR *section, const WCHAR *key, const WCHAR *def,
                       char *out, size_t outlen)
{
    WCHAR w[1024], *p;
    size_t len;
    GetPrivateProfileStringW(section, key, def, w, 1024, g_ini);
    for (p = w; *p; p++) {
        if ((*p == L';' || *p == L'#') && p > w && (p[-1] == L' ' || p[-1] == L'\t')) {
            *p = 0;
            break;
        }
    }
    len = wcslen(w);
    while (len && (w[len - 1] == L' ' || w[len - 1] == L'\t'))
        w[--len] = 0;
    p = w;
    while (*p == L' ' || *p == L'\t')
        p++;
    if (!WideCharToMultiByte(CP_UTF8, 0, p, -1, out, (int)outlen, NULL, NULL) && outlen)
        out[0] = 0;
    if (outlen)
        out[outlen - 1] = 0;
}

static void add_problem(Settings *s, const WCHAR *fmt, ...)
{
    WCHAR line[512];
    size_t used = wcslen(s->problems);
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf(line, 511, fmt, ap);
    va_end(ap);
    line[511] = 0;
    if (used + wcslen(line) + 2 < sizeof s->problems / sizeof s->problems[0]) {
        wcscat(s->problems, line);
        wcscat(s->problems, L"\n");
    }
}

void settings_load(Settings *s)
{
    int a, b;
    char text[256], err[160];
    WCHAR wtext[256], werr[160], wdef[64];

    settings_defaults(s);
    if (!file_exists(g_ini))
        write_default_file();

    for (a = 1; a < TPS_ACT_COUNT; a++) {
        TpsHotkey hk;
        MultiByteToWideChar(CP_UTF8, 0, DEFAULT_HOTKEY[a], -1, wdef, 64);
        read_value(L"Shortcuts", HOTKEY_KEY[a], wdef, text, sizeof text);
        if (tps_parse_hotkey(text, &hk, err, sizeof err)) {
            s->hk[a] = hk;
        } else {
            MultiByteToWideChar(CP_UTF8, 0, text, -1, wtext, 256);
            MultiByteToWideChar(CP_UTF8, 0, err, -1, werr, 160);
            add_problem(s, L"%ls=%ls: %ls. Using %ls instead.", HOTKEY_KEY[a], wtext, werr, wdef);
        }
    }

    /* The same shortcut twice? Keep the first one. */
    for (a = 1; a < TPS_ACT_COUNT; a++) {
        for (b = 1; b < a; b++) {
            if (s->hk[a].vk && s->hk[a].vk == s->hk[b].vk && s->hk[a].mods == s->hk[b].mods) {
                settings_hotkey_text(&s->hk[a], wdef, 64);
                add_problem(s, L"%ls and %ls both use %ls; %ls is turned off.",
                            HOTKEY_KEY[b], HOTKEY_KEY[a], wdef, HOTKEY_KEY[a]);
                s->hk[a].vk = 0;
                s->hk[a].mods = 0;
            }
        }
    }

    read_value(L"Tabs", L"Browsers", L"chrome.exe", s->browsers, sizeof s->browsers);
    if (!s->browsers[0])
        add_problem(s, L"Browsers is empty, so the tab shortcuts will never switch tabs.");

    read_value(L"Power", L"SleepMethod", L"auto", text, sizeof text);
    s->sleep_method = tps_parse_sleep_method(text);
    if (s->sleep_method < 0) {
        MultiByteToWideChar(CP_UTF8, 0, text, -1, wtext, 256);
        add_problem(s, L"SleepMethod=%ls is not one of auto, standby, suspend, displayoff. Using auto.", wtext);
        s->sleep_method = TPS_SLEEP_AUTO;
    }

    s->delay_ms = (int)GetPrivateProfileIntW(L"Power", L"Delay", 500, g_ini);
    if (s->delay_ms < 0)
        s->delay_ms = 0;
    if (s->delay_ms > 10000)
        s->delay_ms = 10000;

    if (s->problems[0])
        app_log(L"Settings problems:\n%ls", s->problems);
}

int settings_get_state(const WCHAR *key, int def)
{
    return (int)GetPrivateProfileIntW(L"State", key, def, g_ini);
}

void settings_set_state(const WCHAR *key, int value)
{
    WCHAR v[16];
    swprintf(v, 16, L"%d", value);
    WritePrivateProfileStringW(L"State", key, v, g_ini);
}
