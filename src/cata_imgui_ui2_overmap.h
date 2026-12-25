#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_OVERMAP_H
#define CATA_SRC_CATA_IMGUI_UI2_OVERMAP_H

#if defined( TILES )

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "coordinates.h"

namespace ui2
{
namespace omap
{

struct layout_rect {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;

    auto valid() const -> bool { return width > 0.0f && height > 0.0f; }
    auto contains( float px, float py ) const -> bool {
        return valid() && px >= x && py >= y && px <= x + width && py <= y + height;
    }
    auto intersects( const layout_rect &other ) const -> bool {
        return valid() && other.valid() &&
               x < other.x + other.width && other.x < x + width &&
               y < other.y + other.height && other.y < y + height;
    }
};

struct overlay_layout {
    layout_rect keybar;
    layout_rect help_button;
    layout_rect context_menu;
    layout_rect help_modal;
};

/// Result of a left-click on the overmap canvas.
enum class click_outcome : std::uint8_t {
    select_tile = 0,
    double_click_travel = 1,
};

struct click_input {
    tripoint_abs_omt cursor;
    point rel_offset;
    std::optional<point> screen_pos;
    std::uint64_t timestamp_ms = 0;
    std::uint64_t threshold_ms = 350;
    int pixel_tolerance = 12;
};

struct click_decision {
    click_outcome outcome = click_outcome::select_tile;
    tripoint_abs_omt target;
};

/// Deterministic left-click / double-click tracker. Because clicking an
/// off-center overmap tile recenters the map on that tile, a fast double-click
/// without moving the pointer delivers the same screen position twice (even
/// with tiny pointer jitter across tile cell boundaries); tracking target,
/// screen position with pixel tolerance, and relative offset detects both
/// off-center and centered double-clicks without overshooting the cursor.
struct click_tracker {
    bool has_last = false;
    tripoint_abs_omt last_target;
    point last_rel_offset;
    std::optional<point> last_screen_pos;
    std::uint64_t last_timestamp_ms = 0;
    std::uint64_t last_threshold_ms = 350;

    auto record_click( const click_input &input ) -> click_decision;
    auto is_within_window( std::uint64_t now_ms ) const -> bool;
    auto reset() -> void;
};

/// Result of a mouse wheel gesture over the overmap canvas.
enum class wheel_action : std::uint8_t {
    none = 0,
    zoom_in,
    zoom_out,
    level_up,
    level_down,
};

struct wheel_options {
    float delta_y = 0.0f;
    bool shift = false;
    bool can_zoom = false;
};

auto resolve_wheel_action( const wheel_options &opts ) -> wheel_action;

/// Actions queued by the UI2 overmap layer and executed in overmap_ui::display().
enum class context_action : std::uint8_t {
    none = 0,
    auto_travel,
    edit_note,
    delete_note,
    toggle_waypoint,
    toggle_explored,
    center_player,
    zoom_in,
    zoom_out,
    level_up,
    level_down,
    open_all_bindings,
};

/// Snapshot of overmap tile facts used to build the context menu from a single
/// source of truth shared by UI rendering and automated tests.
struct tile_context_facts {
    tripoint_abs_omt target;
    tripoint_abs_omt origin;
    bool seen = false;
    bool at_player = false;
    bool driving = false;
    bool vehicle_can_move = true;
    bool has_travel_path = false;
    bool has_note = false;
    bool is_explored = false;
    bool has_custom_waypoint = false;
    bool waypoint_at_target = false;
};

struct context_menu_item {
    context_action action = context_action::none;
    std::string action_id;
    std::string label;
    std::string key_label;
    bool enabled = false;
    std::string reason;
    auto operator==( const context_menu_item & ) const -> bool = default;
};

struct context_menu_item_state {
    context_action action = context_action::none;
    std::string action_id;
    std::string label;
    std::string key_label;
    bool enabled = false;
    std::string reason;
    layout_rect rect;
};

struct context_menu_state {
    bool valid = false;
    bool open = false;
    int cursor = -1;
    tripoint_abs_omt target;
    layout_rect window;
    std::vector<context_menu_item_state> items;
    bool cancel_visible = false;
    layout_rect cancel_rect;
};

enum class key_group : std::uint8_t {
    mouse = 0,
    nav = 1,
    notes = 2,
    menu = 3,
    panel = 4,
};

enum class key_id : std::uint8_t {
    mouse_select,
    mouse_travel,
    mouse_menu,
    mouse_wheel,
    nav_pan,
    nav_levels,
    nav_zoom,
    nav_center,
    nav_travel,
    nav_search,
    note_edit,
    note_delete,
    note_list,
    note_waypoint,
    menu_up,
    menu_down,
    menu_confirm,
    help_keys,
    dismiss,
    /// Always the last row of the F1 key table: opens the native keybindings
    /// screen and restores F1 when dismissed.
    all_bindings,
};

struct key_entry {
    key_id id = key_id::dismiss;
    key_group group = key_group::panel;
    std::string label;
    std::string action;
    std::string bar_action;
    int sdl_key = 0;
    bool require_shift = false;
    std::string hint;
    auto operator==( const key_entry & ) const -> bool = default;
};

struct keybar_context {
    bool context_menu_open = false;
    bool help_open = false;
    bool can_zoom = false;
};

enum class key_effect : int {
    none = 0,
    menu_nav,
    menu_activate,
    help,
    dismiss,
};

struct pending_request {
    context_action action = context_action::none;
    tripoint_abs_omt target;
};

/// True when the UI2 overmap layer is permitted to run: ImGui runtime is
/// initialized and IMGUI_PROTOTYPE is enabled.
auto should_enable() -> bool;

/// True while an overmap display session has an active, unsuspended UI2 layer.
auto is_active() -> bool;

/// True while an inner modal/popup (context menu or F1 key table) owns keys
/// and text input over the overmap.
auto blocks_world_input() -> bool;

/// True while native ImGui keyboard nav may run (enabled for F1 key table).
auto native_nav_allowed() -> bool;

/// True when the pointer lies over an interactive overmap UI2 surface (modal,
/// context menu, or bottom keybar).
auto wants_mouse( float x, float y ) -> bool;

/// RAII scope owned by overmap_ui::display(). No-op when should_enable() is false.
struct session_scope {
    explicit session_scope( bool can_zoom );
    ~session_scope();
    session_scope( const session_scope & ) = delete;
    auto operator=( const session_scope & ) -> session_scope & = delete;

