#ifndef CATA_SRC_CATA_IMGUI_UI2_GEAR_H
#define CATA_SRC_CATA_IMGUI_UI2_GEAR_H

#include <string>

class item;

namespace ui2
{
namespace gear
{

/// Empty when `child` fits into `dest`; otherwise a player-facing reason.
auto container_rejection( const item &dest, const item &child ) -> std::string;

} // namespace gear
} // namespace ui2

#if defined( TILES )

#include <cstdint>
#include <optional>
#include <vector>

#include "aim_snapshot.h"

class Character;

namespace ui2
{
namespace gear
{

/// Structural key for one reachable container.
///
/// The root item is identified the same way the backpack rows are (owner source
/// plus content fingerprint, never a raw pointer), and nested containers by the
/// index path into the root's contents. Deferring an action with this key means
/// a deleted or replaced container fails to resolve instead of dereferencing a
/// dangling pointer.
struct container_key {
    aim_row_source root_source = aim_row_source::backpack;
    itype_id root_type;
    std::string root_fingerprint;
    std::vector<int> nested;   ///< indices into contents.all_items_top() per level
    std::string path;          ///< display only, never used for resolution
};

/// One reachable container (wielded, worn, backpack, or nested), used by the
/// backpack panel's inline "move into container" action.
struct container_target {
    item *ptr = nullptr;
    std::string path;
    container_key key;
};

/// Containers reachable from the character, in gear-row order, nested included.
auto container_targets( Character &you ) -> std::vector<container_target>;

/// Re-resolve a deferred key through container_targets(). Returns nothing when
/// the container was removed/replaced or when the key matches more than one
/// reachable container.
auto find_container_target( Character &you, const container_key &key ) ->
std::optional<container_target>;

/// Move `child` into `dest` immediately. On failure adds the reason to messages
/// and returns false. Container/self/capacity checks run first.
auto move_item_to_container( Character &you, item &child, item &dest ) -> bool;

/// Take off a worn item and put it in the backpack, dropping the overflow.
auto take_off_to_backpack( Character &you, item &it ) -> bool;

/// Wear an item from the backpack, returning overflow to the backpack.
auto wear_from_backpack( Character &you, item &it ) -> bool;

/// True when the character's inventory can accept the detached item without
/// falling back to the map. Mirrors the checks used by i_add_or_drop().
bool can_add_to_inventory( const Character &you, const item &it );

/// One executable row action offered by the gear panel. The inline detail
/// buttons and the future right-click menu read this one list, so action id,
/// label, availability and refusal reason cannot diverge between surfaces.
enum class row_action_id : std::uint8_t {
    wield,
    unwield,
    takeoff,
    wear,
    use,
    drop,
    take_child,
    change_side,
};

struct row_action_availability {
    bool enabled = false;
    std::string reason;
};

/// Availability and refusal text for every row action, keyed by action.
struct row_action_states {
    row_action_availability wield;
    row_action_availability unwield;
    row_action_availability takeoff;
    row_action_availability wear;
    row_action_availability use;
    row_action_availability drop;
    row_action_availability take_child;
    row_action_availability change_side;
};

/// Named inputs a row action's availability depends on. A parented child only
/// exposes take_child; a top-level row uses its `source` slot.
struct row_action_query {
    item *subject = nullptr;
    item *parent = nullptr;
    aim_row_source source = aim_row_source::backpack;
};

/// One entry of the shared row-action list. The inline detail buttons and the
/// future right-click menu both consume this exact record.
struct row_action_item {
    row_action_id id = row_action_id::wield;
    std::string action_id;
    std::string label;
    bool enabled = false;
    std::string reason;
};

/// Evaluate every row action against `query`.
auto row_action_offers( const row_action_query &query ) -> row_action_states;

/// The fixed order the inline detail buttons and the right-click menu draw.
auto row_action_items( const row_action_states &states ) -> std::vector<row_action_item>;

/// Query the action list a right-click row menu will show. It is the same
/// source as the inline detail buttons: both call row_action_items().
auto context_menu_row_actions( const row_action_query &query ) ->
std::vector<row_action_item>;

/// Queue one row action through the same pending path the inline buttons use.
/// Returns false when the action is unavailable for `query`.
auto activate_row_action( const row_action_query &query, row_action_id id ) -> bool;

/// Pixel rectangle in ImGui draw space. Kept free of imgui.h so the header
/// stays safe for every translation unit that includes it.
struct context_menu_rect {
    float x0 = 0.0f;
    float y0 = 0.0f;
    float x1 = 0.0f;
    float y1 = 0.0f;
};

/// One visible gear row's clickable rectangle from the last drawn frame.
struct gear_row_rect {
    int row_index = -1;
    context_menu_rect rect;
};

/// Test hook: row rectangles the last drawn frame submitted, so a regression
/// can right-click the real row geometry instead of hard-coded pixels.
auto row_rects_for_test() -> const std::vector<gear_row_rect> &;

/// One row-action entry as shown in the right-click menu. The id, label,
/// availability and refusal reason are copied verbatim from the shared row
/// action list; the rect is the drawn menu item's rectangle.
struct context_menu_item_state {
    row_action_id id = row_action_id::wield;
    std::string action_id;
    std::string label;
    bool enabled = false;
    std::string reason;
    context_menu_rect rect;
};

/// Right-click menu telemetry from the last drawn frame. `items` are the row
/// actions in inline-list order (disabled entries included); the trailing
/// "取消" entry is recorded separately because it is not a row action. `cursor`
/// indexes `items`, or `items.size()` for the cancel entry, and -1 when none.
struct gear_context_menu_state {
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
auto context_menu_state_for_test() -> const gear_context_menu_state &;

/// True while the right-click menu owns panel keyboard/mouse input.
auto context_menu_open() -> bool;

/// Test hooks: action list and query the last drawn frame's inline buttons read.
auto inline_row_actions_for_test() -> std::vector<row_action_item>;
auto inline_row_action_query_for_test() -> row_action_query;
/// Rect of the inline「换侧」button in the last drawn frame.
auto inline_change_side_button_rect_for_test() -> context_menu_rect;
/// Disabled-reason tooltip text emitted by the last drawn frame, empty when none.
auto last_disabled_tooltip_for_test() -> std::string;

/// Right-pane layout geometry recorded from the last drawn frame for
/// 1366x768 clipping and truncation regressions.
struct detail_layout_metrics {
    context_menu_rect window_rect;
    context_menu_rect detail_rect;
    context_menu_rect move_combo_rect;
    context_menu_rect empty_hint_rect;
    float detail_scroll_max_x = 0.0f;
    float max_content_right = 0.0f;
};

/// Layout metrics for the gear detail pane from the last drawn frame.
auto detail_layout_metrics_for_test() -> detail_layout_metrics;

/// Groups keep the key bar's order fixed (navigation, row actions, panel). A
/// context change only adds or removes entries inside a group, so the line never
/// re-shuffles under the player's eyes.
enum class key_group : std::uint8_t {
    nav,
    row_action,
    panel,
};

/// One key this panel really handles. The catalog is the single record the key
/// bar, the F1 table and the dispatch all read, so a displayed key cannot drift
/// from a handled one.
enum class key_id : std::uint8_t {
    nav_up,
    nav_down,
    wield,
    unwield,
    takeoff,
    wear,
    use,
    drop,
    take_child,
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

/// What the bar shows this frame. The flags describe the live selection (its
/// slot and whether it is a nested child), the row count and whether the F1
/// table owns the keyboard.
struct keybar_context {
    bool has_rows = false;
    bool has_selection = false;
    bool selected_wielded = false;
    bool selected_worn = false;
    /// The selection is a child inside a container, not a top-level gear row.
    bool selected_parented = false;
    bool selected_armor = false;
    /// The selection is a top-level backpack row (the only slot the panel drops).
    bool selected_backpack = false;
    /// A liquid child cannot be taken into the backpack directly.
    bool selected_liquid = false;
    /// A focused ImGui widget owns Enter (buttons/rows activate with it); the
    /// use key is hidden then so the panel never steals the activation.
    bool use_key_owned = false;
    bool help_open = false;
};

/// What one key asks the panel to do. `none` means the bar hides it too.
/// `deferred` queues the same pending action the mouse buttons use.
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

/// Rendered bar text for `context`, e.g. "↑ 上移 · ↓ 下移 · W 持握 · Enter 使用".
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

/// Index into the gear row list of the current selection, or -1. A nested child
/// resolves to -1: navigation moves top-level rows only.
auto selected_index() -> int;

/// Y scroll of the gear list child in the last drawn frame. The F1 modal must
/// not move it.
auto list_scroll_y() -> float;

/// Read-only worn/wielded equipment inspector, including nested containers.
void draw();
void toggle();
bool is_open();
void set_open( bool open );

/// True when a click queued an item-use request that the game loop still owes.
bool has_deferred_action();

/// Run the queued item-use request from `game::handle_action`, after the
/// ImGui frame has been presented and input returned to the game loop.
/// Returns true when a request was consumed (even if it proved stale).
bool take_deferred_action();

/// Clear raw item pointers and session-scoped notices across saves/new games.
void reset_session();

} // namespace gear
} // namespace ui2

#endif // TILES

#endif // CATA_SRC_CATA_IMGUI_UI2_GEAR_H
