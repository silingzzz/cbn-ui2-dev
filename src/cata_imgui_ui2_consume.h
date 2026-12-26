#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_CONSUME_H
#define CATA_SRC_CATA_IMGUI_UI2_CONSUME_H

#if defined( TILES )

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "cata_imgui_ui2_list.h"
#include "color.h"

class avatar;
class item;

namespace ui2
{
namespace consume_common
{

enum class row_action_id : std::uint8_t {
    primary = 0,
    details = 1,
};

struct row_action_query {
    bool has_selection = false;
    bool usable = false;
    std::string denial;
    std::string key;
};

struct row_action_item {
    row_action_id id = row_action_id::primary;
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

/// One visible row's clickable rectangles from the last drawn frame.
struct row_rect {
    int display_row = -1;
    int source_index = -1;
    std::string key;
    context_menu_rect rect;
    context_menu_rect action_button_rect;
};

/// One right-pane action button rectangle from the last drawn frame.
struct detail_action_rect {
    row_action_id id = row_action_id::primary;
    std::string action_id;
    std::string key;
    bool enabled = false;
    context_menu_rect rect;
};

/// One category tab button rectangle from the last drawn frame.
struct tab_rect {
    int tab_index = 0;
    std::string label;
    bool selected = false;
    context_menu_rect rect;
};

struct context_menu_item_state {
    row_action_id id = row_action_id::primary;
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
    /// The F1 table's last row: opens the shared global keybindings screen.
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
    action_button = 3,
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

/// One consumable or readable row snapshot, shared by both panels.
struct entry_info {
    std::string key;
    std::string source_label;
    item *ptr = nullptr;
    char invlet = '\0';
    std::string name;
    std::string category_name;
    int count = 1;
    int charges = 0;
    bool counted_by_charges = false;
    nc_color color = c_white;
    bool usable = true;
    std::string denial;
    std::string detail_text;

    // Consume panel classification and right-pane values.
    bool in_food = false;
    bool in_drink = false;
    bool in_meds = false;
    int kcal = 0;
    int quench = 0;
    int stim = 0;
    int healthy = 0;
    int fun = 0;
    std::string shelf_life_text;
    std::string freshness_text;
    std::string poison_risk_text;