    auto active() const -> bool { return active_; }

private:
    bool active_ = false;
};

/// Temporarily hides and pauses the overmap UI2 layer while a nested legacy
/// popup (note editor, search box, query_yn, notes list, keybindings screen)
/// owns the screen.
struct suspend_scope {
    suspend_scope();
    ~suspend_scope();
    suspend_scope( const suspend_scope & ) = delete;
    auto operator=( const suspend_scope & ) -> suspend_scope & = delete;
};

/// Collect live overmap tile facts from ACTIVE_OVERMAP_BUFFER and get_avatar().
/// Implemented in overmap_ui.cpp to share exact pathfinding rules.
auto collect_tile_context_facts( const tripoint_abs_omt &target,
                                 const tripoint_abs_omt &origin ) -> tile_context_facts;

/// Build the single-source context menu item list from tile facts.
auto build_context_menu_items( const tile_context_facts &facts )
-> std::vector<context_menu_item>;

/// Open the right-click context menu for a target tile.
struct open_menu_options {
    tile_context_facts facts;
    float screen_x = 0.0f;
    float screen_y = 0.0f;
    bool use_live_mouse = true;
};
auto open_context_menu( const open_menu_options &opts ) -> void;
auto close_context_menu() -> void;
auto context_menu_open() -> bool;

/// Open or close the F1 key table modal.
auto set_help_open( bool open ) -> void;
auto keys_help_open() -> bool;

/// Record a left-click on the overmap through the session click tracker.
auto record_left_click( const click_input &input ) -> click_decision;
auto is_click_window_active( std::uint64_t now_ms ) -> bool;
auto reset_click_tracker() -> void;

/// Sync overmap cursor/zoom metadata for rendering and wheel resolution.
auto set_can_zoom( bool can_zoom ) -> void;

/// Layered Escape: F1 key table -> context menu -> false (let overmap quit).
auto handle_escape() -> bool;

/// Event-layer keyboard dispatch while the overmap UI2 layer is active.
struct key_event_options {
    int sdl_key = 0;
    bool shift = false;
};
auto handle_key( const key_event_options &opts ) -> bool;

/// Event-layer mouse button routing while the overmap UI2 layer is active.
struct mouse_button_options {
    bool down = false;
    int button = 0;
    float x = 0.0f;
    float y = 0.0f;
};
auto handle_mouse_button( const mouse_button_options &opts ) -> bool;

/// Event-layer wheel routing while the overmap UI2 layer is active.
struct mouse_wheel_options {
    float delta_y = 0.0f;
    bool shift = false;
    float x = 0.0f;
    float y = 0.0f;
};
auto handle_mouse_wheel( const mouse_wheel_options &opts ) -> bool;

/// Queue / consume deferred actions triggered by the overmap UI2 layer.
auto has_pending_request() -> bool;
auto take_pending_request( pending_request &out ) -> bool;

/// Reopen the F1 key table after returning from the native keybindings screen.
auto reopen_key_table_after_all_bindings() -> void;

/// Draw the overmap UI2 overlay (bottom 0-step keybar, context menu, F1 table).
auto draw() -> void;

/// Single-source key catalog shared by the 0-step keybar, F1 table, and dispatch.
auto key_catalog() -> std::vector<key_entry>;
auto key_table_entries() -> std::vector<key_entry>;
auto key_handles( key_id id, const keybar_context &context ) -> bool;
auto key_dispatch_effect( key_id id, const keybar_context &context ) -> key_effect;
auto keybar_entries( const keybar_context &context ) -> std::vector<key_entry>;
auto keybar_text( const keybar_context &context ) -> std::string;
auto keybar_context_now() -> keybar_context;
auto key_for_key( int sdl_key, bool shift, const keybar_context &context )
-> std::optional<key_id>;
auto key_table_all_bindings() -> key_entry;
auto activate_key_table_all_bindings() -> void;

/// Read-only inspection helpers for tests.
auto keybar_shown_text() -> std::string;
auto last_layout() -> overlay_layout;
auto context_menu_state_for_test() -> const context_menu_state &; // *NOPAD*
auto reset_for_test() -> void;

} // namespace omap
} // namespace ui2

#endif // TILES

#endif // CATA_SRC_CATA_IMGUI_UI2_OVERMAP_H
