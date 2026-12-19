#pragma once
// Hub nav pill colours.
//
// The dock itself is inkcell::widgets::Tabs with TabsSkin::Pill (geometry,
// density ladder, sliding thumb live in the library, and are covered by its
// own tests). This header only supplies leviathan's two palettes, in the
// field order Tabs expects: shell, border, border_focus, idle, key, active_fg,
// active_bg, thumb. `border` already folds in the dock-focused state.

#include "inkcell/surface.hpp"
#include "inkcell/widgets.hpp"
#include "src/ui/theme/leviathan_theme.hpp"

namespace leviathan::ui::components {

inline inkcell::widgets::PillColors pillColors(bool dockFocused) {
    if (theme::activeVariant == theme::Variant::Neon) {
        return inkcell::widgets::PillColors{
            inkcell::Color::rgb(12, 16, 26),
            dockFocused ? inkcell::Color::rgb(90, 220, 255) : inkcell::Color::rgb(40, 56, 84),
            inkcell::Color::rgb(90, 220, 255),
            inkcell::Color::rgb(110, 124, 150),
            inkcell::Color::rgb(70, 180, 210),
            inkcell::Color::rgb(8, 14, 20),
            inkcell::Color::rgb(90, 220, 255),
            inkcell::Color::rgb(90, 220, 255),
        };
    }
    return inkcell::widgets::PillColors{
        inkcell::Color::rgb(30, 30, 34),
        dockFocused ? inkcell::Color::rgb(120, 175, 190) : inkcell::Color::rgb(62, 62, 70),
        inkcell::Color::rgb(120, 175, 190),
        inkcell::Color::rgb(125, 125, 135),
        inkcell::Color::rgb(100, 145, 158),
        inkcell::Color::rgb(18, 18, 20),
        inkcell::Color::rgb(210, 215, 220),
        inkcell::Color::rgb(160, 180, 188),
    };
}

}  // namespace leviathan::ui::components
