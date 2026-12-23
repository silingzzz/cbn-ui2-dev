#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_ZONE_H
#define CATA_SRC_CATA_IMGUI_UI2_ZONE_H

#if defined( TILES )

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "coordinates.h"

class zone_data;

namespace ui2
{
namespace zone
{

/// One zone projected into the shared list model. Source order is the zone
/// manager's order; display order is the filtered view over it.
struct zone_row {
    std::string name;
    std::string type_id;
    std::string type_name;
    bool enabled = false;
    auto operator==( const zone_row & ) const -> bool = default;
};

struct panel_size {
    float width = 0.0f;
    float height = 0.0f;
};

struct layout_rect {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    auto valid() const -> bool;
    auto intersects( const layout_rect &other ) const -> bool;
};

/// Geometry captured from the last drawn frame so tests can pin the 1366x768
/// filter/new-name/list separation without guessing widget positions.
struct panel_layout {
    layout_rect panel;
    layout_rect filter;
    layout_rect new_name;
    layout_rect type_filter;
    layout_rect list;
    layout_rect detail;
    layout_rect keybar;
};

/// Groups keep the key bar's order fixed (navigation, list/focus, panel). A
/// context change only adds or removes entries inside a group.
enum class key_group : std::uint8_t {
    nav = 0,
    list = 1,
    panel = 2,
};

/// One key this panel really handles. The catalog is the single record the key
/// bar, the F1 table and the dispatch all read, so a displayed key cannot drift
/// from a handled one.
enum class key_id : std::uint8_t {
    nav_up,
    nav_down,
    page_prev,
    page_next,
    first_row,
    last_row,
    focus_next,
    activate_focus,
    help_keys,
    dismiss,
    hide_overlay,
    /// The F1 table's last row. It is not a key: it opens the shared legacy
    /// global keybindings screen, so the bar and the dispatch never own it.
    all_bindings,
};

struct key_entry {
    key_id id = key_id::dismiss;
    key_group group = key_group::panel;
    std::string label;
    std::string action;
    std::string bar_action;
    int sdl_key = 0;
    std::string hint;
    auto operator==( const key_entry & ) const -> bool = default;
};

/// Tab walks this fixed order and wraps around; unavailable controls are
/// skipped. During map frame selection only the map owns the keyboard.
enum class focus_slot : std::uint8_t {
    filter = 0,
    new_select = 1,
    new_name = 2,
    type_filter = 3,
    create_zone = 4,
    cancel_pending = 5,
    list = 6,
    rename = 7,
    toggle = 8,
    reselect = 9,
    delete_zone = 10,
};

/// What the bar shows this frame. Every flag mirrors a dispatch predicate, so
/// the bar only advertises keys the same frame really handles.
struct keybar_context {
    bool has_rows = false;
    bool pending_rect = false;
    bool has_selection = false;
    bool text_focused = false;
    bool selecting = false;
    bool confirm_open = false;
    bool help_open = false;
    focus_slot focus = focus_slot::list;
    bool type_list_open = false;
};

enum class key_effect : int {
    none = 0,
    changed,
    activate,
    help,
    dismiss,
    /// Consumed by the overlay layer (F10) before the panel dispatch sees it.
    overlay,
};

auto is_open() -> bool;
void toggle();
void set_open( bool open );
void reset_session();
void draw();
auto preferred_panel_size( float display_w, float display_h, float font_scale = 1.0f )
-> panel_size;

/// Map rectangle selection state. While selecting, the panel stays logically
/// open but draws nothing and declines every key except Escape; keyboard and
/// mouse focus belong to the map.
auto is_selecting() -> bool;
void cancel_map_select();

/// PR-5C: map rectangle selection and zone creation.
auto has_deferred_action() -> bool;
auto take_map_select_request() -> bool;
auto take_deferred_action() -> bool;
void run_map_select_flow();

/// Filter source rows by the case-insensitive substring `query` over
/// "name type_name type_id", keeping source order through ui2::list.
auto visible_indices( const std::vector<zone_row> &rows, const std::string &query )
-> std::vector<int>;

/// Replace the filter text for deterministic tests without queuing SDL text
/// events.
void set_filter_for_test( const std::string &query );
auto filter_text() -> std::string;

/// Names of the currently visible rows in display order.
auto visible_zone_names() -> std::vector<std::string>;
auto selected_zone_name() -> std::string;
auto selected_zone_index() -> int;
auto empty_state_text() -> std::string;

/// Zone type selector query and keyboard navigation hooks. The selector is the
/// same ui2::list viewport/filter/row skeleton as the zone list.
void set_type_filter_for_test( const std::string &query );
auto visible_type_names() -> std::vector<std::string>;
auto selected_type_id() -> std::string;
auto selected_type_name() -> std::string;
auto type_list_open() -> bool;
auto type_list_page_start() -> int;
auto type_list_selected_index() -> int;
void open_type_list_for_test();

/// Seed the pending rectangle for layout tests without entering the blocking
/// map selection loop.
void set_pending_rect_for_test( const tripoint_abs_ms &start, const tripoint_abs_ms &end );
auto pending_rect_open() -> bool;
auto delete_confirm_open() -> bool;
void cancel_delete_confirm();

/// Test hooks for the pending name and rename text buffers.
auto new_name_text() -> std::string;
auto rename_text() -> std::string;
void set_rename_for_test( const std::string &name );

/// Geometry of the last frame drawn by draw().
auto last_layout() -> panel_layout;

/// Y scroll of the list child in the last drawn frame.
auto list_scroll_y() -> float;
/// First visible display row of the list viewport.
auto list_page_start() -> int;

/// The panel's complete key catalog, in bar order.
auto key_catalog() -> std::vector<key_entry>;
auto key_table_entries() -> std::vector<key_entry>;
auto key_handles( key_id id, const keybar_context &context ) -> bool;
auto key_dispatch_effect( key_id id, const keybar_context &context ) -> key_effect;
auto keybar_entries( const keybar_context &context ) -> std::vector<key_entry>;
auto keybar_text( const keybar_context &context ) -> std::string;
auto keybar_context_now() -> keybar_context;
auto key_for_key( int sdl_key, bool shift, const keybar_context &context )
-> std::optional<key_id>;
auto focus_enabled( focus_slot slot, const keybar_context &context ) -> bool;
auto cycle_focus( focus_slot current, bool backwards, const keybar_context &context )
-> focus_slot;
auto keybar_shown_text() -> std::string;
auto keys_help_open() -> bool;
auto focus_ring_visible() -> bool;
auto focused_slot() -> focus_slot;

auto key_table_all_bindings() -> key_entry;
void activate_key_table_all_bindings();
auto all_bindings_pending() -> bool;
void reopen_key_table_after_all_bindings();

/// Event-layer routing. Returns true when the panel owns the event.
auto handle_key( int sdl_key, bool shift, bool num_lock ) -> bool;

} // namespace zone
} // namespace ui2

#endif // TILES
#endif // CATA_SRC_CATA_IMGUI_UI2_ZONE_H
