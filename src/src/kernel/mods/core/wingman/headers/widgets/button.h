#pragma once

#include <stdlib.h>
#include <stddef.h>
#include <stdint.h>
#include "./widget.h"

// See docs/DOCS.md ("mods/core/wingman/headers/widgets/button.h" section).
typedef void (*ButtonCallback)(void* userdata);

/**
 * @brief A clickable, labeled rectangle that fires a callback on click.
 */
class Button : public Widget {
    public:
        /// Label text; owned by this Button (copied in, freed in the destructor).
        char* message;
        uint32_t color;
        /// Fired with `userdata` when the button is clicked, or nullptr for no callback.
        ButtonCallback onClick;
        void* userdata;
        /// Constructs at (0, 0); position must be set separately before use.
        Button(const char* message, uint32_t color, ButtonCallback onClick, void* userdata);
        /// Constructs already positioned at (x, y).
        Button(const char* message, uint32_t color, ButtonCallback onClick, void* userdata, int x, int y);
        ~Button();
        void draw(Surface* surface, int thickness) const override;
};
