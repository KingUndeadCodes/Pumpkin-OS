#include "./headers/manager.h"
#include "./headers/types.h"
#include "./headers/shapes.h"

#include "../../dev/serial/serial.h"
#include "../../dev/pit/pit.h"

// Height of the draggable band across a window's top edge. See docs/DOCS.md ("window dragging").
#define WINGMAN_DRAG_HANDLE_HEIGHT 30
#define WINGMAN_DRAG_REDRAW_INTERVAL_MS 33
// WINGMAN_WINDOW_CORNER_RADIUS lives in headers/shapes.h, shared with each
// app's draw_border()/draw_background() -- see docs/DOCS.md ("mods/core/
// wingman/manager.cpp -- rounded window corners").

// Soft macOS-style drop shadow -- see docs/DOCS.md ("mods/core/wingman/
// manager.cpp -- window drop shadow"). Two layers, not one flat-alpha
// rectangle -- a wider/fainter outer pass plus a tighter/stronger inner
// pass fakes a soft gaussian falloff with no real blur primitive available
// (see docs/DOCS.md "mods/core/wingman/apps -- window chrome redesign,
// take two"). Both grown more on the bottom than the sides -- real drop
// shadows are asymmetric, weighted downward. The wider layer's grow also
// sets how far composite() has to widen its dirty rect (see below) to
// avoid the compounding-darkness bug documented earlier.
//
// Temporarily disabled (2026-08-01): dragging an unfocused window across
// the focused window's shadow permanently erases the part of the shadow it
// passed over. Root cause: the shadow only gets (re)painted from inside
// the focused window's own loop iteration in composite(), gated on that
// window's *own* rect intersecting the dirty rect -- but the shadow's grow
// margin extends past that rect. Dragging a *different* window paints a
// dirty rect covering only the dragged window's own path, which clears and
// redraws that strip without ever re-entering the focused window's branch,
// so the shadow is never repainted there. See docs/DOCS.md ("mods/core/
// wingman/manager.cpp -- drop shadow erased by a dragged window, disabled
// pending a real fix") and docs/TODO.md for the follow-up.
#define WINGMAN_SHADOW_ENABLED 0
#define WINGMAN_SHADOW_OUTER_GROW_SIDE 6
#define WINGMAN_SHADOW_OUTER_GROW_BOTTOM 14
#define WINGMAN_SHADOW_OUTER_COLOR rgba(0, 0, 0, 45)
#define WINGMAN_SHADOW_INNER_GROW_SIDE 2
#define WINGMAN_SHADOW_INNER_GROW_BOTTOM 6
#define WINGMAN_SHADOW_INNER_COLOR rgba(0, 0, 0, 90)

// Coverage (0-255) for compositing a window pixel at local (x, y) within a
// width x height window, rounding all four corners by radius -- same AA math
// as shapes.h's rounded_corner_coverage(), just against the *whole window's*
// bounds during blit rather than a single widget's.
static inline uint8_t window_corner_coverage(int localX, int localY, int width, int height, int radius) {
    if (radius <= 0) return 255;
    if (radius > width / 2) radius = width / 2;
    if (radius > height / 2) radius = height / 2;
    bool nearLeft = localX < radius;
    bool nearRight = localX >= width - radius;
    bool nearTop = localY < radius;
    bool nearBottom = localY >= height - radius;
    if (!((nearTop || nearBottom) && (nearLeft || nearRight))) return 255;
    double cx = nearLeft ? (double)radius : (double)(width - radius);
    double cy = nearTop ? (double)radius : (double)(height - radius);
    return rounded_corner_coverage((localX + 0.5) - cx, (localY + 0.5) - cy, radius);
}

