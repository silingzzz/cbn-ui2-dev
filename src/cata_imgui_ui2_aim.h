#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_AIM_H
#define CATA_SRC_CATA_IMGUI_UI2_AIM_H

#if defined( TILES )

#include <cstdint>
#include <string>

#include "aim_snapshot.h"

namespace ui2
{
namespace gear
{
struct container_key;
} // namespace gear

namespace aim
{

/// One inline row action. Mirrors the buttons in the row action strip.
enum class row_action : std::uint8_t {
    use,
    eat,
    wear,
    takeoff,
    drop,
};

/// PR-2A AIM-2: real backpack view plus a one-item move command.
/// The command only builds ACT_MOVE_ITEMS; all placement rules stay in the game.
void draw();

/// Development-preview entry point (the demo window button toggles this).
void toggle();
auto is_open() -> bool;
void set_open( bool open );

/// Queue one row action through the same path the inline buttons use. Returns
/// false when the row no longer resolves to a live item.
auto queue_row_action( const aim_row &row, row_action action ) -> bool;

/// Queue "move into container" for a structural target from
/// ui2::gear::container_targets(). The target is re-resolved when applied.
auto queue_container_action( const aim_row &row, const ui2::gear::container_key &container ) -> bool;

/// Last player-facing status line (queue result, refusal reason, completion).
auto status_text() -> std::string;

/// Screen-space rectangles recorded by the last drawn frame for the footer
/// status line. `panel` is the whole AIM window, `clip` is the window's content
/// clip rectangle and `text` is the status text's own item rect. Test telemetry:
/// the footer used to be laid out below a fill-height child and the 560 px
/// panel clipped it, so a regression can assert the text is really inside both.
struct aim_status_geometry {
    bool valid = false;
    aim_rect panel;
    aim_rect clip;
    aim_rect text;
};
auto status_geometry() -> aim_status_geometry;

/// Stable row key of the current selection, empty when nothing is selected.
/// Test/telemetry hook: lets a regression assert that an inline action kept
/// the same instance selected instead of falling back to the old key.
auto selected_key() -> std::string;

/// Index of the selected snapshot row, -1 when nothing is selected. Same
/// telemetry role as `selected_key()`.
auto selected_index() -> int;

/// Select snapshot row `index` through the list's own path, recording its
/// key and carried-selection anchor. The draw calls the same function from its
/// click / keyboard handlers, so tests can drive selection without a frame.
void select_row( const aim_snapshot &snap, int index );

/// Re-run the per-frame identity check of the selected row against `snap` and
/// adopt, migrate or clear it. `draw()` calls this once per frame; exposing it
/// lets a test assert the clearing path (including the ambiguous refusal)
/// without laying out a window.
void revalidate_selection( const aim_snapshot &snap );

/// True when the panel queued the legacy inventory fallback.
bool has_deferred_action();

/// Run the queued legacy inventory fallback from game::handle_action().
bool take_deferred_action();

/// Restore the overlay once a submitted activity finished (the overlay is
/// hidden while the map shows the activity progress bar).
auto poll_activity_hold() -> bool;

/// Clear queued actions and the selection across saves/new games.
void reset_session();

/// One list-navigation request queued at the SDL event layer. Movement is
/// applied on the next draw against the freshly filtered row list, so a key
/// press is never lost just because it was released between overlay frames.
struct aim_nav_request {
    int delta = 0;
    bool to_home = false;
    bool to_end = false;
    auto is_empty() const -> bool { return delta == 0 && !to_home && !to_end; }
};

/// One list movement a raw SDL keycode can request.
enum class aim_nav_action : int {
    none,
    up,
    down,
    page_up,
    page_down,
    home,
    end
};

/// Resolve a raw SDL keycode to a list action. Arrows and the numpad equivalents
/// are always accepted; any other key is resolved through the game's UILIST
/// UP/DOWN/PAGE_UP/PAGE_DOWN bindings, so a rebind keeps working.
auto aim_nav_action_for_key( int sdl_key ) -> aim_nav_action;

/// Queue one navigation key for the AIM list. Up/Down/PageUp/PageDown/Home/End
/// and their numpad equivalents are consumed so they can never reach the paused
/// game as movement. Returns false (and queues nothing) when the panel is
/// closed, a text field owns the key, or an ImGui popup is open.
auto handle_key( int sdl_key, bool text_input ) -> bool;

/// Consume the accumulated navigation request. draw() calls this once per
/// frame; tests use it to assert what the event layer captured.
auto take_nav_request() -> aim_nav_request;

/// Queue one left-button event captured at the SDL event layer, already in the
/// draw space the list is laid out in. Exactly one frame consumes the buffer:
/// the draw takes it when the list was laid out, and every non-drawing frame
/// calls `discard_pending_clicks()` instead, so a click never crosses a frame
/// boundary. This keeps a press and release that both arrive between two overlay
/// frames from being lost, while a click made over a collapsed or protected
/// panel is dropped instead of replayed in a batch later.
void queue_mouse_button( bool down, float x, float y );

/// Drop the clicks captured for a frame that does not draw the list and forget
/// any half-click remembered earlier. Called from the frame loop for resume /
/// protection frames and for any frame where the overlay is not drawn; the
/// aim draw calls it itself when its window is collapsed.
void discard_pending_clicks();

} // namespace aim
} // namespace ui2

#endif // TILES

#endif // CATA_SRC_CATA_IMGUI_UI2_AIM_H
