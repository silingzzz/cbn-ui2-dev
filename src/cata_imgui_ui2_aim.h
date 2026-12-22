#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_AIM_H
#define CATA_SRC_CATA_IMGUI_UI2_AIM_H

#if defined( TILES )

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "aim_snapshot.h"

/// One checked batch submission and its move target live in aim_action.h; only
/// references and return types are needed here.
struct aim_batch_plan;
struct aim_move_target;

namespace ui2
{
namespace gear
{
struct container_key;
} // namespace gear

namespace aim
{

/// One inline row action. Mirrors the buttons in the row action strip.
enum class row_action : std::uint8_t {
    use,
    eat,
    wear,
    takeoff,
    drop,
};

/// One direct row hotkey. E/W/T/D poll the player's DEFAULTMODE bindings for
/// eat/wear/take_off/drop, so a rebind moves the shortcut with it and the
/// built-in E/W/T/D is only the fallback when no pollable binding exists.
/// Enter keeps this panel's use key. C (put into a container) is panel-local:
/// the game has no container keybinding to follow, so C itself is fixed.
/// Note: the classic inventory AIM gives e/t/c to examine/category/change-side,
/// so these are NOT the old AIM keys; they follow the gameplay bindings above.
enum class row_hotkey : std::uint8_t {
    none,
    use,
    eat,
    wear,
    takeoff,
    drop,
    container,
};

/// Everything the hotkey guard needs, as named fields. A bool list would let a
/// swapped argument silently weaken the guard; required fields force a name.
struct aim_hotkey_context {
    bool panel_open = false;
    bool window_focused = false;
    bool popup_open = false;
    bool row_selected = false;
    bool any_item_active = false;
    bool text_input_wanted = false;
    bool control_down = false;
    bool alt_down = false;
};

/// ImGui key the panel currently polls for `hotkey`: the DEFAULTMODE binding
/// for E/W/T/D when it is a single unmodified keyboard key, otherwise the
/// panel default. C and Enter are panel-local.
auto aim_row_hotkey_key( row_hotkey hotkey ) -> int;

/// Translate a keybinding keycode to the ImGui key this panel can poll. Returns
/// ImGuiKey_None for keys a row shortcut cannot represent.
auto aim_game_key_to_imgui_key( int game_key ) -> int;

/// Map one ImGui key to the row hotkey it names. Uses the same resolved table
/// as draw(), so a regression can assert the mapping without a frame.
auto aim_row_hotkey_for_imgui_key( int imgui_key ) -> row_hotkey;

/// Whether a direct row hotkey may run: the panel window is focused, no popup
/// is up, a row is selected, no widget is active (a focused search box owns its
/// letters), no text input is wanted and Ctrl/Alt shortcuts stay with the panel.
auto aim_hotkey_allowed( const aim_hotkey_context &context ) -> bool;

/// Run one hotkey against the current selection with the same availability
/// rules as the inline buttons. Returns true when it queued an action or opened
/// the container picker; a refusal sets status_text() and returns false.
auto apply_row_hotkey( row_hotkey hotkey ) -> bool;

/// Footer hint for the current selection, e.g. "E 吃  W 穿  D 丢下  Enter 使用".
/// Only the actions the selected row can use right now are listed. Takes the
/// frame's snapshot so the hint does not rebuild it.
auto hotkey_hint( const aim_snapshot &snap ) -> std::string;

/// Telemetry for the last hotkey the panel applied, refusals included.
struct aim_hotkey_event {
    row_hotkey hotkey = row_hotkey::none;
    std::string row_key;
    bool accepted = false;
};
auto last_hotkey_event() -> aim_hotkey_event;

/// Test hook: the next draw focuses the search box, so a test can type into it
/// the way a player does instead of writing the buffer directly.
void focus_search_for_test();
/// Test hook: the next draw drops the active widget (the search box), so a test
/// can compare "typing into the box" with "the same key on the selected row".
void clear_search_focus_for_test();
/// Test hook: open or close the ground-items window so a regression can focus
/// it and assert the key bar stops advertising row actions.
void set_ground_open_for_test( bool open );
auto search_keyword() -> std::string;

/// PR-2A AIM-2: real backpack view plus a one-item move command.
/// The command only builds ACT_MOVE_ITEMS; all placement rules stay in the game.
void draw();

/// Development-preview entry point (the demo window button toggles this).
void toggle();
auto is_open() -> bool;
void set_open( bool open );

/// Queue one row action through the same path the inline buttons use. Returns
/// false when the row no longer resolves to a live item.
auto queue_row_action( const aim_row &row, row_action action ) -> bool;

/// Queue "move into container" for a structural target from
/// ui2::gear::container_targets(). The target is re-resolved when applied.
auto queue_container_action( const aim_row &row, const ui2::gear::container_key &container ) -> bool;

/// Last player-facing status line (queue result, refusal reason, completion).
auto status_text() -> std::string;

/// What the right-hand detail pane's "移动 1–N 件到地图" block drew in the last
/// drawn frame. The block belongs to the selected row: `visible` is false when
/// the row cannot be moved to the map (worn/wielded) and nothing is batch
/// checked, in which case only the refusal line is drawn. `amount` is the value
/// the amount field showed, `amount_max` the cap it was clamped against,
/// `row_name` the plain (colour-tag free) name it printed and `active_item_line`
/// whether the "当前物品：" line was actually submitted, so a regression can
/// assert the block follows the selection instead of the last prompt.
struct aim_move_panel_state {
    bool valid = false;
    bool visible = false;
    bool batch = false;
    bool active_item_line = false;
    int amount = 1;
    int amount_max = 0;
    std::string row_key;
    std::string row_name;
};
auto move_panel_state() -> aim_move_panel_state;

/// Screen-space rectangles recorded by the last drawn frame for the footer
/// status line. `panel` is the whole AIM window, `clip` is the window's content
/// clip rectangle and `text` is the status text's own item rect. Test telemetry:
/// the footer used to be laid out below a fill-height child and the 560 px
/// panel clipped it, so a regression can assert the text is really inside both.
struct aim_status_geometry {
    bool valid = false;
    aim_rect panel;
    aim_rect clip;
    aim_rect text;
};
auto status_geometry() -> aim_status_geometry;

/// The footer status line exactly as the last drawn frame rendered it, after
/// fitting it to the panel width. Empty until a frame draws the footer. Test
/// telemetry: a truncated line can be asserted to end in the ellipsis and to
/// keep its omitted-count suffix whole.
auto status_shown_text() -> std::string;

/// One row action as offered by the shared row-action list. The inline action
/// strip and the right-click context menu both iterate the same list, so
/// `action_id`, `label`, `enabled` and `reason` are identical on both surfaces.
struct aim_row_action_state {
    std::string action_id;
    std::string label;
    bool enabled = false;
    std::string reason;
    aim_rect rect;
};

/// Context-menu telemetry recorded while the popup is drawn. `items` are the
/// row's inline actions in strip order (disabled ones included); the cancel
/// entry is recorded separately because it is not a row action.
struct aim_context_menu_state {
    bool valid = false;
    bool open = false;
    std::string row_key;
    aim_rect window;
    aim_rect pointer;
    std::vector<aim_row_action_state> items;
    bool cancel_visible = false;
    aim_rect cancel_rect;
};

/// Actions the inline strip drew for `row_key` in the last frame, in strip
/// order. Test hook: a context-menu regression compares its items with this
/// exact list instead of a separate expectation.
auto inline_row_actions_for_test( const std::string &row_key ) ->
std::vector<aim_row_action_state>;

/// State of the item-row context menu from the last drawn frame. Test hook for
/// the same-source, hit-rect and bounds assertions.
auto context_menu_state_for_test() -> const aim_context_menu_state &;

/// Drawn overlay frames an inline action's held footer line stays on screen
/// before the next queued notice advances: long enough to read (about half a
/// second at 60 fps), short enough that a refusal still appears quickly.
inline constexpr int status_hold_frames = 30;

#ifdef CBN_TEST_UI_PROBE
/// Test hook: how many drawn frames a held line stays on screen. Tests derive
/// their pump bounds from this instead of embedding the frame count. Test
/// builds only: the production object carries no such symbol.
inline auto status_hold_frames_for_test() -> int
{
    return status_hold_frames;
}
#endif

/// Test hook: hold `text` and queue `notices` behind it exactly as several
/// actions inside one drawn frame would, so the FIFO, its overflow count and the
/// close/reset path can be asserted without one real action per notice.
void hold_status_for_test( const std::string &text, std::vector<std::string> notices );

/// Test hook: post one derived notice through the same path a per-frame batch
/// notice takes, so a test can assert what arrives while a notice is on screen.
void post_status_notice_for_test( const std::string &msg );

/// Stable row key of the current selection, empty when nothing is selected.
/// Test/telemetry hook: lets a regression assert that an inline action kept
/// the same instance selected instead of falling back to the old key.
auto selected_key() -> std::string;

/// Index of the selected snapshot row, -1 when nothing is selected. Same
/// telemetry role as `selected_key()`.
auto selected_index() -> int;

/// Select snapshot row `index` through the list's own path, recording its
/// key and carried-selection anchor. The draw calls the same function from its
/// click / keyboard handlers, so tests can drive selection without a frame.
void select_row( const aim_snapshot &snap, int index );

/// Re-run the per-frame identity check of the selected row against `snap` and
/// adopt, migrate or clear it. `draw()` calls this once per frame; exposing it
/// lets a test assert the clearing path (including the ambiguous refusal)
/// without laying out a window.
void revalidate_selection( const aim_snapshot &snap );

/// Add or remove `index` from the checked batch through the list's own path,
/// recording the same carried-selection anchor a selected row keeps. Returns
/// whether the row is checked afterwards. `draw()` calls the same toggle from
/// the row checkbox and select-all, so a test drives the real identity record.
auto toggle_checked_row( const aim_snapshot &snap, int index ) -> bool;

/// Re-run the per-frame identity check of every checked row against `snap`: a
/// shifted stack keeps its check, a row that left the list drops only that
/// entry, and an ambiguous identity keeps its check (the batch planner skips it
/// and reports the count instead of shrinking the batch silently). `draw()`
/// calls this once per frame; exposing it lets a test assert the
/// restack/collision behaviour without laying out a window.
void revalidate_checks( const aim_snapshot &snap );

/// Stable row keys of the checked batch after the last re-validation, in the
/// order the rows were checked. Test/telemetry hook for batch anchoring.
auto checked_keys() -> std::vector<std::string>;

/// Carried-selection records of the checked batch, in check order. Test hook for
/// "same row" assertions: a backpack key is slot + type only, so identity has to
/// come from the anchor, not from comparing key strings.
auto checked_anchors() -> std::vector<aim_carried_selection>;

/// Number of checked rows after the last re-validation.
auto checked_count() -> int;

/// Plan the checked batch against `snap`: resolve each check through the same
/// identity rule the rows use, keep one request per resolvable backpack row and
/// count the checks it must skip. Read-only. `aim_batch_plan` is defined in
/// aim_action.h next to `aim_move_request`.
auto plan_checked_batch( const aim_snapshot &snap, int amount ) -> aim_batch_plan;

/// Queue the checked batch to `target`. Rows the plan skips keep their checks
/// and are named with a count in the status line; nothing is moved for them.
auto queue_checked_batch( const aim_snapshot &snap, int amount,
                          const aim_move_target &target ) -> aim_batch_plan;

/// True when the panel queued the legacy inventory fallback.
bool has_deferred_action();

/// Run the queued legacy inventory fallback from game::handle_action().
bool take_deferred_action();

/// Restore the overlay once a submitted activity finished (the overlay is
/// hidden while the map shows the activity progress bar).
auto poll_activity_hold() -> bool;

/// Clear queued actions and the selection across saves/new games.
void reset_session();

/// One list-navigation request queued at the SDL event layer. Movement is
/// applied on the next draw against the freshly filtered row list, so a key
/// press is never lost just because it was released between overlay frames.
struct aim_nav_request {
    int delta = 0;
    bool to_home = false;
    bool to_end = false;
    auto is_empty() const -> bool { return delta == 0 && !to_home && !to_end; }
};

/// One list movement a raw SDL keycode can request.
enum class aim_nav_action : int {
    none,
    up,
    down,
    page_up,
    page_down,
    home,
    end
};

/// Resolve a raw SDL keycode to a list action. Arrows and the numpad equivalents
/// are always accepted; any other key is resolved through the game's UILIST
/// UP/DOWN/PAGE_UP/PAGE_DOWN bindings, so a rebind keeps working.
auto aim_nav_action_for_key( int sdl_key ) -> aim_nav_action;

/// Group a key is listed under in the persistent key bar and the F1 table.
enum class aim_key_group : std::uint8_t {
    nav,
    row_action,
    batch,
    search_panel,
};

/// One key the panel really handles. It is the single record the key bar, the
/// F1 table, the draw-time dispatch and the tests all read, so a displayed key
/// cannot drift from a handled one.
enum class aim_key_id : std::uint8_t {
    nav_up,
    nav_down,
    nav_page_up,
    nav_page_down,
    nav_home,
    nav_end,
    row_wear,
    row_takeoff,
    row_container,
    row_drop,
    row_eat,
    row_use,
    batch_select_all,
    batch_move,
    help_keys,
    dismiss,
    /// The F1 table's notification-history row. It is not a key: it opens the
    /// panel's notification history overlay, so the bar and dispatch never own
    /// it. It sits immediately before `all_bindings`.
    notice_history,
    /// The F1 table's last row. It is not a key: it opens the legacy global
    /// keybindings screen, so the bar and the dispatch never own it.
    all_bindings,
};

/// One catalog entry. `imgui_key` is set for draw-level keys, `sdl_key` for the
/// event-layer navigation keys; `ctrl` marks a Ctrl chord. `bar_action` is the
/// short bar text and may contain one %d for the checked count, `action` is the
/// longer F1-table description.
struct aim_key_entry {
    aim_key_id id = aim_key_id::dismiss;
    aim_key_group group = aim_key_group::search_panel;
    std::string label;
    std::string action;
    std::string bar_action;
    int imgui_key = 0;
    int sdl_key = 0;
    row_hotkey hotkey = row_hotkey::none;
    aim_nav_action nav = aim_nav_action::none;
    bool ctrl = false;
    /// Extra table-only explanation drawn next to the row. Empty for keys; the
    /// `all_bindings` row is the only entry that uses it.
    std::string hint;
};

/// The panel's complete key catalog. Row letters resolve through the player's
/// DEFAULTMODE bindings exactly like dispatch, so a rebind reaches the bar and
/// the table too.
auto aim_key_catalog() -> std::vector<aim_key_entry>;

/// Look one catalog entry up by id. Returns a default entry (empty label) when
/// the id is unknown, so callers never need a second constant.
auto aim_key_by_id( aim_key_id id ) -> aim_key_entry;

/// What the persistent key bar shows this frame. Named fields: a swapped bool
/// would silently advertise an action key while the search box owns the letters.
/// `focused_row` is the dispatch's own focused_row_index test, `row_key_allowed`
/// its row Return fallback, and the input/focus fields mirror
/// aim_hotkey_allowed(), so the bar cannot outlive the dispatch guards.
struct aim_keybar_context {
    bool row_selected = false;
    int checked = 0;
    bool search_focused = false;
    bool popup_open = false;
    bool help_open = false;
    bool container_picker_open = false;
    bool window_focused = true;
    bool focused_row = false;
    bool row_key_allowed = true;
    /// The ring is on the row's own Selectable, not on its checkbox or strip, so
    /// Enter activates that row instead of a widget.
    bool row_activation = false;
    bool any_item_active = false;
    bool control_down = false;
    bool alt_down = false;
    bool move_pending = false;
};

/// The keys the bar lists for `context`, in display order. This is also the
/// definition of "handled right now": draw(), the event layer and the bar all
/// call `aim_key_handles` before acting or rendering a key.
auto aim_keybar_entries( const aim_keybar_context &context ) -> std::vector<aim_key_entry>;

/// Whether the panel dispatches `id` in `context`. This is the single predicate:
/// the bar filter, the draw-time dispatch and the event-layer navigation guard
/// all call it, so a displayed key and a handled key cannot diverge.
auto aim_key_handles( aim_key_id id, const aim_keybar_context &context ) -> bool;

/// Whether a row action may run at all in `context` (focused panel, no popup,
/// no active widget, no text input, no Ctrl/Alt, a selected row). `aim_handles`
/// builds the row-letter answer from this same test.
auto aim_row_action_ready( const aim_keybar_context &context ) -> bool;

/// Rendered key bar text for `context`, e.g.
/// "W 穿 · T 脱 · C 放入容器 · D 丢下 · E 吃/喝 · Enter 使用".
auto aim_keybar_text( const aim_keybar_context &context ) -> std::string;

/// The live context of the current drawn frame. `focused_row`,
/// `row_key_allowed` and `row_activation` come from the row list's own dispatch
/// state.
auto aim_keybar_context_now( const aim_snapshot &snap, bool focused_row,
                             bool row_key_allowed, bool row_activation ) -> aim_keybar_context;

/// The bar text exactly as the last drawn frame rendered it. The line wraps
/// instead of truncating, so this is the whole advertised set.
auto aim_keybar_shown_text() -> std::string;

/// Whether the persistent key bar is enabled (UI2_KEYBAR). Read on every draw
/// so a settings change reaches the next frame; exposed so a test can assert
/// the gate without a frame.
auto keybar_enabled() -> bool;

/// Screen-space rectangles recorded by the last drawn frame for the key bar.
struct aim_keybar_geometry {
    bool valid = false;
    aim_rect panel;
    aim_rect clip;
    aim_rect text;
};
auto keybar_geometry() -> aim_keybar_geometry;

/// Y scroll of the item list child in the last drawn frame. The F1 overlay is
/// modal, so opening and closing it must not move this (nor the selection or
/// the checked batch).
auto aim_list_scroll_y() -> float;

/// Whether the F1 key table was open in the last drawn frame.
auto aim_keys_help_open() -> bool;

/// Screen-space rectangles recorded by the last drawn frame for the F1 key
/// table. `window` is the modal popup, `body` its scrolling child. The table is
/// sized and centred from `ImGuiIO::DisplaySize` every frame, so a regression
/// can assert it fits 1366x768 (and still fits after a 1920->1366 resize)
/// without a renderer. `widest_row` against `row_width` separates a row that
/// scrolls from one whose text is cut off at the right edge.
struct aim_key_table_geometry {
    bool valid = false;
    aim_rect window;
    aim_rect body;
    /// Rect of the table's last row (the all-bindings button and its hint). A
    /// row whose `y1` passes `window.y1` is drawn outside the popup and clipped,
    /// which is what made the last entry invisible while it was still reachable
    /// with Tab.
    aim_rect footer;
    /// Rect of the notification-history row drawn immediately above the footer.
    /// Keeps the "all bindings is last" order checkable on the drawn table too.
    aim_rect notice_history;
    /// Widest catalog row and the width the body leaves for a row. A row wider
    /// than `row_width` is cut at the right edge: the body has no horizontal
    /// scrollbar, so that tail is text the player cannot read.
    float widest_row = 0.0f;
    float row_width = 0.0f;
    /// The rows need more height than the body: they scroll, which is the
    /// intended behaviour and not a clip.
    bool body_scroll_y = false;
};
auto key_table_geometry() -> aim_key_table_geometry;

/// Open the shared settings overlay from the F1 key table. The table closes so
/// the settings window is not buried behind a modal popup; both entries (this
/// one and the F10 shell) call the same ui2::settings state.
void open_settings_from_key_table();

/// The F1 table's last row: a table-only entry (no key of its own) that opens
/// the legacy global keybindings screen. It is the last entry of
/// aim_key_catalog() and aim_key_handles() is false for it, so the bar and the
/// dispatch never list it. Its text and its activation path are the shared
/// ui2::all_bindings ones, the same the pickup panel's table uses.
auto aim_key_table_all_bindings() -> aim_key_entry;

/// Activate that row: queue the shared legacy screen request and close the
/// table. The drawn button calls it; the tests use it to assert the state
/// switch without running the legacy UI loop.
auto activate_key_table_all_bindings() -> void;

/// True while the legacy global keybindings screen is waiting to be opened by
/// take_deferred_action(), i.e. the footer row was activated.
auto all_bindings_pending() -> bool;

/// Put the player back on this panel's F1 table once the legacy global
/// keybindings screen returns, so Escape unwinds one layer at a time
/// (global table -> panel table -> panel). take_deferred_action() calls it; the
/// tests use it to drive the layering without the legacy UI loop.
auto reopen_key_table_after_all_bindings() -> void;

/// The F1 table's row immediately before all bindings: a table-only entry
/// (no key of its own) that opens the notification history overlay.
/// aim_key_handles() is false for it, so the key bar and dispatch never list
/// it. Its action is exactly "通知历史…".
auto aim_key_table_notice_history() -> aim_key_entry;

/// Activate the notification-history row: close the key table and open the
/// notification history overlay on the next drawn frame. The drawn button
/// calls it; tests use it to assert the state switch without a click.
auto activate_key_table_notice_history() -> void;

/// Raw notification texts kept for this panel session, newest first, capped
/// at 50 entries. Repeats folded into an omitted count appear once per press,
/// and notices dropped by the queue overflow still appear with their raw text.
auto notice_history_entries() -> std::vector<std::string>;

/// True once more than 50 notifications were emitted this session and the
/// oldest were dropped; the history overlay then shows its top note.
auto notice_history_truncated() -> bool;

/// Whether the notification history overlay was open in the last drawn frame.
auto notice_history_open() -> bool;

/// The top note exactly as the last drawn frame rendered it ("仅保留最近 50 条"),
/// or empty when nothing was dropped.
auto notice_history_shown_note() -> std::string;

/// The empty-state line exactly as the last drawn frame rendered it ("暂无通知"),
/// or empty when the overlay showed entries instead.
auto notice_history_shown_empty_text() -> std::string;

/// Screen-space rectangle of the notification history popup in the last drawn
/// frame; invalid when the overlay is closed.
auto notice_history_window() -> aim_rect;

/// Last key the panel actually dispatched, for the "bar text vs handled keys"
/// regression. `dismiss` is a real key, so an explicit has_last_handled_key()
/// tells "nothing dispatched yet" apart from "Esc was dispatched".
auto last_handled_key() -> aim_key_id;
auto has_last_handled_key() -> bool;

/// Queue one navigation key for the AIM list. Up/Down/PageUp/PageDown/Home/End
/// and their numpad equivalents are consumed so they can never reach the paused
/// game as movement. Returns false (and queues nothing) when the panel is
/// closed, a text field owns the key, or an ImGui popup is open.
auto handle_key( int sdl_key, bool text_input ) -> bool;

/// Consume the accumulated navigation request. draw() calls this once per
/// frame; tests use it to assert what the event layer captured.
auto take_nav_request() -> aim_nav_request;

/// Seconds the pointer must rest on a truncated row name before the full-name
/// tooltip appears. Production and tests share this one value so the acceptance
/// criterion (>= 0.3 s) cannot drift from the drawn behaviour.
inline constexpr double row_tooltip_delay_seconds = 0.3;

/// Hover state for the truncated-row tooltip. `key` is the stable row key the
/// pointer rested on last frame; `since` is the time that rest started.
struct aim_row_hover_timer {
    std::string key;
    double since = 0.0;
};

/// Advance the truncated-row tooltip timer. Returns true once the same row has
/// been hovered for at least `row_tooltip_delay_seconds`. An empty key, a row
/// whose name is not truncated, or a key change restarts the wait, so sweeping
/// the pointer across the list never flashes a tooltip and leaving clears it.
auto aim_row_tooltip_ready( aim_row_hover_timer &timer, std::string_view hovered_key,
                            bool truncated, double now ) -> bool;

/// Test hook: the fitter the row name column uses, exposed so a regression can
/// assert the result ends in an ellipsis and stays within the column width
/// under a real ImGui font context.
auto fit_row_name_for_width( std::string_view text, float max_width ) -> std::string;

/// Test hook: item rows the last drawn frame laid out. Category headers are not
/// rows, so two separate long-name items must report 2.
auto drawn_row_count_for_test() -> int;

/// Test hook: the pixel band one row occupied in the last drawn frame. A test
/// that drives the pointer over a real row reads the same rectangle the panel
/// hit-tests instead of guessing a layout offset. A row that was not drawn
/// returns a default band with `row == -1`.
auto drawn_row_band_for_test( int row ) -> aim_row_band;

/// Test hook: the row/button rectangles the panel recorded for the last drawn
/// frame. A test uses it to prove which control owned a point (for example that
/// the row's manual hit table does not cover the checkbox column), instead of
/// assuming the layout.
auto hit_table_for_test() -> const aim_hit_table &;

/// Queue one left-button event captured at the SDL event layer, already in the
/// draw space the list is laid out in. Exactly one frame consumes the buffer:
/// the draw takes it when the list was laid out, and every non-drawing frame
/// calls `discard_pending_clicks()` instead, so a click never crosses a frame
/// boundary. This keeps a press and release that both arrive between two overlay
/// frames from being lost, while a click made over a collapsed or protected
/// panel is dropped instead of replayed in a batch later.
void queue_mouse_button( bool down, float x, float y );

/// Drop the clicks captured for a frame that does not draw the list and forget
/// any half-click remembered earlier. Called from the frame loop for resume /
/// protection frames and for any frame where the overlay is not drawn; the
/// aim draw calls it itself when its window is collapsed.
void discard_pending_clicks();

} // namespace aim
} // namespace ui2

#endif // TILES

#endif // CATA_SRC_CATA_IMGUI_UI2_AIM_H
