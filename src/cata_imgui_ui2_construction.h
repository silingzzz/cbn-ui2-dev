#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_CONSTRUCTION_H
#define CATA_SRC_CATA_IMGUI_UI2_CONSTRUCTION_H

#if defined( TILES )

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "type_id.h"

class Character;
class inventory;
struct construction;

namespace constructions
{

/// Bridge helpers defined in construction.cpp so UI2 construction stays decoupled
/// from construction.h (which has wide include fan-out).
auto place_construction_group( const construction_group_str_id &group ) -> void;
auto can_construct_nearby( const construction &con ) -> bool;
auto can_construct_group_nearby( const construction_group_str_id &group ) -> bool;
auto player_can_build_group( Character &ch, const inventory &inv,
                             const construction_group_str_id &group ) -> bool;
auto player_can_see_group( Character &ch, const construction_group_str_id &group ) -> bool;
auto has_pre_terrain_nearby( const construction &con ) -> bool;
auto construction_menu_legacy( bool blueprint ) -> std::optional<construction_id>;

} // namespace constructions

namespace ui2
{
namespace construction
{

/// Whether the construction menu should route to the UI2 panel instead of the
/// legacy ASCII menu. Pure predicate exposed for fallback tests.
auto should_use_ui2( bool option_enabled, bool runtime_initialized ) -> bool;

/// Live runtime check: true only when IMGUI_PROTOTYPE is enabled and the
/// ImGui runtime is initialized.
auto should_use_ui2() -> bool;

/// Localized tool-quality name for construction requirement display. Falls
/// back to the contextless catalog msgid when a locale catalog omits the JSON
/// "tool quality name" context, so translations still reach the panel.
auto quality_display_name( const quality_id &id ) -> std::string;

/// Localized, human-readable label for a construction `pre_flags` terrain tag
/// (e.g. "BARRICADABLE_DOOR" -> _("barricadable door")).
auto pre_flag_display_name( const std::string &flag ) -> std::string;

/// Panel lifecycle.
auto is_open() -> bool;
auto toggle() -> void;
auto set_open( bool open ) -> void;
auto reset_session() -> void;
auto draw() -> void;

/// Deferred actions drained safely from game::handle_action() outside ImGui.
auto has_deferred_action() -> bool;
auto take_deferred_action() -> bool;

/// Placement handler test seam: when set, replaces the blocking
/// place_construction_group() call inside take_deferred_action() so tests can
/// verify the full handoff and legacy_popup_scope lifecycle deterministically.
using placement_handler = std::function<auto( const construction_group_str_id & ) -> void>;
auto set_placement_handler_for_test( placement_handler handler ) -> void;

/// Pending placement group queued for the next safe drain point, if any.
auto pending_placement_group() -> std::optional<construction_group_str_id>;

/// Preferred panel size clamped to the live draw space (1920x1080 & 1366x768).
struct panel_size {
    float width = 0.0f;
    float height = 0.0f;
};
auto preferred_panel_size( float display_w, float display_h ) -> panel_size;

/// Buildability classification for a construction group or variant.
enum class build_status : std::uint8_t {
    buildable = 0,
    missing_materials,
    missing_tools,
    insufficient_skill,
    missing_terrain,
    too_dark,
};

struct group_status_info {
    build_status status = build_status::missing_terrain;
    std::string status_label;
    std::string reason;
    auto can_build() const -> bool { return status == build_status::buildable; }
};

/// Evaluate the current player's buildability and refusal reason for `group`.
auto evaluate_group_status( const construction_group_str_id &group ) -> group_status_info;

/// Category tab descriptor aligned with native construction categories plus
/// the "only buildable" quick filter tab.
enum class tab_kind : std::uint8_t {
    all = 0,
    only_buildable,
    favorite,
    category,
};

struct category_tab {
    tab_kind kind = tab_kind::all;
    construction_category_id category_id;
    std::string label;
};

auto tabs() -> std::vector<category_tab>;
auto current_tab_index() -> int;
auto select_tab( int index ) -> void;
auto select_category( const construction_category_id &cat_id ) -> bool;
auto only_buildable() -> bool;
auto set_only_buildable( bool enabled ) -> void;
auto search_text() -> std::string;
auto set_search_for_test( const std::string &query ) -> void;

/// One row displayed in the left construction list.
struct row_snapshot {
    construction_group_str_id group;
    std::string name;
    bool favorite = false;
    group_status_info status;
};

auto visible_row_count() -> int;
auto selected_row() -> int;
auto selected_group() -> std::optional<construction_group_str_id>;
auto visible_groups() -> std::vector<construction_group_str_id>;
auto row_snapshot_at( int display_row ) -> std::optional<row_snapshot>;

/// Detailed requirement breakdown shown in the right detail pane.
struct skill_requirement_entry {
    std::string name;
    int required_level = 0;
    int current_level = 0;
    bool satisfied = false;
};

struct requirement_choice_entry {
    std::string name;
    int required = 0;
    int owned = 0;
    int missing = 0;
    bool by_charges = false;
    bool satisfied = false;
};

struct requirement_group_entry {
    bool satisfied = false;
    std::vector<requirement_choice_entry> choices;
};

struct quality_requirement_entry {
    std::string name;
    int required_level = 0;
    int required_count = 0;
    int current_level = 0;
    bool satisfied = false;
};

struct stage_detail {
    int stage_number = 0;
    std::string result_name;
    std::string result_description;
    int movecost = 0;
    int bash_min = -1;
    int bash_max = -1;
    std::string pre_requirement_name;
    bool pre_requirement_met = true;
    std::vector<std::string> pre_flags;
    std::string pre_note;
    std::string time_text;
    std::vector<skill_requirement_entry> skills;
    std::vector<quality_requirement_entry> qualities;
    std::vector<requirement_group_entry> tools;
    std::vector<requirement_group_entry> components;
    group_status_info status;
};

struct detail_snapshot {
    construction_group_str_id group;
    std::string name;
    std::string category_name;
    std::string origin;
    bool favorite = false;
    group_status_info status;
    std::vector<stage_detail> stages;
};

auto detail_snapshot_for_selected() -> std::optional<detail_snapshot>;
auto detail_snapshot_for( const construction_group_str_id &group ) -> detail_snapshot;

/// Row actions shared between inline controls and the right-click context menu.
enum class row_action_id : std::uint8_t {
    select_and_place = 0,
    toggle_only_buildable,
};

struct row_action_query {
    bool has_selection = false;
    bool can_build = false;
    bool only_buildable = false;
    std::string disabled_reason;
};

struct row_action_item {
    row_action_id id = row_action_id::select_and_place;
    std::string action_id;
    std::string label;
    bool enabled = false;
    std::string reason;
};

auto context_menu_row_actions( const row_action_query &query ) -> std::vector<row_action_item>;
auto activate_row_action( const row_action_query &query, row_action_id id ) -> bool;

/// Trigger placement for the currently selected group (returns false if unbuildable).
auto confirm_selected_for_placement() -> bool;

/// Pixel rectangle in ImGui draw space (no imgui.h dependency in header).
struct screen_rect {
    float x0 = 0.0f;
    float y0 = 0.0f;
    float x1 = 0.0f;
    float y1 = 0.0f;
    auto empty() const -> bool { return x1 <= x0 || y1 <= y0; }
};

struct construction_row_rect {
    int display_row = -1;
    screen_rect rect;
    screen_rect build_button_rect;
};

struct context_menu_item_state {
    row_action_id id = row_action_id::select_and_place;
    std::string action_id;
    std::string label;
    bool enabled = false;
    std::string reason;
    screen_rect rect;
};

struct construction_context_menu_state {
    bool valid = false;
    bool open = false;
    int cursor = -1;
    screen_rect pointer;
    screen_rect window;
    std::vector<context_menu_item_state> items;
    bool cancel_visible = false;
    screen_rect cancel_rect;
};

auto row_rects_for_test() -> const std::vector<construction_row_rect>&; // *NOPAD*
auto context_menu_state_for_test() -> const construction_context_menu_state&; // *NOPAD*
auto context_menu_open() -> bool;
auto open_context_menu_for_test( int display_row ) -> bool;
auto inline_row_actions_for_test() -> std::vector<row_action_item>;
auto inline_row_action_query_for_test() -> row_action_query;
auto detail_build_button_rect_for_test() -> screen_rect;
auto list_scroll_y() -> float;
auto notice_text() -> const std::string&; // *NOPAD*

/// Single-source key catalog for the 0-step keybar, F1 table and dispatch.
enum class key_group : std::uint8_t {
    nav = 0,
    list = 1,
    action = 2,
    panel = 3,
};

enum class key_id : std::uint8_t {
    nav_up,
    nav_down,
    page_prev,
    page_next,
    first_row,
    last_row,
    tab_prev,
    tab_next,
    focus_next,
    confirm_build,
    activate_focus,
    toggle_buildable,
    toggle_favorite,
    help_keys,
    dismiss,
    hide_overlay,
    /// Table-only last row that opens the legacy global keybindings screen.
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

/// Visible Tab / Shift+Tab focus ring slots.
enum class focus_slot : std::uint8_t {
    tabs = 0,
    search,
    only_buildable,
    list,
    build_button,
    favorite_button,
    legacy_button,
};

struct keybar_context {
    bool has_rows = false;
    bool has_selection = false;
    bool can_build = false;
    bool only_buildable = false;
    bool has_search_filter = false;
    bool search_focused = false;
    bool menu_open = false;
    bool help_open = false;
    focus_slot focus = focus_slot::list;
};

enum class key_effect : int {
    none = 0,
    changed,
    confirm_build,
    help,
    dismiss,
    overlay,
};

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
auto focused_slot() -> focus_slot;
auto focus_ring_visible() -> bool;
auto native_nav_allowed() -> bool;

auto keybar_shown_text() -> std::string;
auto keys_help_open() -> bool;
auto key_table_all_bindings() -> key_entry;
auto activate_key_table_all_bindings() -> void;
auto all_bindings_pending() -> bool;
auto reopen_key_table_after_all_bindings() -> void;

/// Event-layer routing. Returns true when this panel consumes the event.
auto handle_key( int sdl_key, bool shift, bool num_lock ) -> bool;
auto handle_text( const char *text ) -> bool;
auto handle_wheel( float delta ) -> bool;

} // namespace construction
} // namespace ui2

#endif // TILES

#endif // CATA_SRC_CATA_IMGUI_UI2_CONSTRUCTION_H
