#include "./widgetdemo.h"
#include "../../../../dev/syscall/syscall.h"

#define COLOR_W 0xFFFFFFFF
#define COLOR_BG 0xFF403a39

#define WIDGETDEMO_TITLEBAR_HEIGHT 40

// Ring-1-safe replacement for serial_write_string() -- see docs/DOCS.md
// ("mods/dev/syscall/syscall.cpp -- fire-and-forget audio syscalls",
// ring-1 logging note). serial_write_string() does raw port I/O (outb),
// which ring 1's IOPL=0 blocks -- these widget callbacks run on the
// input-worker task, which is ring 1. Routes through the existing
// sys_write syscall (fd=2/serial) instead; loses the timestamp/color-coded
// Type prefix serial_write_string() normally adds, acceptable for this
// debug-only logging.
static inline void wm_log(const char* msg) {
    syscall(SYS_NR_WRITE, 2 /* fd: serial */, (uint32_t)msg, strlen(msg), 0, 0);
}

WidgetDemo::WidgetDemo(WindowManager* wm) : WingmanApp(wm) {
    this->width = 380;
    this->height = 290;
    this->offsetX = 500;
    this->offsetY = 120;
    this->padding = 10;
    this->thickness = 2;
    this->button = new Button("Click Me", 0xFF605a59, [](void* userdata) {
        (void)userdata;
        wm_log("[WidgetDemo] Button clicked\n");
    }, nullptr, 170, 55);
    this->textInput = new TextInput(64, "Type here...", 170, 105, 190, 32);
    this->checkbox = new Checkbox(CheckboxStyleBox, false, [](bool checked, void* userdata) {
        (void)userdata;
        wm_log(checked ? "[WidgetDemo] Checkbox checked\n" : "[WidgetDemo] Checkbox unchecked\n");
    }, nullptr, 170, 153);
    this->toggle = new Checkbox(CheckboxStyleToggle, false, [](bool checked, void* userdata) {
        (void)userdata;
        wm_log(checked ? "[WidgetDemo] Toggle on\n" : "[WidgetDemo] Toggle off\n");
    }, nullptr, 170, 193);
    this->slider = new Slider(0.0f, 100.0f, 50.0f, [](float value, void* userdata) {
        (void)userdata;
        char msg[48];
        sprintf(msg, "[WidgetDemo] Slider value: %d\n", (int)value);
        wm_log(msg);
    }, nullptr, 170, 233);
    this->window = new Window(width, height, offsetX, offsetY, "Widget Demo");
    this->window->titleBar.configure(WIDGETDEMO_TITLEBAR_HEIGHT, this->thickness, /*hasCloseButton=*/true, /*contentY=*/12);
    this->redraw();
    this->registerWindow();
};

WidgetDemo::~WidgetDemo() {
    delete this->button;
    delete this->textInput;
    delete this->checkbox;
    delete this->toggle;
    delete this->slider;
};

void WidgetDemo::redraw(void) {
    this->draw_border();
    this->draw_background();
    this->draw_widgets();
};

// No visible border stroke anymore -- see docs/DOCS.md ("mods/core/wingman/
// apps -- window border stroke removed, rounded corners now purely a
// background fill"). draw_border() stays as a deliberate no-op rather than
// being removed outright so redraw()'s bitmask callers don't need to change.
void WidgetDemo::draw_border(void) {};

void WidgetDemo::draw_background(void) {
    // Dark edge, then real background inset by 1px on top -- see
    // docs/DOCS.md ("mods/core/wingman/apps -- window chrome redesign") for
    // why this is two layers, not three. blendAgainstUnder=false on the
    // edge: it's the first thing drawn onto a fresh Surface, so its own
    // corner AA has nothing meaningful to blend against yet -- see
    // docs/DOCS.md ("mods/core/wingman/headers/shapes.h -- draw_border()'s
    // corner AA blended against the wrong color").
    draw_rounded_rect_fill(this->window->surface, 0, 0, width, height, WINGMAN_WINDOW_CORNER_RADIUS, WINGMAN_WINDOW_EDGE_COLOR, false);
    draw_rounded_rect_fill(this->window->surface, 1, 1, width - 2, height - 2, WINGMAN_WINDOW_CORNER_RADIUS - 1, COLOR_BG);
};

void WidgetDemo::draw_widgets(void) {
    surface_draw_string(this->window->surface, padding, 67, "Button:", COLOR_W, 2);
    surface_draw_string(this->window->surface, padding, 113, "Text:", COLOR_W, 2);
    surface_draw_string(this->window->surface, padding, 159, "Checkbox:", COLOR_W, 2);
    surface_draw_string(this->window->surface, padding, 199, "Toggle:", COLOR_W, 2);
    surface_draw_string(this->window->surface, padding, 239, "Slider:", COLOR_W, 2);
    this->button->draw(this->window->surface, this->thickness);
    this->textInput->draw(this->window->surface, this->thickness);
    this->checkbox->draw(this->window->surface, this->thickness);
    this->toggle->draw(this->window->surface, this->thickness);
    this->slider->draw(this->window->surface, this->thickness);
};

bool WidgetDemo::onKeyboard(char key, bool shift, bool meta, unsigned char scancode) {
    if (this->textInput->onKeyboard(key, shift, meta, scancode)) {
        this->textInput->draw(this->window->surface, this->thickness);
        return true;
    }
    return false;
};

bool WidgetDemo::onMouseEvent(int x, int y, int dx, int dy, unsigned char buttons, unsigned char pressedEdge) {
    (void)dx;
    (void)dy;
    // Runs every move, not just clicks, so plain hovering (not just clicking) updates the cursor.
    bool hoveringClickable = this->button->contains(x, y) || this->checkbox->contains(x, y) || this->toggle->contains(x, y) || this->slider->contains(x, y);
    set_cursor_id(hoveringClickable ? 2 : 0);
    // The slider needs to track drags even while the button is held past its own bounds.
    bool sliderChanged = this->slider->onMouse(x, y, buttons, pressedEdge);
    if (!(pressedEdge & 1)) {
        if (sliderChanged) this->redraw();
        return sliderChanged;
    }
    // Click inside the field focuses it; click anywhere else in the
    // window unfocuses it, same as any normal text field.
    this->textInput->focused = this->textInput->contains(x, y);
    if (this->button->contains(x, y)) {
        if (this->button->onClick != NULL) this->button->onClick(this->button->userdata);
    } else if (this->checkbox->contains(x, y)) {
        this->checkbox->click(x, y);
    } else if (this->toggle->contains(x, y)) {
        this->toggle->click(x, y);
    }
    // Full redraw, not just draw_widgets() -- the field labels have no background clear of
    // their own, so alpha-blended glyph edges would re-blend on top of themselves each click.
    this->redraw();
    return true;
};
