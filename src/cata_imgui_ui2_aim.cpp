#include "cata_imgui_ui2_aim.h"

#if defined( TILES )

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <iterator>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <imgui.h>
#include <imgui_internal.h>
#include <SDL3/SDL.h>

#include "aim_action.h"
#include "aim_snapshot.h"
#include "avatar.h"
#include "avatar_action.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_craft.h"
#include "cata_imgui_ui2_gear.h"
#include "cata_imgui_ui2_layout.h"
#include "cata_imgui_ui2_messages.h"
#include "cata_imgui_ui2_settings.h"
#include "cata_imgui_ui2_shell.h"
#include "cata_imgui_ui2_text.h"
#include "cata_imgui_ui2_zone.h"
#include "character.h"
#include "debug.h"
#include "examine_item_menu.h"
#include "game_inventory.h"
#include "input.h"
#include "inventory.h"
#include "item.h"
#include "item_move_skip.h"
#include "map/map.h"
#include "messages.h"
#include "options.h"
#include "output.h"
#include "string_formatter.h"
#include "translations.h"
#include "units.h"

namespace
{

// ---------------------------------------------------------------------------
// PR-2A AIM-2: real backpack view with a one-to-N item move command.
// 0.3 card 2: rows also carry in-place use / eat / wear / take-off / drop /
// container-transfer actions. Buttons only queue a request; game::handle_action
// consumes it after the ImGui frame, so the panel no longer waits for F10.
// ---------------------------------------------------------------------------

bool g_open = false;
// Set when the panel was just opened. The window must take keyboard focus on
// the next frame, otherwise the arrow-key row navigation below (which is gated
// on IsWindowFocused) never runs when the shell bar or another window was the
// last focused one.
bool g_focus_pending = false;
char g_search[64] = "";
std::string g_category;   // empty = all categories
int g_selected = -1;      // index into the snapshot rows of the current frame
std::string g_selected_key;   // stable row identity for re-validation
// Members of the selected stack at the moment it was selected. The key alone
// cannot tell "this stack moved" from "another same-type stack slid into the
// slot"; the members close that gap and drop charges/contents/rot changes.
aim_carried_selection g_selected_anchor;
int g_dest_index = 0;
int g_move_amount = 1;
bool g_move_pending = false;
// What the right pane's move block drew in the last frame. The block is the
// selected row's own control panel, so "what it showed" is a property of the
// row, not of the last prompt: a cancelled drop confirmation must leave it
// describing that row (or hidden for a row that cannot be moved unless a batch
// is checked), never a dead copy of the prompt.
ui2::aim::aim_move_panel_state g_move_panel;
bool g_ground_open = false;
int g_ground_target = 0;   // index into aim_move_targets()
int g_selected_ground = -1;
bool g_pickup_pending = false;
std::string g_status = "选中行后用行内按钮；回车=使用；Esc=返回地图";
// An inline action's success line is held for status_hold_frames so the next
// frame's derived batch notice cannot hide what just happened. Only notices
// queue behind it (`post_status_notice`); any other writer ends the hold and
// drops the queued notices rather than replacing that newer message. A hold can
// outlive one action, so notices that may wait behind one held line are a FIFO;
// the oldest past this limit is dropped and counted.
constexpr std::size_t status_notice_limit = 4;
constexpr std::size_t notice_history_limit = 50;
struct aim_notice_history {
    /// Raw notification texts in arrival order; the back is the newest.
    std::deque<std::string> entries;
    /// True once an older entry was dropped to stay under the cap, so the
    /// overlay can explain that only the newest 50 remain.
    bool truncated = false;
};
aim_notice_history g_notice_history;
/// Notification history overlay state, separate from the F1 key table: the
/// table closes before the history opens and Escape unwinds history -> panel.
bool g_notice_history_requested = false;
bool g_notice_history_shown = false;
std::string g_notice_history_note_shown;
std::string g_notice_history_empty_shown;
aim_rect g_notice_history_window;
/// Write one notification line and record its raw text (defined with the other
/// status helpers below; request_drop reports its refusals through it).
void set_status_notice( std::string msg );
struct aim_status_hold {
    std::string text;
    int frames = 0;
    std::deque<std::string> notices;
    std::size_t dropped_notices = 0;
};
aim_status_hold g_status_hold;
// The footer holds one line, so a run of identical refusals (five `E` presses on
// a non-food row, say) would otherwise replace itself with no trace of the
// copies. Remember the run's raw text and the exact line it produced: one more
// identical notice only updates the count in place. `g_status_repeat_line` is
// also the chain check: any other writer that replaces the footer makes it stale,
// so the next identical notice starts a fresh run instead of inheriting a count
// from text that is no longer on screen.
std::string g_status_repeat_base;
std::string g_status_repeat_line;
int g_status_repeat_extra = 0;

// Last direct hotkey a frame applied, refusal included. Test telemetry: a
// regression can assert which action a key resolved to without running it.
ui2::aim::aim_hotkey_event g_last_hotkey;
// Last catalog key the panel dispatched, and whether one ever was. The F1
// key-table regression drives every displayed key and compares this record, so
// "the bar shows it" and "the panel handles it" are the same statement.
ui2::aim::aim_key_id g_last_handled_key = ui2::aim::aim_key_id::dismiss;
bool g_has_handled_key = false;
// The F1 key table. `g_help_requested` opens the modal on the next frame;
// `g_help_shown` is the modal's state in the last drawn frame, so the outside
// F1 poll and the inside close path cannot both toggle it in one frame.
bool g_help_requested = false;
bool g_help_shown = false;
// Set by the table's "all bindings" row: the popup closes inside its own frame,
// then the legacy screen runs outside the frame and reopens this table after.
bool g_help_close_requested = false;
// Rectangles of the F1 key table and its scrolling body in the last drawn
// frame, plus whether the body scrolls. The table is sized from the draw space,
// so a regression asserts it stays inside 1366x768 and after a resize instead of
// trusting the constant.
ui2::aim::aim_key_table_geometry g_key_table_geometry;
// Key bar telemetry for the width judgement: the text as fitted and the three
// rectangles it can be compared against.
std::string g_keybar_shown;
ui2::aim::aim_keybar_geometry g_keybar_geometry;
// Scroll of the item list child in the last drawn frame. Opening the modal key
// table must not move it, so a regression reads it before and after.
float g_list_scroll_y = 0.0f;
// Set by the test hook and consumed by the toolbar, which focuses the search
// box before submitting it so a test types through the real InputText.
bool g_focus_search_pending = false;
// Set by the test hook and consumed inside the next frame: drops the search
// box's active id so the same key can reach the row handler.
bool g_clear_search_focus_pending = false;
// Footer rectangle recorded by the last drawn frame. The status line is the only
// place conflict/selection-loss messages reach the player, so a frame test can
// assert it is really inside the window instead of trusting the layout order.
ui2::aim::aim_status_geometry g_status_geometry;
// The fitted status line exactly as the last drawn frame rendered it. A long
// notice is truncated before drawing, so a regression can assert the cut really
// ends in the ellipsis instead of only checking the item rectangle.
std::string g_status_shown;
// Whether the last drawn frame's footer fell outside the content clip. Logged
// on the transition into overflow instead of every frame, so a layout
// regression is visible in the log without flooding it.
bool g_status_overflow = false;
// Checked rows. Each entry is the same carried-selection anchor the selected
// row keeps (key + member fingerprints), so a restack that shifts a stack's
// slot keeps the check while a colliding same-type stack that takes the slot is
// never adopted. Re-validated once per frame, like the selection.
std::vector<aim_carried_selection> g_checked_anchors;

/// Rows the key bar reserves at the current window width. The advertised set is
/// the widest the bar can get in this item state: focus and an open popup only
/// remove entries, so the list keeps its height when the F1 table opens and
/// closes. Cheap enough to recompute each frame and exact for the live font, so
/// 125% text (or a longer translation) reserves its second line instead of
/// drawing over the status line below.
auto keybar_reserved_rows() -> float
{
    const float line_height = std::max( 1.0f, ImGui::GetTextLineHeight() );
    const float width = ImGui::GetContentRegionAvail().x;
    const ui2::aim::aim_keybar_context widest{
        .row_selected = true,
        .checked = static_cast<int>( g_checked_anchors.size() ),
        .window_focused = true,
        .focused_row = true,
        .row_key_allowed = true,
        .row_activation = true,
    };
    const std::string text = ui2::aim::aim_keybar_text( widest );
    const ImVec2 size = ImGui::CalcTextSize( text.c_str(), nullptr, false, width );
    // Wrapped text is always a whole number of lines; rounding keeps a 1.0000001
    // line from stealing a row from the list.
    return std::max( 1.0f, std::round( size.y / line_height ) );
}

bool g_scroll_to_selected = false;
// Navigation captured at the SDL event layer, applied by draw() against the
// current filter. Keeping it out of ImGui's key state makes it independent of
// window focus and of whether a press+release fits inside one overlay frame.
ui2::aim::aim_nav_request g_nav_request;
// Last hover/mouse state reported by the aim_list trace. Emitting only on
// change keeps one line per pointer transition instead of 30 lines a second.
int g_traced_hover_row = -1;
int g_traced_hover_button = -1;
bool g_traced_list_hovered = false;
bool g_traced_mouse_down = false;
// Last pointer position printed by the hover trace. Every move is printed so the
// `pointer=` in a line always belongs to the `hit_dy` next to it.
ImVec2 g_traced_pointer( -1.0f, -1.0f );
// Button whose rect received the press. The panel completes the click itself
// when ImGui's own press/release pair did not survive two overlay frames; the
// key is row-slot + action-slot so it stays stable while the strip is redrawn.
int g_armed_button = -1;
// Draw-time row bands for the aimhover trace. Row bands cover the whole visual
// row (checkbox included) and keep the strip separate, so the trace can name the
// zone instead of only saying "no row here".
std::vector<aim_row_band> g_row_bands;
// Rest time of the pointer on a truncated row name. The full-name tooltip only
// appears after row_tooltip_delay_seconds, so sweeping the list does not flash
// popups; the timer is keyed by the row's stable key and cleared on leave.
ui2::aim::aim_row_hover_timer g_row_tooltip_timer;

/// One clickable action-strip button as it was drawn this frame. The trace prints
/// every rect so a click coordinate can be checked against the band it really
/// belongs to instead of the band the caller assumed.
struct aim_button_rect {
    std::string label;
    int row = -1;
    float x0 = 0.0f;
    float y0 = 0.0f;
    float x1 = 0.0f;
    float y1 = 0.0f;
};
std::vector<aim_button_rect> g_strip_rects;

/// Where the drawn pieces of one row's inline strip ended this frame. They are
/// reported separately so the row band, the button group and the
/// "不可用：…" line can never be conflated: the strip band used to span both and
/// made a 26 px button row look 56 px tall. The button group's own bottom comes
/// from the button rects, so only the reason line needs to be carried here.
struct aim_strip_extent {
    float reason_top = 0.0f;
    float reason_bottom = 0.0f;
};

/// Stable, localisation-independent ids for the inline action buttons. They
/// travel in the hit table and in the `aimhit` trace, so a log line can be
/// compared to a test without depending on the Chinese label.
enum class aim_strip_action : std::uint8_t {
    use,
    eat,
    wear,
    takeoff,
    drop,
    container,
};

/// One action button as drawn this frame, plus what to run when the
/// press/release pair resolves to it. `row_key` + `action_id` are the identity
/// the pair is matched on; the rectangle is only where it was this frame.
struct aim_action_binding {
    std::string row_key;
    std::string action_id;
    std::string label;
    aim_strip_action action = aim_strip_action::use;
    bool enabled = false;
    std::string reason;
};

/// Every row/button rectangle drawn this frame, rebuilt before the list loop.
/// The press is looked up here and the release is looked up again next frame,
/// so scroll and clipping are already part of each rectangle.
aim_hit_table g_hit_table;
std::vector<aim_action_binding> g_action_bindings;
/// Press remembered from the frame the button went down. The release must name
/// the same row/action to fire.
aim_hit_press g_hit_press;
/// Left-button events captured at the SDL layer, already converted into the
/// draw space. The list takes them once per frame against the frame's hit table,
/// and every frame empties the buffer whether or not the list was drawn: a click
/// whose down and up landed between two overlay frames is still one press and
/// one release, but a click made while the panel was collapsed or hidden dies in
/// its own frame instead of replaying over the next visible layout.
std::vector<aim_mouse_click> g_mouse_clicks;

/// Rect the last press happened in. A release only completes the click when it
/// lands in that *same* rect: if the list scrolls or the strip re-lays itself
/// between press and release, the button that moved under the pointer must not
/// run an action the user never pressed.
aim_rect g_armed_rect;
bool g_armed_rect_valid = false;

/// Ruler dump from the previous frame; the layout only changes with the scroll,
/// the selection or the filter, so an unchanged signature is printed once.
std::string g_rect_signature;

/// Why the selection changed. Only a keyboard move scrolls the list: a mouse
/// click on a row that is already on screen must never move the rows under the
/// pointer, which used to put the pointer on a strip button a frame later.
enum class aim_select_origin : std::uint8_t {
    mouse,
    keyboard,
    restore,
};

/// Index of the button under the pointer this frame, -1 for none. Read by the
/// hover trace so a click can be attributed to the button it really hit.
int g_hovered_button = -1;
std::string g_hovered_button_label;

enum class pending_kind {
    none,
    move,
    batch_move,
    pickup,
    legacy_inventory,
    use,
    eat,
    wear,
    takeoff,
    drop,
    to_container,
};

struct pending_action {
    pending_kind kind = pending_kind::none;
    aim_row row;
    int amount = 1;
    tripoint_rel_ms target = tripoint_rel_ms::zero();
    std::vector<aim_move_request> requests;
    tripoint_bub_ms ground = tripoint_bub_ms::zero();
    aim_ground_request ground_request;
    std::optional<ui2::gear::container_key> container;
};

pending_action g_pending;
bool g_activity_hold = false;
std::string g_drop_confirm_key;
bool g_open_drop_confirm = false;
// The drop modal was on screen in the previous frame. A prompt can disappear
// without running the cancel branch (ImGui-level close, panel teardown), and the
// footer must then fall back to the selection instead of keeping the prompt.
bool g_drop_confirm_shown = false;
bool g_open_container_popup = false;
// Row whose container picker is open, recorded when the picker is requested so
// the target does not depend on g_selected (the ring and the selection can be
// different rows). The picker resolves and commits through this key.
std::string g_container_row_key;
// Highlighted destination in the container picker: an index into the rows that
// can actually accept the item, so a disabled destination never receives the
// highlight. Kept here (instead of relying on ImGui navigation) because the
// picker opens from a button: ImGui's cursor starts outside a mouse-opened
// popup, so Down was spent entering it and the highlight never moved.
int g_container_cursor = -1;
// Set from draw() once the picker is on screen; the SDL event layer reads it to
// route Up/Down to the picker instead of the item list behind it.
bool g_container_picker_visible = false;

// Item-row context menu. One popup id is shared by every row so the position,
// open state and input gate cannot drift per row: a right click remembers the
// row key and pointer position, and the menu is drawn after the list.
bool g_row_menu_requested = false;
bool g_row_menu_open = false;
std::string g_row_menu_row_key;
ImVec2 g_row_menu_pos( 0.0f, 0.0f );
ui2::aim::aim_context_menu_state g_row_menu_state;
bool g_panel_layout_initialized = false;
float g_panel_layout_display_w = 0.0f;
float g_panel_layout_display_h = 0.0f;
float g_panel_layout_workspace_top = 0.0f;

void clear_row_context_menu()
{
    g_row_menu_requested = false;
    g_row_menu_open = false;
    g_row_menu_row_key.clear();
    g_row_menu_pos = ImVec2( 0.0f, 0.0f );
    g_row_menu_state = {};
}

auto to_kg( units::mass m ) -> double
{
    return static_cast<double>( units::to_gram( m ) ) / 1000.0;
}

auto to_l( units::volume v ) -> double
{
    return static_cast<double>( units::to_milliliter( v ) ) / 1000.0;
}

auto plain_name( const item &it ) -> std::string
{
    return ui2::plain_text( it.tname() );
}

auto plain_name_by_row( const aim_row &row ) -> std::string
{
    return remove_color_tags( row.name );
}

/// Byte length of the UTF-8 code point starting at `at`, clamped to the string.
auto utf8_codepoint_length( std::string_view text, std::size_t at ) -> std::size_t
{
    const auto lead = static_cast<unsigned char>( text[at] );
    const std::size_t length = lead < 0x80 ? 1 : lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
    return std::min( length, text.size() - at );
}

/// Prefix of the omitted-count suffix appended to the last queued notice. The
/// fitter recognises it so the count survives a line that is too wide to show
/// whole; both the writer and the fitter use this one spelling.
constexpr std::string_view omitted_count_prefix = "（另有 ";

/// Tail that closes the omitted-count suffix. The writer and the fitter's
/// recogniser share this one spelling instead of each carrying its own copy.
constexpr std::string_view omitted_count_tail = " 条已省略）";

/// Trailing "（另有 N 条已省略）", or an empty view when the line has none.
auto omitted_count_suffix( std::string_view text ) -> std::string_view
{
    const std::size_t at = text.rfind( omitted_count_prefix );
    if( at == std::string_view::npos || !text.ends_with( omitted_count_tail ) ) {
        return {};
    }
    const std::size_t digits_at = at + omitted_count_prefix.size();
    const std::size_t digits_end = text.size() - omitted_count_tail.size();
    if( digits_at >= digits_end ) {
        return {};
    }
    const std::string_view digits_text = text.substr( digits_at, digits_end - digits_at );
    const bool all_digits =
        std::ranges::all_of( digits_text, []( char c ) { return c >= '0' && c <= '9'; } );
    if( !all_digits ) {
        return {};
    }
    return text.substr( at );
}

/// Fit one display string into `max_width` pixels, appending an ellipsis instead
/// of letting it run past the edge. Used for row names (so they cannot run into
/// the count/weight columns) and for the footer status line (so a long notice
/// and its omitted-count suffix stay inside the panel clip instead of vanishing
/// mid-glyph). UTF-8 continuation bytes are never cut: only whole code points
/// are kept. A non-empty `suffix` that ends `text` is kept whole while it fits:
/// only the body in front of it is cut, because the dropped-count notice is
/// information, not decoration. When even the suffix is wider than `max_width`
/// it cannot be shown in full, so the line falls back to a plain cut. A
/// non-positive width leaves the text alone; the caller has no room to draw
/// either string, and the footer keeps its existing behaviour there.
auto ellipsize_to_width( std::string_view text, float max_width,
                         std::string_view suffix ) -> std::string
{
    constexpr std::string_view ellipsis = "…";
    if( text.empty() || max_width <= 0.0f ||
        ImGui::CalcTextSize( text.data(), text.data() + text.size() ).x <= max_width ) {
        return std::string( text );
    }
    const float ellipsis_width = ImGui::CalcTextSize( ellipsis.data(),
                                 ellipsis.data() + ellipsis.size() ).x;
    // Longest whole-code-point prefix of `source` whose width plus the ellipsis
    // fits in `max_width` minus `reserved`.
    const auto fit_prefix = [max_width, ellipsis_width]( std::string_view source,
            std::size_t prefix_size, float reserved ) -> std::size_t {
        const float budget = max_width - reserved - ellipsis_width;
        std::size_t cut = 0;
        std::size_t at = 0;
        while( at < prefix_size ) {
            const std::size_t next = at + utf8_codepoint_length( source, at );
            if( ImGui::CalcTextSize( source.data(), source.data() + next ).x +
                ellipsis_width > budget ) {
                break;
            }
            cut = next;
            at = next;
        }
        return cut;
    };
    if( suffix.empty() || !text.ends_with( suffix ) ) {
        return std::string( text.substr( 0, fit_prefix( text, text.size(), 0.0f ) ) ) +
               std::string( ellipsis );
    }
    const std::size_t body_size = text.size() - suffix.size();
    const float suffix_width =
        ImGui::CalcTextSize( suffix.data(), suffix.data() + suffix.size() ).x;
    if( suffix_width >= max_width ) {
        // Narrow panel: even the count alone overflows, so the suffix cannot be
        // shown whole and the two cannot both be kept. Prefer the plain cut of
        // the whole line: drawing the suffix past the clip would hide part of
        // the count anyway, and a clipped count is worse than a readable
        // truncated notice.
        return std::string( text.substr( 0, fit_prefix( text, text.size(), 0.0f ) ) ) +
               std::string( ellipsis );
    }
    // The suffix fits, so let the body yield. The reader cannot reconstruct the
    // count once it is gone, while the body is one notice among several, so
    // losing characters of it costs less than losing the only statement that
    // the queue overflowed.
    const std::size_t cut = fit_prefix( text, body_size, suffix_width );
    if( cut == 0 ) {
        // Narrow panel: the count fits but no body code point plus the ellipsis
        // does. Show the count alone rather than an ellipsis with no body: the
        // count is the information the reader cannot recover from context.
        return std::string( suffix );
    }
    return std::string( text.substr( 0, cut ) ) + std::string( ellipsis ) +
           std::string( suffix );
}

auto ellipsize_to_width( std::string_view text, float max_width ) -> std::string
{
    return ellipsize_to_width( text, max_width, {} );
}

auto row_source_badge( aim_row_source source ) -> const char *
{
    switch( source ) {
        case aim_row_source::backpack:
            return "";
        case aim_row_source::worn:
            return "［穿戴］";
        case aim_row_source::wielded:
            return "［持握］";
    }
    return "";
}

auto row_key( const aim_row &row ) -> std::string
{
    return aim_row_key( row );
}

/// The screen-space rectangle the current window really clips to. Inside the
/// item-list child this is the visible list body, so clipping a row or button to
/// it makes the hit table agree with what the player can see: a row that is half
/// scrolled out is only clickable where it is still visible.
auto current_clip() -> aim_rect
{
    const ImVec2 mn = ImGui::GetWindowDrawList()->GetClipRectMin();
    const ImVec2 mx = ImGui::GetWindowDrawList()->GetClipRectMax();
    return aim_rect{ .x0 = mn.x, .y0 = mn.y, .x1 = mx.x, .y1 = mx.y };
}

/// Open the drop confirmation for one row. Worn/wielded items are allowed to
/// drop (Character::drop takes care of the implicit take-off/unwield), but a
/// blocking rule must produce a visible reason instead of a dead button.
/// Returns false when the action cannot be offered.
auto request_drop( const aim_row &row, item &it, const char *source ) -> bool
{
    char note[320];
    std::snprintf( note, sizeof( note ), "aim_drop_request source=%s row=%s", source,
                   row_key( row ).c_str() );
    cata_imgui::trace_note( note );
    if( row.source == aim_row_source::worn ) {
        const auto check = get_avatar().can_takeoff( it );
        if( !check.success() ) {
            set_status_notice( check.c_str() );
            return false;
        }
    } else if( row.source == aim_row_source::wielded ) {
        const auto check = get_avatar().can_unwield( it );
        if( !check.success() ) {
            set_status_notice( check.c_str() );
            return false;
        }
    }
    g_drop_confirm_key = row_key( row );
    g_open_drop_confirm = true;
    g_status = "请确认丢下 " + plain_name( it );
    return true;
}

/// Drop the selection and its anchor together. They describe the same row and
/// must never be cleared independently.
void clear_selection()
{
    g_selected = -1;
    g_selected_key.clear();
    g_selected_anchor = {};
}

/// Put the footer back on the selected row after a dismissed prompt. Selecting a
/// row and cancelling a modal must leave the same text, so the confirmation
/// wording can never survive the popup that justified it. With no row left the
/// footer is empty instead of describing an action that never happened.
void restore_selection_status()
{
    g_status = g_selected >= 0 ? "已选中" : "";
}

/// Remember one raw notification for the session history. Called at the point a
/// notice is emitted, before any display-only folding/omission suffix and before
/// the hold queue can drop it, so merged repeats and overflow-dropped notices
/// keep their original text. The oldest entry is discarded past 50.
void remember_notice( const std::string &msg )
{
    if( msg.empty() ) {
        return;
    }
    if( g_notice_history.entries.size() >= notice_history_limit ) {
        g_notice_history.entries.pop_front();
        g_notice_history.truncated = true;
    }
    g_notice_history.entries.push_back( msg );
}

/// End the notification history of one panel session: closing the panel to the
/// map clears the log and makes sure a stale overlay cannot reappear on reopen.
void clear_notice_history_session()
{
    g_notice_history.entries.clear();
    g_notice_history.truncated = false;
    g_notice_history_requested = false;
    g_notice_history_shown = false;
    g_notice_history_note_shown.clear();
    g_notice_history_empty_shown.clear();
    g_notice_history_window = {};
}

/// Write one player-facing notification line and record its raw text. Prompts
/// and selection hints write g_status directly so they do not clutter history.
void set_status_notice( std::string msg )
{
    g_status = msg;
    remember_notice( msg );
}

/// Publish a footer notice that may repeat. Consecutive identical notices fold
/// into the same line and spell out how many copies were omitted, e.g.
/// `不可食用或现在不能吃（另有 4 条已省略）`; a single notice carries no suffix.
/// The run is broken by any other write to the footer (the remembered line no
/// longer matches), and replacing the line clears the count with it, so the
/// suffix can never outlive the text it belongs to.
void publish_repeated_status( const std::string &msg )
{
    if( msg.empty() ) {
        g_status_repeat_base.clear();
        g_status_repeat_line.clear();
        g_status_repeat_extra = 0;
        g_status.clear();
        return;
    }
    // Every press is one original notification in history, even when this line
    // folds it into the omitted-count suffix.
    remember_notice( msg );
    if( msg == g_status_repeat_base && g_status == g_status_repeat_line ) {
        ++g_status_repeat_extra;
    } else {
        g_status_repeat_base = msg;
        g_status_repeat_extra = 0;
    }
    std::string line = msg;
    if( g_status_repeat_extra > 0 ) {
        line += omitted_count_prefix;
        line += std::to_string( g_status_repeat_extra );
        line += omitted_count_tail;
    }
    g_status = line;
    g_status_repeat_line = std::move( line );
}

/// Remember an action's success line and protect it from derived notices for a
/// few frames. Captures the text so a notice can tell "still the held line" from
/// "a newer message replaced it". Notices already queued stay queued: a second
/// action inside the same window replaces the line, not the summaries behind it.
void hold_status( const std::string &text )
{
    g_status_hold.text = text;
    g_status_hold.frames = ui2::aim::status_hold_frames;
}

/// A derived, per-frame notice (a batch check dropping, etc.). While an action
/// success line is held it is queued instead of overwriting it; the queue is
/// flushed one hold window at a time when the hold runs out. A message written
/// by anything else ends the hold, and the queued notices are dropped so they
/// cannot resurface over newer text.
void post_status_notice( std::string msg )
{
    // Record before the hold queue can drop an old notice: the history must
    // still carry the raw text of every notice that was ever emitted.
    remember_notice( msg );
    if( g_status_hold.frames <= 0 || g_status != g_status_hold.text ) {
        g_status = std::move( msg );
        return;
    }
    if( g_status_hold.notices.size() >= status_notice_limit ) {
        // Never grow without bound: keep the newest summaries and remember how
        // many older ones were skipped, so the flush can say so.
        g_status_hold.notices.pop_front();
        ++g_status_hold.dropped_notices;
    }
    g_status_hold.notices.push_back( std::move( msg ) );
}

/// Show the oldest queued notice. Each one, the last included, gets its own hold
/// window so a notice arriving afterwards cannot swallow it. Notices that did
/// not fit the queue are folded into the last line as an explicit count before
/// that line is shown, so the suffix gets the same window.
void show_next_status_notice()
{
    if( g_status_hold.notices.empty() ) {
        g_status_hold = {};
        return;
    }
    auto notice = std::move( g_status_hold.notices.front() );
    g_status_hold.notices.pop_front();
    if( g_status_hold.notices.empty() && g_status_hold.dropped_notices > 0 ) {
        notice += omitted_count_prefix;
        notice += std::to_string( g_status_hold.dropped_notices );
        notice += omitted_count_tail;
        // The count is now part of this line. Clearing it keeps the count from
        // riding on a notice that arrives later, which was never dropped.
        g_status_hold.dropped_notices = 0;
    }
    g_status_hold.text = notice;
    g_status_hold.frames = ui2::aim::status_hold_frames;
    g_status = std::move( notice );
}

/// One drawn frame of the hold. Flushes the next queued notice on expiry.
void tick_status_hold()
{
    if( g_status_hold.frames <= 0 ) {
        return;
    }
    if( g_status != g_status_hold.text ) {
        // Another writer replaced the success line: its message wins.
        g_status_hold = {};
        return;
    }
    if( --g_status_hold.frames > 0 ) {
        return;
    }
    show_next_status_notice();
}

/// Adopt, migrate or drop the selection from one anchor decision. The per-frame
/// re-validation and the post-action refresh both end here, so they can never
/// disagree about which live row is the selected one. Takes the decision by
/// value: both call sites pass a temporary, so the record the anchor captured is
/// moved into the panel instead of copied a second time.
void apply_anchor_result( aim_anchor_result anchored )
{
    switch( anchored.status ) {
        case aim_anchor_status::kept:
        case aim_anchor_status::migrated:
            g_selected = anchored.row;
            g_selected_key = anchored.selection.key;
            g_selected_anchor = std::move( anchored.selection );
            return;
        case aim_anchor_status::ambiguous:
            clear_selection();
            set_status_notice( "同型物品指纹冲突：无法唯一确定选中行，已清除选择" );
            return;
        case aim_anchor_status::gone:
        case aim_anchor_status::none:
            break;
    }
    clear_selection();
    set_status_notice( "物品已变化：选择已清除" );
}

/// True when `target` is still one of the character's items. An action may
/// consume the instance away (eating the last charge), so the call site only
/// compares the pointer and never dereferences a possibly dangling one to take
/// its post-action fingerprint. `inv.restack` reorders the stacks in place, so a
/// surviving instance keeps the same address.
auto item_still_carried( Character &who, const item *target ) -> bool
{
    const location_inventory &inv = who.get_inv();
    for( int i = 0; i < static_cast<int>( inv.size() ); ++i ) {
        const std::vector<item *> &stack = inv.const_stack( i );
        if( std::ranges::find( stack, target ) != stack.end() ) {
            return true;
        }
    }
    const std::vector<item *> &worn = who.worn.as_vector();
    if( std::ranges::find( worn, target ) != worn.end() ) {
        return true;
    }
    const std::vector<item *> wielded = who.wielded_items();
    return std::ranges::find( wielded, target ) != wielded.end();
}

/// Re-point the panel selection after a successful action. `selection` is the
/// acted row's anchor captured before the action and `mutations` is what the
/// action did to its members (the call site held the live instance, so it
/// knows); the same anchor function the frame uses turns that into "which row
/// still holds the leftovers" without re-identifying a row by slot.
///
/// `had_selection` is whether the acted row itself was the selected one before
/// the action. A refusal only means something then: acting on an unchecked,
/// unselected row is how that row becomes selected, and if it vanished there is
/// no selection to clear, so the action's own success line stays in the footer.
/// Callers never run this for an action on a different row, so that selection
/// stays untouched.
struct aim_selection_refresh {
    const aim_snapshot &snap;
    const aim_carried_selection &selection;
    const std::vector<aim_member_mutation> &mutations;
    bool had_selection = false;
};

/// Returns true when a selection refusal was written (the acted row could not be
/// kept). The caller holds that line so a batch summary posted in the same frame
/// queues behind it: the refusal says why the player's row is gone, the summary
/// only counts dropped checks.
auto keep_selection_after_action( const aim_selection_refresh &refresh ) -> bool
{
    const aim_anchor_result anchored = aim_anchor_selection(
                                           get_avatar(), refresh.snap,
                                           { .selection = refresh.selection,
                                             .mutations = refresh.mutations } );
    const bool refused = anchored.status != aim_anchor_status::kept &&
                         anchored.status != aim_anchor_status::migrated;
    if( !refresh.had_selection && refused ) {
        return false;
    }
    apply_anchor_result( anchored );
    if( g_selected >= 0 ) {
        g_scroll_to_selected = true;
    }
    return refused;
}

/// What a finished inline action did to the acted instance. The action path
/// held the live item, so it reports the exact member change instead of letting
/// the anchor infer it from fingerprints and slots afterwards.
auto member_mutations_after( pending_kind kind, const std::string &identity )
-> std::vector<aim_member_mutation>
{
    switch( kind ) {
        case pending_kind::wear:
            return { { .identity = identity, .change = aim_member_change::moved,
                       .destination = aim_row_source::worn } };
        case pending_kind::takeoff:
            return { { .identity = identity, .change = aim_member_change::moved,
                       .destination = aim_row_source::backpack } };
        case pending_kind::use:
        case pending_kind::eat:
            // The instance stays in its stack while a charge/contents change
            // rewrites its full identity; an eaten-away instance leaves no row
            // behind, so nothing may adopt the selection.
            return { { .identity = identity, .change = aim_member_change::changed } };
        case pending_kind::to_container:
            // `move_child` detaches synchronously: the member is out of the stack.
            return { { .identity = identity } };
        case pending_kind::drop:
        case pending_kind::move:
        case pending_kind::batch_move:
        case pending_kind::pickup:
        case pending_kind::legacy_inventory:
        case pending_kind::none:
            break;
    }
    return {};
}

/// Player-facing reason for a failed re-resolution. "Gone" and "cannot tell
/// apart" used to share the "moved/merged" line, which lied for the ambiguous
/// case and hid the fact that nothing was touched.
auto resolve_refusal( const aim_row_resolution &resolution ) -> std::string
{
    switch( resolution.status ) {
        case aim_row_resolve_status::ambiguous:
            return "无法唯一确定目标物品：当前有 " + std::to_string( resolution.match_count ) +
                   " 个实例指纹相同，动作已拒绝，库存未改变；请先移动或用掉其中一个再重试。";
        case aim_row_resolve_status::stale:
            return "无法重新定位选中的物品（可能已被移动/合并），已取消；请重新选择";
        case aim_row_resolve_status::ok:
            break;
    }
    return {};
}

void draw_detail( const aim_row &row, const item &it )
{
    ImGui::TextUnformatted( plain_name_by_row( row ).c_str() );
    ImGui::TextDisabled( "%s分类：%s　数量：%d　重量：%.2f kg　体积：%.2f L",
                         row_source_badge( row.source ), row.category_name.c_str(), row.count,
                         to_kg( row.weight ), to_l( row.volume ) );
    ImGui::Separator();
    for( const iteminfo &ii : it.info() ) {
        // Mirrors format_item_info(): <num> is replaced by sValue only when
        // the entry has a real numeric value; -999 means "no value".
        std::string line = ii.bDrawName ? ii.sName : "";
        if( ii.sType != "DESCRIPTION" ) {
            const std::string fmt = ii.sFmt;
            const std::size_t num_pos = fmt.find( "<num>" );
            if( num_pos != std::string::npos ) {
                line += fmt.substr( 0, num_pos );
                if( ii.sValue != "-999" ) {
                    line += ii.sValue;
                }
                line += fmt.substr( num_pos + 5 );
            } else {
                line += fmt;
            }
        }
        line = remove_color_tags( line );
        if( !line.empty() ) {
            ImGui::TextWrapped( "%s", line.c_str() );
        }
    }
}

auto find_row_index( const aim_snapshot &snap, const std::string &key ) -> int
{
    for( std::size_t i = 0; i < snap.rows.size(); ++i ) {
        if( row_key( snap.rows[i] ) == key ) {
            return static_cast<int>( i );
        }
    }
    return -1;
}

auto is_checked( const aim_row &row ) -> bool
{
    const std::string key = row_key( row );
    return std::ranges::any_of( g_checked_anchors,
                                [&key]( const aim_carried_selection &anchor ) {
        return anchor.key == key;
    } );
}

/// Add or remove `row`'s check. The anchor captures the stack's members now, so
/// a later restack can keep the check on the same stack instead of on its slot.
auto toggle_checked( const aim_snapshot &snap, std::size_t index ) -> bool
{
    const aim_row &row = snap.rows[index];
    const std::string key = row_key( row );
    const auto it = std::ranges::find_if( g_checked_anchors,
                                          [&key]( const aim_carried_selection &anchor ) {
        return anchor.key == key;
    } );
    if( it != g_checked_anchors.end() ) {
        g_checked_anchors.erase( it );
        return false;
    }
    g_checked_anchors.push_back( aim_carried_selection_from( get_avatar(), snap, row ) );
    return true;
}

/// Extra evidence for one checked row: the inline action that just ran, keyed by
/// its index in `g_checked_anchors` (-1 when the action touched an unchecked
/// row). The per-frame refresh passes none.
struct aim_check_refresh {
    int acted = -1;
    std::vector<aim_member_mutation> mutations;
};

/// Index in `g_checked_anchors` of the check that named `row` of `before` (the
/// snapshot captured immediately before the action), -1 when the acted row was
/// not checked. Uses the same per-frame identity rule instead of comparing keys,
/// so a check that had already migrated onto that row still counts.
auto checked_anchor_for_row( Character &who, const aim_snapshot &before, int row ) -> int
{
    if( row < 0 ) {
        return -1;
    }
    for( std::size_t i = 0; i < g_checked_anchors.size(); ++i ) {
        const aim_anchor_result probe =
            aim_anchor_selection( who, before, { .selection = g_checked_anchors[i] } );
        if( probe.row == row && ( probe.status == aim_anchor_status::kept ||
                                  probe.status == aim_anchor_status::migrated ) ) {
            return static_cast<int>( i );
        }
    }
    return -1;
}

/// One identity pass over the checked rows, without touching the panel: the
/// records that would survive and how many would leave the list. The per-frame
/// refresh and the failed-submit message share it, so the count a failure
/// reports is exactly the set the next frame will keep.
struct aim_checked_refresh {
    std::vector<aim_carried_selection> kept;
    int gone = 0;
};

/// Run the selected-row identity rule for every checked row and report what it
/// decided: a check whose stack shifted slots follows it, a row that left the
/// list drops out, and an ambiguous identity keeps its check (the batch planner
/// skips it and reports the count, because silently cancelling what the player
/// checked is the failure this policy exists to prevent). Two checks that restack
/// merged onto one row collapse to one. `refresh` carries the action's member
/// evidence for the one check the action ran on, so consuming part of a checked
/// stack keeps it instead of looking ambiguous.
auto plan_checked_refresh( const aim_snapshot &snap,
                           const aim_check_refresh &refresh = {} ) -> aim_checked_refresh
{
    aim_checked_refresh plan;
    if( g_checked_anchors.empty() ) {
        return plan;
    }
    plan.kept.reserve( g_checked_anchors.size() );
    const auto already_kept = [&plan]( const aim_carried_selection &anchor ) {
        return std::ranges::any_of( plan.kept, [&anchor]( const aim_carried_selection &other ) {
            return other.key == anchor.key;
        } );
    };
    for( std::size_t i = 0; i < g_checked_anchors.size(); ++i ) {
        aim_anchor_request request{ .selection = g_checked_anchors[i] };
        if( refresh.acted >= 0 && static_cast<std::size_t>( refresh.acted ) == i ) {
            request.mutations = refresh.mutations;
        }
        aim_anchor_result anchored =
            aim_anchor_selection( get_avatar(), snap, request );
        switch( anchored.status ) {
            case aim_anchor_status::kept:
            case aim_anchor_status::migrated: {
                if( !already_kept( anchored.selection ) ) {
                    plan.kept.push_back( std::move( anchored.selection ) );
                }
                break;
            }
            case aim_anchor_status::ambiguous:
                // Keep the record as captured. The batch planner re-decides it
                // and skips the row with a count, so an identity that became
                // ambiguous can never quietly shrink the player's batch.
                if( !already_kept( g_checked_anchors[i] ) ) {
                    plan.kept.push_back( g_checked_anchors[i] );
                }
                break;
            case aim_anchor_status::gone:
            case aim_anchor_status::none:
                ++plan.gone;
                break;
        }
    }
    return plan;
}

/// Adopt the pass above: replace the panel's records with the survivors and tell
/// the player how many checks a vanished row took with it.
auto refresh_checked_anchors( const aim_snapshot &snap,
                              const aim_check_refresh &refresh = {} ) -> void
{
    aim_checked_refresh plan = plan_checked_refresh( snap, refresh );
    g_checked_anchors = std::move( plan.kept );
    if( plan.gone > 0 ) {
        char msg[128];
        std::snprintf( msg, sizeof( msg ),
                       "批量勾选：%d 行物品已离开列表，已移出勾选", plan.gone );
        post_status_notice( msg );
    }
}

/// How many checks the per-frame rule would keep against `snap`. A failed submit
/// reports this instead of the raw record count: the record of a row that is
/// already gone is dropped by the next re-validation, so promising it would be
/// wrong.
auto retained_checked_rows( const aim_snapshot &snap ) -> int
{
    return static_cast<int>( plan_checked_refresh( snap ).kept.size() );
}

/// Resolve the checked batch against `snap`: one request per checked row whose
/// live instance is unique. Rows the identity rule cannot pin down are counted
/// and skipped - never guessed and never silently dropped from the batch.
auto build_checked_batch_plan( const aim_snapshot &snap, int amount )
-> aim_batch_plan
{
    aim_batch_plan plan;
    plan.requests.reserve( g_checked_anchors.size() );
    avatar &you = get_avatar();
    for( const aim_carried_selection &anchor : g_checked_anchors ) {
        const auto decision =
            aim_anchor_selection( you, snap, { .selection = anchor } );
        if( decision.status == aim_anchor_status::ambiguous ) {
            ++plan.skipped_ambiguous;
            continue;
        }
        if( decision.status != aim_anchor_status::kept &&
            decision.status != aim_anchor_status::migrated ) {
            ++plan.skipped_changed;
            continue;
        }
        const auto &row = snap.rows[static_cast<std::size_t>( decision.row )];
        if( row.source != aim_row_source::backpack ) {
            // Worn/wielded rows are checked rows too; they cannot be batched to
            // the map, so they are counted rather than dropped without a word.
            ++plan.skipped_unmovable;
            continue;
        }
        // A move request names its stack by slot and type, so build one only when
        // the fingerprint still names exactly one live instance: an ambiguous
        // instance would move whichever row the game picks.
        const auto resolved = resolve_aim_row( you, row );
        if( resolved.status == aim_row_resolve_status::ambiguous ) {
            ++plan.skipped_ambiguous;
            continue;
        }
        if( resolved.status != aim_row_resolve_status::ok ) {
            ++plan.skipped_changed;
            continue;
        }
        // The activity would drop these items on the floor of its loop without a
        // word. Apply the same rule here and count them in the batch report.
        const auto skip = item_move_skip_reason( you, *resolved.live );
        if( skip == item_move_skip::liquid ) {
            ++plan.skipped_liquid;
            continue;
        }
        if( skip == item_move_skip::not_owned ) {
            ++plan.skipped_owned;
            continue;
        }
        aim_move_request request;
        request.stack_index = row.stack_index;
        request.type = row.type_id;
        request.amount = std::max( 1, std::min( amount, row.count ) );
        plan.total += request.amount;
        plan.row_max = std::max( plan.row_max, row.count );
        plan.requests.push_back( request );
    }
    return plan;
}

/// Append one "；N 行 …已跳过" note per non-zero skip reason, so a batch report
/// always names how many checks it did not move and why.
auto append_skip_notes( std::string &msg, const aim_batch_plan &plan ) -> void
{
    if( plan.skipped_ambiguous > 0 ) {
        msg += string_format( "；%d 行因对象不唯一已跳过", plan.skipped_ambiguous );
    }
    if( plan.skipped_changed > 0 ) {
        msg += string_format( "；%d 行对象已变化已跳过", plan.skipped_changed );
    }
    if( plan.skipped_unmovable > 0 ) {
        msg += string_format( "；%d 行不在背包（穿戴/持握）已跳过", plan.skipped_unmovable );
    }
    if( plan.skipped_liquid > 0 ) {
        msg += string_format( "；%d 行是液体，无法移动，已跳过", plan.skipped_liquid );
    }
    if( plan.skipped_owned > 0 ) {
        msg += string_format( "；%d 行不属于你，已跳过", plan.skipped_owned );
    }
}

/// Submit `plan` and say exactly how much of the batch it could not take. The
/// skipped checks stay in the list, so the player can uncheck or resolve them.
auto submit_checked_batch( const aim_batch_plan &plan,
                           const aim_move_target &target ) -> void
{
    if( plan.empty() ) {
        std::string msg = "未提交：没有可移动的勾选行";
        append_skip_notes( msg, plan );
        set_status_notice( msg + "；勾选保留。" );
        return;
    }
    g_pending = {};
    g_pending.kind = pending_kind::batch_move;
    g_pending.requests = plan.requests;
    g_pending.amount = plan.total;
    g_pending.target = target.offset;
    std::string msg = string_format( "已提交：%d 行 / 共 %d 件 → %s，游戏自动执行",
                                     static_cast<int>( plan.requests.size() ), plan.total,
                                     target.label );
    append_skip_notes( msg, plan );
    set_status_notice( msg + "。" );
}

void queue_move( const aim_row &row, int amount, const aim_move_target &target )
{
    g_pending = {};
    g_pending.kind = pending_kind::move;
    g_pending.row = row;
    g_pending.amount = std::max( 1, std::min( amount, row.count ) );
    g_pending.target = target.offset;
    set_status_notice( "已提交：" + plain_name_by_row( row ) + " → " + target.label +
                       "，游戏自动执行。" );
}

void queue_item_action( pending_kind kind, const aim_row &row )
{
    g_pending = {};
    g_pending.kind = kind;
    g_pending.row = row;
}

auto current_ground_tile() -> tripoint_bub_ms
{
    const auto &targets = aim_move_targets();
    return get_avatar().bub_pos() + targets[g_ground_target].offset;
}

auto ground_pickup_amount( const item &it ) -> int
{
    const int available = it.count_by_charges() ? it.charges : 1;
    if( ImGui::GetIO().KeyCtrl ) {
        return 1;
    }
    if( ImGui::GetIO().KeyShift ) {
        return std::max( 1, available / 2 );
    }
    return available;
}

auto parse_ground_payload( const char *data, std::size_t size, aim_ground_request &request ) -> bool
{
    if( data == nullptr || size < 3 ) {
        return false;
    }
    const std::string text( data, size );
    const std::size_t first = text.find( '|' );
    const std::size_t second = first == std::string::npos ? std::string::npos :
                               text.find( '|', first + 1 );
    if( first == std::string::npos || second == std::string::npos ) {
        return false;
    }
    request.stack_index = std::atoi( text.substr( 0, first ).c_str() );
    request.type = itype_id( text.substr( first + 1, second - first - 1 ) );
    request.amount = std::atoi( text.substr( second + 1 ).c_str() );
    return request.stack_index >= 0 && !request.type.is_empty() && request.amount > 0;
}

void queue_pickup( const aim_ground_request &request )
{
    g_pending = {};
    g_pending.kind = pending_kind::pickup;
    g_pending.ground = current_ground_tile();
    g_pending.ground_request = request;
    set_status_notice( "已提交拾取，游戏自动执行。" );
}

void start_activity_hold_if_needed()
{
    if( get_avatar().activity ) {
        cata_imgui::begin_legacy_popup();
        g_activity_hold = true;
    }
}

void apply_pending_action()
{
    if( g_pending.kind == pending_kind::none ) {
        return;
    }
    const pending_action pending = std::move( g_pending );
    g_pending = {};
    avatar &you = get_avatar();

    switch( pending.kind ) {
        case pending_kind::legacy_inventory:
            // The legacy screen replaces this panel: Esc in the old UI should land
            // back on the map, not on the AIM overlay behind it.
            ui2::aim::set_open( false );
            {
                cata_imgui::legacy_popup_scope imgui_gate;
                game_menus::inv::common( you );
            }
            break;
        case pending_kind::move: {
            cata_imgui::begin_legacy_popup();
            const aim_move_result result = aim_move_items(
                                              you, pending.row.stack_index, pending.row.type_id,
                                              pending.amount, pending.target );
            if( result == aim_move_result::started && you.activity ) {
                g_move_pending = true;
                g_activity_hold = true;
                set_status_notice( "移动已开始；活动自动推进，完成后面板恢复。" );
                add_msg( m_info, "已开始移动：%s（%d 件）", plain_name_by_row( pending.row ),
                         pending.amount );
            } else if( result == aim_move_result::started ) {
                cata_imgui::end_legacy_popup();
                g_move_pending = true;
                set_status_notice( "移动已提交。" );
            } else {
                cata_imgui::end_legacy_popup();
                clear_selection();
                set_status_notice( "背包已变化：选择已清除，请重新选择" );
            }
            // A started move only assigns an activity; the stack is untouched
            // for now, so there is no member change to report. The next frame
            // re-validates the still-unchanged row and the activity completion
            // clears it if the items really left.
            break;
        }
        case pending_kind::batch_move: {
            cata_imgui::begin_legacy_popup();
            const aim_move_result result = aim_move_items( you, pending.requests, pending.target );
            if( result == aim_move_result::started && you.activity ) {
                g_move_pending = true;
                g_activity_hold = true;
                set_status_notice( "批量移动已开始；活动自动推进，完成后面板恢复。" );
                add_msg( m_info, "已开始批量移动：%d 行 / %d 件",
                         static_cast<int>( pending.requests.size() ), pending.amount );
            } else if( result == aim_move_result::started ) {
                cata_imgui::end_legacy_popup();
                g_move_pending = true;
                set_status_notice( "批量移动已提交。" );
            } else {
                cata_imgui::end_legacy_popup();
                clear_selection();
                // Policy: a failed submit never cancels the checks. Only an item
                // that left the list drops its own check. Say what stays and why
                // nothing moved instead of clearing the batch silently. The count
                // comes from the same identity pass the next frame runs, so it
                // cannot promise a check that is already gone.
                const int retained = retained_checked_rows( build_aim_snapshot( you ) );
                set_status_notice( string_format(
                                       "批量移动未能开始：%d 行 / 共 %d 件未移动（提交后背包已变化），"
                                       "%d 行勾选保留；请核对后重试",
                                       static_cast<int>( pending.requests.size() ), pending.amount,
                                       retained ) );
                // Hold the failure line. The next drawn frame re-validates the
                // checks and posts the "left the list" summary; without the hold
                // that summary would replace the failure in the frame the player
                // first reads it. The summary queues behind it instead.
                hold_status( g_status );
            }
            break;
        }
        case pending_kind::pickup: {
            cata_imgui::begin_legacy_popup();
            const aim_pickup_result result = aim_pickup_items(
                                                 you, pending.ground,
                                                 std::vector<aim_ground_request>{ pending.ground_request } );
            if( result == aim_pickup_result::started && you.activity ) {
                g_pickup_pending = true;
                g_activity_hold = true;
                set_status_notice( "拾取已开始；活动自动推进，完成后面板恢复。" );
                add_msg( m_info, "已开始拾取：%s（%d 件）",
                         pending.ground_request.type.str(), pending.ground_request.amount );
            } else if( result == aim_pickup_result::started ) {
                cata_imgui::end_legacy_popup();
                g_pickup_pending = true;
                set_status_notice( "拾取已提交。" );
            } else {
                cata_imgui::end_legacy_popup();
                set_status_notice( "地面物品已变化，拾取未提交" );
            }
            break;
        }
        default: {
            const aim_row_resolution resolution = resolve_aim_row( you, pending.row );
            if( resolution.status != aim_row_resolve_status::ok ) {
                set_status_notice( resolve_refusal( resolution ) );
                // An ambiguous row still exists, so keep the selection and its
                // action strip visible: the player can move one copy and retry.
                // Only a stale row drops the selection.
                if( resolution.status == aim_row_resolve_status::stale ) {
                    clear_selection();
                }
                break;
            }
            item *it = resolution.live;
            // Captured before acting: the action may hand the instance to a
            // container, the ground or the worn list, and the anchor must be
            // told which member left rather than re-identify a live row later.
            const std::string acted_identity = aim_item_fingerprint( *it );
            // Anchor of the row the action really runs on, read while the stack
            // is still intact. Its members cannot be recovered afterwards.
            const aim_snapshot before = build_aim_snapshot( you );
            aim_carried_selection acted_anchor;
            int acted_row = -1;
            for( std::size_t i = 0; i < before.rows.size(); ++i ) {
                const aim_row &row = before.rows[i];
                if( row.identity.source == pending.row.identity.source &&
                    row.identity.fingerprint == pending.row.identity.fingerprint ) {
                    acted_anchor = aim_carried_selection_from( you, before, row );
                    acted_row = static_cast<int>( i );
                    break;
                }
            }
            // The selection belongs to one row. An action on a different row
            // must not re-resolve (or clear) it: `acted_row == g_selected` is the
            // only case where the acted anchor speaks for the selection. With no
            // selection at all the action still selects the acted row, which is
            // the panel's existing "act to focus" behaviour.
            const bool selection_was_acted = acted_row >= 0 && acted_row == g_selected;
            const bool selection_may_refresh = selection_was_acted || g_selected < 0;
            bool action_completed = false;
            switch( pending.kind ) {
                case pending_kind::use:
                    {
                        // The legacy skill/file UI needs the input, not the overlay.
                        cata_imgui::legacy_popup_scope imgui_gate;
                        avatar_action::use_item( you, it );
                    }
                    start_activity_hold_if_needed();
                    if( !g_activity_hold ) {
                        set_status_notice( "已使用 " + plain_name_by_row( pending.row ) );
                    } else {
                        set_status_notice( "使用已开始；活动自动推进，完成后面板恢复。" );
                    }
                    action_completed = true;
                    break;
                case pending_kind::eat:
                    {
                        cata_imgui::legacy_popup_scope imgui_gate;
                        avatar_action::eat( you, it );
                    }
                    start_activity_hold_if_needed();
                    if( !g_activity_hold ) {
                        set_status_notice( "已食用 " + plain_name_by_row( pending.row ) );
                    } else {
                        set_status_notice( "进食已开始；活动自动推进，完成后面板恢复。" );
                    }
                    action_completed = true;
                    break;
                case pending_kind::wear: {
                    const std::string name = plain_name( *it );
                    if( ui2::gear::wear_from_backpack( you, *it ) ) {
                        set_status_notice( "已穿上 " + name );
                        action_completed = true;
                    } else {
                        set_status_notice( "不能穿 " + name + "（见消息）" );
                    }
                    break;
                }
                case pending_kind::takeoff: {
                    const std::string name = plain_name( *it );
                    if( ui2::gear::take_off_to_backpack( you, *it ) ) {
                        set_status_notice( "已脱下 " + name + "（放回背包）" );
                        action_completed = true;
                    } else {
                        set_status_notice( "不能脱下 " + name + "（见消息）" );
                    }
                    break;
                }
                case pending_kind::drop:
                    you.drop( *it, you.bub_pos() );
                    action_completed = true;
                    if( you.activity ) {
                        cata_imgui::begin_legacy_popup();
                        g_activity_hold = true;
                        set_status_notice( "已丢下 " + plain_name_by_row( pending.row ) +
                                           "；活动自动推进，完成后面板恢复。" );
                    } else {
                        set_status_notice( "未能丢下 " + plain_name_by_row( pending.row ) + "（见消息）" );
                    }
                    break;
                case pending_kind::to_container: {
                    const std::string child_name = plain_name( *it );
                    if( !pending.container ) {
                        set_status_notice( "移入失败：没有记录目标容器，物品未移动。" );
                        break;
                    }
                    // Re-resolve through the live target list instead of keeping
                    // a pointer: a deleted/replaced container must fail here.
                    const std::optional<ui2::gear::container_target> target =
                        ui2::gear::find_container_target( you, *pending.container );
                    if( !target ) {
                        set_status_notice( "移入失败：目标容器已不存在或已被替换，物品未移动。" );
                        break;
                    }
                    const std::string rejection =
                        ui2::gear::container_rejection( *target->ptr, *it );
                    if( !rejection.empty() ) {
                        set_status_notice( "移入失败：" + rejection );
                        break;
                    }
                    if( ui2::gear::move_item_to_container( you, *it, *target->ptr ) ) {
                        set_status_notice( "已把 " + child_name + " 移入 " +
                                           plain_name( *target->ptr ) + "。" );
                        action_completed = true;
                    } else {
                        set_status_notice( "移入失败（见消息），物品未移动。" );
                    }
                    break;
                }
                default:
                    break;
            }
            if( action_completed ) {
                // Protect the success line from the identity refresh below: a
                // batch notice queues behind it (`post_status_notice`).
                hold_status( g_status );
                std::vector<aim_member_mutation> mutations =
                    member_mutations_after( pending.kind, acted_identity );
                // `use`/`eat` consume by rewriting the instance in place (one
                // charge off `target`, or one charge inside its container), and
                // the following restack re-sorts the whole inventory. Record the
                // instance's identity as it is now, so the anchor can name its
                // row even when the slot moved or the stack was split in two.
                // Eating the last charge deletes the instance: the pointer is
                // then dangling, so only an item still in the inventory may be
                // fingerprinted, and the mutation stays a bare `changed`.
                if( !mutations.empty() &&
                    mutations.front().change == aim_member_change::changed &&
                    item_still_carried( you, it ) ) {
                    mutations.front().result_identity = aim_item_fingerprint( *it );
                }
                // One post-action snapshot for both anchors: the selected row
                // and the checked batch must judge the same live state.
                const aim_snapshot after = build_aim_snapshot( you );
                bool selection_refused = false;
                if( selection_may_refresh && !acted_anchor.key.empty() ) {
                    selection_refused =
                        keep_selection_after_action( { .snap = after,
                                                       .selection = acted_anchor,
                                                       .mutations = mutations,
                                                       .had_selection = selection_was_acted } );
                }
                if( selection_refused ) {
                    // The refusal replaced the success line and explains why the
                    // selected row is gone, so it must stay the footer text: a
                    // check the same action dropped is only a summary and queues
                    // behind it (see the consumed-whole case).
                    hold_status( g_status );
                }
                if( !g_checked_anchors.empty() ) {
                    // The check the action really ran on gets the same member
                    // evidence as the selection, so consuming part of a checked
                    // colliding stack keeps the check instead of looking
                    // ambiguous. Every other check runs the per-frame rule.
                    refresh_checked_anchors(
                        after, { .acted = checked_anchor_for_row( you, before, acted_row ),
                                 .mutations = mutations } );
                }
            }
            break;
        }
    }
}

} // namespace

