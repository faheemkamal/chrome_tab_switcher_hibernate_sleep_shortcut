/*
 * batteryicon.c - makes the tray icon that shows a headset's battery.
 *
 * Two looks ([Battery] Style= in the settings):
 *  - ring (default): the app's icon inside a ring that empties as the
 *    battery drains, drawn by icons.c (plain C, tested on any OS);
 *  - number: the percentage in white on a rounded square (blue; red when
 *    low; grey while paused). The digits are drawn by Windows' own font
 *    renderer (Segoe UI, greyscale smoothing) so they stay crisp at 16-32
 *    pixels, sized by measuring the actual ink.
 */
#include "app.h"
#include "icons.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

typedef struct {
    BYTE top[3], bottom[3]; /* RGB */
} Gradient;

static const Gradient GRADIENTS[] = {
    { { 59, 130, 246 }, { 29, 78, 216 } },   /* TPS_BADGE_NORMAL: blue, like the app icon */
    { { 239, 68, 68 }, { 185, 28, 28 } },    /* TPS_BADGE_LOW: red */
    { { 107, 114, 128 }, { 75, 85, 99 } },   /* TPS_BADGE_PAUSED: grey */
};

/* Coverage (0-255) of pixel (x, y) by a rounded square of side `size`
 * with corner radius r (signed-distance antialiasing). */
static int badge_coverage(int x, int y, int size, double r)
{
    double half = size / 2.0;
    double px = x + 0.5 - half, py = y + 0.5 - half;
    double qx = fabs(px) - (half - r), qy = fabs(py) - (half - r);
    double ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
    double in = qx > qy ? qx : qy;
    double d = sqrt(ox * ox + oy * oy) + (in < 0 ? in : 0) - r;
    double c = 0.5 - d;
    if (c <= 0)
        return 0;
    if (c >= 1)
        return 255;
    return (int)(c * 255 + 0.5);
}

/* Draws text white-on-black into a w x h buffer (8-bit coverage) and
 * returns the bounding box of the ink. */
static BOOL draw_text(const WCHAR *text, int font_px, BYTE *cov, int w, int h, RECT *ink)
{
    BITMAPINFO bi;
    void *bits = NULL;
    HDC dc = CreateCompatibleDC(NULL);
    HBITMAP bmp, old_bmp;
    HFONT font, old_font;
    const BYTE *px;
    int x, y;
    BOOL any = FALSE;

    if (!dc)
        return FALSE;
    ZeroMemory(&bi, sizeof bi);
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h; /* top-down */
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!bmp || !bits) {
        if (bmp)
            DeleteObject(bmp);
        DeleteDC(dc);
        return FALSE;
    }
    old_bmp = (HBITMAP)SelectObject(dc, bmp);
    memset(bits, 0, (size_t)w * h * 4);

    font = CreateFontW(-font_px, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                       VARIABLE_PITCH | FF_SWISS, L"Segoe UI");
    old_font = (HFONT)SelectObject(dc, font);
    SetTextColor(dc, RGB(255, 255, 255));
    SetBkMode(dc, TRANSPARENT);
    SetTextAlign(dc, TA_LEFT | TA_TOP | TA_NOUPDATECP);
    TextOutW(dc, w / 8, h / 8, text, (int)wcslen(text));
    GdiFlush();

    ink->left = w;
    ink->top = h;
    ink->right = 0;
    ink->bottom = 0;
    px = (const BYTE *)bits;
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++, px += 4) {
            BYTE v = px[0] > px[1] ? px[0] : px[1];
            if (px[2] > v)
                v = px[2];
            cov[y * w + x] = v;
            if (v > 24) { /* ignore faint smoothing when measuring */
                any = TRUE;
                if (x < ink->left) ink->left = x;
                if (y < ink->top) ink->top = y;
                if (x + 1 > ink->right) ink->right = x + 1;
                if (y + 1 > ink->bottom) ink->bottom = y + 1;
            }
        }
    }

    SelectObject(dc, old_font);
    DeleteObject(font);
    SelectObject(dc, old_bmp);
    DeleteObject(bmp);
    DeleteDC(dc);
    return any;
}

/* Puts the largest rendering of text that fits into out (size x size). */
static void layout_text(const WCHAR *text, int size, BYTE *out)
{
    int margin = size >= 24 ? 2 : 1;
    int max_w = size - 2 * margin;
    int max_h = (int)(size * 0.68 + 0.5);
    int w = size * 3, h = size * 2;
    BYTE *cov = (BYTE *)malloc((size_t)w * h);
    int font_px;

    memset(out, 0, (size_t)size * size);
    if (!cov)
        return;
    for (font_px = size + size / 4; font_px >= 5; font_px--) {
        RECT ink;
        int iw, ih, ox, oy, x, y;
        if (!draw_text(text, font_px, cov, w, h, &ink))
            continue;
        iw = ink.right - ink.left;
        ih = ink.bottom - ink.top;
        if (iw > max_w || ih > max_h)
            continue;
        /* copy the ink box centred, plus one pixel of smoothing around it */
        ox = (size - iw) / 2 - ink.left;
        oy = (size - ih + 1) / 2 - ink.top;
        for (y = ink.top - 1; y <= ink.bottom; y++) {
            for (x = ink.left - 1; x <= ink.right; x++) {
                int dx = x + ox, dy = y + oy;
                if (x < 0 || y < 0 || x >= w || y >= h || dx < 0 || dy < 0 || dx >= size || dy >= size)
                    continue;
                out[dy * size + dx] = cov[y * w + x];
            }
        }
        break;
    }
    free(cov);
}

