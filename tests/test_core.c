/*
 * Unit tests for src/core.c. Builds and runs on Linux, macOS or Windows:
 *   cc -std=c99 -Wall -Wextra -o test_core tests/test_core.c src/core.c && ./test_core
 *
 * Includes a small keyboard simulator: it models the system's key state and
 * what the foreground app sees, so the tab-switching key sequences can be
 * checked for the things that matter (Ctrl+Tab arrives with Ctrl down and Alt
 * up, the arrow key never leaks through, no lone Alt/Win "tap" opens a menu,
 * and no key is left stuck down).
 */
#include "../src/core.h"
#include "../src/icons.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures, g_checks;

#define CHECK(cond) do { \
    g_checks++; \
    if (!(cond)) { g_failures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

#define CHECK_EQ_INT(a, b) do { \
    long long _a = (long long)(a), _b = (long long)(b); \
    g_checks++; \
    if (_a != _b) { g_failures++; printf("FAIL %s:%d: %s == %lld, expected %lld\n", __FILE__, __LINE__, #a, _a, _b); } \
} while (0)

#define CHECK_EQ_STR(a, b) do { \
    const char *_a = (a), *_b = (b); \
    g_checks++; \
    if (strcmp(_a, _b) != 0) { g_failures++; printf("FAIL %s:%d: %s == \"%s\", expected \"%s\"\n", __FILE__, __LINE__, #a, _a, _b); } \
} while (0)

/* Key codes used in tests */
#define VK_LEFT  0x25u
#define VK_RIGHT 0x27u
#define VK_END   0x23u
#define VK_HOME  0x24u
#define VK_H     0x48u
#define VK_A     0x41u

/* ------------------------------------------------------------------ */
/* Hotkey parsing                                                      */
/* ------------------------------------------------------------------ */

static void test_parse(void)
{
    TpsHotkey hk;
    char err[128], buf[64];

    CHECK(tps_parse_hotkey("Ctrl+Alt+Right", &hk, err, sizeof err));
    CHECK_EQ_INT(hk.mods, TPS_MOD_CTRL | TPS_MOD_ALT);
    CHECK_EQ_INT(hk.vk, 0x27);

    CHECK(tps_parse_hotkey("  ctrl + alt + left ", &hk, err, sizeof err));
    CHECK_EQ_INT(hk.mods, TPS_MOD_CTRL | TPS_MOD_ALT);
    CHECK_EQ_INT(hk.vk, 0x25);

    CHECK(tps_parse_hotkey("Ctrl+Alt+h", &hk, err, sizeof err));
    CHECK_EQ_INT(hk.vk, 'H');
    CHECK(tps_parse_hotkey("Control+Alt+S", &hk, err, sizeof err));
    CHECK_EQ_INT(hk.vk, 'S');
    CHECK_EQ_INT(hk.mods, TPS_MOD_CTRL | TPS_MOD_ALT);

    CHECK(tps_parse_hotkey("Win+Shift+F12", &hk, err, sizeof err));
    CHECK_EQ_INT(hk.mods, TPS_MOD_WIN | TPS_MOD_SHIFT);
    CHECK_EQ_INT(hk.vk, 0x7B);

    CHECK(tps_parse_hotkey("F24", &hk, err, sizeof err));
    CHECK_EQ_INT(hk.mods, 0);
    CHECK_EQ_INT(hk.vk, 0x87);

    CHECK(tps_parse_hotkey("Ctrl+PgDn", &hk, err, sizeof err));
    CHECK_EQ_INT(hk.vk, 0x22);
    CHECK(tps_parse_hotkey("Alt+Numpad7", &hk, err, sizeof err));
    CHECK_EQ_INT(hk.vk, 0x67);
    CHECK(tps_parse_hotkey("Ctrl+VK27", &hk, err, sizeof err));
    CHECK_EQ_INT(hk.vk, 0x27);
    CHECK(tps_parse_hotkey("Ctrl+Alt+Plus", &hk, err, sizeof err));
    CHECK_EQ_INT(hk.vk, 0xBB);
    CHECK(tps_parse_hotkey("Ctrl+Alt+[", &hk, err, sizeof err));
    CHECK_EQ_INT(hk.vk, 0xDB);

    /* empty = turned off */
    CHECK(tps_parse_hotkey("", &hk, err, sizeof err));
    CHECK_EQ_INT(hk.vk, 0);
    CHECK(tps_parse_hotkey("   ", &hk, err, sizeof err));
    CHECK_EQ_INT(hk.vk, 0);
    CHECK(tps_parse_hotkey(NULL, &hk, err, sizeof err));
    CHECK_EQ_INT(hk.vk, 0);

    /* errors */
    CHECK(!tps_parse_hotkey("Ctrl+Alt", &hk, err, sizeof err));
    CHECK(strstr(err, "no key") != NULL);
    CHECK(!tps_parse_hotkey("Ctrl+Alt+Foo", &hk, err, sizeof err));
    CHECK(strstr(err, "Foo") != NULL);
    CHECK(!tps_parse_hotkey("Ctrl+A+B", &hk, err, sizeof err));
    CHECK(!tps_parse_hotkey("Ctrl++", &hk, err, sizeof err));
    CHECK(!tps_parse_hotkey("Ctrl+Alt+", &hk, err, sizeof err));
    CHECK(!tps_parse_hotkey("F25", &hk, err, sizeof err));
    CHECK(!tps_parse_hotkey("Ctrl+VKA4", &hk, err, sizeof err)); /* LMenu is a modifier */

    /* formatting */
    hk.mods = TPS_MOD_CTRL | TPS_MOD_ALT;
    hk.vk = 0x27;
    tps_format_hotkey(&hk, buf, sizeof buf);
    CHECK_EQ_STR(buf, "Ctrl+Alt+Right");
    hk.mods = TPS_MOD_WIN | TPS_MOD_SHIFT | TPS_MOD_CTRL | TPS_MOD_ALT;
    hk.vk = 'H';
    tps_format_hotkey(&hk, buf, sizeof buf);
    CHECK_EQ_STR(buf, "Ctrl+Alt+Shift+Win+H");
    hk.vk = 0;
    tps_format_hotkey(&hk, buf, sizeof buf);
    CHECK_EQ_STR(buf, "(off)");
    CHECK_EQ_STR(tps_key_name(0x1B, buf, sizeof buf), "Esc");
    CHECK_EQ_STR(tps_key_name(0x70, buf, sizeof buf), "F1");
    CHECK_EQ_STR(tps_key_name(0x63, buf, sizeof buf), "Numpad3");
    CHECK_EQ_STR(tps_key_name(0xE8, buf, sizeof buf), "VKE8");

    /* round trip through format + parse */
    {
        static const char *samples[] = {
            "Ctrl+Alt+Right", "Ctrl+Alt+Left", "Ctrl+Alt+H", "Ctrl+Alt+S",
            "Shift+Win+PageUp", "Alt+F4", "Ctrl+Numpad0", "Ctrl+Alt+Delete", NULL
        };
        int i;
        for (i = 0; samples[i]; i++) {
            TpsHotkey a, b;
            CHECK(tps_parse_hotkey(samples[i], &a, err, sizeof err));
            tps_format_hotkey(&a, buf, sizeof buf);
            CHECK(tps_parse_hotkey(buf, &b, err, sizeof err));
            CHECK_EQ_INT(a.mods, b.mods);
            CHECK_EQ_INT(a.vk, b.vk);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Program list + power decisions                                      */
/* ------------------------------------------------------------------ */

static void test_lists(void)
{
    CHECK(tps_name_in_list("chrome.exe", "C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe"));
    CHECK(tps_name_in_list("chrome.exe", "CHROME.EXE"));
    CHECK(tps_name_in_list("msedge.exe, chrome.exe", "chrome.exe"));
    CHECK(tps_name_in_list("msedge.exe;chrome", "c:/x/Chrome.exe"));
    CHECK(tps_name_in_list(" brave.exe ,  firefox.exe ", "D:\\apps\\firefox.exe"));
    CHECK(!tps_name_in_list("chrome.exe", "C:\\Windows\\notepad.exe"));
    CHECK(!tps_name_in_list("chrome.exe", "chrome.exe.bak"));
    CHECK(!tps_name_in_list("chrome", "chromeX.exe"));
    CHECK(!tps_name_in_list("", "chrome.exe"));
    CHECK(!tps_name_in_list(NULL, "chrome.exe"));
    CHECK(tps_name_in_list("*", "anything.exe"));
    CHECK(tps_name_in_list("chrome.exe, *", "notepad.exe"));
    CHECK(tps_list_matches_all(" * "));
    CHECK(!tps_list_matches_all("chrome.exe"));
}

static void test_power(void)
{
    TpsPowerCaps c;

    /* A Modern Standby laptop with hibernation turned on (typical new laptop) */
    memset(&c, 0, sizeof c);
    c.aoac = 1; c.s4 = 1; c.hiberfile_present = 1; c.hiberfile_type = TPS_HIBERFILE_FULL;
    CHECK_EQ_INT(tps_choose_sleep(&c, TPS_SLEEP_AUTO), TPS_SLEEPVIA_STANDBY);
    CHECK_EQ_INT(tps_check_hibernate(&c), TPS_HIB_OK);
    CHECK_EQ_INT(tps_choose_sleep(&c, TPS_SLEEP_SUSPEND), TPS_SLEEPVIA_SUSPEND);
    CHECK_EQ_INT(tps_choose_sleep(&c, TPS_SLEEP_DISPLAYOFF), TPS_SLEEPVIA_DISPLAYOFF);

    /* Hibernation turned off */
    c.hiberfile_present = 0; c.hiberfile_type = 0;
    CHECK_EQ_INT(tps_check_hibernate(&c), TPS_HIB_DISABLED);
    c.s4 = 0; /* Windows may also clear S4 when hibernation is off */
    CHECK_EQ_INT(tps_check_hibernate(&c), TPS_HIB_DISABLED);

    /* Reduced hiberfile (Fast Startup only) */
    c.s4 = 1; c.hiberfile_present = 1; c.hiberfile_type = TPS_HIBERFILE_REDUCED;
    CHECK_EQ_INT(tps_check_hibernate(&c), TPS_HIB_REDUCED);

    /* Hiberfile present but S4 blocked */
    c.s4 = 0; c.hiberfile_type = TPS_HIBERFILE_FULL;
    CHECK_EQ_INT(tps_check_hibernate(&c), TPS_HIB_UNSUPPORTED);
    c.hiberfile_type = 0; /* type not reported by older Windows */
    c.s4 = 1;
    CHECK_EQ_INT(tps_check_hibernate(&c), TPS_HIB_OK);

    /* Classic S3 desktop */
    memset(&c, 0, sizeof c);
    c.s3 = 1;
    CHECK_EQ_INT(tps_choose_sleep(&c, TPS_SLEEP_AUTO), TPS_SLEEPVIA_SUSPEND);
    CHECK_EQ_INT(tps_choose_sleep(&c, TPS_SLEEP_STANDBY), TPS_SLEEPVIA_STANDBY);

    /* VM without sleep */
    memset(&c, 0, sizeof c);
    CHECK_EQ_INT(tps_choose_sleep(&c, TPS_SLEEP_AUTO), TPS_SLEEPVIA_NONE);

    CHECK_EQ_INT(tps_parse_sleep_method("auto"), TPS_SLEEP_AUTO);
    CHECK_EQ_INT(tps_parse_sleep_method(""), TPS_SLEEP_AUTO);
    CHECK_EQ_INT(tps_parse_sleep_method("Standby"), TPS_SLEEP_STANDBY);
    CHECK_EQ_INT(tps_parse_sleep_method("Modern Standby"), TPS_SLEEP_STANDBY);
    CHECK_EQ_INT(tps_parse_sleep_method("suspend"), TPS_SLEEP_SUSPEND);
    CHECK_EQ_INT(tps_parse_sleep_method("S3"), TPS_SLEEP_SUSPEND);
    CHECK_EQ_INT(tps_parse_sleep_method("Display Off"), TPS_SLEEP_DISPLAYOFF);
    CHECK_EQ_INT(tps_parse_sleep_method("screen-off"), TPS_SLEEP_DISPLAYOFF);
    CHECK_EQ_INT(tps_parse_sleep_method("nap"), -1);
}

/* ------------------------------------------------------------------ */
/* Keyboard simulator                                                  */
/* ------------------------------------------------------------------ */

typedef struct {
    unsigned vk;
    int up;
    unsigned mods; /* modifier bits the app sees while handling the message */
} Seen;

typedef struct {
    TpsEngine eng;
    unsigned char logical[256]; /* what Windows thinks is down */
    unsigned char physical[256];/* what the user is really holding */
    Seen seen[1024];            /* what the foreground app received */
    int nseen;
    unsigned last_down;         /* last key-down the app saw (for menu taps) */
    int menu_taps;              /* Alt/Win released with no other key-down since it was pressed */
    int target;                 /* is the browser active? */
    int target_queries;
    int actions[TPS_ACT_COUNT];
    int invariant_broken;
} Sim;

static int sim_target(int which, void *ctx)
{
    Sim *s = (Sim *)ctx;
    s->target_queries++;
    return s->target == which;
}

static int is_alt_or_win(unsigned vk)
{
    return vk == TPS_VK_LMENU || vk == TPS_VK_RMENU || vk == TPS_VK_LWIN || vk == TPS_VK_RWIN;
}

static void sim_mods(const Sim *s, TpsMods *m)
{
    m->lctrl = s->logical[TPS_VK_LCONTROL];
    m->rctrl = s->logical[TPS_VK_RCONTROL];
    m->lalt = s->logical[TPS_VK_LMENU];
    m->ralt = s->logical[TPS_VK_RMENU];
    m->lshift = s->logical[TPS_VK_LSHIFT];
    m->rshift = s->logical[TPS_VK_RSHIFT];
    m->lwin = s->logical[TPS_VK_LWIN];
    m->rwin = s->logical[TPS_VK_RWIN];
}

/* An event reaches the system and the foreground app. */
static void sim_deliver(Sim *s, unsigned vk, int up)
{
    TpsMods m;
    s->logical[vk] = (unsigned char)!up;
    sim_mods(s, &m);
    if (s->nseen < (int)(sizeof s->seen / sizeof s->seen[0])) {
        s->seen[s->nseen].vk = vk;
        s->seen[s->nseen].up = up;
        s->seen[s->nseen].mods = tps_mods_bits(&m);
        s->nseen++;
    }
    if (!up) {
        s->last_down = vk;
    } else if (is_alt_or_win(vk) && s->last_down == vk) {
        s->menu_taps++;
        s->last_down = 0;
    }
}

static void sim_init(Sim *s, const TpsBinding *b, int n)
{
    memset(s, 0, sizeof *s);
    tps_engine_init(&s->eng);
    tps_engine_set_bindings(&s->eng, b, n);
    s->target = 1;
}

/* A real (physical) key event: goes through the engine like the hook does. */
static void sim_key(Sim *s, unsigned vk, int up)
{
    TpsMods m;
    TpsResult r;
    int i;

    s->physical[vk] = (unsigned char)!up;
    sim_mods(s, &m);
    tps_engine_key(&s->eng, vk, up, &m, sim_target, s, &r);
    if (!r.swallow)
        sim_deliver(s, vk, up);
    for (i = 0; i < r.nkeys; i++)
        sim_deliver(s, r.keys[i].vk, r.keys[i].up); /* our own keys skip the engine */
    if (r.action > 0 && r.action < TPS_ACT_COUNT)
        s->actions[r.action]++;

    /* After every real event, Windows' modifier state must match the keys
     * the user is really holding. */
    {
        static const unsigned mods[] = {
            TPS_VK_LCONTROL, TPS_VK_RCONTROL, TPS_VK_LMENU, TPS_VK_RMENU,
            TPS_VK_LSHIFT, TPS_VK_RSHIFT, TPS_VK_LWIN, TPS_VK_RWIN
        };
        size_t k;
        for (k = 0; k < sizeof mods / sizeof mods[0]; k++)
            if (s->logical[mods[k]] != s->physical[mods[k]])
                s->invariant_broken++;
    }
}

static void down(Sim *s, unsigned vk) { sim_key(s, vk, 0); }
static void up(Sim *s, unsigned vk) { sim_key(s, vk, 1); }
static void tap(Sim *s, unsigned vk) { down(s, vk); up(s, vk); }

static int count_down(const Sim *s, unsigned vk, int want_mods, unsigned mods)
{
    int i, n = 0;
    for (i = 0; i < s->nseen; i++)
        if (s->seen[i].vk == vk && !s->seen[i].up && (!want_mods || s->seen[i].mods == mods))
            n++;
    return n;
}

static int any_down(const Sim *s)
{
    int i;
    for (i = 0; i < 256; i++)
        if (s->logical[i])
            return 1;
    return 0;
}

static void default_bindings(TpsBinding *b, int *n)
{
    memset(b, 0, sizeof(TpsBinding) * 4);
    b[0].hk.mods = TPS_MOD_CTRL | TPS_MOD_ALT; b[0].hk.vk = VK_RIGHT;
    b[0].action = TPS_ACT_NEXT_TAB; b[0].needs_target = 1; b[0].repeat = 1; b[0].enabled = 1;
    b[1].hk.mods = TPS_MOD_CTRL | TPS_MOD_ALT; b[1].hk.vk = VK_LEFT;
    b[1].action = TPS_ACT_PREV_TAB; b[1].needs_target = 1; b[1].repeat = 1; b[1].enabled = 1;
    b[2].hk.mods = TPS_MOD_CTRL | TPS_MOD_ALT; b[2].hk.vk = VK_H;
    b[2].action = TPS_ACT_HIBERNATE; b[2].needs_target = 0; b[2].repeat = 0; b[2].enabled = 1;
    b[3].hk.mods = TPS_MOD_CTRL | TPS_MOD_ALT; b[3].hk.vk = 'S';
    b[3].action = TPS_ACT_SLEEP; b[3].needs_target = 0; b[3].repeat = 0; b[3].enabled = 0;
    *n = 4;
}

#define CTRL TPS_MOD_CTRL
#define SHIFT TPS_MOD_SHIFT

static void expect_clean(const Sim *s, const char *name)
{
    if (s->menu_taps) printf("  [%s] menu taps: %d\n", name, s->menu_taps);
    if (s->invariant_broken) printf("  [%s] modifier state diverged %d time(s)\n", name, s->invariant_broken);
    CHECK_EQ_INT(s->menu_taps, 0);
    CHECK_EQ_INT(s->invariant_broken, 0);
    CHECK(!any_down(s));
    CHECK_EQ_INT(count_down(s, VK_RIGHT, 0, 0) + count_down(s, VK_LEFT, 0, 0), 0);
}

static void test_engine(void)
{
    TpsBinding b[8];
    int n;
    Sim s;

    default_bindings(b, &n);

    /* 1. Ctrl+Alt+Right -> Ctrl+Tab */
    sim_init(&s, b, n);
    down(&s, TPS_VK_LCONTROL); down(&s, TPS_VK_LMENU);
    tap(&s, VK_RIGHT);
    up(&s, TPS_VK_LMENU); up(&s, TPS_VK_LCONTROL);
    CHECK_EQ_INT(count_down(&s, TPS_VK_TAB, 1, CTRL), 1);
    CHECK_EQ_INT(count_down(&s, TPS_VK_TAB, 0, 0), 1);
    expect_clean(&s, "next");

    /* 2. Ctrl+Alt+Left -> Ctrl+Shift+Tab */
    sim_init(&s, b, n);
    down(&s, TPS_VK_LCONTROL); down(&s, TPS_VK_LMENU);
    tap(&s, VK_LEFT);
    up(&s, TPS_VK_LMENU); up(&s, TPS_VK_LCONTROL);
    CHECK_EQ_INT(count_down(&s, TPS_VK_TAB, 1, CTRL | SHIFT), 1);
    CHECK_EQ_INT(count_down(&s, TPS_VK_TAB, 0, 0), 1);
    expect_clean(&s, "prev");

    /* 3. Hold Ctrl+Alt, tap Right three times, Left once */
    sim_init(&s, b, n);
    down(&s, TPS_VK_LCONTROL); down(&s, TPS_VK_LMENU);
    tap(&s, VK_RIGHT); tap(&s, VK_RIGHT); tap(&s, VK_RIGHT); tap(&s, VK_LEFT);
    up(&s, TPS_VK_LMENU); up(&s, TPS_VK_LCONTROL);
    CHECK_EQ_INT(count_down(&s, TPS_VK_TAB, 1, CTRL), 3);
    CHECK_EQ_INT(count_down(&s, TPS_VK_TAB, 1, CTRL | SHIFT), 1);
    expect_clean(&s, "multi-tap");

    /* 4. Keyboard auto-repeat while holding Right */
    sim_init(&s, b, n);
    down(&s, TPS_VK_LCONTROL); down(&s, TPS_VK_LMENU);
    down(&s, VK_RIGHT); down(&s, VK_RIGHT); down(&s, VK_RIGHT); down(&s, VK_RIGHT);
    up(&s, VK_RIGHT);
    up(&s, TPS_VK_LMENU); up(&s, TPS_VK_LCONTROL);
    CHECK_EQ_INT(count_down(&s, TPS_VK_TAB, 1, CTRL), 4);
    expect_clean(&s, "auto-repeat");

    /* 5. Release Ctrl before Alt */
    sim_init(&s, b, n);
    down(&s, TPS_VK_LCONTROL); down(&s, TPS_VK_LMENU);
    tap(&s, VK_RIGHT);
    up(&s, TPS_VK_LCONTROL); up(&s, TPS_VK_LMENU);
    CHECK_EQ_INT(count_down(&s, TPS_VK_TAB, 1, CTRL), 1);
    expect_clean(&s, "ctrl-first");

    /* 6. Press Alt before Ctrl */
    sim_init(&s, b, n);
    down(&s, TPS_VK_LMENU); down(&s, TPS_VK_LCONTROL);
    tap(&s, VK_RIGHT);
    up(&s, TPS_VK_LMENU); up(&s, TPS_VK_LCONTROL);
    CHECK_EQ_INT(count_down(&s, TPS_VK_TAB, 1, CTRL), 1);
    expect_clean(&s, "alt-first");

    /* 7. Let go of Alt while Right is still held and repeating */
    sim_init(&s, b, n);
    down(&s, TPS_VK_LCONTROL); down(&s, TPS_VK_LMENU);
    down(&s, VK_RIGHT);
    up(&s, TPS_VK_LMENU);
    down(&s, VK_RIGHT); down(&s, VK_RIGHT); /* repeats with only Ctrl held: ignored */
    up(&s, VK_RIGHT);
    up(&s, TPS_VK_LCONTROL);
    CHECK_EQ_INT(count_down(&s, TPS_VK_TAB, 0, 0), 1);
    expect_clean(&s, "alt-released-early");

    /* 8. Browser not active: keys pass through untouched */
    sim_init(&s, b, n);
    s.target = 0;
    down(&s, TPS_VK_LCONTROL); down(&s, TPS_VK_LMENU);
    tap(&s, VK_RIGHT);
    up(&s, TPS_VK_LMENU); up(&s, TPS_VK_LCONTROL);
    CHECK_EQ_INT(count_down(&s, TPS_VK_TAB, 0, 0), 0);
    CHECK_EQ_INT(count_down(&s, VK_RIGHT, 1, CTRL | TPS_MOD_ALT), 1);
    CHECK_EQ_INT(s.menu_taps, 0);
    CHECK_EQ_INT(s.invariant_broken, 0);
    CHECK(!any_down(&s));

    /* 9. Paused: keys pass through */
    sim_init(&s, b, n);
    s.eng.paused = 1;
    down(&s, TPS_VK_LCONTROL); down(&s, TPS_VK_LMENU);
    tap(&s, VK_RIGHT);
    up(&s, TPS_VK_LMENU); up(&s, TPS_VK_LCONTROL);
    CHECK_EQ_INT(count_down(&s, TPS_VK_TAB, 0, 0), 0);
    CHECK_EQ_INT(count_down(&s, VK_RIGHT, 0, 0), 1);
    CHECK(!any_down(&s));

    /* 10. Ordinary keys are untouched and never ask for the target */
    sim_init(&s, b, n);
    tap(&s, VK_A);
    tap(&s, VK_RIGHT);
    down(&s, TPS_VK_LCONTROL); tap(&s, VK_RIGHT); up(&s, TPS_VK_LCONTROL);
    CHECK_EQ_INT(count_down(&s, VK_A, 0, 0), 1);
    CHECK_EQ_INT(count_down(&s, VK_RIGHT, 1, 0), 1);
    CHECK_EQ_INT(count_down(&s, VK_RIGHT, 1, CTRL), 1);
    CHECK_EQ_INT(s.target_queries, 0);
    CHECK(!any_down(&s));

    /* 11. Extra modifiers: Ctrl+Alt+Shift+Right is not Ctrl+Alt+Right */
    sim_init(&s, b, n);
    down(&s, TPS_VK_LCONTROL); down(&s, TPS_VK_LMENU); down(&s, TPS_VK_LSHIFT);
    tap(&s, VK_RIGHT);
    up(&s, TPS_VK_LSHIFT); up(&s, TPS_VK_LMENU); up(&s, TPS_VK_LCONTROL);
    CHECK_EQ_INT(count_down(&s, TPS_VK_TAB, 0, 0), 0);
    CHECK_EQ_INT(count_down(&s, VK_RIGHT, 1, CTRL | TPS_MOD_ALT | SHIFT), 1);

    /* 12. Right-hand Ctrl and Alt */
    sim_init(&s, b, n);
    down(&s, TPS_VK_RCONTROL); down(&s, TPS_VK_RMENU);
    tap(&s, VK_LEFT); tap(&s, VK_RIGHT);
    up(&s, TPS_VK_RMENU); up(&s, TPS_VK_RCONTROL);
    CHECK_EQ_INT(count_down(&s, TPS_VK_TAB, 1, CTRL | SHIFT), 1);
    CHECK_EQ_INT(count_down(&s, TPS_VK_TAB, 1, CTRL), 1);
    expect_clean(&s, "right-hand");

    /* 13. Power shortcut handled by the hook (RegisterHotKey failed) */
    sim_init(&s, b, n);
    down(&s, TPS_VK_LCONTROL); down(&s, TPS_VK_LMENU);
    down(&s, VK_H); down(&s, VK_H); down(&s, VK_H); /* repeats must not re-trigger */
    up(&s, VK_H);
    up(&s, TPS_VK_LMENU); up(&s, TPS_VK_LCONTROL);
    CHECK_EQ_INT(s.actions[TPS_ACT_HIBERNATE], 1);
    CHECK_EQ_INT(count_down(&s, VK_H, 0, 0), 0);
    CHECK_EQ_INT(s.menu_taps, 0);
    CHECK_EQ_INT(s.invariant_broken, 0);
    CHECK(!any_down(&s));

    /* 14. Disabled binding (Sleep registered with RegisterHotKey instead) */
    sim_init(&s, b, n);
    down(&s, TPS_VK_LCONTROL); down(&s, TPS_VK_LMENU);
    tap(&s, 'S');
    up(&s, TPS_VK_LMENU); up(&s, TPS_VK_LCONTROL);
    CHECK_EQ_INT(s.actions[TPS_ACT_SLEEP], 0);
    CHECK_EQ_INT(count_down(&s, 'S', 0, 0), 1);

    /* 15. A different shortcut that uses Shift for "next" (Ctrl+Shift+Right):
     *     Shift must be lifted so the browser sees plain Ctrl+Tab */
    {
        TpsBinding c[2];
        memset(c, 0, sizeof c);
        c[0].hk.mods = TPS_MOD_CTRL | TPS_MOD_SHIFT; c[0].hk.vk = VK_RIGHT;
        c[0].action = TPS_ACT_NEXT_TAB; c[0].needs_target = 1; c[0].repeat = 1; c[0].enabled = 1;
        c[1].hk.mods = TPS_MOD_CTRL | TPS_MOD_SHIFT; c[1].hk.vk = VK_LEFT;
        c[1].action = TPS_ACT_PREV_TAB; c[1].needs_target = 1; c[1].repeat = 1; c[1].enabled = 1;
        sim_init(&s, c, 2);
        down(&s, TPS_VK_LCONTROL); down(&s, TPS_VK_LSHIFT);
        tap(&s, VK_RIGHT); tap(&s, VK_LEFT);
        up(&s, TPS_VK_LSHIFT); up(&s, TPS_VK_LCONTROL);
        CHECK_EQ_INT(count_down(&s, TPS_VK_TAB, 1, CTRL), 1);
        CHECK_EQ_INT(count_down(&s, TPS_VK_TAB, 1, CTRL | SHIFT), 1);
        expect_clean(&s, "ctrl-shift");
    }

    /* 16. Shortcut without Ctrl (Alt+Right): Ctrl is pressed for the browser */
    {
        TpsBinding c[1];
        memset(c, 0, sizeof c);
        c[0].hk.mods = TPS_MOD_ALT; c[0].hk.vk = VK_RIGHT;
        c[0].action = TPS_ACT_NEXT_TAB; c[0].needs_target = 1; c[0].repeat = 1; c[0].enabled = 1;
        sim_init(&s, c, 1);
        down(&s, TPS_VK_LMENU);
        tap(&s, VK_RIGHT); tap(&s, VK_RIGHT);
        up(&s, TPS_VK_LMENU);
        CHECK_EQ_INT(count_down(&s, TPS_VK_TAB, 1, CTRL), 2);
        expect_clean(&s, "alt-only");
    }

    /* 17. Win-based shortcut: the Start menu must not open on release */
    {
        TpsBinding c[1];
        memset(c, 0, sizeof c);
        c[0].hk.mods = TPS_MOD_WIN | TPS_MOD_ALT; c[0].hk.vk = VK_RIGHT;
        c[0].action = TPS_ACT_NEXT_TAB; c[0].needs_target = 1; c[0].repeat = 1; c[0].enabled = 1;
        sim_init(&s, c, 1);
        down(&s, TPS_VK_LWIN); down(&s, TPS_VK_LMENU);
        tap(&s, VK_RIGHT);
        up(&s, TPS_VK_LWIN); up(&s, TPS_VK_LMENU);
        CHECK_EQ_INT(count_down(&s, TPS_VK_TAB, 1, CTRL), 1);
        expect_clean(&s, "win-alt");
    }

    /* 18. A stale "mask on release" flag (release missed, e.g. after
     *     Ctrl+Alt+Del) is cleared by the next real press of that key */
    sim_init(&s, b, n);
    s.eng.mask_on_release[TPS_VK_LMENU] = 1;
    down(&s, TPS_VK_LMENU);
    up(&s, TPS_VK_LMENU);
    CHECK_EQ_INT(s.eng.mask_on_release[TPS_VK_LMENU], 0);
    CHECK_EQ_INT(count_down(&s, TPS_VK_LMENU, 0, 0), 1);
    CHECK(!any_down(&s));

    /* 19. Changing the active window between taps */
    sim_init(&s, b, n);
    down(&s, TPS_VK_LCONTROL); down(&s, TPS_VK_LMENU);
    tap(&s, VK_RIGHT);
    s.target = 0;
    tap(&s, VK_RIGHT);
    up(&s, TPS_VK_LMENU); up(&s, TPS_VK_LCONTROL);
    CHECK_EQ_INT(count_down(&s, TPS_VK_TAB, 0, 0), 1);
    CHECK_EQ_INT(count_down(&s, VK_RIGHT, 1, CTRL | TPS_MOD_ALT), 1);
    CHECK_EQ_INT(s.menu_taps, 0);
    CHECK_EQ_INT(s.invariant_broken, 0);
    CHECK(!any_down(&s));

    /* 20. Excel: Ctrl+End / Ctrl+Home -> Ctrl+PageDown / Ctrl+PageUp */
    {
        TpsBinding c[4];
        memset(c, 0, sizeof c);
        c[0].hk.mods = CTRL; c[0].hk.vk = VK_END; c[0].action = TPS_ACT_NEXT_SHEET;
        c[1].hk.mods = CTRL; c[1].hk.vk = VK_HOME; c[1].action = TPS_ACT_PREV_SHEET;
        c[0].needs_target = c[1].needs_target = TPS_TARGET_SHEETS;
        c[0].repeat = c[1].repeat = c[0].enabled = c[1].enabled = 1;
        sim_init(&s, c, 2);
        s.target = TPS_TARGET_SHEETS;
        down(&s, TPS_VK_LCONTROL);
        tap(&s, VK_END); tap(&s, VK_END); tap(&s, VK_HOME);
        up(&s, TPS_VK_LCONTROL);
        CHECK_EQ_INT(count_down(&s, TPS_VK_NEXT, 1, CTRL), 2);
        CHECK_EQ_INT(count_down(&s, TPS_VK_PRIOR, 1, CTRL), 1);
        CHECK_EQ_INT(count_down(&s, VK_END, 0, 0) + count_down(&s, VK_HOME, 0, 0), 0);
        expect_clean(&s, "sheets");

        /* plain Home, and Ctrl+Shift+End (select to the last cell), stay Excel's */
        sim_init(&s, c, 2);
        s.target = TPS_TARGET_SHEETS;
        tap(&s, VK_HOME);
        down(&s, TPS_VK_LCONTROL); down(&s, TPS_VK_LSHIFT);
        tap(&s, VK_END);
        up(&s, TPS_VK_LSHIFT); up(&s, TPS_VK_LCONTROL);
        CHECK_EQ_INT(count_down(&s, VK_HOME, 1, 0), 1);
        CHECK_EQ_INT(count_down(&s, VK_END, 1, CTRL | SHIFT), 1);
        CHECK_EQ_INT(count_down(&s, TPS_VK_NEXT, 0, 0) + count_down(&s, TPS_VK_PRIOR, 0, 0), 0);

        /* in the browser, Ctrl+End is still Ctrl+End */
        sim_init(&s, c, 2);
        s.target = TPS_TARGET_BROWSERS;
        down(&s, TPS_VK_LCONTROL); tap(&s, VK_END); up(&s, TPS_VK_LCONTROL);
        CHECK_EQ_INT(count_down(&s, VK_END, 1, CTRL), 1);
        CHECK_EQ_INT(count_down(&s, TPS_VK_NEXT, 0, 0), 0);

        /* the same shortcut for tabs and sheets: the active program decides */
        memset(c, 0, sizeof c);
        c[0].hk.mods = c[1].hk.mods = CTRL | TPS_MOD_ALT;
        c[0].hk.vk = c[1].hk.vk = VK_RIGHT;
        c[0].action = TPS_ACT_NEXT_TAB; c[0].needs_target = TPS_TARGET_BROWSERS;
        c[1].action = TPS_ACT_NEXT_SHEET; c[1].needs_target = TPS_TARGET_SHEETS;
        c[0].enabled = c[1].enabled = 1;
        sim_init(&s, c, 2);
        down(&s, TPS_VK_LCONTROL); down(&s, TPS_VK_LMENU);
        tap(&s, VK_RIGHT);
        s.target = TPS_TARGET_SHEETS;
        tap(&s, VK_RIGHT);
        up(&s, TPS_VK_LMENU); up(&s, TPS_VK_LCONTROL);
        CHECK_EQ_INT(count_down(&s, TPS_VK_TAB, 1, CTRL), 1);
        CHECK_EQ_INT(count_down(&s, TPS_VK_NEXT, 1, CTRL), 1);
        expect_clean(&s, "shared");
    }

    /* 21. Injected key sequences always fit */
    {
        TpsEngine e;
        TpsMods all;
        TpsResult r;
        memset(&all, 1, sizeof all);
        tps_engine_init(&e);
        memset(&r, 0, sizeof r);
        tps_build_tab_switch(&e, +1, &all, &r);
        CHECK(r.nkeys > 0 && r.nkeys < TPS_MAX_KEYS);
        memset(&r, 0, sizeof r);
        memset(&all, 0, sizeof all);
        tps_build_tab_switch(&e, -1, &all, &r);
        CHECK_EQ_INT(r.nkeys, 6); /* Shift, Ctrl down; Tab; Ctrl, Shift up */
    }
}


/* ------------------------------------------------------------------ */
/* Bluetooth battery                                                   */
/* ------------------------------------------------------------------ */

static TpsBtDevice bt(const char *name, int connected, int battery, int is_audio)
{
    TpsBtDevice d;
    memset(&d, 0, sizeof d);
    snprintf(d.name, sizeof d.name, "%s", name);
    d.connected = connected;
    d.battery = battery;
    d.is_audio = is_audio;
    return d;
}

static void test_battery(void)
{
    TpsBtDevice d[6];

    /* name filters */
    CHECK(tps_name_matches_any("", "CMF Neckband Pro"));
    CHECK(tps_name_matches_any(NULL, "CMF Neckband Pro"));
    CHECK(tps_name_matches_any("  ", "CMF Neckband Pro"));
    CHECK(tps_name_matches_any("cmf", "CMF Neckband Pro"));
    CHECK(tps_name_matches_any("neckband", "CMF Neckband Pro"));
    CHECK(tps_name_matches_any("Sony, CMF", "CMF Neckband Pro"));
    CHECK(tps_name_matches_any("Sony; nothing", "Nothing Ear (2)"));
    CHECK(!tps_name_matches_any("Sony", "CMF Neckband Pro"));
    CHECK(!tps_name_matches_any("CMF", ""));
    CHECK(!tps_name_matches_any("Neckband Pro Max", "CMF Neckband Pro"));

    /* nothing connected / nothing with a level */
    CHECK_EQ_INT(tps_pick_battery_device(d, 0, "", ""), -1);
    d[0] = bt("CMF Neckband Pro", 0, 80, 1);   /* paired, not connected: stale level */
    d[1] = bt("Phone", 1, -1, 0);              /* connected, no level */
    d[2] = bt("Speaker", -1, 50, 1);           /* connection unknown */
    CHECK_EQ_INT(tps_pick_battery_device(d, 3, "", ""), -1);

    /* the neckband connects */
    d[0].connected = 1;
    CHECK_EQ_INT(tps_pick_battery_device(d, 3, "", ""), 0);
    CHECK_EQ_INT(tps_pick_battery_device(d, 3, "cmf", ""), 0);
    CHECK_EQ_INT(tps_pick_battery_device(d, 3, "sony", ""), -1);

    /* a connected mouse with a level comes first in the list: headsets win */
    d[0] = bt("BT Mouse", 1, 60, 0);
    d[1] = bt("CMF Neckband Pro", 1, 35, 1);
    CHECK_EQ_INT(tps_pick_battery_device(d, 2, "", ""), 1);
    CHECK_EQ_INT(tps_pick_battery_device(d, 2, "mouse", ""), 0);
    /* only a connected mouse: automatic shows headsets only, so nothing */
    CHECK_EQ_INT(tps_pick_battery_device(d, 1, "", ""), -1);
    /* two headsets: the first one */
    d[2] = bt("Other Buds", 1, 90, 1);
    CHECK_EQ_INT(tps_pick_battery_device(d, 3, "", ""), 1);
    CHECK_EQ_INT(tps_pick_battery_device(d, 3, "buds", ""), 2);

    /* out-of-range levels are ignored */
    d[0] = bt("Weird", 1, 101, 1);
    d[1] = bt("CMF Neckband Pro", 1, 0, 1);
    CHECK_EQ_INT(tps_pick_battery_device(d, 2, "", ""), 1);

    /* include / exclude */
    {
        TpsBtDevice e[4];
        char out[256];
        e[0] = bt("MX Mouse", 1, 60, 0);
        e[1] = bt("Galaxy Watch", 1, 80, 0);
        e[2] = bt("CMF Neckband Pro", 1, 35, 1);
        e[3] = bt("Old Buds", 0, 90, 1);                 /* paired but not connected */
        CHECK_EQ_INT(tps_pick_battery_device(e, 4, "", ""), 2);              /* automatic: the headset */
        CHECK_EQ_INT(tps_pick_battery_device(e, 4, "", "cmf"), -1);          /* ...unless excluded */
        CHECK_EQ_INT(tps_pick_battery_device(e, 4, "watch", ""), 1);         /* include any kind of device */
        CHECK_EQ_INT(tps_pick_battery_device(e, 4, "CMF, Mouse", ""), 2);    /* first listed wins */
        CHECK_EQ_INT(tps_pick_battery_device(e, 4, "Mouse, CMF", ""), 0);
        CHECK_EQ_INT(tps_pick_battery_device(e, 4, "Old Buds", ""), -1);     /* not connected: nothing */
        CHECK_EQ_INT(tps_pick_battery_device(e, 4, "Old Buds, cmf", ""), 2); /* ...so the next one */
        CHECK_EQ_INT(tps_pick_battery_device(e, 4, "cmf", "cmf"), -1);       /* exclude beats include */
        CHECK_EQ_INT(tps_pick_battery_device(e, 4, "mouse, cmf", "MOUSE"), 2);
        CHECK_EQ_INT(tps_pick_battery_device(e, 4, " , ", " ; "), 2);        /* blank lists = empty */

        CHECK(tps_list_is_empty(""));
        CHECK(tps_list_is_empty(NULL));
        CHECK(tps_list_is_empty(" , ;"));
        CHECK(!tps_list_is_empty("x"));
        CHECK(!tps_list_hits("", "MX Mouse"));
        CHECK(tps_list_hits("watch, mouse", "MX Mouse"));
        CHECK(!tps_list_hits("watch", "MX Mouse"));

        tps_list_add("", "MX Mouse", out, sizeof out);
        CHECK_EQ_STR(out, "MX Mouse");
        tps_list_add("Galaxy Watch", "MX Mouse", out, sizeof out);
        CHECK_EQ_STR(out, "Galaxy Watch, MX Mouse");
        tps_list_add("galaxy watch;mx mouse", "MX Mouse", out, sizeof out); /* already there */
        CHECK_EQ_STR(out, "galaxy watch, mx mouse");
        tps_list_add("A", "Buds, Pro Edition", out, sizeof out); /* separators can't be stored */
        CHECK_EQ_STR(out, "A, Pro Edition");
        CHECK(tps_list_hits(out, "Buds, Pro Edition"));
        tps_list_add("A", "", out, sizeof out);
        CHECK_EQ_STR(out, "A");
        tps_list_add("Long", "Name That Does Not Fit", out, 12); /* no room: unchanged */
        CHECK_EQ_STR(out, "Long");

        tps_list_remove_hits("Galaxy Watch, mouse, CMF", "MX Mouse", out, sizeof out);
        CHECK_EQ_STR(out, "Galaxy Watch, CMF");
        CHECK(!tps_list_hits(out, "MX Mouse"));
        tps_list_remove_hits("mouse", "MX Mouse", out, sizeof out);
        CHECK_EQ_STR(out, "");
        tps_list_remove_hits("Galaxy Watch", "MX Mouse", out, sizeof out);
        CHECK_EQ_STR(out, "Galaxy Watch");
    }

    /* badge colours */
    CHECK_EQ_INT(tps_badge_style(100, 0), TPS_BADGE_NORMAL);
    CHECK_EQ_INT(tps_badge_style(21, 0), TPS_BADGE_NORMAL);
    CHECK_EQ_INT(tps_badge_style(20, 0), TPS_BADGE_LOW);
    CHECK_EQ_INT(tps_badge_style(0, 0), TPS_BADGE_LOW);
    CHECK_EQ_INT(tps_badge_style(5, 1), TPS_BADGE_PAUSED);
    CHECK_EQ_INT(tps_badge_style(90, 1), TPS_BADGE_PAUSED);
}


/* ------------------------------------------------------------------ */
/* Battery ring icon                                                   */
/* ------------------------------------------------------------------ */

static const unsigned char *ring_px(const unsigned char *bgra, int size, double gx, double gy)
{
    /* pixel containing the point (gx, gy) of the 24-unit design grid */
    int x = (int)(gx * size / 24.0), y = (int)(gy * size / 24.0);
    return bgra + ((size_t)y * size + x) * 4;
}

static int is_arc(const unsigned char *q) { return q[3] >= 140; }   /* coloured level */
static int is_track(const unsigned char *q) { return q[3] < 110; }  /* faint track only */

static void test_ring_icon(void)
{
    static const int sizes[] = { 16, 20, 24, 28, 32, 48, 64 };
    static const int levels[] = { 0, 5, 15, 35, 50, 90, 100 };
    static unsigned char px[64 * 64 * 4];
    size_t si, li;
    int theme, paused;

    CHECK_EQ_INT(tps_parse_battery_look(""), TPS_LOOK_RING);
    CHECK_EQ_INT(tps_parse_battery_look("Ring"), TPS_LOOK_RING);
    CHECK_EQ_INT(tps_parse_battery_look(" number"), TPS_LOOK_NUMBER);
    CHECK_EQ_INT(tps_parse_battery_look("bars"), -1);

    for (si = 0; si < sizeof sizes / sizeof sizes[0]; si++) {
        int sz = sizes[si], prev_arc = -1;
        for (li = 0; li < sizeof levels / sizeof levels[0]; li++) {
            int lv = levels[li];
            for (theme = 0; theme < 2; theme++) {
                for (paused = 0; paused < 2; paused++) {
                    const unsigned char *centre, *top, *right, *bottom, *left;
                    int i, arc = 0, ok = 1;
                    memset(px, 0x5A, sizeof px);
                    tps_draw_ring_icon(px, sz, lv, paused, theme);
                    centre = ring_px(px, sz, 12, 12);
                    top = ring_px(px, sz, 12, 2);
                    right = ring_px(px, sz, 22, 12);
                    bottom = ring_px(px, sz, 12, 22);
                    left = ring_px(px, sz, 2, 12);

                    ok &= px[3] == 0 && px[(sz * sz - 1) * 4 + 3] == 0;        /* corners transparent */
                    ok &= centre[3] == 255;                                    /* solid centre */
                    if (paused)
                        ok &= abs(centre[2] - centre[1]) < 25 && abs(centre[1] - centre[0]) < 35; /* grey */
                    else
                        ok &= centre[0] > centre[2] + 60 && centre[0] > centre[1] + 30;          /* blue */
                    /* the arc starts at the top and runs clockwise */
                    ok &= lv > 0 ? is_arc(top) : is_track(top);
                    ok &= lv >= 35 ? is_arc(right) : is_track(right);
                    ok &= lv >= 50 ? is_arc(bottom) : is_track(bottom); /* half full ends at the bottom */
                    ok &= lv >= 90 ? is_arc(left) : is_track(left);
                    /* colour of the level */
                    if (lv > 50)
                        ok &= top[1] > top[2] + 40;                 /* green */
                    else if (lv > 20)
                        ok &= top[2] > top[0] + 120 && top[1] > top[0] + 60; /* amber */
                    else if (lv > 0)
                        ok &= top[2] > top[1] + 60;                 /* red */
                    if (!ok)
                        printf("  ring icon %dpx %d%% theme %d paused %d looks wrong\n", sz, lv, theme, paused);
                    CHECK(ok);

                    if (theme == 0 && paused == 0) {
                        /* more battery, more coloured ring */
                        for (i = 0; i < sz * sz; i++) {
                            const unsigned char *q = &px[i * 4];
                            if (q[3] >= 140 && (q[1] > q[0] + 40 || q[2] > q[0] + 60))
                                arc++;
                        }
                        CHECK(arc >= prev_arc);
                        prev_arc = arc;
                    }
                }
            }
        }
    }
}

int main(void)
{
    test_parse();
    test_lists();
    test_power();
    test_engine();
    test_battery();
    test_ring_icon();
    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
