/*
 * icons.c - draws the battery ring tray icon (see icons.h).
 *
 * Every shape is described by its distance from the pixel's centre (a
 * "signed distance"): negative inside, positive outside. A pixel's coverage
 * is 0.5 minus that distance, clamped to 0..1, which gives smooth edges at
 * any size from 16 px (100% display scaling) to 32 px (200%) and beyond.
 * The design is laid out on a 24 x 24 grid and scaled.
 */
#include "icons.h"
#include "core.h"

#include <math.h>
#include <string.h>

#define PI 3.14159265358979323846

typedef struct {
    float r, g, b, a; /* straight colour, 0..1 */
} Px;

static float clamp01(float v)
{
    return v < 0 ? 0 : v > 1 ? 1 : v;
}

/* "Over" compositing of a straight-alpha colour onto a pixel. */
static void blend(Px *d, float r, float g, float b, float a)
{
    float out_a;
    if (a <= 0)
        return;
    out_a = a + d->a * (1 - a);
    d->r = (r * a + d->r * d->a * (1 - a)) / out_a;
    d->g = (g * a + d->g * d->a * (1 - a)) / out_a;
    d->b = (b * a + d->b * d->a * (1 - a)) / out_a;
    d->a = out_a;
}

static float seg_dist(float px, float py, float ax, float ay, float bx, float by)
{
    float vx = bx - ax, vy = by - ay, wx = px - ax, wy = py - ay;
    float t = (wx * vx + wy * vy) / (vx * vx + vy * vy);
    float dx, dy;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    dx = wx - vx * t;
    dy = wy - vy * t;
    return sqrtf(dx * dx + dy * dy);
}

/* Distance to an arc of radius R that starts at the top and sweeps
 * clockwise through `sweep` radians, with round ends (minus nothing:
 * the caller subtracts the half width). */
static float arc_dist(float dx, float dy, float R, float sweep)
{
    float ang, ex, ey, d0, d1, len = sqrtf(dx * dx + dy * dy);
    if (sweep >= 2 * PI - 1e-4f)
        return fabsf(len - R);
    ang = atan2f(dx, -dy); /* 0 at the top, growing clockwise (y points down) */
    if (ang < 0)
        ang += (float)(2 * PI);
    if (ang <= sweep)
        return fabsf(len - R);
    /* outside the arc: distance to the nearer end */
    d0 = sqrtf(dx * dx + (dy + R) * (dy + R)); /* start: straight up */
    ex = R * sinf(sweep);
    ey = -R * cosf(sweep);
    d1 = sqrtf((dx - ex) * (dx - ex) + (dy - ey) * (dy - ey));
    return d0 < d1 ? d0 : d1;
}

void tps_draw_ring_icon(unsigned char *bgra, int size, int percent, int paused, int light_taskbar)
{
    /* Colours */
    static const float level_dark[3][3] = {
        { 74 / 255.f, 222 / 255.f, 128 / 255.f },  /* above 50%: green */
        { 251 / 255.f, 191 / 255.f, 36 / 255.f },  /* 21-50%: amber */
        { 248 / 255.f, 113 / 255.f, 113 / 255.f }, /* 20% or less: red */
    };
    static const float level_light[3][3] = {
        { 22 / 255.f, 163 / 255.f, 74 / 255.f },
        { 217 / 255.f, 119 / 255.f, 6 / 255.f },
        { 220 / 255.f, 38 / 255.f, 38 / 255.f },
    };
    const float blue_top[3] = { 59 / 255.f, 130 / 255.f, 246 / 255.f };
    const float blue_bottom[3] = { 29 / 255.f, 78 / 255.f, 216 / 255.f };
    const float grey_top[3] = { 107 / 255.f, 114 / 255.f, 128 / 255.f };
    const float grey_bottom[3] = { 75 / 255.f, 85 / 255.f, 99 / 255.f };
    const float *top = paused ? grey_top : blue_top;
    const float *bottom = paused ? grey_bottom : blue_bottom;
    const float track = light_taskbar ? 0.0f : 1.0f; /* black or white */
    const float track_a = light_taskbar ? 0.20f : 0.32f;
    int band = percent > 50 ? 0 : percent > TPS_BATTERY_LOW ? 1 : 2;
    const float *lc = light_taskbar ? level_light[band] : level_dark[band];

    /* Geometry on the 24-unit grid */
    const float s = size / 24.0f;
    const float c = 12.0f * s;
    const float R = 10.0f * s;            /* ring centre line */
    float hw = 1.25f * s;                 /* ring half width */
    const float inner = 7.5f * s;         /* blue circle */
    float chev_hw = 0.95f * s;            /* chevron half width */
    const float sweep = (float)(2 * PI) * (percent < 0 ? 0 : percent > 100 ? 1 : percent / 100.0f);
    static const float chev[2][3][2] = {
        { { 10.5f, 8.9f }, { 7.9f, 12.0f }, { 10.5f, 15.1f } },
        { { 13.5f, 8.9f }, { 16.1f, 12.0f }, { 13.5f, 15.1f } },
    };
    int x, y, k;

    /* Keep strokes at least ~0.8 px wide at the smallest sizes */
    if (hw < 0.8f) hw = 0.8f;
    if (chev_hw < 0.62f) chev_hw = 0.62f;

    for (y = 0; y < size; y++) {
        for (x = 0; x < size; x++) {
            Px p = { 0, 0, 0, 0 };
            float px = x + 0.5f, py = y + 0.5f, dx = px - c, dy = py - c;
            float len = sqrtf(dx * dx + dy * dy);
            float cov;
            unsigned char *o = bgra + ((size_t)y * size + x) * 4;

            /* 1. track */
            cov = clamp01(0.5f - (fabsf(len - R) - hw));
            blend(&p, track, track, track, cov * track_a);

            /* 2. battery level */
            if (percent > 0) {
                cov = clamp01(0.5f - (arc_dist(dx, dy, R, sweep) - hw));
                blend(&p, lc[0], lc[1], lc[2], cov);
            }

            /* 3. the app's circle, lighter at the top */
            cov = clamp01(0.5f - (len - inner));
            if (cov > 0) {
                float t = clamp01((py - (c - inner)) / (2 * inner));
                blend(&p, top[0] + (bottom[0] - top[0]) * t, top[1] + (bottom[1] - top[1]) * t,
                      top[2] + (bottom[2] - top[2]) * t, cov);
            }

            /* 4. white chevrons */
            {
                float d = 1e9f;
                for (k = 0; k < 2; k++) {
                    float d1 = seg_dist(px, py, chev[k][0][0] * s, chev[k][0][1] * s, chev[k][1][0] * s,
                                        chev[k][1][1] * s);
                    float d2 = seg_dist(px, py, chev[k][1][0] * s, chev[k][1][1] * s, chev[k][2][0] * s,
                                        chev[k][2][1] * s);
                    if (d1 < d) d = d1;
                    if (d2 < d) d = d2;
                }
                cov = clamp01(0.5f - (d - chev_hw));
                blend(&p, 1, 1, 1, cov);
            }

            o[0] = (unsigned char)(clamp01(p.b) * 255 + 0.5f);
            o[1] = (unsigned char)(clamp01(p.g) * 255 + 0.5f);
            o[2] = (unsigned char)(clamp01(p.r) * 255 + 0.5f);
            o[3] = (unsigned char)(clamp01(p.a) * 255 + 0.5f);
        }
    }
}
