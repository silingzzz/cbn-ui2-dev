#if defined( TILES )

#include <imgui.h>
#include <imgui_internal.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_mouse.h>

#include "cata_imgui_ui2_overmap.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <optional>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

#include "cata_imgui.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_layout.h"
#include "cata_imgui_ui2_style.h"
#include "options.h"
#include "translations.h"

namespace
{

constexpr const char *k_context_popup_id = "##overmap_context_menu";
constexpr const char *k_help_popup_suffix = "##overmap_keys";

int g_session_depth = 0;
int g_suspend_depth = 0;
bool g_can_zoom = false;

ui2::omap::click_tracker g_click_tracker;
ui2::omap::pending_request g_pending;

bool g_context_requested = false;
bool g_context_close_requested = false;
bool g_context_open = false;
bool g_context_sdl_key_seen = false;
bool g_context_sdl_event_driven = false;
int g_context_cursor = -1;
ImVec2 g_context_pos( 0.0f, 0.0f );
ImGuiID g_context_popup_id = 0;
ui2::omap::tile_context_facts g_context_facts;
std::vector<ui2::omap::context_menu_item> g_context_items;
ui2::omap::context_menu_state g_context_state;

bool g_help_open = false;
bool g_help_open_requested = false;
bool g_help_close_requested = false;
ImGuiID g_help_popup_id = 0;

bool g_swallow_mouse_up[8] = {};
ui2::omap::overlay_layout g_layout;
std::string g_keybar_shown;

auto popup_open_by_id( ImGuiID id ) -> bool
{
    return id != 0 && ImGui::GetCurrentContext() != nullptr &&
           ImGui::IsPopupOpen( id, ImGuiPopupFlags_AnyPopupLevel );
}

auto help_layer_open() -> bool
{
    return !g_help_close_requested &&
           ( g_help_open || g_help_open_requested || popup_open_by_id( g_help_popup_id ) );
}

auto context_menu_active() -> bool
{
    return !g_context_close_requested &&
           ( g_context_open || g_context_requested || popup_open_by_id( g_context_popup_id ) );
}

auto clear_context_menu_state() -> void
{
    g_context_requested = false;
    g_context_close_requested = false;
    g_context_open = false;
    g_context_sdl_key_seen = false;
    g_context_sdl_event_driven = false;
    g_context_cursor = -1;
    g_context_popup_id = 0;
    g_context_items.clear();
    g_context_state = {};
}

auto clear_help_state() -> void
{
    g_help_open = false;
    g_help_open_requested = false;
    g_help_close_requested = false;
    g_help_popup_id = 0;
}

auto close_live_popups() -> void
{
    if( ImGui::GetCurrentContext() == nullptr ) {
        return;
    }
    const auto ctx_open = popup_open_by_id( g_context_popup_id );
    const auto help_open = popup_open_by_id( g_help_popup_id );
    if( ctx_open || help_open ) {
        ImGui::ClosePopupToLevel( 0, true );
    }
}

auto rect_from_last_item() -> ui2::omap::layout_rect
{
    const auto min = ImGui::GetItemRectMin();
    const auto max = ImGui::GetItemRectMax();
    return {
        .x = min.x,
        .y = min.y,
        .width = std::max( 0.0f, max.x - min.x ),
        .height = std::max( 0.0f, max.y - min.y ),
    };
}

auto normalize_key( int sdl_key ) -> int
{
    if( sdl_key >= 'A' && sdl_key <= 'Z' ) {
        return std::tolower( sdl_key );
    }
    return sdl_key;
}

auto context_from_state() -> ui2::omap::keybar_context
{
    return {
        .context_menu_open = context_menu_active(),
        .help_open = help_layer_open(),
        .can_zoom = g_can_zoom,
    };
}

auto bar_action_for( const ui2::omap::key_entry &entry,
                     const ui2::omap::keybar_context &context ) -> std::string
{
    if( entry.id == ui2::omap::key_id::dismiss ) {
        if( context.help_open ) {
            return _( "关闭键位表" );
        }
        if( context.context_menu_open ) {
            return _( "关闭菜单" );
        }
        return _( "关闭大地图" );
    }
    if( entry.id == ui2::omap::key_id::mouse_wheel ) {
        return context.can_zoom ? _( "缩放/Shift切层" ) : _( "切换Z层" );
    }
    return entry.bar_action.empty() ? entry.action : entry.bar_action;
}

auto queue_request( ui2::omap::context_action action,
                    const tripoint_abs_omt &target ) -> void
{
    g_pending = { .action = action, .target = target };
}

auto first_enabled_menu_slot( const std::vector<ui2::omap::context_menu_item> &items ) -> int
{
    for( std::size_t i = 0; i < items.size(); ++i ) {
        if( items[i].enabled ) {
            return static_cast<int>( i );
        }
    }
    return static_cast<int>( items.size() );
}

auto move_menu_cursor( const std::vector<ui2::omap::context_menu_item> &items,
                       int delta ) -> void
{
    const auto total = static_cast<int>( items.size() ) + 1;
    if( total <= 0 ) {
        g_context_cursor = -1;
        return;
    }
    if( g_context_cursor < 0 || g_context_cursor >= total ) {
        g_context_cursor = first_enabled_menu_slot( items );
        return;
    }
    auto next = g_context_cursor;
    for( auto step = 0; step < total; ++step ) {
        next = ( next + delta + total ) % total;
        if( next == static_cast<int>( items.size() ) ||
            items[static_cast<std::size_t>( next )].enabled ) {
            g_context_cursor = next;
            return;
        }
    }
}

auto activate_menu_cursor( const std::vector<ui2::omap::context_menu_item> &items ) -> void
{
    const auto total = static_cast<int>( items.size() ) + 1;
    auto cursor = g_context_cursor;
    if( cursor < 0 || cursor >= total ) {
        cursor = first_enabled_menu_slot( items );
    }
    if( cursor >= 0 && cursor < static_cast<int>( items.size() ) &&
        items[static_cast<std::size_t>( cursor )].enabled ) {
        queue_request( items[static_cast<std::size_t>( cursor )].action, g_context_facts.target );
    }
    g_context_open = false;
    g_context_requested = false;
    g_context_close_requested = popup_open_by_id( g_context_popup_id );
    g_context_sdl_event_driven = false;
    g_context_cursor = -1;
    cata_imgui::sync_text_input_to_owner();
}

auto draw_keybar( const ImVec2 &display ) -> void
{
    g_keybar_shown.clear();
    g_layout.keybar = {};
    g_layout.help_button = {};

    if( !get_option<bool>( "UI2_KEYBAR" ) || display.x <= 0.0f || display.y <= 0.0f ) {
        return;
    }

    const auto context = context_from_state();
    const auto text = ui2::omap::keybar_text( context );
    const auto &style = ImGui::GetStyle();
    const auto margin = ui2::layout::panel_margin;
    const auto bar_width = std::max( 1.0f, display.x - margin * 2.0f );
    const auto button_label = std::string( _( "F1 键位表" ) ) + "##overmap_keybar_f1";
    const auto button_width = ImGui::CalcTextSize( _( "F1 键位表" ) ).x +
                              style.FramePadding.x * 2.0f + 8.0f;
    const auto text_avail = std::max( 1.0f, bar_width - button_width -
                                      style.WindowPadding.x * 2.0f - style.ItemSpacing.x * 2.0f );
    const auto text_height = ImGui::CalcTextSize( text.c_str(), nullptr, false, text_avail ).y;
    const auto bar_height = std::max( ImGui::GetFrameHeight(), text_height ) +
                            style.WindowPadding.y * 2.0f + 2.0f;
    const auto pos_y = std::max( margin, display.y - bar_height - margin );

    ImGui::SetNextWindowPos( ImVec2( margin, pos_y ), ImGuiCond_Always );
    ImGui::SetNextWindowSize( ImVec2( bar_width, bar_height ), ImGuiCond_Always );
    ImGui::SetNextWindowBgAlpha( 0.90f );
    const auto flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                       ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar |
                       ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNav |
                       ImGuiWindowFlags_NoFocusOnAppearing;

    if( ImGui::Begin( "##overmap_keybar", nullptr, flags ) ) {
        const auto win_pos = ImGui::GetWindowPos();
        const auto win_size = ImGui::GetWindowSize();
        g_layout.keybar = {
            .x = win_pos.x,
            .y = win_pos.y,
            .width = win_size.x,
            .height = win_size.y,
        };
        g_keybar_shown = text;

        ImGui::PushTextWrapPos( ImGui::GetCursorPos().x + text_avail );
        ImGui::TextColored( ui2::style::text, "%s", g_keybar_shown.c_str() );
        ImGui::PopTextWrapPos();

        ImGui::SameLine( std::max( style.WindowPadding.x,
                                   win_size.x - button_width - style.WindowPadding.x ) );
        if( ImGui::SmallButton( button_label.c_str() ) ) {
            ui2::omap::set_help_open( !help_layer_open() );
        }
        g_layout.help_button = rect_from_last_item();
    }
    ImGui::End();
}

auto draw_key_table( const ImVec2 &display ) -> void
{
    g_layout.help_modal = {};
    const auto help_title = std::string( _( "大地图键位表" ) ) + k_help_popup_suffix;
    if( g_help_open && g_help_open_requested ) {
        g_help_popup_id = ImGui::GetID( help_title.c_str() );
        ImGui::OpenPopup( help_title.c_str() );
        g_help_open_requested = false;
    }
    if( help_layer_open() || g_help_close_requested ) {
        const auto placement = ui2::layout::centered_panel_placement( {
            .display = display,
            .size = ui2::layout::key_table_size( display, ImGui::GetStyle().FontScaleMain ),
        } );
        ImGui::SetNextWindowPos( placement.pos, ImGuiCond_Always );
        ImGui::SetNextWindowSize( placement.size, ImGuiCond_Always );
        if( ImGui::BeginPopupModal( help_title.c_str(), nullptr,
                                    ImGuiWindowFlags_NoSavedSettings |
                                    ImGuiWindowFlags_NoMove |
                                    ImGuiWindowFlags_NoResize ) ) {
            const auto win_pos = ImGui::GetWindowPos();
            const auto win_size = ImGui::GetWindowSize();
            g_layout.help_modal = {
                .x = win_pos.x,
                .y = win_pos.y,
                .width = win_size.x,
                .height = win_size.y,
            };

            ImGui::TextDisabled( "%s", _( "键位表 · F1 / Esc 关闭，保持大地图光标不变" ) );
            const std::array<std::pair<ui2::omap::key_group, const char *>, 5> groups = { {
                { ui2::omap::key_group::mouse, _( "鼠标交互" ) },
                { ui2::omap::key_group::nav, _( "地图导航" ) },
                { ui2::omap::key_group::notes, _( "笔记与标记" ) },
                { ui2::omap::key_group::menu, _( "右键菜单" ) },
                { ui2::omap::key_group::panel, _( "界面" ) },
            } };
            const auto entries = ui2::omap::key_table_entries();
            if( ImGui::BeginChild( "##overmap_keytable_body",
                                   ImVec2( 0.0f, -ui2::layout::key_table_footer_height( 1, 1 ) ),
                                   false ) ) {
                for( const auto &[group, title] : groups ) {
                    ImGui::Spacing();
                    ImGui::SeparatorText( title );
                    for( const auto &entry : entries ) {
                        if( entry.id != ui2::omap::key_id::all_bindings && entry.group == group ) {
                            ImGui::Text( "%s —— %s", entry.label.c_str(), entry.action.c_str() );
                        }
                    }
                }
            }
            ImGui::EndChild();

            ImGui::Separator();
            ImGui::TextDisabled( "%s", _( "关闭后大地图光标位置保持不变。" ) );
            const auto footer = ui2::omap::key_table_all_bindings();
            const auto footer_button = footer.action + "##overmap_all_bindings";
            if( ImGui::Button( footer_button.c_str() ) ) {
                ui2::omap::activate_key_table_all_bindings();
            }
            ImGui::SameLine();
            ImGui::TextDisabled( "%s", footer.hint.c_str() );

            if( g_help_close_requested ) {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    }
    g_help_close_requested = false;
    if( g_help_popup_id != 0 && !popup_open_by_id( g_help_popup_id ) ) {
        g_help_open = false;
        g_help_open_requested = false;
        g_help_popup_id = 0;
    }
}

auto draw_context_menu( bool sdl_menu_key_this_frame ) -> void
{
    g_context_state = {};
    g_layout.context_menu = {};

    const auto just_opened = g_context_requested;
    if( g_context_requested ) {
        g_context_requested = false;
        g_context_close_requested = false;
        g_context_popup_id = ImGui::GetID( k_context_popup_id );
        ImGui::OpenPopup( k_context_popup_id );
        g_context_open = true;
    }
    if( !g_context_open && !g_context_close_requested && !popup_open_by_id( g_context_popup_id ) ) {
        return;
    }

    if( !just_opened && !sdl_menu_key_this_frame && !g_context_sdl_event_driven &&
        !g_context_close_requested ) {
        if( ImGui::IsKeyPressed( ImGuiKey_Escape, false ) ) {
            g_context_close_requested = true;
        } else if( ImGui::IsKeyPressed( ImGuiKey_UpArrow, false ) ||
                   ImGui::IsKeyPressed( ImGuiKey_Keypad8, false ) ) {
            move_menu_cursor( g_context_items, -1 );
        } else if( ImGui::IsKeyPressed( ImGuiKey_DownArrow, false ) ||
                   ImGui::IsKeyPressed( ImGuiKey_Keypad2, false ) ) {
            move_menu_cursor( g_context_items, 1 );
        } else if( ImGui::IsKeyPressed( ImGuiKey_Enter, false ) ||
                   ImGui::IsKeyPressed( ImGuiKey_KeypadEnter, false ) ) {
            activate_menu_cursor( g_context_items );
        }
    }

    const auto *header_label = _( "大地图动作" );
    const auto *cancel_label = _( "取消" );
    const auto &menu_style = ImGui::GetStyle();
    auto text_width = std::max( ImGui::CalcTextSize( header_label ).x,
                                ImGui::CalcTextSize( cancel_label ).x );
    for( const auto &item : g_context_items ) {
        text_width = std::max( text_width, ImGui::CalcTextSize( item.label.c_str() ).x );
    }
    const auto estimate = ImVec2(
        text_width + menu_style.FramePadding.x * 2.0f + menu_style.WindowPadding.x * 2.0f + 72.0f,
        ( static_cast<float>( g_context_items.size() ) + 2.0f ) *
        ( ImGui::GetTextLineHeightWithSpacing() + 4.0f ) +
        menu_style.WindowPadding.y * 2.0f + 36.0f );
    const auto display = ImGui::GetIO().DisplaySize;
    auto menu_pos = g_context_pos;
    if( menu_pos.x + estimate.x > display.x ) {
        menu_pos.x = g_context_pos.x - estimate.x;
    }
    if( menu_pos.y + estimate.y > display.y ) {
        menu_pos.y = g_context_pos.y - estimate.y;
    }
    const auto margin = ui2::layout::panel_margin;
    const auto max_x = std::max( margin, display.x - estimate.x - margin );
    const auto max_y = std::max( margin, display.y - estimate.y - margin );
    menu_pos.x = std::clamp( menu_pos.x, margin, max_x );
    menu_pos.y = std::clamp( menu_pos.y, margin, max_y );
    ImGui::SetNextWindowPos( menu_pos, ImGuiCond_Always );

    if( !ImGui::BeginPopup( k_context_popup_id, ImGuiWindowFlags_NoNavInputs ) ) {
        g_context_open = false;
        g_context_close_requested = false;
        g_context_cursor = -1;
        g_context_popup_id = 0;
        return;
    }

    g_context_open = true;
    g_context_state.valid = true;
    g_context_state.open = true;
    g_context_state.target = g_context_facts.target;
    const auto win_pos = ImGui::GetWindowPos();
    const auto win_size = ImGui::GetWindowSize();
    g_context_state.window = {
        .x = win_pos.x,
        .y = win_pos.y,
        .width = win_size.x,
        .height = win_size.y,
    };
    g_layout.context_menu = g_context_state.window;

    if( g_context_cursor < 0 || g_context_cursor > static_cast<int>( g_context_items.size() ) ) {
        g_context_cursor = first_enabled_menu_slot( g_context_items );
    }

    ImGui::TextDisabled( "%s", header_label );
    ImGui::Separator();

    auto close_now = g_context_close_requested;
    for( std::size_t index = 0; index < g_context_items.size(); ++index ) {
        const auto &item = g_context_items[index];
        ImGui::BeginDisabled( !item.enabled );
        const auto menu_label = item.label + "###overmap_ctx_" + item.action_id;
        const auto chosen = ImGui::MenuItem( menu_label.c_str(), item.key_label.c_str() );
        if( !item.enabled && !item.reason.empty() &&
            ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) ) {
            ImGui::SetTooltip( "%s", item.reason.c_str() );
        }
        ImGui::EndDisabled();

        const auto item_rect = rect_from_last_item();
        g_context_state.items.push_back( {
            .action = item.action,
            .action_id = item.action_id,
            .label = item.label,
            .key_label = item.key_label,
            .enabled = item.enabled,
            .reason = item.reason,
            .rect = item_rect,
        } );
        if( g_context_cursor == static_cast<int>( index ) ) {
            const auto fill_col = ImVec4( ui2::style::accent.x, ui2::style::accent.y,
                                          ui2::style::accent.z, 0.22f );
            auto *draw_list = ImGui::GetWindowDrawList();
            draw_list->AddRectFilled(
                ImVec2( item_rect.x, item_rect.y ),
                ImVec2( item_rect.x + item_rect.width, item_rect.y + item_rect.height ),
                ImGui::GetColorU32( fill_col ), 2.0f );
            draw_list->AddRect(
                ImVec2( item_rect.x, item_rect.y ),
                ImVec2( item_rect.x + item_rect.width, item_rect.y + item_rect.height ),
                ImGui::GetColorU32( ui2::style::accent ), 2.0f, 0, 1.5f );
        }
        if( chosen && !close_now && item.enabled ) {
            queue_request( item.action, g_context_facts.target );
            close_now = true;
        }
    }

    ImGui::Separator();
    const auto cancel_chosen = ImGui::MenuItem( cancel_label, "Esc" );
    const auto cancel_rect = rect_from_last_item();
    g_context_state.cancel_visible = true;
    g_context_state.cancel_rect = cancel_rect;
    if( g_context_cursor == static_cast<int>( g_context_items.size() ) ) {
        const auto fill_col = ImVec4( ui2::style::accent.x, ui2::style::accent.y,
                                      ui2::style::accent.z, 0.22f );
        auto *draw_list = ImGui::GetWindowDrawList();
        draw_list->AddRectFilled(
            ImVec2( cancel_rect.x, cancel_rect.y ),
            ImVec2( cancel_rect.x + cancel_rect.width, cancel_rect.y + cancel_rect.height ),
            ImGui::GetColorU32( fill_col ), 2.0f );
        draw_list->AddRect(
            ImVec2( cancel_rect.x, cancel_rect.y ),
            ImVec2( cancel_rect.x + cancel_rect.width, cancel_rect.y + cancel_rect.height ),
            ImGui::GetColorU32( ui2::style::accent ), 2.0f, 0, 1.5f );
    }
    g_context_state.cursor = g_context_cursor;

    if( cancel_chosen || close_now ) {
        ImGui::CloseCurrentPopup();
        g_context_open = false;
        g_context_close_requested = false;
        g_context_sdl_event_driven = false;
        g_context_cursor = -1;
        g_context_popup_id = 0;
        g_context_state.open = false;
        cata_imgui::sync_text_input_to_owner();
    }
    ImGui::EndPopup();
}

} // namespace

namespace ui2
{
namespace omap
{

auto click_tracker::record_click( const click_input &input ) -> click_decision
{
    const auto within_window = has_last &&
                               input.timestamp_ms >= last_timestamp_ms &&
                               ( input.timestamp_ms - last_timestamp_ms ) <= input.threshold_ms;
    const auto same_screen_pos = last_screen_pos.has_value() && input.screen_pos.has_value() &&
                                 std::abs( input.screen_pos->x - last_screen_pos->x ) <= input.pixel_tolerance &&
                                 std::abs( input.screen_pos->y - last_screen_pos->y ) <= input.pixel_tolerance;
    const auto same_centered_tile = input.cursor == last_target && input.rel_offset == point_zero;
    const auto same_rel_offset = !input.screen_pos.has_value() &&
                                 input.cursor == last_target &&
                                 input.rel_offset == last_rel_offset;
    const auto repeated_tile = within_window && input.cursor == last_target &&
                               ( same_screen_pos || same_centered_tile || same_rel_offset );
    if( repeated_tile ) {
        const auto target = last_target;
        reset();
        return {
            .outcome = click_outcome::double_click_travel,
            .target = target,
        };
    }
    const auto next_target = input.cursor + input.rel_offset;
    has_last = true;
    last_target = next_target;
    last_rel_offset = input.rel_offset;
    last_screen_pos = input.screen_pos;
    last_timestamp_ms = input.timestamp_ms;
    last_threshold_ms = input.threshold_ms;
    return {
        .outcome = click_outcome::select_tile,
        .target = next_target,
    };
}

auto click_tracker::is_within_window( std::uint64_t now_ms ) const -> bool
{
    return has_last &&
           now_ms >= last_timestamp_ms &&
           ( now_ms - last_timestamp_ms ) <= last_threshold_ms;
}

auto click_tracker::reset() -> void
{
    has_last = false;
    last_target = tripoint_abs_omt{};
    last_rel_offset = point_zero;
    last_screen_pos.reset();
    last_timestamp_ms = 0;
    last_threshold_ms = 350;
}

auto resolve_wheel_action( const wheel_options &opts ) -> wheel_action
{
    if( opts.delta_y == 0.0f ) {
        return wheel_action::none;
    }
    if( opts.can_zoom && !opts.shift ) {
        return opts.delta_y > 0.0f ? wheel_action::zoom_in : wheel_action::zoom_out;
    }
    return opts.delta_y > 0.0f ? wheel_action::level_up : wheel_action::level_down;
}

auto should_enable() -> bool
{
    return cata_imgui::initialized() && get_option<bool>( "IMGUI_PROTOTYPE" );
}

auto is_active() -> bool
{
    return g_session_depth > 0 && g_suspend_depth == 0 && should_enable();
}

auto blocks_world_input() -> bool
{
    return is_active() && ( help_layer_open() || context_menu_active() );
}

auto native_nav_allowed() -> bool
{
    return help_layer_open();
}

auto wants_mouse( float x, float y ) -> bool
{
    if( !is_active() ) {
        return false;
    }
    if( help_layer_open() || context_menu_active() ) {
        return true;
    }
    return g_layout.keybar.contains( x, y );
}

session_scope::session_scope( bool can_zoom )
{
    if( !should_enable() ) {
        return;
    }
    active_ = true;
    if( g_session_depth++ == 0 ) {
        g_can_zoom = can_zoom;
        g_click_tracker.reset();
        g_pending = {};
        clear_context_menu_state();
        clear_help_state();
        g_layout = {};
        g_keybar_shown.clear();
        for( auto &swallow : g_swallow_mouse_up ) {
            swallow = false;
        }
    }
}

session_scope::~session_scope()
{
    if( !active_ ) {
        return;
    }
    if( g_session_depth > 0 && --g_session_depth == 0 ) {
        close_live_popups();
        clear_context_menu_state();
        clear_help_state();
        g_click_tracker.reset();
        g_pending = {};
        g_layout = {};
        g_keybar_shown.clear();
        for( auto &swallow : g_swallow_mouse_up ) {
            swallow = false;
        }
    }
}

suspend_scope::suspend_scope()
{
    ++g_suspend_depth;
    if( g_suspend_depth == 1 ) {
        close_live_popups();
        clear_context_menu_state();
        g_click_tracker.reset();
    }
}

suspend_scope::~suspend_scope()
{
    if( g_suspend_depth > 0 ) {
        --g_suspend_depth;
    }
}

auto build_context_menu_items( const tile_context_facts &facts )
-> std::vector<context_menu_item>
{
    std::vector<context_menu_item> items;
    items.reserve( 6 );

    // 1. Auto-travel to this tile.
    auto travel_reason = std::string();
    if( facts.at_player ) {
        travel_reason = _( "当前已在目标位置" );
    } else if( !facts.seen ) {
        travel_reason = _( "该区域尚未探索" );
    } else if( facts.driving && !facts.vehicle_can_move ) {
        travel_reason = _( "当前载具无法移动" );
    } else if( !facts.has_travel_path ) {
        travel_reason = _( "无法规划到此处的路线" );
    }
    items.push_back( {
        .action = context_action::auto_travel,
        .action_id = "auto_travel",
        .label = _( "自动寻路到此" ),
        .key_label = "W",
        .enabled = travel_reason.empty(),
        .reason = travel_reason,
    } );

    // 2. Add or edit note.
    items.push_back( {
        .action = context_action::edit_note,
        .action_id = "edit_note",
        .label = facts.has_note ? _( "编辑笔记" ) : _( "添加笔记" ),
        .key_label = "N",
        .enabled = true,
        .reason = {},
    } );

    // 3. Delete note (disabled with reason when empty).
    items.push_back( {
        .action = context_action::delete_note,
        .action_id = "delete_note",
        .label = _( "删除笔记" ),
        .key_label = "D",
        .enabled = facts.has_note,
        .reason = facts.has_note ? std::string() : std::string( _( "当前格没有笔记" ) ),
    } );

    // 4. Toggle custom waypoint.
    items.push_back( {
        .action = context_action::toggle_waypoint,
        .action_id = "toggle_waypoint",
        .label = facts.waypoint_at_target ? _( "取消路径点" ) : _( "设为路径点" ),
        .key_label = "c",
        .enabled = true,
        .reason = {},
    } );

    // 5. Toggle explored marker.
    const auto explored_reason = facts.seen ? std::string() : std::string( _( "该区域尚未探索" ) );
    items.push_back( {
        .action = context_action::toggle_explored,
        .action_id = "toggle_explored",
        .label = facts.is_explored ? _( "取消已探索标记" ) : _( "标记为已探索" ),
        .key_label = "E",
        .enabled = explored_reason.empty(),
        .reason = explored_reason,
    } );

    // 6. Center on player / origin.
    const auto at_origin = facts.target == facts.origin;
    items.push_back( {
        .action = context_action::center_player,
        .action_id = "center_player",
        .label = _( "居中到玩家" ),
        .key_label = "0",
        .enabled = !at_origin,
        .reason = at_origin ? std::string( _( "光标已在玩家位置" ) ) : std::string(),
    } );

    return items;
}

auto open_context_menu( const open_menu_options &opts ) -> void
{
    if( !is_active() ) {
        return;
    }
    g_click_tracker.reset();
    if( help_layer_open() ) {
        g_help_open = false;
        g_help_open_requested = false;
        g_help_close_requested = popup_open_by_id( g_help_popup_id );
    }
    g_context_facts = opts.facts;
    g_context_items = build_context_menu_items( opts.facts );
    if( opts.use_live_mouse && ImGui::GetCurrentContext() != nullptr ) {
        g_context_pos = ImGui::GetIO().MousePos;
    } else {
        g_context_pos = ImVec2( opts.screen_x, opts.screen_y );
    }
    g_context_requested = true;
    g_context_close_requested = false;
    g_context_sdl_event_driven = false;
    g_context_cursor = first_enabled_menu_slot( g_context_items );
    cata_imgui::sync_text_input_to_owner();
}

auto close_context_menu() -> void
{
    g_context_open = false;
    g_context_requested = false;
    g_context_close_requested = popup_open_by_id( g_context_popup_id );
    g_context_sdl_event_driven = false;
    g_context_cursor = -1;
    cata_imgui::sync_text_input_to_owner();
}

auto context_menu_open() -> bool
{
    return context_menu_active();
}

auto set_help_open( bool open ) -> void
{
    if( open ) {
        if( context_menu_active() ) {
            close_context_menu();
        }
        g_help_open = true;
        g_help_open_requested = true;
        g_help_close_requested = false;
    } else {
        g_help_open = false;
        g_help_open_requested = false;
        g_help_close_requested = popup_open_by_id( g_help_popup_id );
    }
}

auto keys_help_open() -> bool
{
    return help_layer_open();
}

auto record_left_click( const click_input &input ) -> click_decision
{
    return g_click_tracker.record_click( input );
}

auto is_click_window_active( std::uint64_t now_ms ) -> bool
{
    return g_click_tracker.is_within_window( now_ms );
}

auto reset_click_tracker() -> void
{
    g_click_tracker.reset();
}

auto set_can_zoom( bool can_zoom ) -> void
{
    g_can_zoom = can_zoom;
}

auto handle_escape() -> bool
{
    if( !is_active() ) {
        return false;
    }
    if( help_layer_open() ) {
        set_help_open( false );
        return true;
    }
    if( context_menu_active() ) {
        close_context_menu();
        return true;
    }
    return false;
}

auto handle_key( const key_event_options &opts ) -> bool
{
    if( !is_active() ) {
        return false;
    }
    const auto context = context_from_state();
    const auto mapped = key_for_key( opts.sdl_key, opts.shift, context );
    if( !mapped.has_value() ) {
        if( context.context_menu_open ) {
            g_context_sdl_key_seen = true;
            return true;
        }
        return context.help_open;
    }

    const auto id = *mapped;
    const auto effect = key_dispatch_effect( id, context );
    switch( effect ) {
        case key_effect::help:
            set_help_open( !help_layer_open() );
            return true;
        case key_effect::dismiss:
            if( context.context_menu_open ) {
                g_context_sdl_key_seen = true;
            }
            return handle_escape();
        case key_effect::menu_nav:
        case key_effect::menu_activate:
            g_context_sdl_key_seen = true;
            g_context_sdl_event_driven = true;
            if( id == key_id::menu_up ) {
                move_menu_cursor( g_context_items, -1 );
            } else if( id == key_id::menu_down ) {
                move_menu_cursor( g_context_items, 1 );
            } else if( id == key_id::menu_confirm ) {
                activate_menu_cursor( g_context_items );
            }
            return true;
        case key_effect::none:
        default:
            return context.context_menu_open || context.help_open;
    }
}

auto handle_mouse_button( const mouse_button_options &opts ) -> bool
{
    if( !is_active() ) {
        return false;
    }
    const auto slot = static_cast<std::size_t>( opts.button >= 0 && opts.button < 8 ? opts.button : 0 );
    if( !opts.down && g_swallow_mouse_up[slot] ) {
        g_swallow_mouse_up[slot] = false;
        return true;
    }
    if( opts.down ) {
        g_swallow_mouse_up[slot] = false;
    }

    if( help_layer_open() ) {
        if( opts.down ) {
            g_swallow_mouse_up[slot] = true;
        }
        return true;
    }
    if( context_menu_active() ) {
        if( g_context_state.window.valid() && g_context_state.window.contains( opts.x, opts.y ) ) {
            if( opts.down ) {
                g_swallow_mouse_up[slot] = true;
            }
            return true;
        }
        if( opts.down ) {
            close_context_menu();
            g_swallow_mouse_up[slot] = true;
        }
        return true;
    }
    if( g_layout.keybar.contains( opts.x, opts.y ) ) {
        if( opts.down ) {
            g_swallow_mouse_up[slot] = true;
        }
        return true;
    }
    return false;
}

auto handle_mouse_wheel( const mouse_wheel_options &opts ) -> bool
{
    if( !is_active() ) {
        return false;
    }
    if( help_layer_open() || context_menu_active() ) {
        return true;
    }
    if( g_layout.keybar.contains( opts.x, opts.y ) ) {
        return true;
    }
    const auto act = resolve_wheel_action( {
        .delta_y = opts.delta_y,
        .shift = opts.shift,
        .can_zoom = g_can_zoom,
    } );
    switch( act ) {
        case wheel_action::zoom_in:
            g_click_tracker.reset();
            queue_request( context_action::zoom_in, {} );
            return true;
        case wheel_action::zoom_out:
            g_click_tracker.reset();
            queue_request( context_action::zoom_out, {} );
            return true;
        case wheel_action::level_up:
            g_click_tracker.reset();
            queue_request( context_action::level_up, {} );
            return true;
        case wheel_action::level_down:
            g_click_tracker.reset();
            queue_request( context_action::level_down, {} );
            return true;
        case wheel_action::none:
        default:
            return false;
    }
}

auto has_pending_request() -> bool
{
    return g_pending.action != context_action::none;
}

auto take_pending_request( pending_request &out ) -> bool
{
    if( g_pending.action == context_action::none ) {
        return false;
    }
    out = g_pending;
    g_pending = {};
    return true;
}

auto reopen_key_table_after_all_bindings() -> void
{
    if( !is_active() ) {
        return;
    }
    set_help_open( true );
}

auto draw() -> void
{
    if( !is_active() || ImGui::GetCurrentContext() == nullptr ) {
        return;
    }
    const auto sdl_menu_key_this_frame = g_context_sdl_key_seen;
    g_context_sdl_key_seen = false;

    const auto display = ImGui::GetIO().DisplaySize;
    draw_keybar( display );
    draw_context_menu( sdl_menu_key_this_frame );
    draw_key_table( display );
}

auto key_catalog() -> std::vector<key_entry>
{
    std::vector<key_entry> keys;
    keys.reserve( 20 );

    keys.push_back( { .id = key_id::mouse_select, .group = key_group::mouse,
                      .label = _( "左键" ), .action = _( "点击大地图格移动光标" ),
                      .bar_action = _( "选格" ) } );
    keys.push_back( { .id = key_id::mouse_travel, .group = key_group::mouse,
                      .label = _( "双击" ), .action = _( "自动寻路到当前格" ),
                      .bar_action = _( "寻路" ) } );
    keys.push_back( { .id = key_id::mouse_menu, .group = key_group::mouse,
                      .label = _( "右键" ), .action = _( "打开大地图上下文菜单" ),
                      .bar_action = _( "菜单" ) } );
    keys.push_back( { .id = key_id::mouse_wheel, .group = key_group::mouse,
                      .label = _( "滚轮" ), .action = _( "缩放视图（Shift+滚轮切换 Z 层）" ),
                      .bar_action = _( "缩放/Shift切层" ) } );

    keys.push_back( { .id = key_id::nav_pan, .group = key_group::nav,
                      .label = "↑↓←→", .action = _( "平移大地图光标" ),
                      .bar_action = _( "平移" ) } );
    keys.push_back( { .id = key_id::nav_levels, .group = key_group::nav,
                      .label = "< / >", .action = _( "切换上一层 / 下一层 Z 层" ),
                      .bar_action = _( "切层" ) } );
    keys.push_back( { .id = key_id::nav_zoom, .group = key_group::nav,
                      .label = "z / Z", .action = _( "放大 / 缩小大地图视图" ),
                      .bar_action = _( "缩放" ) } );
    keys.push_back( { .id = key_id::nav_center, .group = key_group::nav,
                      .label = "0", .action = _( "居中到玩家位置" ),
                      .bar_action = _( "居中" ) } );
    keys.push_back( { .id = key_id::nav_travel, .group = key_group::nav,
                      .label = "W", .action = _( "预览或确认自动寻路" ),
                      .bar_action = _( "寻路" ) } );
    keys.push_back( { .id = key_id::nav_search, .group = key_group::nav,
                      .label = "/", .action = _( "搜索地点与笔记" ),
                      .bar_action = _( "搜索" ) } );

    keys.push_back( { .id = key_id::note_edit, .group = key_group::notes,
                      .label = "N", .action = _( "添加或编辑当前格笔记" ),
                      .bar_action = _( "笔记" ) } );
    keys.push_back( { .id = key_id::note_delete, .group = key_group::notes,
                      .label = "D", .action = _( "删除当前格笔记" ),
                      .bar_action = _( "删笔记" ) } );
    keys.push_back( { .id = key_id::note_list, .group = key_group::notes,
                      .label = "L", .action = _( "打开笔记列表" ),
                      .bar_action = _( "笔记列表" ) } );
    keys.push_back( { .id = key_id::note_waypoint, .group = key_group::notes,
                      .label = "c", .action = _( "设置或取消自定义路径点" ),
                      .bar_action = _( "路径点" ) } );

    keys.push_back( { .id = key_id::menu_up, .group = key_group::menu,
                      .label = "↑", .action = _( "右键菜单上一项" ),
                      .bar_action = _( "上项" ), .sdl_key = SDLK_UP } );
    keys.push_back( { .id = key_id::menu_down, .group = key_group::menu,
                      .label = "↓", .action = _( "右键菜单下一项" ),
                      .bar_action = _( "下项" ), .sdl_key = SDLK_DOWN } );
    keys.push_back( { .id = key_id::menu_confirm, .group = key_group::menu,
                      .label = "Enter", .action = _( "执行右键菜单当前项" ),
                      .bar_action = _( "执行" ), .sdl_key = SDLK_RETURN } );

    keys.push_back( { .id = key_id::help_keys, .group = key_group::panel,
                      .label = "F1", .action = _( "打开 / 关闭键位表" ),
                      .bar_action = _( "键位表" ), .sdl_key = SDLK_F1 } );
    keys.push_back( { .id = key_id::dismiss, .group = key_group::panel,
                      .label = "Esc", .action = _( "逐层退出（键位表→菜单→大地图）" ),
                      .bar_action = _( "退出" ), .sdl_key = SDLK_ESCAPE } );
    keys.push_back( { .id = key_id::all_bindings, .group = key_group::panel,
                      .action = ui2::all_bindings::action_text(),
                      .hint = ui2::all_bindings::hint_text() } );
    return keys;
}

auto key_table_entries() -> std::vector<key_entry>
{
    return key_catalog();
}

auto key_handles( key_id id, const keybar_context &context ) -> bool
{
    if( id == key_id::all_bindings ) {
        return false;
    }
    if( id == key_id::dismiss || id == key_id::help_keys ) {
        return true;
    }
    if( context.help_open ) {
        return false;
    }
    if( context.context_menu_open ) {
        return id == key_id::menu_up || id == key_id::menu_down || id == key_id::menu_confirm;
    }
    switch( id ) {
        case key_id::mouse_select:
        case key_id::mouse_travel:
        case key_id::mouse_menu:
        case key_id::mouse_wheel:
        case key_id::nav_travel:
        case key_id::note_edit:
            return true;
        default:
            return false;
    }
}

auto key_dispatch_effect( key_id id, const keybar_context &context ) -> key_effect
{
    if( !key_handles( id, context ) ) {
        return key_effect::none;
    }
    switch( id ) {
        case key_id::menu_up:
        case key_id::menu_down:
            return key_effect::menu_nav;
        case key_id::menu_confirm:
            return key_effect::menu_activate;
        case key_id::help_keys:
            return key_effect::help;
        case key_id::dismiss:
            return key_effect::dismiss;
        default:
            return key_effect::none;
    }
}

auto keybar_entries( const keybar_context &context ) -> std::vector<key_entry>
{
    namespace ranges = std::ranges;
    const auto catalog = key_catalog();
    const std::array<key_group, 5> order = {
        key_group::mouse, key_group::nav, key_group::notes, key_group::menu, key_group::panel
    };
    std::vector<key_entry> shown;
    for( const auto group : order ) {
        for( const auto &entry : catalog ) {
            if( entry.group == group && key_handles( entry.id, context ) ) {
                shown.push_back( entry );
            }
        }
    }
    return shown;
}

auto keybar_text( const keybar_context &context ) -> std::string
{
    auto text = std::string();
    for( const auto &entry : keybar_entries( context ) ) {
        if( !text.empty() ) {
            text += " · ";
        }
        text += entry.label + " " + bar_action_for( entry, context );
    }
    return text;
}

auto keybar_context_now() -> keybar_context
{
    return context_from_state();
}

auto key_for_key( int sdl_key, bool shift, const keybar_context &context )
-> std::optional<key_id>
{
    if( sdl_key == SDLK_RETURN2 || sdl_key == SDLK_KP_ENTER ) {
        if( key_handles( key_id::menu_confirm, context ) ) {
            return key_id::menu_confirm;
        }
        return std::nullopt;
    }
    if( sdl_key == SDLK_KP_8 ) {
        return key_handles( key_id::menu_up, context )
               ? std::optional<key_id>( key_id::menu_up )
               : std::nullopt;
    }
    if( sdl_key == SDLK_KP_2 ) {
        return key_handles( key_id::menu_down, context )
               ? std::optional<key_id>( key_id::menu_down )
               : std::nullopt;
    }
    const auto normalized = normalize_key( sdl_key );
    for( const auto &entry : key_catalog() ) {
        if( entry.sdl_key == 0 || entry.sdl_key != normalized ) {
            continue;
        }
        if( entry.require_shift && !shift ) {
            continue;
        }
        if( key_handles( entry.id, context ) ) {
            return entry.id;
        }
    }
    return std::nullopt;
}

auto key_table_all_bindings() -> key_entry
{
    namespace ranges = std::ranges;
    const auto catalog = key_catalog();
    const auto found = ranges::find( catalog, key_id::all_bindings, &key_entry::id );
    return found == catalog.end() ? key_entry{} : *found;
}

auto activate_key_table_all_bindings() -> void
{
    queue_request( context_action::open_all_bindings, {} );
    set_help_open( false );
}

auto keybar_shown_text() -> std::string
{
    return g_keybar_shown;
}

auto last_layout() -> overlay_layout
{
    return g_layout;
}

auto context_menu_state_for_test() -> const context_menu_state & // *NOPAD*
{
    return g_context_state;
}

auto reset_for_test() -> void
{
    close_live_popups();
    g_session_depth = 0;
    g_suspend_depth = 0;
    g_can_zoom = false;
    g_click_tracker.reset();
    g_pending = {};
    clear_context_menu_state();
    clear_help_state();
    g_layout = {};
    g_keybar_shown.clear();
    for( auto &swallow : g_swallow_mouse_up ) {
        swallow = false;
    }
}

} // namespace omap
} // namespace ui2

#endif // TILES
