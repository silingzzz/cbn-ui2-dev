#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_PICKUP_H
#define CATA_SRC_CATA_IMGUI_UI2_PICKUP_H

#if defined( TILES )

#include <cstddef>
#include <list>
#include <optional>
#include <string>
#include <vector>

#include "cata_imgui_ui2_list.h"
#include "item_stack.h"
#include "pickup_menu.h"

struct input_event;

class item;

namespace ui2
{
namespace pickup_panel
{

/// What one key, click or button asks the panel to do. `changed` means the
/// model or viewport moved; the other kinds need work outside the ImGui frame.
enum class effect : int {
    none = 0,
    changed,
    confirm,
    cancel,
    help,
    filter,
    two_char,
    direct_wear,
    direct_wield,
};

/// Everything the panel needs to open on a set of rows.
struct open_options {
    std::vector<std::list<item_stack::iterator>> rows;
    pickup::pickup_source source = pickup::pickup_source::ground;
    int rows_per_page = 9;
    std::optional<tripoint_bub_ms> starting_pos;
};

/// Everything the panel renders. It is pure state: no ImGui calls, so the key
/// dispatch and the row/selection rules are testable without a frame.
struct panel_state {
    explicit panel_state( open_options options );

    pickup::pickup_menu_model model;
    ui2::list::viewport viewport;
    /// Display position -> true row index, exactly like the legacy `matches`.
    std::vector<int> matches;
    std::string filter;
    /// Item description scroll offset, legacy `iScrollPos`.
    int scroll = 0;
    std::optional<tripoint_bub_ms> starting_pos;
};

/// True when the ImGui overlay is initialized and can host the panel.
auto available() -> bool;

/// Test seam: force availability so both the panel and the legacy fallback can
/// be exercised without a live ImGui context. Pass std::nullopt to restore.
void set_available_for_test( std::optional<bool> available );

/// Take over the pickup screen. Returns false when the overlay is unavailable,
/// in which case the caller keeps the legacy window. Always succeeds when the
/// overlay exists. Safe to call when the overlay is already open.
auto open( open_options options ) -> bool;

auto is_open() -> bool;
void set_open( bool open );
void close();

/// F10 hides the ImGui overlay while the map becomes playable again. Pickup
/// rows hold map iterators, so hiding must fully close the panel and discard
/// them; the next `g` captures a fresh list. Choice (a) from review.
void on_overlay_hidden();

/// Test seam: the live panel state while open, otherwise nullptr.
auto active_state() -> const panel_state *;

/// Recompute rows per page for the current terminal height, matching the
/// legacy on_screen_resize formula and clamping the page start.
auto apply_terminal_height( panel_state &state, int terminal_height ) -> void;

void reset_session();

/// Draw the panel and handle mouse widgets. Called from ui2::draw().
void draw();

/// Index into `model.rows()` of the highlighted display row, or -1.
auto selected_true_index( const panel_state &state ) -> int;

/// Apply one resolved PICKUP action. `raw_char` is `ANY_INPUT`'s first key.
auto apply_action( panel_state &state, const std::string &action, char raw_char ) -> effect;
/// Apply one typed character through the `ANY_INPUT` path.
auto apply_letter( panel_state &state, char raw_char ) -> effect;
/// Hover (`clicked == false`) or click one visible row.
auto apply_mouse_row( panel_state &state, int visible_row, bool clicked ) -> effect;
/// Apply the `` `xy `` two-letter code.
auto apply_two_chars( panel_state &state, char first, char second ) -> effect;
/// Rebuild `matches` from a filter. Returns false when nothing matched.
auto apply_filter( panel_state &state, const std::string &text ) -> bool;

/// Resolve one input event to the legacy action id (`"ANY_INPUT"` when it is
/// not bound to any of the 18 actions).
auto resolve_action( const input_event &event ) -> std::string;

/// Event-layer routing. Returns true when the panel owns the event.
auto handle_key( int sdl_key, bool shift, bool num_lock ) -> bool;
auto handle_text( const char *text ) -> bool;
auto handle_wheel( float delta ) -> bool;

/// Deferred work that must run outside the frame (legacy popups, activity).
auto has_deferred_action() -> bool;
auto take_deferred_action() -> bool;

} // namespace pickup_panel
} // namespace ui2

#endif // TILES

#endif // CATA_SRC_CATA_IMGUI_UI2_PICKUP_H