// One shadow layer: `windowRect` grown by growSide/growBottom (clamped to
// the real screen -- see docs/DOCS.md "mods/core/wingman/manager.cpp --
// window drop shadow" for why this can't be draw_rounded_rect_fill()),
// blended onto `screen` at `color`'s alpha, scaled per-pixel by the
// rounded-corner coverage at this layer's own grown size. Called twice per
// focused window (see docs/DOCS.md "window chrome redesign, take two") to
// fake a soft falloff: a wider/fainter pass, then a tighter/stronger one.
static void draw_window_shadow_layer(Surface* screen, int screenWidth, int screenHeight, Rect windowRect, int growSide, int growBottom, color_t color) {
    int shadowX = windowRect.x - growSide;
    int shadowY = windowRect.y;
    int shadowW = windowRect.w + 2 * growSide;
    int shadowH = windowRect.h + growBottom;
    if (shadowX < 0) { shadowW += shadowX; shadowX = 0; }
    if (shadowY < 0) { shadowH += shadowY; shadowY = 0; }
    if (shadowX + shadowW > screenWidth) shadowW = screenWidth - shadowX;
    if (shadowY + shadowH > screenHeight) shadowH = screenHeight - shadowY;
    if (shadowW <= 0 || shadowH <= 0) return;
    uint8_t shadowAlpha = COLOR_A(color);
    color_t* pixels = screen->getBuffer();
    for (int sy = 0; sy < shadowH; sy++) {
        int screenY = shadowY + sy;
        int rowBase = screenY * screenWidth;
        for (int sx = 0; sx < shadowW; sx++) {
            uint8_t cov = window_corner_coverage(sx, sy, shadowW, shadowH, WINGMAN_WINDOW_CORNER_RADIUS);
            if (cov == 0) continue;
            uint8_t alpha = (uint8_t)(((uint32_t)cov * shadowAlpha) / 255);
            if (alpha == 0) continue;
            int screenX = shadowX + sx;
            color_t dst = pixels[rowBase + screenX];
            pixels[rowBase + screenX] = ttf_blend_over(dst, color, alpha);
        }
    }
}

color_t blend(color_t src, color_t dst) {
    uint8_t srcA = COLOR_A(src);
    if (srcA == 0xFF) return src;
    if (srcA == 0x00) return dst;
    uint8_t srcR = COLOR_R(src);
    uint8_t srcG = COLOR_G(src);
    uint8_t srcB = COLOR_B(src);
    uint8_t dstR = COLOR_R(dst);
    uint8_t dstG = COLOR_G(dst);
    uint8_t dstB = COLOR_B(dst);
    uint32_t invA = 255 - srcA;
    uint8_t outR = (uint8_t)(((srcR * srcA) + (dstR * invA)) / 255);
    uint8_t outG = (uint8_t)(((srcG * srcA) + (dstG * invA)) / 255);
    uint8_t outB = (uint8_t)(((srcB * srcA) + (dstB * invA)) / 255);
    return rgb(outR, outG, outB);
}

bool WindowManager::keyboard_handler(char key, bool shift, bool meta, unsigned char scancode) {
    if (focusedWindow != nullptr) {
        return focusedWindow->handleKeyboard(key, shift, meta, scancode);
    }
    return false;
};

// Shifts everything after ref down by one, shared by remove() and focus() so z-order stays a dense array.
static void zOrderRemove(window_ref_t* zOrder, uint32_t* zOrderCount, window_ref_t ref) {
    for (uint32_t i = 0; i < *zOrderCount; i++) {
        if (zOrder[i] == ref) {
            for (uint32_t j = i; j + 1 < *zOrderCount; j++) {
                zOrder[j] = zOrder[j + 1];
            }
            (*zOrderCount)--;
            return;
        }
    }
}

