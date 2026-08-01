#pragma once

#include "./types.h"
#include "./surface.h"
#include "../../fontman/fontman.h"
#include "../../../std/include/math.h"

// Shared rounded-corner helper -- avoids duplicating this AA math in every widget's own border loop.

// Radius each app's draw_border()/draw_background() round their outer window
// shape by, and the radius WindowManager::composite() clips the composited
// window to. Shared here (not duplicated as separate constants) so the two
// can never drift apart -- see docs/DOCS.md ("mods/core/wingman/manager.cpp
// -- rounded window corners") for why they have to match exactly: the
// in-Surface border draws the curve itself, the compositor clip just lets
// the real desktop background show through the four true corner pixels.
// Tightened from 10 -- see docs/DOCS.md ("mods/core/wingman/apps -- sharper
// window chrome: 4px radius, opaque edge, no gradient") -- a smaller radius
// reads as more precise/geometric, in line with feedback that the softer,
// more-rounded look (plus its gradient highlight) read as too soft overall.
#define WINGMAN_WINDOW_CORNER_RADIUS 4

// Always-on 1px edge every window draws around itself, focused or not --
// distinct from the focus-only drop shadow, which signals which window is
// *active*; this just marks where any window's edge actually sits, which
// matters even between two unfocused windows sharing the same body color.
// Deliberately just ONE layer plus the background, not a two-tone bezel --
// a three-layer nested-rounded-rect version (dark outer + light inner +
// background, radius 10/9/8) was tried first and produced a genuine bright-
// pixel artifact at the curve (confirmed via raw pixel dump: a spike to
// (251,251,251) then an abrupt drop, not a gradient) -- the same "AA rings
// with no room to breathe" bug as the 1px border-thickness issue fixed
// earlier, just worse with three 1px-apart layers instead of two. See
// docs/DOCS.md ("mods/core/wingman/apps -- window chrome redesign").
// Drawn straight onto each app's own Surface (not the final screen), so the
// stored alpha survives to be blended properly by WindowManager::composite()'s
// existing per-pixel blend() when this window gets composited -- unlike the
// shadow, which paints directly onto the already-final screen buffer and
// needed a manual per-pixel blend workaround instead (see manager.cpp).
// Fully opaque (was rgba(0,0,0,150)) -- see docs/DOCS.md ("mods/core/
// wingman/apps -- sharper window chrome") -- a solid line reads crisper
// than a translucent one; the AA fringe at the rounded corners still
// blends correctly (blendAgainstUnder=false writes rgba(0,0,0,coverage)
// there regardless of this color's own alpha).
#define WINGMAN_WINDOW_EDGE_COLOR rgba(0, 0, 0, 255)

static inline uint8_t rounded_corner_coverage(double dx, double dy, int radius) {
    double distance = sqrt(dx * dx + dy * dy);
    double edge = (double)radius - distance + 0.5; // 1px-wide AA band at the arc boundary
    if (edge <= 0.0) return 0;
    if (edge >= 1.0) return 255;
    return (uint8_t)(edge * 255.0);
}

// See docs/DOCS.md ("mods/core/wingman/headers/shapes.h -- per-corner rounding") for why this takes 4 corner flags instead of always rounding all 4.
//
// `blendAgainstUnder` (default true) controls how a partial-coverage AA
// fringe pixel gets written. True (the normal case -- every existing call
// site before this parameter was added) blends `color` over whatever's
// already on the surface at that pixel, same as before -- correct when
// something meaningful is already there (a widget's border color under its
// inset fill, a window's border under its title band). False instead writes
// `color` at `coverage` alpha directly, with no read of what's underneath --
// needed for the *first* rounded shape drawn onto a freshly-created Surface
// (an app's own draw_border(), the very outermost shape), where "under" is
// still Surface's initial rgba(0,0,0,0) and blending against it produces a
// wrong, opaque, blended-toward-black fringe instead of a properly
// translucent edge for the real compositor to finish blending later against
// the actual desktop. See docs/DOCS.md ("mods/core/wingman/headers/
// shapes.h -- draw_border()'s corner AA blended against the wrong color").
static inline void draw_rounded_rect_fill_corners(Surface* surface, int x, int y, int w, int h, int radius, color_t color, bool topLeft, bool topRight, bool bottomLeft, bool bottomRight, bool blendAgainstUnder = true) {
    if (w <= 0 || h <= 0) return;
    if (radius > w / 2) radius = w / 2;
    if (radius > h / 2) radius = h / 2;
    for (int row = 0; row < h; row++) {
        bool nearTop = row < radius;
        bool nearBottom = row >= h - radius;
        double cy = nearTop ? (double)radius : (double)(h - radius);
        for (int col = 0; col < w; col++) {
            bool nearLeft = col < radius;
            bool nearRight = col >= w - radius;
            uint8_t coverage = 255;
            bool roundedCorner = (nearTop && nearLeft && topLeft) || (nearTop && nearRight && topRight) ||
                                  (nearBottom && nearLeft && bottomLeft) || (nearBottom && nearRight && bottomRight);
            if (radius > 0 && roundedCorner) {
                double cx = nearLeft ? (double)radius : (double)(w - radius);
                double dx = (col + 0.5) - cx;
                double dy = (row + 0.5) - cy;
                coverage = rounded_corner_coverage(dx, dy, radius);
            }
            if (coverage == 0) continue;
            int px = x + col, py = y + row;
            if (coverage == 255) { surface->putPixelUnsafe(px, py, color); continue; }
            if (!blendAgainstUnder) {
                surface->putPixelUnsafe(px, py, rgba(COLOR_R(color), COLOR_G(color), COLOR_B(color), coverage));
                continue;
            }
            color_t under = surface->getPixel(px, py);
            surface->putPixelUnsafe(px, py, ttf_blend_over(under, color, coverage));
        }
    }
}

// All four corners rounded -- the common case; draw_rounded_rect_fill_corners() is for the rest.
static inline void draw_rounded_rect_fill(Surface* surface, int x, int y, int w, int h, int radius, color_t color, bool blendAgainstUnder = true) {
    draw_rounded_rect_fill_corners(surface, x, y, w, h, radius, color, true, true, true, true, blendAgainstUnder);
}

// See docs/DOCS.md ("mods/core/wingman/headers/shapes.h -- draw_circle_fill()"),
// used for the macOS-style traffic-light close button.
static inline void draw_circle_fill(Surface* surface, int cx, int cy, int radius, color_t color) {
    for (int row = -radius; row <= radius; row++) {
        for (int col = -radius; col <= radius; col++) {
            uint8_t coverage = rounded_corner_coverage((double)col + 0.5, (double)row + 0.5, radius);
            if (coverage == 0) continue;
            int px = cx + col, py = cy + row;
            if (coverage == 255) { surface->putPixelUnsafe(px, py, color); continue; }
            color_t under = surface->getPixel(px, py);
            surface->putPixelUnsafe(px, py, ttf_blend_over(under, color, coverage));
        }
    }
}
