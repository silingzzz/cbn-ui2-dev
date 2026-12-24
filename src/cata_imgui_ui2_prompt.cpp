#if defined( TILES )
#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>
#endif

#include "cata_imgui_ui2_prompt.h"

#if defined( TILES )

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "cached_options.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2_list.h"
#include "cata_imgui_ui2_style.h"
#include "cata_imgui_ui2_text.h"
#include "options.h"
#include "output.h"
#include "translations.h"
#include "ui.h"

namespace ui2
{
namespace
{

auto clean_prompt_text( const std::string &raw ) -> std::string
{
    const std::string stripped = remove_color_tags( raw );
    std::string normalized;
    normalized.reserve( stripped.size() );
    for( std::size_t i = 0; i < stripped.size(); ++i ) {
        if( stripped[i] == '\r' ) {
            if( i + 1 < stripped.size() && stripped[i + 1] == '\n' ) {
                continue;
            }
            normalized.push_back( '\n' );
        } else {
            normalized.push_back( stripped[i] );
        }
    }
    while( !normalized.empty() &&
           ( normalized.back() == ' ' || normalized.back() == '\t' ) ) {
        normalized.pop_back();
    }
    return normalized;
}

auto split_text_lines( const std::string &text ) -> std::vector<std::string>
{
    std::vector<std::string> lines;
    std::size_t start = 0;
    while( start <= text.size() ) {
        const std::size_t end = text.find( '\n', start );
        if( end == std::string::npos ) {
            lines.push_back( text.substr( start ) );
            break;
        }
        lines.push_back( text.substr( start, end - start ) );
        start = end + 1;
    }
    return lines;
}

auto color_u32( const ImVec4 &color, const float alpha = 1.0f ) -> ImU32
{
    return ImGui::GetColorU32( ImVec4( color.x, color.y, color.z, color.w * alpha ) );
}

auto rect_from_points( const ImVec2 &min, const ImVec2 &max ) -> prompt::modal_rect
{
    return {
        .x = min.x,
        .y = min.y,
        .width = std::max( 0.0f, max.x - min.x ),
        .height = std::max( 0.0f, max.y - min.y ),
    };
}

void draw_dim_background()
{
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    // The scrim is a real full-screen window created after ui2::draw(), so it
    // covers the lower UI2 panels instead of sitting behind them on the
    // background draw list. The modal window itself is focused after this one.
    ImGui::SetNextWindowPos( ImVec2( 0.0f, 0.0f ), ImGuiCond_Always );
    ImGui::SetNextWindowSize( display, ImGuiCond_Always );
    ImGui::SetNextWindowFocus();
    ImGui::SetNextWindowBgAlpha( 0.0f );
    ImGui::PushStyleVar( ImGuiStyleVar_WindowPadding, ImVec2( 0.0f, 0.0f ) );
    ImGui::PushStyleVar( ImGuiStyleVar_WindowBorderSize, 0.0f );
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar |
                                   ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoCollapse |
                                   ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoScrollbar |
                                   ImGuiWindowFlags_NoScrollWithMouse |
                                   ImGuiWindowFlags_NoNav |
                                   ImGuiWindowFlags_NoInputs |
                                   ImGuiWindowFlags_NoFocusOnAppearing;
    if( ImGui::Begin( "##ui2_modal_scrim", nullptr, flags ) ) {
        ImGui::GetWindowDrawList()->AddRectFilled(
            ImVec2( 0.0f, 0.0f ), display, IM_COL32( 0, 0, 0, 120 ) );
    }
    ImGui::End();
    ImGui::PopStyleVar( 2 );
}

void draw_wrapped_plain_text( const std::string &text, const float max_alpha = 1.0f )
{
    ImGui::PushStyleColor( ImGuiCol_Text,
                           ImVec4( style::text.x, style::text.y, style::text.z,
                                   style::text.w * max_alpha ) );
    ImGui::PushTextWrapPos( ImGui::GetCursorPos().x +
                            std::max( 1.0f, ImGui::GetContentRegionAvail().x ) );
    for( const std::string &line : split_text_lines( text ) ) {
        if( line.empty() ) {
            ImGui::Spacing();
        } else {
            ImGui::TextUnformatted( line.c_str() );
        }
    }
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

/// Put a quit event back for the game loop. SDL3's SDL_PollEvent ends the
/// current poll cycle with an internal sentinel; consume that sentinel first so
/// the re-pushed quit is the next event the main loop sees instead of being
/// hidden behind the end-of-cycle marker.
void repush_quit_event( SDL_Event &quit_event )
{
    SDL_Event discard{};
    while( SDL_PollEvent( &discard ) ) {
    }
    SDL_PushEvent( &quit_event );
}

void pop_utf8_codepoint( std::string &text )
{
    if( text.empty() ) {
        return;
    }
    std::size_t at = text.size() - 1;
    while( at > 0 && ( static_cast<unsigned char>( text[at] ) & 0xC0 ) == 0x80 ) {
        --at;
    }
    text.erase( at );
}

auto runtime_ready() -> bool
{
    return cata_imgui::initialized() &&
           get_option<bool>( "IMGUI_PROTOTYPE" ) &&
           !cata_imgui::in_frame() &&
           !cata_imgui::legacy_popup_active();
}

// ---------------------------------------------------------------------------
// Confirm modal
// ---------------------------------------------------------------------------

struct confirm_state {
    prompt::confirm_request request;
    std::string title;
    std::string message;
    bool force_capital = false;
    bool focused_yes = false;
    bool pressed_yes = false;
    bool pressed_no = false;
    float mouse_x = -1.0f;
    float mouse_y = -1.0f;
    prompt::modal_rect yes_rect;
    prompt::modal_rect no_rect;
    std::optional<bool> result;
};

std::unique_ptr<confirm_state> g_confirm;

prompt::confirm_geometry_observer g_confirm_observer = nullptr;
menu::menu_geometry_observer g_menu_observer = nullptr;

void finish_confirm( confirm_state &state, const bool answer )
{
    if( !state.result.has_value() ) {
        state.result = answer;
    }
}

void handle_confirm_event( confirm_state &state, const SDL_Event &event )
{
    if( state.result.has_value() ) {
        return;
    }
    switch( event.type ) {
        case SDL_EVENT_KEY_DOWN: {
            if( event.key.repeat ) {
                return;
            }
            const int key = static_cast<int>( event.key.key );
            const bool upper = ( event.key.mod & ( SDL_KMOD_SHIFT | SDL_KMOD_CAPS ) ) != 0;
            if( key == SDLK_Y && ( !state.force_capital || upper ) ) {
                finish_confirm( state, true );
            } else if( key == SDLK_N && ( !state.force_capital || upper ) ) {
                finish_confirm( state, false );
            } else if( key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_RETURN2 ) {
                finish_confirm( state, state.focused_yes );
            } else if( key == SDLK_ESCAPE ) {
                finish_confirm( state, false );
            } else if( key == SDLK_TAB || key == SDLK_LEFT || key == SDLK_RIGHT ) {
                state.focused_yes = !state.focused_yes;
            }
            break;
        }
        case SDL_EVENT_MOUSE_MOTION:
            state.mouse_x = event.motion.x;
            state.mouse_y = event.motion.y;
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            if( event.button.button != SDL_BUTTON_LEFT ) {
                break;
            }
            state.mouse_x = event.button.x;
            state.mouse_y = event.button.y;
            state.pressed_yes = state.yes_rect.contains( event.button.x, event.button.y );
            state.pressed_no = state.no_rect.contains( event.button.x, event.button.y );
            break;
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if( event.button.button != SDL_BUTTON_LEFT ) {
                break;
            }
            state.mouse_x = event.button.x;
            state.mouse_y = event.button.y;
            if( state.pressed_yes && state.yes_rect.contains( event.button.x, event.button.y ) ) {
                finish_confirm( state, true );
            } else if( state.pressed_no &&
                       state.no_rect.contains( event.button.x, event.button.y ) ) {
                finish_confirm( state, false );
            }
            state.pressed_yes = false;
            state.pressed_no = false;
            break;
        default:
            break;
    }
}

void draw_modal_button( const char *label, const bool focused, const bool hovered,
                        const float width, const float height, prompt::modal_rect &out )
{
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::Dummy( ImVec2( width, height ) );
    out = { .x = pos.x, .y = pos.y, .width = width, .height = height };
    ImDrawList *const dl = ImGui::GetWindowDrawList();
    const ImVec2 end( pos.x + width, pos.y + height );
    const ImU32 bg = focused ? color_u32( style::active_bg ) :
                     hovered ? color_u32( style::hover_bg ) :
                     color_u32( ImVec4( 0.12f, 0.14f, 0.16f, 1.0f ) );
    const ImU32 border = focused ? color_u32( style::accent ) : color_u32( style::border );
    dl->AddRectFilled( pos, end, bg, 4.0f );
    dl->AddRect( pos, end, border, 4.0f, 0, focused ? 2.0f : 1.0f );
    const ImVec2 text_size = ImGui::CalcTextSize( label );
    const ImVec2 text_pos( pos.x + std::max( 0.0f, ( width - text_size.x ) * 0.5f ),
                           pos.y + std::max( 0.0f, ( height - text_size.y ) * 0.5f ) );
    dl->AddText( text_pos, color_u32( style::text ), label );
}

void draw_confirm( confirm_state &state )
{
    draw_dim_background();
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const float scale = std::max( 1.0f, ImGui::GetStyle().FontScaleMain );
    const float width = std::min( std::max( 320.0f * scale, display.x * 0.38f ),
                                  std::max( 1.0f, display.x - 24.0f ) );
    ImGui::SetNextWindowPos( ImVec2( display.x * 0.5f, display.y * 0.5f ),
                             ImGuiCond_Always, ImVec2( 0.5f, 0.5f ) );
    ImGui::SetNextWindowSizeConstraints( ImVec2( width, 0.0f ),
                                         ImVec2( width, std::max( 1.0f, display.y - 24.0f ) ) );
    ImGui::SetNextWindowBgAlpha( 0.98f );
    ImGui::SetNextWindowFocus();
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar |
                                   ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoCollapse |
                                   ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_AlwaysAutoResize;
    if( ImGui::Begin( "##ui2_confirm_modal", nullptr, flags ) ) {
        if( !state.title.empty() ) {
            ImGui::PushStyleColor( ImGuiCol_Text, style::accent );
            ImGui::TextUnformatted( state.title.c_str() );
            ImGui::PopStyleColor();
            ImGui::Separator();
        }
        if( !state.message.empty() ) {
            draw_wrapped_plain_text( state.message );
        }
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        const float button_width = 104.0f * scale;
        const float button_height = 32.0f * scale;
        const float gap = 12.0f * scale;
        const float avail = ImGui::GetContentRegionAvail().x;
        const float start = ImGui::GetCursorPosX() +
                            std::max( 0.0f, ( avail - button_width * 2.0f - gap ) * 0.5f );
        const bool hover_yes = state.yes_rect.contains( state.mouse_x, state.mouse_y );
        const bool hover_no = state.no_rect.contains( state.mouse_x, state.mouse_y );

        ImGui::SetCursorPosX( start );
        draw_modal_button( _( "是" ), state.focused_yes,
                           hover_yes || state.pressed_yes,
                           button_width, button_height, state.yes_rect );
        ImGui::SameLine( 0.0f, gap );
        draw_modal_button( _( "否" ), !state.focused_yes,
                           hover_no || state.pressed_no,
                           button_width, button_height, state.no_rect );

        if( g_confirm_observer != nullptr ) {
            g_confirm_observer( prompt::confirm_geometry{
                .yes_button = state.yes_rect,
                .no_button = state.no_rect,
            } );
        }
    }
    ImGui::End();
}

// ---------------------------------------------------------------------------
// Menu modal
// ---------------------------------------------------------------------------

struct drawn_menu_row {
    int display = 0;
    int source = -1;
    prompt::modal_rect bounds;
    bool enabled = true;
};

struct menu_state {
    uilist *menu = nullptr;
    std::string title;
    std::string text;
    std::string footer;
    std::string filter;
    std::string swallow_text;
    bool filter_mode = false;
    bool filtering = true;
    bool desc_enabled = false;
    bool hilight_disabled = false;
    bool allow_disabled = false;
    bool allow_cancel = true;
    std::vector<int> filtered;
    ui2::list::viewport view;
    float mouse_x = -1.0f;
    float mouse_y = -1.0f;
    int pressed_display = -1;
    int last_click_display = -1;
    std::uint64_t last_click_tick = 0;
    prompt::modal_rect window_rect;
    prompt::modal_rect filter_rect;
    std::vector<drawn_menu_row> drawn_rows;
    bool done = false;
    int result = UILIST_CANCEL;
    int last_key = 0;
};

std::unique_ptr<menu_state> g_menu;

auto is_modal_active_internal() -> bool
{
    return g_confirm != nullptr || g_menu != nullptr;
}

auto menu_page_size( const menu_state &state ) -> int
{
    return std::max( 1, state.view.maxitems );
}

auto menu_selected_source( const menu_state &state ) -> int
{
    return ui2::list::true_index( state.filtered, state.view.selected );
}

auto menu_source_enabled( const menu_state &state, const int display ) -> bool
{
    const int source = ui2::list::true_index( state.filtered, display );
    if( source < 0 || source >= static_cast<int>( state.menu->entries.size() ) ) {
        return false;
    }
    return state.menu->entries[static_cast<std::size_t>( source )].enabled ||
           state.allow_disabled;
}

auto menu_selectable_for_nav( const menu_state &state, const int display ) -> bool
{
    const int source = ui2::list::true_index( state.filtered, display );
    if( source < 0 || source >= static_cast<int>( state.menu->entries.size() ) ) {
        return false;
    }
    return state.menu->entries[static_cast<std::size_t>( source )].enabled ||
           state.hilight_disabled;
}

void sync_menu_selection( menu_state &state )
{
    if( state.filtered.empty() ) {
        state.view.selected = 0;
        state.view.start = 0;
        state.menu->selected = -1;
        state.menu->fselected = 0;
        return;
    }
    const int count = static_cast<int>( state.filtered.size() );
    const int page = menu_page_size( state );
    state.view.selected = std::clamp( state.view.selected, 0, count - 1 );
    state.view.start = ( state.view.selected / page ) * page;
    if( state.view.start >= count ) {
        state.view.start = ( ( count - 1 ) / page ) * page;
    }
    state.menu->fselected = state.view.selected;
    state.menu->selected = state.filtered[static_cast<std::size_t>( state.view.selected )];
}

void rebuild_menu_filter( menu_state &state, const bool preserve_selection )
{
    const int previous_source = preserve_selection ? menu_selected_source( state ) : -1;
    state.menu->set_filter( state.filter );
    state.filtered = state.menu->get_filtered();
    state.view.start = 0;
    state.view.selected = 0;
    state.pressed_display = -1;
    state.last_click_display = -1;
    state.last_click_tick = 0;
    if( preserve_selection && previous_source >= 0 ) {
        const auto found = std::find( state.filtered.begin(), state.filtered.end(),
                                      previous_source );
        if( found != state.filtered.end() ) {
            state.view.selected = static_cast<int>(
                                      std::distance( state.filtered.begin(), found ) );
        }
    }
    if( !state.filtered.empty() && !state.hilight_disabled &&
        !menu_selectable_for_nav( state, state.view.selected ) ) {
        for( int display = 0; display < static_cast<int>( state.filtered.size() ); ++display ) {
            if( menu_selectable_for_nav( state, display ) ) {
                state.view.selected = display;
                break;
            }
        }
    }
    sync_menu_selection( state );
}

void menu_move_selection( menu_state &state, const int delta )
{
    const int count = static_cast<int>( state.filtered.size() );
    if( count <= 0 ) {
        return;
    }
    int target = state.view.selected;
    for( int step = 0; step < count; ++step ) {
        target = ( ( target + delta ) % count + count ) % count;
        if( menu_selectable_for_nav( state, target ) ) {
            break;
        }
    }
    state.view.selected = target;
    sync_menu_selection( state );
}

void menu_move_page( menu_state &state, const bool forward )
{
    const int count = static_cast<int>( state.filtered.size() );
    if( count <= 0 ) {
        return;
    }
    const int page = menu_page_size( state );
    int target = 0;
    if( forward ) {
        if( state.view.start + page < count ) {
            target = state.view.start + page;
        } else {
            target = 0;
        }
    } else if( state.view.start > 0 ) {
        target = state.view.start - page;
    } else {
        target = ( ( count - 1 ) / page ) * page;
    }
    target = std::clamp( target, 0, count - 1 );
    if( !menu_selectable_for_nav( state, target ) ) {
        for( int step = 0; step < count; ++step ) {
            target = forward ? ( target + 1 ) % count : ( target - 1 + count ) % count;
            if( menu_selectable_for_nav( state, target ) ) {
                break;
            }
        }
    }
    state.view.selected = target;
    sync_menu_selection( state );
}

void menu_move_edge( menu_state &state, const bool first )
{
    const int count = static_cast<int>( state.filtered.size() );
    if( count <= 0 ) {
        return;
    }
    int target = first ? 0 : count - 1;
    if( !menu_selectable_for_nav( state, target ) ) {
        for( int step = 0; step < count; ++step ) {
            target = first ? ( target + 1 ) % count : ( target - 1 + count ) % count;
            if( menu_selectable_for_nav( state, target ) ) {
                break;
            }
        }
    }
    state.view.selected = target;
    sync_menu_selection( state );
}

auto menu_hotkey_display( const menu_state &state, const int key ) -> int
{
    if( key <= 0 || key >= 128 ) {
        return -1;
    }
    const auto matches_exact = [key]( const uilist_entry & entry ) {
        return entry.hotkey == key;
    };
    const auto matches_case_fold = [key]( const uilist_entry & entry ) {
        if( entry.hotkey <= 0 || entry.hotkey >= 128 ) {
            return false;
        }
        const auto lower = []( const int ch ) {
            return ch >= 'A' && ch <= 'Z' ? ch - 'A' + 'a' : ch;
        };
        return lower( entry.hotkey ) == lower( key );
    };
    int folded = -1;
    for( int display = 0; display < static_cast<int>( state.filtered.size() ); ++display ) {
        const int source = state.filtered[static_cast<std::size_t>( display )];
        const uilist_entry &entry = state.menu->entries[static_cast<std::size_t>( source )];
        if( matches_exact( entry ) ) {
            if( entry.enabled || state.allow_disabled ) {
                return display;
            }
            return -1;
        }
        if( folded < 0 && matches_case_fold( entry ) &&
            ( entry.enabled || state.allow_disabled ) ) {
            folded = display;
        }
    }
    return folded;
}

void finish_menu( menu_state &state, const int result, const int key )
{
    if( state.done ) {
        return;
    }
    state.done = true;
    state.result = result;
    state.last_key = key;
    if( state.menu != nullptr ) {
        state.menu->ret = result;
        state.menu->ret_act = result == UILIST_CANCEL ? "QUIT" : "CONFIRM";
        state.menu->keypress = key;
        sync_menu_selection( state );
    }
}

void confirm_menu_selection( menu_state &state, const int key )
{
    const int source = menu_selected_source( state );
    if( source < 0 || source >= static_cast<int>( state.menu->entries.size() ) ) {
        return;
    }
    const uilist_entry &entry = state.menu->entries[static_cast<std::size_t>( source )];
    if( entry.enabled || state.allow_disabled ) {
        finish_menu( state, entry.retval, key );
    }
}

void menu_select_display( menu_state &state, const int display )
{
    if( display < 0 || display >= static_cast<int>( state.filtered.size() ) ) {
        return;
    }
    state.view.selected = display;
    sync_menu_selection( state );
}

void update_menu_filter_text( menu_state &state, const std::string &text )
{
    if( !state.filtering ) {
        return;
    }
    state.filter = text;
    rebuild_menu_filter( state, false );
}

void append_menu_filter_text( menu_state &state, const char *text )
{
    if( !state.filter_mode || text == nullptr || text[0] == '\0' ) {
        return;
    }
    std::string added;
    for( const unsigned char ch : std::string( text ) ) {
        if( ch == '\r' || ch == '\n' || ch < 0x20 ) {
            continue;
        }
        added.push_back( static_cast<char>( ch ) );
    }
    if( !added.empty() ) {
        update_menu_filter_text( state, state.filter + added );
    }
}

void handle_menu_key( menu_state &state, const SDL_Event &event )
{
    if( state.done ) {
        return;
    }
    int key = static_cast<int>( event.key.key );
    if( ( event.key.mod & SDL_KMOD_SHIFT ) != 0 &&
        key >= static_cast<int>( SDLK_A ) && key <= static_cast<int>( SDLK_Z ) ) {
        key = key - static_cast<int>( SDLK_A ) + 'A';
    }
    state.last_key = key;
    if( event.key.repeat ) {
        const bool nav_repeat = key == SDLK_UP || key == SDLK_DOWN ||
                                key == SDLK_PAGEUP || key == SDLK_PAGEDOWN ||
                                key == SDLK_HOME || key == SDLK_END;
        if( !nav_repeat ) {
            return;
        }
    }

    if( state.filter_mode ) {
        if( key == SDLK_BACKSPACE ) {
            if( !state.filter.empty() ) {
                std::string next = state.filter;
                pop_utf8_codepoint( next );
                update_menu_filter_text( state, next );
            }
        } else if( key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_RETURN2 ) {
            state.filter_mode = false;
        } else if( key == SDLK_ESCAPE ) {
            state.filter_mode = false;
        } else if( key == SDLK_UP ) {
            menu_move_selection( state, -1 );
        } else if( key == SDLK_DOWN ) {
            menu_move_selection( state, 1 );
        } else if( key == SDLK_PAGEUP ) {
            menu_move_page( state, false );
        } else if( key == SDLK_PAGEDOWN ) {
            menu_move_page( state, true );
        } else if( key == SDLK_HOME ) {
            menu_move_edge( state, true );
        } else if( key == SDLK_END ) {
            menu_move_edge( state, false );
        }
        return;
    }

    if( key == SDLK_ESCAPE ) {
        if( state.allow_cancel ) {
            finish_menu( state, UILIST_CANCEL, key );
        }
    } else if( key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_RETURN2 ) {
        confirm_menu_selection( state, key );
    } else if( key == SDLK_UP ) {
        menu_move_selection( state, -1 );
    } else if( key == SDLK_DOWN ) {
        menu_move_selection( state, 1 );
    } else if( key == SDLK_PAGEUP ) {
        menu_move_page( state, false );
    } else if( key == SDLK_PAGEDOWN ) {
        menu_move_page( state, true );
    } else if( key == SDLK_HOME ) {
        menu_move_edge( state, true );
    } else if( key == SDLK_END ) {
        menu_move_edge( state, false );
    } else if( ( key == SDLK_SLASH || key == SDLK_PERIOD ) && state.filtering ) {
        state.filter_mode = true;
        state.swallow_text = key == SDLK_SLASH ? "/" : ".";
    } else {
        const int display = menu_hotkey_display( state, key );
        if( display >= 0 ) {
            const int source = state.filtered[static_cast<std::size_t>( display )];
            const uilist_entry &entry =
                state.menu->entries[static_cast<std::size_t>( source )];
            if( entry.enabled || state.allow_disabled ) {
                menu_select_display( state, display );
                finish_menu( state, entry.retval, key );
            }
        }
    }
}

auto find_drawn_menu_row( const menu_state &state, const float x, const float y )
-> const drawn_menu_row *
{
    const auto found = std::find_if( state.drawn_rows.begin(), state.drawn_rows.end(),
    [x, y]( const drawn_menu_row & row ) {
        return row.bounds.contains( x, y );
    } );
    return found != state.drawn_rows.end() ? &( *found ) : nullptr;
}

void handle_menu_mouse( menu_state &state, const SDL_Event &event )
{
    if( state.done ) {
        return;
    }
    switch( event.type ) {
        case SDL_EVENT_MOUSE_MOTION:
            state.mouse_x = event.motion.x;
            state.mouse_y = event.motion.y;
            break;
        case SDL_EVENT_MOUSE_WHEEL:
            if( event.wheel.y > 0.0f ) {
                menu_move_selection( state, -1 );
            } else if( event.wheel.y < 0.0f ) {
                menu_move_selection( state, 1 );
            }
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN: {
            if( event.button.button != SDL_BUTTON_LEFT ) {
                break;
            }
            state.mouse_x = event.button.x;
            state.mouse_y = event.button.y;
            state.pressed_display = -1;
            if( !state.window_rect.contains( event.button.x, event.button.y ) ) {
                if( state.allow_cancel ) {
                    finish_menu( state, UILIST_CANCEL, 0 );
                }
                break;
            }
            if( state.filter_rect.width > 0.0f && state.filtering &&
                state.filter_rect.contains( event.button.x, event.button.y ) ) {
                state.filter_mode = true;
                break;
            }
            if( const drawn_menu_row *const row =
                    find_drawn_menu_row( state, event.button.x, event.button.y ) ) {
                const int source = row->source;
                if( source >= 0 &&
                    source < static_cast<int>( state.menu->entries.size() ) ) {
                    const uilist_entry &entry =
                        state.menu->entries[static_cast<std::size_t>( source )];
                    if( entry.enabled || state.allow_disabled ) {
                        state.pressed_display = row->display;
                    }
                }
            }
            break;
        }
        case SDL_EVENT_MOUSE_BUTTON_UP: {
            if( event.button.button != SDL_BUTTON_LEFT ) {
                break;
            }
            state.mouse_x = event.button.x;
            state.mouse_y = event.button.y;
            const int pressed = state.pressed_display;
            state.pressed_display = -1;
            if( pressed < 0 ) {
                break;
            }
            const drawn_menu_row *const row =
                find_drawn_menu_row( state, event.button.x, event.button.y );
            if( row == nullptr || row->display != pressed ) {
                break;
            }
            const int source = row->source;
            if( source < 0 || source >= static_cast<int>( state.menu->entries.size() ) ) {
                break;
            }
            const uilist_entry &entry =
                state.menu->entries[static_cast<std::size_t>( source )];
            if( !( entry.enabled || state.allow_disabled ) ) {
                break;
            }
            const std::uint64_t now = SDL_GetTicks();
            const bool double_click = state.last_click_display == pressed &&
                                      state.last_click_tick != 0 &&
                                      now - state.last_click_tick <= 500;
            if( state.view.selected == pressed || double_click ) {
                menu_select_display( state, pressed );
                finish_menu( state, entry.retval, 0 );
            } else {
                menu_select_display( state, pressed );
                state.last_click_display = pressed;
                state.last_click_tick = now;
            }
            break;
        }
        default:
            break;
    }
}

void handle_menu_event( menu_state &state, const SDL_Event &event )
{
    if( state.done ) {
        return;
    }
    if( event.type == SDL_EVENT_TEXT_INPUT ) {
        if( state.filter_mode ) {
            const std::string typed = event.text.text != nullptr ? event.text.text : "";
            if( !state.swallow_text.empty() ) {
                const std::string swallowed = state.swallow_text;
                state.swallow_text.clear();
                if( typed == swallowed ) {
                    return;
                }
            }
            append_menu_filter_text( state, typed.c_str() );
        }
        return;
    }
    if( event.type == SDL_EVENT_KEY_DOWN ) {
        handle_menu_key( state, event );
        return;
    }
    if( event.type == SDL_EVENT_MOUSE_MOTION ||
        event.type == SDL_EVENT_MOUSE_WHEEL ||
        event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
        event.type == SDL_EVENT_MOUSE_BUTTON_UP ) {
        handle_menu_mouse( state, event );
    }
}

void draw_menu_row( menu_state &state, const int display, const int source,
                    const float row_height )
{
    const uilist_entry &entry = state.menu->entries[static_cast<std::size_t>( source )];
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float width = std::max( 1.0f, ImGui::GetContentRegionAvail().x );
    ImGui::Dummy( ImVec2( width, row_height ) );
    const prompt::modal_rect row_rect =
        rect_from_points( pos, ImVec2( pos.x + width, pos.y + row_height ) );
    state.drawn_rows.push_back( drawn_menu_row{
        .display = display,
        .source = source,
        .bounds = row_rect,
        .enabled = entry.enabled,
    } );

    const bool selected = display == state.view.selected;
    const bool enabled = entry.enabled || state.allow_disabled;
    const bool hovered = row_rect.contains( state.mouse_x, state.mouse_y ) &&
                         ( entry.enabled || state.hilight_disabled );
    ImDrawList *const dl = ImGui::GetWindowDrawList();
    const ImVec2 end( row_rect.x + row_rect.width, row_rect.y + row_rect.height );
    if( selected ) {
        dl->AddRectFilled( pos, end, color_u32( style::active_bg ), 3.0f );
        dl->AddRect( pos, end, color_u32( style::accent ), 3.0f, 0, 1.0f );
    } else if( hovered ) {
        dl->AddRectFilled( pos, end, color_u32( style::hover_bg ), 3.0f );
    }

    const float scale = std::max( 1.0f, ImGui::GetStyle().FontScaleMain );
    const float pad = 8.0f * scale;
    const float hotkey_width = 20.0f * scale;
    const ImU32 hotkey_color = entry.enabled ? color_u32( style::accent ) :
                               color_u32( style::text_dim );
    if( entry.hotkey >= 33 && entry.hotkey < 126 ) {
        const std::string hotkey( 1, static_cast<char>( entry.hotkey ) );
        dl->AddText( ImVec2( pos.x + pad, pos.y + ( row_height - ImGui::GetTextLineHeight() ) * 0.5f ),
                     hotkey_color, hotkey.c_str() );
    }

    const float name_x = pos.x + pad + hotkey_width;
    const float right_pad = pad + ( entry.ctxt.empty() ? 0.0f :
                                    ImGui::CalcTextSize( ui2::plain_text( entry.ctxt ).c_str() ).x +
                                    pad );
    dl->PushClipRect( ImVec2( name_x, pos.y ),
                      ImVec2( std::max( name_x, end.x - right_pad ), end.y ), true );
    const std::string plain = ui2::plain_text( entry.txt );
    const float text_y = pos.y + ( row_height - ImGui::GetTextLineHeight() ) * 0.5f;
    dl->AddText( ImVec2( name_x, text_y ),
                 color_u32( enabled ? style::text : style::text_dim ), plain.c_str() );
    dl->PopClipRect();

    if( !entry.ctxt.empty() ) {
        const std::string plain_ctxt = ui2::plain_text( entry.ctxt );
        const ImVec2 ctxt_size = ImGui::CalcTextSize( plain_ctxt.c_str() );
        const float ctxt_x = std::max( name_x, end.x - pad - ctxt_size.x );
        dl->AddText( ImVec2( ctxt_x, text_y ),
                     color_u32( enabled ? style::text_dim : style::text_dim ), plain_ctxt.c_str() );
    }
}

void draw_menu( menu_state &state )
{
    draw_dim_background();
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const float scale = std::max( 1.0f, ImGui::GetStyle().FontScaleMain );
    const float width = std::min( std::max( 360.0f * scale, display.x * 0.55f ),
                                  std::max( 1.0f, display.x - 24.0f ) );
    const float height = std::min( std::max( 260.0f * scale, display.y * 0.56f ),
                                   std::max( 1.0f, display.y - 24.0f ) );
    ImGui::SetNextWindowPos( ImVec2( std::max( 0.0f, ( display.x - width ) * 0.5f ),
                                     std::max( 0.0f, ( display.y - height ) * 0.5f ) ),
                             ImGuiCond_Always );
    ImGui::SetNextWindowSize( ImVec2( width, height ), ImGuiCond_Always );
    ImGui::SetNextWindowBgAlpha( 0.98f );
    ImGui::SetNextWindowFocus();
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar |
                                   ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoCollapse |
                                   ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoScrollbar |
                                   ImGuiWindowFlags_NoScrollWithMouse;
    state.drawn_rows.clear();
    state.window_rect = {};
    state.filter_rect = {};
    if( ImGui::Begin( "##ui2_menu_modal", nullptr, flags ) ) {
        state.window_rect = rect_from_points(
                                ImGui::GetWindowPos(),
                                ImVec2( ImGui::GetWindowPos().x + ImGui::GetWindowSize().x,
                                        ImGui::GetWindowPos().y + ImGui::GetWindowSize().y ) );
        if( !state.title.empty() ) {
            ImGui::PushStyleColor( ImGuiCol_Text, style::accent );
            ImGui::TextUnformatted( state.title.c_str() );
            ImGui::PopStyleColor();
            ImGui::Separator();
        }
        if( !state.text.empty() ) {
            draw_wrapped_plain_text( state.text );
            ImGui::Separator();
        }
        if( state.filtering ) {
            const ImVec2 box_pos = ImGui::GetCursorScreenPos();
            const float box_height = std::max( 24.0f, ImGui::GetFrameHeight() );
            const float box_width = std::max( 1.0f, ImGui::GetContentRegionAvail().x );
            ImGui::Dummy( ImVec2( box_width, box_height ) );
            state.filter_rect = rect_from_points(
                                    box_pos, ImVec2( box_pos.x + box_width, box_pos.y + box_height ) );
            ImDrawList *const dl = ImGui::GetWindowDrawList();
            const ImVec2 box_end( box_pos.x + box_width, box_pos.y + box_height );
            dl->AddRectFilled( box_pos, box_end,
                               color_u32( ImVec4( 0.09f, 0.11f, 0.13f, 1.0f ) ), 3.0f );
            dl->AddRect( box_pos, box_end,
                         color_u32( state.filter_mode ? style::accent : style::border ),
                         3.0f, 0, state.filter_mode ? 2.0f : 1.0f );
            const std::string shown = state.filter.empty() && !state.filter_mode ?
                                      _( "过滤选项…" ) : state.filter + ( state.filter_mode ? "_" : "" );
            const ImU32 text_color = state.filter.empty() && !state.filter_mode ?
                                     color_u32( style::text_dim ) : color_u32( style::text );
            dl->AddText( ImVec2( box_pos.x + 8.0f * scale,
                                 box_pos.y + ( box_height - ImGui::GetTextLineHeight() ) * 0.5f ),
                         text_color, shown.c_str() );
        }

        const float line_height = ImGui::GetTextLineHeightWithSpacing();
        const float row_height = std::max( 24.0f * scale, line_height + 4.0f * scale );
        const float hint_height = line_height;
        const float spacing = ImGui::GetStyle().ItemSpacing.y;
        const float pad_y = ImGui::GetStyle().WindowPadding.y;
        const float desc_reserve =
            ( state.desc_enabled || !state.footer.empty() ) ?
            line_height * 3.0f + spacing * 2.0f : 0.0f;
        const float window_bottom = state.window_rect.y + state.window_rect.height;
        const float available_rows = window_bottom - ImGui::GetCursorScreenPos().y -
                                     pad_y - hint_height - desc_reserve - spacing * 2.0f;
        const int rows_per_page =
            std::max( 1, static_cast<int>( std::floor( available_rows / row_height ) ) );
        state.view.maxitems = rows_per_page;
        if( !state.filtered.empty() ) {
            const int count = static_cast<int>( state.filtered.size() );
            state.view.selected = std::clamp( state.view.selected, 0, count - 1 );
            state.view.start = ( state.view.selected / rows_per_page ) * rows_per_page;
            if( state.view.start >= count ) {
                state.view.start = ( ( count - 1 ) / rows_per_page ) * rows_per_page;
            }
        }

        if( state.filtered.empty() ) {
            const std::string empty_label = _( "无匹配项" );
            const ImVec2 label_size = ImGui::CalcTextSize( empty_label.c_str() );
            const ImVec2 area_pos = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddText(
                ImVec2( area_pos.x + std::max( 0.0f, ( width - label_size.x ) * 0.5f ),
                        area_pos.y + row_height ),
                color_u32( style::text_dim ), empty_label.c_str() );
            ImGui::Dummy( ImVec2( 0.0f, row_height * 2.0f ) );
        } else {
            const int count = static_cast<int>( state.filtered.size() );
            const int end = std::min( count, state.view.start + rows_per_page );
            for( int display = state.view.start; display < end; ++display ) {
                draw_menu_row( state, display,
                               state.filtered[static_cast<std::size_t>( display )],
                               row_height );
            }
        }

        const std::string selected_desc = [&]() -> std::string {
            if( !state.footer.empty() ) {
                return state.footer;
            }
            if( !state.desc_enabled ) {
                return {};
            }
            const int source = menu_selected_source( state );
            if( source < 0 || source >= static_cast<int>( state.menu->entries.size() ) ) {
                return {};
            }
            return ui2::plain_text(
                       state.menu->entries[static_cast<std::size_t>( source )].desc );
        }();
        if( !selected_desc.empty() ) {
            const float desc_y = ImGui::GetWindowHeight() - pad_y - hint_height -
                                 desc_reserve + spacing;
            ImGui::SetCursorPosY( desc_y );
            ImGui::Separator();
            ImGui::PushStyleColor( ImGuiCol_Text, style::text_dim );
            ImGui::PushTextWrapPos( ImGui::GetCursorPos().x +
                                    std::max( 1.0f, ImGui::GetContentRegionAvail().x ) );
            int lines = 0;
            for( const std::string &line : split_text_lines( selected_desc ) ) {
                if( lines >= 3 ) {
                    break;
                }
                ImGui::TextUnformatted( line.empty() ? " " : line.c_str() );
                ++lines;
            }
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
        }
        ImGui::SetCursorPosY( ImGui::GetWindowHeight() - pad_y - hint_height );
        ImGui::TextDisabled( "%s", "↑/↓ PgUp/PgDn Home/End  Enter  Esc  /" );

        if( g_menu_observer != nullptr ) {
            menu::menu_geometry geometry;
            geometry.window = state.window_rect;
            geometry.rows.reserve( state.drawn_rows.size() );
            for( const drawn_menu_row &row : state.drawn_rows ) {
                const std::string row_text =
                    row.source >= 0 &&
                    row.source < static_cast<int>( state.menu->entries.size() ) ?
                    ui2::plain_text(
                        state.menu->entries[static_cast<std::size_t>( row.source )].txt ) : "";
                geometry.rows.push_back( menu::row_geometry{
                    .display = row.display,
                    .source = row.source,
                    .bounds = row.bounds,
                    .enabled = row.enabled,
                    .text = row_text,
                } );
            }
            g_menu_observer( geometry );
        }
    }
    ImGui::End();
}

auto normalize_menu_entries( uilist &menu ) -> void
{
    constexpr std::string_view default_hotkeys =
        "1234567890abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
    bool used[128] = {};
    for( const uilist_entry &entry : menu.entries ) {
        if( entry.enabled && entry.hotkey > 0 && entry.hotkey < 128 ) {
            used[entry.hotkey] = true;
        }
    }
    std::size_t next_hotkey = 0;
    for( std::size_t i = 0; i < menu.entries.size(); ++i ) {
        uilist_entry &entry = menu.entries[i];
        if( !entry.enabled ) {
            continue;
        }
        if( entry.retval == -1 ) {
            entry.retval = static_cast<int>( i );
        }
        if( entry.hotkey != MENU_AUTOASSIGN ) {
            continue;
        }
        if( i >= 100 ) {
            continue;
        }
        while( next_hotkey < default_hotkeys.size() ) {
            const unsigned char candidate =
                static_cast<unsigned char>( default_hotkeys[next_hotkey] );
            if( !used[candidate] ) {
                entry.hotkey = static_cast<int>( candidate );
                used[candidate] = true;
                ++next_hotkey;
                break;
            }
            ++next_hotkey;
        }
    }
}

auto build_menu_state( uilist &menu ) -> std::unique_ptr<menu_state>
{
    auto state = std::make_unique<menu_state>();
    state->menu = &menu;
    state->title = ui2::plain_text( menu.title );
    state->text = ui2::plain_text( menu.text );
    state->footer = ui2::plain_text( menu.footer_text );
    state->filter = menu.get_filter();
    state->filtering = menu.filtering;
    state->desc_enabled = menu.desc_enabled;
    state->hilight_disabled = menu.hilight_disabled;
    state->allow_disabled = menu.allow_disabled;
    state->allow_cancel = menu.allow_cancel;
    state->view.maxitems = 8;
    normalize_menu_entries( menu );
    menu.set_filter( state->filter );
    state->filtered = menu.get_filtered();
    state->view.selected = 0;
    const auto initial = std::find( state->filtered.begin(), state->filtered.end(),
                                    menu.selected );
    if( initial != state->filtered.end() ) {
        state->view.selected = static_cast<int>(
                                   std::distance( state->filtered.begin(), initial ) );
    }
    if( !state->filtered.empty() && !state->hilight_disabled &&
        !menu_selectable_for_nav( *state, state->view.selected ) ) {
        for( int display = 0; display < static_cast<int>( state->filtered.size() ); ++display ) {
            if( menu_selectable_for_nav( *state, display ) ) {
                state->view.selected = display;
                break;
            }
        }
    }
    sync_menu_selection( *state );
    return state;
}

auto modal_event_is_input( const SDL_Event &event ) -> bool
{
    switch( event.type ) {
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
        case SDL_EVENT_TEXT_INPUT:
        case SDL_EVENT_TEXT_EDITING:
        case SDL_EVENT_MOUSE_MOTION:
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
        case SDL_EVENT_MOUSE_WHEEL:
            return true;
        default:
            return false;
    }
}

} // namespace

namespace prompt
{

auto should_use_ui2_confirm() -> bool
{
    return runtime_ready() && !test_mode && !is_modal_active_internal();
}

auto confirm_yn( const confirm_request &request ) -> bool
{
    if( is_modal_active_internal() || !runtime_ready() ) {
        return false;
    }
    auto state = std::make_unique<confirm_state>();
    state->request = request;
    state->title = clean_prompt_text( request.title.empty() ? _( "确认" ) : request.title );
    state->message = clean_prompt_text( request.message );
    state->force_capital = get_option<bool>( "FORCE_CAPITAL_YN" );
    state->focused_yes = request.default_yes;
    g_confirm = std::move( state );

    cata_imgui::begin_modal_overlay();
    bool quit_requested = false;
    SDL_Event quit_event{};
    while( !g_confirm->result.has_value() ) {
        bool processed_event = false;
        SDL_Event event;
        while( SDL_PollEvent( &event ) ) {
            if( event.type == SDL_EVENT_QUIT ) {
                quit_event = event;
                quit_requested = true;
                finish_confirm( *g_confirm, false );
                break;
            }
            processed_event = true;
            cata_imgui::process_event( event );
        }
        if( quit_requested ) {
            break;
        }
        if( g_confirm->result.has_value() ) {
            while( SDL_PollEvent( &event ) ) {
                if( event.type == SDL_EVENT_QUIT ) {
                    quit_event = event;
                    quit_requested = true;
                    break;
                }
                cata_imgui::process_event( event );
            }
            break;
        }
        cata_imgui::pump_modal_frame();
        if( !processed_event ) {
            SDL_Delay( 8 );
        }
    }
    const bool result = g_confirm->result.value_or( false );
    g_confirm.reset();
    cata_imgui::end_modal_overlay();
    if( quit_requested ) {
        repush_quit_event( quit_event );
    }
    return result;
}

void set_confirm_geometry_observer_for_test( confirm_geometry_observer observer )
{
    g_confirm_observer = observer;
}

auto is_modal_active() -> bool
{
    return is_modal_active_internal();
}

auto wants_text_input() -> bool
{
    return g_menu != nullptr && g_menu->filter_mode && g_menu->filtering;
}

void draw()
{
    if( g_confirm != nullptr ) {
        draw_confirm( *g_confirm );
    } else if( g_menu != nullptr ) {
        draw_menu( *g_menu );
    }
}

void handle_sdl_event( const SDL_Event &event )
{
    if( !modal_event_is_input( event ) ) {
        return;
    }
    if( g_confirm != nullptr ) {
        handle_confirm_event( *g_confirm, event );
    } else if( g_menu != nullptr ) {
        handle_menu_event( *g_menu, event );
    }
}

} // namespace prompt

namespace menu
{

auto should_use_ui2_menu( const uilist &menu, const run_options &opts ) -> bool
{
    if( !runtime_ready() || test_mode || prompt::is_modal_active() ) {
        return false;
    }
    if( !opts.loop || opts.timeout >= 0 ) {
        return false;
    }
    // A custom callback can paint on the main game canvas, follow map
    // selection, or handle its own keys. Never replace those with the generic
    // modal; the legacy ASCII loop remains the source of truth for them.
    if( menu.callback != nullptr ) {
        return false;
    }
    if( menu.allow_anykey || menu.allow_additional ) {
        return false;
    }
    if( menu.entries.empty() ) {
        return false;
    }
    const auto custom_draw = std::ranges::any_of( menu.entries,
    []( const uilist_entry & entry ) {
        return entry.extratxt.sym != 0 || !entry.extratxt.txt.empty();
    } );
    if( custom_draw ) {
        return false;
    }
    return true;
}

auto run_uilist( uilist &menu, const run_options &opts ) -> int
{
    if( !should_use_ui2_menu( menu, opts ) ) {
        menu.ret = UILIST_ERROR;
        return UILIST_ERROR;
    }
    g_menu = build_menu_state( menu );
    cata_imgui::begin_modal_overlay();
    bool quit_requested = false;
    SDL_Event quit_event{};
    while( !g_menu->done ) {
        bool processed_event = false;
        SDL_Event event;
        while( SDL_PollEvent( &event ) ) {
            if( event.type == SDL_EVENT_QUIT ) {
                quit_event = event;
                quit_requested = true;
                finish_menu( *g_menu, UILIST_CANCEL, 0 );
                break;
            }
            processed_event = true;
            cata_imgui::process_event( event );
        }
        if( quit_requested ) {
            break;
        }
        if( g_menu->done ) {
            while( SDL_PollEvent( &event ) ) {
                if( event.type == SDL_EVENT_QUIT ) {
                    quit_event = event;
                    quit_requested = true;
                    break;
                }
                cata_imgui::process_event( event );
            }
            break;
        }
        cata_imgui::pump_modal_frame();
        if( !processed_event ) {
            SDL_Delay( 8 );
        }
    }
    const int result = g_menu->result;
    g_menu.reset();
    cata_imgui::end_modal_overlay();
    if( quit_requested ) {
        repush_quit_event( quit_event );
    }
    return result;
}

void set_menu_geometry_observer_for_test( menu_geometry_observer observer )
{
    g_menu_observer = observer;
}

} // namespace menu
} // namespace ui2

#endif // TILES