namespace ui2
{
namespace aim
{

auto fit_row_name_for_width( std::string_view text, float max_width ) -> std::string
{
    return ellipsize_to_width( text, max_width );
}

auto aim_row_tooltip_ready( aim_row_hover_timer &timer, std::string_view hovered_key,
                            bool truncated, double now ) -> bool
{
    if( hovered_key.empty() || !truncated ) {
        timer = {};
        return false;
    }
    if( timer.key != hovered_key ) {
        timer.key.assign( hovered_key );
        timer.since = now;
        return false;
    }
    return now - timer.since >= row_tooltip_delay_seconds;
}

namespace
{

/// Translate the SDL keycodes the game's input layer knows into the keyboard
/// codes stored in input_event. Printable ASCII maps to itself (see
/// input_manager::init_keycode_mapping()), named keys follow sdl_keysym_to_curses()
/// and the numpad follows sdltiles.cpp's SDL_EVENT_KEY_DOWN handler.
auto sdl_key_to_input_key( int sdl_key ) -> int
{
    // SDL orders SDLK_KP_1 .. SDLK_KP_9 then SDLK_KP_0; the game's NUMPAD_1 .. 0
    // use the same order, which is what sdltiles.cpp relies on.
    if( sdl_key >= SDLK_KP_1 && sdl_key <= SDLK_KP_0 ) {
        return sdl_key - SDLK_KP_1 + NUMPAD_1;
    }
    switch( sdl_key ) {
        case SDLK_UP:
            return KEY_UP;
        case SDLK_DOWN:
            return KEY_DOWN;
        case SDLK_LEFT:
            return KEY_LEFT;
        case SDLK_RIGHT:
            return KEY_RIGHT;
        case SDLK_PAGEUP:
            return KEY_PPAGE;
        case SDLK_PAGEDOWN:
            return KEY_NPAGE;
        case SDLK_HOME:
            return KEY_HOME;
        case SDLK_END:
            return KEY_END;
        default:
            break;
    }
    if( sdl_key >= ' ' && sdl_key <= '~' ) {
        return sdl_key;
    }
    return 0;
}

auto action_has_key( int input_key, const char *action_id ) -> bool
{
    // UILIST is the list-navigation context; get_input_for_action() falls back
    // to the default context for actions this category does not override
    // (PAGE_UP/PAGE_DOWN live in the default context).
    const std::vector<input_event> &events =
        inp_mngr.get_input_for_action( action_id, "UILIST" );
    return std::ranges::any_of( events, [input_key]( const input_event &event ) {
        return event.type == input_event_t::keyboard && event.modifiers.empty() &&
               event.get_first_input() == input_key;
    } );
}

/// Record the avatar's *map* position when the panel closes. The sidebar's
/// X,Y,Z line is the overmap tile (24x24 map tiles), so it cannot prove a
/// one-tile step after the panel closes; this trace can.
auto trace_avatar_position( const char *event ) -> void
{
    const auto pos = get_avatar().bub_pos();
    char note[128];
    std::snprintf( note, sizeof( note ), "%s avatar_map=(%d,%d,%d)", event, pos.x(), pos.y(),
                   pos.z() );
    cata_imgui::trace_note( note );
}

/// One always-accepted navigation key. `listed` marks the primary arrow the key
/// bar and the F1 table show; the numpad aliases still dispatch but are not
/// separate displayed entries.
struct aim_nav_key {
    int sdl_key;
    aim_nav_action action;
    bool listed;
};

auto aim_nav_keys() -> const std::vector<aim_nav_key> &
{
    static const std::vector<aim_nav_key> keys = {
        { SDLK_UP, aim_nav_action::up, true },
        { SDLK_KP_8, aim_nav_action::up, false },
        { SDLK_DOWN, aim_nav_action::down, true },
        { SDLK_KP_2, aim_nav_action::down, false },
        { SDLK_PAGEUP, aim_nav_action::page_up, true },
        { SDLK_KP_9, aim_nav_action::page_up, false },
        { SDLK_PAGEDOWN, aim_nav_action::page_down, true },
        { SDLK_KP_3, aim_nav_action::page_down, false },
        { SDLK_HOME, aim_nav_action::home, true },
        { SDLK_END, aim_nav_action::end, true },
    };
    return keys;
}

auto key_id_for_nav( aim_nav_action action ) -> aim_key_id
{
    switch( action ) {
        case aim_nav_action::up:
            return aim_key_id::nav_up;
        case aim_nav_action::down:
            return aim_key_id::nav_down;
        case aim_nav_action::page_up:
            return aim_key_id::nav_page_up;
        case aim_nav_action::page_down:
            return aim_key_id::nav_page_down;
        case aim_nav_action::home:
            return aim_key_id::nav_home;
        case aim_nav_action::end:
            return aim_key_id::nav_end;
        case aim_nav_action::none:
            break;
    }
    return aim_key_id::nav_up;
}

/// Record a successful dispatch for the key-bar/key-table regression.
void note_handled_key( aim_key_id id )
{
    g_last_handled_key = id;
    g_has_handled_key = true;
}

} // namespace

auto aim_nav_action_for_key( int sdl_key ) -> aim_nav_action
{
    // One table drives both this resolver and the displayed navigation rows, so
    // a key the bar advertises can never be a key the panel stopped accepting.
    for( const aim_nav_key &key : aim_nav_keys() ) {
        if( key.sdl_key == sdl_key ) {
            return key.action;
        }
    }

    const int input_key = sdl_key_to_input_key( sdl_key );
    if( input_key != 0 ) {
        if( action_has_key( input_key, "UP" ) ) {
            return aim_nav_action::up;
        }
        if( action_has_key( input_key, "DOWN" ) ) {
            return aim_nav_action::down;
        }
        if( action_has_key( input_key, "PAGE_UP" ) ) {
            return aim_nav_action::page_up;
        }
        if( action_has_key( input_key, "PAGE_DOWN" ) ) {
            return aim_nav_action::page_down;
        }
    }
    return aim_nav_action::none;
}

auto is_open() -> bool
{
    return g_open;
}

namespace
{

/// Clears the search box. Returns true when it still held a keyword, so a
/// second clear is reported as a no-op. This is a view reset only: the
/// selection, the checked batch and the inventory are left alone.
auto clear_search() -> bool
{
    return aim_search_clear( g_search, IM_ARRAYSIZE( g_search ) );
}

} // namespace

void toggle()
{
    g_open = !g_open;
    if( g_open ) {
        g_focus_pending = true;
        // Reopening starts from the full list. The search box is the one filter
        // whose text can be invisible (one stray keypress), so a keyword that
        // survived a close would look exactly like a stuck empty list.
        clear_search();
    } else {
        trace_avatar_position( "aim_toggle_close" );
        // A closed panel keeps no selection anchor: the stack it described may
        // be gone or replaced by the time the panel is opened again.
        clear_selection();
        // Notification history belongs to one panel session: closing to the map
        // clears it so reopening never shows old records.
        clear_notice_history_session();
        // A press that never saw its release (panel closed mid-click) must not
        // survive into the next session and pair with an unrelated click.
        g_hit_press = aim_hit_press{};
        g_mouse_clicks.clear();
        g_row_tooltip_timer = {};
        clear_row_context_menu();
    }
    cata_imgui::trace_note( g_open ? "aim_toggle open=1" : "aim_toggle open=0" );
}

void set_open( bool open )
{
    if( open ) {
        g_panel_layout_initialized = false;
    }
    if( open && !g_open ) {
        g_focus_pending = true;
        // Same reset as toggle(): a reopened panel always shows every row.
        clear_search();
    }
    if( open != g_open ) {
        cata_imgui::trace_note( open ? "aim_set_open open=1" : "aim_set_open open=0" );
        if( !open ) {
            trace_avatar_position( "aim_set_open_close" );
        }
    }
    g_open = open;
    if( !open ) {
        g_pending = {};
        // Same lifetime rule as toggle(): a closed panel holds no selection or
        // anchor, so a reopened panel never re-validates against an old stack.
        clear_selection();
        clear_notice_history_session();
        g_nav_request = {};
        g_container_cursor = -1;
        g_container_picker_visible = false;
        g_help_requested = false;
        g_help_shown = false;
        g_help_close_requested = false;
        g_key_table_geometry = {};
        g_hit_press = aim_hit_press{};
        g_mouse_clicks.clear();
        g_row_tooltip_timer = {};
        clear_row_context_menu();
    }
}

auto handle_key( int sdl_key, bool text_input ) -> bool
{
    if( !g_open ) {
        return false;
    }
    const aim_nav_action action = aim_nav_action_for_key( sdl_key );
    if( action == aim_nav_action::none ) {
        return false;
    }
    // The container picker owns the arrows while it is up: they move its cursor.
    // Any other popup (drop confirmation) keeps them to itself, so the list
    // behind a modal never moves. This asks the same aim_key_handles() the bar
    // and draw() use, so an advertised navigation key cannot be refused here.
    const bool has_context = ImGui::GetCurrentContext() != nullptr;
    const bool popup_open = has_context && ImGui::IsPopupOpen(
                                "", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel );
    if( !aim_key_handles( key_id_for_nav( action ), {
            .search_focused = text_input,
            .popup_open = popup_open,
            .container_picker_open = g_container_picker_visible,
        } ) ) {
        return false;
    }
    switch( action ) {
        case aim_nav_action::down:
            ++g_nav_request.delta;
            note_handled_key( key_id_for_nav( action ) );
            return true;
        case aim_nav_action::up:
            --g_nav_request.delta;
            note_handled_key( key_id_for_nav( action ) );
            return true;
        case aim_nav_action::page_down:
            g_nav_request.delta += 10;
            note_handled_key( key_id_for_nav( action ) );
            return true;
        case aim_nav_action::page_up:
            g_nav_request.delta -= 10;
            note_handled_key( key_id_for_nav( action ) );
            return true;
        case aim_nav_action::home:
            g_nav_request.to_home = true;
            note_handled_key( key_id_for_nav( action ) );
            return true;
        case aim_nav_action::end:
            g_nav_request.to_end = true;
            note_handled_key( key_id_for_nav( action ) );
            return true;
        case aim_nav_action::none:
        default:
            return false;
    }
}

auto take_nav_request() -> aim_nav_request
{
    aim_nav_request request = g_nav_request;
    g_nav_request = {};
    return request;
}

void queue_mouse_button( bool down, float x, float y )
{
    if( !g_open ) {
        return;
    }
    aim_click_push( g_mouse_clicks, down, x, y );
}

void discard_pending_clicks()
{
    // Called by every frame that does not draw the list (collapsed window,
    // resume/protection frame, overlay hidden): the buffer is emptied and a
    // half-click remembered from an earlier frame is forgotten, so a click made
    // while nothing was drawn can never fire on the first visible frame.
    if( !g_mouse_clicks.empty() ) {
        char note[96];
        std::snprintf( note, sizeof( note ), "aimclick discard n=%zu",
                       g_mouse_clicks.size() );
        cata_imgui::trace_note( note );
    }
    aim_click_take_frame( g_mouse_clicks, false );
    g_hit_press = aim_hit_press{};
}

auto queue_row_action( const aim_row &row, row_action action ) -> bool
{
    const aim_row_resolution resolution = resolve_aim_row( get_avatar(), row );
    if( resolution.status != aim_row_resolve_status::ok ) {
        set_status_notice( resolve_refusal( resolution ) );
        return false;
    }
    pending_kind kind = pending_kind::none;
    switch( action ) {
        case row_action::use:
            kind = pending_kind::use;
            break;
        case row_action::eat:
            kind = pending_kind::eat;
            break;
        case row_action::wear:
            kind = pending_kind::wear;
            break;
        case row_action::takeoff:
            kind = pending_kind::takeoff;
            break;
        case row_action::drop:
            kind = pending_kind::drop;
            break;
    }
    queue_item_action( kind, row );
    return true;
}

auto queue_container_action( const aim_row &row, const ui2::gear::container_key &container ) -> bool
{
    const aim_row_resolution resolution = resolve_aim_row( get_avatar(), row );
    if( resolution.status != aim_row_resolve_status::ok ) {
        set_status_notice( resolve_refusal( resolution ) );
        return false;
    }
    g_pending = {};
    g_pending.kind = pending_kind::to_container;
    g_pending.row = row;
    g_pending.container = container;
    return true;
}

auto status_text() -> std::string
{
    return g_status;
}

auto plan_checked_batch( const aim_snapshot &snap, int amount ) -> aim_batch_plan
{
    return build_checked_batch_plan( snap, amount );
}

auto queue_checked_batch( const aim_snapshot &snap, int amount,
                          const aim_move_target &target ) -> aim_batch_plan
{
    aim_batch_plan plan = build_checked_batch_plan( snap, amount );
    submit_checked_batch( plan, target );
    return plan;
}

auto move_panel_state() -> aim_move_panel_state
{
    return g_move_panel;
}

auto status_geometry() -> aim_status_geometry
{
    return g_status_geometry;
}

auto status_shown_text() -> std::string
{
    return g_status_shown;
}

auto selected_key() -> std::string
{
    return g_selected_key;
}

bool has_deferred_action()
{
    return ui2::all_bindings::is_pending() || g_pending.kind != pending_kind::none;
}

bool take_deferred_action()
{
    if( ui2::all_bindings::is_pending() ) {
        // The shared F1-table footer row: whichever panel queued it, the same
        // legacy screen runs here and marks that table for reopening.
        ui2::all_bindings::take();
        return true;
    }
    if( g_pending.kind == pending_kind::none ) {
        return false;
    }
    apply_pending_action();
    return true;
}

auto poll_activity_hold() -> bool
{
    if( !g_activity_hold ) {
        return false;
    }
    if( get_avatar().activity ) {
        return false;
    }
    g_activity_hold = false;
    cata_imgui::end_legacy_popup();
    // The completion line replaces the action's held success line. Batch notices
    // still queued behind that line describe checks the action dropped, so they
    // are re-posted rather than silently dropped with the old hold: hold the
    // completion line, then let each queued notice follow it in order.
    auto held = std::move( g_status_hold );
    g_status_hold = {};
    set_status_notice( "活动已完成，面板已恢复。" );
    if( !held.notices.empty() || held.dropped_notices > 0 ) {
        g_status_hold.text = g_status;
        g_status_hold.frames = status_hold_frames;
        g_status_hold.notices = std::move( held.notices );
        g_status_hold.dropped_notices = held.dropped_notices;
    }
    return true;
}

void reset_session()
{
    g_open = false;
    g_panel_layout_initialized = false;
    g_panel_layout_display_w = 0.0f;
    g_panel_layout_display_h = 0.0f;
    g_panel_layout_workspace_top = 0.0f;
    clear_search();
    g_pending = {};
    clear_selection();
    g_checked_anchors.clear();
    g_status_hold = {};
    g_status_repeat_base.clear();
    g_status_repeat_line.clear();
    g_status_repeat_extra = 0;
    g_status_shown.clear();
    g_move_pending = false;
    g_pickup_pending = false;
    g_move_panel = {};
    g_selected_ground = -1;
    g_drop_confirm_key.clear();
    g_open_drop_confirm = false;
    g_drop_confirm_shown = false;
    g_open_container_popup = false;
    g_container_row_key.clear();
    g_container_cursor = -1;
    g_container_picker_visible = false;
    g_help_requested = false;
    g_help_shown = false;
    g_help_close_requested = false;
    g_key_table_geometry = {};
    clear_notice_history_session();
    g_last_handled_key = aim_key_id::dismiss;
    g_has_handled_key = false;
    g_keybar_shown.clear();
    g_keybar_geometry = {};
    g_list_scroll_y = 0.0f;
    g_scroll_to_selected = false;
    g_focus_pending = false;
    g_nav_request = {};
    g_traced_hover_row = -1;
    g_traced_hover_button = -1;
    g_traced_list_hovered = false;
    g_traced_mouse_down = false;
    g_traced_pointer = ImVec2( -1.0f, -1.0f );
    g_armed_button = -1;
    g_armed_rect = aim_rect{};
    g_armed_rect_valid = false;
    g_row_bands.clear();
    g_strip_rects.clear();
    g_row_tooltip_timer = {};
    g_hit_table = aim_hit_table{};
    g_action_bindings.clear();
    g_hit_press = aim_hit_press{};
    g_mouse_clicks.clear();
    g_rect_signature.clear();
    g_hovered_button = -1;
    g_hovered_button_label.clear();
    if( g_activity_hold ) {
        g_activity_hold = false;
        cata_imgui::end_legacy_popup();
    }
    g_status = "选中行后用行内按钮；回车=使用；Esc=返回地图";
    g_status_geometry = {};
    g_status_overflow = false;
    g_last_hotkey = ui2::aim::aim_hotkey_event{};
    g_focus_search_pending = false;
    g_clear_search_focus_pending = false;
    clear_row_context_menu();
}

void select_row( const aim_snapshot &snap, int index )
{
    if( index < 0 || index >= static_cast<int>( snap.rows.size() ) ) {
        clear_selection();
        return;
    }
    const aim_row &row = snap.rows[static_cast<std::size_t>( index )];
    g_selected = index;
    g_selected_key = row_key( row );
    // Capture this stack's members and structure now, so later frames can tell
    // the same stack with a different front from a different stack of the same
    // type sliding into the slot.
    g_selected_anchor = aim_carried_selection_from( get_avatar(), snap, row );
}

void revalidate_selection( const aim_snapshot &snap )
{
    if( g_selected < 0 ) {
        return;
    }
    // No recorded members (legacy state): fall back to key equality.
    if( g_selected_anchor.members.empty() ) {
        for( std::size_t i = 0; i < snap.rows.size(); ++i ) {
            if( row_key( snap.rows[i] ) == g_selected_key ) {
                g_selected = static_cast<int>( i );
                return;
            }
        }
        clear_selection();
        set_status_notice( "物品已变化：选择已清除" );
        return;
    }

    // One identity rule for the whole panel: the same anchor decision the action
    // path runs, here with no member changes reported. The request borrows the
    // panel's record (it lives in `g_selected_anchor` and is only replaced by the
    // decision below), so this frame makes a single copy: the record the result
    // carries, which `apply_anchor_result` moves back into the panel.
    apply_anchor_result(
        aim_anchor_selection( get_avatar(), snap, { .selection = g_selected_anchor } ) );
}

auto selected_index() -> int
{
    return g_selected;
}

auto drawn_row_count_for_test() -> int
{
    return static_cast<int>( g_row_bands.size() );
}

auto drawn_row_band_for_test( int row ) -> aim_row_band
{
    const auto found = std::ranges::find_if( g_row_bands, [row]( const aim_row_band &band ) {
        return band.row == row;
    } );
    return found == g_row_bands.end() ? aim_row_band{} : *found;
}

auto hit_table_for_test() -> const aim_hit_table &
{
    return g_hit_table;
}

auto inline_row_actions_for_test( const std::string &row_key ) ->
std::vector<aim_row_action_state>
{
    std::vector<aim_row_action_state> states;
    for( const aim_action_binding &binding : g_action_bindings ) {
        if( binding.row_key != row_key ) {
            continue;
        }
        states.push_back( aim_row_action_state{
            .action_id = binding.action_id,
            .label = binding.label,
            .enabled = binding.enabled,
            .reason = binding.reason,
        } );
    }
    return states;
}

auto context_menu_state_for_test() -> const aim_context_menu_state &
{
    return g_row_menu_state;
}

void revalidate_checks( const aim_snapshot &snap )
{
    refresh_checked_anchors( snap );
}

auto toggle_checked_row( const aim_snapshot &snap, int index ) -> bool
{
    if( index < 0 || index >= static_cast<int>( snap.rows.size() ) ) {
        return false;
    }
    return toggle_checked( snap, static_cast<std::size_t>( index ) );
}

auto checked_keys() -> std::vector<std::string>
{
    std::vector<std::string> keys;
    keys.reserve( g_checked_anchors.size() );
    for( const aim_carried_selection &anchor : g_checked_anchors ) {
        keys.push_back( anchor.key );
    }
    return keys;
}

auto checked_anchors() -> std::vector<aim_carried_selection>
{
    return g_checked_anchors;
}

auto checked_count() -> int
{
    return static_cast<int>( g_checked_anchors.size() );
}

namespace
{

/// Availability and refusal text for every direct row action. The inline strip,
/// the footer hotkey hint and a hotkey press all read this one record, so a key
/// can never offer an action the button calls disabled (or the other way round).
struct aim_row_actions {
    bool use = false;
    bool eat = false;
    bool wear = false;
    bool takeoff = false;
    bool drop = false;
    bool container = false;
    std::string use_reason;
    std::string eat_reason;
    std::string wear_reason;
    std::string takeoff_reason;
    std::string drop_reason;
    std::string container_reason;
};

/// Inputs one row's action availability depends on. Named fields instead of a
/// four-argument list: a swapped reference or flag cannot silently pass.
struct aim_row_action_query {
    avatar &you;
    const aim_row &row;
    const item &it;
    bool busy = false;
};

/// `busy` is the pending/activity gate the strip applies to every action that
/// starts a new activity; drop only opens a confirmation and stays available.
auto aim_row_action_offers( const aim_row_action_query &query ) -> aim_row_actions
{
    avatar &you = query.you;
    const aim_row &row = query.row;
    const item &it = query.it;
    const bool busy = query.busy;
    aim_row_actions actions;
    const bool idle_ok = !busy;
    const auto busy_reason = [busy]( bool enabled, const std::string &reason ) -> std::string {
        return enabled && busy ? "活动进行中，完成后再操作" : reason;
    };

    const bool can_use = examine_item_menu::rate_action_use( you, it ) !=
                         examine_item_menu::hint_rating::cant;
    actions.use = can_use && idle_ok;
    actions.use_reason = busy_reason( can_use, "没有可用动作" );

    const bool can_eat = examine_item_menu::rate_action_eat( you, it ) !=
                         examine_item_menu::hint_rating::cant;
    actions.eat = can_eat && idle_ok;
    actions.eat_reason = busy_reason( can_eat, "不可食用或现在不能吃" );

    bool can_wear = row.source == aim_row_source::backpack && it.is_armor();
    if( row.source != aim_row_source::backpack ) {
        actions.wear_reason = "需在背包中（先脱下/收起）";
    } else if( !it.is_armor() ) {
        actions.wear_reason = "不是可穿戴物品";
    } else {
        const auto check = you.can_wear( it );
        can_wear = check.success();
        if( !can_wear ) {
            actions.wear_reason = check.c_str();
        }
    }
    actions.wear = can_wear && idle_ok;
    actions.wear_reason = busy_reason( can_wear, actions.wear_reason );

    bool can_takeoff = row.source == aim_row_source::worn;
    if( !can_takeoff ) {
        actions.takeoff_reason = "未穿戴";
    } else {
        const auto check = you.can_takeoff( it );
        can_takeoff = check.success();
        if( !can_takeoff ) {
            actions.takeoff_reason = check.c_str();
        }
    }
    actions.takeoff = can_takeoff && idle_ok;
    actions.takeoff_reason = busy_reason( can_takeoff, actions.takeoff_reason );

    bool can_drop = true;
    if( row.source == aim_row_source::worn ) {
        const auto check = you.can_takeoff( it );
        can_drop = check.success();
        if( !can_drop ) {
            actions.drop_reason = check.c_str();
        }
    } else if( row.source == aim_row_source::wielded ) {
        const auto check = you.can_unwield( it );
        can_drop = check.success();
        if( !can_drop ) {
            actions.drop_reason = check.c_str();
        }
    }
    actions.drop = can_drop;

    bool can_container = row.source == aim_row_source::backpack;
    if( !can_container ) {
        actions.container_reason = "需在背包中（先脱下/收起）";
    } else {
        const bool has_target = std::ranges::any_of(
        ui2::gear::container_targets( you ), [&it]( const ui2::gear::container_target &target ) {
            return target.ptr != nullptr && target.ptr != &it;
        } );
        if( !has_target ) {
            can_container = false;
            actions.container_reason = "没有可用容器";
        }
    }
    actions.container = can_container && idle_ok;
    actions.container_reason = busy_reason( can_container, actions.container_reason );
    return actions;
}

/// One entry of the shared row-action list. The inline strip and the
/// right-click context menu iterate this exact vector, so id, label, enabled
/// state and disabled reason come from one source instead of two copies.
struct aim_row_action_item {
    aim_strip_action action = aim_strip_action::use;
    std::string action_id;
    std::string label;
    bool enabled = false;
    std::string reason;
};

auto aim_strip_action_id( aim_strip_action action ) -> const char *
{
    switch( action ) {
        case aim_strip_action::use:
            return "use";
        case aim_strip_action::eat:
            return "eat";
        case aim_strip_action::wear:
            return "wear";
        case aim_strip_action::takeoff:
            return "takeoff";
        case aim_strip_action::drop:
            return "drop";
        case aim_strip_action::container:
            return "container";
    }
    return "use";
}

auto aim_strip_action_label( aim_strip_action action ) -> const char *
{
    switch( action ) {
        case aim_strip_action::use:
            return _( "使用" );
        case aim_strip_action::eat:
            return _( "吃" );
        case aim_strip_action::wear:
            return _( "穿" );
        case aim_strip_action::takeoff:
            return _( "脱" );
        case aim_strip_action::drop:
            return _( "丢下" );
        case aim_strip_action::container:
            return _( "放入容器" );
    }
    return "";
}

/// The fixed order both surfaces draw. Adding or removing a row action happens
/// here once, never in the strip and the context menu separately.
auto aim_row_action_items( const aim_row_actions &actions ) -> std::vector<aim_row_action_item>
{
    const aim_strip_action order[] = {
        aim_strip_action::use, aim_strip_action::eat, aim_strip_action::wear,
        aim_strip_action::takeoff, aim_strip_action::drop, aim_strip_action::container,
    };
    std::vector<aim_row_action_item> items;
    items.reserve( std::size( order ) );
    for( const aim_strip_action action : order ) {
        aim_row_action_item item{
            .action = action,
            .action_id = aim_strip_action_id( action ),
            .label = aim_strip_action_label( action ),
        };
        switch( action ) {
            case aim_strip_action::use:
                item.enabled = actions.use;
                item.reason = actions.use_reason;
                break;
            case aim_strip_action::eat:
                item.enabled = actions.eat;
                item.reason = actions.eat_reason;
                break;
            case aim_strip_action::wear:
                item.enabled = actions.wear;
                item.reason = actions.wear_reason;
                break;
            case aim_strip_action::takeoff:
                item.enabled = actions.takeoff;
                item.reason = actions.takeoff_reason;
                break;
            case aim_strip_action::drop:
                item.enabled = actions.drop;
                item.reason = actions.drop_reason;
                break;
            case aim_strip_action::container:
                item.enabled = actions.container;
                item.reason = actions.container_reason;
                break;
        }
        items.push_back( std::move( item ) );
    }
    return items;
}

/// Every action disabled with the same refusal (the row no longer resolves).
auto aim_blocked_row_action_items( const std::string &reason ) ->
std::vector<aim_row_action_item>
{
    aim_row_actions actions;
    actions.use_reason = reason;
    actions.eat_reason = reason;
    actions.wear_reason = reason;
    actions.takeoff_reason = reason;
    actions.drop_reason = reason;
    actions.container_reason = reason;
    return aim_row_action_items( actions );
}

auto row_hotkey_enabled( const aim_row_actions &actions, row_hotkey hotkey ) -> bool
{
    switch( hotkey ) {
        case row_hotkey::use:
            return actions.use;
        case row_hotkey::eat:
            return actions.eat;
        case row_hotkey::wear:
            return actions.wear;
        case row_hotkey::takeoff:
            return actions.takeoff;
        case row_hotkey::drop:
            return actions.drop;
        case row_hotkey::container:
            return actions.container;
        case row_hotkey::none:
            break;
    }
    return false;
}

auto row_hotkey_reason( const aim_row_actions &actions, row_hotkey hotkey ) -> std::string
{
    switch( hotkey ) {
        case row_hotkey::use:
            return actions.use_reason;
        case row_hotkey::eat:
            return actions.eat_reason;
        case row_hotkey::wear:
            return actions.wear_reason;
        case row_hotkey::takeoff:
            return actions.takeoff_reason;
        case row_hotkey::drop:
            return actions.drop_reason;
        case row_hotkey::container:
            return actions.container_reason;
        case row_hotkey::none:
            break;
    }
    return {};
}

auto row_action_for_hotkey( row_hotkey hotkey ) -> row_action
{
    switch( hotkey ) {
        case row_hotkey::use:
            return row_action::use;
        case row_hotkey::eat:
            return row_action::eat;
        case row_hotkey::wear:
            return row_action::wear;
        case row_hotkey::takeoff:
            return row_action::takeoff;
        case row_hotkey::drop:
            return row_action::drop;
        case row_hotkey::container:
        case row_hotkey::none:
            break;
    }
    return row_action::use;
}

/// Game action whose DEFAULTMODE keybinding drives a hotkey, or nullptr when
/// the key is panel-local and cannot follow a rebind.
auto row_hotkey_action_id( row_hotkey hotkey ) -> const char *
{
    switch( hotkey ) {
        case row_hotkey::eat:
            return "eat";
        case row_hotkey::wear:
            return "wear";
        case row_hotkey::takeoff:
            return "take_off";
        case row_hotkey::drop:
            return "drop";
        case row_hotkey::use:
        case row_hotkey::container:
        case row_hotkey::none:
            break;
    }
    return nullptr;
}

/// Built-in key used before any binding is read, and whenever the player's
/// binding is not a single unmodified keyboard key this panel can poll.
auto row_hotkey_fallback_key( row_hotkey hotkey ) -> int
{
    switch( hotkey ) {
        case row_hotkey::use:
            return ImGuiKey_Enter;
        case row_hotkey::eat:
            return ImGuiKey_E;
        case row_hotkey::wear:
            return ImGuiKey_W;
        case row_hotkey::takeoff:
            return ImGuiKey_T;
        case row_hotkey::drop:
            return ImGuiKey_D;
        case row_hotkey::container:
            return ImGuiKey_C;
        case row_hotkey::none:
            break;
    }
    return ImGuiKey_None;
}

auto row_hotkey_label( int imgui_key ) -> std::string
{
    if( imgui_key >= ImGuiKey_A && imgui_key <= ImGuiKey_Z ) {
        return std::string( 1, static_cast<char>( 'A' + ( imgui_key - ImGuiKey_A ) ) );
    }
    if( imgui_key >= ImGuiKey_0 && imgui_key <= ImGuiKey_9 ) {
        return std::string( 1, static_cast<char>( '0' + ( imgui_key - ImGuiKey_0 ) ) );
    }
    if( imgui_key == ImGuiKey_Enter || imgui_key == ImGuiKey_KeypadEnter ) {
        return "Enter";
    }
    return {};
}

} // namespace

auto aim_game_key_to_imgui_key( int game_key ) -> int
{
    // input_event keycodes for letters and digits are their ASCII values (see
    // input_manager::init_keycode_mapping); those are the only keys a row
    // shortcut can poll. Anything else falls back to the built-in default.
    if( game_key >= 'a' && game_key <= 'z' ) {
        return ImGuiKey_A + ( game_key - 'a' );
    }
    if( game_key >= 'A' && game_key <= 'Z' ) {
        return ImGuiKey_A + ( game_key - 'A' );
    }
    if( game_key >= '0' && game_key <= '9' ) {
        return ImGuiKey_0 + ( game_key - '0' );
    }
    return ImGuiKey_None;
}

auto aim_row_hotkey_key( row_hotkey hotkey ) -> int
{
    const int fallback = row_hotkey_fallback_key( hotkey );
    const char *action_id = row_hotkey_action_id( hotkey );
    if( action_id == nullptr ) {
        // Enter and C are panel-local; nothing in the game defines them.
        return fallback;
    }
    // The panel sits over gameplay, so the player's DEFAULTMODE binding is the
    // one that should follow them here. keys_bound_to queries this context's
    // category (falling back to the default context) and restricts the result
    // to printable single keys: a named key (NPAGE/PPAGE/DELETE/END/BTAB) would
    // be truncated to a char and polled as the wrong letter, so it is left out
    // and the built-in default is used instead.
    input_context ctxt( "DEFAULTMODE" );
    for( const char bound_key : ctxt.keys_bound_to( action_id, true ) ) {
        const int mapped = aim_game_key_to_imgui_key( static_cast<unsigned char>( bound_key ) );
        if( mapped != ImGuiKey_None ) {
            return mapped;
        }
    }
    return fallback;
}

auto aim_row_hotkey_for_imgui_key( int imgui_key ) -> row_hotkey
{
    // Walk the same resolved table draw() polls, so a rebind moves the hint,
    // the dispatch and this regression assertion together.
    for( const row_hotkey hotkey : { row_hotkey::use, row_hotkey::eat, row_hotkey::wear,
                                     row_hotkey::takeoff, row_hotkey::drop,
                                     row_hotkey::container } ) {
        if( aim_row_hotkey_key( hotkey ) == imgui_key ) {
            return hotkey;
        }
    }
    if( imgui_key == ImGuiKey_KeypadEnter ) {
        return row_hotkey::use;
    }
    return row_hotkey::none;
}

namespace
{

/// One row-letter entry from the catalog. The key comes from the same
/// DEFAULTMODE resolution dispatch polls, so a rebind moves both.
auto make_row_key( aim_key_id id, row_hotkey hotkey, const std::string &action,
                   const std::string &bar_action ) -> aim_key_entry
{
    const int key = aim_row_hotkey_key( hotkey );
    std::string label = row_hotkey_label( key );
    if( label.empty() ) {
        label = "?";
    }
    return {
        .id = id,
        .group = aim_key_group::row_action,
        .label = std::move( label ),
        .action = action,
        .bar_action = bar_action,
        .imgui_key = key,
        .hotkey = hotkey,
    };
}

auto make_nav_key( aim_nav_action action, const std::string &label,
                   const std::string &desc, const std::string &bar_action ) -> aim_key_entry
{
    int sdl_key = 0;
    for( const aim_nav_key &key : aim_nav_keys() ) {
        if( key.listed && key.action == action ) {
            sdl_key = key.sdl_key;
            break;
        }
    }
    return {
        .id = key_id_for_nav( action ),
        .group = aim_key_group::nav,
        .label = label,
        .action = desc,
        .bar_action = bar_action,
        .sdl_key = sdl_key,
        .nav = action,
    };
}

} // namespace

auto aim_key_catalog() -> std::vector<aim_key_entry>
{
    std::vector<aim_key_entry> keys;
    keys.reserve( 20 );
    keys.push_back( make_nav_key( aim_nav_action::up, "↑", _( "上一行" ), _( "上移" ) ) );
    keys.push_back( make_nav_key( aim_nav_action::down, "↓", _( "下一行" ), _( "下移" ) ) );
    keys.push_back( make_nav_key( aim_nav_action::page_up, "PgUp", _( "上翻一页（10 行）" ),
                                  _( "翻页" ) ) );
    keys.push_back( make_nav_key( aim_nav_action::page_down, "PgDn", _( "下翻一页（10 行）" ),
                                  _( "翻页" ) ) );
    keys.push_back( make_nav_key( aim_nav_action::home, "Home", _( "跳到首行" ), _( "首行" ) ) );
    keys.push_back( make_nav_key( aim_nav_action::end, "End", _( "跳到末行" ), _( "末行" ) ) );

    keys.push_back( make_row_key( aim_key_id::row_wear, row_hotkey::wear, _( "穿上选中行" ),
                                  _( "穿" ) ) );
    keys.push_back( make_row_key( aim_key_id::row_takeoff, row_hotkey::takeoff, _( "脱下选中行" ),
                                  _( "脱" ) ) );
    keys.push_back( make_row_key( aim_key_id::row_container, row_hotkey::container,
                                  _( "放入容器" ), _( "放入容器" ) ) );
    keys.push_back( make_row_key( aim_key_id::row_drop, row_hotkey::drop, _( "丢下到脚下" ),
                                  _( "丢下" ) ) );
    keys.push_back( make_row_key( aim_key_id::row_eat, row_hotkey::eat, _( "吃 / 喝" ),
                                  _( "吃/喝" ) ) );
    keys.push_back( make_row_key( aim_key_id::row_use, row_hotkey::use, _( "使用选中行" ),
                                  _( "使用" ) ) );

    keys.push_back( aim_key_entry{
        .id = aim_key_id::batch_select_all,
        .group = aim_key_group::batch,
        .label = "Ctrl+A",
        .action = _( "全选当前筛选" ),
        .bar_action = _( "全选" ),
        .imgui_key = ImGuiKey_A,
        .ctrl = true,
    } );
    keys.push_back( aim_key_entry{
        .id = aim_key_id::batch_move,
        .group = aim_key_group::batch,
        .label = "Ctrl+Enter",
        .action = _( "移动勾选的行" ),
        .bar_action = _( "移动 %d 件" ),
        .imgui_key = ImGuiKey_Enter,
        .ctrl = true,
    } );

    keys.push_back( aim_key_entry{
        .id = aim_key_id::help_keys,
        .group = aim_key_group::search_panel,
        .label = "F1",
        .action = _( "打开 / 关闭键位表" ),
        .bar_action = _( "键位表" ),
        .imgui_key = ImGuiKey_F1,
    } );
    keys.push_back( aim_key_entry{
        .id = aim_key_id::dismiss,
        .group = aim_key_group::search_panel,
        .label = "Esc",
        .action = _( "退出输入 / 关闭键位表" ),
        .bar_action = _( "退出输入" ),
        .imgui_key = ImGuiKey_Escape,
    } );
    // The F1 table's last two rows are not keys. They have no imgui/sdl key and
    // aim_key_handles() is false for them, so the bar and the dispatch ignore
    // them; only the table draws them as buttons. Order matters: the
    // notification-history row sits immediately before the all-bindings row so
    // all-bindings stays the last entry.
    keys.push_back( aim_key_entry{
        .id = aim_key_id::notice_history,
        .group = aim_key_group::search_panel,
        .action = _( "通知历史…" ),
        .hint = _( "查看被省略或丢弃的通知原文" ),
    } );
    // The text comes from the shared row, the same one the pickup panel's table
    // draws.
    keys.push_back( aim_key_entry{
        .id = aim_key_id::all_bindings,
        .group = aim_key_group::search_panel,
        .action = ui2::all_bindings::action_text(),
        .hint = ui2::all_bindings::hint_text(),
    } );
    return keys;
}

auto aim_key_by_id( aim_key_id id ) -> aim_key_entry
{
    for( const aim_key_entry &entry : aim_key_catalog() ) {
        if( entry.id == id ) {
            return entry;
        }
    }
    return {};
}

auto aim_row_action_ready( const aim_keybar_context &context ) -> bool
{
    // The one gate every row action shares. Keep this the only place the
    // conditions are written: aim_hotkey_allowed() maps the legacy named struct
    // onto it and the draw-time dispatch reads it through aim_key_handles().
    return context.window_focused && !context.popup_open && !context.any_item_active &&
           !context.search_focused && !context.control_down && !context.alt_down &&
           context.row_selected;
}

auto aim_key_handles( aim_key_id id, const aim_keybar_context &context ) -> bool
{
    switch( id ) {
        case aim_key_id::all_bindings:
        case aim_key_id::notice_history:
            // Table-only rows: no key dispatches them, so they never reach the bar.
            return false;
        case aim_key_id::help_keys:
            // F1 opens the table, or closes it while the modal is up. Another
            // popup owns the keyboard, so the table cannot stack over it.
            return context.help_open || !context.popup_open;
        case aim_key_id::dismiss:
            // Escape is the search box's own exit and the key table's close.
            return context.search_focused || context.help_open;
        case aim_key_id::nav_up:
        case aim_key_id::nav_down:
        case aim_key_id::nav_page_up:
        case aim_key_id::nav_page_down:
        case aim_key_id::nav_home:
        case aim_key_id::nav_end:
            // handle_key() refuses navigation only while a text field owns the
            // key or a modal popup is up; the container picker consumes arrows
            // for its own cursor, so the nav keys still work there.
            return !context.search_focused &&
                   ( !context.popup_open || context.container_picker_open );
        case aim_key_id::row_wear:
        case aim_key_id::row_takeoff:
        case aim_key_id::row_container:
        case aim_key_id::row_drop:
        case aim_key_id::row_eat:
            // Letters act on the row under the focus ring; without one the
            // dispatch loop skips every letter, so the bar must skip them too.
            return context.focused_row && aim_row_action_ready( context );
        case aim_key_id::row_use:
            // Enter activates the row's own Selectable, or falls back to the
            // selected row when the ring is elsewhere and no widget owns Return.
            // A focused checkbox/strip button keeps Enter for itself.
            return aim_row_action_ready( context ) &&
                   ( ( context.focused_row && context.row_activation ) ||
                     ( !context.focused_row && context.row_key_allowed &&
                       context.row_selected ) );
        case aim_key_id::batch_select_all:
            // Ctrl+A needs only the focused panel and no text field; it works
            // with zero checks, so it is shown even before anything is checked.
            return context.window_focused && !context.search_focused &&
                   !context.popup_open;
        case aim_key_id::batch_move:
            // Ctrl+Enter moves the checked batch, or the selected row; with
            // neither (or while a move is pending) it does nothing.
            return context.window_focused && !context.search_focused &&
                   !context.popup_open && !context.move_pending &&
                   ( context.checked > 0 || context.row_selected );
    }
    return false;
}

auto aim_keybar_entries( const aim_keybar_context &context ) -> std::vector<aim_key_entry>
{
    // Group order is fixed (navigation, row actions, batch, search/panel). A
    // context change only adds or removes entries inside its group, so the line
    // never re-shuffles under the player's eyes.
    std::vector<aim_key_entry> shown;
    const aim_key_group order[] = { aim_key_group::nav, aim_key_group::row_action,
                                    aim_key_group::batch, aim_key_group::search_panel };
    for( const aim_key_group group : order ) {
        for( const aim_key_entry &entry : aim_key_catalog() ) {
            if( entry.group == group && aim_key_handles( entry.id, context ) ) {
                shown.push_back( entry );
            }
        }
    }
    return shown;
}

auto aim_keybar_text( const aim_keybar_context &context ) -> std::string
{
    std::string text;
    if( context.search_focused ) {
        text = _( "输入筛选（字母只进搜索框）" );
    }
    for( const aim_key_entry &entry : aim_keybar_entries( context ) ) {
        std::string action = entry.bar_action;
        if( action.find( '%' ) != std::string::npos ) {
            action = string_format( action, context.checked );
        }
        if( !text.empty() ) {
            text += " · ";
        }
        text += entry.label + " " + action;
    }
    return text;
}

auto aim_keybar_context_now( const aim_snapshot &snap, bool focused_row,
                             bool row_key_allowed, bool row_activation )
    -> aim_keybar_context
{
    // Liveness follows the panel's own state. The focus/input fields mirror the
    // dispatch's aim_hotkey_context exactly, so the bar only advertises a row
    // action the same frame would really run.
    const bool has_context = ImGui::GetCurrentContext() != nullptr;
    const bool ctrl_down = has_context && ImGui::GetIO().KeyCtrl;
    const bool alt_down = has_context && ImGui::GetIO().KeyAlt;
    return {
        .row_selected = focused_row ||
                        ( g_selected >= 0 && g_selected < static_cast<int>( snap.rows.size() ) ),
        .checked = static_cast<int>( g_checked_anchors.size() ),
        .search_focused = has_context && ImGui::GetIO().WantTextInput,
        // A modal prompt, the key table or the notification history owns the
        // keys this frame, so the bar does not advertise row actions behind it.
        .popup_open = g_help_shown || g_drop_confirm_shown || g_container_picker_visible ||
                      g_notice_history_shown || g_row_menu_open,
        .help_open = g_help_shown,
        .container_picker_open = g_container_picker_visible,
        .window_focused = has_context &&
                          ImGui::IsWindowFocused( ImGuiFocusedFlags_RootAndChildWindows ),
        .focused_row = focused_row,
        .row_key_allowed = row_key_allowed,
        .row_activation = row_activation,
        .any_item_active = has_context && ImGui::IsAnyItemActive(),
        .control_down = ctrl_down,
        .alt_down = alt_down,
        .move_pending = g_move_pending,
    };
}

auto aim_keybar_shown_text() -> std::string
{
    return g_keybar_shown;
}

auto keybar_enabled() -> bool
{
    return get_option<bool>( "UI2_KEYBAR" );
}

auto keybar_geometry() -> aim_keybar_geometry
{
    return g_keybar_geometry;
}

auto aim_list_scroll_y() -> float
{
    return g_list_scroll_y;
}

auto aim_keys_help_open() -> bool
{
    return g_help_shown;
}

auto key_table_geometry() -> aim_key_table_geometry
{
    return g_key_table_geometry;
}

void open_settings_from_key_table()
{
    // The table is a modal popup, so the settings window must not open behind
    // it: drop the table first, then hand the request to the shared overlay.
    g_help_requested = false;
    g_help_shown = false;
    g_key_table_geometry = {};
    ui2::settings::open( ui2::settings::entry::aim_key_table );
}

auto aim_key_table_all_bindings() -> aim_key_entry
{
    const std::vector<aim_key_entry> catalog = aim_key_catalog();
    const auto found = std::ranges::find( catalog, aim_key_id::all_bindings,
                                          &aim_key_entry::id );
    return found == catalog.end() ? aim_key_entry{} : *found;
}

auto aim_key_table_notice_history() -> aim_key_entry
{
    const std::vector<aim_key_entry> catalog = aim_key_catalog();
    const auto found = std::ranges::find( catalog, aim_key_id::notice_history,
                                          &aim_key_entry::id );
    return found == catalog.end() ? aim_key_entry{} : *found;
}

auto activate_key_table_notice_history() -> void
{
    // Close the table so the two modal layers cannot stack; the overlay draw
    // opens the history popup once the table is gone.
    g_notice_history_requested = true;
    if( g_help_shown || g_help_requested ) {
        g_help_close_requested = true;
    }
}

auto notice_history_entries() -> std::vector<std::string>
{
    // Newest first, matching the overlay's top-to-bottom order.
    return std::vector<std::string>( g_notice_history.entries.rbegin(),
                                     g_notice_history.entries.rend() );
}

auto notice_history_truncated() -> bool
{
    return g_notice_history.truncated;
}

auto notice_history_open() -> bool
{
    return g_notice_history_shown;
}

auto notice_history_shown_note() -> std::string
{
    return g_notice_history_note_shown;
}

auto notice_history_shown_empty_text() -> std::string
{
    return g_notice_history_empty_shown;
}

auto notice_history_window() -> aim_rect
{
    return g_notice_history_window;
}

auto activate_key_table_all_bindings() -> void
{
    // Close only the table now; the shared request runs the legacy screen
    // outside the frame and marks this table for reopening when it returns.
    g_pending = {};
    ui2::all_bindings::request_open();
    g_help_close_requested = true;
}

auto all_bindings_pending() -> bool
{
    return ui2::all_bindings::is_pending();
}

auto reopen_key_table_after_all_bindings() -> void
{
    // Coming back from the legacy screen consumes the request; in tests this
    // seam plays the same role, so the pending state ends here.
    ui2::all_bindings::abandon_request();
    ui2::all_bindings::take_reopen_request();
    // Escape in the legacy screen lands here: one layer back is this table.
    g_help_requested = true;
}

auto last_handled_key() -> aim_key_id
{
    return g_last_handled_key;
}

auto has_last_handled_key() -> bool
{
    return g_has_handled_key;
}

auto aim_hotkey_allowed( const aim_hotkey_context &context ) -> bool
{
    // A focused search box is an active ImGui item and also wants text input;
    // both checks are kept because a widget can report either one alone. The
    // row-action gate itself lives in aim_row_action_ready(), shared with the
    // key bar and the draw-time dispatch.
    if( !context.panel_open ) {
        return false;
    }
    return aim_row_action_ready( {
        .row_selected = context.row_selected,
        .search_focused = context.text_input_wanted,
        .popup_open = context.popup_open,
        .window_focused = context.window_focused,
        .any_item_active = context.any_item_active,
        .control_down = context.control_down,
        .alt_down = context.alt_down,
    } );
}

namespace
{

/// Run one direct row hotkey against the row at `index` in `snap`. `draw()`
/// dispatches the focused row by its index (the ImGui navigation identity),
/// while the public apply_row_hotkey() keeps the selected-row behaviour the
/// direct keys use. Both share this one implementation.
auto apply_row_hotkey_at( const aim_snapshot &snap, int index, row_hotkey hotkey ) -> bool
{
    g_last_hotkey = aim_hotkey_event{ .hotkey = hotkey };
    if( hotkey == row_hotkey::none ) {
        return false;
    }
    if( index < 0 || index >= static_cast<int>( snap.rows.size() ) ) {
        return false;
    }
    avatar &you = get_avatar();
    const aim_row &row = snap.rows[static_cast<std::size_t>( index )];
    g_last_hotkey.row_key = row_key( row );
    const aim_row_resolution resolution = resolve_aim_row( you, row );
    if( resolution.status != aim_row_resolve_status::ok ) {
        set_status_notice( resolve_refusal( resolution ) );
        return false;
    }
    const bool busy = g_pending.kind != pending_kind::none ||
                      static_cast<bool>( you.activity );
    const aim_row_actions actions = aim_row_action_offers(
    { .you = you, .row = row, .it = *resolution.live, .busy = busy } );
    if( !row_hotkey_enabled( actions, hotkey ) ) {
        publish_repeated_status( row_hotkey_reason( actions, hotkey ) );
        return false;
    }
    if( hotkey == row_hotkey::container ) {
        g_container_row_key = row_key( row );
        g_open_container_popup = true;
        g_last_hotkey.accepted = true;
        return true;
    }
    if( hotkey == row_hotkey::drop ) {
        // Same confirmation path as the drop button.
        g_last_hotkey.accepted = request_drop( row, *resolution.live, "hotkey_drop" );
        return g_last_hotkey.accepted;
    }
    g_last_hotkey.accepted = queue_row_action( row, row_action_for_hotkey( hotkey ) );
    return g_last_hotkey.accepted;
}

} // namespace

auto apply_row_hotkey( row_hotkey hotkey ) -> bool
{
    return apply_row_hotkey_at( build_aim_snapshot( get_avatar() ), g_selected, hotkey );
}

auto hotkey_hint( const aim_snapshot &snap ) -> std::string
{
    if( g_selected < 0 || g_selected >= static_cast<int>( snap.rows.size() ) ) {
        return {};
    }
    avatar &you = get_avatar();
    const aim_row &row = snap.rows[static_cast<std::size_t>( g_selected )];
    const aim_row_resolution resolution = resolve_aim_row( you, row );
    if( resolution.status != aim_row_resolve_status::ok ) {
        return {};
    }
    const bool busy = g_pending.kind != pending_kind::none ||
                      static_cast<bool>( you.activity );
    const aim_row_actions actions = aim_row_action_offers(
    { .you = you, .row = row, .it = *resolution.live, .busy = busy } );
    std::string hint;
    const auto add = [&hint]( bool enabled, row_hotkey hotkey, const char *name ) {
        if( !enabled ) {
            return;
        }
        const std::string label = row_hotkey_label( aim_row_hotkey_key( hotkey ) );
        if( label.empty() ) {
            return;
        }
        if( !hint.empty() ) {
            hint += "  ";
        }
        hint += label + " " + name;
    };
    add( actions.eat, row_hotkey::eat, "吃" );
    add( actions.wear, row_hotkey::wear, "穿" );
    add( actions.takeoff, row_hotkey::takeoff, "脱" );
    add( actions.drop, row_hotkey::drop, "丢下" );
    add( actions.container, row_hotkey::container, "放入容器" );
    add( actions.use, row_hotkey::use, "使用" );
    return hint;
}

auto last_hotkey_event() -> aim_hotkey_event
{
    return g_last_hotkey;
}

void focus_search_for_test()
{
    g_focus_search_pending = true;
}

void hold_status_for_test( const std::string &text, std::vector<std::string> notices )
{
    set_status_notice( text );
    hold_status( text );
    for( auto &notice : notices ) {
        post_status_notice( std::move( notice ) );
    }
}

void post_status_notice_for_test( const std::string &msg )
{
    post_status_notice( msg );
}

void clear_search_focus_for_test()
{
    g_clear_search_focus_pending = true;
}

void set_ground_open_for_test( bool open )
{
    g_ground_open = open;
}

auto search_keyword() -> std::string
{
    return g_search;
}

void draw()
{
    if( !g_open ) {
        // Closed: nothing will be laid out, so the clicks of this frame die here.
        discard_pending_clicks();
        // The title-bar X also lands here on the next frame; a closed panel must
        // not keep the selection, the anchor or the batch that described it.
        clear_selection();
        g_checked_anchors.clear();
        clear_notice_history_session();
        g_status_hold = {};
        g_status_shown.clear();
        clear_row_context_menu();
        return;
    }

    // The legacy global keybindings screen returned: one layer back is this
    // table, so raise it again instead of dropping the player on the panel.
    if( ui2::all_bindings::take_reopen_request() ) {
        g_help_requested = true;
    }

    // Age the action success line once per drawn frame. A notice queued behind
    // it is flushed when the hold expires, which is how the batch loss still
    // reaches the footer after the success message had its moment.
    tick_status_hold();

    const aim_snapshot snap = build_aim_snapshot( get_avatar() );
    avatar &you = get_avatar();

    // A frame that never reaches the move block leaves no record: "not drawn"
    // and "drawn but hidden" must stay distinguishable to the frame test.
    g_move_panel = {};

    // The activity owns the move from here on; once the game has consumed it the
    // button becomes available again on the next open.
    if( g_move_pending && !you.activity ) {
        g_move_pending = false;
    }
    if( g_pickup_pending && !you.activity ) {
        g_pickup_pending = false;
    }
    const bool busy = g_pending.kind != pending_kind::none ||
                      static_cast<bool>( you.activity );

    // Re-validate the selection against the freshly built snapshot. The key
    // locates the row; the recorded members and structure decide whether that
    // row is still the same stack.
    revalidate_selection( snap );
    // The checked batch uses the same identity rule. Restack shifts a checked
    // stack's slot; a vanished or ambiguous row drops only its own check.
    revalidate_checks( snap );
    // The drop confirmation is validated through the row key recorded by the
    // request, not through g_selected: the ring and the selection may be
    // different rows, and the modal must keep the row the player pressed D on.
    if( !g_drop_confirm_key.empty() && find_row_index( snap, g_drop_confirm_key ) < 0 ) {
        g_drop_confirm_key.clear();
    }

    // Batch identity is also (source, type, stack slot) but anchored by the
    // checked row's members, so a restack migration already ran above. Nothing
    // here clears checks on a filter change: hidden rows stay checked, as the
    // count line below reports.
    const auto &targets = aim_move_targets();

    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const float workspace_top = ui2::shell::workspace_top();
    const ui2::layout::panel_placement placement = ui2::layout::place_panel( {
        .display = display,
        .preferred_pos = ImVec2( 60.0f, 110.0f ),
        .preferred_size = ImVec2( 900.0f, 560.0f ),
        .top = workspace_top,
    } );
    const bool layout_changed = !g_panel_layout_initialized ||
                                g_panel_layout_display_w != display.x ||
                                g_panel_layout_display_h != display.y ||
                                g_panel_layout_workspace_top != workspace_top;
    const ImGuiCond position_cond = layout_changed ? ImGuiCond_Always : ImGuiCond_FirstUseEver;
    ImGui::SetNextWindowPos( placement.pos, position_cond );
    ImGui::SetNextWindowSize( placement.size, position_cond );
    if( layout_changed ) {
        g_panel_layout_initialized = true;
        g_panel_layout_display_w = display.x;
        g_panel_layout_display_h = display.y;
        g_panel_layout_workspace_top = workspace_top;
    }
    if( g_focus_pending ) {
        // Take keyboard focus when the panel appears so Up/Down/PageUp/PageDown
        // work without first clicking the list. The shell bar is drawn first and
        // could otherwise keep focus, which silently disabled row navigation.
        ImGui::SetNextWindowFocus();
        g_focus_pending = false;
    }
    if( !ImGui::Begin( "新版 AIM（开发预览）· 背包/装备", &g_open ) ) {
        // Collapsed window: the body is skipped, so no row was laid out. Clicks
        // captured while it stays folded must not queue up for the frame that
        // expands it again, and last frame's footer geometry must not keep
        // claiming a drawn frame.
        discard_pending_clicks();
        g_status_geometry = {};
        ImGui::End();
        return;
    }

    if( g_clear_search_focus_pending ) {
        // Test hook: run inside the frame, where the active id can be dropped.
        ImGui::ClearActiveID();
        g_clear_search_focus_pending = false;
    }

    // ---- toolbar
    if( g_focus_search_pending ) {
        ImGui::SetKeyboardFocusHere();
        g_focus_search_pending = false;
    }
    ImGui::SetNextItemWidth( 200.0f );
    ImGui::InputTextWithHint( "##search", "搜索名称…", g_search, IM_ARRAYSIZE( g_search ) );
    ImGui::SameLine();
    // Text label, not a glyph: "✕" is outside the default font's range and was
    // drawn as a question mark.
    if( ImGui::Button( "清空##aim_clear_search" ) && clear_search() ) {
        if( g_checked_anchors.empty() ) {
            set_status_notice( "已清空搜索：显示全部物品" );
        } else {
            char msg[128];
            std::snprintf( msg, sizeof( msg ), "已清空搜索：显示全部物品，保留 %d 项勾选",
                           static_cast<int>( g_checked_anchors.size() ) );
            set_status_notice( msg );
        }
    }
    if( ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) ) {
        ImGui::SetTooltip( "清空搜索（Ctrl+A 再 Del 亦可）" );
    }

