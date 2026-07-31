#pragma once

#include "./types.h"

class WindowManager; // Forward Declare WindowManager class to allow for friends.

/**
 * @brief A width x height buffer of color_t pixels with basic drawing primitives.
 *
 * The offscreen backing store for a Window or for WindowManager::screen; has
 * no knowledge of the real framebuffer or of being on-screen at all.
 */
class Surface {
    private:
        int width;
        int height;
        color_t* pixels;
        friend class WindowManager; // Make WindowManager a friend class of surface for faster access to screen property instead of using putPixel all the time.
    public:
        /// Allocates a width x height pixel buffer, uninitialized.
        Surface(int width, int height);
        ~Surface();
        int getWidth();
        int getHeight();
        /// Fills the entire surface with `color`.
        void clear(color_t color);
        /// Fills the (x, y, w, h) rect with `color`.
        void clear(int x, int y, int w, int h, color_t color);
        /// Bounds-checked pixel write; out-of-range (x, y) is silently ignored.
        void putPixel(int x, int y, color_t color);
        color_t getPixel(int x, int y);
        /// @return The raw backing buffer, row-major, width * height color_t entries.
        color_t* getBuffer();
        void* operator new(size_t size) { return malloc(size); }
        void operator delete(void* p) { free(p); }
        void* operator new[](size_t size) { return malloc(size); }
        void operator delete[](void* ptr) noexcept { free(ptr); }
    public:
        /// Unchecked pixel write -- caller must guarantee (x, y) is in bounds. Used on hot paths where bounds are already known-safe.
        void putPixelUnsafe(int x, int y, color_t color);
};
