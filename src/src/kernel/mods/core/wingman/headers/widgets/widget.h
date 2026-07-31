#pragma once

#include <stdlib.h>
#include <stddef.h>
#include "../surface.h"

// See docs/DOCS.md ("mods/core/wingman/headers/widgets/widget.h" section).
enum WidgetType {
    WidgetTypeButton,
    WidgetTypeTextInput,
    WidgetTypeCheckbox,
    WidgetTypeSlider,
};

/**
 * @brief Common base for interactive widgets (Button, Checkbox, Slider, TextInput).
 *
 * Holds shared position/size and the WidgetType tag; drawing is deferred to
 * each subclass's draw() override.
 */
class Widget {
    public:
        /// Position/size in the owning window's local coordinates.
        int x;
        int y;
        int width;
        int height;
        WidgetType type;
        Widget(WidgetType type) : x(0), y(0), width(0), height(0), type(type) {}
        virtual ~Widget() {}
        /// @return Whether window-local point (px, py) falls within this widget's bounds.
        bool contains(int px, int py) const {
            return px >= this->x && px < this->x + this->width &&
                   py >= this->y && py < this->y + this->height;
        }
        /// Renders the widget onto `surface` at (x, y) using border `thickness`.
        virtual void draw(Surface* surface, int thickness) const = 0;
        void *operator new(size_t size) { return malloc(size); }
        void *operator new[](size_t size) { return malloc(size); }
        void operator delete(void *p) { free(p); }
        void operator delete[](void *p) { free(p); }
};