WindowManager::WindowManager(/* Constraints constraints, Environment environment */ void) {
    memcpy(&this->constraints, &defaultConstraints, sizeof(defaultConstraints));
    memcpy(&this->environment, &defaultEnvironment, sizeof(struct Environment));
    this->screen = new Surface(constraints.screenXSizePx, constraints.screenYSizePx);
    this->maxWindowCount = constraints.maxWindowCount;
    this->windowCount = 0;
    this->windows = (Window**)malloc(sizeof(Window*) * this->maxWindowCount);
    this->zOrder = (window_ref_t*)malloc(sizeof(window_ref_t) * this->maxWindowCount);
    this->zOrderCount = 0;
    this->focusedWindow = nullptr;
    this->lastButtons = 0;
    this->draggingWindow = WINGMAN_INVALID_WINDOW;
    this->dragOffsetX = 0;
    this->dragOffsetY = 0;
    this->lastDragRedrawMs = 0;
    this->dragLastRect = { 0, 0, 0, 0 };
    if (this->windows != nullptr) {
        for (uint32_t i = 0; i < this->maxWindowCount; i++) {
            this->windows[i] = nullptr;
        }
    }
    if (this->zOrder != nullptr) {
        for (uint32_t i = 0; i < this->maxWindowCount; i++) {
            this->zOrder[i] = WINGMAN_INVALID_WINDOW;
        }
    }
};

WindowManager::~WindowManager() {
    if (this->windows != NULL) {
        for (uint32_t i = 0; i < this->maxWindowCount; i++) {
            if (this->windows[i] != NULL) {
                delete this->windows[i];
                this->windows[i] = NULL;
            }
        }
        free(this->windows);
        this->windows = NULL;
    }
    if (this->zOrder != NULL) {
        free(this->zOrder);
        this->zOrder = NULL;
    }
    if (this->screen != NULL) {
        delete this->screen;
        this->screen = NULL;
    }
}

window_ref_t WindowManager::add(Window* window) {
    if (window == NULL) return WINGMAN_INVALID_WINDOW;
    if (this->windows == NULL || this->zOrder == NULL) return WINGMAN_INVALID_WINDOW;
    if (this->windowCount >= this->maxWindowCount) return WINGMAN_INVALID_WINDOW;
    for (uint32_t i = 0; i < this->maxWindowCount; i++) {
        if (this->windows[i] == NULL) {
            if (focusedWindow == nullptr) {
                focusedWindow = window;
            }
            this->windows[i] = window;
            this->windowCount++;
            this->zOrder[this->zOrderCount++] = (window_ref_t)i;
            return (window_ref_t)i;
        }
    }
    return WINGMAN_INVALID_WINDOW;
}

int WindowManager::remove(window_ref_t ref) {
    if (ref < 0) return -1;
    if ((uint32_t)ref >= this->maxWindowCount) return -1;
    if (this->windows == NULL) return -1;
    if (this->windows[ref] == NULL) return -1;
    if (this->focusedWindow == this->windows[ref]) this->focusedWindow = nullptr;
    if (this->zOrder != NULL) zOrderRemove(this->zOrder, &this->zOrderCount, ref);
    delete this->windows[ref];
    this->windows[ref] = NULL;
    if (this->windowCount > 0) this->windowCount--;
    return 0;
}

void WindowManager::focus(window_ref_t ref) {
    Window* window = this->get(ref);
    if (window == nullptr) return;
    // Avoid a stale hover glyph surviving on a window that just lost focus and
    // won't see handleMouse() again until it's focused again.
    if (this->focusedWindow != nullptr && this->focusedWindow != window) {
        this->focusedWindow->titleBar.setHoveredButton(-1);
    }
    this->focusedWindow = window;
    if (this->zOrder != NULL) {
        zOrderRemove(this->zOrder, &this->zOrderCount, ref);
        this->zOrder[this->zOrderCount++] = ref;
    }
}

window_ref_t WindowManager::windowAt(int x, int y) {
    if (this->windows == NULL || this->zOrder == NULL) return WINGMAN_INVALID_WINDOW;
    for (int i = (int)this->zOrderCount - 1; i >= 0; i--) {
        window_ref_t ref = this->zOrder[i];
        Window* window = this->windows[ref];
        if (window == NULL) continue;
        if (x >= window->offsetX && x <= window->offsetX + window->width &&
            y >= window->offsetY && y <= window->offsetY + window->height) {
            return ref;
        }
    }
    return WINGMAN_INVALID_WINDOW;
}