    ImGui::SameLine();
    ImGui::SetNextItemWidth( 160.0f );
    const char *preview = g_category.empty() ? "全部分类" : g_category.c_str();
    if( ImGui::BeginCombo( "##cat", preview ) ) {
        if( ImGui::Selectable( "全部分类", g_category.empty() ) ) {
            g_category.clear();
        }
        for( const std::string &cat : aim_categories( snap ) ) {
            if( ImGui::Selectable( cat.c_str(), g_category == cat ) ) {
                g_category = cat;
            }
        }
        ImGui::EndCombo();
    }

    ImGui::SameLine();
    if( ImGui::Button( "装备/容器", ImVec2( 90.0f, 0.0f ) ) ) {
        ui2::shell::open( ui2::shell::panel::gear );
    }
    ImGui::SameLine();
    if( ImGui::Button( "制作", ImVec2( 60.0f, 0.0f ) ) ) {
        ui2::shell::open( ui2::shell::panel::craft );
    }
    ImGui::SameLine();
    if( ImGui::Button( "区域", ImVec2( 60.0f, 0.0f ) ) ) {
        ui2::shell::open( ui2::shell::panel::zone );
    }
    ImGui::SameLine();
    if( ImGui::Button( "消息", ImVec2( 80.0f, 0.0f ) ) ) {
        ui2::shell::open( ui2::shell::panel::messages );
    }
    ImGui::SameLine();
    if( ImGui::Button( g_ground_open ? "收起地面" : "地面物品", ImVec2( 80.0f, 0.0f ) ) ) {
        g_ground_open = !g_ground_open;
    }
    ImGui::SameLine();
    if( ImGui::SmallButton( "旧版背包界面…" ) ) {
        g_pending = {};
        g_pending.kind = pending_kind::legacy_inventory;
    }

