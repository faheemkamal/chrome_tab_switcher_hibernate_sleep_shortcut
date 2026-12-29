/*
 * power.c - sleep, hibernate and power diagnostics.
 *
 * Why not simply call SetSuspendState() for both, like most AutoHotkey
 * scripts do?
 *
 *  - Most laptops sold since about 2019 (including recent Lenovo IdeaPads)
 *    use "Modern Standby" (S0 low power idle) and have no classic S3 sleep.
 *    On those, SetSuspendState(FALSE, ...) does not sleep: Windows
 *    hibernates instead (or does nothing if hibernation is off). For sleep
 *    we therefore do what Start > Power > Sleep does on such PCs: ask the
 *    power manager to turn the screen off (NtPowerInformation(ScreenOff)),
 *    which enters Modern Standby. Open-Shell's Start menu does the same.
 *
 *  - SetSuspendState(TRUE, ...) only hibernates if hibernation is turned on
 *    AND the hibernation file is "full". Many Windows 11 laptops ship with
 *    hibernation off, or with a "reduced" file that only serves Fast
 *    Startup; the call then fails silently. We check first and offer to fix
 *    it (powercfg /hibernate on, powercfg /hibernate /type full).
 *
 *  - Starting a sleep while the shortcut keys are still held can leave keys
 *    stuck after resume, or make the key releases wake the PC straight back
 *    up. main.c waits for the keys to be released before calling us.
 */
#include "app.h"

#include <powrprof.h>
#include <shellapi.h>
#include <objbase.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* SYSTEM_POWER_CAPABILITIES as declared by the Windows 10/11 SDK. Older
 * headers (MinGW-w64's, for one) still show AoAc and HiberFileType as spare
 * bytes, so we declare the current layout ourselves. */
typedef struct {
    BOOLEAN PowerButtonPresent;
    BOOLEAN SleepButtonPresent;
    BOOLEAN LidPresent;
    BOOLEAN SystemS1;
    BOOLEAN SystemS2;
    BOOLEAN SystemS3;
    BOOLEAN SystemS4;
    BOOLEAN SystemS5;
    BOOLEAN HiberFilePresent;
    BOOLEAN FullWake;
    BOOLEAN VideoDimPresent;
    BOOLEAN ApmPresent;
    BOOLEAN UpsPresent;
    BOOLEAN ThermalControl;
    BOOLEAN ProcessorThrottle;
    BYTE ProcessorMinThrottle;
    BYTE ProcessorMaxThrottle;
    BOOLEAN FastSystemS4;
    BOOLEAN Hiberboot;
    BOOLEAN WakeAlarmPresent;
    BOOLEAN AoAc;
    BOOLEAN DiskSpinDown;
    BYTE HiberFileType;
    BOOLEAN AoAcConnectivitySupported;
    BYTE spare3[6];
    BOOLEAN SystemBatteriesPresent;
    BOOLEAN BatteriesAreShortTerm;
    BATTERY_REPORTING_SCALE BatteryScale[3];
    SYSTEM_POWER_STATE AcOnLineWake;
    SYSTEM_POWER_STATE SoftLidWake;
    SYSTEM_POWER_STATE RtcWake;
    SYSTEM_POWER_STATE MinDeviceWakeState;
    SYSTEM_POWER_STATE DefaultLowLatencyWake;
} TPS_POWER_CAPS;

C_ASSERT(sizeof(TPS_POWER_CAPS) == sizeof(SYSTEM_POWER_CAPABILITIES));

/* POWER_INFORMATION_LEVEL "ScreenOff" (value 73, input: none). */
#define TPS_POWER_LEVEL_SCREEN_OFF 73

typedef LONG (NTAPI *NtPowerInformation_fn)(int level, PVOID in, ULONG inlen, PVOID out, ULONG outlen);
typedef LONG (WINAPI *RtlGetVersion_fn)(OSVERSIONINFOW *info);

/* GetProcAddress returns a generic function pointer; casting through
 * void (*)(void) keeps compilers quiet about the type change. */
typedef void (*generic_fn)(void);

static BOOL get_raw_caps(TPS_POWER_CAPS *c)
{
    ZeroMemory(c, sizeof *c);
    return GetPwrCapabilities((PSYSTEM_POWER_CAPABILITIES)c) != FALSE;
}

void power_get_caps(TpsPowerCaps *caps)
{
    TPS_POWER_CAPS c;
    memset(caps, 0, sizeof *caps);
    if (!get_raw_caps(&c))
        return;
    caps->aoac = c.AoAc != 0;
    caps->s1 = c.SystemS1 != 0;
    caps->s2 = c.SystemS2 != 0;
    caps->s3 = c.SystemS3 != 0;
    caps->s4 = c.SystemS4 != 0;
    caps->hiberfile_present = c.HiberFilePresent != 0;
    caps->hiberfile_type = c.HiberFileType;
}

BOOL power_enable_shutdown_privilege(void)
{
    HANDLE token;
    TOKEN_PRIVILEGES tp;
    BOOL ok;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token))
        return FALSE;
    ZeroMemory(&tp, sizeof tp);
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    ok = LookupPrivilegeValueW(NULL, SE_SHUTDOWN_NAME, &tp.Privileges[0].Luid) &&
         AdjustTokenPrivileges(token, FALSE, &tp, 0, NULL, NULL) &&
         GetLastError() == ERROR_SUCCESS;
    CloseHandle(token);
    return ok;
}

