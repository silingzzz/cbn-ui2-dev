#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_PROMPT_H
#define CATA_SRC_CATA_IMGUI_UI2_PROMPT_H

#if defined( TILES )

#include <string>
#include <vector>

union SDL_Event;
class uilist;

namespace ui2
{
namespace prompt
{

struct confirm_request {
    std::string title;
    std::string message;
    bool default_yes = false;
};

/// Screen rectangle in ImGui draw space. Kept as plain numbers so tests and
/// the modal event router share one geometry definition without pulling ImGui
/// into this header.
struct modal_rect {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    auto contains( float px, float py ) const -> bool {
        return px >= x && py >= y && px <= x + width && py <= y + height;
    }
};

struct confirm_geometry {
    modal_rect yes_button;
    modal_rect no_button;
};

using confirm_geometry_observer = void ( * )( const confirm_geometry & );
void set_confirm_geometry_observer_for_test( confirm_geometry_observer observer );

/// True when the UI 2.0 confirm modal may take over query_yn(). Falls back to
/// the legacy query popup whenever the ImGui runtime is absent, IMGUI_PROTOTYPE
/// is off, a legacy popup owns the overlay, or query_yn() is called from inside
/// an ImGui frame (for example a UI2 panel's draw callback).
auto should_use_ui2_confirm() -> bool;

/// Blocking confirm modal shown as an ImGui window. Returns true for yes and
/// false for no, cancellation, or Escape.
auto confirm_yn( const confirm_request &request ) -> bool;

} // namespace prompt

namespace menu
{

struct run_options {
    bool loop = true;
    int timeout = -1;
};

struct row_geometry {
    int display = 0;
    int source = -1;
    prompt::modal_rect bounds;
    bool enabled = true;
    std::string text;
};

struct menu_geometry {
    prompt::modal_rect window;
    std::vector<row_geometry> rows;
};

using menu_geometry_observer = void ( * )( const menu_geometry & );
void set_menu_geometry_observer_for_test( menu_geometry_observer observer );

/// True when the generic UI 2.0 menu may replace the legacy uilist for one
/// query() call. Any custom uilist_callback, map/canvas custom drawing, or
/// non-blocking query stays on the original ASCII path.
auto should_use_ui2_menu( const uilist &menu, const run_options &opts = {} ) -> bool;

/// Blocking UI 2.0 list modal. Returns the selected entry's retval, or
/// UILIST_CANCEL when Escape or a click outside the menu cancels it.
auto run_uilist( uilist &menu, const run_options &opts = {} ) -> int;

} // namespace menu

namespace prompt
{

/// True while a UI 2.0 confirm/menu modal owns input and drawing.
auto is_modal_active() -> bool;

/// True while the menu modal needs SDL text input for its filter field.
auto wants_text_input() -> bool;

/// Draw the active modal window. Must be called inside an ImGui frame.
void draw();

/// Route one SDL event (pointer coordinates already in draw space) to the
/// active modal. Called by cata_imgui::process_event() while a modal is active.
void handle_sdl_event( const SDL_Event &event );

} // namespace prompt
} // namespace ui2

#endif // TILES

#endif // CATA_SRC_CATA_IMGUI_UI2_PROMPT_H
