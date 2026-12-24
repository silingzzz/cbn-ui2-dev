#ifndef CATA_IMGUI_UI2_MESSAGES_H
#define CATA_IMGUI_UI2_MESSAGES_H

#if defined( TILES )

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ui2
{
namespace messages
{

/// One cleaned message source row. Source order is oldest first; the panel's
/// display order is newest first.
struct message_row {
    std::string timestamp;
    std::string text;
};

struct panel_size {
    float width = 0.0f;
    float height = 0.0f;
};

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
    focus_next,
    activate_focus,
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
    auto operator==( const key_entry & ) const -> bool = default;
};

/// Keyboard focus ring slots. Tab walks this fixed order and wraps around.
enum class focus_slot : std::uint8_t {
    search = 0,
    list = 1,
    legacy = 2,
    clear = 3,
};

/// What the bar shows this frame. Every flag mirrors a dispatch predicate, so
/// the bar only advertises keys the same frame really handles.
struct keybar_context {
    bool has_rows = false;
    bool search_focused = false;
    bool help_open = false;
    bool confirm_open = false;
    focus_slot focus = focus_slot::list;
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
void draw();

/// True when the panel queued a game-state action that must run outside ImGui.
bool has_deferred_action();

/// Run one queued action from game::handle_action(); returns true if consumed.
bool take_deferred_action();

/// Clear selection, pending state and notices across saves/new games.
void reset_session();

/// Filter source rows by the case-insensitive substring `query` over
/// "timestamp text", then reverse to display newest first. Each entry is the
/// source row index, so display position -> source row goes through ui2::list.
auto visible_indices( const std::vector<message_row> &rows, const std::string &query )
-> std::vector<int>;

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

/// Rendered bar text for `context`, e.g. "↑ 上移 · ↓ 下移 · F1 键位表".
/// While the search box owns the keys the line is the input hint instead of
/// list navigation; the two contexts never coexist.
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

/// Whether the F1 key table is logically open.
auto keys_help_open() -> bool;

/// Whether the clear-record confirmation layer is open.
auto confirm_clear_open() -> bool;

/// True when ImGui's native keyboard navigation must stay enabled while this
/// panel draws: its main window uses the panel's own focus ring, while the
/// confirmation and F1 key-table modals own real ImGui buttons.
auto native_nav_allowed() -> bool;

/// Whether the last drawn frame actually drew a focus ring.
auto focus_ring_visible() -> bool;

/// Current focus ring slot.
auto focused_slot() -> focus_slot;

/// The F1 table's last row: a table-only entry that opens the shared legacy
/// global keybindings screen. key_handles() is false for it so the bar and the
/// dispatch never list it.
auto key_table_all_bindings() -> key_entry;

/// Activate that row: queue the shared legacy screen request and close the
/// table. The drawn button calls it; the tests use it to assert the layer
/// switch without running the legacy UI loop.
void activate_key_table_all_bindings();

/// True while the legacy global keybindings screen is waiting to be opened.
auto all_bindings_pending() -> bool;

/// Put the player back on this panel's F1 table once the legacy global
/// keybindings screen returns, so Escape unwinds one layer at a time.
void reopen_key_table_after_all_bindings();

/// Event-layer routing. Returns true when the panel owns the event.
auto handle_key( int sdl_key, bool shift, bool num_lock ) -> bool;

/// Source row index of the selected display row, or -1 when nothing matches.
auto selected_source_index() -> int;

/// Selected source row's timestamp and text; empty fields when none matches.
auto selected_message() -> message_row;

/// Count line exactly as rendered, e.g. "显示 3 / 5 条".
auto counts_text() -> std::string;

/// Empty-list line; empty string while matching rows are listed.
auto empty_state_text() -> std::string;

/// Y scroll of the list child in the last drawn frame.
auto list_scroll_y() -> float;

/// Replace the source rows for deterministic tests without touching the live
/// message log. reset_session() restores live reading.
void set_rows_for_test( std::vector<message_row> rows );

/// Open the clear-record confirmation layer (the clear button and activate
/// focus both call it).
void request_clear_confirm();

/// Accept the confirmation: queue the deferred clear and reflect the empty log
/// immediately. Returns false when no confirmation is open.
auto accept_clear_confirm() -> bool;

/// Cancel the confirmation layer without touching rows, selection or scroll.
void cancel_clear_confirm();

} // namespace messages
} // namespace ui2

#endif // TILES

#endif // CATA_IMGUI_UI2_MESSAGES_H