int power_hibernate(DWORD *error)
{
    TpsPowerCaps caps;
    int check;

    *error = 0;
    power_get_caps(&caps);
    check = tps_check_hibernate(&caps);
    /* With hibernation turned off the call can only fail: explain instead. */
    if (check == TPS_HIB_DISABLED) {
        app_log(L"Hibernate: hibernation is turned off on this PC");
        return PR_HIB_DISABLED;
    }
    if (!power_enable_shutdown_privilege())
        app_log(L"Could not enable the shutdown privilege (error %lu); trying anyway", GetLastError());

    /* For the other "not ready" readings we still try first, and only
     * explain if Windows really refuses. */
    app_log(L"Hibernating (SetSuspendState)");
    /* Returns after the PC has woken up again. */
    if (SetSuspendState(TRUE, FALSE, FALSE)) {
        app_log(L"Back from hibernation");
        return PR_OK;
    }
    *error = GetLastError();
    app_log(L"SetSuspendState(hibernate) failed, error %lu", *error);
    if (check == TPS_HIB_REDUCED)
        return PR_HIB_REDUCED;
    if (check == TPS_HIB_UNSUPPORTED)
        return PR_HIB_UNSUPPORTED;
    return PR_FAILED;
}

static void turn_display_off(HWND wnd)
{
    DWORD_PTR result = 0;
    HWND target = wnd ? wnd : FindWindowW(L"Shell_TrayWnd", NULL);
    if (target)
        SendMessageTimeoutW(target, WM_SYSCOMMAND, SC_MONITORPOWER, 2,
                            SMTO_ABORTIFHUNG | SMTO_NORMAL, 3000, &result);
}

int power_sleep(int method, HWND wnd, DWORD *error, int *via)
{
    TpsPowerCaps caps;
    int how;

    *error = 0;
    power_get_caps(&caps);
    how = tps_choose_sleep(&caps, method);
    *via = how;
    if (how == TPS_SLEEPVIA_NONE)
        return PR_SLEEP_UNSUPPORTED;
    if (!power_enable_shutdown_privilege())
        app_log(L"Could not enable the shutdown privilege (error %lu); trying anyway", GetLastError());

    if (how == TPS_SLEEPVIA_STANDBY) {
        NtPowerInformation_fn npi = (NtPowerInformation_fn)(generic_fn)GetProcAddress(
            GetModuleHandleW(L"ntdll.dll"), "NtPowerInformation");
        if (npi) {
            LONG status = npi(TPS_POWER_LEVEL_SCREEN_OFF, NULL, 0, NULL, 0);
            if (status >= 0) {
                app_log(L"Sleep: Modern Standby requested (screen off via power manager)");
                return PR_OK;
            }
            *error = (DWORD)status;
            app_log(L"NtPowerInformation(ScreenOff) failed, status 0x%08lX; turning the display off instead",
                    (unsigned long)status);
        } else {
            app_log(L"NtPowerInformation not found; turning the display off instead");
        }
        *via = TPS_SLEEPVIA_DISPLAYOFF;
        turn_display_off(wnd);
        return PR_OK;
    }

    if (how == TPS_SLEEPVIA_SUSPEND) {
        app_log(L"Sleep: classic sleep (SetSuspendState)");
        if (SetSuspendState(FALSE, FALSE, FALSE)) {
            app_log(L"Back from sleep");
            return PR_OK;
        }
        *error = GetLastError();
        app_log(L"SetSuspendState(sleep) failed, error %lu", *error);
        return PR_FAILED;
    }

    app_log(L"Sleep: turning the display off");
    turn_display_off(wnd);
    return PR_OK;
}

