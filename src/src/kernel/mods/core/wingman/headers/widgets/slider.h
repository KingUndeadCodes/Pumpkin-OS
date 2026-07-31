#pragma once

#include <stdlib.h>
#include <stddef.h>
#include <stdint.h>
#include "./widget.h"

// See docs/DOCS.md ("mods/core/wingman/widgets/slider.cpp" section).
typedef void (*SliderCallback)(float value, void* userdata);

/**
 * @brief A draggable widget selecting a float value in [min, max], firing a
 * callback as the value changes.
 */
class Slider : public Widget {
    public:
        float min;
        float max;
        float value;
        /// Whether the thumb is currently being dragged (button held since a press inside it).
        bool dragging;
        /// Fired with the new `value` and `userdata` as it changes, or nullptr for no callback.
        SliderCallback onChange;
        void* userdata;
        /// Constructs at (0, 0); position must be set separately before use.
        Slider(float min, float max, float initialValue, SliderCallback onChange = NULL, void* userdata = NULL);
        /// Constructs already positioned at (x, y).
        Slider(float min, float max, float initialValue, SliderCallback onChange, void* userdata, int x, int y);
        void draw(Surface* surface, int thickness) const override;
        // See docs/DOCS.md ("mods/core/wingman/widgets/slider.cpp" section) for why this must run on every mouse event, not just clicks.
        /// Updates `dragging`/`value` from a mouse packet. @return Whether `value` changed.
        bool onMouse(int px, int py, unsigned char buttons, unsigned char pressedEdge);
};
