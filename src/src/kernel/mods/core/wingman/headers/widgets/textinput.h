#pragma once

#include <stdlib.h>
#include <stddef.h>
#include <stdint.h>
#include "./widget.h"

// See docs/DOCS.md ("mods/core/wingman/widgets/textinput.cpp" section).
/**
 * @brief A single-line editable text field with an optional placeholder and
 * a fixed-capacity character buffer.
 */
class TextInput : public Widget {
    public:
        /// Fixed-capacity (maxLength + 1) backing store for the current text.
        char* buffer;
        int maxLength;
        /// Current number of characters in `buffer`, not counting the terminator.
        int length;
        /// Shown in place of `buffer` when empty, or nullptr for none.
        char* placeholder;
        /// Whether this field currently owns keyboard focus; set by the owning app, not by this class.
        bool focused;
        /// Constructs at (0, 0) with default size; position/size must be set separately before use.
        TextInput(int maxLength, const char* placeholder = NULL);
        /// Constructs already positioned at (x, y) with a default size.
        TextInput(int maxLength, const char* placeholder, int x, int y);
        /// Constructs already positioned and sized.
        TextInput(int maxLength, const char* placeholder, int x, int y, int width, int height);
        ~TextInput();
        void draw(Surface* surface, int thickness) const override;
        // Returns true if this consumed the key. Only meaningful while
        // `focused` is true -- the caller decides who's focused and
        // whether to call this at all.
        bool onKeyboard(char key, bool shift, bool meta, unsigned char scancode);
};
