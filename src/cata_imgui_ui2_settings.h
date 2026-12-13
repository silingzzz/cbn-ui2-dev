#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_SETTINGS_H
#define CATA_SRC_CATA_IMGUI_UI2_SETTINGS_H

#if defined( TILES )

#include <string>

namespace ui2
{
namespace settings
{

/// Where the overlay was opened from. Both entries call one `open()` and read
/// one option store, so the value only feeds the trace line and keeps a
/// regression from proving a second state exists.
enum class entry : unsigned char {
    shell,
    aim_key_table,
};

/// Open the settings overlay. Idempotent: the state is one flag, not a stack,
/// so the F10 shell entry and the panel's F1 table always show the same values.
void open( entry from );

auto is_open() -> bool;
void set_open( bool open );
void close();

/// One Escape press against the settings layer. Returns true when the key closed
/// this overlay; a focused text field keeps the key like every other layer.
auto handle_escape( bool text_input ) -> bool;

/// The three settings. All of them read and write `options_manager`, so the two
/// entry points cannot drift apart: there is no second copy of either value.
auto ui2_enabled() -> bool;
void set_ui2_enabled( bool enabled );

/// The font/line scale in percent, taken from UI2_FONT_SCALE. Only the option's
/// own three values are meaningful; anything else reads as 100.
auto font_scale_percent() -> int;
/// Write one step of UI2_FONT_SCALE and re-apply it to the live ImGui style, so
/// the change lands on the next frame instead of the next start.
void set_font_scale_percent( int percent );

auto keybar_visible() -> bool;
void set_keybar_visible( bool visible );

/// The message printed while UI2 is switched off. It names the native re-entry
/// path (options -> graphics -> IMGUI_PROTOTYPE) and says the change restarts.
auto ui2_disabled_hint() -> std::string;

/// Test hook: skip the options.json write so a regression can exercise the
/// setters without touching the player's configuration file.
void set_persist_for_test( bool persist );

/// Rectangle the overlay's window occupied in the last drawn frame. The overlay
/// is sized from the display and the live font scale, so a regression can assert
/// it is fully on screen at 1366x768 and 1920x1080 without a renderer.
struct overlay_rect {
    bool valid = false;
    /// The content is taller than the window, so the last line needs a scroll
    /// instead of being visible at once.
    bool clipped = false;
    float x0 = 0.0f;
    float y0 = 0.0f;
    float x1 = 0.0f;
    float y1 = 0.0f;
};
auto overlay_geometry() -> overlay_rect;

void draw();

/// Close the overlay; the option values it edits are not session state.
void reset_session();

} // namespace settings
} // namespace ui2

#endif // TILES

#endif // CATA_SRC_CATA_IMGUI_UI2_SETTINGS_H
