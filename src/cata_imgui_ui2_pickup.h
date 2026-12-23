#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_PICKUP_H
#define CATA_SRC_CATA_IMGUI_UI2_PICKUP_H

#if defined( TILES )

#include <cstddef>
#include <cstdint>
#include <list>
#include <optional>
#include <string>
#include <vector>

#include "cata_imgui_ui2_list.h"
#include "item_stack.h"
#include "pickup_menu.h"

struct input_event;

class item;

namespace ui2
{
namespace pickup_panel
{

/// What one key, click or button asks the panel to do. `changed` means the
/// model or viewport moved; the other kinds need work outside the ImGui frame.
/// `help` toggles the panel's own F1 key table (it replaced the legacy
/// keybindings menu for this screen).
enum class effect : int {
    none = 0,
    changed,
    confirm,
    cancel,
    help,
    filter,
    two_char,
    direct_wear,
    direct_wield,
};

/// Everything the panel needs to open on a set of rows.
struct open_options {
    std::vector<std::list<item_stack::iterator>> rows;
    pickup::pickup_source source = pickup::pickup_source::ground;
    int rows_per_page = 9;
    std::optional<tripoint_bub_ms> starting_pos;
};

/// Everything the panel renders. It is pure state: no ImGui calls, so the key
/// dispatch and the row/selection rules are testable without a frame.
struct panel_state {
    explicit panel_state( open_options options );