/* The "number" look: the percentage in white on a rounded square. */
static void draw_number_badge(BYTE *bgra, int percent, int style, int size)
{
    WCHAR text[8];
    BYTE *cov;
    const Gradient *g;
    int x, y;
    double r = size * 0.22;

    if (style < 0 || style > TPS_BADGE_PAUSED) style = TPS_BADGE_NORMAL;
    g = &GRADIENTS[style];
    swprintf(text, 8, L"%d", percent);
    memset(bgra, 0, (size_t)size * size * 4);
    cov = (BYTE *)malloc((size_t)size * size);
    if (!cov)
        return;
    layout_text(text, size, cov);
    for (y = 0; y < size; y++) {
        double t = size > 1 ? (double)y / (size - 1) : 0;
        BYTE *row = bgra + (size_t)y * size * 4;
        for (x = 0; x < size; x++) {
            int text_a = cov[y * size + x];
            int c;
            for (c = 0; c < 3; c++) {
                int bg = (int)(g->top[c] + (g->bottom[c] - g->top[c]) * t + 0.5);
                int v = (bg * (255 - text_a) + 255 * text_a + 127) / 255;
                row[x * 4 + (2 - c)] = (BYTE)v; /* BGRA */
            }
            row[x * 4 + 3] = (BYTE)badge_coverage(x, y, size, r); /* straight alpha */
        }
    }
    free(cov);
}

/* Turns BGRA pixels (straight alpha) into an icon. */
static HICON icon_from_bgra(const BYTE *bgra, int size)
{
    BITMAPINFO bi;
    void *bits = NULL;
    HBITMAP color, mask;
    BYTE *mask_bits;
    ICONINFO ii;
    HICON icon = NULL;
    int x, y, stride;

    ZeroMemory(&bi, sizeof bi);
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = size;
    bi.bmiHeader.biHeight = -size;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    color = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    stride = ((size + 15) / 16) * 2; /* monochrome rows are WORD-aligned */
    mask_bits = (BYTE *)calloc((size_t)stride * size, 1);
    if (!color || !bits || !mask_bits) {
        if (color)
            DeleteObject(color);
        free(mask_bits);
        return NULL;
    }
    memcpy(bits, bgra, (size_t)size * size * 4);
    for (y = 0; y < size; y++)
        for (x = 0; x < size; x++)
            if (bgra[((size_t)y * size + x) * 4 + 3] == 0)
                mask_bits[y * stride + x / 8] |= (BYTE)(0x80 >> (x % 8)); /* transparent */

    mask = CreateBitmap(size, size, 1, 1, mask_bits);
    ZeroMemory(&ii, sizeof ii);
    ii.fIcon = TRUE;
    ii.hbmColor = color;
    ii.hbmMask = mask;
    if (mask)
        icon = CreateIconIndirect(&ii);
    DeleteObject(color);
    if (mask)
        DeleteObject(mask);
    free(mask_bits);
    return icon;
}

HICON battery_icon_create(int percent, int paused, int size, int look, int light_taskbar)
{
    BYTE *px;
    HICON icon;

    if (size < 12) size = 12;
    if (size > 256) size = 256;
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    px = (BYTE *)malloc((size_t)size * size * 4);
    if (!px)
        return NULL;
    if (look == TPS_LOOK_NUMBER)
        draw_number_badge(px, percent, tps_badge_style(percent, paused), size);
    else
        tps_draw_ring_icon(px, size, percent, paused, light_taskbar);
    icon = icon_from_bgra(px, size);
    free(px);
    return icon;
}

BOOL battery_icon_read(HICON icon, int size, BYTE *bgra)
{
    ICONINFO ii;
    BITMAPINFO bi;
    HDC dc;
    BOOL ok;

    if (!icon || !GetIconInfo(icon, &ii))
        return FALSE;
    ZeroMemory(&bi, sizeof bi);
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = size;
    bi.bmiHeader.biHeight = -size;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    dc = GetDC(NULL);
    ok = ii.hbmColor && GetDIBits(dc, ii.hbmColor, 0, (UINT)size, bgra, &bi, DIB_RGB_COLORS) == size;
    ReleaseDC(NULL, dc);
    if (ii.hbmColor)
        DeleteObject(ii.hbmColor);
    if (ii.hbmMask)
        DeleteObject(ii.hbmMask);
    return ok;
}