    ImGui::SameLine();
    ImGui::TextDisabled( "共 %d 项 ｜ 背包总重 %.2f kg ｜ 背包总体积 %.2f L ｜ 刷新 #%llu",
                         static_cast<int>( snap.rows.size() ), to_kg( snap.total_weight ),
                         to_l( snap.total_volume ), static_cast<unsigned long long>( snap.build_id ) );

    // Apply the filter after the widgets that own it, in the same frame they
    // change: a keyword the user just cleared must widen the list on this
    // frame, not on the next one. An empty keyword is the whole snapshot, so a
    // cleared box can never sit on a remembered "no match" result.
    // A filter change keeps the checked batch: the anchors identify stacks, and
    // clearing the search used to look like it had also unchecked everything.
    // Rows the filter hides stay checked, so the count line below names how many
    // of them a batch action would move without being on screen.
    const auto view = aim_filter_rows( snap, g_category, g_search );
    const auto &visible = view.rows;

    int visible_checked = 0;
    for( const std::size_t idx : visible ) {
        if( is_checked( snap.rows[idx] ) ) {
            ++visible_checked;
        }
    }
    const int hidden_checked =
        static_cast<int>( g_checked_anchors.size() ) - visible_checked;
    if( hidden_checked > 0 ) {
        ImGui::TextDisabled( "批量：勾选 %d 行（其中 %d 行被筛选隐藏，批量操作仍会包含）",
                             static_cast<int>( g_checked_anchors.size() ), hidden_checked );
    } else {
        ImGui::TextDisabled( "批量：勾选 %d 行", static_cast<int>( g_checked_anchors.size() ) );
    }
    ImGui::SameLine();
    if( ImGui::SmallButton( "全选当前筛选" ) ) {
        for( const std::size_t idx : visible ) {
            if( snap.rows[idx].source != aim_row_source::backpack ) {
                continue;
            }
            if( !is_checked( snap.rows[idx] ) ) {
                toggle_checked( snap, idx );
            }
        }
        set_status_notice( "已全选当前筛选中的背包行" );
    }
    ImGui::SameLine();
    if( ImGui::SmallButton( "清空勾选" ) ) {
        g_checked_anchors.clear();
        set_status_notice( "已清空批量勾选" );
    }