const WCHAR *power_via_text(int via)
{
    switch (via) {
    case TPS_SLEEPVIA_STANDBY: return L"Modern Standby (same as Start > Power > Sleep)";
    case TPS_SLEEPVIA_SUSPEND: return L"classic sleep (S3)";
    case TPS_SLEEPVIA_DISPLAYOFF: return L"turn the screen off";
    default: return L"not available on this PC";
    }
}

void power_error_text(DWORD error, WCHAR *buf, size_t n)
{
    DWORD len;
    if (!n)
        return;
    buf[0] = 0;
    len = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, error,
                         0, buf, (DWORD)n, NULL);
    while (len && (buf[len - 1] == L'\r' || buf[len - 1] == L'\n' || buf[len - 1] == L' ' || buf[len - 1] == L'.'))
        buf[--len] = 0;
    if (!len)
        swprintf(buf, n, L"error 0x%08lX", (unsigned long)error);
}

/* ------------------------------------------------------------------ */
/* Turning hibernation on (elevated)                                   */
/* ------------------------------------------------------------------ */

BOOL power_turn_on_hibernation(DWORD *exit_code, DWORD *error)
{
    WCHAR sys[MAX_PATH], cmd[MAX_PATH + 16], params[3 * MAX_PATH + 128];
    SHELLEXECUTEINFOW sei;
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    BOOL ok;

    *exit_code = (DWORD)-1;
    *error = 0;
    if (!GetSystemDirectoryW(sys, MAX_PATH)) {
        *error = GetLastError();
        if (SUCCEEDED(hr))
            CoUninitialize();
        return FALSE;
    }
    swprintf(cmd, sizeof cmd / sizeof cmd[0], L"%ls\\cmd.exe", sys);
    swprintf(params, sizeof params / sizeof params[0],
             L"/d /s /c \"\"%ls\\powercfg.exe\" /hibernate on & \"%ls\\powercfg.exe\" /hibernate /type full\"",
             sys, sys);

    ZeroMemory(&sei, sizeof sei);
    sei.cbSize = sizeof sei;
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    sei.lpVerb = L"runas";
    sei.lpFile = cmd;
    sei.lpParameters = params;
    sei.nShow = SW_HIDE;
    app_log(L"Turning hibernation on: %ls %ls", cmd, params);
    ok = ShellExecuteExW(&sei);
    if (!ok) {
        *error = GetLastError();
        app_log(L"Could not start powercfg elevated (error %lu)", *error);
    } else if (sei.hProcess) {
        WaitForSingleObject(sei.hProcess, 120000);
        GetExitCodeProcess(sei.hProcess, exit_code);
        CloseHandle(sei.hProcess);
        app_log(L"powercfg finished with exit code %lu", *exit_code);
    }
    if (SUCCEEDED(hr))
        CoUninitialize();
    return ok;
}

/* ------------------------------------------------------------------ */
/* Diagnostics                                                         */
/* ------------------------------------------------------------------ */

typedef struct {
    WCHAR *p;
    size_t len, cap;
} WBuf;

static void wb_append(WBuf *b, const WCHAR *s, size_t n)
{
    if (!b->p && b->cap)
        return; /* earlier allocation failure */
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 4096;
        WCHAR *np;
        while (b->len + n + 1 > cap)
            cap *= 2;
        np = (WCHAR *)realloc(b->p, cap * sizeof(WCHAR));
        if (!np) {
            free(b->p);
            b->p = NULL;
            b->cap = 1;
            return;
        }
        b->p = np;
        b->cap = cap;
    }
    if (!b->p)
        return;
    memcpy(b->p + b->len, s, n * sizeof(WCHAR));
    b->len += n;
    b->p[b->len] = 0;
}

