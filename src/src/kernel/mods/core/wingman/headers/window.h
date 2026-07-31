#pragma once

#include "../../../dev/kb/kb.h"
#include "./surface.h"
#include "./types.h"
#include "./titlebar.h"

/**
 * @brief Interface for objects that want first refusal on a Window's key events.
 *
 * A Window forwards keyboard input to its assigned delegate via handleKeyboard().
 */
class KeyboardDelegate {
    public:
        virtual bool onKeyboard(char key, bool shift, bool meta, unsigned char scancode) = 0;
};

/**
 * @brief Interface for objects that want first refusal on a Window's mouse events.
 */
class MouseDelegate {
    public:
        /**
         * @param buttons The raw current button state (still useful for drag/hold checks).
         * @param pressedEdge Only the bits that transitioned from up to down on this
         * exact packet, so a single physical click is observed exactly once regardless
         * of how many packets arrive while the button stays held.
         */
        virtual bool onMouseEvent(int x, int y, int dx, int dy, unsigned char buttons, unsigned char pressedEdge) = 0;
};

// Fired by Window::handleMouse() on a close-button click, same shape as Button's own callback.
typedef void (*WindowCloseCallback)(void* userdata);

/**
 * @brief A single on-screen window: its surface, geometry, title bar, and the
 * keyboard/mouse delegates it forwards input to.
 *
 * Owned and composited by WindowManager; apps interact with their Window
 * through a WingmanApp subclass rather than directly.
 */
class Window {
    public:
        /// Delegate that receives keyboard input via handleKeyboard(), or nullptr for none.
        KeyboardDelegate* keyboardDelegate;
        /// Delegate that receives mouse input via handleMouse(), or nullptr for none.
        MouseDelegate* mouseDelegate;
        void setKeyboardDelegate(KeyboardDelegate* delegate);
        void setMouseDelegate(MouseDelegate* delegate);
        /// Forwards to keyboardDelegate if one is set. @return Whether the delegate consumed the key.
        bool handleKeyboard(char key, bool shift, bool meta, unsigned char scancode);
        /// Forwards to mouseDelegate if one is set. @return Whether the delegate consumed the event.
        bool handleMouse(int x, int y, int dx, int dy, unsigned char buttons, unsigned char pressedEdge);
    public:
        int width;
        int height;
        /// Top-left position in screen/WindowManager coordinates.
        int offsetX;
        int offsetY;
        /// Inset between the window's edge and its content area.
        int padding;
        char* title;
        /// This window's offscreen pixel buffer; composited by WindowManager, not presented directly.
        Surface* surface;
        /// Geometry/config for the title band; drawn by draw_title_bar(), not by this class.
        TitleBar titleBar;
        /// Fired by handleMouse() on a close-button click; see setOnCloseRequested().
        WindowCloseCallback onCloseRequested;
        void* closeUserdata;
        /// Registers the callback (and its userdata) fired when the title bar's close button is clicked.
        void setOnCloseRequested(WindowCloseCallback callback, void* userdata);
        /// Replaces the title text shown in the title bar, reallocating the backing buffer.
        void setTitle(const char* title);
        Window(int width, int height, int offsetX, int offsetY, const char* title);
        ~Window();
        void* operator new(size_t size) { return malloc(size); }
        void operator delete(void* p) { free(p); }
        void* operator new[](size_t size) { return malloc(size); }
        void operator delete[](void* ptr) noexcept { free(ptr); }
};