    ImGui::Separator();

    auto select_row_at = [&snap]( std::size_t idx, aim_select_origin origin ) {
        select_row( snap, static_cast<int>( idx ) );
        g_move_amount = 1;
        // Only a keyboard move scrolls: a mouse click must not shift the rows (and
        // the strip buttons) under the pointer in the same frame. That shift is
        // how a click aimed at one strip button landed on its neighbour.
        g_scroll_to_selected = origin != aim_select_origin::mouse;
        restore_selection_status();
    };

    auto select_all_visible = [&snap, &visible]() {
        for( const std::size_t idx : visible ) {
            if( snap.rows[idx].source != aim_row_source::backpack ) {
                continue;
            }
            if( !is_checked( snap.rows[idx] ) ) {
                toggle_checked( snap, idx );
            }
        }
    };

    auto commit_current = [&snap, &targets]() -> aim_move_result {
        if( !g_checked_anchors.empty() ) {
            const auto plan =
                queue_checked_batch( snap, g_move_amount, targets[g_dest_index] );
            // An empty plan already told the player why it moved nothing; never
            // fall through to moving the selected row on their behalf.
            return plan.empty() ? aim_move_result::stale_selection : aim_move_result::started;
        }
        if( g_selected >= 0 && g_selected < static_cast<int>( snap.rows.size() ) ) {
            const aim_row &row = snap.rows[static_cast<std::size_t>( g_selected )];
            if( row.source != aim_row_source::backpack ) {
                set_status_notice( "穿戴/持握中的物品不能直接移动；先在行内脱下/收起。" );
                return aim_move_result::stale_selection;
            }
            queue_move( row, std::max( 1, std::min( g_move_amount, row.count ) ),
                        targets[g_dest_index] );
            return aim_move_result::started;
        }
        return aim_move_result::stale_selection;
    };

    // Apply navigation queued by the SDL event layer. It deliberately does not
    // depend on ImGui window focus, nor on the press still being down when the
    // next overlay frame runs: a synthetic key that is released between two
    // 30 Hz frames would otherwise be invisible to IsKeyPressed().
    const aim_nav_request nav = take_nav_request();
    // Row the queued arrows move the ring to this frame. It is applied right
    // after the list child opens, before any row is submitted, so the ring and
    // the selection move together and Enter later in the frame sees the new row.
    int nav_focus_row = -1;
    // Where the arrows belong this frame: the container picker's own cursor when
    // it is up, the item list otherwise, nowhere while another popup (the drop
    // confirmation) owns them.
    const bool container_picker_open = g_open_container_popup ||
                                       ImGui::IsPopupOpen( "放入容器##aim" );
    const bool other_popup_open = !container_picker_open &&
                                  ImGui::IsPopupOpen( "", ImGuiPopupFlags_AnyPopupId |
                                                      ImGuiPopupFlags_AnyPopupLevel );
    if( !nav.is_empty() && !container_picker_open && !other_popup_open ) {
        const int visible_count = static_cast<int>( visible.size() );
        int cursor = -1;
        for( int i = 0; i < visible_count; ++i ) {
            if( g_selected == static_cast<int>( visible[static_cast<std::size_t>( i )] ) ) {
                cursor = i;
                break;
            }
        }
        int next = -1;
        if( nav.to_home ) {
            next = visible_count > 0 ? 0 : -1;
        } else if( nav.to_end ) {
            next = visible_count > 0 ? visible_count - 1 : -1;
        } else {
            next = aim_clamp_cursor( cursor, nav.delta, visible_count );
        }
        if( next >= 0 ) {
            select_row_at( visible[static_cast<std::size_t>( next )], aim_select_origin::keyboard );
            nav_focus_row = static_cast<int>( visible[static_cast<std::size_t>( next )] );
            g_scroll_to_selected = true;
            char note[160];
            std::snprintf( note, sizeof( note ),
                           "aim_nav delta=%d home=%d end=%d from=%d to=%d count=%d",
                           nav.delta, nav.to_home ? 1 : 0, nav.to_end ? 1 : 0, cursor, next,
                           visible_count );
            cata_imgui::trace_note( note );
        }
    }

    // Keyboard state collected while the rows are drawn. The row-level Return
    // handler runs only after the action strip exists for this frame: it used to
    // run first and turned Return on a focused strip button into the row's
    // default "use".
    bool strip_button_focused = false;
    bool row_nav_focused = false;
    // The focused row's Selectable activation for this frame, already routed
    // through the row hotkey path. The hotkey loop below must not run the same
    // use again on the Enter frame.
    bool row_nav_use_fired = false;
    // The row the ImGui navigation focus is on this frame. Enter/Space dispatch
    // uses this index (the ring's row), never g_selected, so Tab can move the
    // ring without also moving the action to the stale selection.
    int focused_row_index = -1;
    // Ctrl+Enter is the panel's move shortcut and Ctrl+A selects all; Alt+Enter
    // belongs to the game/OS. A focused item must not also activate on those
    // chords, so the manual Enter polling below ignores both modifiers. Space is
    // not a chord key here: Ctrl+Space (or Alt+Space) still behaves like plain
    // Space, so the checkbox keeps a working key instead of going dead. Shift is
    // not excluded either: no panel command binds Shift+Enter/Space and ImGui's
    // native activation does not treat Shift as a chord.
    const bool command_modifier_down = ImGui::GetIO().KeyCtrl || ImGui::GetIO().KeyAlt;
    const bool command_enter_down =
        command_modifier_down &&
        ( ImGui::IsKeyPressed( ImGuiKey_Enter, false ) ||
          ImGui::IsKeyPressed( ImGuiKey_KeypadEnter, false ) );

    // One click source for the panel's buttons. ImGui still draws and hit-tests
    // the button, so hover, disabled state and the reason tooltip are unchanged;
    // this only makes sure the activation is not lost when the press and the
    // release land on frames whose hover/active state no longer agree (synthetic
    // clicks, a strip that re-laid itself, a modal opened by the same press).
    auto press_button = [&]( int key, const char *id, const char *trace_label, bool enabled,
                            const ImVec2 &size ) -> bool {
        ImGui::BeginDisabled( !enabled );
        const bool imgui_pressed = ImGui::Button( id, size );
        const ImVec2 mn = ImGui::GetItemRectMin();
        const ImVec2 mx = ImGui::GetItemRectMax();
        const ImVec2 mp = ImGui::GetIO().MousePos;
        const bool inside = mp.x >= mn.x && mp.y >= mn.y && mp.x <= mx.x && mp.y <= mx.y;
        // A modal/popup owns the press while it is open: only the popup's own
        // controls may arm, so a click on the dimmed panel can never fire an
        // action underneath it.
        const bool popup_open = ImGui::IsPopupOpen(
                                    "", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel ) ||
                                g_row_menu_open;
        const bool own_window = !popup_open || ImGui::IsWindowFocused(
            ImGuiFocusedFlags_ChildWindows );
        if( enabled && inside && own_window && ImGui::IsMouseClicked( ImGuiMouseButton_Left ) ) {
            g_armed_button = key;
            g_armed_rect = aim_rect{ .x0 = mn.x, .y0 = mn.y, .x1 = mx.x, .y1 = mx.y };
            g_armed_rect_valid = true;
        }
        const bool armed = g_armed_button == key;
        const bool released = ImGui::IsMouseReleased( ImGuiMouseButton_Left );
        // Release must land in the rect the press armed, not in whatever button
        // happens to be at that point now: the list can scroll or the strip can
        // re-lay itself between the two frames.
        const bool released_in_armed_rect = released && armed && g_armed_rect_valid &&
                                            aim_rect_contains( g_armed_rect, mp.x, mp.y );
        // Keyboard activation. ImGui only routes Enter/Space to the navigation
        // item while its navigation cursor is visible, and it hides that cursor
        // after mouse use; a keyboard user must still be able to activate the
        // focused button. Keep the focus frame visible and accept the keys
        // directly so the strip never depends on that hidden cursor.
        const bool nav_focused = ImGui::IsItemFocused();
        if( nav_focused ) {
            ImGui::SetNavCursorVisible( true );
            strip_button_focused = true;
        }
        const bool nav_fire = enabled && nav_focused && !command_enter_down &&
                              ( ImGui::IsKeyPressed( ImGuiKey_Enter, false ) ||
                                ImGui::IsKeyPressed( ImGuiKey_KeypadEnter, false ) ||
                                ImGui::IsKeyPressed( ImGuiKey_Space, false ) );
        const bool fire = aim_click_fallback( imgui_pressed, armed, released_in_armed_rect,
                                              enabled ) ||
                          nav_fire;
        if( released && armed ) {
            g_armed_button = -1;
            g_armed_rect_valid = false;
        }
        ImGui::EndDisabled();
        if( fire ) {
            char note[224];
            std::snprintf( note, sizeof( note ),
                           "aim_button label=%s key=%d imgui=%d fallback=%d mouse=(%.0f,%.0f) "
                           "rect=(%.0f,%.0f,%.0f,%.0f)",
                           trace_label, key, imgui_pressed ? 1 : 0,
                           imgui_pressed ? 0 : 1, mp.x, mp.y, mn.x, mn.y, mx.x, mx.y );
            cata_imgui::trace_note( note );
            cata_imgui::trace_button_click();
        }
        return fire;
    };

    // Inline-strip button. ImGui still draws and hover-tests it, but the mouse
    // activation is decided from the hit table below: this records the button's
    // real rectangle and returns only the keyboard activation. The press and
    // release are paired by row key + action id, never by a remembered index.
    auto strip_button = [&]( std::size_t idx, const std::string &action_row_key,
                             const char *action_id, aim_strip_action action, const char *label,
                             bool enabled, const std::string &reason ) -> bool {
        char id[96];
        std::snprintf( id, sizeof( id ), "%s##aimact%zu", label, idx );
        ImGui::BeginDisabled( !enabled );
        ImGui::Button( id, ImVec2( 0.0f, 0.0f ) );
        const ImVec2 mn = ImGui::GetItemRectMin();
        const ImVec2 mx = ImGui::GetItemRectMax();
        const bool nav_focused = ImGui::IsItemFocused();
        if( nav_focused ) {
            // Ring on one of this row's strip buttons: letters act on this row.
            focused_row_index = static_cast<int>( idx );
            ImGui::SetNavCursorVisible( true );
            strip_button_focused = true;
        }
        const bool nav_fire = enabled && nav_focused && !command_enter_down &&
                              ( ImGui::IsKeyPressed( ImGuiKey_Enter, false ) ||
                                ImGui::IsKeyPressed( ImGuiKey_KeypadEnter, false ) ||
                                ImGui::IsKeyPressed( ImGuiKey_Space, false ) );
        ImGui::EndDisabled();
        const aim_rect rect = aim_rect_clip(
                                  aim_rect{ .x0 = mn.x, .y0 = mn.y, .x1 = mx.x, .y1 = mx.y },
                                  current_clip() );
        g_hit_table.actions.push_back( aim_hit_action_rect{ .row_key = action_row_key,
                                                            .action_id = action_id,
                                                            .rect = rect,
                                                            .enabled = enabled } );
        g_action_bindings.push_back( aim_action_binding{
            .row_key = action_row_key,
            .action_id = action_id,
            .label = label,
            .action = action,
            .enabled = enabled,
            .reason = reason } );
        // Keep the ruler dump; it still prints the button's real rectangle.
        g_strip_rects.push_back( aim_button_rect{ .label = label,
                                                  .row = static_cast<int>( idx ),
                                                  .x0 = mn.x, .y0 = mn.y, .x1 = mx.x,
                                                  .y1 = mx.y } );
        return nav_fire;
    };

    // One execution path for every row-action surface (strip button, mouse
    // table, hotkey and context menu). The action enum comes from the shared
    // list, so the menu can never run a different operation than the button.
    auto perform_strip_action = []( const aim_row &row, item &it, aim_strip_action action,
                                    const char *source ) -> void {
        switch( action ) {
            case aim_strip_action::use:
                queue_row_action( row, row_action::use );
                break;
            case aim_strip_action::eat:
                queue_row_action( row, row_action::eat );
                break;
            case aim_strip_action::wear:
                queue_row_action( row, row_action::wear );
                break;
            case aim_strip_action::takeoff:
                queue_row_action( row, row_action::takeoff );
                break;
            case aim_strip_action::drop:
                request_drop( row, it, source );
                break;
            case aim_strip_action::container:
                g_container_row_key = row_key( row );
                g_open_container_popup = true;
                break;
        }
    };

    // Bottom of one row's button group this frame, read back from the rects the
    // buttons themselves reported. The layout cursor cannot answer this: after
    // the last button it still sits on the button line, and after the line break
    // it already includes the disabled-reason text below it.
    auto strip_buttons_bottom = [&]( std::size_t idx ) {
        float bottom = 0.0f;
        for( const aim_button_rect &rect : g_strip_rects ) {
            if( rect.row == static_cast<int>( idx ) ) {
                bottom = std::max( bottom, rect.y1 );
            }
        }
        return bottom;
    };

    // Everything that can be offered for one row, including the disabled state
    // and the reason shown in a tooltip / footer line. `extent` receives the band
    // of the disabled-reason line under the buttons; the button group's own bottom
    // is read back from the button rects, so the two pieces stay separate.
    auto draw_action_strip = [&]( const aim_row &row, item &it, std::size_t idx,
    aim_strip_extent &extent ) {
        const std::string action_row_key = row_key( row );
        const aim_row_actions actions = aim_row_action_offers(
            { .you = you, .row = row, .it = it, .busy = busy } );
        const std::vector<aim_row_action_item> items = aim_row_action_items( actions );

        std::vector<std::string> disabled;
        for( const aim_row_action_item &item : items ) {
            // The button's rectangle goes into the frame's hit table inside
            // strip_button; the mouse click itself is resolved from that table
            // after the whole list has been drawn. Only the keyboard fires here.
            const bool nav_fired = strip_button( idx, action_row_key, item.action_id.c_str(),
                                                 item.action, item.label.c_str(), item.enabled,
                                                 item.reason );
            if( nav_fired ) {
                perform_strip_action( row, it, item.action, "button" );
            }
            if( !item.enabled &&
                ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) ) {
                ImGui::SetTooltip( "%s", item.reason.c_str() );
            }
            if( !item.enabled ) {
                disabled.push_back( item.label + "：" + item.reason );
            }
            ImGui::SameLine();
        }
        ImGui::NewLine();

        if( !disabled.empty() ) {
            std::string reasons;
            for( const std::string &reason : disabled ) {
                if( !reasons.empty() ) {
                    reasons += "；";
                }
                reasons += reason;
            }
            // The reason line is its own zone: it starts below the button group
            // and is never part of the strip band the trace records.
            extent.reason_top = ImGui::GetCursorScreenPos().y;
            ImGui::PushStyleColor( ImGuiCol_Text, ImVec4( 0.62f, 0.62f, 0.62f, 1.0f ) );
            ImGui::TextWrapped( "不可用：%s", reasons.c_str() );
            ImGui::PopStyleColor();
            extent.reason_bottom = ImGui::GetCursorScreenPos().y;
        }
    };

