#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_WORLD_H
#define CATA_SRC_CATA_IMGUI_UI2_WORLD_H

#if defined( TILES )

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "coordinates.h"

namespace ui2
{
namespace world
{

/// The first world-interaction slice: select a map tile, inspect it, then run
/// one of a deliberately small set of actions through the existing game code.
enum class action_kind {
    none,
    examine,
    pickup,
    open,
    close,
    walk_to,
    unlock,
    move_up,
    move_down,
    butcher,
    pickup_all,
    talk_trade,
    control_vehicle,
    fire,
};

struct request {
    action_kind kind = action_kind::none;
    tripoint_bub_ms target;
};

struct layout_rect {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    auto valid() const -> bool;
    auto intersects( const layout_rect &other ) const -> bool;
};

/// Geometry captured from the last drawn frame so tests can verify 1920x1080
/// and 1366x768 layout bounds without guessing widget positions.
struct panel_layout {
    layout_rect panel;
    layout_rect body;
    layout_rect actions;
    layout_rect keybar;
};

/// Single-source tile action record shared by the hover directory, the 5
/// dynamic action buttons in the panel, and the right-click context menu.
struct tile_action_item {
    action_kind kind = action_kind::none;
    std::string action_id;
    std::string label;
    std::string key_label;
    bool enabled = false;
    std::string reason;
    auto operator==( const tile_action_item & ) const -> bool = default;
};

/// One action entry recorded from the last drawn right-click menu frame.
struct context_menu_item_state {
    action_kind kind = action_kind::none;
    std::string action_id;
    std::string label;
    std::string key_label;
    bool enabled = false;
    std::string reason;
    layout_rect rect;
};

/// Right-click context menu telemetry from the last drawn frame.
struct world_context_menu_state {
    bool valid = false;
    bool open = false;
    int cursor = -1;
    layout_rect window;
    std::vector<context_menu_item_state> items;
    bool cancel_visible = false;
    layout_rect cancel_rect;
};

/// Groups keep the key bar and F1 table order fixed (navigation, tile actions,
/// context menu, panel).
enum class key_group : std::uint8_t {
    nav = 0,
    action = 1,
    menu = 2,
    panel = 3,
};

/// One key this companion panel really handles. The catalog is the single
/// record the key bar, the F1 table and handle_key() all read.
enum class key_id : std::uint8_t {
    move_up,
    move_down,
    move_left,
    move_right,
    level_down,
    level_up,
    act_examine,
    act_pickup,
    act_open,
    act_close,
    act_walk_to,
    menu_up,
    menu_down,
    menu_confirm,
    help_keys,
    dismiss,
    hide_overlay,
    /// The F1 table's last row. It is not a key: it opens the shared legacy
    /// global keybindings screen, so the bar and dispatch never own it.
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

/// What the bar shows this frame. Every flag mirrors a dispatch predicate so
/// the bar only advertises keys the same frame really handles.
struct keybar_context {
    bool world_ready = false;
    bool has_selection = false;
    bool has_hover = false;
    bool has_result = false;
    bool context_menu_open = false;
    bool help_open = false;
};

enum class key_effect : int {
    none = 0,
    move_selection,
    tile_action,
    menu_nav,
    menu_activate,
    help,
    dismiss,
    /// Consumed by the overlay layer (F10) before the panel dispatch sees it.
    overlay,
};

/// Whether the world inspector owns this frame. While open, the shell keeps
/// the platform console but the map remains mouse-interactive outside the
/// panel rectangle.
auto is_open() -> bool;
void set_open( bool open );

/// Whether the given screen-space point lies over the world panel rectangle.
/// Used by the event router while the panel is non-modal over the map.
auto mouse_over_panel( float x, float y ) -> bool;

/// Map-side hooks called from game::handle_mouseview().
void set_hover( const tripoint_bub_ms &pos );
void clear_hover();
void on_left_click( const tripoint_bub_ms &pos );
void on_right_click( const tripoint_bub_ms &pos );
/// F10 hides the whole overlay: collapse the world popup layers and drop any
/// mouse capture they owned without discarding the panel's logical open state.
void on_overlay_hidden();

/// Handles Escape before the shell closes the panel. Unwinds F1 help table ->
/// right-click menu -> selection -> status message without dropping tile
/// selection while closing F1 or the menu. Returns false when no inner layer
/// remains.
auto handle_escape() -> bool;

/// Handles world-panel keyboard shortcuts at the SDL event layer. The game
/// also polls the keyboard, so consuming the event here is what keeps
/// navigation, E/G/O/C/W, F1, context-menu keys and Esc from leaking.
auto handle_key( int sdl_key, bool shift ) -> bool;

/// Draw the inspection panel.  Called from ui2::draw().
void draw();

/// Draw the current hover/selection highlight before the map is rendered.
void highlight_tile();

/// Deferred action consumed by game::handle_action().
auto has_request() -> bool;
auto take_request( request &out ) -> bool;
void set_result( const std::string &text, bool error );

/// Clear world-session coordinates, selection, and notices across saves.
void reset_session();

/// Single-source tile action catalog shared by hover readout, inline action
/// buttons, left-click default action and right-click context menu.
auto world_tile_action_catalog( const tripoint_bub_ms &pos ) -> std::vector<tile_action_item>;
auto tile_actions_for( const tripoint_bub_ms &pos ) -> std::vector<tile_action_item>;
/// First enabled action the shared catalog selects for a plain left click.
auto default_action_for( const tripoint_bub_ms &pos ) -> action_kind;
auto inline_actions_for_test() -> std::vector<tile_action_item>;
auto hover_actions_for_test() -> std::vector<tile_action_item>;
auto context_menu_open() -> bool;
auto context_menu_state_for_test() -> const world_context_menu_state &; // *NOPAD*
auto selected_tile() -> std::optional<tripoint_bub_ms>;
auto hovered_tile() -> std::optional<tripoint_bub_ms>;
auto last_result() -> std::string;

/// Preferred companion panel rectangle clamped to the live draw space.
auto preferred_panel_rect( float display_w, float display_h, float font_scale = 1.0f )
-> layout_rect;
auto last_layout() -> panel_layout;

/// Single-source key catalog shared by the keybar, F1 table and handle_key().
auto key_catalog() -> std::vector<key_entry>;
auto key_table_entries() -> std::vector<key_entry>;
auto key_handles( key_id id, const keybar_context &context ) -> bool;
auto key_dispatch_effect( key_id id, const keybar_context &context ) -> key_effect;
auto keybar_entries( const keybar_context &context ) -> std::vector<key_entry>;
auto keybar_text( const keybar_context &context ) -> std::string;
auto keybar_context_now() -> keybar_context;
auto key_for_key( int sdl_key, bool shift, const keybar_context &context )
-> std::optional<key_id>;
auto keybar_shown_text() -> std::string;
auto keys_help_open() -> bool;

auto key_table_all_bindings() -> key_entry;
auto activate_key_table_all_bindings() -> void;
auto all_bindings_pending() -> bool;
auto reopen_key_table_after_all_bindings() -> void;

} // namespace world
} // namespace ui2

#endif // TILES

#endif // CATA_SRC_CATA_IMGUI_UI2_WORLD_H
