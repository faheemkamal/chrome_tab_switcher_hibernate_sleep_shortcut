/*
 * hooktest.c - end-to-end test of the keyboard hook on a real Windows desktop.
 *
 * Creates a window, makes it the active window, types key combinations with
 * SendInput one key at a time (like a person would), and checks what the
 * window receives - exactly what Chrome would receive.
 *
 * Exit code: 0 = all passed, 1 = a check failed, 2 = could not run here
 * (no interactive desktop, or the window could not be activated).
 */
#include "../src/app.h"

#include <stdio.h>
#include <string.h>

void app_log(const WCHAR *fmt, ...)
{
    (void)fmt;
}

#define WM_TEST_ACTION (WM_APP + 50)
#define MAX_EVENTS 2048

typedef struct {
    UINT msg;
    UINT vk;
    int ctrl, alt, shift, win;
} Event;

static Event g_ev[MAX_EVENTS];
static int g_nev;
static int g_keymenu;
static int g_actions[TPS_ACT_COUNT];
static HWND g_win;
static int g_failures;
static int g_menu_check_works = 1;

static LRESULT CALLBACK test_proc(HWND h, UINT m, WPARAM wp, LPARAM lp)
{
    switch (m) {
    case WM_KEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYDOWN:
    case WM_SYSKEYUP:
        if (g_nev < MAX_EVENTS) {
            Event *e = &g_ev[g_nev++];
            e->msg = m;
            e->vk = (UINT)wp;
            e->ctrl = GetKeyState(VK_CONTROL) < 0;
            e->alt = GetKeyState(VK_MENU) < 0;
            e->shift = GetKeyState(VK_SHIFT) < 0;
            e->win = GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0;
        }
        break; /* let DefWindowProc run, so Alt-menu behaviour is real */
    case WM_SYSCOMMAND:
        if ((wp & 0xFFF0) == SC_KEYMENU) {
            g_keymenu++;
            return 0; /* counted; don't actually enter menu mode */
        }
        break;
    case WM_TEST_ACTION:
        if (wp < TPS_ACT_COUNT)
            g_actions[wp]++;
        return 0;
    case WM_CLOSE:
        return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

static void pump(DWORD ms)
{
    DWORD end = GetTickCount() + ms;
    MSG msg;
    do {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(5);
    } while ((LONG)(end - GetTickCount()) > 0);
}

static BOOL extended(WORD vk)
{
    switch (vk) {
    case VK_RCONTROL: case VK_RMENU: case VK_LWIN: case VK_RWIN:
    case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN:
    case VK_HOME: case VK_END: case VK_PRIOR: case VK_NEXT: case VK_INSERT: case VK_DELETE:
        return TRUE;
    default:
        return FALSE;
    }
}

/* One key event, then let the system and the window catch up. */
static void key(WORD vk, int up)
{
    INPUT in;
    ZeroMemory(&in, sizeof in);
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.wScan = (WORD)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    in.ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0) | (extended(vk) ? KEYEVENTF_EXTENDEDKEY : 0);
    SendInput(1, &in, sizeof in);
    pump(35);
}

static void down(WORD vk) { key(vk, 0); }
static void up(WORD vk) { key(vk, 1); }
static void tap(WORD vk) { down(vk); up(vk); }

static void reset_log(void)
{
    g_nev = 0;
    g_keymenu = 0;
    memset(g_actions, 0, sizeof g_actions);
}

/* Counts key-downs of vk; ctrl/alt/shift: 1 = must be down, 0 = must be up, -1 = any */
static int count_down(UINT vk, int ctrl, int alt, int shift)
{
    int i, n = 0;
    for (i = 0; i < g_nev; i++) {
        const Event *e = &g_ev[i];
        if (e->vk != vk || (e->msg != WM_KEYDOWN && e->msg != WM_SYSKEYDOWN))
            continue;
        if ((ctrl >= 0 && e->ctrl != ctrl) || (alt >= 0 && e->alt != alt) || (shift >= 0 && e->shift != shift))
            continue;
        n++;
    }
    return n;
}

static int modifiers_stuck(void)
{
    return ((GetAsyncKeyState(VK_CONTROL) | GetAsyncKeyState(VK_MENU) | GetAsyncKeyState(VK_SHIFT) |
             GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN)) & 0x8000) != 0;
}

