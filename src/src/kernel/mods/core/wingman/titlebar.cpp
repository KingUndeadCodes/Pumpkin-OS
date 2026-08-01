#include <string.h>
#include <stdint.h>
#include "./headers/titlebar.h"
#include "./headers/shapes.h"
#include "./headers/draw.h"
#include "../fontman/fontman.h"

// Consider moving all of this into Window because it's specific to window.cpp

// Deepened from 0x2d2928 -- see docs/DOCS.md ("mods/core/wingman/apps --
// window chrome redesign") -- for more visible separation from the body
// (0x403a39), instead of the two sitting only ~19 apart in value and
// reading as one flat, muddy surface.
#define COLOR_TITLEBAR         0xFF211d1c
#define COLOR_DIVIDER          0xFF55504f
#define COLOR_W                0xFFFFFFFF
// A 3-row lightened fade at the top of the band, giving it a hint of a
// light source instead of one completely flat fill -- see docs/DOCS.md
// ("mods/core/wingman/apps -- window chrome redesign, take two: gradient
// highlight and a softer two-layer shadow").
#define COLOR_TITLEBAR_HIGHLIGHT_0 0xFF393534
#define COLOR_TITLEBAR_HIGHLIGHT_1 0xFF2f2b2a
#define COLOR_TITLEBAR_HIGHLIGHT_2 0xFF272322

// See docs/DOCS.md ("mods/core/wingman/headers/titlebar.h / mods/core/wingman/
// window.h -- TitleBar owned by Window") for the macOS-comparison rationale.
// CLOSE_BUTTON_SIZE is still the per-button hit-test slot's pitch (unchanged,
// so buttonAt()/closeButtonContains() need no changes) -- only the dot itself
// shrank within that slot, opening up real visual gaps between dots instead
// of them nearly touching.
#define CLOSE_BUTTON_SIZE      20
#define CLOSE_BUTTON_MARGIN    16
#define CLOSE_BUTTON_RADIUS    6
#define CLOSE_BUTTON_FILL      0xFFFF5F57
#define CLOSE_BUTTON_BORDER    0xFFE0443E
#define MINIMIZE_BUTTON_FILL   0xFFFFBD2E
#define MINIMIZE_BUTTON_BORDER 0xFFDEA123
#define MAXIMIZE_BUTTON_FILL   0xFF28C840
#define MAXIMIZE_BUTTON_BORDER 0xFF1AAB29
// Desaturated stand-ins for all three dots when the window isn't focused --
// real macOS uses one neutral gray for all three inactive lights, no color
// distinction between close/minimize/maximize. See docs/DOCS.md ("mods/core/
// wingman/manager.cpp -- window drop shadow, focus-only + dirty-rect growth
// fix").
#define UNFOCUSED_BUTTON_FILL   0xFF6e6862
#define UNFOCUSED_BUTTON_BORDER 0xFF55504f
// Dark tints of each button's own hue, for the always-visible glyph inside it
// -- see docs/DOCS.md ("mods/core/wingman/headers/titlebar.h / mods/core/
// wingman/window.h -- TitleBar owned by Window") for why these are drawn even
// though minimize/maximize aren't wired up to anything yet.
#define CLOSE_BUTTON_GLYPH     0xFF4A0F0D
#define MINIMIZE_BUTTON_GLYPH  0xFF5C3D08
#define MAXIMIZE_BUTTON_GLYPH  0xFF0D3D15
#define CONTENT_GAP            8
// See docs/DOCS.md ("mods/core/wingman/headers/titlebar.h / mods/core/wingman/window.h -- TitleBar owned by Window" section).
#define ICON_ADVANCE           48

TitleBar::TitleBar() {}

void TitleBar::configure(
    int height,
    int thickness,
    bool hasCloseButton,
    int contentY,                      
    bool hasIcon,
    int iconId,
    int iconScale,
    int textScale
) {
    this->_height = height;
    this->_thickness = thickness;
    this->_hasCloseButton = hasCloseButton;
    this->_contentY = contentY;
    this->_hasIcon = hasIcon;
    this->_iconId = iconId;
    this->_iconScale = iconScale;
    this->_textScale = textScale;
}

int TitleBar::height() const { return this->_height; }
bool TitleBar::hasCloseButton() const { return this->_hasCloseButton; }

