#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_SHELL_H
#define CATA_SRC_CATA_IMGUI_UI2_SHELL_H

#if defined( TILES )

namespace ui2
{
namespace shell
{

/// One primary business panel at a time. The shell owns navigation so a closed
/// window never strands the player in a second "home page".
enum class panel {
    none,
    aim,
    gear,
    slash,
    craft,
    messages,
    zone,
    world,
    missions,
    trade,
    vehicle,
    character,
};

/// Draw the always-available console while the ImGui overlay is open.
void draw();

/// Open one panel and close every other panel.
void open( panel target );

/// Open one standalone panel directly (without showing the 10-tab shell bar)
/// and ensure the ImGui overlay is visible. Closing the panel exits the overlay.
void open_standalone( panel target );

auto is_shell_bar_visible() -> bool;
void set_shell_bar_visible( bool visible );
void reset_session();

/// Close every business panel, leave ImGui and return to the map in one step.
/// Used when a long-running activity starts and the player must see time pass.
void return_to_game();

/// Close every business panel, leaving the overlay itself open.
void close_all();

/// The panel currently visible, or none when all are closed.
auto active() -> panel;

auto any_open() -> bool;

} // namespace shell
} // namespace ui2

#endif // TILES

#endif // CATA_SRC_CATA_IMGUI_UI2_SHELL_H