static void dump_events(void)
{
    int i;
    printf("    events seen by the window (%d), menu activations: %d\n", g_nev, g_keymenu);
    for (i = 0; i < g_nev; i++) {
        const Event *e = &g_ev[i];
        const char *kind = e->msg == WM_KEYDOWN ? "down" : e->msg == WM_KEYUP ? "up" :
                           e->msg == WM_SYSKEYDOWN ? "sysdown" : "sysup";
        printf("      %-7s vk=0x%02X  ctrl=%d alt=%d shift=%d win=%d\n", kind, e->vk, e->ctrl, e->alt,
               e->shift, e->win);
    }
}

static int g_scenario_failures;

static void expect(int cond, const char *scenario, const char *what)
{
    if (cond) {
        printf("  ok   %s: %s\n", scenario, what);
    } else {
        printf("  FAIL %s: %s\n", scenario, what);
        printf("::error title=hooktest %s::%s\n", scenario, what);
        g_failures++;
        g_scenario_failures++;
    }
}

static void begin(void)
{
    reset_log();
    g_scenario_failures = 0;
}

static void end(const char *scenario)
{
    pump(120);
    if (g_menu_check_works)
        expect(g_keymenu == 0, scenario, "no Alt-menu activation");
    expect(!modifiers_stuck(), scenario, "no modifier key left down");
    if (g_scenario_failures)
        dump_events();
    fflush(stdout);
}

static void set_targets(const char *targets, HookConfig *hc)
{
    lstrcpynA(hc->targets[TPS_TARGET_BROWSERS], targets, (int)sizeof hc->targets[0]);
    hook_update(hc);
    pump(150);
}

static BOOL activate_window(HWND w)
{
    int attempt;
    for (attempt = 0; attempt < 5; attempt++) {
        HWND fg = GetForegroundWindow();
        if (fg == w)
            return TRUE;
        if (fg) {
            DWORD fg_thread = GetWindowThreadProcessId(fg, NULL);
            AttachThreadInput(GetCurrentThreadId(), fg_thread, TRUE);
            SetForegroundWindow(w);
            SetFocus(w);
            AttachThreadInput(GetCurrentThreadId(), fg_thread, FALSE);
        } else {
            SetForegroundWindow(w);
            SetFocus(w);
        }
        pump(300);
    }
    return GetForegroundWindow() == w;
}

