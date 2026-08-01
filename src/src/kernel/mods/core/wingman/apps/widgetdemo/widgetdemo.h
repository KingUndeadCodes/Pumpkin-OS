#pragma once

#include <string.h>
#include <stdlib.h>
#include <stddef.h>
#include <stdint.h>
#include "../../headers/window.h"
#include "../../headers/surface.h"
#include "../../headers/manager.h"
#include "../../headers/shapes.h"
#include "../../headers/widgets/button.h"
#include "../../headers/widgets/textinput.h"
#include "../../headers/widgets/checkbox.h"
#include "../../headers/widgets/slider.h"
#include "../../headers/cursor.h"
#include "../../headers/draw.h"
#include "../../headers/app.h"
#include "../../../../dev/serial/serial.h"
#include "../../../fontman/fontman.h"

/**
 * @brief A standalone showcase window for every Wingman widget (button, text
 * input, checkbox, toggle, slider).
 */
class WidgetDemo : public WingmanApp {
    private:
        void draw_border(void);
        void draw_background(void);
        void draw_widgets(void);
    public:
        int width;
        int height;
        int offsetX;
        int offsetY;
        int padding;
        int thickness;
        /// One instance of each widget kind on display, all owned by this WidgetDemo.
        Button* button;
        TextInput* textInput;
        /// Traditional-box-style checkbox.
        Checkbox* checkbox;
        /// Sliding-switch-style checkbox, showcasing CheckboxStyleToggle.
        Checkbox* toggle;
        Slider* slider;
        WidgetDemo(WindowManager* wm);
        ~WidgetDemo();
        /// Repaints the window in full (border, background, and every widget).
        void redraw(void);
        bool onKeyboard(char key, bool shift, bool meta, unsigned char scancode) override;
        bool onMouseEvent(int x, int y, int dx, int dy, unsigned char buttons, unsigned char pressedEdge) override;
};