    // Read panel classification and right-pane values.
    bool in_skill = false;
    bool in_entertainment = false;
    bool in_recipes_ref = false;
    bool has_skill = false;
    bool has_martial_art = false;
    std::string skill_name;
    int skill_req = 0;
    int skill_train_level = 0;
    int skill_current_level = 0;
    std::string progress_text;
    std::string comprehension_text;
    std::string time_text;
    std::string light_text;
    int fun_value = 0;
    int unlearned_recipes = 0;
};

} // namespace consume_common

namespace consume
{

using entry_info = consume_common::entry_info;
using row_action_id = consume_common::row_action_id;
using row_action_query = consume_common::row_action_query;
using row_action_item = consume_common::row_action_item;
using context_menu_rect = consume_common::context_menu_rect;
using row_rect = consume_common::row_rect;
using detail_action_rect = consume_common::detail_action_rect;
using tab_rect = consume_common::tab_rect;
using context_menu_item_state = consume_common::context_menu_item_state;
using context_menu_state = consume_common::context_menu_state;
using key_group = consume_common::key_group;
using key_id = consume_common::key_id;
using key_entry = consume_common::key_entry;
using focus_slot = consume_common::focus_slot;
using keybar_context = consume_common::keybar_context;
using key_effect = consume_common::key_effect;

enum class category_tab : int {
    all = 0,
    food = 1,
    drink = 2,
    meds = 3,
};

auto available() -> bool;
auto collect_entries( avatar &you ) -> std::vector<entry_info>;
auto try_open_for_avatar( avatar &you ) -> bool;
auto open( avatar &you ) -> bool;
auto refresh( avatar &you ) -> void;
auto is_open() -> bool;
auto set_open( bool open_flag ) -> void;
auto close() -> void;
auto on_overlay_hidden() -> void;
auto draw() -> void;
auto reset_session() -> void;
auto has_deferred_action() -> bool;
auto take_deferred_action() -> bool;

auto set_tab( category_tab tab ) -> void;
auto current_tab() -> category_tab;
auto set_filter( const std::string &text ) -> void;
auto filter_text() -> std::string;
auto filter_focused() -> bool;
auto entries() -> const std::vector<entry_info> &; // *NOPAD*
auto visible_indices() -> const std::vector<int> &; // *NOPAD*
auto visible_entries() -> std::vector<entry_info>;
auto selected_display_index() -> int;
auto selected_entry() -> std::optional<entry_info>;
auto list_scroll_y() -> float;

auto row_action_query_now() -> row_action_query;
auto row_action_items( const row_action_query &query ) -> std::vector<row_action_item>;
auto context_menu_row_actions( const row_action_query &query ) -> std::vector<row_action_item>;
auto activate_row_action( const row_action_query &query, row_action_id id ) -> bool;
auto apply_invlet( char invlet ) -> bool;

auto key_catalog() -> std::vector<key_entry>;
auto key_table_entries() -> std::vector<key_entry>;
auto key_handles( key_id id, const keybar_context &context ) -> bool;
auto key_dispatch_effect( key_id id, const keybar_context &context ) -> key_effect;
auto keybar_entries( const keybar_context &context ) -> std::vector<key_entry>;
auto keybar_text( const keybar_context &context ) -> std::string;
auto keybar_context_now() -> keybar_context;
auto key_for_key( int sdl_key, bool shift, const keybar_context &context ) -> std::optional<key_id>;
auto keybar_shown_text() -> std::string;
auto keys_help_open() -> bool;
auto native_nav_allowed() -> bool;

auto key_table_all_bindings() -> key_entry;
auto open_key_table_all_bindings() -> void;
auto all_bindings_pending() -> bool;
auto reopen_key_table_after_all_bindings() -> void;

auto focus_order() -> std::vector<focus_slot>;
auto focus_enabled( focus_slot slot, const keybar_context &context ) -> bool;
auto cycle_focus( focus_slot current, bool backwards, const keybar_context &context ) -> focus_slot;
auto focused_slot() -> focus_slot;
auto focus_ring_visible() -> bool;

auto handle_key( int sdl_key, bool shift, bool num_lock ) -> bool;
auto handle_escape( bool text_input ) -> bool;
auto handle_text( const char *text ) -> bool;
auto handle_wheel( float delta ) -> bool;
auto queue_mouse_button( bool down, float x, float y ) -> void;
auto discard_pending_clicks() -> void;

auto row_rects_for_test() -> const std::vector<row_rect> &; // *NOPAD*
auto detail_action_rects_for_test() -> const std::vector<detail_action_rect> &; // *NOPAD*
auto tab_rects_for_test() -> const std::vector<tab_rect> &; // *NOPAD*
auto context_menu_state_for_test() -> const context_menu_state &; // *NOPAD*
auto context_menu_open() -> bool;
auto inline_row_actions_for_test() -> std::vector<row_action_item>;
auto inline_row_action_query_for_test() -> row_action_query;
auto status_message_for_test() -> std::string;
auto details_viewed_key_for_test() -> std::string;

} // namespace consume

namespace read
{

using entry_info = consume_common::entry_info;
using row_action_id = consume_common::row_action_id;
using row_action_query = consume_common::row_action_query;
using row_action_item = consume_common::row_action_item;
using context_menu_rect = consume_common::context_menu_rect;
using row_rect = consume_common::row_rect;
using detail_action_rect = consume_common::detail_action_rect;
using tab_rect = consume_common::tab_rect;
using context_menu_item_state = consume_common::context_menu_item_state;
using context_menu_state = consume_common::context_menu_state;
using key_group = consume_common::key_group;
using key_id = consume_common::key_id;
using key_entry = consume_common::key_entry;
using focus_slot = consume_common::focus_slot;
using keybar_context = consume_common::keybar_context;
using key_effect = consume_common::key_effect;

enum class category_tab : int {
    all = 0,
    skill = 1,
    entertainment = 2,
    recipes_ref = 3,
};

auto available() -> bool;
auto collect_entries( avatar &you ) -> std::vector<entry_info>;
auto try_open_for_avatar( avatar &you ) -> bool;
auto open( avatar &you ) -> bool;
auto refresh( avatar &you ) -> void;
auto is_open() -> bool;
auto set_open( bool open_flag ) -> void;
auto close() -> void;
auto on_overlay_hidden() -> void;
auto draw() -> void;
auto reset_session() -> void;
auto has_deferred_action() -> bool;
auto take_deferred_action() -> bool;

auto set_tab( category_tab tab ) -> void;
auto current_tab() -> category_tab;
auto set_filter( const std::string &text ) -> void;
auto filter_text() -> std::string;
auto filter_focused() -> bool;
auto entries() -> const std::vector<entry_info> &; // *NOPAD*
auto visible_indices() -> const std::vector<int> &; // *NOPAD*
auto visible_entries() -> std::vector<entry_info>;
auto selected_display_index() -> int;
auto selected_entry() -> std::optional<entry_info>;
auto list_scroll_y() -> float;

auto row_action_query_now() -> row_action_query;
auto row_action_items( const row_action_query &query ) -> std::vector<row_action_item>;
auto context_menu_row_actions( const row_action_query &query ) -> std::vector<row_action_item>;
auto activate_row_action( const row_action_query &query, row_action_id id ) -> bool;
auto apply_invlet( char invlet ) -> bool;

auto key_catalog() -> std::vector<key_entry>;
auto key_table_entries() -> std::vector<key_entry>;
auto key_handles( key_id id, const keybar_context &context ) -> bool;
auto key_dispatch_effect( key_id id, const keybar_context &context ) -> key_effect;
auto keybar_entries( const keybar_context &context ) -> std::vector<key_entry>;
auto keybar_text( const keybar_context &context ) -> std::string;
auto keybar_context_now() -> keybar_context;
auto key_for_key( int sdl_key, bool shift, const keybar_context &context ) -> std::optional<key_id>;
auto keybar_shown_text() -> std::string;
auto keys_help_open() -> bool;
auto native_nav_allowed() -> bool;

auto key_table_all_bindings() -> key_entry;
auto open_key_table_all_bindings() -> void;
auto all_bindings_pending() -> bool;
auto reopen_key_table_after_all_bindings() -> void;

auto focus_order() -> std::vector<focus_slot>;
auto focus_enabled( focus_slot slot, const keybar_context &context ) -> bool;
auto cycle_focus( focus_slot current, bool backwards, const keybar_context &context ) -> focus_slot;
auto focused_slot() -> focus_slot;
auto focus_ring_visible() -> bool;

auto handle_key( int sdl_key, bool shift, bool num_lock ) -> bool;
auto handle_escape( bool text_input ) -> bool;
auto handle_text( const char *text ) -> bool;
auto handle_wheel( float delta ) -> bool;
auto queue_mouse_button( bool down, float x, float y ) -> void;
auto discard_pending_clicks() -> void;

auto row_rects_for_test() -> const std::vector<row_rect> &; // *NOPAD*
auto detail_action_rects_for_test() -> const std::vector<detail_action_rect> &; // *NOPAD*
auto tab_rects_for_test() -> const std::vector<tab_rect> &; // *NOPAD*
auto context_menu_state_for_test() -> const context_menu_state &; // *NOPAD*
auto context_menu_open() -> bool;
auto inline_row_actions_for_test() -> std::vector<row_action_item>;
auto inline_row_action_query_for_test() -> row_action_query;
auto status_message_for_test() -> std::string;
auto details_viewed_key_for_test() -> std::string;

} // namespace read
} // namespace ui2

#endif // TILES
#endif // CATA_SRC_CATA_IMGUI_UI2_CONSUME_H
