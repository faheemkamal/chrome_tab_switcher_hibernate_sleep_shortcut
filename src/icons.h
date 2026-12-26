/*
 * icons.h - draws the battery ring tray icon. Plain C, no Windows code, so
 * the exact pixels can be tested and previewed on any OS.
 */
#ifndef TPS_ICONS_H
#define TPS_ICONS_H

/* The app's icon (white chevrons on a blue circle) inside a ring that
 * empties clockwise from the top as the battery drains: green above 50%,
 * amber from 21% to 50%, red at 20% or less, on a faint track.
 *
 * bgra: size * size * 4 bytes, top-down rows of B, G, R, A (straight alpha).
 * percent: 0-100. paused: grey centre. light_taskbar: 1 for a light taskbar
 * (dark track, deeper colours), 0 for a dark one. */
void tps_draw_ring_icon(unsigned char *bgra, int size, int percent, int paused, int light_taskbar);

#endif /* TPS_ICONS_H */
