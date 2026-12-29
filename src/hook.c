/*
 * hook.c - low-level keyboard hook (WH_KEYBOARD_LL) on its own thread.
 *
 * The hook decides, per key event, whether to let it through or to block it
 * and type something else instead (see core.c). It runs on a dedicated
 * thread that does nothing but pump messages, so the hook always answers
 * quickly even while the main thread shows a dialog. Windows silently
 * removes low-level hooks that respond too slowly.
 */
#include "app.h"

#include <stdlib.h>
#include <string.h>

#define HM_SETCONFIG (WM_APP + 100)  /* lParam = HookConfig* (malloc'd) */

static HANDLE g_thread;
static DWORD g_thread_id;
static HANDLE g_ready;
static DWORD g_start_error;
static HHOOK g_hook;                 /* used only on the hook thread */
static TpsEngine g_engine;           /* used only on the hook thread */
static HookConfig g_cfg;             /* used only on the hook thread */
static HookConfig g_pending;         /* main thread's copy, used to (re)start */
static volatile LONG g_paused;

/* Foreground-process cache (hook thread only) */
static DWORD g_cache_pid, g_cache_tick;
static HWND g_cache_hwnd;
static int g_cache_result[TPS_TARGET_COUNT];

static BOOL is_extended_key(WORD vk)
{
    switch (vk) {
    case VK_RCONTROL: case VK_RMENU: case VK_LWIN: case VK_RWIN: case VK_APPS:
    case VK_INSERT: case VK_DELETE: case VK_HOME: case VK_END:
    case VK_PRIOR: case VK_NEXT: case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN:
    case VK_DIVIDE: case VK_NUMLOCK: case VK_SNAPSHOT:
        return TRUE;
    default:
        return FALSE;
    }
}

void hook_send_keys(const TpsKey *keys, int n)
{
    INPUT in[TPS_MAX_KEYS];
    int i;

    if (n <= 0)
        return;
    if (n > TPS_MAX_KEYS)
        n = TPS_MAX_KEYS;
    ZeroMemory(in, sizeof in);
    for (i = 0; i < n; i++) {
        WORD vk = keys[i].vk;
        in[i].type = INPUT_KEYBOARD;
        in[i].ki.wVk = vk;
        in[i].ki.wScan = (WORD)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
        in[i].ki.dwFlags = (keys[i].up ? KEYEVENTF_KEYUP : 0) |
                           (is_extended_key(vk) ? KEYEVENTF_EXTENDEDKEY : 0);
        in[i].ki.dwExtraInfo = TPS_INJECT_MARK;
    }
    SendInput((UINT)n, in, sizeof(INPUT));
}

static void read_mods(TpsMods *m)
{
    m->lctrl = (GetAsyncKeyState(VK_LCONTROL) & 0x8000) != 0;
    m->rctrl = (GetAsyncKeyState(VK_RCONTROL) & 0x8000) != 0;
    m->lalt = (GetAsyncKeyState(VK_LMENU) & 0x8000) != 0;
    m->ralt = (GetAsyncKeyState(VK_RMENU) & 0x8000) != 0;
    m->lshift = (GetAsyncKeyState(VK_LSHIFT) & 0x8000) != 0;
    m->rshift = (GetAsyncKeyState(VK_RSHIFT) & 0x8000) != 0;
    m->lwin = (GetAsyncKeyState(VK_LWIN) & 0x8000) != 0;
    m->rwin = (GetAsyncKeyState(VK_RWIN) & 0x8000) != 0;
}

/* Is the active window one of the programs configured for this TPS_TARGET_*? */
static int target_active(int which, void *ctx)
{
    HWND fg;
    DWORD pid = 0, now;
    int result[TPS_TARGET_COUNT] = { 0 };
    int t;
    (void)ctx;

    if (which <= TPS_TARGET_ANY || which >= TPS_TARGET_COUNT)
        return which == TPS_TARGET_ANY;
    if (tps_list_matches_all(g_cfg.targets[which]))
        return 1;
    fg = GetForegroundWindow();
    if (!fg)
        return 0;
    GetWindowThreadProcessId(fg, &pid);
    if (!pid)
        return 0;

    now = GetTickCount();
    if (pid == g_cache_pid && fg == g_cache_hwnd && now - g_cache_tick < 2000)
        return g_cache_result[which];

    {
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (h) {
            WCHAR path[MAX_PATH * 2];
            DWORD len = (DWORD)(sizeof path / sizeof path[0]);
            if (QueryFullProcessImageNameW(h, 0, path, &len)) {
                char u8[MAX_PATH * 6];
                if (WideCharToMultiByte(CP_UTF8, 0, path, -1, u8, (int)sizeof u8, NULL, NULL))
                    for (t = 1; t < TPS_TARGET_COUNT; t++)
                        result[t] = tps_name_in_list(g_cfg.targets[t], u8);
            }
            CloseHandle(h);
        }
    }
    g_cache_pid = pid;
    g_cache_hwnd = fg;
    g_cache_tick = now;
    memcpy(g_cache_result, result, sizeof result);
    return result[which];
}