int main(void)
{
    WNDCLASSW wc;
    HookConfig hc;
    DWORD err = 0;
    const char *s;

    setvbuf(stdout, NULL, _IONBF, 0);
    ZeroMemory(&wc, sizeof wc);
    wc.lpfnWndProc = test_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"TpsHookTest";
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    RegisterClassW(&wc);
    g_win = CreateWindowExW(WS_EX_TOPMOST, L"TpsHookTest", L"Tab & Power Shortcuts - hook test",
                            WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 480, 320, NULL, NULL,
                            wc.hInstance, NULL);
    if (!g_win) {
        printf("::error title=hooktest::could not create the test window (%lu)\n", GetLastError());
        return 1;
    }
    ShowWindow(g_win, SW_SHOW);
    UpdateWindow(g_win);
    pump(200);

    if (!activate_window(g_win)) {
        printf("::warning title=hooktest::could not make the test window active (no interactive desktop?) - skipped\n");
        return 2;
    }

    /* Does SendInput reach our window at all here? */
    reset_log();
    tap('A');
    pump(100);
    if (count_down('A', -1, -1, -1) != 1) {
        printf("::warning title=hooktest::typed keys do not reach the test window here - skipped\n");
        return 2;
    }
    printf("  ok   setup: test window is active and receives typed keys\n");

    /* Control experiment: a lone Alt tap must open the menu, otherwise the
     * "no Alt-menu activation" checks below would prove nothing. */
    reset_log();
    tap(VK_LMENU);
    pump(150);
    g_menu_check_works = g_keymenu > 0;
    if (g_menu_check_works)
        printf("  ok   control: a lone Alt tap opens the menu, so the menu checks are meaningful\n");
    else
        printf("::warning title=hooktest::a lone Alt tap did not produce SC_KEYMENU; menu checks skipped\n");

    /* Start the hook with the default shortcuts. Hibernate goes through the
     * hook (as when RegisterHotKey fails) - it only posts a message here. */
    ZeroMemory(&hc, sizeof hc);
    hc.notify = g_win;
    hc.notify_msg = WM_TEST_ACTION;
    lstrcpynA(hc.targets[TPS_TARGET_BROWSERS], "hooktest.exe", (int)sizeof hc.targets[0]);
    hc.bind[0].hk.mods = MOD_CONTROL | MOD_ALT; hc.bind[0].hk.vk = VK_RIGHT;
    hc.bind[0].action = TPS_ACT_NEXT_TAB; hc.bind[0].needs_target = 1; hc.bind[0].repeat = 1; hc.bind[0].enabled = 1;
    hc.bind[1].hk.mods = MOD_CONTROL | MOD_ALT; hc.bind[1].hk.vk = VK_LEFT;
    hc.bind[1].action = TPS_ACT_PREV_TAB; hc.bind[1].needs_target = 1; hc.bind[1].repeat = 1; hc.bind[1].enabled = 1;
    hc.bind[2].hk.mods = MOD_CONTROL | MOD_ALT; hc.bind[2].hk.vk = 'H';
    hc.bind[2].action = TPS_ACT_HIBERNATE; hc.bind[2].needs_target = 0; hc.bind[2].repeat = 0; hc.bind[2].enabled = 1;
    hc.nbind = 3;
    if (!hook_start(&hc, &err)) {
        printf("::error title=hooktest::hook_start failed (error %lu)\n", err);
        return 1;
    }
    pump(150);

    s = "next tab";
    begin();
    down(VK_LCONTROL); down(VK_LMENU); tap(VK_RIGHT); up(VK_LMENU); up(VK_LCONTROL);
    pump(100);
    expect(count_down(VK_TAB, 1, 0, 0) == 1, s, "window got Ctrl+Tab (Ctrl down, Alt up, Shift up)");
    expect(count_down(VK_TAB, -1, -1, -1) == 1, s, "exactly one Tab");
    expect(count_down(VK_RIGHT, -1, -1, -1) == 0, s, "the Right arrow did not leak through");
    end(s);

    s = "previous tab";
    begin();
    down(VK_LCONTROL); down(VK_LMENU); tap(VK_LEFT); up(VK_LMENU); up(VK_LCONTROL);
    pump(100);
    expect(count_down(VK_TAB, 1, 0, 1) == 1, s, "window got Ctrl+Shift+Tab");
    expect(count_down(VK_LEFT, -1, -1, -1) == 0, s, "the Left arrow did not leak through");
    end(s);

    s = "hold Ctrl+Alt, tap Right 3x";
    begin();
    down(VK_LCONTROL); down(VK_LMENU);
    tap(VK_RIGHT); tap(VK_RIGHT); tap(VK_RIGHT);
    up(VK_LMENU); up(VK_LCONTROL);
    pump(100);
    expect(count_down(VK_TAB, 1, 0, 0) == 3, s, "three Ctrl+Tab");
    end(s);

    s = "auto-repeat";
    begin();
    down(VK_LCONTROL); down(VK_LMENU);
    down(VK_RIGHT); down(VK_RIGHT); down(VK_RIGHT); up(VK_RIGHT);
    up(VK_LMENU); up(VK_LCONTROL);
    pump(100);
    expect(count_down(VK_TAB, 1, 0, 0) == 3, s, "one Ctrl+Tab per repeat");
    end(s);

    s = "release Ctrl first";
    begin();
    down(VK_LCONTROL); down(VK_LMENU); tap(VK_RIGHT); up(VK_LCONTROL); up(VK_LMENU);
    pump(100);
    expect(count_down(VK_TAB, 1, 0, 0) == 1, s, "window got Ctrl+Tab");
    end(s);

    s = "release Alt while Right is held";
    begin();
    down(VK_LCONTROL); down(VK_LMENU); down(VK_RIGHT); up(VK_LMENU);
    down(VK_RIGHT); up(VK_RIGHT); up(VK_LCONTROL);
    pump(100);
    expect(count_down(VK_TAB, -1, -1, -1) == 1, s, "exactly one Tab");
    expect(count_down(VK_RIGHT, -1, -1, -1) == 0, s, "no stray Right arrow");
    end(s);

    s = "right-hand Ctrl+Alt";
    begin();
    down(VK_RCONTROL); down(VK_RMENU); tap(VK_RIGHT); up(VK_RMENU); up(VK_RCONTROL);
    pump(100);
    expect(count_down(VK_TAB, 1, 0, 0) == 1, s, "window got Ctrl+Tab");
    end(s);

    s = "extra Shift is not a match";
    begin();
    down(VK_LCONTROL); down(VK_LMENU); down(VK_LSHIFT); tap(VK_RIGHT);
    up(VK_LSHIFT); up(VK_LMENU); up(VK_LCONTROL);
    pump(100);
    expect(count_down(VK_TAB, -1, -1, -1) == 0, s, "no Tab");
    expect(count_down(VK_RIGHT, 1, 1, 1) == 1, s, "Ctrl+Alt+Shift+Right passed through");
    end(s);

    s = "ordinary keys";
    begin();
    tap('B');
    down(VK_LCONTROL); tap(VK_RIGHT); up(VK_LCONTROL);
    pump(100);
    expect(count_down('B', 0, 0, 0) == 1, s, "B passed through");
    expect(count_down(VK_RIGHT, 1, 0, 0) == 1, s, "Ctrl+Right passed through");
    end(s);

    s = "other program active";
    set_targets("notepad.exe", &hc);
    begin();
    down(VK_LCONTROL); down(VK_LMENU); tap(VK_RIGHT); up(VK_LMENU); up(VK_LCONTROL);
    pump(100);
    expect(count_down(VK_TAB, -1, -1, -1) == 0, s, "no Tab");
    expect(count_down(VK_RIGHT, 1, 1, 0) == 1, s, "Ctrl+Alt+Right passed through unchanged");
    end(s);
    set_targets("chrome.exe, hooktest", &hc);

    s = "program list with several names";
    begin();
    down(VK_LCONTROL); down(VK_LMENU); tap(VK_RIGHT); up(VK_LMENU); up(VK_LCONTROL);
    pump(100);
    expect(count_down(VK_TAB, 1, 0, 0) == 1, s, "window got Ctrl+Tab");
    end(s);

    s = "power shortcut via hook";
    begin();
    down(VK_LCONTROL); down(VK_LMENU); down('H'); down('H'); up('H'); up(VK_LMENU); up(VK_LCONTROL);
    pump(150);
    expect(g_actions[TPS_ACT_HIBERNATE] == 1, s, "hibernate requested exactly once (repeat ignored)");
    expect(count_down('H', -1, -1, -1) == 0, s, "the H key did not leak through");
    end(s);

    s = "Excel sheets";
    hc.bind[3].hk.mods = MOD_CONTROL; hc.bind[3].hk.vk = VK_END;
    hc.bind[3].action = TPS_ACT_NEXT_SHEET; hc.bind[3].needs_target = TPS_TARGET_SHEETS; hc.bind[3].repeat = 1; hc.bind[3].enabled = 1;
    hc.bind[4].hk.mods = MOD_CONTROL; hc.bind[4].hk.vk = VK_HOME;
    hc.bind[4].action = TPS_ACT_PREV_SHEET; hc.bind[4].needs_target = TPS_TARGET_SHEETS; hc.bind[4].repeat = 1; hc.bind[4].enabled = 1;
    hc.nbind = 5;
    lstrcpynA(hc.targets[TPS_TARGET_SHEETS], "hooktest.exe", (int)sizeof hc.targets[0]);
    set_targets("chrome.exe", &hc);
    begin();
    down(VK_LCONTROL); tap(VK_END); tap(VK_END); tap(VK_HOME); up(VK_LCONTROL);
    pump(100);
    expect(count_down(VK_NEXT, 1, 0, 0) == 2, s, "window got Ctrl+PageDown twice");
    expect(count_down(VK_PRIOR, 1, 0, 0) == 1, s, "window got Ctrl+PageUp");
    expect(count_down(VK_END, -1, -1, -1) + count_down(VK_HOME, -1, -1, -1) == 0, s, "Home / End did not leak through");
    end(s);

    s = "Excel not active";
    lstrcpynA(hc.targets[TPS_TARGET_SHEETS], "excel.exe", (int)sizeof hc.targets[0]);
    set_targets("chrome.exe, hooktest", &hc);
    begin();
    down(VK_LCONTROL); tap(VK_END); up(VK_LCONTROL);
    pump(100);
    expect(count_down(VK_END, 1, 0, 0) == 1, s, "Ctrl+End passed through unchanged");
    expect(count_down(VK_NEXT, -1, -1, -1) == 0, s, "no PageDown");
    end(s);

    s = "paused";
    hook_set_paused(TRUE);
    begin();
    down(VK_LCONTROL); down(VK_LMENU); tap(VK_RIGHT); up(VK_LMENU); up(VK_LCONTROL);
    pump(100);
    expect(count_down(VK_TAB, -1, -1, -1) == 0, s, "no Tab while paused");
    expect(count_down(VK_RIGHT, -1, -1, -1) == 1, s, "Right passed through while paused");
    end(s);
    hook_set_paused(FALSE);

    hook_stop();
    printf("%s: %d failure(s)\n", g_failures ? "FAILED" : "PASSED", g_failures);
    if (!g_failures)
        printf("::notice title=hooktest::all keyboard end-to-end checks passed%s\n",
               g_menu_check_works ? "" : " (menu checks skipped)");
    DestroyWindow(g_win);
    return g_failures ? 1 : 0;
}
