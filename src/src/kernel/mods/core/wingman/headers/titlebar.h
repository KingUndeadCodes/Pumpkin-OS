#pragma once

#include "./types.h"
#include "./surface.h"

// See docs/DOCS.md ("mods/core/wingman/headers/titlebar.h / mods/core/wingman/window.h -- TitleBar owned by Window" section).
/**
 * @brief Pure config/geometry for a Window's title bar -- no drawing code lives here.
 *
 * The band, buttons, icon, and title text are drawn by the free function
 * draw_title_bar() below, called from WindowManager::composite() rather
 * than from each app's own redraw(), so the title band stays correct
 * regardless of whether an app remembers to draw it itself.
 */
class TitleBar {
    public:
        TitleBar();
        /// Sets all geometry/config in one call; must run before the owning Window is first composited.
        void configure(
            int height,
            int thickness,
            bool hasCloseButton,
            int contentY,
            bool hasIcon = false,
            int iconId = 0,
            int iconScale = 1,
            int textScale = 2
        );
        /// @return The title band's height in pixels, as set by configure().
        int height() const;
        bool hasCloseButton() const;
        /// @return Whether window-local point (x, y) falls within the close button's hit zone.
        bool closeButtonContains(int x, int y) const;
        // Width of the whole close/minimize/maximize zone -- keeps it out of the window's draggable area.
        int closeButtonZoneWidth() const;
        /// @return Which of the close(0)/minimize(1)/maximize(2) slots window-local
        /// point (x, y) falls within, or -1 for none. See docs/DOCS.md ("mods/core/
        /// wingman/headers/titlebar.h / mods/core/wingman/window.h -- TitleBar owned
        /// by Window") for why minimize/maximize get a hover hit-test at all despite
        /// not being clickable yet.
        int buttonAt(int x, int y) const;
        /// Sets which slot (see buttonAt()) is currently hovered, or -1 for none.
        /// @return Whether this actually changed the hover state -- callers use this
        /// to decide whether the title band needs recompositing.
        bool setHoveredButton(int which);
        /// @return The slot currently hovered per the last setHoveredButton() call, or -1.
        int hoveredButton() const;
    private:
        friend void draw_title_bar(Surface* surface, int windowWidth, const TitleBar& titleBar, const char* title, bool isFocused);
    private:
        int _height = 0;
        int _thickness = 0;
        int _contentY = 0;
        int _iconId = 0;
        int _iconScale = 1;
        int _textScale = 2;
        bool _hasCloseButton = false;
        bool _hasIcon = false;
        int _hoveredButton = -1;
};

// Renders the band, buttons, icon, and title text; a friend of TitleBar so it
// can read the private fields configure() set. `isFocused` desaturates the
// traffic lights to gray when false, matching real macOS -- see docs/DOCS.md
// ("mods/core/wingman/manager.cpp -- window drop shadow, focus-only +
// dirty-rect growth fix").
void draw_title_bar(Surface* surface, int windowWidth, const TitleBar& titleBar, const char* title, bool isFocused);