Window* WindowManager::get(window_ref_t ref) {
    if (ref < 0) return NULL;
    if ((uint32_t)ref >= this->maxWindowCount) return NULL;
    if (this->windows == NULL) return NULL;
    return this->windows[ref];
}

uint32_t WindowManager::count() { return this->windowCount; }

void WindowManager::clearScreen(void) {
    if (this->screen == NULL) return;
    this->screen->clear(this->environment.backgroundColor);
}

void WindowManager::clearScreen(Rect dirty) {
    if (this->screen == NULL) return;
    this->screen->clear(dirty.x, dirty.y, dirty.w, dirty.h, this->environment.backgroundColor);
}

// Only clears and re-blends the given rect, not the whole screen -- see docs/DOCS.md ("Rect / dirty-rect compositing").
void WindowManager::composite(Rect dirty) {
    if (this->screen == NULL) return;
    Rect screenRect = { 0, 0, (int)this->constraints.screenXSizePx, (int)this->constraints.screenYSizePx };
    // Grown by the shadow's own footprint before anything else touches `dirty`.
    // The shadow (below) can paint past the focused window's own rect onto a
    // neighbor or the desktop; without this, clearScreen() below never resets
    // that overflow strip, so every redraw blends the shadow onto whatever
    // the *previous* redraw already left there -- repeated clicks/interactions
    // compounding it darker and darker each time. See docs/DOCS.md ("mods/
    // core/wingman/manager.cpp -- window drop shadow, focus-only + dirty-rect
    // growth fix").
#if WINGMAN_SHADOW_ENABLED
    Rect shadowGrownDirty = { dirty.x - WINGMAN_SHADOW_OUTER_GROW_SIDE, dirty.y, dirty.w + 2 * WINGMAN_SHADOW_OUTER_GROW_SIDE, dirty.h + WINGMAN_SHADOW_OUTER_GROW_BOTTOM };
    dirty = rect_intersect(shadowGrownDirty, screenRect);
#else
    dirty = rect_intersect(dirty, screenRect);
#endif
    if (rect_empty(dirty)) return;
    clearScreen(dirty);
    if (this->zOrder == NULL) return;
    const int screenWidth = this->screen->width;
    for (uint32_t i = 0; i < this->zOrderCount; i++) {
        window_ref_t ref = this->zOrder[i];
        Window* window = this->windows[ref];
        if (window == NULL) continue;
        if (window->surface == NULL) continue;
        if (window->surface->pixels == NULL) continue;
        Surface* surface = window->surface;
        Rect windowRect = { window->offsetX, window->offsetY, surface->getWidth(), surface->getHeight() };
        Rect region = rect_intersect(windowRect, dirty);
        if (rect_empty(region)) continue;
#if WINGMAN_SHADOW_ENABLED
        // Drop shadow, drawn onto the *desktop* (this->screen) before this
        // window's own body so the body's later blit correctly covers the
        // overlapping portion, leaving only the grown edges peeking out.
        // Focused-window-only, matching real macOS: background windows get
        // no shadow at all, not just a fainter one -- see docs/DOCS.md
        // ("mods/core/wingman/manager.cpp -- window drop shadow, focus-only
        // + dirty-rect growth fix"). Two layers (wide+faint, then
        // tight+strong) fake a soft falloff -- see docs/DOCS.md ("window
        // chrome redesign, take two"). Disabled -- see the
        // WINGMAN_SHADOW_ENABLED comment above.
        if (window == this->focusedWindow) {
            draw_window_shadow_layer(this->screen, screenWidth, (int)this->constraints.screenYSizePx, windowRect, WINGMAN_SHADOW_OUTER_GROW_SIDE, WINGMAN_SHADOW_OUTER_GROW_BOTTOM, WINGMAN_SHADOW_OUTER_COLOR);
            draw_window_shadow_layer(this->screen, screenWidth, (int)this->constraints.screenYSizePx, windowRect, WINGMAN_SHADOW_INNER_GROW_SIDE, WINGMAN_SHADOW_INNER_GROW_BOTTOM, WINGMAN_SHADOW_INNER_COLOR);
        }
#endif
        // Must run after the dirty-rect check above, or every pass redraws every window's title band.
        draw_title_bar(surface, window->width, window->titleBar, window->title, window == this->focusedWindow);
        const int windowWidth = surface->getWidth();
        const int windowHeight = surface->getHeight();
        for (int screenY = region.y; screenY < region.y + region.h; screenY++) {
            int localY = screenY - window->offsetY;
            int rowBase = screenY * screenWidth;
            for (int screenX = region.x; screenX < region.x + region.w; screenX++) {
                int localX = screenX - window->offsetX;
                uint8_t cornerCoverage = window_corner_coverage(localX, localY, windowWidth, windowHeight, WINGMAN_WINDOW_CORNER_RADIUS);
                if (cornerCoverage == 0) continue;
                color_t src = surface->getPixel(localX, localY);
                color_t dst = this->screen->pixels[rowBase + screenX];
                color_t blended = blend(src, dst);
                this->screen->pixels[rowBase + screenX] = (cornerCoverage == 255) ? blended : ttf_blend_over(dst, blended, cornerCoverage);
            }
        }
    }
}