    // Keep the whole action strip on screen when the row cannot be resolved,
    // but disable every button and spell out why. Hiding the strip made the
    // ambiguous case look like a successful move/merge.
    auto draw_blocked_action_strip = [&]( std::size_t idx, const std::string &reason,
    aim_strip_extent &extent ) {
        const std::vector<aim_row_action_item> items = aim_blocked_row_action_items( reason );
        ImGui::BeginDisabled();
        for( const aim_row_action_item &item : items ) {
            char id[96];
            std::snprintf( id, sizeof( id ), "%s##aimactblk%zu", item.label.c_str(), idx );
            ImGui::Button( id );
            const ImVec2 mn = ImGui::GetItemRectMin();
            const ImVec2 mx = ImGui::GetItemRectMax();
            g_strip_rects.push_back( aim_button_rect{ .label = item.label,
                                                      .row = static_cast<int>( idx ),
                                                      .x0 = mn.x, .y0 = mn.y, .x1 = mx.x,
                                                      .y1 = mx.y } );
            ImGui::SameLine();
        }
        ImGui::EndDisabled();
        ImGui::NewLine();
        extent.reason_top = ImGui::GetCursorScreenPos().y;
        ImGui::PushStyleColor( ImGuiCol_Text, ImVec4( 0.95f, 0.45f, 0.35f, 1.0f ) );
        ImGui::TextWrapped( "%s", reason.c_str() );
        ImGui::PopStyleColor();
        extent.reason_bottom = ImGui::GetCursorScreenPos().y;
    };

    const float list_width = 520.0f;
    // Reserve the footer before the two fill-height children. A child with
    // height 0 consumes the whole remaining content region, so the status line
    // drawn after EndChild landed below the window's clip rect: at 560 px the
    // "冲突/已消失" messages were invisible. The reserve is measured from the
    // same style the footer uses (Separator + the hotkey hint line + the status
    // line + their spacing). The hint line is reserved even when nothing is
    // selected so the list height never jumps when a row is picked.
    const auto &footer_style = ImGui::GetStyle();
    // The key bar occupies one of the reserved footer lines. Hiding it in the
    // option menu must hand that line back to the list instead of leaving a
    // blank band at the bottom of the panel.
    const bool keybar_visible = keybar_enabled();
    // Rows the key bar reserves. The context that gates row keys (panel focus,
    // open popup) only ever removes entries, so the widest variant is a stable
    // bound: opening the F1 table hides row keys without resizing the list under
    // it. A 125% bar reserves its second line instead of drawing over the status
    // line below.
    const float keybar_rows = keybar_visible ? keybar_reserved_rows() : 0.0f;
    const float footer_height = ImGui::GetTextLineHeight() * ( 3.0f + keybar_rows ) +
                                footer_style.ItemSpacing.y * 6.0f + 1.0f;
    const float content_height = -footer_height;
    // NavFlattened shares the parent's focus scope so Tab can leave the toolbar
    // and reach the rows instead of stopping at the child window boundary.
    if( ImGui::BeginChild( "aim_list", ImVec2( list_width, content_height ),
                           ImGuiChildFlags_Borders | ImGuiChildFlags_NavFlattened ) ) {
        if( nav_focus_row >= 0 ) {
            // Decide the ring first: the queued row navigation is the focus and
            // the selection for this frame, so an arrow followed by Enter can
            // never land on the row the ring just left. ImGui also saw the arrow
            // (the event layer feeds it before deciding ownership), so drop its
            // pending move request: the row navigation below is the only owner.
            ImGui::NavMoveRequestCancel();
            char nav_sel_id[64];
            std::snprintf( nav_sel_id, sizeof( nav_sel_id ), "##aim_row%d", nav_focus_row );
            const ImGuiID nav_row_id = ImGui::GetID( nav_sel_id );
            if( nav_row_id != 0 ) {
                ImGui::SetFocusID( nav_row_id, ImGui::GetCurrentWindow() );
                ImGui::SetNavCursorVisible( true );
            }
        }
        if( ImGui::Button( "把地面物品拖到这里放入背包（或点击拾取选中）",
                           ImVec2( -1.0f, 30.0f ) ) ) {
            map &here = get_map();
            map_stack stack = here.i_at( current_ground_tile() );
            int idx = 0;
            bool picked = false;
            for( item *it : stack ) {
                if( idx == g_selected_ground && it != nullptr ) {
                    aim_ground_request request{ idx, it->typeId(), ground_pickup_amount( *it ) };
                    queue_pickup( request );
                    picked = true;
                    break;
                }
                ++idx;
            }
            if( !picked ) {
                set_status_notice( "先在右侧地面列表选中物品" );
            }
        }
        if( ImGui::BeginDragDropTarget() ) {
            if( const ImGuiPayload *payload = ImGui::AcceptDragDropPayload( "GROUND_ITEM" ) ) {
                aim_ground_request request;
                if( parse_ground_payload( static_cast<const char *>( payload->Data ),
                                          static_cast<std::size_t>( payload->DataSize ), request ) ) {
                    queue_pickup( request );
                } else {
                    set_status_notice( "拖放来源已失效，请重新选择地面物品" );
                }
            }
            ImGui::EndDragDropTarget();
        }
        ImGui::Separator();
        // Rows are hit-tested from the per-frame table below; the trace after the
        // list reports it.
        int hovered_row = -1;
        // Rebuild the visual bands and the hit table every frame. The table's
        // rectangles are the ones ImGui really submitted this frame, so scroll
        // and clipping are already part of them; nothing is replaying a model.
        g_row_bands.clear();
        g_strip_rects.clear();
        g_hit_table = aim_hit_table{};
        g_action_bindings.clear();
        // Per-row assertion lines for this frame, emitted by the trace below.
        // A pass is printed once per layout; a mismatch is always printed so the
        // frame that drifted is named instead of a later click landing 30 px off.
        struct rect_check_line {
            std::string text;
            bool ok = true;
        };
        std::vector<rect_check_line> rect_checks;
        const float item_spacing_y = ImGui::GetStyle().ItemSpacing.y;
        if( visible.empty() ) {
            ImGui::Dummy( ImVec2( 0.0f, 40.0f ) );
            // Only a search keyword may claim "no match". With no keyword the
            // empty view is a category with nothing in it, and saying "no match"
            // next to an empty search box is what made a stray keypress look
            // like a stuck list.
            const char *empty_text = "（此分类没有物品）";
            if( snap.rows.empty() ) {
                empty_text = "（背包是空的）";
            } else if( view.filtering ) {
                empty_text = "（没有匹配的物品）";
            }
            ImGui::TextDisabled( "%s", empty_text );
        } else {
            // One height for every row, movable or worn. Different heights used to
            // make the row pitch depend on the row kind, so a pointer derived from
            // a row index drifted after every category boundary.
            const float row_height = ImGui::GetFrameHeight();
            std::string last_category;
            for( const std::size_t idx : visible ) {
                const aim_row &row = snap.rows[idx];
                if( row.category_name != last_category ) {
                    last_category = row.category_name;
                    ImGui::Spacing();
                    ImGui::TextDisabled( "▸ %s", last_category.c_str() );
                }
                const bool movable = row.source == aim_row_source::backpack;
                const std::string key = row_key( row );
                bool checked = is_checked( row );
                const ImVec2 row_start = ImGui::GetCursorScreenPos();
                const float band_top = row_start.y;
                // Reserve the checkbox column without submitting the checkbox
                // yet. ImGui's Tab order is the submission order, and the
                // checkbox used to be submitted before the row Selectable, so
                // forward Tab from a row text went straight to the action strip:
                // the checkbox was only reachable with Shift+Tab and looked
                // missing on the real machine. The Selectable is invisible and
                // starts at `text_start`, so the box is still drawn at the row's
                // first column; only the nav order changes (row -> checkbox ->
                // strip).
                const float chk_column = movable ? row_height : 20.0f;
                const ImVec2 text_start( row_start.x + chk_column + 6.0f, row_start.y );
                if( !movable ) {
                    // A worn/wielded row has no batch checkbox. The old empty
                    // 20 px gutter looked like an unchecked checkbox and was
                    // clicked as one (r19c), so mark it with a dim dash: same
                    // layout, no click target and no nav stop.
                    const float mid_y = row_start.y + row_height * 0.5f;
                    ImGui::GetWindowDrawList()->AddLine(
                        ImVec2( row_start.x + 5.0f, mid_y ),
                        ImVec2( row_start.x + chk_column - 5.0f, mid_y ),
                        ImGui::GetColorU32( ImGuiCol_TextDisabled ), 1.0f );
                }

                const std::string display_name = plain_name_by_row( row );
                const std::string badge = row_source_badge( row.source );
                // The source badge is painted before the name, so it takes part
                // of the 310 px name column. Reserve its width too; otherwise a
                // long worn-item name plus "［穿戴］" would run into the count
                // and weight columns even though the name alone was fitted.
                // The column starts at `text_start`, which is where SameLine put
                // the cursor when the checkbox was submitted first.
                const float name_column_x = text_start.x - ImGui::GetWindowPos().x;
                const float name_width =
                    std::max( 40.0f, 310.0f - name_column_x - 8.0f -
                              ImGui::CalcTextSize( badge.c_str() ).x );
                const std::string shown_name = ellipsize_to_width( display_name, name_width );

                // Own the whole row band. The checkbox left the line's text
                // baseline at FramePadding.y, so the Selectable is submitted one
                // baseline above the drawn row: its padded box then starts exactly
                // at row_top - spacing/2 and ends at row_bottom + spacing/2, which
                // makes it as tall as the row pitch. Drawn and clickable bands
                // share one centre and adjacent rows tile without a dead line. The
                // label is invisible; the texts are painted back over the band.
                char sel_id[64];
                std::snprintf( sel_id, sizeof( sel_id ), "##aim_row%zu", idx );
                const float row_base = ImGui::GetStyle().FramePadding.y;
                ImGui::SetCursorScreenPos( ImVec2( text_start.x, band_top - row_base ) );
                const bool row_activated =
                    ImGui::Selectable( sel_id, g_selected == static_cast<int>( idx ),
                                       ImGuiSelectableFlags_AllowDoubleClick,
                                       ImVec2( ImGui::GetContentRegionAvail().x, row_height ) );
                // Row rect before the inline action strip grows the layout: the
                // scroll decision below must compare the row, not the strip.
                const ImVec2 row_min = ImGui::GetItemRectMin();
                const ImVec2 row_max = ImGui::GetItemRectMax();
                // Record the row's real clickable rectangle for this frame. It is
                // clipped to what the list window actually shows, so a row that
                // is half scrolled out can only be hit where it is visible.
                const aim_rect row_rect = aim_rect_clip(
                                              aim_rect{ .x0 = row_min.x, .y0 = row_min.y,
                                                        .x1 = row_max.x, .y1 = row_max.y },
                                              current_clip() );
                g_hit_table.rows.push_back( aim_hit_row_rect{
                    .row_key = key,
                    .rect = row_rect,
                    .visible = !aim_rect_is_empty( row_rect ),
                    .disabled = false } );
                const bool row_hovered = ImGui::IsItemHovered();
                if( ImGui::IsItemFocused() ) {
                    row_nav_focused = true;
                    focused_row_index = static_cast<int>( idx );
                    // Same single focus state as the checkbox: keep the ring on
                    // the row that actually owns Enter/Space.
                    ImGui::SetNavCursorVisible( true );
                    // The Selectable's activation was dropped before this frame:
                    // Enter/Space on a focused row returned true and nothing used
                    // it. Route that activation through the row hotkey path (the
                    // same path the fallback below uses) instead of a new action,
                    // and accept the keys even when a mouse click hid the cursor.
                    // A command Enter chord (Ctrl+Enter = move, Alt+Enter = game)
                    // is never a row activation; Ctrl/Alt+Space is still Space.
                    const bool row_use_key =
                        !command_enter_down && !g_row_menu_open &&
                        ( ImGui::IsKeyPressed( ImGuiKey_Enter, false ) ||
                          ImGui::IsKeyPressed( ImGuiKey_KeypadEnter, false ) ||
                          ImGui::IsKeyPressed( ImGuiKey_Space, false ) );
                    if( row_use_key && ( row_activated || row_nav_focused ) ) {
                        row_nav_use_fired = true;
                    }
                }
                if( row_hovered ) {
                    hovered_row = static_cast<int>( idx );
                }
                const bool row_right_clicked = ImGui::IsItemClicked( ImGuiMouseButton_Right );
                if( row_right_clicked ) {
                    select_row_at( idx, aim_select_origin::mouse );
                    g_row_menu_row_key = key;
                    g_row_menu_pos = ImGui::GetIO().MousePos;
                    g_row_menu_requested = true;
                }
                if( row_hovered && !g_row_menu_open &&
                    ImGui::IsMouseDoubleClicked( ImGuiMouseButton_Left ) ) {
                    const aim_row_resolution resolution = resolve_aim_row( you, row );
                    if( resolution.status == aim_row_resolve_status::ambiguous ) {
                        set_status_notice( resolve_refusal( resolution ) );
                    } else if( resolution.live != nullptr &&
                               examine_item_menu::rate_action_use( you, *resolution.live ) !=
                               examine_item_menu::hint_rating::cant ) {
                        queue_row_action( row, row_action::use );
                    }
                }
                if( movable && ImGui::BeginDragDropSource() ) {
                    ImGui::SetDragDropPayload( "AIM_ROW", key.c_str(), key.size() + 1 );
                    ImGui::Text( "移动：%s（%d 件）", display_name.c_str(), g_move_amount );
                    ImGui::EndDragDropSource();
                }

                // Submit the checkbox after the row Selectable so the nav order
                // is row -> checkbox -> action strip. It goes back to the row's
                // first column; the Selectable's rectangle starts at
                // `text_start`, so a click on the box belongs to ImGui's checkbox
                // and never falls through to the manual row hit table.
                if( movable ) {
                    char chk_id[64];
                    std::snprintf( chk_id, sizeof( chk_id ), "##aim_chk%zu", idx );
                    ImGui::SetCursorScreenPos( row_start );
                    const bool checkbox_pressed = ImGui::Checkbox( chk_id, &checked );
                    const bool checkbox_focused = ImGui::IsItemFocused();
                    if( checkbox_focused ) {
                        // Ring on the checkbox: letters act on its row.
                        focused_row_index = static_cast<int>( idx );
                        // The nav cursor is the focus ring ImGui draws for this
                        // item. It is one state: making it visible here keeps the
                        // ring and the Enter/Space target on the same item after
                        // a mouse click hid the cursor.
                        ImGui::SetNavCursorVisible( true );
                    }
                    // ImGui only routes Enter/Space to a focused checkbox while
                    // its nav cursor is visible. A checkbox the player focused
                    // by mouse still owns those keys, so accept them here too;
                    // when ImGui already activated the item the same press is
                    // not repeated. ImGui's own activation ignores Ctrl/Alt, so
                    // a command Enter chord (Ctrl+Enter = move) must suppress
                    // that press too or the check would toggle before the move.
                    // Ctrl/Alt+Space is still Space and toggles: it is not a
                    // panel chord, so the checkbox never goes dead.
                    const bool enter_or_space = ImGui::IsKeyPressed( ImGuiKey_Enter, false ) ||
                                                ImGui::IsKeyPressed( ImGuiKey_KeypadEnter, false ) ||
                                                ImGui::IsKeyPressed( ImGuiKey_Space, false );
                    const bool checkbox_key = checkbox_focused && enter_or_space &&
                                              !command_enter_down && !g_row_menu_open;
                    if( !command_enter_down && !g_row_menu_open &&
                        ( checkbox_pressed || checkbox_key ) ) {
                        const bool now_checked = toggle_checked( snap, idx );
                        if( now_checked ) {
                            select_row_at( idx, aim_select_origin::mouse );
                        }
                    }
                }

                // Paint the row's texts inside the band the Selectable claimed.
                // SameLine + SetCursorScreenPos re-enters the line at the name
                // column without growing it, so the pitch stays uniform.
                ImGui::SameLine( 0.0f, 0.0f );
                ImGui::SetCursorScreenPos( text_start );
                const bool name_truncated = shown_name != display_name;
                if( row_hovered ) {
                    const bool tooltip_ready = ui2::aim::aim_row_tooltip_ready(
                        g_row_tooltip_timer,
                        name_truncated ? row_key( row ) : std::string_view{},
                        name_truncated, ImGui::GetTime() );
                    if( tooltip_ready ) {
                        ImGui::SetTooltip( "%s", display_name.c_str() );
                    }
                }
                const std::string row_text = badge + shown_name;
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted( row_text.c_str() );

                ImGui::SameLine( 310.0f );
                ImGui::TextDisabled( "x%d ｜ %.2f kg ｜ %.2f L", row.count, to_kg( row.weight ),
                                     to_l( row.volume ) );

                aim_row_band band;
                band.row = static_cast<int>( idx );
                band.row_top = band_top;
                band.row_bottom = band_top + row_height;
                // The model's clickable band, derived from the row band exactly
                // like Selectable pads its item rect. The assertion below proves
                // this equals the rect ImGui actually submitted; the trace prints
                // the same model band the hit table is checked against.
                const aim_row_hit model_hit =
                    aim_row_hit_band( band_top, row_height, item_spacing_y );
                band.hit_top = model_hit.hit_top;
                band.hit_bottom = model_hit.hit_bottom;
                if( g_selected == static_cast<int>( idx ) ) {
                    const aim_row_resolution resolution = resolve_aim_row( you, row );
                    ImGui::Indent( 30.0f );
                    const float strip_top = ImGui::GetCursorScreenPos().y;
                    aim_strip_extent extent;
                    if( resolution.status == aim_row_resolve_status::ok ) {
                        draw_action_strip( row, *resolution.live, idx, extent );
                    } else {
                        draw_blocked_action_strip( idx, resolve_refusal( resolution ), extent );
                    }
                    const float block_end = ImGui::GetCursorScreenPos().y;
                    ImGui::Unindent( 30.0f );
                    // The button group and the disabled-reason line below it are
                    // two different zones. The strip band is the buttons only
                    // (read back from their own rects); the reason line gets its
                    // own band. Folding both into `strip_bottom` reported a 26 px
                    // button row as 56 px and made every row below it look pushed.
                    band.strip_top = strip_top;
                    band.strip_bottom = std::max( strip_buttons_bottom( idx ), strip_top );
                    band.reason_top = extent.reason_top;
                    band.reason_bottom = extent.reason_bottom;
                    // The action strip is drawn below the row, so scroll after it:
                    // selecting the last row from the keyboard used to leave the
                    // strip under the list's bottom edge. Only the keyboard sets
                    // g_scroll_to_selected; a mouse click never scrolls, so the rows
                    // and the strip buttons stay under the pointer.
                    if( g_scroll_to_selected ) {
                        const float view_top = ImGui::GetWindowPos().y;
                        const float view_bottom = view_top + ImGui::GetWindowHeight();
                        // Include the whole drawn block (buttons and the reason
                        // line), otherwise a selected last row would leave its
                        // buttons or its reasons clipped.
                        if( !aim_row_fully_visible( band_top, block_end, view_top,
                                                    view_bottom ) ) {
                            const int last = static_cast<int>( visible.back() );
                            ImGui::SetScrollHereY(
                                aim_row_scroll_anchor( static_cast<int>( idx ), last ) );
                        }
                        g_scroll_to_selected = false;
                    }
                }
                g_row_bands.push_back( band );
                // Per-frame assertion: the row band the layout meant to draw is
                // compared against the Selectable rectangle ImGui really submitted
                // (after removing Selectable's half-spacing pad), and the strip may
                // only follow the row while the reason line may only follow the
                // buttons. The row band is read from the cursor captured *before*
                // the strip, so it can never include the strip's height.
                {
                    const aim_row_hit drawn =
                        aim_row_draw_band( row_min.y, row_max.y, item_spacing_y );
                    // One predicate, unit-tested: a 1 px drift between the table
                    // band and the drawn band, a strip that is not one button row
                    // tall or a band that overlaps another all fail.
                    const bool ok = aim_row_block_ok( {
                        .band = band,
                        .item_min_y = row_min.y,
                        .item_max_y = row_max.y,
                        .item_spacing_y = item_spacing_y,
                        .row_height = row_height,
                        .button_height = ImGui::GetFrameHeight() } );
                    char note[352];
                    std::snprintf( note, sizeof( note ),
                                   "aimrect_check row=%s drawn=%.1f..%.1f table=%.1f..%.1f "
                                   "hit=%.1f..%.1f strip=%.1f..%.1f reason=%.1f..%.1f ok=%d",
                                   key.c_str(), drawn.draw_top, drawn.draw_bottom, band.row_top,
                                   band.row_bottom, band.hit_top, band.hit_bottom,
                                   band.strip_top, band.strip_bottom, band.reason_top,
                                   band.reason_bottom, ok ? 1 : 0 );
                    rect_checks.push_back( rect_check_line{ .text = note, .ok = ok } );
                }
            }
        }
        // Table-driven mouse. Left-button events were captured at the SDL layer
        // with draw-space coordinates. Each one is resolved against *this*
        // frame's rectangles: a press stores the row/action identity, a release
        // fires only when it names the same identity. A gap, a clipped-away row,
        // a disabled button or a press on one target released over another all
        // resolve to "no hit", so nothing is guessed from a layout model. Taking
        // the frame's events (instead of polling ImGui's MouseClicked) keeps a
        // click whose down and up landed between two overlay frames from being
        // lost, and always empties the buffer so no click outlives this frame.
        {
            const bool popup_open = ImGui::IsPopupOpen(
                                        "", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel ) ||
                                    g_row_menu_open;
            const std::vector<aim_mouse_click> frame_clicks =
                aim_click_take_frame( g_mouse_clicks, true );
            auto trace_hit = [&]( const char *phase, const aim_hit_target &t,
                                  const aim_mouse_click &click, bool inside ) {
                const char *kind = t.kind == aim_hit_kind::row ? "row" :
                                   t.kind == aim_hit_kind::action ? "action" : "none";
                char note[640];
                std::snprintf( note, sizeof( note ),
                               "aimhit phase=%s kind=%s row=%s act=%s dy=%.1f inside=%d "
                               "pointer=(%.0f,%.0f)",
                               phase, kind, t.row_key.empty() ? "-" : t.row_key.c_str(),
                               t.action_id.empty() ? "-" : t.action_id.c_str(), t.dy,
                               inside ? 1 : 0, click.x, click.y );
                cata_imgui::trace_note( note );
            };
            for( const aim_mouse_click &click : frame_clicks ) {
                if( popup_open ) {
                    // A modal/popup owns the click; its own controls handle it.
                    g_hit_press = aim_hit_press{};
                    continue;
                }
                const aim_hit_target t = aim_hit_test( g_hit_table, click.x, click.y );
                if( click.down ) {
                    g_hit_press = aim_hit_press_from( t );
                    trace_hit( "press", t, click, g_hit_press.valid );
                    continue;
                }
                const bool fire = aim_hit_release_matches( g_hit_press, t );
                trace_hit( "release", t, click, fire );
                if( fire ) {
                    if( t.kind == aim_hit_kind::row ) {
                        const int idx = find_row_index( snap, t.row_key );
                        if( idx >= 0 ) {
                            select_row_at( static_cast<std::size_t>( idx ),
                                           aim_select_origin::mouse );
                            char note[96];
                            std::snprintf( note, sizeof( note ),
                                           "aimclick row=%d src=mouse-table", idx );
                            cata_imgui::trace_note( note );
                        }
                    } else if( t.kind == aim_hit_kind::action ) {
                        for( const aim_action_binding &binding : g_action_bindings ) {
                            if( binding.row_key != t.row_key || binding.action_id != t.action_id ) {
                                continue;
                            }
                            const int idx = find_row_index( snap, t.row_key );
                            if( idx < 0 ) {
                                break;
                            }
                            const aim_row &row = snap.rows[static_cast<std::size_t>( idx )];
                            const aim_row_resolution resolution = resolve_aim_row( you, row );
                            if( resolution.status != aim_row_resolve_status::ok ) {
                                set_status_notice( resolve_refusal( resolution ) );
                                break;
                            }
                            switch( binding.action ) {
                                case aim_strip_action::use:
                                    queue_row_action( row, row_action::use );
                                    break;
                                case aim_strip_action::eat:
                                    queue_row_action( row, row_action::eat );
                                    break;
                                case aim_strip_action::wear:
                                    queue_row_action( row, row_action::wear );
                                    break;
                                case aim_strip_action::takeoff:
                                    queue_row_action( row, row_action::takeoff );
                                    break;
                                case aim_strip_action::drop:
                                    request_drop( row, *resolution.live, "button" );
                                    break;
                                case aim_strip_action::container:
                                    g_container_row_key = row_key( row );
                                    g_open_container_popup = true;
                                    break;
                            }
                            cata_imgui::trace_button_click();
                            break;
                        }
                    }
                }
                g_hit_press = aim_hit_press{};
            }
        }
        // Nothing under the pointer this frame: leaving the truncated row must
        // drop the timer, otherwise re-entering it would show the tooltip at
        // once instead of after a fresh rest.
        if( hovered_row < 0 ) {
            ui2::aim::aim_row_tooltip_ready( g_row_tooltip_timer, {}, false, ImGui::GetTime() );
        }
        // The ruler. Every visible row and every strip button prints its drawn
        // band (`y0`..`y1`) so a click coordinate can be checked against the band
        // it should hit instead of the band the caller guessed. The dump repeats
        // while the pointer is inside the list (where a click can happen) and
        // otherwise only when the layout changed, which keeps a run readable.
        {
            const ImVec2 mp = ImGui::GetIO().MousePos;
            const ImVec2 child_min = ImGui::GetWindowPos();
            const ImVec2 child_size = ImGui::GetWindowSize();
            const ImVec2 child_max( child_min.x + child_size.x, child_min.y + child_size.y );
            const float scroll_y = ImGui::GetScrollY();
            g_list_scroll_y = scroll_y;
            std::string signature;
            char chunk[192];
            std::snprintf( chunk, sizeof( chunk ), "rows=%zu scroll=%.1f view=%.1f sel=%d",
                           g_row_bands.size(), scroll_y, child_max.y - child_min.y, g_selected );
            signature += chunk;
            for( const aim_row_band &band : g_row_bands ) {
                std::snprintf( chunk, sizeof( chunk ),
                               "|%d:%.1f:%.1f:%.1f:%.1f:%.1f:%.1f:%.1f:%.1f",
                               band.row, band.row_top, band.row_bottom, band.hit_top,
                               band.hit_bottom, band.strip_top, band.strip_bottom,
                               band.reason_top, band.reason_bottom );
                signature += chunk;
            }
            const bool pointer_inside = mp.x >= child_min.x && mp.x <= child_max.x &&
                                        mp.y >= child_min.y && mp.y <= child_max.y;
            const bool layout_changed = signature != g_rect_signature;
            if( pointer_inside || layout_changed ) {
                for( const aim_row_band &band : g_row_bands ) {
                    std::snprintf( chunk, sizeof( chunk ),
                                   "aimrect row=%d y0=%.1f y1=%.1f hit_y0=%.1f hit_y1=%.1f "
                                   "strip_y0=%.1f strip_y1=%.1f reason_y0=%.1f reason_y1=%.1f",
                                   band.row, band.row_top, band.row_bottom, band.hit_top,
                                   band.hit_bottom, band.strip_top, band.strip_bottom,
                                   band.reason_top, band.reason_bottom );
                    cata_imgui::trace_note( chunk );
                }
                for( const aim_button_rect &button : g_strip_rects ) {
                    std::snprintf( chunk, sizeof( chunk ),
                                   "aimrect row=btn:%s y0=%.1f y1=%.1f owner=%d x0=%.1f x1=%.1f",
                                   button.label.c_str(), button.y0, button.y1, button.row,
                                   button.x0, button.x1 );
                    cata_imgui::trace_note( chunk );
                }
                g_rect_signature = signature;
            }
            // The row/strip/reason assertion. A mismatch is printed every frame
            // it lasts; the matching `ok=1` lines are printed once per layout so
            // the next real-machine run can confirm them instead of assuming.
            for( const rect_check_line &check : rect_checks ) {
                if( !check.ok || layout_changed ) {
                    cata_imgui::trace_note( check.text.c_str() );
                }
            }
        }
        // One line per pointer transition. The acceptance harness reads it to
        // tell "the pointer never reached a row" from "it reached row N but
        // something else took the click": win=1 means the pointer is inside the
        // aim_list child, want=1 that the overlay owned the mouse this frame.
        // `hit_dy` and the hit band now come from the same frame table the click
        // lookup uses, so a non-zero value means the pointer really is off the
        // centre of the rectangle it is over, never a replayed layout model.
        {
            const ImVec2 mp = ImGui::GetIO().MousePos;
            const bool list_hovered = ImGui::IsWindowHovered();
            const bool mouse_down = ImGui::IsMouseDown( ImGuiMouseButton_Left );
            const aim_zone_hit zone = aim_zone_at_y( mp.y, g_row_bands );
            const aim_hit_target hover = aim_hit_test( g_hit_table, mp.x, mp.y );
            g_hovered_button = hover.kind == aim_hit_kind::action ? 1 : -1;
            g_hovered_button_label = hover.kind == aim_hit_kind::action ? hover.action_id :
                                     std::string();
            const char *hover_label = g_hovered_button_label.empty() ? "-" :
                                      g_hovered_button_label.c_str();
            float hit_y0 = 0.0f;
            float hit_y1 = 0.0f;
            float hit_dy = 0.0f;
            if( hover.kind != aim_hit_kind::none ) {
                hit_y0 = hover.rect.y0;
                hit_y1 = hover.rect.y1;
                hit_dy = hover.dy;
            }
            if( list_hovered != g_traced_list_hovered || hovered_row != g_traced_hover_row ||
                mouse_down != g_traced_mouse_down || g_hovered_button != g_traced_hover_button ||
                mp.x != g_traced_pointer.x || mp.y != g_traced_pointer.y ) {
                const char *zone_name = "blank";
                if( zone.zone == aim_list_zone::row ) {
                    zone_name = "row";
                } else if( zone.zone == aim_list_zone::action_strip ) {
                    zone_name = "strip";
                }
                char note[384];
                std::snprintf( note, sizeof( note ),
                               "aimhover win=%d zone=%s band=%d row=%d down=%d want=%d "
                               "pointer=(%.0f,%.0f) hover_row=%d hover_btn=%s "
                               "hit_y0=%.1f hit_y1=%.1f hit_dy=%.1f mouse=(%.0f,%.0f)",
                               list_hovered ? 1 : 0, zone_name, zone.row, hovered_row,
                               mouse_down ? 1 : 0, ImGui::GetIO().WantCaptureMouse ? 1 : 0,
                               mp.x, mp.y, hovered_row, hover_label,
                               hit_y0, hit_y1, hit_dy, mp.x, mp.y );
                cata_imgui::trace_note( note );
                g_traced_list_hovered = list_hovered;
                g_traced_hover_row = hovered_row;
                g_traced_mouse_down = mouse_down;
                g_traced_hover_button = g_hovered_button;
                g_traced_pointer = mp;
            }
        }
    }
    ImGui::EndChild();

