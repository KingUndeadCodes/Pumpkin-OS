#pragma once

#include "./window.h"
#include "./surface.h"
#include "./types.h"

// Wingman = Window General Manager

#define WINGMAN_INVALID_WINDOW (-1)
#define WINGMAN_DEFAULT_MAX_WINDOWS 10
#define WINGMAN_DEFAULT_COLOR_DEPTH 32
#define WINGMAN_DEFAULT_SCREEN_WIDTH 1024
#define WINGMAN_DEFAULT_SCREEN_HEIGHT 768
#define WINGMAN_DEFAULT_FOREGROUND rgb(255, 255, 255)
#define WINGMAN_DEFAULT_BACKGROUND rgb(11, 26, 28)

static struct Constraints defaultConstraints = {
    WINGMAN_DEFAULT_MAX_WINDOWS,
    WINGMAN_DEFAULT_COLOR_DEPTH,
    WINGMAN_DEFAULT_SCREEN_WIDTH,
    WINGMAN_DEFAULT_SCREEN_HEIGHT
};

static struct Environment defaultEnvironment = {
    WINGMAN_DEFAULT_FOREGROUND,
    WINGMAN_DEFAULT_BACKGROUND
};

/**
 * @brief Wingman = Window General Manager. Owns the window list, z-order,
 * keyboard focus, and interaction state (drag/click routing), and composites
 * every window into its own offscreen Surface.
 *
 * Deliberately hardware-agnostic: composite()/handleMouseEvent()/
 * handleKeyboardEvent() only ever touch its own Surface and report a dirty
 * Rect back to the caller. Presenting that Surface to the real framebuffer
 * (redraw_screen(), redraw_cursor(), etc.) is a separate layer, owned by
 * wingman.cpp, that this class knows nothing about.
 */
class WindowManager {
    private:
        Constraints constraints;
        Environment environment;
        Window** windows;
        uint32_t maxWindowCount;
        uint32_t windowCount;
        // Back-to-front paint/hit-test order -- last entry is topmost, separate from window slot indices.
        window_ref_t* zOrder;
        uint32_t zOrderCount;
        // Interaction state -- previously scattered as file-static globals in wingman.cpp.
        unsigned char lastButtons;
        window_ref_t draggingWindow;
        int dragOffsetX;
        int dragOffsetY;
        uint64_t lastDragRedrawMs;
        Rect dragLastRect;
    public:
        /// The window currently receiving keyboard input, or nullptr if none. Topmost in zOrder after focus().
        Window* focusedWindow;
        /// Delivers a key to focusedWindow. @return Whether it was consumed. Prefer handleKeyboardEvent() -- this is the low-level primitive it wraps.
        bool keyboard_handler(char key, bool shift, bool meta, unsigned char scancode);
        /// The composited offscreen buffer for the whole desktop; presenting it to hardware is the caller's job.
        Surface* screen;
    public:
        WindowManager(/* Constraints constraints, Environment environment */ void);
        ~WindowManager();
        /// Registers a window and raises it to the top/focus. @return Its window_ref_t, or WINGMAN_INVALID_WINDOW if at capacity.
        window_ref_t add(Window* window);
        /// Unregisters and deletes the window at `ref`, removing it from zOrder and clearing focus/drag state if it held either.
        int remove(window_ref_t ref);
        /// Raises a window to the top of zOrder and makes it the keyboard focus.
        void focus(window_ref_t ref);
        /// Hit-tests screen point (x, y) against windows back-to-front. @return The topmost match's ref, or WINGMAN_INVALID_WINDOW.
        window_ref_t windowAt(int x, int y);
        /// @return The window for `ref`, or nullptr if the ref is stale/invalid.
        Window* get(window_ref_t ref);
        /// Recomposites every window into `screen` in full.
        void composite();
        /// Recomposites only the windows/background intersecting `dirty`, for cheaper partial redraws.
        void composite(Rect dirty);
        void clearScreen();
        void clearScreen(Rect dirty);
        /// @return The number of currently registered windows.
        uint32_t count();
        /**
         * @brief Routes a mouse packet: focus-on-click, drag start/update/end, and
         * delegate dispatch to the focused window.
         * @param dirty Out param, written with the affected region when this returns true.
         * @return Whether anything changed and needs presenting to hardware; false
         * means only the cursor sprite may need to move. Never touches the real
         * framebuffer -- callers still own presenting *dirty via redraw_screen_rect().
         */
        bool handleMouseEvent(int x, int y, int dx, int dy, unsigned char buttons, Rect* dirty);
        /**
         * @brief Routes a key event to focusedWindow via keyboard_handler().
         * @param dirty Out param, written with focusedWindow's rect when this returns true.
         * @return Whether the key was consumed and needs presenting to hardware.
         */
        bool handleKeyboardEvent(char key, bool shift, bool meta, unsigned char scancode, Rect* dirty);
        void* operator new(size_t size) { return malloc(size); }
        void operator delete(void* p) { free(p); }
};