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
#include <stdlib.h>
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

/* Added in 1.1; also appended to settings files made by older versions. */
static const char BATTERY_SECTION[] =
    "\r\n"
    "[Battery]\r\n"
    "; Show the battery level of a connected Bluetooth headset in the tray icon:\r\n"
    "; the same percentage Windows shows in Settings > Bluetooth & devices.\r\n"
    "; 1 = on, 0 = off.\r\n"
    "ShowInIcon=1\r\n"
    "; Which device: by default the first connected headphones or headset that\r\n"
    "; reports its battery. To pick another device or hide one, use the tray\r\n"
    "; menu: Bluetooth devices battery notification. It saves the two lines\r\n"
    "; below. By hand: part of a device's name, comma-separate several, e.g.\r\n"
    ";   Include=CMF             only these devices (the first one listed wins)\r\n"
    ";   Exclude=Mouse, Watch    never these devices\r\n"
    "Include=\r\n"
    "Exclude=\r\n"
    "; Style: ring (the app's icon inside a ring that empties as the battery drains)\r\n"
    ";        or number (the percentage).\r\n"
    "Style=ring\r\n";

/* Added after 1.1.8; also appended to settings files made by older versions. */
static const char EXCEL_SECTION[] =
    "\r\n"
    "[Excel]\r\n"
    "; Switch worksheets. On laptops whose Left / Right arrows double as Home /\r\n"
    "; End, Ctrl+Home and Ctrl+End are Ctrl+Fn+Left and Ctrl+Fn+Right.\r\n"
    "; These replace Excel's own Ctrl+Home (go to A1) and Ctrl+End (last cell).\r\n"
    "; Leave them empty to turn this off, or use e.g. Ctrl+Alt+Right / Ctrl+Alt+Left.\r\n"
    "NextSheet=Ctrl+End\r\n"
    "PreviousSheet=Ctrl+Home\r\n"
    "; Programs in which they work (sends Ctrl+PageDown / Ctrl+PageUp).\r\n"
    "Programs=excel.exe\r\n";

/* Default text for each action's shortcut */
static const char *const DEFAULT_HOTKEY[TPS_ACT_COUNT] = {
    "", "Ctrl+Alt+Right", "Ctrl+Alt+Left", "Ctrl+Alt+H", "Ctrl+Alt+S",
    "Ctrl+End", "Ctrl+Home"
};
static const WCHAR *const HOTKEY_KEY[TPS_ACT_COUNT] = {
    L"", L"NextTab", L"PreviousTab", L"Hibernate", L"Sleep",
    L"NextSheet", L"PreviousSheet"
};

static int is_sheet_action(int a)
{
    return a == TPS_ACT_NEXT_SHEET || a == TPS_ACT_PREV_SHEET;
}

static int is_tab_action(int a)
{
    return a == TPS_ACT_NEXT_TAB || a == TPS_ACT_PREV_TAB;
}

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
    case TPS_ACT_NEXT_SHEET: return L"Next Excel sheet";
    case TPS_ACT_PREV_SHEET: return L"Previous Excel sheet";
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

void settings_list_text(const char *list, WCHAR *buf, size_t n)
{
    if (!MultiByteToWideChar(CP_UTF8, 0, list, -1, buf, (int)n) && n)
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
    strcpy(s->sheet_apps, "excel.exe");
    s->sleep_method = TPS_SLEEP_AUTO;
    s->delay_ms = 500;
    s->battery_icon = 1;
    s->battery_include[0] = 0;
    s->battery_exclude[0] = 0;
    s->battery_look = TPS_LOOK_RING;
}

static void write_default_file(void)
{
    HANDLE f = CreateFileW(g_ini, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD written;
        WriteFile(f, DEFAULT_FILE, (DWORD)(sizeof DEFAULT_FILE - 1), &written, NULL);
        WriteFile(f, BATTERY_SECTION, (DWORD)(sizeof BATTERY_SECTION - 1), &written, NULL);
        WriteFile(f, EXCEL_SECTION, (DWORD)(sizeof EXCEL_SECTION - 1), &written, NULL);
        CloseHandle(f);
        app_log(L"Created %ls", g_ini);
    }
}