static void wb_printf(WBuf *b, const WCHAR *fmt, ...)
{
    WCHAR tmp[2048];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf(tmp, 2047, fmt, ap);
    va_end(ap);
    tmp[2047] = 0;
    wb_append(b, tmp, wcslen(tmp));
}

/* Runs a console program hidden and returns its output (malloc'd), or NULL. */
static char *run_capture(const WCHAR *exe, const WCHAR *args, DWORD timeout_ms, size_t *out_len)
{
    SECURITY_ATTRIBUTES sa;
    HANDLE rd = NULL, wr = NULL, nul;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    WCHAR cmdline[1024];
    char *buf;
    size_t cap = 8192, len = 0;
    DWORD start;
    BOOL ok;

    *out_len = 0;
    sa.nLength = sizeof sa;
    sa.lpSecurityDescriptor = NULL;
    sa.bInheritHandle = TRUE;
    if (!CreatePipe(&rd, &wr, &sa, 0))
        return NULL;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);

    ZeroMemory(&si, sizeof si);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = nul;
    si.hStdOutput = wr;
    si.hStdError = wr;
    swprintf(cmdline, 1024, L"\"%ls\" %ls", exe, args);
    ok = CreateProcessW(exe, cmdline, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    CloseHandle(wr);
    if (nul != INVALID_HANDLE_VALUE)
        CloseHandle(nul);
    if (!ok) {
        CloseHandle(rd);
        return NULL;
    }

    buf = (char *)malloc(cap);
    start = GetTickCount();
    while (buf) {
        DWORD avail = 0, got = 0;
        if (!PeekNamedPipe(rd, NULL, 0, NULL, &avail, NULL))
            break; /* all writers closed: done */
        if (avail) {
            if (len + avail + 1 > cap) {
                char *nb;
                while (len + avail + 1 > cap)
                    cap *= 2;
                nb = (char *)realloc(buf, cap);
                if (!nb) {
                    free(buf);
                    buf = NULL;
                    break;
                }
                buf = nb;
            }
            if (!ReadFile(rd, buf + len, avail, &got, NULL) || !got)
                break;
            len += got;
            continue;
        }
        if (WaitForSingleObject(pi.hProcess, 25) == WAIT_OBJECT_0)
            continue; /* exited: drain what is left, then the pipe breaks */
        if (GetTickCount() - start > timeout_ms) {
            TerminateProcess(pi.hProcess, 1);
            break;
        }
    }
    CloseHandle(rd);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (buf) {
        buf[len] = 0;
        *out_len = len;
    }
    return buf;
}

/* Converts console output to CRLF wide text and appends it. */
static void wb_append_console(WBuf *b, const char *text, size_t len)
{
    WCHAR *w;
    int n, i;
    if (!len)
        return;
    if (len >= 2 && text[1] == 0) {
        /* UTF-16LE output */
        n = (int)(len / 2);
        w = (WCHAR *)malloc(((size_t)n + 1) * sizeof(WCHAR));
        if (!w)
            return;
        memcpy(w, text, (size_t)n * sizeof(WCHAR));
        w[n] = 0;
    } else {
        n = MultiByteToWideChar(CP_OEMCP, 0, text, (int)len, NULL, 0);
        w = (WCHAR *)malloc(((size_t)n + 1) * sizeof(WCHAR));
        if (!w)
            return;
        MultiByteToWideChar(CP_OEMCP, 0, text, (int)len, w, n);
        w[n] = 0;
    }
    for (i = 0; i < n; i++) {
        if (w[i] == L'\n' && (i == 0 || w[i - 1] != L'\r'))
            wb_append(b, L"\r\n", 2);
        else if (w[i] == L'\r' && i + 1 < n && w[i + 1] != L'\n')
            wb_append(b, L"\r\n", 2);
        else if (w[i] != 0)
            wb_append(b, &w[i], 1);
    }
    free(w);
}

