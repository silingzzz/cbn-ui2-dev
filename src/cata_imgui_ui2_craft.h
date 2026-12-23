#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_CRAFT_H
#define CATA_SRC_CATA_IMGUI_UI2_CRAFT_H

#if defined( TILES )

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

/// Event-layer routing. Returns true when the panel owns the event.
auto handle_key( int sdl_key, bool shift, bool num_lock ) -> bool;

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