static void add_section(const WCHAR *name, const char *text)
{
    BYTE bom[2] = { 0, 0 };
    DWORD got = 0, written;
    int bytes = (int)strlen(text);
    HANDLE f = CreateFileW(g_ini, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return;
    ReadFile(f, bom, 2, &got, NULL);
    CloseHandle(f);

    f = CreateFileW(g_ini, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return;
    if (got == 2 && bom[0] == 0xFF && bom[1] == 0xFE) {
        /* the file was saved as UTF-16: append in UTF-16 too */
        WCHAR *wide = (WCHAR *)malloc((size_t)bytes * sizeof(WCHAR));
        if (wide) {
            int len = MultiByteToWideChar(CP_UTF8, 0, text, bytes, wide, bytes);
            if (len > 0)
                WriteFile(f, wide, (DWORD)(len * sizeof(WCHAR)), &written, NULL);
            free(wide);
        }
    } else {
        WriteFile(f, text, (DWORD)bytes, &written, NULL);
    }
    CloseHandle(f);
    app_log(L"Added the [%ls] section to %ls", name, g_ini);
}

/* Settings files made by older versions lack the newer sections: append
 * them (with their comments) so they show up in "Edit settings". */
static void add_missing_sections(void)
{
    WCHAR names[2048];
    const WCHAR *p;
    BOOL battery = FALSE, excel = FALSE;
    DWORD n = GetPrivateProfileSectionNamesW(names, 2048, g_ini);

    if (n == 0 || n >= 2046)
        return;
    for (p = names; *p; p += wcslen(p) + 1) {
        if (!_wcsicmp(p, L"Battery"))
            battery = TRUE;
        if (!_wcsicmp(p, L"Excel"))
            excel = TRUE;
    }
    if (!battery)
        add_section(L"Battery", BATTERY_SECTION);
    if (!excel)
        add_section(L"Excel", EXCEL_SECTION);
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
    else
        add_missing_sections();

    for (a = 1; a < TPS_ACT_COUNT; a++) {
        TpsHotkey hk;
        MultiByteToWideChar(CP_UTF8, 0, DEFAULT_HOTKEY[a], -1, wdef, 64);
        read_value(is_sheet_action(a) ? L"Excel" : L"Shortcuts", HOTKEY_KEY[a], wdef, text, sizeof text);
        if (tps_parse_hotkey(text, &hk, err, sizeof err)) {
            s->hk[a] = hk;
        } else {
            MultiByteToWideChar(CP_UTF8, 0, text, -1, wtext, 256);
            MultiByteToWideChar(CP_UTF8, 0, err, -1, werr, 160);
            add_problem(s, L"%ls=%ls: %ls. Using %ls instead.", HOTKEY_KEY[a], wtext, werr, wdef);
        }
    }

    /* The same shortcut twice? Keep the first one. (Tabs and sheets may share
     * one: they work in different programs.) */
    for (a = 1; a < TPS_ACT_COUNT; a++) {
        for (b = 1; b < a; b++) {
            if (is_sheet_action(a) && is_tab_action(b))
                continue;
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

    read_value(L"Excel", L"Programs", L"excel.exe", s->sheet_apps, sizeof s->sheet_apps);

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

    s->battery_icon = GetPrivateProfileIntW(L"Battery", L"ShowInIcon", 1, g_ini) != 0;
    /* Include=, or Device= as version 1.1.5 called it */
    read_value(L"Battery", L"Include", L"\x7F", s->battery_include, sizeof s->battery_include);
    if (!strcmp(s->battery_include, "\x7F"))
        read_value(L"Battery", L"Device", L"", s->battery_include, sizeof s->battery_include);
    read_value(L"Battery", L"Exclude", L"", s->battery_exclude, sizeof s->battery_exclude);
    read_value(L"Battery", L"Style", L"ring", text, sizeof text);
    s->battery_look = tps_parse_battery_look(text);
    if (s->battery_look < 0) {
        MultiByteToWideChar(CP_UTF8, 0, text, -1, wtext, 256);
        add_problem(s, L"Style=%ls is not ring or number. Using ring.", wtext);
        s->battery_look = TPS_LOOK_RING;
    }

    if (s->problems[0])
        app_log(L"Settings problems:\n%ls", s->problems);
}

/* Self-test: an old settings file (no [Battery], no [Excel]) must get
 * each section exactly once, also over repeated starts, also when saved as UTF-16.
 * Returns how many [Battery] sections the file ends up with, or -1 (also if
 * [Excel] is not there exactly once). */
int settings_selftest_migration(const WCHAR *path, BOOL utf16)
{
    WCHAR saved[MAX_PATH], next[64];
    Settings tmp;
    HANDLE f;
    DWORD written, size, got = 0, i;
    BYTE *data;
    int count = 0, excel = 0;

    lstrcpynW(saved, g_ini, MAX_PATH);
    lstrcpynW(g_ini, path, MAX_PATH);
    f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        lstrcpynW(g_ini, saved, MAX_PATH);
        return -1;
    }
    if (utf16) {
        static WCHAR wide[sizeof DEFAULT_FILE + 1];
        int len = MultiByteToWideChar(CP_UTF8, 0, DEFAULT_FILE, -1, wide + 1, (int)sizeof DEFAULT_FILE);
        wide[0] = 0xFEFF; /* BOM */
        WriteFile(f, wide, (DWORD)(len * sizeof(WCHAR)), &written, NULL); /* BOM + text, no NUL */
    } else {
        WriteFile(f, DEFAULT_FILE, (DWORD)(sizeof DEFAULT_FILE - 1), &written, NULL);
    }
    CloseHandle(f);

    settings_load(&tmp);
    settings_load(&tmp); /* a second start must not add it again */
    GetPrivateProfileStringW(L"Shortcuts", L"NextTab", L"", next, 64, path);

    f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        lstrcpynW(g_ini, saved, MAX_PATH);
        return -1;
    }
    size = GetFileSize(f, NULL);
    data = (BYTE *)malloc(size + 2);
    if (data)
        ReadFile(f, data, size, &got, NULL);
    CloseHandle(f);
    DeleteFileW(path);
    lstrcpynW(g_ini, saved, MAX_PATH);
    if (!data)
        return -1;

    for (i = 0; i + 9 <= got; i++) /* "[Battery]" as 8-bit text */
        if (!memcmp(data + i, "[Battery]", 9))
            count++;
    for (i = 0; i + 18 <= got; i += 2) /* ... or as UTF-16 */
        if (!memcmp(data + i, L"[Battery]", 18))
            count++;
    for (i = 0; i + 7 <= got; i++)
        if (!memcmp(data + i, "[Excel]", 7))
            excel++;
    for (i = 0; i + 14 <= got; i += 2)
        if (!memcmp(data + i, L"[Excel]", 14))
            excel++;
    free(data);
    /* the file must still read correctly, and the new setting must load */
    if (lstrcmpW(next, L"Ctrl+Alt+Right") != 0 || tmp.battery_icon != 1 || excel != 1 ||
        tmp.hk[TPS_ACT_NEXT_SHEET].vk != VK_END || tmp.hk[TPS_ACT_PREV_SHEET].vk != VK_HOME ||
        strcmp(tmp.sheet_apps, "excel.exe") != 0)
        return -1;
    return count;
}

static void write_utf8_value(const WCHAR *section, const WCHAR *key, const char *value)
{
    WCHAR w[1024];
    if (!MultiByteToWideChar(CP_UTF8, 0, value ? value : "", -1, w, 1024))
        w[0] = 0;
    w[1023] = 0;
    WritePrivateProfileStringW(section, key, w, g_ini);
}

void settings_save_battery(int show_in_icon, const char *include, const char *exclude)
{
    WritePrivateProfileStringW(L"Battery", L"ShowInIcon", show_in_icon ? L"1" : L"0", g_ini);
    write_utf8_value(L"Battery", L"Include", include);
    write_utf8_value(L"Battery", L"Exclude", exclude);
    WritePrivateProfileStringW(L"Battery", L"Device", NULL, g_ini); /* replaced by Include */
}

/* Self-test: an old Device= is read as Include, and the tray menu's saves
 * round-trip. Returns 1 if all is well. */
int settings_selftest_battery_lists(const WCHAR *path)
{
    static const char OLD[] = "[Battery]\r\nShowInIcon=1\r\nDevice=CMF\r\n";
    WCHAR saved[MAX_PATH], device[16];
    Settings t;
    HANDLE f;
    DWORD written;
    int ok = 1;

    lstrcpynW(saved, g_ini, MAX_PATH);
    lstrcpynW(g_ini, path, MAX_PATH);
    f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        lstrcpynW(g_ini, saved, MAX_PATH);
        return 0;
    }
    WriteFile(f, OLD, (DWORD)(sizeof OLD - 1), &written, NULL);
    CloseHandle(f);

    settings_load(&t);
    ok &= strcmp(t.battery_include, "CMF") == 0 && t.battery_exclude[0] == 0 && t.battery_icon == 1;

    settings_save_battery(1, "Nothing Ear", "MX Mouse, Galaxy Watch");
    settings_load(&t);
    GetPrivateProfileStringW(L"Battery", L"Device", L"gone", device, 16, path);
    ok &= strcmp(t.battery_include, "Nothing Ear") == 0 && strcmp(t.battery_exclude, "MX Mouse, Galaxy Watch") == 0 &&
          lstrcmpW(device, L"gone") == 0;

    settings_save_battery(0, "", "MX Mouse");
    settings_load(&t);
    ok &= t.battery_icon == 0 && t.battery_include[0] == 0 && strcmp(t.battery_exclude, "MX Mouse") == 0;

    DeleteFileW(path);
    lstrcpynW(g_ini, saved, MAX_PATH);
    return ok;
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