bool TitleBar::closeButtonContains(int x, int y) const {
    if (!this->_hasCloseButton) return false;
    int x0 = this->_thickness + CLOSE_BUTTON_MARGIN;
    int y0 = (this->_height - CLOSE_BUTTON_SIZE) / 2;
    return x >= x0 && x < x0 + CLOSE_BUTTON_SIZE && y >= y0 && y < y0 + CLOSE_BUTTON_SIZE;
}

int TitleBar::closeButtonZoneWidth() const {
    if (!this->_hasCloseButton) return 0;
    return this->_thickness + CLOSE_BUTTON_MARGIN + 3 * CLOSE_BUTTON_SIZE;
}

int TitleBar::buttonAt(int x, int y) const {
    if (!this->_hasCloseButton) return -1;
    int x0 = this->_thickness + CLOSE_BUTTON_MARGIN;
    int y0 = (this->_height - CLOSE_BUTTON_SIZE) / 2;
    if (y < y0 || y >= y0 + CLOSE_BUTTON_SIZE) return -1;
    int slot = (x - x0) / CLOSE_BUTTON_SIZE;
    if (x < x0 || slot < 0 || slot > 2) return -1;
    return slot;
}

bool TitleBar::setHoveredButton(int which) {
    if (which == this->_hoveredButton) return false;
    this->_hoveredButton = which;
    return true;
}

int TitleBar::hoveredButton() const { return this->_hoveredButton; }

// A small fixed-size glyph centered at (cx, cy), well within a
// CLOSE_BUTTON_RADIUS=7 dot. No line primitive exists on Surface, so each
// shape is just a handful of direct pixel plots, same idiom cursor.h's
// pixel-array cursors use.
static void draw_titlebar_button_glyph(Surface* surface, int cx, int cy, char kind, color_t color) {
    switch (kind) {
        case 'x':
            for (int i = -3; i <= 3; i++) {
                surface_draw_pixel(surface, cx + i, cy + i, color);
                surface_draw_pixel(surface, cx + i, cy - i, color);
            }
            break;
        case '-':
            for (int i = -3; i <= 3; i++) surface_draw_pixel(surface, cx + i, cy, color);
            break;
        case '+':
            for (int i = -3; i <= 3; i++) {
                surface_draw_pixel(surface, cx + i, cy, color);
                surface_draw_pixel(surface, cx, cy + i, color);
            }
            break;
    }
}

