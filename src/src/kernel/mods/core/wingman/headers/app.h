#pragma once

#include <stdlib.h>
#include <stddef.h>
#include "./window.h"
#include "./manager.h"

/**
 * @brief Common base for every Wingman app that owns a Window (FileManager,
 * MessageBox, WidgetDemo).
 *
 * Provides the wm/ref/window members, the close-then-delete-self pattern,
 * and the close-callback/delegate/registration wiring that every one of
 * them used to hand-write independently.
 */
class WingmanApp : public KeyboardDelegate, public MouseDelegate {
    protected:
        /// The manager this app's window belongs to; may be nullptr for a windowless/never-registered instance.
        WindowManager* wm;
        window_ref_t ref;
        /// Owned by this app; the base destructor deletes it. Derived constructors must set this before calling registerWindow().
        Window* window;
        WingmanApp(WindowManager* wm) : wm(wm), ref(WINGMAN_INVALID_WINDOW), window(nullptr) {}
        // Call once, as the last line of a derived constructor, after `window`
        // is fully built and configured (titleBar, title, etc).
        /// Wires close/keyboard/mouse delegation to `this` and registers `window` with `wm`, focusing it.
        void registerWindow() {
            this->window->setOnCloseRequested(&WingmanApp::closeTrampoline, this);
            this->window->setKeyboardDelegate(this);
            this->window->setMouseDelegate(this);
            this->ref = WINGMAN_INVALID_WINDOW;
            if (this->wm != NULL) {
                this->ref = this->wm->add(this->window);
                if (this->ref != WINGMAN_INVALID_WINDOW) this->wm->focus(this->ref);
            }
        }
        // Removes the window from the WindowManager, then frees this instance --
        // callers must not touch `this` after (directly, or via closeTrampoline()).
        void close() {
            if (this->wm != NULL && this->ref != WINGMAN_INVALID_WINDOW) this->wm->remove(this->ref);
            this->window = NULL;
            delete this;
        }
        static void closeTrampoline(void* userdata) {
            ((WingmanApp*)userdata)->close();
        }
    public:
        virtual ~WingmanApp() {
            if (this->window != NULL) {
                delete this->window;
                this->window = NULL;
            }
        }
        void* operator new(size_t size) { return malloc(size); }
        void* operator new[](size_t size) { return malloc(size); }
        void operator delete(void* p) { free(p); }
        void operator delete[](void* p) { free(p); }
};
