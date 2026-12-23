#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_CRAFT_H
#define CATA_SRC_CATA_IMGUI_UI2_CRAFT_H

#if defined( TILES )

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "cata_imgui_ui2_list.h"

class recipe;

namespace ui2
{
namespace craft
{

/// Recipe browser with a direct "start craft" path into the existing game flow.
void draw();
void toggle();
bool is_open();
void set_open( bool open );

/// True when a start/cancel/queue/all-bindings step is waiting for the safe drain point.
bool has_deferred_action();

/// Queue a cancellation request for the active craft activity.
void request_cancel();

/// Drain only a queued craft cancellation (safe while an activity is blocking).
bool take_deferred_cancel();

/// Run one queued craft action from game::handle_action().
bool take_deferred_action();

/// Clear session-scoped crafting state when loading or starting a new game.
void reset_session();

/// Groups keep the key bar's order fixed (navigation, list, craft, panel). A
/// context change only adds or removes entries inside a group, so the line
/// never re-shuffles under the player's eyes.
enum class key_group : std::uint8_t {
    nav = 0,
    list = 1,
    craft = 2,
    panel = 3,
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
    select_row,
    activate_focus,
    focus_next,
    queue_selected,
    start_one,
    start_n,
    cancel_craft,
    help_keys,
    dismiss,
    hide_overlay,
    /// The F1 table's last row. It is not a key: it opens the legacy global
    /// keybindings screen, so the bar and the dispatch never own it.
    all_bindings,
};

/// One catalog entry. `sdl_key` is the SDL key the event layer maps to this
/// entry, so the bar's label and the dispatch's key cannot be written twice.
/// It is 0 for the table-only `all_bindings` row.
struct key_entry {
    key_id id = key_id::dismiss;
    key_group group = key_group::panel;
    std::string label;
    std::string action;
    std::string bar_action;
    int sdl_key = 0;
    /// Extra table-only explanation drawn next to the row. Empty for keys; the
    /// `all_bindings` row is the only entry that uses it.
    std::string hint;
};

/// Keyboard focus ring slots. Tab walks this order and skips slots whose
/// action is not available (no selection, insufficient materials, not crafting).
enum class focus_slot : std::uint8_t {
    search,
    only_craftable,
    list,
    batch,
    queue_selected,
    start_one,
    start_n,
    cancel_craft,
};

/// What the bar shows this frame. Every flag mirrors a dispatch predicate, so
/// the bar only advertises keys the same frame would handle.
struct keybar_context {
    bool has_rows = false;
    bool has_selection = false;
    bool can_start = false;
    bool is_crafting = false;
    bool confirm_open = false;
    bool help_open = false;
    bool text_input_focused = false;
    bool search_focused = false;
    focus_slot focus = focus_slot::list;
    int batch = 1;
};

/// What one key asks the panel to do. `none` means the bar hides it too.
/// Starting always goes through confirm_start so a single key cannot deduct
/// components before the explicit confirmation.
enum class key_effect : int {
    none = 0,
    changed,
    confirm_start,
    help,
    dismiss,
    cancel_craft,
    overlay,
};

/// The panel's complete key catalog, in bar order.
auto key_catalog() -> std::vector<key_entry>;

/// Whether the panel dispatches `id` in `context`. This is the single
/// predicate: the bar filter, the F1 table, key_for_key() and the tests all call
/// it, so a displayed key and a handled key cannot diverge.
auto key_handles( key_id id, const keybar_context &context ) -> bool;

/// The effect `id` has in `context`; returns `none` exactly when key_handles()
/// is false.
auto key_dispatch_effect( key_id id, const keybar_context &context ) -> key_effect;

/// The keys the bar lists for `context`, in fixed group order.
auto keybar_entries( const keybar_context &context ) -> std::vector<key_entry>;

/// Rendered bar text for `context`, e.g. "↑ 上移 · ↓ 下移 · Enter 选中".
auto keybar_text( const keybar_context &context ) -> std::string;

/// The live context of the current panel and its F1/confirm layer state.
auto keybar_context_now() -> keybar_context;

/// Map one SDL key to a catalog entry through the same predicate as the bar.
auto key_for_key( int sdl_key, bool shift, const keybar_context &context )
-> std::optional<key_id>;

/// Whether `slot` is reachable in the Tab cycle for `context`.
auto focus_enabled( focus_slot slot, const keybar_context &context ) -> bool;

/// Next enabled focus slot, wrapping in the fixed Tab order.
auto cycle_focus( focus_slot current, bool backwards, const keybar_context &context )
-> focus_slot;

/// The bar text exactly as the last drawn frame rendered it.
auto keybar_shown_text() -> std::string;

/// Whether the F1 key table is logically open (tracks the popup layer).
auto keys_help_open() -> bool;

/// Whether the start confirmation sub-layer is open.
auto confirm_start_open() -> bool;

/// The F1 table's last row: a table-only entry that opens the shared legacy
/// global keybindings screen. key_handles() is false for it so the bar and the
/// dispatch never list it.
auto key_table_all_bindings() -> key_entry;

/// Activate that row: queue the shared legacy screen request and close the
/// table. The drawn button calls it; tests use it to assert the layer switch.
auto activate_key_table_all_bindings() -> void;

/// True while the legacy global keybindings screen is waiting to be opened.
auto all_bindings_pending() -> bool;

/// Put the player back on this panel's F1 table once the legacy global
/// keybindings screen returns, so Escape unwinds one layer at a time.
auto reopen_key_table_after_all_bindings() -> void;

/// Accept the pending start confirmation: queue the existing deferred start.
/// The drawn confirmation button calls it; tests use it without a frame.
auto accept_confirm_start() -> bool;

/// Open the confirmation layer for the selected recipe with `batch`. Shared by
/// the mouse "制作 1 次"/"制作 N 次" buttons and keyboard 1/N, so every start
/// path asks for confirmation before queueing the deferred start.
auto request_start( int batch ) -> bool;

/// Reopen this panel from the blocking-activity input poll. Only a running
/// ACT_CRAFT is routed here; other activities keep their legacy behaviour.
auto reopen_during_craft_activity( const std::string &action, bool overlay_initialized ) -> bool;

/// Panel size for the available draw space. Keeps the default 1180 width and
/// grows to 820 tall on a 1920x1080 display, clamped above the bottom margin
/// on shorter displays (1366x768 keeps the panel inside the screen).
struct panel_size {
    float width = 0.0f;
    float height = 0.0f;
};
auto preferred_panel_size( float display_w, float display_h ) -> panel_size;

/// Screen-space rectangle recorded by the last drawn craft frame.
struct screen_rect {
    float x0 = 0.0f;
    float y0 = 0.0f;
    float x1 = 0.0f;
    float y1 = 0.0f;
    auto empty() const -> bool {
        return x1 <= x0 || y1 <= y0;
    }
};

/// Last drawn confirm button rectangle (yes = "确认开始", false = "取消"),
/// used by mouse-routing tests to click the same rect the player sees.
auto confirm_button_rect( bool confirm ) -> screen_rect;

/// Last drawn "加入队列（当前配方 ×N）" button rectangle.
auto queue_add_button_rect() -> screen_rect;

/// Last drawn queue start/resume button rectangle (empty when hidden because
/// crafting is already active or the queue is empty).
auto queue_start_button_rect() -> screen_rect;

/// Last drawn queue start/resume button label ("开始队列" / "继续队列").
auto queue_start_button_label() -> std::string;

/// Height the right column keeps free above its scrolling detail body for the
/// queue title, separator and three queue rows.
auto queue_reserved_height( float text_line_height, float frame_height, float item_spacing ) -> float;

/// Queue editing shared by the row buttons and tests.
void queue_move_to_front( std::size_t index );
void queue_move_up( std::size_t index );
void queue_remove( std::size_t index );
auto queue_count() -> std::size_t;
auto queue_paused() -> bool;
auto notice_text() -> const std::string &;
auto confirm_start_batch() -> int;

/// Notice for a start that did not create an activity. `canceled` separates a
/// player-declined component/tool selection from an actual start failure.
auto start_failure_notice( const std::string &result_name, bool canceled ) -> std::string;

/// Recipe row actions shared by the row controls and the right-click menu.
/// There is deliberately no "directly start crafting" entry: a menu action may
/// only enqueue or open the explicit confirmation layer, never deduct
/// components or start an activity by itself.
enum class row_action_id : std::uint8_t {
    queue_selected,
    open_confirm,
};

struct row_action_query {
    bool has_selection = false;
    bool can_start = false;
    int batch = 1;
};

struct row_action_item {
    row_action_id id = row_action_id::queue_selected;
    std::string action_id;
    std::string label;
    bool enabled = false;
    std::string reason;
};

/// Evaluate the row action list for `query`; the row controls and the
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

/// One visible recipe row's clickable rectangle from the last drawn frame.
struct craft_row_rect {
    int display_row = -1;
    context_menu_rect rect;
};

auto row_rects_for_test() -> const std::vector<craft_row_rect>&; // *NOPAD*

struct context_menu_item_state {
    row_action_id id = row_action_id::queue_selected;
    std::string action_id;
    std::string label;
    bool enabled = false;
    std::string reason;
    context_menu_rect rect;
};

struct craft_context_menu_state {
    bool valid = false;
    bool open = false;
    int cursor = -1;
    context_menu_rect pointer;
    context_menu_rect window;
    std::vector<context_menu_item_state> items;
    bool cancel_visible = false;
    context_menu_rect cancel_rect;
};

auto context_menu_state_for_test() -> const craft_context_menu_state&; // *NOPAD*
auto context_menu_open() -> bool;
auto inline_row_actions_for_test() -> std::vector<row_action_item>;
auto inline_row_action_query_for_test() -> row_action_query;
/// Y scroll of the recipe list child in the last drawn frame.
auto list_scroll_y() -> float;

/// Event-layer routing. Returns true when the panel owns the event.
auto handle_key( int sdl_key, bool shift, bool num_lock ) -> bool;
auto handle_text( const char *text ) -> bool;
auto handle_wheel( float delta ) -> bool;

/// Current focus ring slot.
auto focused_slot() -> focus_slot;

/// Number of rows after the shared ui2::list filter.
auto visible_row_count() -> int;

/// Display row index of the selected recipe, or -1 when none matches.
auto selected_row() -> int;

/// Plain result name of the selected recipe, empty when none is selected.
auto selected_recipe_name() -> std::string;

} // namespace craft
} // namespace ui2

#endif // TILES

#endif // CATA_SRC_CATA_IMGUI_UI2_CRAFT_H
