#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_MISSIONS_H
#define CATA_SRC_CATA_IMGUI_UI2_MISSIONS_H

#if defined( TILES )

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

class mission;

namespace ui2
{
namespace missions
{

enum class tab_kind : int {
    active = 0,
    completed = 1,
    failed = 2,
};

struct panel_size {
    float width = 0.0f;
    float height = 0.0f;
};

/// One mission projected into the shared list model. Source order is the
/// avatar's mission order; display order is the filtered view over it.
struct mission_row {
    int id = -1;
    std::string name;
    std::string description;
    bool tracked = false;
    auto operator==( const mission_row & ) const -> bool = default;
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
    tab_prev,
    tab_next,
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
    auto operator==( const key_entry & ) const -> bool = default;
};

/// Keyboard focus ring slots. Tab walks this fixed order and wraps around:
/// the three state tabs -> search -> list -> track button -> legacy button.
enum class focus_slot : std::uint8_t {
    tab_active = 0,
    tab_completed = 1,
    tab_failed = 2,
    search = 3,
    list = 4,
    track = 5,
    legacy = 6,
};

/// What the bar shows this frame. Every flag mirrors a dispatch predicate, so
/// the bar only advertises keys the same frame really handles.
struct keybar_context {
    bool has_rows = false;
    bool search_focused = false;
    bool help_open = false;
    focus_slot focus = focus_slot::list;
    tab_kind tab = tab_kind::active;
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

bool is_open();
void toggle();
void set_open( bool open );
void reset_session();
void draw();

/// True when the panel queued the legacy mission-list fallback or the shared
/// legacy global-keybindings screen.
bool has_deferred_action();

/// Run one queued legacy action from game::handle_action().
bool take_deferred_action();

/// Set the tracked mission immediately without closing the panel.
bool track_mission( mission *target );
void set_tab( tab_kind tab );
tab_kind current_tab();

/// Filter source rows by the case-insensitive substring `query` over
/// "name description", keeping source order. Display position -> source row
/// goes through ui2::list.
auto visible_indices( const std::vector<mission_row> &rows, const std::string &query )
-> std::vector<int>;

/// Snapshot of collect_missions(tab) for the current avatar.
auto rows_for_tab( tab_kind tab ) -> std::vector<mission_row>;

/// Row label exactly as the list draws it, including the `[追踪中] ` prefix.
auto row_text( const mission_row &row ) -> std::string;

/// Preferred window size clamped to the live draw space so 1920x1080 and
/// 1366x768 both show the whole panel without clipping.
auto preferred_panel_size( float display_w, float display_h, float font_scale = 1.0f )
-> panel_size;

/// The panel's complete key catalog, in bar order.
auto key_catalog() -> std::vector<key_entry>;

/// The exact entries the F1 table renders, in order. It is the same catalog
/// function, so the table and the dispatch can never list different keys.
auto key_table_entries() -> std::vector<key_entry>;

/// Whether the panel dispatches `id` in `context`. This is the single
/// predicate: the bar filter, the F1 table, key_for_key() and the handler all
/// call it, so a displayed key and a handled key cannot diverge.
auto key_handles( key_id id, const keybar_context &context ) -> bool;

/// The effect `id` has in `context`; returns `none` exactly when key_handles()
/// is false.
auto key_dispatch_effect( key_id id, const keybar_context &context ) -> key_effect;

/// The keys the bar lists for `context`, in fixed group order.
auto keybar_entries( const keybar_context &context ) -> std::vector<key_entry>;

/// Rendered bar text for `context`. While the search box owns the keys the
/// line is the input hint instead of list navigation; the two never coexist.
auto keybar_text( const keybar_context &context ) -> std::string;

/// The live context of the current panel and its F1 layer state.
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

/// Whether the F1 key table is logically open.
auto keys_help_open() -> bool;

/// True when ImGui's native keyboard navigation must stay enabled while this
/// panel draws (its F1 key table modal owns real ImGui buttons).
auto native_nav_allowed() -> bool;

/// Whether the last drawn frame actually drew a focus ring.
auto focus_ring_visible() -> bool;

/// Current focus ring slot.
auto focused_slot() -> focus_slot;

/// The F1 table's last row: a table-only entry that opens the shared legacy
/// global keybindings screen. key_handles() is false for it so the bar and the
/// dispatch never list it.
auto key_table_all_bindings() -> key_entry;

/// Activate the F1 table's last row: queue the shared legacy screen request and
/// close the table.
void activate_key_table_all_bindings();

/// True while the legacy global keybindings screen is waiting to be opened.
auto all_bindings_pending() -> bool;

/// Put the player back on this panel's F1 table once the legacy global
/// keybindings screen returns, so Escape unwinds one layer at a time.
void reopen_key_table_after_all_bindings();

/// Event-layer routing. Returns true when the panel owns the event.
auto handle_key( int sdl_key, bool shift, bool num_lock ) -> bool;

/// Id of the selected mission, or -1 when nothing matches.
auto selected_mission_id() -> int;

/// Name of the selected mission, or empty when nothing matches.
auto selected_mission_name() -> std::string;

/// Ids of the currently visible rows in display order.
auto visible_mission_ids() -> std::vector<int>;

/// Row labels of the currently visible rows in display order.
auto visible_row_texts() -> std::vector<std::string>;

/// Label of the track button for the current selection; empty when the track
/// button is not shown (non-active tab or no selection).
auto track_button_text() -> std::string;

/// Empty-list line; empty string while matching rows are listed.
auto empty_state_text() -> std::string;

/// Y scroll of the list child in the last drawn frame.
auto list_scroll_y() -> float;

/// Display row at the top of the current list page.
auto list_page_start() -> int;

/// Replace the search field text for deterministic tests.
void set_search_for_test( const std::string &query );

} // namespace missions
} // namespace ui2

#endif // TILES

#endif // CATA_SRC_CATA_IMGUI_UI2_MISSIONS_H
