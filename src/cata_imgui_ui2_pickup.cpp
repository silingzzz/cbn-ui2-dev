#if defined( TILES )

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>
#include <imgui.h>

#include "cata_imgui_ui2_pickup.h"

#include "avatar.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_layout.h"
#include "cata_imgui_ui2_list.h"
#include "cata_imgui_ui2_shell.h"
#include "cata_imgui_ui2_style.h"
#include "cata_utility.h"
#include "catacharset.h"
#include "color.h"
#include "cursesport.h"
#include "game.h"
#include "input.h"
#include "item.h"
#include "item_search.h"
#include "map/map.h"
#include "messages.h"
#include "options.h"
#include "output.h"
#include "pickup.h"
#include "popup.h"
#include "rot.h"
#include "sdltiles.h"
#include "string_formatter.h"
#include "string_input_popup.h"
#include "translations.h"
#include "units_utility.h"

namespace ui2
{
namespace pickup_panel
{

namespace
{

std::optional<panel_state> g_state;
bool g_open = false;
// Enter also produces a text event on some platforms; swallow that duplicate so
// one press confirms once, exactly like the legacy input loop.
bool g_swallow_enter_text = false;
// The F1 key table is an ImGui modal owned by this panel. The event layer only
// records the open/close request; draw() raises or dismisses the popup, and
// g_help_shown mirrors the popup so the dispatch gate sees the same state the
// player sees.
bool g_help_requested = false;
bool g_help_close_requested = false;
bool g_help_shown = false;
std::string g_keybar_shown;
// The row-action list the inline action bar read in the last drawn frame, plus
// the query that produced it. Kept for the same-source regression against the
// future right-click menu entry point.
std::vector<row_action_item> g_inline_row_actions;
row_action_query g_inline_row_action_query;

// Row right-click context menu. One popup id serves every row: a right click
// selects the row, remembers the pointer and opens the menu after the row
// child, so its geometry is not clipped by the list. The items come from the
// same row_action_items() catalog the inline bar draws.
bool g_context_menu_requested = false;
bool g_context_menu_close_requested = false;
bool g_context_menu_open = false;
// A real SDL key was already dispatched by handle_key() since the last frame,
// so draw() must not replay the same press through ImGui::IsKeyPressed().
bool g_context_menu_sdl_key_seen = false;
ImVec2 g_context_menu_pos( 0.0f, 0.0f );
int g_context_menu_cursor = -1;
pickup_context_menu_state g_context_menu_state;
std::vector<pickup_row_rect> g_row_rects;

auto context_menu_active() -> bool
{
    return g_context_menu_open || g_context_menu_requested ||
           g_context_menu_close_requested;
}

void clear_context_menu()
{
    g_context_menu_requested = false;
    g_context_menu_close_requested = false;
    g_context_menu_open = false;
    g_context_menu_sdl_key_seen = false;
    g_context_menu_pos = ImVec2( 0.0f, 0.0f );
    g_context_menu_cursor = -1;
    g_context_menu_state = {};
    g_row_rects.clear();
}

enum class request_kind : int {
    none = 0,
    confirm,
    cancel,
    filter,
    two_char,
    direct_wear,
    direct_wield,
};

struct pending_request {
    request_kind kind = request_kind::none;
    std::vector<pickup::pickup_pick_value> plan;
    std::vector<item *> direct_items;
    std::optional<tripoint_bub_ms> starting_pos;
};

pending_request g_request;

auto request_active() -> bool
{
    return g_request.kind != request_kind::none;
}

auto make_context() -> input_context
{
    input_context ctxt( "PICKUP" );
    pickup::register_actions( ctxt );
    return ctxt;
}

/// The player's own binding for `action`, exactly like the legacy button labels
/// (`[%s] Mark`), so a rebind reaches the bar and the table too. `fallback`
/// covers an action this context cannot describe.
auto key_label( const input_context &ctxt, const std::string &action,
                const std::string &fallback ) -> std::string
{
    const auto desc = ctxt.get_desc( action, 1 );
    return desc.empty() ? fallback : desc;
}

auto handle_effect( effect result ) -> void;

/// Queue "Never mind." and leave the overlay in one step.
auto request_cancel() -> void
{
    g_request = pending_request{};
    g_request.kind = request_kind::cancel;
    ui2::shell::return_to_game();
}

auto request_confirm() -> void
{
    if( !g_state ) {
        return;
    }
    if( !g_state->model.any_picked() ) {
        request_cancel();
        return;
    }
    g_request = pending_request{};
    g_request.kind = request_kind::confirm;
    g_request.plan = g_state->model.commit_plan();
    g_request.starting_pos = g_state->starting_pos;
    ui2::shell::return_to_game();
}

auto request_direct( bool wear ) -> void
{
    if( !g_state ) {
        return;
    }
    const auto true_index = selected_true_index( *g_state );
    if( true_index < 0 ) {
        return;
    }
    g_request = pending_request{};
    g_request.kind = wear ? request_kind::direct_wear : request_kind::direct_wield;
    g_request.direct_items = pickup::direct_action_items(
                                 g_state->model, static_cast<size_t>( true_index ) );
}

auto handle_effect( effect result ) -> void
{
    if( !g_state ) {
        return;
    }
    switch( result ) {
        case effect::confirm:
            request_confirm();
            break;
        case effect::cancel:
            request_cancel();
            break;
        case effect::help:
            // F1 opens the panel's own table, or closes it when it is up. The
            // legacy keybindings menu is gone from this screen: the table lists
            // the keys this panel really dispatches.
            if( g_help_shown ) {
                g_help_close_requested = true;
            } else {
                g_help_requested = true;
            }
            break;
        case effect::filter:
            g_request = pending_request{};
            g_request.kind = request_kind::filter;
            break;
        case effect::two_char:
            g_request = pending_request{};
            g_request.kind = request_kind::two_char;
            break;
        case effect::direct_wear:
            request_direct( true );
            break;
        case effect::direct_wield:
            request_direct( false );
            break;
        case effect::changed:
        case effect::none:
            break;
    }
}

auto sdl_named_key( int sdl_key, bool shift, bool num_lock ) -> int
{
    switch( sdl_key ) {
        case SDLK_ESCAPE:
            return KEY_ESCAPE;
        case SDLK_RETURN:
        case SDLK_RETURN2:
        case SDLK_KP_ENTER:
            return '\n';
        case SDLK_TAB:
            return shift ? KEY_BTAB : '\t';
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
        case SDLK_BACKSPACE:
            return KEY_BACKSPACE;
        case SDLK_DELETE:
            return KEY_DC;
        default:
            break;
    }
    // Keypad digits only carry a game action when NumLock is off; with it on,
    // SDL also emits a text digit and the legacy loop takes that event.
    if( !num_lock && sdl_key >= SDLK_KP_1 && sdl_key <= SDLK_KP_0 ) {
        return sdl_key - SDLK_KP_1 + NUMPAD_1;
    }
    if( sdl_key >= SDLK_F1 && sdl_key <= SDLK_F15 ) {
        return KEY_F( sdl_key - SDLK_F1 + 1 );
    }
    return 0;
}

auto apply_display_index( panel_state &state, int display_index,
                          pickup::pickup_menu_model::toggle_mode mode ) -> effect
{
    const auto true_index = ui2::list::true_index( state.matches, display_index );
    if( true_index < 0 ) {
        return effect::none;
    }
    state.model.toggle_row( static_cast<size_t>( true_index ), mode );
    if( mode == pickup::pickup_menu_model::toggle_mode::flip ) {
        state.viewport.focus( display_index );
    }
    return effect::changed;
}

auto run_filter_popup() -> void
{
    if( !g_state ) {
        return;
    }
    auto new_filter = g_state->filter;
    string_input_popup filter_popup;
    filter_popup
    .title( _( "Set filter" ) )
    .width( 30 )
    .edit( new_filter );
    if( filter_popup.canceled() ) {
        return;
    }
    while( !apply_filter( *g_state, new_filter ) ) {
        popup( _( "Your filter returned no results" ) );
        string_input_popup retry_popup;
        retry_popup
        .title( _( "Set filter" ) )
        .width( 30 )
        .edit( new_filter );
        if( retry_popup.canceled() ) {
            return;
        }
    }
}

auto run_two_char_popup() -> void
{
    if( !g_state ) {
        return;
    }
    const auto ext = string_input_popup()
                            .title( _( "Enter 2 letters (case sensitive):" ) )
                            .width( 3 )
                            .max_length( 2 )
                            .query_string();
    if( ext.size() == 2 ) {
        handle_effect( apply_two_chars( *g_state, ext[0], ext[1] ) );
    }
}

/// Draw a translated format with `%N$s` placeholders, coloring each argument
/// independently. Keeps the legacy load line text byte-identical while restoring
/// the red over-capacity numbers.
auto draw_colored_format( const std::string &format,
                          const std::vector<std::pair<std::string, ImVec4>> &args ) -> void
{
    auto first_segment = true;
    const auto emit = [&]( const std::string &text, const ImVec4 &color ) {
        if( text.empty() ) {
            return;
        }
        if( !first_segment ) {
            ImGui::SameLine( 0.0f, 0.0f );
        }
        first_segment = false;
        ImGui::PushStyleColor( ImGuiCol_Text, color );
        ImGui::TextUnformatted( text.c_str() );
        ImGui::PopStyleColor();
    };

    std::string literal;
    size_t pos = 0;
    while( pos < format.size() ) {
        if( format[pos] == '%' && pos + 1 < format.size() &&
            std::isdigit( static_cast<unsigned char>( format[pos + 1] ) ) ) {
            size_t digit_end = pos + 1;
            auto index = 0;
            while( digit_end < format.size() &&
                   std::isdigit( static_cast<unsigned char>( format[digit_end] ) ) ) {
                index = index * 10 + ( format[digit_end] - '0' );
                digit_end++;
            }
            if( digit_end + 1 < format.size() && format[digit_end] == '$' &&
                format[digit_end + 1] == 's' ) {
                emit( literal, ui2::list::imgui_text_color() );
                literal.clear();
                if( index >= 1 && index <= static_cast<int>( args.size() ) ) {
                    emit( args[static_cast<size_t>( index - 1 )].first,
                          args[static_cast<size_t>( index - 1 )].second );
                }
                pos = digit_end + 2;
                continue;
            }
        }
        literal.push_back( format[pos] );
        pos++;
    }
    emit( literal, ui2::list::imgui_text_color() );
}

} // namespace

panel_state::panel_state( open_options options )
    : model( std::move( options.rows ),
             pickup::pickup_hotkeys( pickup::all_hotkey_chars() ), options.source ),
      starting_pos( std::move( options.starting_pos ) )
{
    viewport.maxitems = std::max( 1, options.rows_per_page );
    matches = ui2::list::all_indices( model.size() );
}

auto available() -> bool
{
    return cata_imgui::initialized();
}

auto open( open_options options ) -> bool
{
    // Pure state: the panel never raises or closes the overlay itself. The one
    // gate decision lives in pickup::try_open_imgui_panel(), so there is no
    // second read that could disagree with the caller.
    g_state.emplace( std::move( options ) );
    g_open = true;
    g_swallow_enter_text = false;
    clear_context_menu();
    // Filter the hotkey pool before the first frame too; otherwise a key that
    // arrives between open() and the first draw could see action-bound letters.
    input_context ctxt = make_context();
    g_state->model.set_hotkeys(
        ctxt.get_available_single_char_hotkeys( pickup::all_hotkey_chars() ) );
    return true;
}

auto is_open() -> bool
{
    return g_open;
}

void set_open( bool open )
{
    g_open = open;
    if( !open ) {
        g_state.reset();
        g_swallow_enter_text = false;
        g_help_requested = false;
        g_help_close_requested = false;
        g_help_shown = false;
        g_keybar_shown.clear();
        g_inline_row_actions.clear();
        g_inline_row_action_query = {};
        clear_context_menu();
    }
}

void close()
{
    set_open( false );
}

void on_overlay_hidden()
{
    // Discard every world iterator held by the panel; no handle survives while
    // the map can change. Reopening goes through open() and recaptures. Pending
    // filter/help/direct requests belong to the closed screen, so drop them too.
    g_request = pending_request{};
    set_open( false );
}

auto active_state() -> const panel_state *
{
    return g_state ? &*g_state : nullptr;
}

auto apply_terminal_height( panel_state &state, int terminal_height ) -> void
{
    const auto items_height = std::min( 25, terminal_height / 2 );
    const auto border_rows = 3;
    const auto max_rows = terminal_height - ( items_height + border_rows );
    const auto rows_per_page = clamp<int>( static_cast<int>( state.model.size() ), 9, max_rows );
    if( rows_per_page == state.viewport.maxitems ) {
        return;
    }
    state.viewport.maxitems = rows_per_page;
    state.viewport.clamp_to_selection();
}

void reset_session()
{
    g_open = false;
    g_state.reset();
    g_request = pending_request{};
    g_swallow_enter_text = false;
    g_help_requested = false;
    g_help_close_requested = false;
    g_help_shown = false;
    g_keybar_shown.clear();
    g_inline_row_actions.clear();
    g_inline_row_action_query = {};
    clear_context_menu();
}

auto selected_true_index( const panel_state &state ) -> int
{
    return ui2::list::true_index( state.matches, state.viewport.selected );
}

auto apply_action( panel_state &state, const std::string &action, char raw_char ) -> effect
{
    const keybar_context context = keybar_context_of( state );
    // The one gate: the key bar, the F1 table and this dispatch all read
    // key_handles(), so a key the bar hides is not dispatched either.
    if( !key_handles_action( action, raw_char, context ) ) {
        return effect::none;
    }
    if( action == "HELP_KEYBINDINGS" ) {
        return effect::help;
    }
    if( action == "QUIT" && context.help_open ) {
        // Esc belongs to the open F1 table: close only the table, stay here.
        return effect::help;
    }
    if( state.matches.empty() ) {
        return effect::none;
    }
    auto &model = state.model;
    auto &viewport = state.viewport;
    const auto match_count = static_cast<int>( state.matches.size() );
    const auto selected = viewport.selected;
    auto display_index = -1;

    if( action == "ANY_INPUT" && raw_char >= '0' && raw_char <= '9' ) {
        model.accumulate_digit( raw_char );
        return effect::changed;
    } else if( action == "SCROLL_UP" ) {
        state.scroll = std::max( 0, state.scroll - 1 );
        return effect::none;
    } else if( action == "SCROLL_DOWN" ) {
        state.scroll++;
        return effect::none;
    } else if( action == "MOUSE_MOVE" || action == "SELECT" ) {
        // Mouse is resolved against the per-frame row table in apply_mouse_row().
        return effect::none;
    } else if( action == "PREV_TAB" ) {
        viewport.prev_page( state.matches.size() );
        return effect::changed;
    } else if( action == "NEXT_TAB" ) {
        viewport.next_page( state.matches.size() );
        state.scroll = 0;
        return effect::changed;
    } else if( action == "UP" ) {
        viewport.move_up( state.matches.size() );
        state.scroll = 0;
        return effect::changed;
    } else if( action == "DOWN" ) {
        viewport.move_down( state.matches.size() );
        state.scroll = 0;
        return effect::changed;
    } else if( action == "CONFIRM" ) {
        return effect::confirm;
    } else if( action == "QUIT" ) {
        return effect::cancel;
    } else if( selected >= 0 && selected < match_count &&
               ( ( action == "RIGHT" &&
                   !model.row( static_cast<size_t>( state.matches[selected] ) ).pick ) ||
                 ( action == "LEFT" &&
                   model.row( static_cast<size_t>( state.matches[selected] ) ).pick ) ) ) {
        display_index = selected;
    } else if( action == "FILTER" ) {
        return effect::filter;
    } else if( selected >= 0 && selected < match_count &&
               ( action == "WEAR" || action == "WIELD" ) ) {
        return action == "WEAR" ? effect::direct_wear : effect::direct_wield;
    } else if( action == "ANY_INPUT" && raw_char == '`' ) {
        return effect::two_char;
    } else if( action == "ANY_INPUT" ) {
        display_index = raw_char > 0 && static_cast<unsigned char>( raw_char ) <= 127 ?
                        model.hotkeys().index_for_char( raw_char ) : -1;
        state.scroll = 0;
    } else if( action == "SELECT_ALL" ) {
        model.select_all( state.matches );
        return effect::changed;
    }

    if( display_index >= 0 && display_index < match_count ) {
        const auto mode = action == "RIGHT" ? pickup::pickup_menu_model::toggle_mode::mark :
                          ( action == "LEFT" ? pickup::pickup_menu_model::toggle_mode::unmark :
                            pickup::pickup_menu_model::toggle_mode::flip );
        return apply_display_index( state, display_index, mode );
    }
    return effect::none;
}

auto apply_letter( panel_state &state, char raw_char ) -> effect
{
    return apply_action( state, "ANY_INPUT", raw_char );
}

auto apply_mouse_row( panel_state &state, int visible_row, bool clicked ) -> effect
{
    if( !ui2::list::valid( state.matches, visible_row ) ) {
        return effect::none;
    }
    state.viewport.selected = visible_row;
    if( !clicked ) {
        return effect::changed;
    }
    // Legacy SELECT resets the item-description scroll; hover (MOUSE_MOVE) does not.
    state.scroll = 0;
    return apply_display_index( state, visible_row,
                                pickup::pickup_menu_model::toggle_mode::flip );
}

auto apply_two_chars( panel_state &state, char first, char second ) -> effect
{
    const auto mapped = state.model.hotkeys().index_for_two_chars( first, second );
    if( mapped < 0 ) {
        return effect::none;
    }
    return apply_display_index( state, mapped,
                                pickup::pickup_menu_model::toggle_mode::flip );
}

auto apply_filter( panel_state &state, const std::string &text ) -> bool
{
    const auto filter_func = item_filter_from_string( text );
    auto found = ui2::list::filtered_indices(
                     state.model.size(), [&]( size_t index ) {
        return filter_func( state.model.front_item( index ) );
    } );
    if( found.empty() ) {
        return false;
    }
    state.filter = text;
    state.matches = std::move( found );
    ui2::list::reset_view( state.viewport );
    state.scroll = 0;
    return true;
}

namespace
{

auto pickup_row_action_id_text( row_action_id id ) -> const char *
{
    switch( id ) {
        case row_action_id::mark:
            return "mark";
        case row_action_id::unmark:
            return "unmark";
        case row_action_id::wear:
            return "wear";
        case row_action_id::wield:
            return "wield";
    }
    return "mark";
}

auto pickup_row_action_label( row_action_id id ) -> std::string
{
    const input_context ctxt = make_context();
    switch( id ) {
        case row_action_id::mark:
            return string_format( _( "[%s] Mark" ), key_label( ctxt, "RIGHT", "→" ).c_str() );
        case row_action_id::unmark:
            return string_format( _( "[%s] Unmark" ), key_label( ctxt, "LEFT", "←" ).c_str() );
        case row_action_id::wear:
            return _( "立即穿上选中行" );
        case row_action_id::wield:
            return _( "立即持握选中行" );
    }
    return {};
}

auto pickup_row_action_availability( const row_action_states &states, row_action_id id ) ->
const row_action_availability & // *NOPAD*
{
    switch( id ) {
        case row_action_id::mark:
            return states.mark;
        case row_action_id::unmark:
            return states.unmark;
        case row_action_id::wear:
            return states.wear;
        case row_action_id::wield:
            return states.wield;
    }
    return states.mark;
}

auto pickup_row_action_label_of( const std::vector<row_action_item> &items, row_action_id id ) ->
const std::string & // *NOPAD*
{
    const auto found = std::ranges::find( items, id, &row_action_item::id );
    static const std::string empty;
    return found == items.end() ? empty : found->label;
}

} // namespace

auto row_action_offers( const row_action_query &query ) -> row_action_states
{
    row_action_states states;
    if( !query.has_rows ) {
        states.mark.reason = "没有可选物品";
        states.unmark.reason = "没有可选物品";
        states.wear.reason = "没有可选物品";
        states.wield.reason = "没有可选物品";
        return states;
    }
    if( query.help_open ) {
        states.mark.reason = "键位表打开时不可用";
        states.unmark.reason = "键位表打开时不可用";
        states.wear.reason = "键位表打开时不可用";
        states.wield.reason = "键位表打开时不可用";
        return states;
    }
    if( !query.has_selected_row ) {
        states.mark.reason = "未选中行";
        states.unmark.reason = "未选中行";
        states.wear.reason = "未选中行";
        states.wield.reason = "未选中行";
        return states;
    }
    states.mark = { .enabled = !query.selected_picked,
                    .reason = query.selected_picked ? "当前行已标记" : "" };
    states.unmark = { .enabled = query.selected_picked,
                      .reason = query.selected_picked ? "" : "当前行未标记" };
    states.wear = { .enabled = true };
    states.wield = { .enabled = true };
    return states;
}

auto row_action_items( const row_action_states &states ) -> std::vector<row_action_item>
{
    const row_action_id order[] = {
        row_action_id::mark, row_action_id::unmark,
        row_action_id::wear, row_action_id::wield,
    };
    std::vector<row_action_item> items;
    items.reserve( std::size( order ) );
    for( const row_action_id id : order ) {
        const row_action_availability &availability =
            pickup_row_action_availability( states, id );
        items.push_back( {
            .id = id,
            .action_id = pickup_row_action_id_text( id ),
            .label = pickup_row_action_label( id ),
            .enabled = availability.enabled,
            .reason = availability.reason,
        } );
    }
    return items;
}

auto context_menu_row_actions( const row_action_query &query ) ->
std::vector<row_action_item>
{
    return row_action_items( row_action_offers( query ) );
}

auto row_action_query_of( const panel_state &state ) -> row_action_query
{
    const int selected = ui2::list::true_index( state.matches, state.viewport.selected );
    const bool has_selected = selected >= 0 &&
                              selected < static_cast<int>( state.model.size() );
    const bool picked = has_selected &&
                        state.model.row( static_cast<std::size_t>( selected ) ).pick;
    return {
        .has_rows = !state.matches.empty(),
        .has_selected_row = has_selected,
        .selected_picked = picked,
        .help_open = g_help_shown,
    };
}

auto activate_row_action( const row_action_query &query, panel_state &state,
                          row_action_id id ) -> effect
{
    const row_action_states states = row_action_offers( query );
    if( !pickup_row_action_availability( states, id ).enabled ) {
        return effect::none;
    }
    switch( id ) {
        case row_action_id::mark:
            return apply_action( state, "RIGHT", 0 );
        case row_action_id::unmark:
            return apply_action( state, "LEFT", 0 );
        case row_action_id::wear:
            return apply_action( state, "WEAR", 0 );
        case row_action_id::wield:
            return apply_action( state, "WIELD", 0 );
    }
    return effect::none;
}

auto inline_row_actions_for_test() -> std::vector<row_action_item>
{
    return g_inline_row_actions;
}

auto inline_row_action_query_for_test() -> row_action_query
{
    return g_inline_row_action_query;
}

auto row_rects_for_test() -> const std::vector<pickup_row_rect> &
{
    return g_row_rects;
}

auto context_menu_state_for_test() -> const pickup_context_menu_state &
{
    return g_context_menu_state;
}

auto context_menu_open() -> bool
{
    return context_menu_active();
}

namespace
{

auto context_menu_entry_enabled( const std::vector<row_action_item> &items, int index ) -> bool
{
    if( index < 0 || index > static_cast<int>( items.size() ) ) {
        return false;
    }
    // The final entry is the always-available cancel item.
    if( index == static_cast<int>( items.size() ) ) {
        return true;
    }
    return items[static_cast<std::size_t>( index )].enabled;
}

auto context_menu_first_enabled( const std::vector<row_action_item> &items ) -> int
{
    for( int index = 0; index < static_cast<int>( items.size() ); ++index ) {
        if( items[static_cast<std::size_t>( index )].enabled ) {
            return index;
        }
    }
    return static_cast<int>( items.size() );
}

void context_menu_move_cursor( const std::vector<row_action_item> &items, int delta )
{
    const int total = static_cast<int>( items.size() ) + 1;
    if( total <= 0 || delta == 0 ) {
        return;
    }
    int start = g_context_menu_cursor;
    if( start < 0 || start >= total ) {
        start = delta > 0 ? -1 : total;
    }
    for( int step = 1; step <= total; ++step ) {
        int index = ( start + delta * step ) % total;
        if( index < 0 ) {
            index += total;
        }
        if( context_menu_entry_enabled( items, index ) ) {
            g_context_menu_cursor = index;
            return;
        }
    }
}

void context_menu_activate_cursor( const std::vector<row_action_item> &items )
{
    if( !g_state ) {
        return;
    }
    const int cursor = g_context_menu_cursor;
    if( !context_menu_entry_enabled( items, cursor ) ) {
        return;
    }
    if( cursor == static_cast<int>( items.size() ) ) {
        g_context_menu_close_requested = true;
        return;
    }
    const row_action_query query = row_action_query_of( *g_state );
    handle_effect( activate_row_action( query, *g_state,
                                        items[static_cast<std::size_t>( cursor )].id ) );
    g_context_menu_close_requested = true;
}

} // namespace

auto key_catalog() -> std::vector<key_entry>
{
    // Row letters, pages and the row actions resolve through the player's own
    // PICKUP bindings, exactly like the legacy button labels and resolve_action,
    // so a rebind reaches the bar and the table too.
    const input_context ctxt = make_context();
    std::vector<key_entry> keys;
    keys.reserve( 22 );

    keys.push_back( { .id = key_id::nav_up, .group = key_group::nav,
                      .label = key_label( ctxt, "UP", "↑" ),
                      .action = _( "上一行" ), .bar_action = _( "上移" ),
                      .input_action = "UP" } );
    keys.push_back( { .id = key_id::nav_down, .group = key_group::nav,
                      .label = key_label( ctxt, "DOWN", "↓" ),
                      .action = _( "下一行" ), .bar_action = _( "下移" ),
                      .input_action = "DOWN" } );
    keys.push_back( { .id = key_id::page_prev, .group = key_group::nav,
                      .label = key_label( ctxt, "PREV_TAB", "Shift+Tab" ),
                      .action = _( "上一页（翻到末页）" ), .bar_action = _( "上页" ),
                      .input_action = "PREV_TAB" } );
    keys.push_back( { .id = key_id::page_next, .group = key_group::nav,
                      .label = key_label( ctxt, "NEXT_TAB", "Tab" ),
                      .action = _( "下一页（翻回首行）" ), .bar_action = _( "下页" ),
                      .input_action = "NEXT_TAB" } );
    keys.push_back( { .id = key_id::scroll_up, .group = key_group::nav,
                      .label = key_label( ctxt, "SCROLL_UP", "PgUp" ),
                      .action = _( "物品说明向上滚动" ), .bar_action = _( "说明上滚" ),
                      .input_action = "SCROLL_UP" } );
    keys.push_back( { .id = key_id::scroll_down, .group = key_group::nav,
                      .label = key_label( ctxt, "SCROLL_DOWN", "PgDn" ),
                      .action = _( "物品说明向下滚动" ), .bar_action = _( "说明下滚" ),
                      .input_action = "SCROLL_DOWN" } );

    keys.push_back( { .id = key_id::mark, .group = key_group::row_action,
                      .label = key_label( ctxt, "RIGHT", "→" ),
                      .action = _( "标记选中行" ), .bar_action = _( "标记" ),
                      .input_action = "RIGHT" } );
    keys.push_back( { .id = key_id::unmark, .group = key_group::row_action,
                      .label = key_label( ctxt, "LEFT", "←" ),
                      .action = _( "取消标记选中行" ), .bar_action = _( "取消标记" ),
                      .input_action = "LEFT" } );
    keys.push_back( { .id = key_id::wear, .group = key_group::row_action,
                      .label = key_label( ctxt, "WEAR", "W" ),
                      .action = _( "立即穿上选中行" ), .bar_action = _( "穿" ),
                      .input_action = "WEAR" } );
    keys.push_back( { .id = key_id::wield, .group = key_group::row_action,
                      .label = key_label( ctxt, "WIELD", "w" ),
                      .action = _( "立即持握选中行" ), .bar_action = _( "持握" ),
                      .input_action = "WIELD" } );
    keys.push_back( { .id = key_id::letter_select, .group = key_group::row_action,
                      .label = "A-Z", .action = _( "切换该行勾选（行首字母）" ),
                      .bar_action = _( "勾选" ), .input_action = "ANY_INPUT",
                      .raw_char = 'a' } );
    keys.push_back( { .id = key_id::amount, .group = key_group::row_action,
                      .label = "0-9", .action = _( "先输入拿取数量再按行字母" ),
                      .bar_action = _( "数量" ), .input_action = "ANY_INPUT",
                      .raw_char = '1' } );
    keys.push_back( { .id = key_id::two_char, .group = key_group::row_action,
                      .label = "`", .action = _( "用两个字母定位行" ),
                      .bar_action = _( "两字母" ), .input_action = "ANY_INPUT",
                      .raw_char = '`' } );

    keys.push_back( { .id = key_id::select_all, .group = key_group::batch,
                      .label = key_label( ctxt, "SELECT_ALL", "," ),
                      .action = _( "全选 / 全不选当前筛选" ), .bar_action = _( "全选" ),
                      .input_action = "SELECT_ALL" } );
    keys.push_back( { .id = key_id::confirm_pick, .group = key_group::batch,
                      .label = key_label( ctxt, "CONFIRM", "Enter" ),
                      .action = _( "拿取勾选物品并离开" ), .bar_action = _( "拿取 %d 件" ),
                      .input_action = "CONFIRM" } );
    keys.push_back( { .id = key_id::confirm_none, .group = key_group::batch,
                      .label = key_label( ctxt, "CONFIRM", "Enter" ),
                      .action = _( "未勾选物品时结束拾取" ), .bar_action = _( "结束" ),
                      .input_action = "CONFIRM" } );

    keys.push_back( { .id = key_id::filter, .group = key_group::panel,
                      .label = key_label( ctxt, "FILTER", "/" ),
                      .action = _( "设置物品筛选" ), .bar_action = _( "筛选" ),
                      .input_action = "FILTER" } );
    // F1 is panel-local, like the backpack's table: it is not the
    // HELP_KEYBINDINGS action (that binding is "?"), so the event layer maps
    // SDLK_F1 to this entry directly.
    keys.push_back( { .id = key_id::help_keys, .group = key_group::panel,
                      .label = "F1", .action = _( "打开 / 关闭键位表" ),
                      .bar_action = _( "键位表" ), .input_action = "HELP_KEYBINDINGS" } );
    keys.push_back( { .id = key_id::cancel, .group = key_group::panel,
                      .label = key_label( ctxt, "QUIT", "Esc" ),
                      .action = _( "结束拾取并返回游戏" ), .bar_action = _( "返回" ),
                      .input_action = "QUIT" } );
    keys.push_back( { .id = key_id::dismiss, .group = key_group::panel,
                      .label = key_label( ctxt, "QUIT", "Esc" ),
                      .action = _( "关闭键位表（留在面板）" ),
                      .bar_action = _( "关闭键位表" ), .input_action = "QUIT" } );
    // F10 is consumed by the overlay layer (cata_imgui.cpp) before the panel
    // sees a key, so it has no PICKUP action; it is listed here so the table
    // documents the screen the player is looking at.
    keys.push_back( { .id = key_id::hide_overlay, .group = key_group::panel,
                      .label = "F10", .action = _( "隐藏界面回到地图（下次 g 重新抓取）" ),
                      .bar_action = _( "隐藏界面" ) } );
    // The table's last row is not a key. It has no input_action and
    // key_handles() is false for it, so the bar and the dispatch ignore it; only
    // the F1 table draws it, as a button that opens the legacy global
    // keybindings screen. The text comes from the shared row, the same one the
    // item panel's table draws.
    keys.push_back( { .id = key_id::all_bindings, .group = key_group::panel,
                      .action = ui2::all_bindings::action_text(),
                      .hint = ui2::all_bindings::hint_text() } );
    return keys;
}

auto key_handles( key_id id, const keybar_context &context ) -> bool
{
    if( id == key_id::all_bindings ) {
        // Table-only row: no key dispatches it, so it never reaches the bar.
        return false;
    }
    if( id == key_id::help_keys ) {
        // F1 opens the table or closes it while the modal is up; with no rows
        // there is nothing to describe, and draw() returns before the bar.
        return context.has_rows;
    }
    if( id == key_id::hide_overlay ) {
        // F10 is handled by the overlay layer, never by this dispatch.
        return true;
    }
    if( id == key_id::dismiss ) {
        // Esc closes only an open table; otherwise it is `cancel`.
        return context.help_open;
    }
    // Every other key needs a row and a keyboard the table does not own.
    if( !context.has_rows || context.help_open ) {
        return false;
    }
    switch( id ) {
        case key_id::mark:
            return !context.selected_picked;
        case key_id::unmark:
            return context.selected_picked;
        case key_id::confirm_pick:
            return context.checked > 0;
        case key_id::confirm_none:
            return context.checked == 0;
        default:
            return true;
    }
}

auto keybar_entries( const keybar_context &context ) -> std::vector<key_entry>
{
    // Group order is fixed (navigation, row actions, batch, search/panel). A
    // context change only adds or removes entries inside its group.
    std::vector<key_entry> shown;
    const key_group order[] = { key_group::nav, key_group::row_action,
                                key_group::batch, key_group::panel };
    for( const key_group group : order ) {
        for( const key_entry &entry : key_catalog() ) {
            if( entry.group == group && key_handles( entry.id, context ) ) {
                shown.push_back( entry );
            }
        }
    }
    return shown;
}

auto keybar_text( const keybar_context &context ) -> std::string
{
    std::string text;
    for( const key_entry &entry : keybar_entries( context ) ) {
        std::string action = entry.bar_action;
        if( action.find( "%d" ) != std::string::npos ) {
            action = string_format( action, context.checked );
        }
        if( !text.empty() ) {
            text += " · ";
        }
        text += entry.label + " " + action;
    }
    return text;
}

auto keybar_context_of( const panel_state &state ) -> keybar_context
{
    const auto selected = ui2::list::true_index( state.matches, state.viewport.selected );
    const auto picked = selected >= 0 &&
                        state.model.row( static_cast<size_t>( selected ) ).pick;
    const auto checked = static_cast<int>( std::ranges::count_if(
                             state.model.rows(),
                             []( const pickup::pickup_row &row ) { return row.pick; } ) );
    return {
        .has_rows = !state.matches.empty(),
        .selected_picked = picked,
        .checked = checked,
        .help_open = g_help_shown,
    };
}

auto key_for_action( const std::string &action, char raw_char,
                     const keybar_context &context ) -> std::optional<key_id>
{
    if( action == "ANY_INPUT" ) {
        if( raw_char >= '0' && raw_char <= '9' ) {
            return key_id::amount;
        }
        if( raw_char == '`' ) {
            return key_id::two_char;
        }
        // Any other typed character addresses a row letter; characters the
        // model cannot map still pass the gate and fall out in the dispatch.
        return key_id::letter_select;
    }
    if( action == "QUIT" ) {
        return context.help_open ? key_id::dismiss : key_id::cancel;
    }
    if( action == "CONFIRM" ) {
        return context.checked > 0 ? key_id::confirm_pick : key_id::confirm_none;
    }
    const std::vector<key_entry> catalog = key_catalog();
    const auto found = std::ranges::find_if( catalog, [&]( const key_entry &entry ) {
        return !entry.input_action.empty() && entry.input_action == action;
    } );
    if( found == catalog.end() ) {
        return std::nullopt;
    }
    return found->id;
}

auto key_handles_action( const std::string &action, char raw_char,
                         const keybar_context &context ) -> bool
{
    const std::optional<key_id> key = key_for_action( action, raw_char, context );
    return key.has_value() && key_handles( *key, context );
}

auto keybar_shown_text() -> std::string
{
    return g_keybar_shown;
}

auto keys_help_open() -> bool
{
    return g_help_shown;
}

auto key_table_all_bindings() -> key_entry
{
    const std::vector<key_entry> catalog = key_catalog();
    const auto found = std::ranges::find( catalog, key_id::all_bindings, &key_entry::id );
    return found == catalog.end() ? key_entry{} : *found;
}

auto activate_key_table_all_bindings() -> void
{
    // Close only the table now; the shared request runs the legacy screen
    // outside the frame and marks this table for reopening when it returns.
    g_request = pending_request{};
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

auto resolve_action( const input_event &event ) -> std::string
{
    const input_context ctxt = make_context();
    const auto &action = ctxt.input_to_action( event );
    if( action == "ERROR" ) {
        return "ANY_INPUT";
    }
    return action;
}

auto handle_key( int sdl_key, bool shift, bool num_lock ) -> bool
{
    if( !g_open || !g_state ) {
        return false;
    }
    if( context_menu_active() ) {
        // The row menu owns the keyboard while it is up: letters and panel
        // actions never reach the list behind it. Only menu navigation,
        // confirm and a layered Escape are dispatched here.
        g_context_menu_sdl_key_seen = true;
        const std::vector<row_action_item> menu_items =
            context_menu_row_actions( row_action_query_of( *g_state ) );
        switch( sdl_key ) {
            case SDLK_ESCAPE:
                g_context_menu_close_requested = true;
                break;
            case SDLK_UP:
                context_menu_move_cursor( menu_items, -1 );
                break;
            case SDLK_DOWN:
                context_menu_move_cursor( menu_items, 1 );
                break;
            case SDLK_RETURN:
            case SDLK_RETURN2:
            case SDLK_KP_ENTER:
                g_swallow_enter_text = true;
                context_menu_activate_cursor( menu_items );
                break;
            default:
                break;
        }
        return true;
    }
    if( sdl_key == SDLK_F1 ) {
        // F1 is panel-local, like the backpack's table, and not the "?"
        // HELP_KEYBINDINGS binding. It is the same toggle the bar advertises,
        // gated by the same predicate as every other key.
        const keybar_context context = keybar_context_of( *g_state );
        if( key_handles( key_id::help_keys, context ) ) {
            handle_effect( effect::help );
        }
        return true;
    }
    const auto game_key = sdl_named_key( sdl_key, shift, num_lock );
    if( game_key != 0 ) {
        if( game_key == '\n' ) {
            g_swallow_enter_text = true;
        }
        const auto event = input_event( game_key, input_event_t::keyboard );
        const auto raw_char = game_key > 0 && game_key < 128 ?
                              static_cast<char>( game_key ) : '\0';
        handle_effect( apply_action( *g_state, resolve_action( event ), raw_char ) );
    }
    // Unnamed keys are characters: their TEXT_INPUT event is the authoritative
    // one, but the key-down itself still belongs to the modal panel.
    return true;
}

auto handle_text( const char *text ) -> bool
{
    if( !g_open || !g_state ) {
        return false;
    }
    if( context_menu_active() ) {
        g_swallow_enter_text = false;
        return true;
    }
    const auto typed = std::string( text != nullptr ? text : "" );
    if( g_swallow_enter_text ) {
        g_swallow_enter_text = false;
        if( typed == "\r" || typed == "\n" ) {
            return true;
        }
    }
    if( typed.empty() ) {
        return true;
    }
    const auto codepoint = UTF8_getch( typed );
    if( codepoint == 0 || codepoint == UNKNOWN_UNICODE ) {
        return true;
    }
    const auto raw_char = static_cast<char>( codepoint <= 127 ? codepoint : 0 );
    const auto event = input_event( static_cast<int>( codepoint ), input_event_t::keyboard );
    handle_effect( apply_action( *g_state, resolve_action( event ), raw_char ) );
    return true;
}

auto handle_wheel( float delta ) -> bool
{
    if( !g_open || !g_state ) {
        return false;
    }
    if( context_menu_active() ) {
        return true;
    }
    if( delta > 0.0f ) {
        g_state->scroll = std::max( 0, g_state->scroll - 1 );
    } else if( delta < 0.0f ) {
        g_state->scroll++;
    }
    return true;
}

void draw()
{
    if( !g_open || !g_state ) {
        return;
    }
    panel_state &state = *g_state;
    g_row_rects.clear();
    const bool sdl_menu_key_this_frame = g_context_menu_sdl_key_seen;
    g_context_menu_sdl_key_seen = false;
    if( state.matches.empty() ) {
        g_keybar_shown.clear();
        return;
    }
    // The legacy global keybindings screen returned: one layer back is this
    // table, so raise it again instead of dropping the player on the panel.
    if( ui2::all_bindings::take_reopen_request() ) {
        g_help_requested = true;
    }
    apply_terminal_height( state, TERMY );
    avatar &you = get_avatar();
    const auto item_symbols = get_option<bool>( "ITEM_SYMBOLS" );
    input_context ctxt = make_context();
    state.model.set_hotkeys( ctxt.get_available_single_char_hotkeys( pickup::all_hotkey_chars() ) );

    const float workspace_top = std::max( ui2::layout::panel_margin, ui2::shell::workspace_top() );
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const ImVec2 max_size = ui2::layout::fit_panel_below( {
        .display = display,
        .requested = display,
        .top = workspace_top,
    } );
    ImGui::SetNextWindowPos( ImVec2( ui2::layout::panel_margin, workspace_top ),
                             ImGuiCond_Always, ImVec2( 0.0f, 0.0f ) );
    ImGui::SetNextWindowSizeConstraints( ImVec2( 0.0f, 0.0f ), max_size );
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar |
                                   ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoScrollbar |
                                   ImGuiWindowFlags_AlwaysAutoResize |
                                   ImGuiWindowFlags_NoSavedSettings;
    if( !ImGui::Begin( "##ui2_pickup", nullptr, flags ) ) {
        ImGui::End();
        return;
    }
    // Every key is dispatched from the SDL event layer so a tap released between
    // two 30 Hz frames still counts. Widgets here are mouse-only.
    ImGui::PushItemFlag( ImGuiItemFlags_NoNav, true );

    const auto prediction = state.model.prediction( you );
    const auto over_weight = prediction.weight > you.weight_capacity();
    const auto over_volume = prediction.volume > you.volume_capacity();
    const auto fmted_weight_predict = string_format(
                "%.1f", round_up( convert_weight( prediction.weight ), 1 ) );
    const auto fmted_weight_capacity = string_format(
                "%.1f", round_up( convert_weight( you.weight_capacity() ), 1 ) );
    const auto fmted_volume_predict = format_volume( prediction.volume );
    const auto fmted_volume_capacity = format_volume( you.volume_capacity() );
    const auto default_color = ui2::list::imgui_text_color();
    const auto danger_color = ui2::list::imgui_color( c_red );
    draw_colored_format( _( "PICK Wgt %1$s/%2$s  Vol %3$s/%4$s" ), {
        { fmted_weight_predict, over_weight ? danger_color : default_color },
        { fmted_weight_capacity, default_color },
        { fmted_volume_predict, over_volume ? danger_color : default_color },
        { fmted_volume_capacity, default_color },
    } );
    const auto weight_cap = static_cast<double>( units::to_gram( you.weight_capacity() ) );
    const auto volume_cap = static_cast<double>( units::to_milliliter( you.volume_capacity() ) );
    const auto weight_ratio = weight_cap > 0.0 ?
                               static_cast<float>( static_cast<double>( units::to_gram( prediction.weight ) ) /
                                       weight_cap ) : 0.0f;
    const auto volume_ratio = volume_cap > 0.0 ?
                               static_cast<float>( static_cast<double>( units::to_milliliter( prediction.volume ) ) /
                                       volume_cap ) : 0.0f;
    ImGui::PushStyleColor( ImGuiCol_PlotHistogram,
                           over_weight ? style::danger : style::accent );
    ImGui::ProgressBar( std::clamp( weight_ratio, 0.0f, 1.0f ), ImVec2( 300.0f, 4.0f ),
                        "Wgt" );
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::PushStyleColor( ImGuiCol_PlotHistogram,
                           over_volume ? style::danger : style::accent );
    ImGui::ProgressBar( std::clamp( volume_ratio, 0.0f, 1.0f ), ImVec2( 300.0f, 4.0f ),
                        "Vol" );
    ImGui::PopStyleColor();
    ImGui::Separator();

    const auto row_height = ImGui::GetTextLineHeightWithSpacing();
    const auto list_height = row_height * static_cast<float>( state.viewport.maxitems ) + 8.0f;
    if( ImGui::BeginChild( "##pickup_rows", ImVec2( 640.0f, list_height ), false,
                           ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse ) ) {
        const auto start = state.viewport.start;
        const auto limit = static_cast<int>( state.viewport.visible_end( state.matches.size() ) );
        for( int cur_it = start; cur_it < limit; cur_it++ ) {
            const auto true_it = ui2::list::true_index( state.matches, cur_it );
            const auto &row = state.model.row( static_cast<size_t>( true_it ) );
            const auto &this_item = state.model.front_item( static_cast<size_t>( true_it ) );
            const auto is_selected = cur_it == state.viewport.selected;

            const auto cells = ui2::list::row_cells{
                .letter = ui2::list::letter_cell(
                    state.model.hotkeys().label( static_cast<size_t>( cur_it ) ) ),
                .parent_marker = ui2::list::parent_marker( row.parent.has_value() ),
                .selection_mark = ui2::list::selection_mark(
                    row.pick, row.pick && row.count.has_value() ),
                .name = remove_color_tags(
                    state.model.row_name( you, static_cast<size_t>( true_it ), item_symbols ) ),
            };
            auto parent_picked = false;
            auto parent_all_children_picked = false;
            if( row.parent ) {
                const auto &parent = state.model.row( *row.parent );
                parent_picked = parent.pick;
                parent_all_children_picked = parent.all_children_picked;
            }
            const auto colors = ui2::list::colors_for(
                                    is_selected, this_item.color_in_inventory(),
                                    row.parent.has_value(), parent_picked,
                                    parent_all_children_picked, row.pick );

            const auto event = ui2::list::draw_row(
                                   cur_it, 640.0f, is_selected, cells, colors );
            const ImVec2 row_min = ImGui::GetItemRectMin();
            const ImVec2 row_max = ImGui::GetItemRectMax();
            const ImVec2 clip_min = ImGui::GetWindowDrawList()->GetClipRectMin();
            const ImVec2 clip_max = ImGui::GetWindowDrawList()->GetClipRectMax();
            g_row_rects.push_back( {
                .display_row = cur_it,
                .true_row = true_it,
                .rect = { .x0 = std::max( row_min.x, clip_min.x ),
                          .y0 = std::max( row_min.y, clip_min.y ),
                          .x1 = std::min( row_max.x, clip_max.x ),
                          .y1 = std::min( row_max.y, clip_max.y ) },
            } );
            const bool row_right_clicked = ImGui::IsItemClicked( ImGuiMouseButton_Right );
            // While the menu is up the list behind it stays frozen: a click
            // outside closes the menu without toggling or selecting a row.
            if( !context_menu_active() ) {
                if( event.clicked ) {
                    handle_effect( apply_mouse_row( state, cur_it, true ) );
                } else if( event.hovered ) {
                    handle_effect( apply_mouse_row( state, cur_it, false ) );
                }
                if( row_right_clicked ) {
                    // Right click selects the row without toggling its check,
                    // then opens the shared-catalog menu at the pointer.
                    handle_effect( apply_mouse_row( state, cur_it, false ) );
                    g_context_menu_pos = ImGui::GetIO().MousePos;
                    g_context_menu_requested = true;
                    g_context_menu_close_requested = false;
                    g_context_menu_cursor = -1;
                }
            }
            if( !g_state ) {
                ImGui::EndChild();
                ImGui::PopItemFlag();
                ImGui::End();
                return;
            }
        }
    }
    ImGui::EndChild();

    const row_action_query action_query = row_action_query_of( state );
    const std::vector<row_action_item> action_items =
        row_action_items( row_action_offers( action_query ) );
    g_inline_row_action_query = action_query;
    g_inline_row_actions = action_items;
    const std::string &unmark = pickup_row_action_label_of( action_items, row_action_id::unmark );
    const std::string &mark = pickup_row_action_label_of( action_items, row_action_id::mark );
    const auto help = string_format( _( "[%s] Help" ),
                                            ctxt.get_desc( "HELP_KEYBINDINGS", 1 ).c_str() );
    const auto prev = string_format( _( "[%s] Prev" ), ctxt.get_desc( "PREV_TAB", 1 ).c_str() );
    const auto all = string_format( _( "[%s] All" ), ctxt.get_desc( "SELECT_ALL", 1 ).c_str() );
    const auto next = string_format( _( "[%s] Next" ), ctxt.get_desc( "NEXT_TAB", 1 ).c_str() );

    if( ImGui::Button( unmark.c_str() ) ) {
        handle_effect( activate_row_action( action_query, state, row_action_id::unmark ) );
    }
    ImGui::SameLine();
    if( ImGui::Button( help.c_str() ) ) {
        handle_effect( apply_action( state, "HELP_KEYBINDINGS", 0 ) );
    }
    ImGui::SameLine();
    if( ImGui::Button( mark.c_str() ) ) {
        handle_effect( activate_row_action( action_query, state, row_action_id::mark ) );
    }
    if( ImGui::Button( prev.c_str() ) ) {
        handle_effect( apply_action( state, "PREV_TAB", 0 ) );
    }
    ImGui::SameLine();
    if( ImGui::Button( all.c_str() ) ) {
        handle_effect( apply_action( state, "SELECT_ALL", 0 ) );
    }
    ImGui::SameLine();
    if( ImGui::Button( next.c_str() ) ) {
        handle_effect( apply_action( state, "NEXT_TAB", 0 ) );
    }

    ImGui::Separator();
    if( ImGui::BeginChild( "##pickup_detail", ImVec2( 640.0f, 260.0f ), true,
                           ImGuiWindowFlags_AlwaysVerticalScrollbar |
                           ImGuiWindowFlags_NoScrollWithMouse ) ) {
        const auto selected = state.viewport.selected;
        if( selected >= 0 && selected < static_cast<int>( state.matches.size() ) ) {
            const auto true_it = state.matches[static_cast<size_t>( selected )];
            const item &selected_item = state.model.front_item( static_cast<size_t>( true_it ) );
            const auto temperature = rot::temp::for_location( get_map(), selected_item );
            const auto title = "< " + remove_color_tags( selected_item.display_name() ) + " >";
            ImGui::PushStyleColor( ImGuiCol_Text,
                                   ui2::list::imgui_color( selected_item.color_in_inventory() ) );
            ImGui::TextUnformatted( title.c_str() );
            ImGui::PopStyleColor();
            ImGui::Separator();
            for( const iteminfo &info : selected_item.info( temperature ) ) {
                auto line = info.bDrawName ? info.sName : "";
                if( info.sType != "DESCRIPTION" ) {
                    const auto fmt = info.sFmt;
                    const std::size_t num_pos = fmt.find( "<num>" );
                    if( num_pos != std::string::npos ) {
                        line += fmt.substr( 0, num_pos );
                        if( info.sValue != "-999" ) {
                            line += info.sValue;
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
        const auto wanted = static_cast<float>( state.scroll ) *
                             ImGui::GetTextLineHeightWithSpacing();
        if( wanted != ImGui::GetScrollY() ) {
            ImGui::SetScrollY( wanted );
        }
    }
    ImGui::EndChild();

    // F1 key table. It renders the same catalog the dispatch gate reads, so a
    // listed key cannot be a key the panel stopped handling. Escape or F1
    // closes it and neither touches the selected row, the checks nor the
    // description scroll. The popup is the one place with real widgets, so the
    // panel-wide NoNav flag above ends here: Tab reaches the footer row and
    // Enter/Space activates it.
    ImGui::PopItemFlag();

    // Row right-click menu. One popup id serves every row: a right click
    // selects the row and opens the menu here, after the list child, so its
    // geometry is not clipped. Every action entry comes from the same shared
    // row-action list the inline bar reads; "取消" is the trailing entry.
    {
        g_context_menu_state = {};
        g_context_menu_state.pointer = {
            .x0 = g_context_menu_pos.x, .y0 = g_context_menu_pos.y,
            .x1 = g_context_menu_pos.x, .y1 = g_context_menu_pos.y,
        };
        const char *row_menu_id = "##pickup_row_context";
        const bool opened_now = g_context_menu_requested;
        if( opened_now ) {
            g_context_menu_requested = false;
            ImGui::OpenPopup( row_menu_id );
            g_context_menu_cursor = context_menu_first_enabled( action_items );
        }
        if( opened_now || g_context_menu_open || g_context_menu_close_requested ) {
            const std::vector<row_action_item> menu_items =
                context_menu_row_actions( action_query );
            if( !sdl_menu_key_this_frame && g_context_menu_open ) {
                // Tests and platforms that deliver keys to ImGui directly still
                // navigate the menu. Real SDL input already ran handle_key()
                // this frame, so it is never applied twice.
                if( ImGui::IsKeyPressed( ImGuiKey_Escape, false ) ) {
                    g_context_menu_close_requested = true;
                } else if( ImGui::IsKeyPressed( ImGuiKey_UpArrow, false ) ) {
                    context_menu_move_cursor( menu_items, -1 );
                } else if( ImGui::IsKeyPressed( ImGuiKey_DownArrow, false ) ) {
                    context_menu_move_cursor( menu_items, 1 );
                } else if( ImGui::IsKeyPressed( ImGuiKey_Enter, false ) ||
                           ImGui::IsKeyPressed( ImGuiKey_KeypadEnter, false ) ) {
                    context_menu_activate_cursor( menu_items );
                }
            }
            const char *cancel_label = _( "取消" );
            const ImGuiStyle &menu_style = ImGui::GetStyle();
            float text_width = ImGui::CalcTextSize( cancel_label ).x;
            for( const row_action_item &item : menu_items ) {
                text_width = std::max( text_width,
                                       ImGui::CalcTextSize( item.label.c_str() ).x );
            }
            // Conservative estimate used only for clamping: the popup still
            // auto-sizes itself, and the extra padding keeps the whole window
            // inside the display on both bottom and right edges.
            const ImVec2 estimate(
                text_width + menu_style.FramePadding.x * 2.0f +
                menu_style.WindowPadding.x * 2.0f + 64.0f,
                ( static_cast<float>( menu_items.size() ) + 1.0f ) *
                ( ImGui::GetTextLineHeightWithSpacing() + 4.0f ) +
                menu_style.WindowPadding.y * 2.0f + 32.0f );
            const ImVec2 menu_display = ImGui::GetIO().DisplaySize;
            ImVec2 menu_pos( g_context_menu_pos.x, g_context_menu_pos.y );
            if( menu_pos.x + estimate.x > menu_display.x ) {
                menu_pos.x = g_context_menu_pos.x - estimate.x;
            }
            if( menu_pos.y + estimate.y > menu_display.y ) {
                menu_pos.y = g_context_menu_pos.y - estimate.y;
            }
            menu_pos.x = std::clamp( menu_pos.x, 0.0f,
                                     std::max( 0.0f, menu_display.x - estimate.x ) );
            menu_pos.y = std::clamp( menu_pos.y, 0.0f,
                                     std::max( 0.0f, menu_display.y - estimate.y ) );
            ImGui::SetNextWindowPos( menu_pos, ImGuiCond_Always );
            if( ImGui::BeginPopup( row_menu_id ) ) {
                g_context_menu_state.valid = true;
                const ImVec2 win_pos = ImGui::GetWindowPos();
                const ImVec2 win_size = ImGui::GetWindowSize();
                g_context_menu_state.window = {
                    .x0 = win_pos.x, .y0 = win_pos.y,
                    .x1 = win_pos.x + win_size.x, .y1 = win_pos.y + win_size.y,
                };
                if( g_context_menu_cursor < 0 ||
                    g_context_menu_cursor > static_cast<int>( menu_items.size() ) ) {
                    g_context_menu_cursor = context_menu_first_enabled( menu_items );
                }
                bool close_requested = g_context_menu_close_requested;
                for( std::size_t index = 0; index < menu_items.size(); ++index ) {
                    const row_action_item &item = menu_items[index];
                    ImGui::BeginDisabled( !item.enabled );
                    const bool chosen = ImGui::MenuItem( item.label.c_str() );
                    if( !item.enabled && !item.reason.empty() &&
                        ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) ) {
                        ImGui::SetTooltip( "%s", item.reason.c_str() );
                    }
                    ImGui::EndDisabled();
                    const ImVec2 item_min = ImGui::GetItemRectMin();
                    const ImVec2 item_max = ImGui::GetItemRectMax();
                    g_context_menu_state.items.push_back( {
                        .id = item.id,
                        .action_id = item.action_id,
                        .label = item.label,
                        .enabled = item.enabled,
                        .reason = item.reason,
                        .rect = { .x0 = item_min.x, .y0 = item_min.y,
                                  .x1 = item_max.x, .y1 = item_max.y },
                    } );
                    if( g_context_menu_cursor == static_cast<int>( index ) ) {
                        ImGui::GetWindowDrawList()->AddRect(
                            item_min, item_max, ImGui::GetColorU32( style::accent ),
                            0.0f, 0, 1.5f );
                    }
                    if( chosen && !close_requested && item.enabled ) {
                        handle_effect( activate_row_action(
                                           row_action_query_of( state ), state, item.id ) );
                        g_context_menu_close_requested = true;
                        close_requested = true;
                    }
                }
                ImGui::Separator();
                const bool cancel_chosen = ImGui::MenuItem( cancel_label );
                const ImVec2 cancel_min = ImGui::GetItemRectMin();
                const ImVec2 cancel_max = ImGui::GetItemRectMax();
                g_context_menu_state.cancel_visible = true;
                g_context_menu_state.cancel_rect = {
                    .x0 = cancel_min.x, .y0 = cancel_min.y,
                    .x1 = cancel_max.x, .y1 = cancel_max.y,
                };
                if( g_context_menu_cursor == static_cast<int>( menu_items.size() ) ) {
                    ImGui::GetWindowDrawList()->AddRect(
                        cancel_min, cancel_max, ImGui::GetColorU32( style::accent ),
                        0.0f, 0, 1.5f );
                }
                if( cancel_chosen || close_requested ) {
                    g_context_menu_close_requested = true;
                }
                if( g_context_menu_close_requested ) {
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
            }
            g_context_menu_open = ImGui::IsPopupOpen( row_menu_id );
            if( !g_context_menu_open ) {
                g_context_menu_cursor = -1;
            }
            g_context_menu_close_requested = false;
        } else {
            g_context_menu_open = false;
            g_context_menu_cursor = -1;
            g_context_menu_close_requested = false;
        }
        g_context_menu_state.open = g_context_menu_open;
        g_context_menu_state.cursor = g_context_menu_cursor;
    }

    const std::string help_title = std::string( _( "键位表" ) ) + "##pickup";
    if( g_help_requested ) {
        ImGui::OpenPopup( help_title.c_str() );
        g_help_requested = false;
    }
    // Sized and centred from the live draw space every frame, like the
    // backpack's table, so a resize cannot leave it pinned off-screen.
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
        ImGui::TextDisabled( "%s", _( "键位表 · Esc 关闭，不离开拾取面板" ) );
        const std::pair<key_group, const char *> groups[] = {
            { key_group::nav, _( "导航" ) },
            { key_group::row_action, _( "行选择与动作" ) },
            { key_group::batch, _( "批量与确认" ) },
            { key_group::panel, _( "搜索与面板" ) },
        };
        if( ImGui::BeginChild( "##pickup_keytable",
                               ImVec2( 0.0f, -ImGui::GetTextLineHeightWithSpacing() * 2.0f ),
                               false ) ) {
            for( const auto &[group, title] : groups ) {
                ImGui::Spacing();
                ImGui::SeparatorText( title );
                for( const key_entry &entry : key_catalog() ) {
                    if( entry.id != key_id::all_bindings && entry.group == group ) {
                        ImGui::Text( "%s —— %s", entry.label.c_str(), entry.action.c_str() );
                    }
                }
            }
        }
        ImGui::EndChild();
        // The table's last row: not a key, a button that opens the legacy global
        // keybindings screen. Tab reaches it and Enter/Space or a click
        // activates it, like any other ImGui button.
        const key_entry footer = key_table_all_bindings();
        const std::string footer_button =
            std::string( footer.action ) + "##pickup_all_bindings";
        if( ImGui::Button( footer_button.c_str() ) ) {
            activate_key_table_all_bindings();
        }
        ImGui::SameLine();
        ImGui::TextDisabled( "%s", footer.hint.c_str() );
        ImGui::Separator();
        ImGui::TextDisabled( "%s", _( "关闭后选中行、勾选与滚动位置保持不变。" ) );
        if( g_help_close_requested ) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    g_help_close_requested = false;
    g_help_shown = ImGui::IsPopupOpen( help_title.c_str() );

    // The persistent key bar: the keys this panel really dispatches in the
    // current context. It reads the same predicate as apply_action(), so the
    // line only advertises keys the same frame would handle.
    const keybar_context key_context = keybar_context_of( state );
    g_keybar_shown.clear();
    if( get_option<bool>( "UI2_KEYBAR" ) ) {
        g_keybar_shown = keybar_text( key_context );
        ImGui::Separator();
        ImGui::TextWrapped( "%s", g_keybar_shown.c_str() );
    }

    ImGui::End();
}

auto has_deferred_action() -> bool
{
    return ui2::all_bindings::is_pending() || request_active();
}

auto take_deferred_action() -> bool
{
    if( ui2::all_bindings::is_pending() ) {
        // The shared F1-table footer row: whichever panel queued it, the same
        // legacy screen runs here and marks that table for reopening.
        ui2::all_bindings::take();
        return true;
    }
    if( !request_active() ) {
        return false;
    }
    const pending_request request = g_request;
    g_request = pending_request{};

    switch( request.kind ) {
        case request_kind::cancel:
            add_msg( _( "Never mind." ) );
            return true;
        case request_kind::confirm:
            pickup::assign_pickup_activity( request.plan, request.starting_pos, false );
            return true;
        case request_kind::direct_wear:
        case request_kind::direct_wield: {
            const auto wear = request.kind == request_kind::direct_wear;
            auto handled = false;
            {
                cata_imgui::legacy_popup_scope imgui_gate;
                handled = pickup::execute_direct_action( request.direct_items, wear );
            }
            if( handled ) {
                ui2::shell::return_to_game();
            }
            return true;
        }
        case request_kind::filter: {
            cata_imgui::legacy_popup_scope imgui_gate;
            run_filter_popup();
            return true;
        }
        case request_kind::two_char: {
            cata_imgui::legacy_popup_scope imgui_gate;
            run_two_char_popup();
            return true;
        }
        case request_kind::none:
            break;
    }
    return false;
}

} // namespace pickup_panel
} // namespace ui2

#endif // TILES
