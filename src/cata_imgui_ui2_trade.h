#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_TRADE_H
#define CATA_SRC_CATA_IMGUI_UI2_TRADE_H

#if defined( TILES )

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "npctrade.h"

class npc;

namespace ui2
{
namespace trade
{

enum class list_tab : int {
    theirs = 0,
    yours = 1,
};

bool is_open();
void toggle();
void set_open( bool open );
void reset_session();
void draw();
bool has_deferred_action();
bool take_deferred_action();

// Read-only query & interactive trade helpers exposed for UI and Catch2 tests.
auto collect_nearby_tradable_npcs( int max_range = 10 ) -> std::vector<npc *>;
auto build_preview( npc &target, int cost = 0 ) -> npc_trading::trade_state;
void recalculate_balance_and_capacity( npc_trading::trade_state &state, const npc &target,
                                       int cost = 0 );
bool set_item_selection( npc_trading::trade_state &state, const npc &target, bool is_theirs,
                         size_t index, int qty );
bool has_selected_items( const npc_trading::trade_state &state );
bool can_commit( const npc_trading::trade_state &state, const npc &target );
bool commit_trade( npc_trading::trade_state &state, npc &target );
void set_tab( list_tab tab );
list_tab current_tab();

/// Groups keep the key bar's order fixed (navigation, row actions, trade and
/// page actions, panel). A context change only adds or removes entries inside
/// a group, so the line never re-shuffles under the player's eyes.
enum class key_group : std::uint8_t {
    nav,
    row_action,
    page,
    panel,
};

/// One key this panel really handles. The catalog is the single record the key
/// bar, the F1 table and the dispatch all read, so a displayed key cannot drift
/// from a handled one.
enum class key_id : std::uint8_t {
    nav_up,
    nav_down,
    item_toggle,
    qty_minus,
    qty_plus,
    tab_prev,
    tab_next,
    confirm_trade,
    reset_selection,
    open_legacy,
    help_keys,
    dismiss,
    hide_overlay,
    /// The F1 table's last row. It is not a key: it opens the legacy global
    /// keybindings screen, so the bar and the dispatch never own it.
    all_bindings,
};

/// One catalog entry. `label` is the key as the bar prints it, `bar_action` the
/// short verb and `action` the longer F1-table description. `sdl_key` is the
/// SDL key the event layer maps to this entry (0 for the table-only row), so the
/// bar's label and the dispatch's key cannot be written twice.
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

/// What the bar shows this frame. The flags describe the live target, the
/// active list's selected row and quantity, whether the trade can commit and
/// whether the F1 table owns the keyboard.
struct keybar_context {
    bool has_target = false;
    bool has_rows = false;
    bool has_selected_row = false;
    /// The selected row currently has a non-zero trade quantity.
    bool row_selected = false;
    bool can_decrease = false;
    bool can_increase = false;
    bool can_commit = false;
    /// Any item is selected for trade, so reset has something to clear.
    bool has_selection = false;
    /// A focused text field owns the keyboard (the filter box); row keys are
    /// hidden then, just like the item panel hides its use key.
    bool text_input_focused = false;
    /// Any ImGui widget owns Enter/Space (Tab-focused button or checkbox); the
    /// panel hides its activation keys then so the widget activates only once.
    bool any_item_focused = false;
    bool help_open = false;
};

/// What one key asks the panel to do. `none` means the bar hides it too.
/// `deferred` queues the legacy trade handoff the button uses.
enum class key_effect : int {
    none = 0,
    changed,
    deferred,
    help,
    dismiss,
    /// Consumed by the overlay layer (F10) before the panel dispatch sees it.
    overlay,
};

/// The panel's complete key catalog, in bar order.
auto key_catalog() -> std::vector<key_entry>;

/// Whether the panel dispatches `id` in `context`. This is the single predicate:
/// the bar filter, the F1 table, the event-layer handler and the tests all call
/// it, so a displayed key and a handled key cannot diverge.
auto key_handles( key_id id, const keybar_context &context ) -> bool;

/// The effect `id` has in `context`. It returns `none` exactly when
/// key_handles() is false, so a test can compare the bar and the dispatch
/// against the same predicate without touching the avatar.
auto key_dispatch_effect( key_id id, const keybar_context &context ) -> key_effect;

/// The keys the bar lists for `context`, in fixed group order.
auto keybar_entries( const keybar_context &context ) -> std::vector<key_entry>;

/// Rendered bar text for `context`, e.g. "↑ 上移 · ↓ 下移 · Space 勾选".
auto keybar_text( const keybar_context &context ) -> std::string;

/// The live context of the current panel state.
auto keybar_context_now() -> keybar_context;

/// The bar text exactly as the last drawn frame rendered it.
auto keybar_shown_text() -> std::string;

/// Whether the F1 key table was open in the last drawn frame.
auto keys_help_open() -> bool;

/// The F1 table's last row: a table-only entry (no key of its own) that opens
/// the legacy global keybindings screen. It is the last entry of key_catalog()
/// and key_handles() is false for it, so the bar and the dispatch never list it.
auto key_table_all_bindings() -> key_entry;

/// Activate that row: queue the shared legacy screen request and close the
/// table. The drawn button calls it; the tests use it to assert the state switch
/// without running the legacy UI loop.
auto activate_key_table_all_bindings() -> void;

/// True while the legacy global keybindings screen is waiting to be opened.
auto all_bindings_pending() -> bool;

/// Put the player back on this panel's F1 table once the legacy global
/// keybindings screen returns, so Escape unwinds one layer at a time.
auto reopen_key_table_after_all_bindings() -> void;

/// Event-layer routing. Returns true when the panel owns the event.
auto handle_key( int sdl_key, bool shift, bool num_lock ) -> bool;
auto handle_text( const char *text ) -> bool;
auto handle_wheel( float delta ) -> bool;

/// Index into the active tab's visible pricing rows, or -1 when there are none.
auto selected_row() -> int;

/// Quantity currently selected on the active tab's selected row, or 0.
auto selected_quantity() -> int;

/// One executable row action offered by the trade panel. The inline row
/// controls and the future right-click menu read this one list, so action id,
/// label, availability and refusal reason cannot diverge between surfaces.
enum class row_action_id : std::uint8_t {
    item_toggle,
    qty_minus,
    qty_plus,
};

struct row_action_availability {
    bool enabled = false;
    std::string reason;
};

/// Availability and refusal text for every row action, keyed by action.
struct row_action_states {
    row_action_availability item_toggle;
    row_action_availability qty_minus;
    row_action_availability qty_plus;
};

/// Named inputs a row action's availability depends on. The pointers and index
/// are only needed to activate the action; offers/items read the quantities.
struct row_action_query {
    bool has_row = false;
    int quantity = 0;
    int max_quantity = 0;
    npc_trading::trade_state *state = nullptr;
    const npc *target = nullptr;
    bool is_theirs = false;
    std::size_t item_index = 0;
};

/// Build the query for one pricing row from the live preview state.
struct row_action_query_options {
    npc_trading::trade_state *state = nullptr;
    const npc *target = nullptr;
    bool is_theirs = false;
    std::size_t item_index = 0;
};
auto make_row_action_query( const row_action_query_options &options ) -> row_action_query;

/// One entry of the shared row-action list. The inline row controls and the
/// future right-click menu both consume this exact record.
struct row_action_item {
    row_action_id id = row_action_id::item_toggle;
    std::string action_id;
    std::string label;
    bool enabled = false;
    std::string reason;
};

/// Evaluate every row action against `query`.
auto row_action_offers( const row_action_query &query ) -> row_action_states;

/// The fixed order the inline row controls and the right-click menu draw.
auto row_action_items( const row_action_states &states ) -> std::vector<row_action_item>;

/// Query the action list a right-click row menu will show. It is the same
/// source as the inline row controls: both call row_action_items().
auto context_menu_row_actions( const row_action_query &query ) ->
std::vector<row_action_item>;

/// Run one row action against the live preview state, using the same
/// set_item_selection path as the inline controls. Returns true when the
/// selection changed.
auto activate_row_action( const row_action_query &query, row_action_id id ) -> bool;

/// Test hooks: action list and query the last drawn frame's inline row controls
/// read.
auto inline_row_actions_for_test() -> std::vector<row_action_item>;
auto inline_row_action_query_for_test() -> row_action_query;

/// Pixel rectangle in ImGui draw space. Kept free of imgui.h so the header
/// stays safe for every translation unit that includes it.
struct context_menu_rect {
    float x0 = 0.0f;
    float y0 = 0.0f;
    float x1 = 0.0f;
    float y1 = 0.0f;
};

/// One visible trade pricing row's clickable geometry from the last drawn frame.
struct trade_row_rect {
    int visible_row = -1;
    std::size_t item_index = 0;
    bool is_theirs = true;
    context_menu_rect rect;
    context_menu_rect checkbox_rect;
    context_menu_rect minus_rect;
    context_menu_rect plus_rect;
    context_menu_rect text_rect;
};

/// Test hook: row rectangles the last drawn frame submitted, so a regression
/// can click the real row geometry instead of hard-coded pixels.
auto row_rects_for_test() -> const std::vector<trade_row_rect>&; // *NOPAD*

/// Test hook: rectangle of the "打开完整交易界面…" button in the last frame.
auto open_legacy_button_rect_for_test() -> context_menu_rect;

/// Replace the legacy trade opener. Tests use this to verify the click ->
/// deferred path -> legacy_popup_scope restore chain without entering the
/// blocking native trade screen.
using legacy_trade_opener = void ( * )();
void set_legacy_trade_opener_for_test( legacy_trade_opener opener );

/// One row-action entry as shown in the right-click menu. The id, label,
/// availability and refusal reason are copied verbatim from the shared row
/// action list; the rect is the drawn menu item's rectangle.
struct context_menu_item_state {
    row_action_id id = row_action_id::item_toggle;
    std::string action_id;
    std::string label;
    bool enabled = false;
    std::string reason;
    context_menu_rect rect;
};

/// Right-click menu telemetry from the last drawn frame. `items` are the row
/// actions in inline-control order (disabled entries included); the trailing
/// "取消" entry is recorded separately because it is not a row action. `cursor`
/// indexes `items`, or `items.size()` for the cancel entry, and -1 when none.
struct trade_context_menu_state {
    bool valid = false;
    bool open = false;
    int cursor = -1;
    context_menu_rect pointer;
    context_menu_rect window;
    std::vector<context_menu_item_state> items;
    bool cancel_visible = false;
    context_menu_rect cancel_rect;
};

/// State of the row right-click menu from the last drawn frame.
auto context_menu_state_for_test() -> const trade_context_menu_state&; // *NOPAD*

/// True while the right-click menu owns panel keyboard/mouse input.
auto context_menu_open() -> bool;

/// Y scroll of the trade detail/list child in the last drawn frame. The F1
/// modal must not move it.
auto list_scroll_y() -> float;

} // namespace trade
} // namespace ui2

#endif // TILES

#endif // CATA_SRC_CATA_IMGUI_UI2_TRADE_H
