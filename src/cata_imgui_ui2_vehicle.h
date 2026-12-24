#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_VEHICLE_H
#define CATA_SRC_CATA_IMGUI_UI2_VEHICLE_H

#if defined( TILES )

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

class vehicle;

namespace ui2
{
namespace veh
{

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

/// Geometry captured from the last drawn frame so tests can verify 1920x1080
/// and 1366x768 layout bounds without guessing widget positions.
struct panel_layout {
    layout_rect panel;
    layout_rect damaged_checkbox;
    layout_rect filter;
    layout_rect clear_filter;
    layout_rect vehicle_list;
    layout_rect detail;
    layout_rect summary;
    layout_rect features;
    layout_rect part_list;
    layout_rect part_footer;
    layout_rect locate_button;
    layout_rect keybar;
};

/// One nearby vehicle projected into the shared ui2::list model.
struct vehicle_row {
    std::string name;
    int damaged_parts = 0;
    auto operator==( const vehicle_row & ) const -> bool = default;
};

/// One vehicle part projected into the shared ui2::list model.
struct part_row {
    int part_index = -1;
    std::string name;
    int hp = 0;
    int max_hp = 0;
    bool broken = false;
    bool damaged = false;
    auto operator==( const part_row & ) const -> bool = default;
};

/// One of the 7 quick-toggle vehicle electrical/appliance switches.
struct feature_entry {
    std::string label;
    std::string flag;
    bool enabled = false;
    auto operator==( const feature_entry & ) const -> bool = default;
};

/// Screen-space rectangle of one quick-toggle button from the last drawn
/// frame. Exposed so real-event tests can click the same pixel the game draws.
struct feature_button_rect {
    std::string flag;
    layout_rect rect;
};

enum class deferred_kind : std::uint8_t {
    none = 0,
    interact,
    controls,
    toggle_feature,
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
    feature_prev,
    feature_next,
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
/// skipped automatically.
enum class focus_slot : std::uint8_t {
    damaged_only = 0,
    filter = 1,
    clear_filter = 2,
    vehicle_list = 3,
    full_interact = 4,
    controls = 5,
    features = 6,
    cargo_toggle = 7,
    part_list = 8,
    locate_part = 9,
};

/// What the bar shows this frame. Every flag mirrors a dispatch predicate, so
/// the bar only advertises keys the same frame really handles.
struct keybar_context {
    bool has_vehicles = false;
    bool has_selected_vehicle = false;
    bool has_parts = false;
    bool has_selected_part = false;
    bool has_filter_text = false;
    bool can_controls = false;
    bool has_features = false;
    bool filter_focused = false;
    bool help_open = false;
    focus_slot focus = focus_slot::vehicle_list;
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
auto toggle() -> void;
auto set_open( bool open ) -> void;
auto reset_session() -> void;
auto draw() -> void;
auto has_deferred_action() -> bool;
auto take_deferred_action() -> bool;
auto pending_deferred_kind() -> deferred_kind;
auto clear_deferred_action_for_test() -> void;

// Read-only query & interactive control helpers exposed for UI and Catch2 tests.
struct cargo_entry {
    int part_index = -1;
    std::string part_name;
    int item_count = 0;
    int volume_ml = 0;
    int capacity_ml = 0;
    std::vector<std::string> item_names;
};

auto collect_nearby_vehicles() -> std::vector<vehicle *>;
auto collect_cargo_summary( const ::vehicle &v ) -> std::vector<cargo_entry>;
auto count_damaged_parts( const ::vehicle &v ) -> int;
auto has_feature( const ::vehicle &v, const std::string &feature ) -> bool;
auto is_feature_enabled( const ::vehicle &v, const std::string &feature ) -> bool;
auto toggle_feature( ::vehicle &v, const std::string &feature ) -> bool;
auto set_damaged_only( bool damaged_only ) -> void;
auto damaged_only() -> bool;

/// Pure filter helper over part rows through ui2::list::filtered_indices.
auto visible_part_indices( const std::vector<part_row> &rows, bool only_damaged,
                           const std::string &query ) -> std::vector<int>;

/// Filter text hooks for deterministic tests without queuing SDL text events.
auto set_filter_for_test( const std::string &query ) -> void;
auto filter_text() -> std::string;

/// Live vehicle and part list queries (in display order through ui2::list).
auto visible_vehicle_names() -> std::vector<std::string>;
auto selected_vehicle_index() -> int;
auto selected_vehicle_name() -> std::string;
auto visible_part_rows() -> std::vector<part_row>;
auto selected_part_display_index() -> int;
auto selected_part_index() -> int;
auto selected_part_name() -> std::string;
auto empty_parts_text() -> std::string;

/// Available quick-toggle features on the selected vehicle (in fixed order of 7).
auto available_features() -> std::vector<feature_entry>;
auto focused_feature_index() -> int;
auto cargo_section_open() -> bool;
auto set_cargo_section_open_for_test( bool open ) -> void;

/// Preferred window size clamped to the live draw space (1920x1080 & 1366x768).
auto preferred_panel_size( float display_w, float display_h, float font_scale = 1.0f )
-> panel_size;
auto last_layout() -> panel_layout;
auto feature_button_rects_for_test() -> const std::vector<feature_button_rect> &; // *NOPAD*

/// Viewport page start and scroll positions for state-preservation tests.
auto vehicle_list_page_start() -> int;
auto vehicle_list_scroll_y() -> float;
auto part_list_page_start() -> int;
auto part_list_scroll_y() -> float;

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
auto focus_order() -> std::vector<focus_slot>;
auto focus_enabled( focus_slot slot, const keybar_context &context ) -> bool;
auto cycle_focus( focus_slot current, bool backwards, const keybar_context &context )
-> focus_slot;
auto keybar_shown_text() -> std::string;
auto keys_help_open() -> bool;
auto focus_ring_visible() -> bool;
auto focused_slot() -> focus_slot;

auto key_table_all_bindings() -> key_entry;
auto activate_key_table_all_bindings() -> void;
auto all_bindings_pending() -> bool;
auto reopen_key_table_after_all_bindings() -> void;

/// Event-layer routing. Returns true when the panel owns the event.
auto handle_key( int sdl_key, bool shift, bool num_lock ) -> bool;

} // namespace veh
} // namespace ui2

#endif // TILES

#endif // CATA_SRC_CATA_IMGUI_UI2_VEHICLE_H