    // A focused row's Selectable activation (Enter/Space) was the dropped return
    // value this panel's row "use" used to lose. The row acted on is the one the
    // focus ring is on; the selection is independent, and the same hotkey path
    // then runs on the ring's index.
    if( row_nav_use_fired && focused_row_index >= 0 ) {
        apply_row_hotkey_at( snap, focused_row_index, row_hotkey::use );
        note_handled_key( aim_key_id::row_use );
    }

    ImGui::SameLine();
    if( ImGui::BeginChild( "aim_right_panel", ImVec2( 0.0f, content_height ), true ) ) {
        const float inner_height = ImGui::GetContentRegionAvail().y;
        // The detail scroll keeps a 120 px floor so a short window never squeezes
        // it to nothing. Raising it would only push the fixed-height move block
        // further past the clip; the floor is not what overflows, the window's
        // own minimum size is, so it stays as is.
        if( ImGui::BeginChild( "aim_detail_scroll", ImVec2( 0.0f, std::max( 120.0f, inner_height - 292.0f ) ),
                               false ) ) {
            if( g_selected >= 0 && g_selected < static_cast<int>( snap.rows.size() ) ) {
                const aim_row &row = snap.rows[static_cast<std::size_t>( g_selected )];
                const aim_row_resolution resolution = resolve_aim_row( you, row );
                if( resolution.status == aim_row_resolve_status::ok ) {
                    draw_detail( row, *resolution.live );
                } else if( resolution.status == aim_row_resolve_status::ambiguous ) {
                    ImGui::PushStyleColor( ImGuiCol_Text, ImVec4( 0.95f, 0.45f, 0.35f, 1.0f ) );
                    ImGui::TextWrapped( "%s", resolve_refusal( resolution ).c_str() );
                    ImGui::PopStyleColor();
                } else {
                    ImGui::TextDisabled( "（物品已变化，请重新选择）" );
                }
            } else {
                ImGui::TextDisabled( "选择左侧物品查看真实详情" );
                ImGui::Separator();
                ImGui::TextDisabled( "右侧下方选择落点并移动。" );
            }
        }
        ImGui::EndChild();

        ImGui::Separator();
        // This block is the selected row's own move control, not a copy of the
        // last prompt: everything it shows is derived from the current frame's
        // selection. That is why a cancelled drop confirmation used to leave a
        // dead "移动 1–N 件到地图" block behind — the block never tracked the
        // prompt at all, it was drawn for every selection and every empty one.
        // Now only a row that can actually move to the map (backpack) or a batch
        // check draws it; anything else keeps just its refusal line.
        const bool has_active = g_selected >= 0 && g_selected < static_cast<int>( snap.rows.size() );
        const aim_row *active_row = has_active ?
                                    &snap.rows[static_cast<std::size_t>( g_selected )] : nullptr;
        const bool active_movable = active_row != nullptr &&
                                    active_row->source == aim_row_source::backpack;

        // One plan drives the block: executable rows give the amount clamp and
        // the summary, skipped checks keep the block (and its count) visible.
        const auto batch_plan = plan_checked_batch( snap, g_move_amount );
        const auto has_batch = !g_checked_anchors.empty() &&
                               ( batch_plan.row_max > 0 || batch_plan.skipped() > 0 );
        const auto amount_max = std::max( batch_plan.row_max,
                                          active_movable ? active_row->count : 0 );
        const bool block_visible = active_movable || has_batch;

        if( block_visible ) {
            ImGui::TextDisabled( "移动 1–N 件到地图" );
            // Plain name: the block must name the row the list shows, not
            // item::tname()'s colour tags (they leaked and were cut off).
            if( active_movable ) {
                ImGui::Text( "当前物品：%s（最多 %d 件）", plain_name_by_row( *active_row ).c_str(),
                             active_row->count );
            }
            if( has_batch ) {
                ImGui::Text( "批量勾选：%d 行（按行各自上限，最多到 %d）",
                             static_cast<int>( g_checked_anchors.size() ),
                             std::max( 1, batch_plan.row_max ) );
            }

            // 3x3 ground grid around the player. Clicking a cell only selects the
            // destination; the explicit button below still owns the commit.
            static const int grid[3][3] = { { 8, 1, 2 }, { 7, 0, 3 }, { 6, 5, 4 } };
            ImGui::BeginDisabled( g_move_pending );
            for( int gy = 0; gy < 3; ++gy ) {
                for( int gx = 0; gx < 3; ++gx ) {
                    const int ti = grid[gy][gx];
                    if( gx > 0 ) {
                        ImGui::SameLine();
                    }
                    if( g_dest_index == ti ) {
                        ImGui::PushStyleColor( ImGuiCol_Button, ImVec4( 0.24f, 0.52f, 0.86f, 1.0f ) );
                    }
                    char dest_label[64];
                    std::snprintf( dest_label, sizeof( dest_label ), "%s##dest%d", targets[ti].label, ti );
                    if( ImGui::Button( dest_label, ImVec2( 72.0f, 26.0f ) ) ) {
                        g_dest_index = ti;
                        set_status_notice( "已选择落点" );
                    }
                    if( g_dest_index == ti ) {
                        ImGui::PopStyleColor();
                    }

                    if( ImGui::BeginDragDropTarget() ) {
                        if( const ImGuiPayload *payload = ImGui::AcceptDragDropPayload( "AIM_ROW" ) ) {
                            const std::string key( static_cast<const char *>( payload->Data ),
                                                   static_cast<std::size_t>( payload->DataSize ) - 1 );
                            const int idx = find_row_index( snap, key );
                            if( idx >= 0 ) {
                                const aim_row &dropped = snap.rows[static_cast<std::size_t>( idx )];
                                if( dropped.source != aim_row_source::backpack ) {
                                    set_status_notice( "穿戴/持握中的物品不能直接移动。" );
                                } else {
                                    const int amount = g_selected == idx ?
                                                       std::max( 1, std::min( g_move_amount, dropped.count ) ) : 1;
                                    if( g_selected != idx ) {
                                        select_row_at( static_cast<std::size_t>( idx ),
                                                       aim_select_origin::mouse );
                                    }
                                    queue_move( dropped, amount, targets[ti] );
                                }
                            } else {
                                set_status_notice( "拖放来源已失效，请重新选择" );
                            }
                        }
                        ImGui::EndDragDropTarget();
                    }
                }
            }
            ImGui::EndDisabled();

            ImGui::SetNextItemWidth( 110.0f );
            ImGui::InputInt( "##move_amount", &g_move_amount, 1, 10 );
            ImGui::SameLine();
            ImGui::TextDisabled( has_batch ? "每行数量（按各自上限截断）" : "数量（1–%d）", amount_max );
            g_move_amount = std::max( 1, std::min( g_move_amount, std::max( 1, amount_max ) ) );

            if( has_batch ) {
                const auto plan = plan_checked_batch( snap, g_move_amount );
                // Skipped rows still deserve their own report, so the button stays
                // live when the plan has skips even though it moves nothing.
                ImGui::BeginDisabled( g_move_pending || ( plan.empty() && plan.skipped() == 0 ) );
                char batch_label[160];
                if( plan.skipped() > 0 ) {
                    std::snprintf( batch_label, sizeof( batch_label ),
                                   "移动勾选 %d 行（合计 %d 件，另 %d 行将跳过）→ %s",
                                   static_cast<int>( plan.requests.size() ), plan.total,
                                   plan.skipped(), targets[g_dest_index].label );
                } else {
                    std::snprintf( batch_label, sizeof( batch_label ),
                                   "移动勾选 %d 行（合计 %d 件）→ %s",
                                   static_cast<int>( plan.requests.size() ), plan.total,
                                   targets[g_dest_index].label );
                }
                if( ImGui::Button( g_move_pending ? "已提交，等待执行" : batch_label,
                                   ImVec2( -1.0f, 0.0f ) ) ) {
                    queue_checked_batch( snap, g_move_amount, targets[g_dest_index] );
                }
                ImGui::EndDisabled();
            } else if( active_movable && active_row != nullptr ) {
                ImGui::BeginDisabled( g_move_pending );
                char move_label[96];
                std::snprintf( move_label, sizeof( move_label ), "移动 %d 件 → %s", g_move_amount,
                               targets[g_dest_index].label );
                if( ImGui::Button( g_move_pending ? "已提交，等待执行" : move_label, ImVec2( -1.0f, 0.0f ) ) ) {
                    queue_move( *active_row, g_move_amount, targets[g_dest_index] );
                }
                ImGui::EndDisabled();
            }
            ImGui::TextDisabled( "容量、重量、归属与落点由活动结算；提交后自动推进。" );
            if( g_move_pending ) {
                ImGui::TextDisabled( "移动活动进行中，完成后面板自动恢复。" );
            }
        } else if( has_active ) {
            ImGui::TextDisabled( "穿戴/持握中的物品不能直接移动；先用行内按钮脱下/收起。" );
        } else {
            ImGui::TextDisabled( "先选中左侧物品，或勾选若干行。" );
        }

        // Recorded after the draw so the amount is the value the field really
        // showed (post-clamp). The row key/name come from the same selection the
        // block was built from, never from a cached prompt.
        g_move_panel = {
            .valid = true,
            .visible = block_visible,
            .batch = has_batch,
            .active_item_line = active_movable,
            .amount = g_move_amount,
            .amount_max = block_visible ? amount_max : 0,
            .row_key = active_row != nullptr ? row_key( *active_row ) : std::string(),
            .row_name = active_row != nullptr ? plain_name_by_row( *active_row ) : std::string(),
        };
    }
    ImGui::EndChild();

    // Container picker. Every target stays visible; the ones that reject the
    // item say why, so the refusal path is explicit instead of silent.
    if( g_open_container_popup ) {
        ImGui::OpenPopup( "放入容器##aim" );
        g_open_container_popup = false;
        // Pre-highlight the first destination. The picker owns its cursor (see
        // below), so this is the row Return activates before any Up/Down.
        g_container_cursor = 0;
    }
    g_container_picker_visible = false;
    if( ImGui::BeginPopup( "放入容器##aim" ) ) {
        g_container_picker_visible = true;
        if( ImGui::IsKeyPressed( ImGuiKey_Escape ) ) {
            ImGui::CloseCurrentPopup();
        }
        const int container_idx = g_container_row_key.empty() ? -1 :
                                  find_row_index( snap, g_container_row_key );
        const bool has_row = container_idx >= 0;
        const aim_row_resolution resolution = has_row ?
                                              resolve_aim_row( you, snap.rows[static_cast<std::size_t>( container_idx )] ) :
                                              aim_row_resolution{};
        if( resolution.status != aim_row_resolve_status::ok ) {
            ImGui::TextWrapped( "%s", resolve_refusal( resolution ).c_str() );
        } else {
            const item *child = resolution.live;
            ImGui::Text( "把 %s 放入：", plain_name( *child ).c_str() );
            ImGui::Separator();
            // Snapshot the destinations first: the keyboard cursor, the mouse
            // click and the drawn highlight must all see the same list, and the
            // cursor only ever addresses rows the item can actually go into.
            std::vector<ui2::gear::container_target> here;
            std::vector<std::string> refusal;
            int pick_count = 0;
            for( const ui2::gear::container_target &target : ui2::gear::container_targets( you ) ) {
                if( target.ptr == nullptr ) {
                    continue;
                }
                refusal.push_back( ui2::gear::container_rejection( *target.ptr, *child ) );
                if( refusal.back().empty() ) {
                    ++pick_count;
                }
                here.push_back( target );
            }
            // ImGui navigation is deliberately not used for these rows: the
            // picker opens from a button, so ImGui's cursor starts outside the
            // popup and the first Down is spent entering it (the highlight
            // stayed on the first destination and Return confirmed it). The
            // queued Up/Down/PageUp/PageDown/Home/End drive this cursor instead.
            // We are inside BeginPopup, so the popup is open *this* frame: apply
            // the nav even on the opening frame, otherwise a Down delivered right
            // after the click that opened the picker was silently dropped.
            g_container_cursor = aim_pick_cursor( g_container_cursor, nav.delta, nav.to_home,
                                                  nav.to_end, pick_count );
            if( !nav.is_empty() ) {
                char note[128];
                std::snprintf( note, sizeof( note ),
                               "aim_container_nav delta=%d home=%d end=%d cursor=%d count=%d",
                               nav.delta, nav.to_home ? 1 : 0, nav.to_end ? 1 : 0,
                               g_container_cursor, pick_count );
                cata_imgui::trace_note( note );
            }
            const bool confirm = ImGui::IsKeyPressed( ImGuiKey_Enter ) ||
                                 ImGui::IsKeyPressed( ImGuiKey_KeypadEnter );
            int pick_index = 0;
            for( std::size_t i = 0; i < here.size(); ++i ) {
                char label[640];
                const bool accepts = refusal[i].empty();
                const bool highlighted = accepts && pick_index == g_container_cursor;
                if( accepts ) {
                    std::snprintf( label, sizeof( label ), "%s##aimcont%zu",
                                   here[i].path.c_str(), i );
                } else {
                    std::snprintf( label, sizeof( label ), "%s（%s）##aimcont%zu",
                                   here[i].path.c_str(), refusal[i].c_str(), i );
                }
                // NoNav keeps ImGui from putting a second, independent highlight
                // on these rows; the panel's cursor is the only one on screen.
                ImGui::PushItemFlag( ImGuiItemFlags_NoNav, true );
                const bool clicked = ImGui::Selectable(
                                         label, highlighted,
                                         accepts ? ImGuiSelectableFlags_None :
                                         ImGuiSelectableFlags_Disabled );
                ImGui::PopItemFlag();
                if( accepts && ( clicked || ( highlighted && confirm ) ) ) {
                    queue_container_action( snap.rows[static_cast<std::size_t>( container_idx )],
                                            here[i].key );
                    ImGui::CloseCurrentPopup();
                    break;
                }
                if( accepts ) {
                    ++pick_index;
                }
            }
            if( here.empty() ) {
                ImGui::TextDisabled( "没有可用容器。" );
            }
        }
        ImGui::EndPopup();
    }