static LRESULT CALLBACK ll_keyboard_proc(int code, WPARAM wp, LPARAM lp)
{
    if (code == HC_ACTION) {
        const KBDLLHOOKSTRUCT *k = (const KBDLLHOOKSTRUCT *)lp;
        if (k->dwExtraInfo != TPS_INJECT_MARK) {
            TpsMods m;
            TpsResult r;
            read_mods(&m);
            g_engine.paused = g_paused != 0;
            tps_engine_key(&g_engine, k->vkCode, (k->flags & LLKHF_UP) != 0, &m,
                           target_active, NULL, &r);
            if (r.nkeys)
                hook_send_keys(r.keys, r.nkeys);
            if (r.action != TPS_ACT_NONE && g_cfg.notify)
                PostMessageW(g_cfg.notify, g_cfg.notify_msg, (WPARAM)r.action, (LPARAM)k->vkCode);
            if (r.swallow)
                return 1;
        }
    }
    return CallNextHookEx(g_hook, code, wp, lp);
}

static void apply_config(const HookConfig *c)
{
    int t;
    g_cfg = *c;
    for (t = 0; t < TPS_TARGET_COUNT; t++)
        g_cfg.targets[t][sizeof g_cfg.targets[t] - 1] = 0;
    tps_engine_set_bindings(&g_engine, c->bind, c->nbind);
    g_cache_pid = 0;
    g_cache_hwnd = NULL;
}

static DWORD WINAPI hook_thread(LPVOID param)
{
    MSG msg;
    (void)param;

    /* Make sure this thread has a message queue before anyone posts to it. */
    PeekMessageW(&msg, NULL, WM_USER, WM_USER, PM_NOREMOVE);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);

    tps_engine_init(&g_engine);
    apply_config(&g_pending);
    g_hook = SetWindowsHookExW(WH_KEYBOARD_LL, ll_keyboard_proc, GetModuleHandleW(NULL), 0);
    g_start_error = g_hook ? 0 : GetLastError();
    SetEvent(g_ready);
    if (!g_hook)
        return 1;

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (msg.hwnd == NULL && msg.message == HM_SETCONFIG) {
            HookConfig *c = (HookConfig *)msg.lParam;
            if (c) {
                apply_config(c);
                free(c);
            }
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    UnhookWindowsHookEx(g_hook);
    g_hook = NULL;
    return 0;
}

BOOL hook_is_running(void)
{
    return g_thread != NULL;
}

BOOL hook_start(const HookConfig *cfg, DWORD *error)
{
    if (error)
        *error = 0;
    if (cfg)
        g_pending = *cfg;
    if (g_thread)
        hook_stop();

    g_ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!g_ready) {
        if (error)
            *error = GetLastError();
        return FALSE;
    }
    g_start_error = 0;
    g_thread = CreateThread(NULL, 0, hook_thread, NULL, 0, &g_thread_id);
    if (!g_thread) {
        if (error)
            *error = GetLastError();
        CloseHandle(g_ready);
        g_ready = NULL;
        return FALSE;
    }
    WaitForSingleObject(g_ready, 10000);
    CloseHandle(g_ready);
    g_ready = NULL;

    if (g_start_error) {
        if (error)
            *error = g_start_error;
        WaitForSingleObject(g_thread, 2000);
        CloseHandle(g_thread);
        g_thread = NULL;
        g_thread_id = 0;
        app_log(L"Keyboard hook could not be installed (error %lu)", g_start_error);
        return FALSE;
    }
    return TRUE;
}

void hook_stop(void)
{
    if (!g_thread)
        return;
    PostThreadMessageW(g_thread_id, WM_QUIT, 0, 0);
    if (WaitForSingleObject(g_thread, 3000) != WAIT_OBJECT_0)
        app_log(L"Keyboard hook thread did not stop in time");
    CloseHandle(g_thread);
    g_thread = NULL;
    g_thread_id = 0;
}

void hook_update(const HookConfig *cfg)
{
    g_pending = *cfg;
    if (g_thread) {
        HookConfig *copy = (HookConfig *)malloc(sizeof *copy);
        if (copy) {
            *copy = *cfg;
            if (!PostThreadMessageW(g_thread_id, HM_SETCONFIG, 0, (LPARAM)copy))
                free(copy);
        }
    }
}

void hook_set_paused(BOOL paused)
{
    InterlockedExchange(&g_paused, paused ? 1 : 0);
}