static void windows_version(WCHAR *buf, size_t n)
{
    OSVERSIONINFOW v;
    DWORD ubr = 0, size;
    WCHAR display[64] = L"";
    RtlGetVersion_fn get = (RtlGetVersion_fn)(generic_fn)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");

    ZeroMemory(&v, sizeof v);
    v.dwOSVersionInfoSize = sizeof v;
    if (get)
        get(&v);
    size = sizeof ubr;
    RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"UBR",
                 RRF_RT_REG_DWORD, NULL, &ubr, &size);
    size = sizeof display;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",
                     L"DisplayVersion", RRF_RT_REG_SZ, NULL, display, &size) != ERROR_SUCCESS)
        display[0] = 0;
    swprintf(buf, n, L"Windows %ls %ls (build %lu.%lu)",
             v.dwBuildNumber >= 22000 ? L"11" : (v.dwMajorVersion >= 10 ? L"10" : L"(old)"),
             display, v.dwBuildNumber, ubr);
}

static const WCHAR *yes_no(int v)
{
    return v ? L"yes" : L"no";
}

WCHAR *power_diagnostics(const Settings *s)
{
    WBuf b = {0};
    TPS_POWER_CAPS raw;
    TpsPowerCaps caps;
    WCHAR ver[160], hk[64], hk2[64], browsers[512];
    BOOL have_raw = get_raw_caps(&raw);
    int via;

    power_get_caps(&caps);
    windows_version(ver, 160);

    wb_printf(&b, L"%ls %ls - power diagnostics\r\n", APP_NAME, APP_VERSION);
    wb_printf(&b, L"Select all (Ctrl+A) and copy (Ctrl+C) to share this.\r\n\r\n");
    wb_printf(&b, L"%ls\r\n\r\n", ver);

    wb_printf(&b, L"What Windows reports about this PC\r\n");
    wb_printf(&b, L"  Modern Standby (S0 low power idle)  : %ls\r\n", have_raw ? yes_no(raw.AoAc) : L"?");
    wb_printf(&b, L"  Classic sleep S1 / S2 / S3          : %ls / %ls / %ls\r\n",
              yes_no(caps.s1), yes_no(caps.s2), yes_no(caps.s3));
    wb_printf(&b, L"  Hibernate supported (S4)            : %ls\r\n", yes_no(caps.s4));
    wb_printf(&b, L"  Hibernation turned on (file exists) : %ls\r\n", yes_no(caps.hiberfile_present));
    wb_printf(&b, L"  Hibernation file type               : %ls\r\n",
              caps.hiberfile_type == TPS_HIBERFILE_FULL ? L"full" :
              caps.hiberfile_type == TPS_HIBERFILE_REDUCED ? L"reduced (only for Fast Startup - cannot hibernate)" :
              L"not reported");
    if (have_raw) {
        wb_printf(&b, L"  Fast Startup (hiberboot)            : %ls\r\n", yes_no(raw.Hiberboot));
        wb_printf(&b, L"  Lid / power button / sleep button   : %ls / %ls / %ls\r\n",
                  yes_no(raw.LidPresent), yes_no(raw.PowerButtonPresent), yes_no(raw.SleepButtonPresent));
    }

    wb_printf(&b, L"\r\nWhat the shortcuts will do\r\n");
    via = tps_choose_sleep(&caps, s->sleep_method);
    settings_hotkey_text(&s->hk[TPS_ACT_SLEEP], hk, 64);
    wb_printf(&b, L"  Sleep (%ls): %ls\r\n", hk, power_via_text(via));
    settings_hotkey_text(&s->hk[TPS_ACT_HIBERNATE], hk, 64);
    switch (tps_check_hibernate(&caps)) {
    case TPS_HIB_OK:
        wb_printf(&b, L"  Hibernate (%ls): ready\r\n", hk);
        break;
    case TPS_HIB_DISABLED:
        wb_printf(&b, L"  Hibernate (%ls): NOT READY - hibernation is turned off.\r\n"
                      L"      Fix: right-click the tray icon > Turn on hibernation...\r\n", hk);
        break;
    case TPS_HIB_REDUCED:
        wb_printf(&b, L"  Hibernate (%ls): NOT READY - the hibernation file is \"reduced\".\r\n"
                      L"      Fix: right-click the tray icon > Turn on hibernation...\r\n", hk);
        break;
    default:
        wb_printf(&b, L"  Hibernate (%ls): NOT AVAILABLE - Windows says this PC can't hibernate.\r\n"
                      L"      The powercfg output below usually says why.\r\n", hk);
        break;
    }
    settings_hotkey_text(&s->hk[TPS_ACT_NEXT_TAB], hk, 64);
    settings_hotkey_text(&s->hk[TPS_ACT_PREV_TAB], hk2, 64);
    settings_list_text(s->browsers, browsers, 512);
    wb_printf(&b, L"  Tabs (%ls / %ls): in %ls\r\n", hk, hk2, browsers);
    settings_hotkey_text(&s->hk[TPS_ACT_NEXT_SHEET], hk, 64);
    settings_hotkey_text(&s->hk[TPS_ACT_PREV_SHEET], hk2, 64);
    settings_list_text(s->sheet_apps, browsers, 512);
    wb_printf(&b, L"  Sheets (%ls / %ls): in %ls\r\n", hk, hk2, browsers);

    /* Bluetooth battery: what the tray icon can show */
    {
        TpsBtDevice devs[BT_MAX_DEVICES];
        WCHAR include[512], exclude[512], name[128];
        int n = bt_scan(devs, BT_MAX_DEVICES), i;
        int pick = tps_pick_battery_device(devs, n, s->battery_include, s->battery_exclude);
        if (!MultiByteToWideChar(CP_UTF8, 0, s->battery_include, -1, include, 512))
            include[0] = 0;
        if (!MultiByteToWideChar(CP_UTF8, 0, s->battery_exclude, -1, exclude, 512))
            exclude[0] = 0;
        wb_printf(&b, L"\r\nBluetooth battery (tray icon: %ls)\r\n", s->battery_icon ? L"on" : L"off");
        wb_printf(&b, L"  Include: %ls\r\n  Exclude: %ls\r\n",
                  tps_list_is_empty(s->battery_include) ? L"(automatic: headphones and headsets)" : include,
                  tps_list_is_empty(s->battery_exclude) ? L"(none)" : exclude);
        if (n == 0)
            wb_printf(&b, L"  No Bluetooth devices found.\r\n");
        for (i = 0; i < n; i++) {
            WCHAR level[64];
            if (!MultiByteToWideChar(CP_UTF8, 0, devs[i].name, -1, name, 128) || !name[0])
                lstrcpynW(name, L"(no name)", 128);
            if (devs[i].battery < 0)
                lstrcpynW(level, L"no battery level from Windows", 64);
            else if (devs[i].connected == 1)
                swprintf(level, 64, L"battery %d%%", devs[i].battery);
            else
                swprintf(level, 64, L"last known %d%%", devs[i].battery);
            wb_printf(&b, L"  %-30.30ls %-8ls %-14ls %ls%ls%ls\r\n", name, devs[i].is_audio ? L"headset" : L"other",
                      devs[i].connected == 1 ? L"connected" : devs[i].connected == 0 ? L"not connected" : L"state unknown",
                      level, tps_list_hits(s->battery_exclude, devs[i].name) ? L"   (excluded)" : L"",
                      (i == pick && s->battery_icon) ? L"   <- shown in the tray icon" : L"");
        }
        wb_printf(&b, L"  (A connected headset showing \"no battery level\" doesn't send one to Windows:\r\n"
                      L"   Settings > Bluetooth & devices won't show a percentage for it either.)\r\n");
    }

    {
        WCHAR sys[MAX_PATH], exe[MAX_PATH + 16];
        size_t out_len = 0;
        char *out = NULL;
        if (GetSystemDirectoryW(sys, MAX_PATH)) {
            swprintf(exe, sizeof exe / sizeof exe[0], L"%ls\\powercfg.exe", sys);
            out = run_capture(exe, L"/a", 15000, &out_len);
        }
        wb_printf(&b, L"\r\nOutput of \"powercfg /a\"\r\n");
        wb_printf(&b, L"------------------------------------------------------------\r\n");
        if (out) {
            wb_append_console(&b, out, out_len);
            free(out);
        } else {
            wb_printf(&b, L"(could not run powercfg)\r\n");
        }
        wb_printf(&b, L"\r\n------------------------------------------------------------\r\n");
    }

    wb_printf(&b, L"Settings file: %ls\r\n", settings_file());
    wb_printf(&b, L"Log file:      %ls\r\n", settings_log_file());

    if (!b.p) {
        b.p = (WCHAR *)malloc(sizeof(WCHAR));
        if (b.p)
            b.p[0] = 0;
    }
    return b.p;
}
