#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>
#include <imgui.h>

#include "cata_imgui_ui2_pickup.h"

#include "avatar.h"
#include "cata_imgui.h"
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

#if defined( TILES )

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

enum class request_kind : int {
    none = 0,
    confirm,
    cancel,
    help,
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
            g_request = pending_request{};
            g_request.kind = request_kind::help;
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
    if( display_index < 0 || display_index >= static_cast<int>( state.matches.size() ) ) {
        return effect::none;
    }
    const auto true_index = static_cast<size_t>( state.matches[display_index] );
    state.model.toggle_row( true_index, mode );
    if( mode == pickup::pickup_menu_model::toggle_mode::flip ) {
        state.viewport.selected = display_index;
        state.viewport.start = ( display_index / state.viewport.maxitems ) *
                               state.viewport.maxitems;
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

auto draw_row_mark( const pickup::pickup_row &row ) -> std::string
{
    if( row.pick ) {
        return row.count ? "# " : "+ ";
    }
    return "- ";
}

/// Tiles render curses colors through windowsPalette. Map the ncurses pair back
/// to the exact RGB the legacy window would have shown.
auto nc_color_to_imgui( const nc_color &color ) -> ImVec4
{
    const auto &pair = cata_cursesport::colorpairs[color.to_color_pair_index()];
    const SDL_Color rgb = windowsPalette[static_cast<size_t>( pair.FG )];
    return ImVec4( static_cast<float>( rgb.r ) / 255.0f,
                   static_cast<float>( rgb.g ) / 255.0f,
                   static_cast<float>( rgb.b ) / 255.0f, 1.0f );
}

auto default_text_color() -> ImVec4
{
    return ImGui::GetStyleColorVec4( ImGuiCol_Text );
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
                emit( literal, default_text_color() );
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
    emit( literal, default_text_color() );
}

} // namespace

panel_state::panel_state( open_options options )
    : model( std::move( options.rows ),
             pickup::pickup_hotkeys( pickup::all_hotkey_chars() ), options.source ),
      starting_pos( std::move( options.starting_pos ) )
{
    viewport.maxitems = std::max( 1, options.rows_per_page );
    matches.reserve( model.size() );
    for( size_t i = 0; i < model.size(); i++ ) {
        matches.push_back( static_cast<int>( i ) );
    }
}

auto available() -> bool
{
    return cata_imgui::initialized();
}

auto open( open_options options ) -> bool
{
    // Opening the overlay first closes every panel, and that close path resets
    // this module. Build the state after it so the rows survive.
    if( cata_imgui::initialized() ) {
        ui2::shell::open_standalone( ui2::shell::panel::pickup );
    }
    g_state.emplace( std::move( options ) );
    g_open = true;
    g_swallow_enter_text = false;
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
}

auto selected_true_index( const panel_state &state ) -> int
{
    const auto selected = state.viewport.selected;
    if( selected < 0 || selected >= static_cast<int>( state.matches.size() ) ) {
        return -1;
    }
    return state.matches[static_cast<size_t>( selected )];
}

auto apply_action( panel_state &state, const std::string &action, char raw_char ) -> effect
{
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
    } else if( action == "HELP_KEYBINDINGS" ) {
        return effect::help;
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
    if( visible_row < 0 || visible_row >= static_cast<int>( state.matches.size() ) ) {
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
    std::vector<int> found;
    found.reserve( state.model.size() );
    for( size_t index = 0; index < state.model.size(); index++ ) {
        if( filter_func( state.model.front_item( index ) ) ) {
            found.push_back( static_cast<int>( index ) );
        }
    }
    if( found.empty() ) {
        return false;
    }
    state.filter = text;
    state.matches = std::move( found );
    state.viewport.selected = 0;
    state.viewport.start = 0;
    state.scroll = 0;
    return true;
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
    if( state.matches.empty() ) {
        return;
    }
    apply_terminal_height( state, TERMY );
    avatar &you = get_avatar();
    const auto item_symbols = get_option<bool>( "ITEM_SYMBOLS" );
    input_context ctxt = make_context();
    state.model.set_hotkeys( ctxt.get_available_single_char_hotkeys( pickup::all_hotkey_chars() ) );

    ImGui::SetNextWindowPos( ImVec2( 12.0f, 12.0f ), ImGuiCond_Always, ImVec2( 0.0f, 0.0f ) );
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
    const auto default_color = default_text_color();
    const auto danger_color = nc_color_to_imgui( c_red );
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
        const auto limit = std::min( start + state.viewport.maxitems,
                                    static_cast<int>( state.matches.size() ) );
        for( int cur_it = start; cur_it < limit; cur_it++ ) {
            const auto true_it = state.matches[static_cast<size_t>( cur_it )];
            const auto &row = state.model.row( static_cast<size_t>( true_it ) );
            const auto &this_item = state.model.front_item( static_cast<size_t>( true_it ) );

            auto letter = state.model.hotkeys().label( static_cast<size_t>( cur_it ) );
            const auto letter_width = static_cast<size_t>(
                                            std::max( 0, std::min( 3, utf8_width( letter ) ) ) );
            letter.append( 3 - letter_width, ' ' );
            const auto marker = row.parent ? "\\" : " ";
            const auto mark = draw_row_mark( row );
            const auto name = remove_color_tags(
                                  state.model.row_name( you, static_cast<size_t>( true_it ),
                                          item_symbols ) );
            const auto is_selected = cur_it == state.viewport.selected;
            const auto row_color = nc_color_to_imgui( is_selected ? hilite( c_white ) :
                                    this_item.color_in_inventory() );
            auto marker_color = default_text_color();
            if( row.parent ) {
                const auto &parent = state.model.row( *row.parent );
                marker_color = nc_color_to_imgui( parent.pick ?
                                                  ( parent.all_children_picked ? c_light_blue : c_yellow ) :
                                                  c_dark_gray );
            }
            const auto mark_color = row.pick ? nc_color_to_imgui( c_light_blue ) :
                                    default_text_color();

            ImGui::PushID( cur_it );
            const ImVec2 row_pos = ImGui::GetCursorScreenPos();
            const auto row_id = string_format( "##pickup_row%d", cur_it );
            if( ImGui::Selectable( row_id.c_str(), is_selected, ImGuiSelectableFlags_None,
                                   ImVec2( 640.0f, 0.0f ) ) ) {
                handle_effect( apply_mouse_row( state, cur_it, true ) );
            } else if( ImGui::IsItemHovered() ) {
                handle_effect( apply_mouse_row( state, cur_it, false ) );
            }
            // Colored segments keep the legacy cues: item color, hilited
            // selected row, parent marker state, picked mark and red theft `!`.
            auto pos = row_pos;
            const auto draw_segment = [&]( const ImVec4 &color, const std::string &text ) {
                if( text.empty() ) {
                    return;
                }
                ImGui::GetWindowDrawList()->AddText(
                    pos, ImGui::ColorConvertFloat4ToU32( color ), text.c_str() );
                pos.x += ImGui::CalcTextSize( text.c_str() ).x;
            };
            draw_segment( row_color, letter );
            draw_segment( marker_color, marker );
            draw_segment( mark_color, mark );
            draw_segment( default_text_color(), " " );
            if( name.starts_with( "! " ) ) {
                draw_segment( nc_color_to_imgui( c_light_red ), "! " );
                draw_segment( row_color, name.substr( 2 ) );
            } else {
                draw_segment( row_color, name );
            }
            ImGui::PopID();
            if( !g_state ) {
                ImGui::EndChild();
                ImGui::PopItemFlag();
                ImGui::End();
                return;
            }
        }
    }
    ImGui::EndChild();

    const auto unmark = string_format( _( "[%s] Unmark" ), ctxt.get_desc( "LEFT", 1 ).c_str() );
    const auto help = string_format( _( "[%s] Help" ),
                                            ctxt.get_desc( "HELP_KEYBINDINGS", 1 ).c_str() );
    const auto mark = string_format( _( "[%s] Mark" ), ctxt.get_desc( "RIGHT", 1 ).c_str() );
    const auto prev = string_format( _( "[%s] Prev" ), ctxt.get_desc( "PREV_TAB", 1 ).c_str() );
    const auto all = string_format( _( "[%s] All" ), ctxt.get_desc( "SELECT_ALL", 1 ).c_str() );
    const auto next = string_format( _( "[%s] Next" ), ctxt.get_desc( "NEXT_TAB", 1 ).c_str() );

    if( ImGui::Button( unmark.c_str() ) ) {
        handle_effect( apply_action( state, "LEFT", 0 ) );
    }
    ImGui::SameLine();
    if( ImGui::Button( help.c_str() ) ) {
        handle_effect( apply_action( state, "HELP_KEYBINDINGS", 0 ) );
    }
    ImGui::SameLine();
    if( ImGui::Button( mark.c_str() ) ) {
        handle_effect( apply_action( state, "RIGHT", 0 ) );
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
                                   nc_color_to_imgui( selected_item.color_in_inventory() ) );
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

    ImGui::PopItemFlag();
    ImGui::End();
}

auto has_deferred_action() -> bool
{
    return request_active();
}

auto take_deferred_action() -> bool
{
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
        case request_kind::help: {
            cata_imgui::legacy_popup_scope imgui_gate;
            input_context ctxt = make_context();
            ctxt.display_menu();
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
