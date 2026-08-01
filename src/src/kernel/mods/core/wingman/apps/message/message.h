#ifndef ISS_MESSAGEBOX
#define ISS_MESSAGEBOX

#include <string.h>
#include <stdlib.h>
#include <stddef.h>
#include <stdint.h>
#include "../../headers/window.h"
#include "../../headers/surface.h"
#include "../../headers/manager.h"
#include "../../headers/cursor.h"
#include "../../headers/widgets/button.h"
#include "../../headers/draw.h"
#include "../../headers/shapes.h"
#include "../../headers/app.h"
#include "../../../../dev/serial/serial.h"
#include "../../../fontman/fontman.h"

enum MessageBoxType {
    DialogBoxWarning,
    DialogBoxError,
    DialogBoxInformational
};

// Fixed-size button array cap -- no dialog in this codebase needs more than 3.
#define MESSAGEBOX_MAX_BUTTONS 3

/**
 * @brief A modal-style dialog window showing a message, an icon derived from
 * MessageBoxType (or an explicit override), and up to MESSAGEBOX_MAX_BUTTONS
 * buttons.
 */
class MessageBox : public WingmanApp {
    private:
        // Explicit icon override (0-11); -1 means "derive it from dialogBoxType instead".
        int icon;
        Button** buttons;
        int buttonCount;
        int buttonCapacity;
        // Shared row geometry every button's rect is derived from.
        int buttonRowX;
        int buttonRowY;
        int buttonRowWidth;
        int buttonRowHeight;
        // Y of the divider line above the button row.
        int buttonSectionDividerY;
        void layoutButtons(void);
    public:
        enum MessageBoxType dialogBoxType;
        int width;
        int height;
        int offsetX;
        int offsetY;
        int padding;
        int thickness;
        /// Body text; owned by this MessageBox (copied in, freed in the destructor).
        char* message;
        /// `icon` selects an explicit icon override (0-11); pass -1 to derive it from `dialogBoxType` instead.
        MessageBox(WindowManager* wm, enum MessageBoxType dialogBoxType, const char* message, int icon = -1);
        /// Repaints the window. `description` is a bitmask selecting which regions (border/background/body/buttons) need repainting.
        void redraw(uint8_t description = 0b00111000);
        /// Appends a button to the row, relaying out all buttons. @return The new button's index, or -1 if already at MESSAGEBOX_MAX_BUTTONS.
        int addButton(const char* label, uint32_t color, ButtonCallback onClick = NULL, void* userdata = NULL);
    private:
        void draw_border(void);
        void draw_background(void);
        void draw_body(void);
        void draw_buttons(void);
    public:
        bool onKeyboard(char key, bool shift, bool meta, unsigned char scancode) override;
        bool onMouseEvent(int x, int y, int dx, int dy, unsigned char buttons, unsigned char pressedEdge) override;
        ~MessageBox();
};

#endif
