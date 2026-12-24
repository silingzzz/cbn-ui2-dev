#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_SLASH_H
#define CATA_SRC_CATA_IMGUI_UI2_SLASH_H

#if defined( TILES )

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "cata_imgui_ui2_list.h"

namespace ui2
{
namespace slash
{

/// 0.3 card 1: `/` advanced inventory dual-pane panel.
void draw();

void toggle();
auto is_open() -> bool;
void set_open( bool open );

/// Queue the legacy advanced-inventory fallback. The panel's 旧版界面… control
/// calls this; the input loop then wakes game::handle_action() through
/// ui2::has_pending_deferred_action().
void request_legacy_fallback();

/// True when the panel queued the legacy advanced-inventory fallback.
bool has_deferred_action();

/// Run the queued legacy `/` screen from game::handle_action().
bool take_deferred_action();

/// Replace the legacy screen opener. Tests use this to verify the click ->
/// wake -> consume chain without entering the blocking native UI.
using legacy_opener = void ( * )();
void set_legacy_opener_for_test( legacy_opener opener );

/// Row actions shared by the inline row controls and the right-click menu.
/// The catalog is the single record both surfaces read, so a menu entry can
/// never drift from the action the row itself offers.
enum class row_action_id : std::uint8_t {
    toggle_checked,
    move_to_other,
};

struct row_action_query {
    int pane = -1;
    std::string key;
    bool checked = false;
    bool destination_available = false;
    std::string destination_problem;
};

struct row_action_item {
    row_action_id id = row_action_id::toggle_checked;
    std::string action_id;
    std::string label;
    bool enabled = false;
    std::string reason;
};

/// Evaluate the row action list for `query`; inline row clicks and the
/// right-click menu both consume this exact source.
auto context_menu_row_actions( const row_action_query &query ) ->
std::vector<row_action_item>;
auto activate_row_action( const row_action_query &query, row_action_id id ) -> bool;

/// Pixel rectangle in ImGui draw space, kept free of imgui.h so the header
/// stays safe for every translation unit that includes it.
struct context_menu_rect {
    float x0 = 0.0f;
    float y0 = 0.0f;
    float x1 = 0.0f;
    float y1 = 0.0f;
};

/// One visible slash row's clickable rectangle from the last drawn frame.
struct slash_row_rect {
    int pane = -1;
    int display_row = -1;
    int snapshot_index = -1;
    std::string key;
    context_menu_rect rect;
};

auto row_rects_for_test() -> const std::vector<slash_row_rect>&; // *NOPAD*

struct context_menu_item_state {
    row_action_id id = row_action_id::toggle_checked;
    std::string action_id;
    std::string label;
    bool enabled = false;
    std::string reason;
    context_menu_rect rect;
};

struct slash_context_menu_state {
    bool valid = false;
    bool open = false;
    int cursor = -1;
    context_menu_rect pointer;
    context_menu_rect window;
    std::vector<context_menu_item_state> items;
    bool cancel_visible = false;
    context_menu_rect cancel_rect;
};

auto context_menu_state_for_test() -> const slash_context_menu_state&; // *NOPAD*
auto context_menu_open() -> bool;
auto inline_row_actions_for_test() -> std::vector<row_action_item>;
auto inline_row_action_query_for_test() -> row_action_query;

/// Event-layer routing for the panel experience layer and right-click menu.
auto handle_key( int sdl_key, bool shift, bool num_lock ) -> bool;
auto handle_key_event( int sdl_key, bool shift, bool num_lock, bool repeat ) -> bool;
auto handle_escape( bool text_input ) -> bool;
auto handle_text( const char *text ) -> bool;
auto handle_wheel( float delta ) -> bool;

/// Groups keep the key bar's order fixed (navigation, list/focus, panel). A
/// context change only adds or removes entries inside a group, so the line
/// never re-shuffles under the player's eyes.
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
    pane_left,
    pane_right,
    toggle_check,
    focus_next,
    activate_focus,
    help_keys,
    dismiss,
    hide_overlay,
    /// The F1 table's last row. It is not a key: it opens the shared legacy
    /// global keybindings screen, so the bar and the dispatch never own it.
    all_bindings,
};

/// One catalog entry. `sdl_key` is the SDL key the event layer maps to this
/// entry (0 for the table-only `all_bindings` row).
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

/// Tab walks this fixed order and wraps around; unavailable transfer buttons
/// are skipped automatically.
enum class focus_slot : std::uint8_t {
    legacy = 0,
    left_filter = 1,
    left_list = 2,
    right_filter = 3,
    right_list = 4,
    move_checked_lr = 5,
    move_checked_rl = 6,
    move_all_lr = 7,
    move_all_rl = 8,
};

/// What the bar shows this frame. Every flag mirrors a dispatch predicate, so
/// the bar only advertises keys the same frame really handles.
struct keybar_context {
    bool active_pane_has_rows = false;
    bool left_has_checked = false;
    bool right_has_checked = false;
    bool left_has_rows = false;
    bool right_has_rows = false;
    bool filter_focused = false;
    bool help_open = false;
    bool menu_open = false;
    focus_slot focus = focus_slot::left_list;
};

/// What one key asks the panel to do. `none` means the bar hides it too.
enum class key_effect : int {
    none = 0,
    changed,
    activate,
    help,
    dismiss,
    /// Consumed by the overlay layer (F10) before the panel dispatch sees it.
    overlay,
};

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

/// The F1 table's last row: opens the shared legacy global keybindings screen.
auto key_table_all_bindings() -> key_entry;
auto activate_key_table_all_bindings() -> void;
auto all_bindings_pending() -> bool;
auto reopen_key_table_after_all_bindings() -> void;

/// Focus ring queries and helpers.
auto focus_order() -> std::vector<focus_slot>;
auto focus_enabled( focus_slot slot, const keybar_context &context ) -> bool;
auto cycle_focus( focus_slot current, bool backwards, const keybar_context &context )
-> focus_slot;
auto focused_slot() -> focus_slot;
auto focus_ring_visible() -> bool;
auto active_pane_index() -> int;

/// Deterministic filter hooks for tests.
auto set_filter_for_test( int pane, const std::string &query ) -> void;
auto filter_text_for_test( int pane ) -> std::string;

/// Screen-space rectangle captured from the last drawn frame for layout tests.
struct layout_rect {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    auto valid() const -> bool;
    auto intersects( const layout_rect &other ) const -> bool;
};

struct panel_layout {
    layout_rect panel;
    layout_rect legacy_button;
    layout_rect body;
    layout_rect left_pane;
    layout_rect right_pane;
    layout_rect left_filter;
    layout_rect right_filter;
    layout_rect left_list;
    layout_rect right_list;
    layout_rect action_bar;
    layout_rect status_area;
    layout_rect keybar;
};

auto last_layout() -> panel_layout;

/// Test hook: in-place panel state, used to assert the return-from-native
/// cleanup (stale checks and notice must not survive the old screen).
struct debug_state {
    std::vector<std::string> checked[2];
    std::string status;
    bool status_error = false;
    ui2::list::viewport viewport[2];
    float scroll_y[2] = {};
};
auto debug_state_for_test() -> debug_state;
/// Test hook: seed a pane's selection without driving the ImGui overlay.
void set_debug_checked_for_test( int pane, std::vector<std::string> keys );
/// Test hook: seed the shared list viewport used by one pane.
void set_debug_viewport_for_test( int pane, ui2::list::viewport viewport );
/// Test hook: seed a panel scroll offset without drawing a frame.
void set_debug_scroll_for_test( int pane, float scroll_y );
/// Test hook: run the exact page flip the list buttons use.
void debug_page_for_test( int pane, bool next, int total );
/// Test hook: replace the footer notice without executing a move.
void set_debug_status_for_test( std::string status, bool error );

/// Layout of the per-pane summary plus checked estimate. The estimate stays on
/// the summary line when both fit, otherwise it moves to its own wrapped line.
struct stats_layout_options {
    std::string summary;
    std::string estimate;
    float max_width = 0.0f;
    float gap = 0.0f;
    ui2::list::text_measure measure;
};
struct stats_layout {
    std::vector<ui2::list::text_line> summary_lines;
    std::vector<ui2::list::text_line> estimate_lines;
    bool estimate_inline = false;
};
auto layout_stats_lines( const stats_layout_options &opts ) -> stats_layout;

/// The strings and geometry the last draw() submitted, for truncation tests.
struct debug_render_state {
    std::vector<std::string> status_lines;
    float status_max_line_width = 0.0f;
    float status_available_width = 0.0f;
    float footer_height = 0.0f;
    struct pane_stats {
        std::string summary;
        std::string estimate;
        std::vector<std::string> summary_lines;
        std::vector<std::string> estimate_lines;
        bool estimate_inline = false;
        float available_width = 0.0f;
        float max_line_width = 0.0f;
    };
    pane_stats stats[2];
};
auto debug_last_render_for_test() -> debug_render_state;

/// Clear selection/notice state on a new game session.
void reset_session();

} // namespace slash
} // namespace ui2

#endif // TILES

#endif // CATA_SRC_CATA_IMGUI_UI2_SLASH_H