    // Always-on confirmation for drop. The test path needs a visible cancel, and
    // favourite/active items make an accidental drop unrecoverable.
    if( g_open_drop_confirm ) {
        ImGui::OpenPopup( "确认丢弃##aim" );
        g_open_drop_confirm = false;
    }
    {
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        const float top = ui2::shell::workspace_top();
        ImGui::SetNextWindowPos( layout::workspace_center( display, top ),
                                 ImGuiCond_Always, ImVec2( 0.5f, 0.5f ) );
        ImGui::SetNextWindowSizeConstraints( ImVec2( 0.0f, 0.0f ),
                                             layout::fit_panel_below( {
            .display = display, .requested = display, .top = top,
        } ) );
    }
    if( ImGui::BeginPopupModal( "确认丢弃##aim", nullptr, ImGuiWindowFlags_AlwaysAutoResize ) ) {
        const int idx = g_drop_confirm_key.empty() ? -1 :
                        find_row_index( snap, g_drop_confirm_key );
        const aim_row_resolution resolution = idx >= 0 ?
                                              resolve_aim_row( you, snap.rows[static_cast<std::size_t>( idx )] ) :
                                              aim_row_resolution{};
        if( resolution.status != aim_row_resolve_status::ok ) {
            ImGui::TextWrapped( "%s", resolve_refusal( resolution ).c_str() );
            // A modal popup is not auto-closed by ImGui on Escape, so the
            // failure branch needs the same Esc exit as the confirm branch.
            // The shell hands Escape to the popup while it is open, so without
            // this the keyboard has no way out of a row that stopped resolving.
            if( press_button( 100001, "关闭##aimdropclose", "关闭", true, ImVec2( 0.0f, 0.0f ) ) ||
                ImGui::IsKeyPressed( ImGuiKey_Escape ) ) {
                g_drop_confirm_key.clear();
                restore_selection_status();
                ImGui::CloseCurrentPopup();
            }
        } else {
            const item *it = resolution.live;
            ImGui::Text( "动作：丢下到脚下地面" );
            ImGui::Text( "对象：%s", plain_name( *it ).c_str() );
            ImGui::TextWrapped( "后果：物品将从角色身上移开并落到脚下地面；取消不会改变任何东西。" );
            ImGui::Separator();
            if( press_button( 100002, "确认丢下##aimdropok", "确认丢下", true,
                              ImVec2( 100.0f, 0.0f ) ) ) {
                queue_row_action( snap.rows[static_cast<std::size_t>( idx )],
                                  row_action::drop );
                g_drop_confirm_key.clear();
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if( press_button( 100003, "取消##aimdropcancel", "取消", true,
                              ImVec2( 80.0f, 0.0f ) ) ||
                ImGui::IsKeyPressed( ImGuiKey_Escape ) ) {
                g_drop_confirm_key.clear();
                // Cancelling rejects the prompt, so the footer must fall back to
                // the selected row's hint instead of keeping "请确认丢下 …".
                restore_selection_status();
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndPopup();
    }
    {
        // A prompt can leave the screen without running either branch above
        // (ImGui-level close, a future p_open button). Only a queued drop may
        // keep the prompt text; every other close is a cancel.
        const bool drop_confirm_open = ImGui::IsPopupOpen( "确认丢弃##aim" );
        if( g_drop_confirm_shown && !drop_confirm_open &&
            g_pending.kind != pending_kind::drop ) {
            g_drop_confirm_key.clear();
            restore_selection_status();
        }
        g_drop_confirm_shown = drop_confirm_open;
    }

    // Item-row context menu. One popup id serves every row: a right click
    // remembers the row key and pointer position, and the menu is drawn here
    // after the list so its geometry is not clipped by the aim_list child. The
    // items come from the same shared row-action list the inline strip draws.
    {
        g_row_menu_state = {};
        g_row_menu_state.pointer = {
            .x0 = g_row_menu_pos.x, .y0 = g_row_menu_pos.y,
            .x1 = g_row_menu_pos.x, .y1 = g_row_menu_pos.y,
        };
        const char *row_menu_id = "##aim_row_context";
        if( g_row_menu_requested ) {
            g_row_menu_requested = false;
            if( !g_row_menu_row_key.empty() ) {
                ImGui::OpenPopup( row_menu_id );
            }
        }
        if( !g_row_menu_row_key.empty() ) {
            const int row_idx = find_row_index( snap, g_row_menu_row_key );
            const bool has_row = row_idx >= 0;
            const aim_row_resolution resolution = has_row ?
                                                  resolve_aim_row( you, snap.rows[static_cast<std::size_t>( row_idx )] ) :
                                                  aim_row_resolution{};
            std::vector<aim_row_action_item> menu_items;
            if( has_row && resolution.status == aim_row_resolve_status::ok ) {
                menu_items = aim_row_action_items( aim_row_action_offers(
                { .you = you, .row = snap.rows[static_cast<std::size_t>( row_idx )],
                  .it = *resolution.live, .busy = busy } ) );
            } else {
                const std::string refusal = has_row ? resolve_refusal( resolution ) :
                                            _( "（物品已变化，请重新选择）" );
                menu_items = aim_blocked_row_action_items( refusal );
            }
            const char *cancel_label = _( "取消" );
            const ImGuiStyle &style = ImGui::GetStyle();
            float text_width = ImGui::CalcTextSize( cancel_label ).x;
            for( const aim_row_action_item &item : menu_items ) {
                text_width = std::max( text_width,
                                       ImGui::CalcTextSize( item.label.c_str() ).x );
            }
            // Conservative size estimate used only for clamping: the popup
            // auto-sizes smaller, so the menu stays fully inside the display.
            const ImVec2 estimate(
                text_width + style.FramePadding.x * 2.0f + style.WindowPadding.x * 2.0f +
                32.0f,
                ( static_cast<float>( menu_items.size() ) + 1.0f ) *
                ( ImGui::GetTextLineHeightWithSpacing() + 4.0f ) +
                style.WindowPadding.y * 2.0f + 24.0f );
            const ImVec2 display = ImGui::GetIO().DisplaySize;
            ImVec2 menu_pos( g_row_menu_pos.x, g_row_menu_pos.y );
            // Flip to the left/above the pointer when the menu would spill off
            // that edge, then clamp to the display for the remaining corners.
            if( menu_pos.x + estimate.x > display.x ) {
                menu_pos.x = g_row_menu_pos.x - estimate.x;
            }
            if( menu_pos.y + estimate.y > display.y ) {
                menu_pos.y = g_row_menu_pos.y - estimate.y;
            }
            menu_pos.x = std::clamp( menu_pos.x, 0.0f,
                                     std::max( 0.0f, display.x - estimate.x ) );
            menu_pos.y = std::clamp( menu_pos.y, 0.0f,
                                     std::max( 0.0f, display.y - estimate.y ) );
            ImGui::SetNextWindowPos( menu_pos, ImGuiCond_Always );
            if( ImGui::BeginPopup( row_menu_id ) ) {
                g_row_menu_state.valid = true;
                g_row_menu_state.open = true;
                g_row_menu_state.row_key = g_row_menu_row_key;
                const ImVec2 win_pos = ImGui::GetWindowPos();
                const ImVec2 win_size = ImGui::GetWindowSize();
                g_row_menu_state.window = {
                    .x0 = win_pos.x, .y0 = win_pos.y,
                    .x1 = win_pos.x + win_size.x, .y1 = win_pos.y + win_size.y,
                };
                const bool escape_pressed = ImGui::IsKeyPressed( ImGuiKey_Escape, false );
                for( const aim_row_action_item &item : menu_items ) {
                    ImGui::BeginDisabled( !item.enabled );
                    const bool chosen = ImGui::MenuItem( item.label.c_str() );
                    if( !item.enabled &&
                        ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) ) {
                        ImGui::SetTooltip( "%s", item.reason.c_str() );
                    }
                    ImGui::EndDisabled();
                    const ImVec2 item_min = ImGui::GetItemRectMin();
                    const ImVec2 item_max = ImGui::GetItemRectMax();
                    g_row_menu_state.items.push_back( aim_row_action_state{
                        .action_id = item.action_id,
                        .label = item.label,
                        .enabled = item.enabled,
                        .reason = item.reason,
                        .rect = { .x0 = item_min.x, .y0 = item_min.y,
                                  .x1 = item_max.x, .y1 = item_max.y },
                    } );
                    if( chosen && !escape_pressed && item.enabled && has_row &&
                        resolution.status == aim_row_resolve_status::ok ) {
                        perform_strip_action( snap.rows[static_cast<std::size_t>( row_idx )],
                                              *resolution.live, item.action, "context_menu" );
                        ImGui::CloseCurrentPopup();
                    }
                }
                ImGui::Separator();
                const bool cancel_chosen = ImGui::MenuItem( cancel_label );
                const ImVec2 cancel_min = ImGui::GetItemRectMin();
                const ImVec2 cancel_max = ImGui::GetItemRectMax();
                g_row_menu_state.cancel_visible = true;
                g_row_menu_state.cancel_rect = {
                    .x0 = cancel_min.x, .y0 = cancel_min.y,
                    .x1 = cancel_max.x, .y1 = cancel_max.y,
                };
                if( cancel_chosen || escape_pressed ) {
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
            }
            g_row_menu_open = ImGui::IsPopupOpen( row_menu_id );
            if( !g_row_menu_open ) {
                g_row_menu_row_key.clear();
            }
        } else {
            g_row_menu_open = false;
        }
    }

    // F1 key table. The modal renders the same catalog the dispatch reads, so a
    // key listed here cannot be a key the panel stopped handling. Escape and F1
    // both close it; neither touches the selection, the checks or the scroll.
    // The title's visible part is translated; the "##aim" id stays untranslated.
    const std::string help_title = std::string( _( "键位表" ) ) + "##aim";
    const aim_key_entry help_key = aim_key_by_id( aim_key_id::help_keys );
    const aim_key_entry dismiss_key = aim_key_by_id( aim_key_id::dismiss );
    const aim_keybar_context help_context{
        .popup_open = g_help_shown || g_drop_confirm_shown || g_container_picker_visible ||
                      g_notice_history_shown || g_row_menu_open,
        .help_open = g_help_shown,
    };
    bool help_opened_now = false;
    if( aim_key_handles( aim_key_id::help_keys, help_context ) && !g_help_shown &&
        help_key.imgui_key != 0 &&
        ImGui::IsKeyPressed( static_cast<ImGuiKey>( help_key.imgui_key ), false ) ) {
        g_help_requested = true;
        note_handled_key( aim_key_id::help_keys );
    }
    if( g_help_requested ) {
        ImGui::OpenPopup( help_title.c_str() );
        g_help_requested = false;
        help_opened_now = true;
    }
    // The table used to be sized and centred only on the frame it appeared, so
    // resizing 1920x1080 -> 1366x768 while it was open kept its old centre and
    // cut the bottom rows. Size and anchor are now re-derived from the draw space
    // every frame: the request grows with the font (125% stays readable) and the
    // display clamps it, so the table never extends past the screen.
    const ImVec2 help_display = ImGui::GetIO().DisplaySize;
    const ui2::layout::panel_placement key_table_placement = ui2::layout::centered_panel_placement( {
        .display = help_display,
        .size = ui2::layout::key_table_size( help_display, ImGui::GetStyle().FontScaleMain ),
        .top = ui2::shell::workspace_top(),
    } );
    ImGui::SetNextWindowPos( key_table_placement.pos, ImGuiCond_Always );
    ImGui::SetNextWindowSize( key_table_placement.size, ImGuiCond_Always );
    if( ImGui::BeginPopupModal( help_title.c_str(), nullptr,
                                ImGuiWindowFlags_NoSavedSettings ) ) {
        const ImVec2 table_pos = ImGui::GetWindowPos();
        const ImVec2 table_size = ImGui::GetWindowSize();
        ImGui::TextDisabled( "%s", _( "键位表 · Esc 关闭，不离开面板" ) );
        const std::pair<aim_key_group, const char *> groups[] = {
            { aim_key_group::nav, _( "导航" ) },
            { aim_key_group::row_action, _( "行动作" ) },
            { aim_key_group::batch, _( "批量" ) },
            { aim_key_group::search_panel, _( "搜索与面板" ) },
        };
        bool body_scroll_y = false;
        float widest_row = 0.0f;
        // The body stops above the footer the table really draws: one hint line
        // and three button rows (settings, notification history, all bindings).
        // Reserving less than that pushes the last row past the popup's bottom
        // edge, where ImGui clips it.
        if( ImGui::BeginChild( "keytable_body",
                               ImVec2( 0.0f, -layout::key_table_footer_height( 3, 1 ) ),
                               false ) ) {
            const float row_width = ImGui::GetContentRegionAvail().x;
            for( const auto &[group, title] : groups ) {
                ImGui::Spacing();
                ImGui::SeparatorText( title );
                for( const aim_key_entry &entry : aim_key_catalog() ) {
                    if( entry.id == aim_key_id::all_bindings ||
                        entry.id == aim_key_id::notice_history || entry.group != group ) {
                        continue;
                    }
                    ImGui::Text( "%s —— %s", entry.label.c_str(), entry.action.c_str() );
                    // A child has no horizontal scrollbar, so a row wider than
                    // this is cut at the right edge and its action text is
                    // unreadable. Recording the widest row turns "the table is
                    // wide enough" into an assertion instead of a screenshot.
                    widest_row = std::max( widest_row, ImGui::GetItemRectSize().x );
                }
                if( group == aim_key_group::row_action ) {
                    ImGui::TextDisabled( "%s", _( "行动作字母作用于当前焦点行。" ) );
                    widest_row = std::max( widest_row, ImGui::GetItemRectSize().x );
                }
            }
            body_scroll_y = ImGui::GetScrollMaxY() > 0.0f;
            const ImVec2 body_pos = ImGui::GetWindowPos();
            const ImVec2 body_size = ImGui::GetWindowSize();
            g_key_table_geometry = {
                .valid = true,
                .window = { .x0 = table_pos.x, .y0 = table_pos.y,
                            .x1 = table_pos.x + table_size.x,
                            .y1 = table_pos.y + table_size.y },
                .body = { .x0 = body_pos.x, .y0 = body_pos.y,
                          .x1 = body_pos.x + body_size.x,
                          .y1 = body_pos.y + body_size.y },
                .widest_row = widest_row,
                .row_width = row_width,
                .body_scroll_y = body_scroll_y,
            };
        }
        ImGui::EndChild();
        ImGui::Separator();
        ImGui::TextDisabled( "%s", _( "关闭后选中行、勾选与滚动位置保持不变。" ) );
        // The table's last entry opens the one settings overlay the F10 shell
        // also opens; the button text and the hint are the only copy.
        const std::string settings_button = std::string( _( "设置" ) ) + "##aimhelp_settings";
        if( ImGui::Button( settings_button.c_str(), ImVec2( 120.0f, 0.0f ) ) ) {
            open_settings_from_key_table();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        ImGui::TextDisabled( "%s", _( "与 F10 壳层的设置是同一份。" ) );
        // The table's second-to-last row: not a key, a button that opens the
        // per-session notification history overlay without leaving the panel.
        const aim_key_entry notice_entry = aim_key_table_notice_history();
        const std::string notice_button =
            std::string( notice_entry.action ) + "##aimhelp_notice_history";
        if( ImGui::Button( notice_button.c_str(), ImVec2( 120.0f, 0.0f ) ) ) {
            activate_key_table_notice_history();
            ImGui::CloseCurrentPopup();
        }
        // Record the button rect itself (not the hint): a click test targets
        // this control, while the order check compares it with the footer row.
        {
            const ImVec2 notice_min = ImGui::GetItemRectMin();
            const ImVec2 notice_max = ImGui::GetItemRectMax();
            g_key_table_geometry.notice_history = { .x0 = notice_min.x, .y0 = notice_min.y,
                                                    .x1 = notice_max.x, .y1 = notice_max.y };
        }
        ImGui::SameLine();
        ImGui::TextDisabled( "%s", notice_entry.hint.c_str() );
        // The table's last row: not a key, a button that opens the legacy global
        // keybindings screen. Tab reaches it; Enter/Space or a click activates
        // it like any other ImGui button.
        const aim_key_entry all_entry = aim_key_table_all_bindings();
        ImGui::Separator();
        const std::string all_button =
            std::string( all_entry.action ) + "##aimhelp_all_bindings";
        if( ImGui::Button( all_button.c_str(), ImVec2( 120.0f, 0.0f ) ) ) {
            activate_key_table_all_bindings();
        }
        ImGui::SameLine();
        ImGui::TextDisabled( "%s", all_entry.hint.c_str() );
        // The last row's rectangle, recorded so a regression can assert it is
        // inside the popup instead of clipped below the bottom edge.
        {
            const ImVec2 footer_min = ImGui::GetItemRectMin();
            const ImVec2 footer_max = ImGui::GetItemRectMax();
            g_key_table_geometry.footer = { .x0 = footer_min.x, .y0 = footer_min.y,
                                            .x1 = footer_max.x, .y1 = footer_max.y };
        }
        bool close_help = false;
        if( !help_opened_now && dismiss_key.imgui_key != 0 &&
            aim_key_handles( aim_key_id::dismiss, { .help_open = true } ) &&
            ImGui::IsKeyPressed( static_cast<ImGuiKey>( dismiss_key.imgui_key ), false ) ) {
            close_help = true;
            note_handled_key( aim_key_id::dismiss );
        }
        if( !help_opened_now && help_key.imgui_key != 0 &&
            ImGui::IsKeyPressed( static_cast<ImGuiKey>( help_key.imgui_key ), false ) ) {
            close_help = true;
            note_handled_key( aim_key_id::help_keys );
        }
        if( close_help ) {
            ImGui::CloseCurrentPopup();
        }
        if( g_help_close_requested ) {
            // The all-bindings row was activated this frame: close the table now
            // and let the deferred legacy screen run outside the frame.
            ImGui::CloseCurrentPopup();
        }
        g_help_close_requested = false;
        ImGui::EndPopup();
    }
    g_help_shown = ImGui::IsPopupOpen( help_title.c_str() );
    if( !g_help_shown ) {
        // Rectangles describe the popup the player can see; a closed table must
        // not keep claiming last frame's window.
        g_key_table_geometry = {};
    }

    // Notification history overlay. Same panel, no panel switch: it renders the
    // raw notifications captured for this panel session, newest first. The modal
    // keeps the letter/row hotkeys behind it silent; Escape closes only this
    // layer and leaves selection, checks and scroll untouched.
    g_notice_history_note_shown.clear();
    g_notice_history_empty_shown.clear();
    const std::string history_title = std::string( _( "通知历史" ) ) + "##aim";
    bool history_opened_now = false;
    if( g_notice_history_requested && !g_help_shown ) {
        ImGui::OpenPopup( history_title.c_str() );
        g_notice_history_requested = false;
        history_opened_now = true;
    }
    const layout::panel_placement history_placement = layout::centered_panel_placement( {
        .display = help_display,
        .size = ImVec2( 640.0f * std::max( 1.0f, ImGui::GetStyle().FontScaleMain ),
                        520.0f * std::max( 1.0f, ImGui::GetStyle().FontScaleMain ) ),
        .top = ui2::shell::workspace_top(),
    } );
    ImGui::SetNextWindowPos( history_placement.pos, ImGuiCond_Always );
    ImGui::SetNextWindowSize( history_placement.size, ImGuiCond_Always );
    if( ImGui::BeginPopupModal( history_title.c_str(), nullptr,
                                ImGuiWindowFlags_NoSavedSettings ) ) {
        const ImVec2 history_pos = ImGui::GetWindowPos();
        const ImVec2 history_size = ImGui::GetWindowSize();
        g_notice_history_window = {
            .x0 = history_pos.x, .y0 = history_pos.y,
            .x1 = history_pos.x + history_size.x,
            .y1 = history_pos.y + history_size.y,
        };
        ImGui::TextDisabled( "%s", _( "通知历史 · Esc 关闭，不离开面板" ) );
        if( g_notice_history.truncated ) {
            g_notice_history_note_shown = _( "仅保留最近 50 条" );
            ImGui::TextDisabled( "%s", g_notice_history_note_shown.c_str() );
        }
        ImGui::Separator();
        if( ImGui::BeginChild( "notice_history_body", ImVec2( 0.0f, 0.0f ), false ) ) {
            if( g_notice_history.entries.empty() ) {
                g_notice_history_empty_shown = _( "暂无通知" );
                ImGui::TextDisabled( "%s", g_notice_history_empty_shown.c_str() );
            } else {
                bool first = true;
                for( auto it = g_notice_history.entries.rbegin();
                     it != g_notice_history.entries.rend(); ++it ) {
                    if( !first ) {
                        ImGui::Separator();
                    }
                    first = false;
                    // Full original text: no ellipsis, long lines wrap inside
                    // the scrolling body instead of being truncated.
                    ImGui::TextWrapped( "%s", it->c_str() );
                }
            }
        }
        ImGui::EndChild();
        if( !history_opened_now && dismiss_key.imgui_key != 0 &&
            ImGui::IsKeyPressed( static_cast<ImGuiKey>( dismiss_key.imgui_key ), false ) ) {
            ImGui::CloseCurrentPopup();
            note_handled_key( aim_key_id::dismiss );
        }
        ImGui::EndPopup();
    }
    g_notice_history_shown = ImGui::IsPopupOpen( history_title.c_str() );
    if( !g_notice_history_shown ) {
        g_notice_history_note_shown.clear();
        g_notice_history_empty_shown.clear();
        g_notice_history_window = {};
    }

    ImGui::Separator();
    // The persistent key bar: the keys that really work in the current context.
    // It wraps instead of truncating, so every advertised key stays visible at
    // 1280 px. The row-list focus flags below are the dispatch's own, not a
    // second opinion.
    const bool has_focused_row = focused_row_index >= 0;
    const bool row_key_allowed =
        aim_row_key_fallback_allowed( strip_button_focused, row_nav_focused,
                                      ImGui::IsAnyItemFocused() );
    const aim_keybar_context key_context =
        aim_keybar_context_now( snap, has_focused_row, row_key_allowed,
                                row_nav_focused );
    // The setting gates drawing only. The same context still drives the Ctrl
    // shortcuts and row hotkeys below, so hiding the bar never disables a key.
    g_keybar_shown.clear();
    g_keybar_geometry = {};
    if( keybar_visible ) {
        const std::string keybar = aim_keybar_text( key_context );
        g_keybar_shown = keybar;
        ImGui::TextWrapped( "%s", keybar.c_str() );
        {
            const ImVec2 text_min = ImGui::GetItemRectMin();
            const ImVec2 text_max = ImGui::GetItemRectMax();
            const ImVec2 panel_min = ImGui::GetWindowPos();
            const ImVec2 panel_size = ImGui::GetWindowSize();
            const ImVec2 clip_min = ImGui::GetWindowDrawList()->GetClipRectMin();
            const ImVec2 clip_max = ImGui::GetWindowDrawList()->GetClipRectMax();
            g_keybar_geometry = {
                .valid = true,
                .panel = { .x0 = panel_min.x, .y0 = panel_min.y,
                           .x1 = panel_min.x + panel_size.x, .y1 = panel_min.y + panel_size.y },
                .clip = { .x0 = clip_min.x, .y0 = clip_min.y,
                          .x1 = clip_max.x, .y1 = clip_max.y },
                .text = { .x0 = text_min.x, .y0 = text_min.y,
                          .x1 = text_max.x, .y1 = text_max.y },
            };
        }
    }
    // One clipped line inside the fixed footer band: truncate it to the panel
    // width at a code-point boundary so a long notice and its omitted-count
    // suffix stay inside the 900 px clip instead of vanishing at the edge. The
    // count suffix is information, so only the notice in front of it is cut.
    const std::string status = ellipsize_to_width(
        g_status, ImGui::GetContentRegionAvail().x, omitted_count_suffix( g_status ) );
    g_status_shown = status;
    ImGui::TextDisabled( "%s", status.c_str() );
    {
        const ImVec2 text_min = ImGui::GetItemRectMin();
        const ImVec2 text_max = ImGui::GetItemRectMax();
        const ImVec2 panel_min = ImGui::GetWindowPos();
        const ImVec2 panel_size = ImGui::GetWindowSize();
        const ImVec2 clip_min = ImGui::GetWindowDrawList()->GetClipRectMin();
        const ImVec2 clip_max = ImGui::GetWindowDrawList()->GetClipRectMax();
        g_status_geometry = {
            .valid = true,
            .panel = { .x0 = panel_min.x, .y0 = panel_min.y,
                       .x1 = panel_min.x + panel_size.x, .y1 = panel_min.y + panel_size.y },
            .clip = { .x0 = clip_min.x, .y0 = clip_min.y,
                      .x1 = clip_max.x, .y1 = clip_max.y },
            .text = { .x0 = text_min.x, .y0 = text_min.y,
                      .x1 = text_max.x, .y1 = text_max.y },
        };
    }
    {
        const auto &footer = g_status_geometry;
        const auto overflow = footer.text.x0 < footer.clip.x0 ||
                              footer.text.x1 > footer.clip.x1 ||
                              footer.text.y0 < footer.clip.y0 ||
                              footer.text.y1 > footer.clip.y1;
        if( overflow && !g_status_overflow ) {
            DebugLog( DL::Warn, DC::Main )
                    << "AIM footer status is outside the content clip: text=("
                    << footer.text.x0 << "," << footer.text.y0 << ")-("
                    << footer.text.x1 << "," << footer.text.y1 << ") clip=("
                    << footer.clip.x0 << "," << footer.clip.y0 << ")-("
                    << footer.clip.x1 << "," << footer.clip.y1 << ")";
        }
        g_status_overflow = overflow;
    }
    ImGui::SameLine();
    // The main list is carried items only; ground stacks live in this panel's
    // own ground pane ("Ground items"), not in a legacy screen. Ground pickup
    // (`g`) is the UI2 pickup panel as well: pickup::pick_up() hands every
    // non-auto pickup to pickup::try_open_imgui_panel(). The note is a msgid so
    // translators see it; the separator stays outside so it is not translated.
    const auto carried_note =
        _( "Data: backpack + worn + wielded (ground items: \"Ground items\" pane, or press g)" );
    ImGui::TextDisabled( "｜%s", carried_note );

    // Ctrl shortcuts ask the same predicate the bar used. The chord keys come
    // from the catalog so a rebind moves the bar and the dispatch together.
    const aim_key_entry select_all_key = aim_key_by_id( aim_key_id::batch_select_all );
    const aim_key_entry move_key = aim_key_by_id( aim_key_id::batch_move );
    if( aim_key_handles( aim_key_id::batch_select_all, key_context ) &&
        select_all_key.imgui_key != 0 &&
        ImGui::IsKeyChordPressed( ImGuiMod_Ctrl |
                                  static_cast<ImGuiKey>( select_all_key.imgui_key ) ) ) {
        select_all_visible();
        set_status_notice( "已全选当前筛选中的背包行" );
        note_handled_key( aim_key_id::batch_select_all );
    }
    if( aim_key_handles( aim_key_id::batch_move, key_context ) &&
        move_key.imgui_key != 0 &&
        ImGui::IsKeyChordPressed( ImGuiMod_Ctrl |
                                  static_cast<ImGuiKey>( move_key.imgui_key ) ) ) {
        commit_current();
        note_handled_key( aim_key_id::batch_move );
    }

    // Direct row hotkeys. Letters act on the row under the focus ring
    // (focused_row_index), never on g_selected: Tab cannot make a letter hit
    // another row, and a row hidden by the filter has no focused row this frame
    // so its letter is ignored instead of being transferred. Each entry asks
    // aim_key_handles() first, so a key the bar hides is also not dispatched.
    bool letter_fired = false;
    for( const aim_key_entry &entry : aim_key_catalog() ) {
        if( entry.group != aim_key_group::row_action ||
            entry.hotkey == row_hotkey::none ||
            entry.hotkey == row_hotkey::use || entry.imgui_key == 0 ) {
            continue;
        }
        if( !aim_key_handles( entry.id, key_context ) ) {
            continue;
        }
        if( ImGui::IsKeyPressed( static_cast<ImGuiKey>( entry.imgui_key ), false ) ) {
            apply_row_hotkey_at( snap, focused_row_index, entry.hotkey );
            note_handled_key( entry.id );
            letter_fired = true;
            break;
        }
    }
    // Enter keeps its selected-row fallback only when the ring is not on a
    // row; with a focused row the row activation already owns the key.
    const aim_key_entry use_key = aim_key_by_id( aim_key_id::row_use );
    if( !letter_fired && !row_nav_use_fired && use_key.imgui_key != 0 &&
        aim_key_handles( aim_key_id::row_use, key_context ) &&
        ( ImGui::IsKeyPressed( static_cast<ImGuiKey>( use_key.imgui_key ) ) ||
          ImGui::IsKeyPressed( ImGuiKey_KeypadEnter ) ) ) {
        if( has_focused_row ) {
            apply_row_hotkey_at( snap, focused_row_index, row_hotkey::use );
        } else {
            apply_row_hotkey( row_hotkey::use );
        }
        note_handled_key( aim_key_id::row_use );
    }

    ImGui::End();

    if( !g_ground_open ) {
        return;
    }

    // The ground pane sits to the right of the 900 px panel. A fixed 965 px x
    // puts it at 1395 px on a 1366 wide screen, so the anchor follows the draw
    // space: 965 keeps the 1920x1080 position, a narrower screen pulls it back
    // until its right edge is the same 12 px in from the screen edge.
    const float ground_x = std::min( 965.0f, display.x - 430.0f - layout::panel_margin );
    const ui2::layout::panel_placement ground_placement = ui2::layout::place_panel( {
        .display = display,
        .preferred_pos = ImVec2( ground_x, 60.0f ),
        .preferred_size = ImVec2( 430.0f, 560.0f ),
        .top = workspace_top,
    } );
    ImGui::SetNextWindowPos( ground_placement.pos, ImGuiCond_Always );
    ImGui::SetNextWindowSize( ground_placement.size, ImGuiCond_Always );
    bool ground_open = true;
    if( ImGui::Begin( "地面物品##aim_ground", &ground_open,
                      ImGuiWindowFlags_NoSavedSettings ) ) {
        const auto &ground_targets = aim_move_targets();
        const tripoint_bub_ms ground = current_ground_tile();
        const tripoint_abs_ms ground_abs = bub_to_abs( ground );
        ImGui::Text( "脚下与相邻地面格（%d,%d,%d）", ground_abs.x(), ground_abs.y(), ground_abs.z() );
        ImGui::TextDisabled( "先选地面格，再拖动或双击物品。" );
        ImGui::TextDisabled( "默认整堆；Ctrl 拖 1 件；Shift 拖一半。" );

        static const int ground_grid[3][3] = { { 8, 1, 2 }, { 7, 0, 3 }, { 6, 5, 4 } };
        for( int gy = 0; gy < 3; ++gy ) {
            for( int gx = 0; gx < 3; ++gx ) {
                const int ti = ground_grid[gy][gx];
                if( gx > 0 ) {
                    ImGui::SameLine();
                }
                if( g_ground_target == ti ) {
                    ImGui::PushStyleColor( ImGuiCol_Button, ImVec4( 0.24f, 0.52f, 0.86f, 1.0f ) );
                }
                char tile_label[64];
                std::snprintf( tile_label, sizeof( tile_label ), "%s##gt%d",
                               ground_targets[ti].label, ti );
                if( ImGui::Button( tile_label, ImVec2( 72.0f, 26.0f ) ) ) {
                    g_ground_target = ti;
                    g_selected_ground = -1;
                }
                if( g_ground_target == ti ) {
                    ImGui::PopStyleColor();
                }
            }
        }
        ImGui::Separator();

        map &here = get_map();
        map_stack stack = here.i_at( ground );
        if( ImGui::BeginChild( "aim_ground_list", ImVec2( 0.0f, 220.0f ), true ) ) {
            if( stack.empty() ) {
                ImGui::TextDisabled( "这一格没有物品。" );
            }
            int idx = 0;
            for( item *it : stack ) {
                if( it == nullptr ) {
                    ++idx;
                    continue;
                }
                const int amount = ground_pickup_amount( *it );
                char row_label[160];
                std::snprintf( row_label, sizeof( row_label ), "%s ×%d##ground%d",
                               plain_name( *it ).c_str(), it->count(), idx );
                if( ImGui::Selectable( row_label, g_selected_ground == idx,
                                       ImGuiSelectableFlags_AllowDoubleClick ) ) {
                    g_selected_ground = idx;
                    if( ImGui::IsMouseDoubleClicked( ImGuiMouseButton_Left ) ) {
                        aim_ground_request request{ idx, it->typeId(), amount };
                        queue_pickup( request );
                    }
                }
                if( ImGui::BeginDragDropSource() ) {
                    char payload[160];
                    std::snprintf( payload, sizeof( payload ), "%d|%s|%d", idx,
                                   it->typeId().str().c_str(), amount );
                    ImGui::SetDragDropPayload( "GROUND_ITEM", payload, std::strlen( payload ) + 1 );
                    ImGui::Text( "拾取：%s（%d 件）", plain_name( *it ).c_str(), amount );
                    ImGui::EndDragDropSource();
                }

                char ctx_id[64];
                std::snprintf( ctx_id, sizeof( ctx_id ), "aim_ground_context##%d", idx );
                if( ImGui::IsItemClicked( ImGuiMouseButton_Right ) ) {
                    ImGui::OpenPopup( ctx_id );
                }
                if( ImGui::BeginPopup( ctx_id ) ) {
                    ImGui::BeginDisabled( g_pickup_pending );
                    if( ImGui::MenuItem( "拾取到背包" ) ) {
                        aim_ground_request request{ idx, it->typeId(), amount };
                        queue_pickup( request );
                    }
                    ImGui::EndDisabled();
                    ImGui::EndPopup();
                }
                ImGui::SameLine( 260.0f );
                ImGui::TextDisabled( "拖到左侧背包" );
                ++idx;
            }
        }
        ImGui::EndChild();

        ImGui::Separator();
        ImGui::BeginDisabled( g_pickup_pending || g_selected_ground < 0 );
        if( ImGui::Button( g_pickup_pending ? "拾取已提交" : "拾取选中：地面 → 背包",
                           ImVec2( -1.0f, 0.0f ) ) ) {
            int idx = 0;
            for( item *it : stack ) {
                if( idx == g_selected_ground && it != nullptr ) {
                    const int amount = ground_pickup_amount( *it );
                    aim_ground_request request{ idx, it->typeId(), amount };
                    queue_pickup( request );
                    break;
                }
                ++idx;
            }
        }
        ImGui::EndDisabled();

        if( ImGui::Button( "把背包物品拖到这里丢下（或点击丢下选中）",
                           ImVec2( -1.0f, 30.0f ) ) ) {
            const bool has_row = g_selected >= 0 &&
                                 g_selected < static_cast<int>( snap.rows.size() );
            if( has_row ) {
                const aim_row &dropped = snap.rows[static_cast<std::size_t>( g_selected )];
                if( dropped.source != aim_row_source::backpack ) {
                    set_status_notice( "穿戴/持握中的物品不能直接移动；先用行内脱下/收起。" );
                } else {
                    const int amount = std::max( 1, std::min( g_move_amount, dropped.count ) );
                    queue_move( dropped, amount, ground_targets[g_ground_target] );
                }
            } else {
                set_status_notice( "先在左侧选中一件背包物品" );
            }
        }
        if( ImGui::BeginDragDropTarget() ) {
            if( const ImGuiPayload *payload = ImGui::AcceptDragDropPayload( "AIM_ROW" ) ) {
                const std::string key( static_cast<const char *>( payload->Data ),
                                       static_cast<std::size_t>( payload->DataSize ) - 1 );
                const int idx = find_row_index( snap, key );
                if( idx >= 0 ) {
                    const aim_row &dropped = snap.rows[static_cast<std::size_t>( idx )];
                    if( dropped.source != aim_row_source::backpack ) {
                        set_status_notice( "穿戴/持握中的物品不能直接移动。" );
                    } else {
                        const int amount = g_selected == idx ?
                                           std::max( 1, std::min( g_move_amount, dropped.count ) ) : 1;
                        queue_move( dropped, amount, ground_targets[g_ground_target] );
                    }
                } else {
                    set_status_notice( "拖放来源已失效，请重新选择" );
                }
            }
            ImGui::EndDragDropTarget();
        }
        ImGui::TextDisabled( "容量、重量与耗时由 ACT_PICKUP / ACT_MOVE_ITEMS 判定；提交后自动推进。" );
        if( g_pickup_pending || g_move_pending ) {
            ImGui::TextDisabled( "活动进行中，完成后面板自动恢复。" );
        }
    }
    ImGui::End();
    if( !ground_open ) {
        g_ground_open = false;
    }
}

} // namespace aim
} // namespace ui2

#endif // TILES