    pickup::pickup_menu_model model;
    ui2::list::viewport viewport;
    /// Display position -> true row index, exactly like the legacy `matches`.
    std::vector<int> matches;
    std::string filter;
    /// Item description scroll offset, legacy `iScrollPos`.
    int scroll = 0;
    std::optional<tripoint_bub_ms> starting_pos;
};

/// True when the ImGui overlay is initialized and can host the panel. The only
/// gate read in the pickup flow; `pickup::uses_imgui_panel()` forwards it.
auto available() -> bool;

/// Build the panel state on `options` and mark it open. This is pure state: it
/// never raises or closes the overlay. The caller decides whether the overlay
/// can host the panel (pickup::try_open_imgui_panel) before calling this.
auto open( open_options options ) -> bool;

auto is_open() -> bool;
void set_open( bool open );
void close();

/// F10 hides the ImGui overlay while the map becomes playable again. Pickup
/// rows hold map iterators, so hiding must fully close the panel and discard
/// them; the next `g` captures a fresh list. Choice (a) from review.
void on_overlay_hidden();

/// Test seam: the live panel state while open, otherwise nullptr.
auto active_state() -> const panel_state *;

/// Recompute rows per page for the current terminal height, matching the
/// legacy on_screen_resize formula and clamping the page start.
auto apply_terminal_height( panel_state &state, int terminal_height ) -> void;

void reset_session();

/// Draw the panel and handle mouse widgets. Called from ui2::draw().
void draw();

/// Index into `model.rows()` of the highlighted display row, or -1.
auto selected_true_index( const panel_state &state ) -> int;

/// Apply one resolved PICKUP action. `raw_char` is `ANY_INPUT`'s first key.
auto apply_action( panel_state &state, const std::string &action, char raw_char ) -> effect;
/// Apply one typed character through the `ANY_INPUT` path.
auto apply_letter( panel_state &state, char raw_char ) -> effect;
/// Hover (`clicked == false`) or click one visible row.
auto apply_mouse_row( panel_state &state, int visible_row, bool clicked ) -> effect;
/// Apply the `` `xy `` two-letter code.
auto apply_two_chars( panel_state &state, char first, char second ) -> effect;
/// Rebuild `matches` from a filter. Returns false when nothing matched.
auto apply_filter( panel_state &state, const std::string &text ) -> bool;

/// One executable row action offered by the pickup panel. The inline action
/// buttons and the future right-click menu read this one list, so action id,
/// label, availability and refusal reason cannot diverge between surfaces.
enum class row_action_id : std::uint8_t {
    mark,
    unmark,
    wear,
    wield,
};

struct row_action_availability {
    bool enabled = false;
    std::string reason;
};

/// Availability and refusal text for every row action, keyed by action.
struct row_action_states {
    row_action_availability mark;
    row_action_availability unmark;
    row_action_availability wear;
    row_action_availability wield;
};

/// Named inputs a row action's availability depends on. `has_selected_row`
/// names a valid selected row; `selected_picked` is its pick state.
struct row_action_query {
    bool has_rows = false;
    bool has_selected_row = false;
    bool selected_picked = false;
    bool help_open = false;
};

/// One entry of the shared row-action list. The inline action bar and the
/// future right-click menu both consume this exact record.
struct row_action_item {
    row_action_id id = row_action_id::mark;
    std::string action_id;
    std::string label;
    bool enabled = false;
    std::string reason;
};

/// Evaluate every row action against `query`.
auto row_action_offers( const row_action_query &query ) -> row_action_states;

/// The fixed order the inline action bar and the right-click menu both draw.
auto row_action_items( const row_action_states &states ) -> std::vector<row_action_item>;

/// Query the action list a right-click row menu will show. It is the same
/// source as the inline action bar: both call row_action_items().
auto context_menu_row_actions( const row_action_query &query ) ->
std::vector<row_action_item>;

/// Build the query from the live panel state and selection.
auto row_action_query_of( const panel_state &state ) -> row_action_query;

/// Run one row action through the panel's existing dispatch path. Returns the
/// effect the same key or inline button would produce.
auto activate_row_action( const row_action_query &query, panel_state &state,
                          row_action_id id ) -> effect;

/// Test hook: action list and query the last drawn frame's inline action bar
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

/// One visible pickup row's clickable rectangle from the last drawn frame.
struct pickup_row_rect {
    int display_row = -1;
    int true_row = -1;
    context_menu_rect rect;
};

/// Test hook: row rectangles the last drawn frame submitted, so a regression
/// can right-click the real row geometry instead of hard-coded pixels.
auto row_rects_for_test() -> const std::vector<pickup_row_rect> &;

/// One row-action entry as shown in the right-click menu. The id, label,
/// availability and refusal reason are copied verbatim from the shared row
/// action list; the rect is the drawn menu item's rectangle.
struct context_menu_item_state {
    row_action_id id = row_action_id::mark;
    std::string action_id;
    std::string label;
    bool enabled = false;
    std::string reason;
    context_menu_rect rect;
};

/// Right-click menu telemetry from the last drawn frame. `items` are the row
/// actions in inline-bar order (disabled entries included); the trailing
/// "取消" entry is recorded separately because it is not a row action. `cursor`
/// indexes `items`, or `items.size()` for the cancel entry, and -1 when none.
struct pickup_context_menu_state {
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
auto context_menu_state_for_test() -> const pickup_context_menu_state &;

/// True while the right-click menu owns panel keyboard/mouse input.
auto context_menu_open() -> bool;

/// Groups keep the key bar's order fixed (navigation, row actions, batch,
/// panel). A context change only adds or removes entries inside a group, so the
/// line never re-shuffles under the player's eyes.
enum class key_group : std::uint8_t {
    nav,
    row_action,
    batch,
    panel,
};

/// One key this panel really handles. The catalog is the single record the key
/// bar, the F1 table and the dispatch all read, so a displayed key cannot drift
/// from a handled one.
enum class key_id : std::uint8_t {
    nav_up,
    nav_down,
    page_prev,
    page_next,
    scroll_up,
    scroll_down,
    mark,
    unmark,
    wear,
    wield,
    letter_select,
    amount,
    two_char,
    select_all,
    confirm_pick,
    confirm_none,
    filter,
    help_keys,
    cancel,
    dismiss,
    hide_overlay,
    /// The F1 table's last row. It is not a key: it opens the legacy global
    /// keybindings screen, so the bar and the dispatch never own it.
    all_bindings,
};

/// One catalog entry. `input_action` is the PICKUP input_context action the
/// dispatch resolves this key to, `ANY_INPUT` for typed characters. `raw_char`
/// is the character that addresses a typed key (digits, the two-letter code,
/// a row letter) and 0 for every named action.
struct key_entry {
    key_id id = key_id::cancel;
    key_group group = key_group::panel;
    std::string label;
    std::string action;
    std::string bar_action;
    std::string input_action;
    char raw_char = '\0';
    /// Extra table-only explanation drawn next to the row. Empty for keys; the
    /// `all_bindings` row is the only entry that uses it.
    std::string hint;
};

/// What the key bar shows this frame. The flags are the dispatch's own: the
/// selected row's pick state, the number of picked rows, and whether the F1
/// table owns the keyboard. A swapped bool would silently advertise a key the
/// dispatch refuses.
struct keybar_context {
    bool has_rows = false;
    bool selected_picked = false;
    int checked = 0;
    bool help_open = false;
};

/// The panel's complete key catalog, in bar order.
auto key_catalog() -> std::vector<key_entry>;

/// Whether the panel dispatches `id` in `context`. This is the single
/// predicate: the bar filter, the F1 table's dispatch notes and
/// apply_action() all call it, so a displayed key and a handled key cannot
/// diverge.
auto key_handles( key_id id, const keybar_context &context ) -> bool;

/// The keys the bar lists for `context`, in fixed group order.
auto keybar_entries( const keybar_context &context ) -> std::vector<key_entry>;

/// Rendered bar text for `context`, e.g. "k 上移 · j 下移 · l 标记 · Enter 结束".
auto keybar_text( const keybar_context &context ) -> std::string;

/// The live context of `state` plus the panel's F1-table state.
auto keybar_context_of( const panel_state &state ) -> keybar_context;

/// The catalog entry a resolved PICKUP action means in `context`. Returns
/// nothing for actions the catalog does not own (mouse movement, selection).
auto key_for_action( const std::string &action, char raw_char,
                     const keybar_context &context ) -> std::optional<key_id>;

/// Whether `action` is both catalogued and handled in `context`. apply_action()
/// gates every dispatch through this, so the test can compare the bar and the
/// dispatch against the same function.
auto key_handles_action( const std::string &action, char raw_char,
                         const keybar_context &context ) -> bool;

/// The bar text exactly as the last drawn frame rendered it.
auto keybar_shown_text() -> std::string;

/// Whether the F1 key table was open in the last drawn frame.
auto keys_help_open() -> bool;

/// The F1 table's last row: a table-only entry (no key of its own) that opens
/// the legacy global keybindings screen. It is the last entry of key_catalog()
/// and key_handles() is false for it, so the bar and the dispatch never list it.
/// Its text and its activation path are the shared ui2::all_bindings ones, the
/// same the item panel's table uses.
auto key_table_all_bindings() -> key_entry;

/// Activate that row: queue the shared legacy screen request and close the
/// table. The drawn button calls it; the tests use it to assert the state switch
/// without running the legacy UI loop.
auto activate_key_table_all_bindings() -> void;

/// True while the legacy global keybindings screen is waiting to be opened by
/// take_deferred_action(), i.e. the footer row was activated.
auto all_bindings_pending() -> bool;

/// Put the player back on this panel's F1 table once the legacy global
/// keybindings screen returns, so Escape unwinds one layer at a time
/// (global table -> panel table -> panel). take_deferred_action() calls it; the
/// tests use it to drive the layering without the legacy UI loop.
auto reopen_key_table_after_all_bindings() -> void;

/// Resolve one input event to the legacy action id (`"ANY_INPUT"` when it is
/// not bound to any of the 18 actions).
auto resolve_action( const input_event &event ) -> std::string;

/// Event-layer routing. Returns true when the panel owns the event.
auto handle_key( int sdl_key, bool shift, bool num_lock ) -> bool;
auto handle_text( const char *text ) -> bool;
auto handle_wheel( float delta ) -> bool;

/// Deferred work that must run outside the frame (legacy popups, activity).
auto has_deferred_action() -> bool;
auto take_deferred_action() -> bool;

} // namespace pickup_panel
} // namespace ui2

#endif // TILES

#endif // CATA_SRC_CATA_IMGUI_UI2_PICKUP_H
