#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_CHARACTER_H
#define CATA_SRC_CATA_IMGUI_UI2_CHARACTER_H

#if defined( TILES )

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "type_id.h"

namespace ui2
{
namespace character
{

enum class tab_kind : int {
    stats = 0,
    skills = 1,
    traits = 2,
    bionics = 3,
    effects = 4,
};

struct stats_snapshot {
    int str = 0;
    int str_base = 0;
    int dex = 0;
    int dex_base = 0;
    int intel = 0;
    int intel_base = 0;
    int per = 0;
    int per_base = 0;
    int speed = 0;
    int pain = 0;
    int stamina = 0;
    int stamina_max = 0;
    int power_kj = 0;
    int max_power_kj = 0;
};

struct panel_size {
    float width = 0.0f;
    float height = 0.0f;
};

enum class row_kind : std::uint8_t {
    skill,
    perk,
    mutation,
    bionic,
    effect,
};

/// One logical row of the active list tab. `key` is stable across rebuilds and
/// identifies the underlying skill/perk/mutation/bionic/effect for selection and
/// tests; `name` is the filtered display text.
struct row_info {
    row_kind kind = row_kind::skill;
    std::string key;
    std::string name;
    std::string meta;
    std::string suffix;
    bool switchable = false;
    bool enabled = false;
    int level = 0;
};

/// Screen-space rectangle of one inline row switch from the last drawn frame.
struct switch_rect {
    int display_row = -1;
    std::string key;
    float x = 0.0f;
    float y = 0.0f;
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
    tab_prev,
    tab_next,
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

/// Explicit Tab focus order table: top tabs/shortcuts -> filter -> list ->
/// per-row switch -> legacy button -> wraps back to top.
enum class focus_slot : std::uint8_t {
    top = 0,
    filter = 1,
    list = 2,
    row_switch = 3,
    legacy = 4,
};

/// What the bar shows this frame. Every flag mirrors a dispatch predicate, so
/// the bar only advertises keys the same frame really handles.
struct keybar_context {
    bool has_list = false;
    bool has_rows = false;
    bool selected_switchable = false;
    bool filter_focused = false;
    bool help_open = false;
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
void reset_session();
void draw();
bool has_deferred_action();
bool take_deferred_action();

// Read-only query & interactive helpers exposed for UI and Catch2 tests.
auto read_stats_snapshot() -> stats_snapshot;
bool is_skill_training( const skill_id &id );
bool toggle_skill_training( const skill_id &id );
bool toggle_bionic( const bionic_id &id );
bool toggle_mutation( const trait_id &id );
void set_tab( tab_kind tab );
tab_kind current_tab();

/// Whether an installed activated bionic is currently powered. Passive bionics
/// and uninstalled ids report false; this is the single switch-state query the
/// panel and tests use.
auto bionic_enabled( const bionic_id &id ) -> bool;
/// Whether an installed activated mutation is currently active.
auto mutation_enabled( const trait_id &id ) -> bool;

/// Filter text backing the panel's filter box. Public so tests can drive the
/// exact same filter path as typing without queuing SDL text events.
void set_filter( const std::string &text );
auto filter_text() -> std::string;
void set_only_trained_skills( bool only );
auto only_trained_skills() -> bool;

/// Source rows of `tab` after the shared ui2::list::filtered_indices filter, in
/// display order. The stats tab has no list rows.
auto visible_rows( tab_kind tab ) -> std::vector<row_info>;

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
/// While the filter box owns the keys the line is the input hint instead of
/// list navigation; the two contexts never coexist.
auto keybar_text( const keybar_context &context ) -> std::string;

/// The live context of the current panel and its F1 layer state.
auto keybar_context_now() -> keybar_context;

/// Map one SDL key to a catalog entry through the same predicate as the bar.
auto key_for_key( int sdl_key, bool shift, const keybar_context &context )
-> std::optional<key_id>;

/// The explicit Tab focus order table (top -> filter -> list -> row switch ->
/// legacy) used by cycle_focus().
auto focus_order() -> std::vector<focus_slot>;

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

/// Inline row-switch rectangles captured from the last drawn frame, in draw
/// order. Exposed so real-event tests can click the same pixels the panel drew.
auto switch_rects_for_test() -> const std::vector<switch_rect> &; // *NOPAD*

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

/// Display index of the selected row in the active list tab, or -1 when the
/// active tab has no rows.
auto selected_row_index() -> int;

/// Stable key of the selected row, or empty when nothing matches.
auto selected_row_key() -> std::string;

/// Full metadata of the selected row when the active tab has one.
auto selected_row() -> std::optional<row_info>;

/// Rows per page in the last drawn list frame.
auto list_page_size() -> int;

/// First visible display row (page start) of the active list viewport.
auto list_start_index() -> int;

/// Y scroll of the list child in the last drawn frame.
auto list_scroll_y() -> float;

} // namespace character
} // namespace ui2

#endif // TILES

#endif // CATA_SRC_CATA_IMGUI_UI2_CHARACTER_H
