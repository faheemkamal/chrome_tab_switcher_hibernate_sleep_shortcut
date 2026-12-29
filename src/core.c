/*
 * core.c - platform-independent logic for Tab & Power Shortcuts.
 * See core.h. No Windows headers here: this file is unit-tested on Linux too.
 */
#include "core.h"

#include <string.h>
#include <stdio.h>

/* ------------------------------------------------------------------ */
/* Small string helpers                                                */
/* ------------------------------------------------------------------ */

static int lower_ascii(int c)
{
    return (c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c;
}

/* Case-insensitive comparison of two counted strings (ASCII). */
static int ieq_n(const char *a, size_t alen, const char *b, size_t blen)
{
    size_t i;
    if (alen != blen)
        return 0;
    for (i = 0; i < alen; i++)
        if (lower_ascii((unsigned char)a[i]) != lower_ascii((unsigned char)b[i]))
            return 0;
    return 1;
}

static int ieq(const char *a, const char *b)
{
    return ieq_n(a, strlen(a), b, strlen(b));
}

static void set_err(char *err, size_t errlen, const char *fmt, const char *arg)
{
    if (err && errlen) {
        snprintf(err, errlen, fmt, arg ? arg : "");
    }
}

/* ------------------------------------------------------------------ */
/* Key names                                                           */
/* ------------------------------------------------------------------ */

typedef struct {
    const char *name;
    unsigned vk;
} KeyName;

/* The first name listed for a key code is the one used for display. */
static const KeyName g_key_names[] = {
    {"Left", 0x25}, {"Right", 0x27}, {"Up", 0x26}, {"Down", 0x28},
    {"PageUp", 0x21}, {"PgUp", 0x21}, {"Prior", 0x21},
    {"PageDown", 0x22}, {"PgDn", 0x22}, {"Next", 0x22},
    {"Home", 0x24}, {"End", 0x23},
    {"Insert", 0x2D}, {"Ins", 0x2D},
    {"Delete", 0x2E}, {"Del", 0x2E},
    {"Space", 0x20}, {"Tab", 0x09},
    {"Enter", 0x0D}, {"Return", 0x0D},
    {"Esc", 0x1B}, {"Escape", 0x1B},
    {"Backspace", 0x08}, {"BS", 0x08},
    {"PrintScreen", 0x2C}, {"PrtSc", 0x2C},
    {"Pause", 0x13}, {"Break", 0x13},
    {"ScrollLock", 0x91}, {"CapsLock", 0x14}, {"NumLock", 0x90},
    {"AppsKey", 0x5D}, {"Apps", 0x5D}, {"Menu", 0x5D},
    {"NumpadMultiply", 0x6A}, {"NumpadMult", 0x6A},
    {"NumpadAdd", 0x6B}, {"NumpadPlus", 0x6B},
    {"NumpadSubtract", 0x6D}, {"NumpadSub", 0x6D}, {"NumpadMinus", 0x6D},
    {"NumpadDot", 0x6E}, {"NumpadDecimal", 0x6E},
    {"NumpadDivide", 0x6F}, {"NumpadDiv", 0x6F},
    {"Semicolon", 0xBA}, {";", 0xBA},
    {"Equals", 0xBB}, {"=", 0xBB}, {"Plus", 0xBB},
    {"Comma", 0xBC}, {",", 0xBC},
    {"Minus", 0xBD}, {"-", 0xBD},
    {"Period", 0xBE}, {".", 0xBE},
    {"Slash", 0xBF}, {"/", 0xBF},
    {"Backtick", 0xC0}, {"Grave", 0xC0}, {"`", 0xC0},
    {"LBracket", 0xDB}, {"[", 0xDB},
    {"Backslash", 0xDC}, {"\\", 0xDC},
    {"RBracket", 0xDD}, {"]", 0xDD},
    {"Quote", 0xDE}, {"'", 0xDE},
    {"VolumeMute", 0xAD}, {"VolumeDown", 0xAE}, {"VolumeUp", 0xAF},
    {"MediaNext", 0xB0}, {"MediaPrev", 0xB1}, {"MediaStop", 0xB2},
    {"MediaPlayPause", 0xB3},
    {"BrowserBack", 0xA6}, {"BrowserForward", 0xA7},
    {NULL, 0}
};

static unsigned modifier_from_name(const char *s)
{
    if (ieq(s, "ctrl") || ieq(s, "control") || ieq(s, "ctl"))
        return TPS_MOD_CTRL;
    if (ieq(s, "alt"))
        return TPS_MOD_ALT;
    if (ieq(s, "shift"))
        return TPS_MOD_SHIFT;
    if (ieq(s, "win") || ieq(s, "windows") || ieq(s, "lwin") || ieq(s, "rwin"))
        return TPS_MOD_WIN;
    return 0;
}

static int hex_value(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    c = lower_ascii(c);
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static unsigned key_from_name(const char *s)
{
    size_t len = strlen(s);
    const KeyName *k;

    if (len == 1) {
        int c = (unsigned char)s[0];
        if (c >= 'a' && c <= 'z')
            return (unsigned)(c - 'a' + 'A');
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
            return (unsigned)c;
    }

    /* F1..F24 */
    if ((s[0] == 'F' || s[0] == 'f') && len >= 2 && len <= 3) {
        int n = 0;
        size_t i;
        for (i = 1; i < len; i++) {
            if (s[i] < '0' || s[i] > '9') { n = -1; break; }
            n = n * 10 + (s[i] - '0');
        }
        if (n >= 1 && n <= 24)
            return 0x70u + (unsigned)(n - 1);
    }

    /* Numpad0..Numpad9 */
    if (len == 7 && ieq_n(s, 6, "numpad", 6) && s[6] >= '0' && s[6] <= '9')
        return 0x60u + (unsigned)(s[6] - '0');

    /* VKxx: a raw hexadecimal virtual-key code */
    if (len >= 3 && len <= 4 && lower_ascii((unsigned char)s[0]) == 'v' &&
        lower_ascii((unsigned char)s[1]) == 'k') {
        int hi = hex_value((unsigned char)s[2]);
        int lo = len == 4 ? hex_value((unsigned char)s[3]) : 0;
        if (hi >= 0 && lo >= 0) {
            unsigned v = len == 4 ? (unsigned)(hi * 16 + lo) : (unsigned)hi;
            if (v > 0 && v < 0xFF)
                return v;
        }
    }

    for (k = g_key_names; k->name; k++)
        if (ieq(s, k->name))
            return k->vk;
    return 0;
}

const char *tps_key_name(unsigned vk, char *buf, size_t len)
{
    const KeyName *k;
    if (!buf || !len)
        return buf;
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) {
        snprintf(buf, len, "%c", (char)vk);
        return buf;
    }
    if (vk >= 0x70 && vk <= 0x87) {
        snprintf(buf, len, "F%u", vk - 0x70 + 1);
        return buf;
    }
    if (vk >= 0x60 && vk <= 0x69) {
        snprintf(buf, len, "Numpad%u", vk - 0x60);
        return buf;
    }
    for (k = g_key_names; k->name; k++) {
        if (k->vk == vk) {
            snprintf(buf, len, "%s", k->name);
            return buf;
        }
    }
    snprintf(buf, len, "VK%02X", vk & 0xFFu);
    return buf;
}

int tps_is_modifier_vk(unsigned vk)
{
    switch (vk) {
    case TPS_VK_SHIFT: case TPS_VK_CONTROL: case TPS_VK_MENU:
    case TPS_VK_LWIN: case TPS_VK_RWIN:
    case TPS_VK_LSHIFT: case TPS_VK_RSHIFT:
    case TPS_VK_LCONTROL: case TPS_VK_RCONTROL:
    case TPS_VK_LMENU: case TPS_VK_RMENU:
        return 1;
    default:
        return 0;
    }
}

int tps_parse_hotkey(const char *text, TpsHotkey *out, char *err, size_t errlen)
{
    const char *p = text ? text : "";
    int have_key = 0;

    out->mods = 0;
    out->vk = 0;
    if (err && errlen)
        err[0] = '\0';

    while (*p == ' ' || *p == '\t')
        p++;
    if (*p == '\0')
        return 1; /* empty: shortcut turned off */

    for (;;) {
        const char *start = p, *end;
        char tok[64];
        size_t len;
        unsigned m, vk;

        while (*p && *p != '+')
            p++;
        end = p;
        while (start < end && (*start == ' ' || *start == '\t'))
            start++;
        while (end > start && (end[-1] == ' ' || end[-1] == '\t'))
            end--;
        len = (size_t)(end - start);
        if (len == 0) {
            set_err(err, errlen, "a part of the shortcut is empty (use \"Plus\" for the + key)%s", NULL);
            return 0;
        }
        if (len >= sizeof tok) {
            set_err(err, errlen, "a part of the shortcut is too long%s", NULL);
            return 0;
        }
        memcpy(tok, start, len);
        tok[len] = '\0';

        m = modifier_from_name(tok);
        if (m) {
            out->mods |= m;
        } else {
            if (have_key) {
                set_err(err, errlen, "only one key can follow the modifiers (found \"%s\" too)", tok);
                return 0;
            }
            vk = key_from_name(tok);
            if (!vk) {
                set_err(err, errlen, "unknown key \"%s\"", tok);
                return 0;
            }
            if (tps_is_modifier_vk(vk)) {
                set_err(err, errlen, "\"%s\" is a modifier, not a key", tok);
                return 0;
            }
            out->vk = vk;
            have_key = 1;
        }

        if (*p == '\0')
            break;
        p++; /* skip '+' */
    }

    if (!have_key) {
        out->mods = 0;
        set_err(err, errlen, "the shortcut has modifiers but no key%s", NULL);
        return 0;
    }
    return 1;
}

void tps_format_hotkey(const TpsHotkey *hk, char *buf, size_t len)
{
    char key[32];
    if (!buf || !len)
        return;
    if (!hk || !hk->vk) {
        snprintf(buf, len, "(off)");
        return;
    }
    snprintf(buf, len, "%s%s%s%s%s",
             (hk->mods & TPS_MOD_CTRL) ? "Ctrl+" : "",
             (hk->mods & TPS_MOD_ALT) ? "Alt+" : "",
             (hk->mods & TPS_MOD_SHIFT) ? "Shift+" : "",
             (hk->mods & TPS_MOD_WIN) ? "Win+" : "",
             tps_key_name(hk->vk, key, sizeof key));
}

/* ------------------------------------------------------------------ */
/* Keyboard engine                                                     */
/* ------------------------------------------------------------------ */

void tps_engine_init(TpsEngine *e)
{
    memset(e, 0, sizeof *e);
}

void tps_engine_reset_state(TpsEngine *e)
{
    memset(e->held, 0, sizeof e->held);
    memset(e->mask_on_release, 0, sizeof e->mask_on_release);
}

void tps_engine_set_bindings(TpsEngine *e, const TpsBinding *b, int n)
{
    if (n < 0)
        n = 0;
    if (n > TPS_MAX_BINDINGS)
        n = TPS_MAX_BINDINGS;
    if (n)
        memcpy(e->bind, b, (size_t)n * sizeof *b);
    e->nbind = n;
    memset(e->held, 0, sizeof e->held);
}

unsigned tps_mods_bits(const TpsMods *m)
{
    unsigned b = 0;
    if (m->lctrl || m->rctrl) b |= TPS_MOD_CTRL;
    if (m->lalt || m->ralt) b |= TPS_MOD_ALT;
    if (m->lshift || m->rshift) b |= TPS_MOD_SHIFT;
    if (m->lwin || m->rwin) b |= TPS_MOD_WIN;
    return b;
}

static void push_key(TpsResult *r, unsigned vk, int up)
{
    if (r->nkeys < TPS_MAX_KEYS) {
        r->keys[r->nkeys].vk = (unsigned short)vk;
        r->keys[r->nkeys].up = (unsigned char)(up ? 1 : 0);
        r->nkeys++;
    }
}

static void push_mask(TpsResult *r)
{
    push_key(r, TPS_VK_MASK, 0);
    push_key(r, TPS_VK_MASK, 1);
}

/* Types Ctrl+<vk> or Ctrl+Shift+<vk>, given which modifiers are held. */
static void build_ctrl_key(TpsEngine *e, unsigned vk, int want_shift, const TpsMods *m, TpsResult *out)
{
    int shift_down = m->lshift || m->rshift;
    int pressed_ctrl = 0, pressed_shift = 0, released_lshift = 0, released_rshift = 0;

    /* 1. Alt/Win would turn the keys into something else (Ctrl+Alt+Tab opens
     *    the Windows task switcher), so let go of them first. The mask key
     *    keeps the app from treating that release as an Alt "tap". */
    if (m->lalt || m->ralt || m->lwin || m->rwin)
        push_mask(out);
    if (m->lalt) push_key(out, TPS_VK_LMENU, 1);
    if (m->ralt) push_key(out, TPS_VK_RMENU, 1);
    if (m->lwin) push_key(out, TPS_VK_LWIN, 1);
    if (m->rwin) push_key(out, TPS_VK_RWIN, 1);

    /* 2. Shift: held only if the keys to type include it. */
    if (!want_shift && shift_down) {
        if (m->lshift) { push_key(out, TPS_VK_LSHIFT, 1); released_lshift = 1; }
        if (m->rshift) { push_key(out, TPS_VK_RSHIFT, 1); released_rshift = 1; }
    } else if (want_shift && !shift_down) {
        push_key(out, TPS_VK_LSHIFT, 0);
        pressed_shift = 1;
    }

    /* 3. Ctrl must be down. */
    if (!m->lctrl && !m->rctrl) {
        push_key(out, TPS_VK_LCONTROL, 0);
        pressed_ctrl = 1;
    }

    /* 4. The key itself */
    push_key(out, vk, 0);
    push_key(out, vk, 1);

    /* 5. Put Ctrl and Shift back the way the user is holding them. */
    if (pressed_ctrl) push_key(out, TPS_VK_LCONTROL, 1);
    if (pressed_shift) push_key(out, TPS_VK_LSHIFT, 1);
    if (released_lshift) push_key(out, TPS_VK_LSHIFT, 0);
    if (released_rshift) push_key(out, TPS_VK_RSHIFT, 0);

    /* 6. The user is still physically holding Alt/Win: press them again so
     *    Windows' idea of the keyboard matches reality (holding Ctrl+Alt and
     *    tapping the arrow again keeps working), and remember to mask their
     *    real release later. */
    if (m->lalt) { push_key(out, TPS_VK_LMENU, 0); e->mask_on_release[TPS_VK_LMENU] = 1; }
    if (m->ralt) { push_key(out, TPS_VK_RMENU, 0); e->mask_on_release[TPS_VK_RMENU] = 1; }
    if (m->lwin) { push_key(out, TPS_VK_LWIN, 0); e->mask_on_release[TPS_VK_LWIN] = 1; }
    if (m->rwin) { push_key(out, TPS_VK_RWIN, 0); e->mask_on_release[TPS_VK_RWIN] = 1; }
}

void tps_build_tab_switch(TpsEngine *e, int dir, const TpsMods *m, TpsResult *out)
{
    build_ctrl_key(e, TPS_VK_TAB, dir < 0, m, out);
}

void tps_build_sheet_switch(TpsEngine *e, int dir, const TpsMods *m, TpsResult *out)
{
    build_ctrl_key(e, dir > 0 ? TPS_VK_NEXT : TPS_VK_PRIOR, 0, m, out);
}

static void run_binding(TpsEngine *e, const TpsBinding *b, const TpsMods *m, TpsResult *out)
{
    switch (b->action) {
    case TPS_ACT_NEXT_TAB:
        tps_build_tab_switch(e, +1, m, out);
        break;
    case TPS_ACT_PREV_TAB:
        tps_build_tab_switch(e, -1, m, out);
        break;
    case TPS_ACT_NEXT_SHEET:
        tps_build_sheet_switch(e, +1, m, out);
        break;
    case TPS_ACT_PREV_SHEET:
        tps_build_sheet_switch(e, -1, m, out);
        break;
    default:
        out->action = b->action;
        /* The app never sees this key, so mask Alt/Win to avoid a menu "tap". */
        if (m->lalt || m->ralt || m->lwin || m->rwin)
            push_mask(out);
        break;
    }
}

void tps_engine_key(TpsEngine *e, unsigned vk, int is_up, const TpsMods *m,
                    TpsTargetFn target, void *ctx, TpsResult *out)
{
    unsigned bits;
    int i;

    out->swallow = 0;
    out->action = TPS_ACT_NONE;
    out->nkeys = 0;
    vk &= 0xFFu;

    if (tps_is_modifier_vk(vk)) {
        if (e->mask_on_release[vk]) {
            e->mask_on_release[vk] = 0;
            if (is_up) {
                /* We pressed this Alt/Win again ourselves; releasing it now
                 * would look like a lone tap. Mask it, then release it. */
                push_mask(out);
                push_key(out, vk, 1);
                out->swallow = 1;
            }
            /* A key-down means the user pressed it afresh: nothing to do. */
        }
        return;
    }

    if (is_up) {
        if (e->held[vk]) {
            e->held[vk] = 0;
            out->swallow = 1;
        }
        return;
    }

    bits = tps_mods_bits(m);

    if (e->held[vk]) {
        /* Auto-repeat of a key whose key-down we already handled. */
        int bi = e->held[vk] - 1;
        out->swallow = 1;
        if (!e->paused && bi < e->nbind) {
            const TpsBinding *b = &e->bind[bi];
            if (b->repeat && b->hk.mods == bits)
                run_binding(e, b, m, out);
        }
        return;
    }

    if (e->paused)
        return;

    for (i = 0; i < e->nbind; i++) {
        const TpsBinding *b = &e->bind[i];
        if (!b->enabled || b->hk.vk != vk || b->hk.mods != bits)
            continue;
        if (b->needs_target && target && !target(b->needs_target, ctx))
            continue; /* another program is active; a later binding may still match */
        e->held[vk] = (unsigned char)(i + 1);
        out->swallow = 1;
        run_binding(e, b, m, out);
        return;
    }
}

/* ------------------------------------------------------------------ */
/* Program list matching                                               */
/* ------------------------------------------------------------------ */

static const char *base_name(const char *path)
{
    const char *base = path, *q;
    for (q = path; *q; q++)
        if (*q == '\\' || *q == '/')
            base = q + 1;
    return base;
}

/* Calls fn for each item in the list; stops early when fn returns non-zero. */
static int for_each_item(const char *list, int (*fn)(const char *s, size_t len, void *ctx), void *ctx)
{
    const char *p = list;
    if (!p)
        return 0;
    while (*p) {
        const char *s, *e;
        while (*p == ',' || *p == ';' || *p == ' ' || *p == '\t')
            p++;
        s = p;
        while (*p && *p != ',' && *p != ';')
            p++;
        e = p;
        while (e > s && (e[-1] == ' ' || e[-1] == '\t'))
            e--;
        if (e > s && fn(s, (size_t)(e - s), ctx))
            return 1;
    }
    return 0;
}

static int item_is_star(const char *s, size_t len, void *ctx)
{
    (void)ctx;
    return len == 1 && s[0] == '*';
}

static int item_matches(const char *s, size_t len, void *ctx)
{
    const char *base = (const char *)ctx;
    size_t blen = strlen(base);
    if (len == 1 && s[0] == '*')
        return 1;
    if (ieq_n(s, len, base, blen))
        return 1;
    /* "chrome" matches "chrome.exe" */
    if (!memchr(s, '.', len) && blen == len + 4 &&
        ieq_n(s, len, base, len) && ieq_n(base + len, 4, ".exe", 4))
        return 1;
    return 0;
}

int tps_list_matches_all(const char *list)
{
    return for_each_item(list, item_is_star, NULL);
}

int tps_name_in_list(const char *list, const char *exe_path)
{
    if (!exe_path)
        exe_path = "";
    return for_each_item(list, item_matches, (void *)base_name(exe_path));
}

/* ------------------------------------------------------------------ */
/* Power decisions                                                     */
/* ------------------------------------------------------------------ */

int tps_choose_sleep(const TpsPowerCaps *c, int method)
{
    switch (method) {
    case TPS_SLEEP_STANDBY:
        return TPS_SLEEPVIA_STANDBY;
    case TPS_SLEEP_SUSPEND:
        return TPS_SLEEPVIA_SUSPEND;
    case TPS_SLEEP_DISPLAYOFF:
        return TPS_SLEEPVIA_DISPLAYOFF;
    default:
        /* On Modern Standby PCs there is no S1-S3: asking Windows for
         * classic sleep makes it hibernate instead. Use the same path as
         * Start > Power > Sleep. */
        if (c->aoac)
            return TPS_SLEEPVIA_STANDBY;
        if (c->s3 || c->s2 || c->s1)
            return TPS_SLEEPVIA_SUSPEND;
        return TPS_SLEEPVIA_NONE;
    }
}

int tps_check_hibernate(const TpsPowerCaps *c)
{
    if (!c->hiberfile_present)
        return TPS_HIB_DISABLED;
    if (c->hiberfile_type == TPS_HIBERFILE_REDUCED)
        return TPS_HIB_REDUCED;
    if (!c->s4)
        return TPS_HIB_UNSUPPORTED;
    return TPS_HIB_OK;
}

int tps_parse_sleep_method(const char *text)
{
    char buf[32];
    size_t n = 0;
    const char *p = text ? text : "";
    /* keep letters only: "Display Off" == "displayoff" */
    for (; *p && n + 1 < sizeof buf; p++) {
        int c = lower_ascii((unsigned char)*p);
        if (c >= 'a' && c <= 'z')
            buf[n++] = (char)c;
        else if (c >= '0' && c <= '9')
            buf[n++] = (char)c;
    }
    buf[n] = '\0';
    if (n == 0 || !strcmp(buf, "auto") || !strcmp(buf, "automatic") || !strcmp(buf, "default"))
        return TPS_SLEEP_AUTO;
    if (!strcmp(buf, "standby") || !strcmp(buf, "modern") || !strcmp(buf, "modernstandby") ||
        !strcmp(buf, "s0") || !strcmp(buf, "connectedstandby"))
        return TPS_SLEEP_STANDBY;
    if (!strcmp(buf, "suspend") || !strcmp(buf, "classic") || !strcmp(buf, "s3") ||
        !strcmp(buf, "setsuspendstate"))
        return TPS_SLEEP_SUSPEND;
    if (!strcmp(buf, "displayoff") || !strcmp(buf, "screenoff") || !strcmp(buf, "monitoroff"))
        return TPS_SLEEP_DISPLAYOFF;
    return -1;
}

/* ------------------------------------------------------------------ */
/* Bluetooth battery                                                   */
/* ------------------------------------------------------------------ */

static int icontains(const char *hay, size_t hlen, const char *needle, size_t nlen)
{
    size_t i;
    if (nlen == 0)
        return 1;
    for (i = 0; i + nlen <= hlen; i++)
        if (ieq_n(hay + i, nlen, needle, nlen))
            return 1;
    return 0;
}

typedef struct {
    const char *name;
    int any_item;
} MatchCtx;

static int item_in_name(const char *s, size_t len, void *ctx)
{
    MatchCtx *m = (MatchCtx *)ctx;
    m->any_item = 1;
    return icontains(m->name, strlen(m->name), s, len);
}

int tps_name_matches_any(const char *list, const char *name)
{
    MatchCtx m;
    m.name = name ? name : "";
    m.any_item = 0;
    if (for_each_item(list, item_in_name, &m))
        return 1;
    return !m.any_item; /* empty list: everything matches */
}

static int item_exists(const char *s, size_t len, void *ctx)
{
    (void)s;
    (void)len;
    *(int *)ctx = 1;
    return 1;
}

int tps_list_is_empty(const char *list)
{
    int any = 0;
    for_each_item(list, item_exists, &any);
    return !any;
}

int tps_list_hits(const char *list, const char *name)
{
    return !tps_list_is_empty(list) && tps_name_matches_any(list, name);
}

typedef struct {
    char *out;
    size_t outlen, used;
    int overflow;
    const char *name;   /* add: the name being added; remove: the name to stop matching */
    size_t name_len;
    int found;
} JoinCtx;

static void join_append(JoinCtx *j, const char *s, size_t len)
{
    size_t need = (j->used ? 2 : 0) + len;
    if (j->used + need + 1 > j->outlen) {
        j->overflow = 1;
        return;
    }
    if (j->used) {
        memcpy(j->out + j->used, ", ", 2);
        j->used += 2;
    }
    memcpy(j->out + j->used, s, len);
    j->used += len;
    j->out[j->used] = '\0';
}

static int keep_and_find(const char *s, size_t len, void *ctx)
{
    JoinCtx *j = (JoinCtx *)ctx;
    if (ieq_n(s, len, j->name, j->name_len))
        j->found = 1;
    join_append(j, s, len);
    return 0;
}

static int keep_unless_hit(const char *s, size_t len, void *ctx)
{
    JoinCtx *j = (JoinCtx *)ctx;
    if (!icontains(j->name, j->name_len, s, len))
        join_append(j, s, len);
    return 0;
}

static void copy_list(const char *list, char *out, size_t outlen)
{
    if (outlen)
        snprintf(out, outlen, "%s", list ? list : "");
}

void tps_list_add(const char *list, const char *name, char *out, size_t outlen)
{
    JoinCtx j;
    const char *p = name ? name : "", *best = p;
    size_t best_len = 0;

    if (!outlen)
        return;
    /* the longest part of the name between separators, trimmed */
    while (*p) {
        const char *s, *e;
        while (*p == ',' || *p == ';' || *p == ' ' || *p == '\t')
            p++;
        s = p;
        while (*p && *p != ',' && *p != ';')
            p++;
        e = p;
        while (e > s && (e[-1] == ' ' || e[-1] == '\t'))
            e--;
        if ((size_t)(e - s) > best_len) {
            best = s;
            best_len = (size_t)(e - s);
        }
    }
    out[0] = '\0';
    memset(&j, 0, sizeof j);
    j.out = out;
    j.outlen = outlen;
    j.name = best;
    j.name_len = best_len;
    for_each_item(list, keep_and_find, &j);
    if (best_len && !j.found)
        join_append(&j, best, best_len);
    if (j.overflow)
        copy_list(list, out, outlen);
}

void tps_list_remove_hits(const char *list, const char *name, char *out, size_t outlen)
{
    JoinCtx j;
    if (!outlen)
        return;
    out[0] = '\0';
    memset(&j, 0, sizeof j);
    j.out = out;
    j.outlen = outlen;
    j.name = name ? name : "";
    j.name_len = strlen(j.name);
    for_each_item(list, keep_unless_hit, &j);
    if (j.overflow)
        copy_list(list, out, outlen);
}

static int usable_device(const TpsBtDevice *d, const char *exclude)
{
    /* disconnected devices keep a stale level, so they never count */
    return d->connected == 1 && d->battery >= 0 && d->battery <= 100 && !tps_list_hits(exclude, d->name);
}

typedef struct {
    const TpsBtDevice *devs;
    int n;
    const char *exclude;
    int result;
} PickCtx;

static int pick_for_item(const char *s, size_t len, void *ctx)
{
    PickCtx *p = (PickCtx *)ctx;
    int i;
    for (i = 0; i < p->n; i++) {
        if (usable_device(&p->devs[i], p->exclude) && icontains(p->devs[i].name, strlen(p->devs[i].name), s, len)) {
            p->result = i;
            return 1;
        }
    }
    return 0;
}

int tps_pick_battery_device(const TpsBtDevice *d, int n, const char *include, const char *exclude)
{
    int i;
    if (!tps_list_is_empty(include)) {
        PickCtx p;
        p.devs = d;
        p.n = n;
        p.exclude = exclude;
        p.result = -1;
        for_each_item(include, pick_for_item, &p); /* the first listed item wins */
        return p.result;
    }
    for (i = 0; i < n; i++)
        if (usable_device(&d[i], exclude) && d[i].is_audio)
            return i; /* automatic: headphones and headsets only */
    return -1;
}

int tps_badge_style(int percent, int paused)
{
    if (paused)
        return TPS_BADGE_PAUSED;
    if (percent <= TPS_BATTERY_LOW)
        return TPS_BADGE_LOW;
    return TPS_BADGE_NORMAL;
}

int tps_parse_battery_look(const char *text)
{
    const char *p = text ? text : "";
    while (*p == ' ' || *p == '\t')
        p++;
    if (!*p || ieq(p, "ring") || ieq(p, "circle"))
        return TPS_LOOK_RING;
    if (ieq(p, "number") || ieq(p, "percent") || ieq(p, "percentage") || ieq(p, "digits"))
        return TPS_LOOK_NUMBER;
    return -1;
}