// See docs/DOCS.md ("mods/core/wingman/headers/titlebar.h / mods/core/wingman/window.h -- TitleBar owned by Window" section).
void draw_title_bar(Surface* surface, int windowWidth, const TitleBar& titleBar, const char* title, bool isFocused) {
    if (titleBar._height <= 0) return;
    int t = titleBar._thickness;
    // This band redraws on every composite pass, on top of whatever the app's
    // own draw_background() already painted there (see docs/DOCS.md "mods/
    // core/wingman/manager.cpp -- rounded window corners") -- it needs its
    // own top-corner rounding, at the same radius, or it repaints a hard
    // square over the window's own rounded top corners every single frame.
    // Only the top corners round here; the bottom of the band is an internal
    // seam against the content area, not the window's true edge.
    int radius = WINGMAN_WINDOW_CORNER_RADIUS - t;
    if (radius < 0) radius = 0;
    draw_rounded_rect_fill_corners(surface, t, t, windowWidth - 2 * t, titleBar._height - t, radius, COLOR_TITLEBAR, true, true, false, false);
    // Subtle top-of-band highlight fade -- confined to the x-range outside
    // the rounded corners (the flat top edge only) so it doesn't fight the
    // corner AA the call above already resolved correctly; plain flat pixel
    // rows, not another rounded shape, so there's no risk of the AA-collision
    // bug documented above ("window chrome redesign").
    {
        int flatXStart = t + radius;
        int flatXEnd = windowWidth - t - radius;
        if (flatXEnd > flatXStart && titleBar._height - t >= 3) {
            for (int x = flatXStart; x < flatXEnd; x++) surface_draw_pixel(surface, x, t, COLOR_TITLEBAR_HIGHLIGHT_0);
            for (int x = flatXStart; x < flatXEnd; x++) surface_draw_pixel(surface, x, t + 1, COLOR_TITLEBAR_HIGHLIGHT_1);
            for (int x = flatXStart; x < flatXEnd; x++) surface_draw_pixel(surface, x, t + 2, COLOR_TITLEBAR_HIGHLIGHT_2);
        }
    }
    for (int x = t; x < windowWidth - t; x++) surface_draw_pixel(surface, x, titleBar._height, COLOR_DIVIDER);
    int contentX = t + CLOSE_BUTTON_MARGIN;
    if (titleBar._hasCloseButton) {
        int y0 = (titleBar._height - CLOSE_BUTTON_SIZE) / 2;
        int cy = y0 + CLOSE_BUTTON_SIZE / 2;
        color_t closeFill = isFocused ? CLOSE_BUTTON_FILL : UNFOCUSED_BUTTON_FILL;
        color_t closeBorder = isFocused ? CLOSE_BUTTON_BORDER : UNFOCUSED_BUTTON_BORDER;
        color_t minimizeFill = isFocused ? MINIMIZE_BUTTON_FILL : UNFOCUSED_BUTTON_FILL;
        color_t minimizeBorder = isFocused ? MINIMIZE_BUTTON_BORDER : UNFOCUSED_BUTTON_BORDER;
        color_t maximizeFill = isFocused ? MAXIMIZE_BUTTON_FILL : UNFOCUSED_BUTTON_FILL;
        color_t maximizeBorder = isFocused ? MAXIMIZE_BUTTON_BORDER : UNFOCUSED_BUTTON_BORDER;
        int closeCx = contentX + CLOSE_BUTTON_SIZE / 2;
        draw_circle_fill(surface, closeCx, cy, CLOSE_BUTTON_RADIUS + 1, closeBorder);
        draw_circle_fill(surface, closeCx, cy, CLOSE_BUTTON_RADIUS, closeFill);
        if (titleBar._hoveredButton == 0) draw_titlebar_button_glyph(surface, closeCx, cy, 'x', CLOSE_BUTTON_GLYPH);
        int minimizeCx = contentX + CLOSE_BUTTON_SIZE + CLOSE_BUTTON_SIZE / 2;
        draw_circle_fill(surface, minimizeCx, cy, CLOSE_BUTTON_RADIUS + 1, minimizeBorder);
        draw_circle_fill(surface, minimizeCx, cy, CLOSE_BUTTON_RADIUS, minimizeFill);
        if (titleBar._hoveredButton == 1) draw_titlebar_button_glyph(surface, minimizeCx, cy, '-', MINIMIZE_BUTTON_GLYPH);
        int maximizeCx = contentX + 2 * CLOSE_BUTTON_SIZE + CLOSE_BUTTON_SIZE / 2;
        draw_circle_fill(surface, maximizeCx, cy, CLOSE_BUTTON_RADIUS + 1, maximizeBorder);
        draw_circle_fill(surface, maximizeCx, cy, CLOSE_BUTTON_RADIUS, maximizeFill);
        if (titleBar._hoveredButton == 2) draw_titlebar_button_glyph(surface, maximizeCx, cy, '+', MAXIMIZE_BUTTON_GLYPH);
        contentX += 3 * CLOSE_BUTTON_SIZE + CONTENT_GAP;
    }
    if (titleBar._hasIcon) {
        surface_draw_icon(surface, contentX, titleBar._contentY, titleBar._iconId, titleBar._iconScale);
        contentX += ICON_ADVANCE;
    }
    if (title == nullptr) return;
    int charAdvance = ttf_font_char_advance(titleBar._textScale);
    int rightLimit = windowWidth - t;
    // Center in the full band first (macOS-style, independent of the button/icon
    // zone); only fall back to left-aligned-after-buttons if that would run the
    // text under them -- the original behavior, now just a fallback rather than
    // the default.
    size_t len = strlen(title);
    int textWidth = (charAdvance > 0) ? (int)(len * (size_t)charAdvance) : 0;
    int drawX = t + ((rightLimit - t) - textWidth) / 2;
    if (drawX < contentX) drawX = contentX;
    int availableWidth = rightLimit - drawX;
    // Clamp negative widths so the size_t division below can't wrap to a huge value.
    if (availableWidth < 0) availableWidth = 0;
    size_t maxChars = (charAdvance > 0) ? (size_t)(availableWidth / charAdvance) : 0;
    if (len > maxChars) len = maxChars;
    for (size_t i = 0; i < len; i++) surface_draw_char(surface, drawX + (charAdvance * i), titleBar._contentY, title[i], COLOR_W, titleBar._textScale);
}
