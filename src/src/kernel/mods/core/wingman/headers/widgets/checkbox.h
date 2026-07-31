#pragma once

#include <stdlib.h>
#include <stddef.h>
#include <stdint.h>
#include "./widget.h"

// See docs/DOCS.md ("mods/core/wingman/widgets/checkbox.cpp" section).
typedef void (*CheckboxCallback)(bool checked, void* userdata);

enum CheckboxStyle {
    CheckboxStyleBox,     // traditional square checkbox
    CheckboxStyleToggle,  // SwiftUI-style sliding switch
};

/**
 * @brief A toggleable widget, drawn either as a traditional box or a sliding
 * switch depending on CheckboxStyle, that fires a callback on state change.
 */
class Checkbox : public Widget {
    public:
        bool checked;
        CheckboxStyle style;
        /// Fired with the new `checked` state and `userdata` when toggled, or nullptr for no callback.
        CheckboxCallback onChange;
        void* userdata;
        /// Constructs at (0, 0); position must be set separately before use.
        Checkbox(CheckboxStyle style, bool initialChecked = false, CheckboxCallback onChange = NULL, void* userdata = NULL);
        /// Constructs already positioned at (x, y).
        Checkbox(CheckboxStyle style, bool initialChecked, CheckboxCallback onChange, void* userdata, int x, int y);
        void draw(Surface* surface, int thickness) const override;
        // Hit-tests, then toggles `checked` and fires `onChange` if hit.
        // Returns whether it was actually toggled.
        bool click(int px, int py);
};
