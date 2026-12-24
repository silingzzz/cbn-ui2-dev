#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_ACTIVATE_H
#define CATA_SRC_CATA_IMGUI_UI2_ACTIVATE_H

#if defined( TILES )

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "cata_imgui_ui2_list.h"
#include "color.h"
#include "type_id.h"
#include "units.h"

class avatar;
class item;

namespace ui2
{
namespace activate
{

/// Where an activatable item originates, matching `game_menus::inv::use`:
/// wielded, worn, inventory, nearby map/vehicle (radius 1), and fake tools.
enum class source_kind : std::uint8_t {
    wielded = 0,
    worn = 1,
    inventory = 2,
    ground = 3,
    vehicle = 4,
    fake = 5,
};

/// Category tabs shown across the top of the activate panel.
enum class category_tab : int {
    all = 0,
    tools = 1,
    consumables = 2,
    gear_weapons = 3,
};

/// One activatable item snapshot row.
struct entry_info {
    std::string key;
    source_kind source = source_kind::inventory;
    std::string source_label;
    item *ptr = nullptr;
    itype_id fake_type;
    char invlet = '\0';
    std::string name;
    std::string action_name;
    std::string category_name;
    int count = 1;
    int charges = 0;
    bool counted_by_charges = false;
    units::mass weight = 0_gram;
    units::volume volume = 0_ml;
    nc_color color = c_white;
    std::string denial;
    bool usable = true;
    bool in_tools = false;
    bool in_consumables = false;
    bool in_gear_weapons = false;
    std::string detail_text;
};

/// Row actions shared by the inline controls and the right-click menu.
enum class row_action_id : std::uint8_t {
    activate = 0,
    details = 1,
};

struct row_action_query {
    bool has_selection = false;
    bool usable = false;
    std::string denial;
    std::string key;
};

struct row_action_item {
    row_action_id id = row_action_id::activate;
    std::string action_id;
    std::string label;
    bool enabled = false;
    std::string reason;
};

/// Pixel rectangle in ImGui draw space, kept free of imgui.h.
struct context_menu_rect {
    float x0 = 0.0f;
    float y0 = 0.0f;
    float x1 = 0.0f;
    float y1 = 0.0f;
};

/// One visible activate row's clickable rectangle from the last drawn frame.
struct row_rect {
    int display_row = -1;
    int source_index = -1;
    std::string key;
    context_menu_rect rect;
    context_menu_rect use_button_rect;
};

struct context_menu_item_state {
    row_action_id id = row_action_id::activate;
    std::string action_id;
    std::string label;
    bool enabled = false;
    std::string reason;
    context_menu_rect rect;
};

struct context_menu_state {
    bool valid = false;
    bool open = false;
    int cursor = -1;
    context_menu_rect pointer;
    context_menu_rect window;
    std::vector<context_menu_item_state> items;
    bool cancel_visible = false;
    context_menu_rect cancel_rect;
};

/// Groups keep the key bar's order fixed (navigation, action, panel).
enum class key_group : std::uint8_t {
    nav = 0,
    action = 1,
    panel = 2,
};

/// One key this panel really handles. Single source of truth for the keybar,
/// the F1 key table and keyboard dispatch.
enum class key_id : std::uint8_t {
    nav_up,
    nav_down,
    page_prev,
    page_next,
    first_row,
    last_row,
    tab_prev,
    tab_next,
    invlet_use,
    focus_next,
    activate_focus,
    help_keys,
    dismiss,
    hide_overlay,
    /// The F1 table's last row: opens the shared legacy global keybindings screen.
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

/// Explicit Tab focus order table.
enum class focus_slot : std::uint8_t {
    tabs = 0,
    filter = 1,
    list = 2,
    use_button = 3,
    detail = 4,
    close_button = 5,
};

struct keybar_context {
    bool has_rows = false;
    bool has_invlets = false;
    bool selected_usable = false;
    bool filter_focused = false;
    bool help_open = false;
    bool menu_open = false;
    focus_slot focus = focus_slot::list;
};

enum class key_effect : int {
    none = 0,
    changed,
    activate,
    help,
    dismiss,
    overlay,
};

/// True when UI2 is enabled (`ui2::is_enabled()`) AND the ImGui runtime is initialized.
auto available() -> bool;

/// Collect all activatable items for `you` using the exact same inclusion and
/// denial rules as `game_menus::inv::use`.
auto collect_entries( avatar &you ) -> std::vector<entry_info>;

/// Gate and open the standalone activate panel for `ACTION_USE`.
/// Returns false when UI2 is disabled or ImGui is unavailable so the caller
/// safely falls back to the legacy ASCII menu.
auto try_open_for_avatar( avatar &you ) -> bool;

/// Build panel state for `you` and mark open (pure state; does not touch overlay).
auto open( avatar &you ) -> bool;

/// Refresh the snapshot from `you` while keeping the panel open.
auto refresh( avatar &you ) -> void;

auto is_open() -> bool;
auto set_open( bool open ) -> void;
auto close() -> void;

/// F10 hides the overlay: close and release raw item pointers so moving the
/// world cannot leave dangling handles.
auto on_overlay_hidden() -> void;

auto draw() -> void;
auto reset_session() -> void;

/// Deferred activation / cancel / global keybindings work executed from
/// `game::handle_action()` outside the ImGui frame.
auto has_deferred_action() -> bool;
auto take_deferred_action() -> bool;

/// Category tab and search filter controls.
auto set_tab( category_tab tab ) -> void;
auto current_tab() -> category_tab;
auto set_filter( const std::string &text ) -> void;
auto filter_text() -> std::string;
auto filter_focused() -> bool;

/// Filtered and sorted display rows for the current tab and filter query.
auto entries() -> const std::vector<entry_info> &; // *NOPAD*
auto visible_indices() -> const std::vector<int> &; // *NOPAD*
auto visible_entries() -> std::vector<entry_info>;
auto selected_display_index() -> int;
auto selected_entry() -> std::optional<entry_info>;
auto list_scroll_y() -> float;

/// Row actions shared between inline controls and right-click context menu.
auto row_action_query_now() -> row_action_query;
auto row_action_items( const row_action_query &query ) -> std::vector<row_action_item>;
auto context_menu_row_actions( const row_action_query &query ) -> std::vector<row_action_item>;
auto activate_row_action( const row_action_query &query, row_action_id id ) -> bool;

/// Trigger an item by its invlet character in the current visible view.
/// Returns true if an entry matched the invlet (activating if usable or showing
/// the denial reason if disabled).
auto apply_invlet( char invlet ) -> bool;

/// Single-source key catalog, keybar, F1 table and focus ring API.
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
auto native_nav_allowed() -> bool;

auto key_table_all_bindings() -> key_entry;
auto activate_key_table_all_bindings() -> void;
auto all_bindings_pending() -> bool;
auto reopen_key_table_after_all_bindings() -> void;

auto focus_order() -> std::vector<focus_slot>;
auto focus_enabled( focus_slot slot, const keybar_context &context ) -> bool;
auto cycle_focus( focus_slot current, bool backwards, const keybar_context &context )
-> focus_slot;
auto focused_slot() -> focus_slot;
auto focus_ring_visible() -> bool;

/// Event-layer routing.
auto handle_key( int sdl_key, bool shift, bool num_lock ) -> bool;
auto handle_escape( bool text_input ) -> bool;
auto handle_text( const char *text ) -> bool;
auto handle_wheel( float delta ) -> bool;

/// Test telemetry and hooks.
auto row_rects_for_test() -> const std::vector<row_rect> &; // *NOPAD*
auto context_menu_state_for_test() -> const context_menu_state &; // *NOPAD*
auto context_menu_open() -> bool;
auto inline_row_actions_for_test() -> std::vector<row_action_item>;
auto inline_row_action_query_for_test() -> row_action_query;
auto status_message_for_test() -> std::string;
auto details_viewed_key_for_test() -> std::string;

} // namespace activate
} // namespace ui2

#endif // TILES

#endif // CATA_SRC_CATA_IMGUI_UI2_ACTIVATE_H