void WindowManager::composite() {
    Rect full = { 0, 0, (int)this->constraints.screenXSizePx, (int)this->constraints.screenYSizePx };
    composite(full);
}

// Cached before the call, not re-read after: handleKeyboard() can delete the
// focused window (e.g. MessageBox's Enter-to-dismiss), which would leave
// focusedWindow null and a re-read here a NULL deref.
bool WindowManager::handleKeyboardEvent(char key, bool shift, bool meta, unsigned char scancode, Rect* dirty) {
    Window* focused = this->focusedWindow;
    if (focused == nullptr) return false;
    Rect focusedRect = { focused->offsetX, focused->offsetY, focused->width, focused->height };
    if (!this->keyboard_handler(key, shift, meta, scancode)) return false;
    this->composite(focusedRect);
    if (dirty != nullptr) *dirty = focusedRect;
    return true;
}

bool WindowManager::handleMouseEvent(int x, int y, int dx, int dy, unsigned char buttons, Rect* dirty) {
    const unsigned char pressedEdge = buttons & (unsigned char)~this->lastButtons;
    this->lastButtons = buttons;
    bool needsRedraw = false;
    // Accumulates the minimal region that actually changed this event, unioned in as work is found below.
    Rect dirtyRect = { 0, 0, 0, 0 };
    bool hasDirty = false;
    auto markDirty = [&](Rect r) {
        dirtyRect = hasDirty ? rect_union(dirtyRect, r) : r;
        hasDirty = true;
        needsRedraw = true;
    };
    // Clicking a background window raises it to focus.
    if (pressedEdge & 1) {
        window_ref_t hitRef = this->windowAt(x, y);
        Window* hitWindow = this->get(hitRef);
        if (hitWindow != nullptr && hitWindow != this->focusedWindow) {
            this->focus(hitRef);
            markDirty({ hitWindow->offsetX, hitWindow->offsetY, hitWindow->width, hitWindow->height });
        }
        // The close/minimize/maximize trio must not also start a window drag.
        bool inCloseButtonZone = hitWindow != nullptr && (x - hitWindow->offsetX) < hitWindow->titleBar.closeButtonZoneWidth();
        if (hitWindow != nullptr && !inCloseButtonZone && y - hitWindow->offsetY < WINGMAN_DRAG_HANDLE_HEIGHT) {
            this->draggingWindow = hitRef;
            this->dragOffsetX = x - hitWindow->offsetX;
            this->dragOffsetY = y - hitWindow->offsetY;
            this->dragLastRect = { hitWindow->offsetX, hitWindow->offsetY, hitWindow->width, hitWindow->height };
        }
    }
    const bool wasDragging = (this->draggingWindow != WINGMAN_INVALID_WINDOW);
    // Captured before the clear below so the drag-end block can still
    // reach the window that was just released.
    Window* draggedWindowBeforeRelease = wasDragging ? this->get(this->draggingWindow) : nullptr;
    if (!(buttons & 1)) this->draggingWindow = WINGMAN_INVALID_WINDOW;
    // See docs/DOCS.md ("mods/core/wingman/wingman.cpp — window dragging") for
    // why a drag ending forces a redraw regardless of the throttle below.
    if (wasDragging && this->draggingWindow == WINGMAN_INVALID_WINDOW && draggedWindowBeforeRelease != nullptr) {
        Window* w = draggedWindowBeforeRelease;
        Rect currentRect = { w->offsetX, w->offsetY, w->width, w->height };
        markDirty(rect_union(this->dragLastRect, currentRect));
    }
    if (this->draggingWindow != WINGMAN_INVALID_WINDOW) {
        Window* dragged = this->get(this->draggingWindow);
        if (dragged != nullptr) {
            int newX = x - this->dragOffsetX;
            int newY = y - this->dragOffsetY;
            // See docs/DOCS.md ("mods/core/wingman/wingman.cpp — window
            // dragging") for why this clamps to keep the whole window rect
            // on screen, not just the point under the cursor.
            int maxX = this->screen->getWidth() - dragged->width;
            int maxY = this->screen->getHeight() - dragged->height;
            if (maxX < 0) maxX = 0;
            if (maxY < 0) maxY = 0;
            if (newX < 0) newX = 0;
            if (newX > maxX) newX = maxX;
            if (newY < 0) newY = 0;
            if (newY > maxY) newY = maxY;
            if (newX != dragged->offsetX || newY != dragged->offsetY) {
                dragged->offsetX = newX;
                dragged->offsetY = newY;
                // See docs/DOCS.md ("mods/core/wingman/wingman.cpp — window
                // dragging") for why the redraw itself is throttled here.
                uint64_t now = timer_ticks;
                if (now - this->lastDragRedrawMs >= WINGMAN_DRAG_REDRAW_INTERVAL_MS) {
                    this->lastDragRedrawMs = now;
                    Rect currentRect = { newX, newY, dragged->width, dragged->height };
                    markDirty(rect_union(this->dragLastRect, currentRect));
                    this->dragLastRect = currentRect;
                }
            }
        }
    } else {
        // handleMouse() itself intercepts clicks on the title bar's close button before this reaches the delegate.
        Window* focused = this->focusedWindow;
        if (focused != nullptr) {
            const int rectX = focused->offsetX;
            const int rectY = focused->offsetY;
            const int width = focused->width;
            const int height = focused->height;
            bool inside = x >= rectX && x <= (rectX + width) && y >= rectY && y <= (rectY + height);
            if (inside) {
                const int _x = x - rectX;
                const int _y = y - rectY;
                if (focused->handleMouse(_x, _y, dx, dy, buttons, pressedEdge)) {
                    markDirty({ rectX, rectY, width, height });
                }
            } else if (focused->titleBar.setHoveredButton(-1)) {
                // Pointer left the focused window entirely -- without this, a glyph
                // shown by the hover above could stay drawn indefinitely once the
                // mouse moves off the titlebar to somewhere handleMouse() never sees.
                markDirty({ rectX, rectY, width, height });
            }
        }
    }
    if (needsRedraw) {
        this->composite(dirtyRect);
        if (dirty != nullptr) *dirty = dirtyRect;
    }
    return needsRedraw;
}