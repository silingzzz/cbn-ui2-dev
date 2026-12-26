#include "cata_imgui_ui2_layout.h"
#include "cata_imgui_ui2_shell.h"

#if defined( TILES )

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <string>
#include <vector>

#include "avatar.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2.h"
#include "cata_imgui_ui2_activate.h"
#include "cata_imgui_ui2_aim.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_construction.h"
#include "cata_imgui_ui2_consume.h"
#include "cata_imgui_ui2_craft.h"
#include "cata_imgui_ui2_gear.h"
#include "cata_imgui_ui2_messages.h"
#include "cata_imgui_ui2_missions.h"
#include "cata_imgui_ui2_pickup.h"
#include "cata_imgui_ui2_prompt.h"
#include "cata_imgui_ui2_settings.h"
#include "cata_imgui_ui2_slash.h"
#include "cata_imgui_ui2_trade.h"
#include "cata_imgui_ui2_vehicle.h"
#include "cata_imgui_ui2_character.h"
#include "cata_imgui_ui2_zone.h"
#include "cata_imgui_ui2_world.h"
#include "game.h"
#include "translations.h"
#include "type_id.h"

namespace ui2
{
namespace shell
{

namespace
{

bool g_shell_bar_visible = true;
panel_button_observer g_panel_button_observer = nullptr;
topbar_layout_state g_topbar_layout;
constexpr float k_topbar_workspace_gap = 4.0f;

constexpr const char *k_help_popup_suffix = "##shell_keys";
bool g_help_open = false;
bool g_help_open_requested = false;
bool g_help_close_requested = false;
bool g_help_restore_hidden = false;
bool g_all_bindings_requested = false;
ImGuiID g_help_popup_id = 0;

auto help_popup_open_by_id() -> bool
{
    return g_help_popup_id != 0 && ImGui::GetCurrentContext() != nullptr &&
           ImGui::IsPopupOpen( g_help_popup_id, ImGuiPopupFlags_AnyPopupLevel );
}

auto help_layer_open() -> bool
{
    return !g_help_close_requested &&
           ( g_help_open || g_help_open_requested || help_popup_open_by_id() );
}

auto close_live_help_popup() -> void
{
    if( ImGui::GetCurrentContext() != nullptr && help_popup_open_by_id() ) {
        ImGui::ClosePopupToLevel( 0, true );
    }
}

auto clear_help_state() -> void
{
    g_help_open = false;
    g_help_open_requested = false;
    g_help_close_requested = false;
    g_help_restore_hidden = false;
    g_all_bindings_requested = false;
    g_help_popup_id = 0;
}

auto draw_help_table( const ImVec2 &display ) -> void
{
    const auto help_title = std::string( _( "世界与界面键位表" ) ) + k_help_popup_suffix;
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
            ImGui::TextDisabled( "%s", _( "键位表 · F1 / Esc 关闭，返回当前界面" ) );
            if( ImGui::BeginChild( "##shell_keytable_body",
                                   ImVec2( 0.0f, -ui2::layout::key_table_footer_height( 1, 1 ) ),
                                   false ) ) {
                ImGui::Spacing();
                ImGui::SeparatorText( _( "界面切换" ) );
                ImGui::Text( "i —— %s", _( "打开 / 关闭物品面板" ) );
                ImGui::Text( "a —— %s", _( "打开使用物品面板" ) );
                ImGui::Text( "/ —— %s", _( "打开高级物品整理" ) );
                ImGui::Text( "& —— %s", _( "打开制作面板" ) );
                ImGui::Text( "* —— %s", _( "打开施工面板" ) );
                ImGui::Text( "@ —— %s", _( "打开人物状态面板" ) );
                ImGui::Text( "P —— %s", _( "打开消息历史面板" ) );
                ImGui::Text( "M —— %s", _( "打开任务面板" ) );
                ImGui::Text( "F10 —— %s", _( "显示 / 隐藏 UI2 顶栏" ) );

                ImGui::Spacing();
                ImGui::SeparatorText( _( "世界与地图" ) );
                ImGui::Text( "m —— %s", _( "打开大地图" ) );
                ImGui::Text( "%s —— %s", _( "左键" ), _( "点击地块执行默认动作" ) );
                ImGui::Text( "%s —— %s", _( "右键" ), _( "打开地块动作菜单" ) );
                ImGui::Text( "F1 —— %s", _( "打开 / 关闭键位表" ) );
                ImGui::Text( "Esc —— %s", _( "关闭键位表或返回地图" ) );
            }
            ImGui::EndChild();

            ImGui::Separator();
            const auto footer_button = std::string( ui2::all_bindings::action_text() ) +
                                       "##shell_all_bindings";
            if( ImGui::Button( footer_button.c_str() ) ) {
                g_all_bindings_requested = true;
                ui2::all_bindings::request_open();
                g_help_open = false;
                g_help_open_requested = false;
                g_help_close_requested = true;
            }
            ImGui::SameLine();
            ImGui::TextDisabled( "%s", ui2::all_bindings::hint_text() );

            if( g_help_close_requested ) {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    }
    g_help_close_requested = false;
    if( g_help_popup_id != 0 && !help_popup_open_by_id() ) {
        g_help_open = false;
        g_help_open_requested = false;
        g_help_popup_id = 0;
        if( g_help_restore_hidden && !g_all_bindings_requested ) {
            g_help_restore_hidden = false;
            g_shell_bar_visible = true;
            if( cata_imgui::is_open() ) {
                cata_imgui::toggle();
            }
        } else {
            cata_imgui::sync_text_input_to_owner();
        }
    }
}

struct topbar_tab_spec {
    const char *label = "";
    panel target = panel::none;
};

constexpr std::array<topbar_tab_spec, 13> k_topbar_tabs = { {
    { "物品", panel::aim },
    { "装备", panel::gear },
    { "使用", panel::activate },
    { "整理", panel::slash },
    { "制作", panel::craft },
    { "施工", panel::construction },
    { "消息", panel::messages },
    { "区域", panel::zone },
    { "世界", panel::world },
    { "任务", panel::missions },
    { "交易", panel::trade },
    { "载具", panel::vehicle },
    { "人物", panel::character },
} };

auto measure_visible_text( const char *label ) -> float
{
    return ImGui::CalcTextSize( label, nullptr, true ).x;
}

auto rect_from_last_item( panel target ) -> panel_button_rect
{
    const auto min = ImGui::GetItemRectMin();
    const auto max = ImGui::GetItemRectMax();
    return {
        .target = target,
        .x = min.x,
        .y = min.y,
        .width = max.x - min.x,
        .height = max.y - min.y,
    };
}

auto panel_name( panel p ) -> const char *
{
    switch( p ) {
        case panel::aim:
            return "物品";
        case panel::gear:
            return "装备";
        case panel::slash:
            return "整理";
        case panel::craft:
            return "制作";
        case panel::messages:
            return "消息";
        case panel::zone:
            return "区域";
        case panel::world:
            return "世界";
        case panel::missions:
            return "任务";
        case panel::trade:
            return "交易";
        case panel::vehicle:
            return "载具";
        case panel::character:
            return "人物";
        case panel::pickup:
            return "拾取";
        case panel::construction:
            return "施工";
        case panel::activate:
            return "使用";
        case panel::none:
        default:
            return "无";
    }
}

auto status_label_for( panel p ) -> std::string
{
    return std::string( "│ 当前：" ) + panel_name( p );
}

/// Widest "当前：X" label any panel selection can produce. Reserving this fixed
/// slot keeps every tab/button rect independent of which panel is open.
auto reserved_status_width() -> float
{
    float width = 0.0f;
    for( panel p : { panel::none, panel::aim, panel::gear, panel::activate,
                     panel::slash, panel::craft, panel::construction, panel::messages,
                     panel::zone, panel::world, panel::missions, panel::trade,
                     panel::vehicle, panel::character, panel::pickup } ) {
        width = std::max( width, measure_visible_text( status_label_for( p ).c_str() ) );
    }
    return width;
}


void set_open( panel p, bool open )
{
    switch( p ) {
        case panel::aim:
            ui2::aim::set_open( open );
            break;
        case panel::gear:
            ui2::gear::set_open( open );
            break;
        case panel::slash:
            ui2::slash::set_open( open );
            break;
        case panel::craft:
            ui2::craft::set_open( open );
            break;
        case panel::messages:
            ui2::messages::set_open( open );
            break;
        case panel::zone:
            ui2::zone::set_open( open );
            break;
        case panel::world:
            ui2::world::set_open( open );
            break;
        case panel::missions:
            ui2::missions::set_open( open );
            break;
        case panel::trade:
            ui2::trade::set_open( open );
            break;
        case panel::vehicle:
            ui2::veh::set_open( open );
            break;
        case panel::character:
            ui2::character::set_open( open );
            break;
        case panel::pickup:
            ui2::pickup_panel::set_open( open );
            break;
        case panel::construction:
            ui2::construction::set_open( open );
            break;
        case panel::activate:
            ui2::activate::set_open( open );
            break;
        case panel::none:
        default:
            break;
    }
}

void draw_status( float avail_width )
{
    if( g == nullptr ) {
        ImGui::TextDisabled( "CBN UI 2.0  ·  正在载入世界…" );
        return;
    }
    const avatar &you = get_avatar();
    // During pack loading the game allocates `g` before body parts exist.
    // get_hp()/get_hp_max() resolves body-part ids, so only touch them once
    // the avatar actually has a body.
    if( you.get_body().empty() ) {
        ImGui::TextDisabled( "CBN UI 2.0  ·  正在载入世界…" );
        return;
    }
    const float line_left = ImGui::GetCursorScreenPos().x;
    const float spacing_x = ImGui::GetStyle().ItemSpacing.x;
    ImGui::TextColored( ImVec4( 0.55f, 0.82f, 1.0f, 1.0f ), "CBN UI 2.0" );
    ImGui::SameLine();
    ImGui::Text( "│ %s", you.get_name().c_str() );
    ImGui::SameLine();
    ImGui::Text( "│ HP %d / %d", you.get_hp(), you.get_hp_max() );
    if( you.get_hp_max() > 0 ) {
        const float used = ImGui::GetItemRectMax().x - line_left;
        const float remaining = avail_width - used - spacing_x;
        const float ratio = static_cast<float>( you.get_hp() ) /
                            static_cast<float>( you.get_hp_max() );
        if( remaining >= 72.0f ) {
            ImGui::SameLine();
            ImGui::ProgressBar( ratio, ImVec2( std::min( 120.0f, remaining ), 0.0f ) );
        } else {
            ImGui::ProgressBar( ratio, ImVec2( std::min( 120.0f, avail_width ), 0.0f ) );
        }
    }
}

void draw_panel_button( const char *label, panel target, float width, float height )
{
    const bool on = active() == target;
    if( on ) {
        ImGui::PushStyleColor( ImGuiCol_Button, ImVec4( 0.18f, 0.38f, 0.58f, 1.0f ) );
        ImGui::PushStyleColor( ImGuiCol_ButtonHovered, ImVec4( 0.22f, 0.46f, 0.68f, 1.0f ) );
    }
    const auto pressed = ImGui::Button( label, ImVec2( width, height ) );
    const panel_button_rect rect = rect_from_last_item( target );
    g_topbar_layout.tab_buttons.push_back( rect );
    if( g_panel_button_observer != nullptr ) {
        g_panel_button_observer( rect );
    }
    if( pressed ) {
        if( on ) {
            close_all();
        } else {
            open( target );
        }
    }
    if( on ) {
        ImGui::PopStyleColor( 2 );
    }
}

} // namespace

auto active() -> panel
{
    if( ui2::aim::is_open() ) {
        return panel::aim;
    }
    if( ui2::gear::is_open() ) {
        return panel::gear;
    }
    if( ui2::slash::is_open() ) {
        return panel::slash;
    }
    if( ui2::craft::is_open() ) {
        return panel::craft;
    }
    if( ui2::messages::is_open() ) {
        return panel::messages;
    }
    if( ui2::zone::is_open() ) {
        return panel::zone;
    }
    if( ui2::world::is_open() ) {
        return panel::world;
    }
    if( ui2::missions::is_open() ) {
        return panel::missions;
    }
    if( ui2::trade::is_open() ) {
        return panel::trade;
    }
    if( ui2::veh::is_open() ) {
        return panel::vehicle;
    }
    if( ui2::character::is_open() ) {
        return panel::character;
    }
    if( ui2::pickup_panel::is_open() ) {
        return panel::pickup;
    }
    if( ui2::construction::is_open() ) {
        return panel::construction;
    }
    if( ui2::activate::is_open() ) {
        return panel::activate;
    }
    return panel::none;
}

auto any_open() -> bool
{
    return active() != panel::none;
}

auto shell_hotkey_action( const hotkey_event &event, bool popup_open,
                          bool aim_open, bool activate_allowed ) -> hotkey_action
{
    // A focused text field owns letters; an open popup owns every key next.
    if( event.text_input || popup_open ) {
        return hotkey_action::none;
    }
    // Auto-repeat would re-open (and re-focus) the panel on every repeat pulse,
    // and Ctrl/Alt chords belong to other bindings. Shift stays accepted because
    // SDL reports the shifted keysym 'I' for CapsLock/shift.
    if( event.repeat || event.ctrl || event.alt ) {
        return hotkey_action::none;
    }
    switch( event.sdl_key ) {
        case 'i':
        case 'I':
            return aim_open ? hotkey_action::close_aim : hotkey_action::open_aim;
        case 'a':
        case 'A':
            if( event.shift || !activate_allowed ) {
                return hotkey_action::none;
            }
            return hotkey_action::open_activate;
        default:
            return hotkey_action::none;
    }
}

auto current_shift_state() -> bool
{
    if( ImGuiContext *ctx = ImGui::GetCurrentContext() ) {
        bool shift = ctx->IO.KeyShift;
        for( const ImGuiInputEvent &ev : ctx->InputEventsQueue ) {
            if( ev.Type == ImGuiInputEventType_Key &&
                ( ev.Key.Key == ImGuiMod_Shift || ev.Key.Key == ImGuiKey_LeftShift ||
                  ev.Key.Key == ImGuiKey_RightShift ) ) {
                shift = ev.Key.Down;
            }
        }
        if( shift ) {
            return true;
        }
    }
    return ( SDL_GetModState() & SDL_KMOD_SHIFT ) != 0;
}

auto handle_hotkey( const hotkey_event &event ) -> bool
{
    if( ui2::slash::is_open() && !event.ctrl && !event.alt ) {
        const bool shift = current_shift_state();
        const bool num_lock = ( SDL_GetModState() & SDL_KMOD_NUM ) != 0;
        if( ui2::slash::handle_key_event( event.sdl_key, shift, num_lock, event.repeat ) ) {
            return true;
        }
    }
    if( event.sdl_key == SDLK_F1 && !event.repeat && !event.ctrl && !event.alt && !event.shift ) {
        if( help_layer_open() ) {
            set_help_open( false );
            return true;
        }
        if( !event.text_input && !any_open() && !ui2::settings::is_open() &&
            !ui2::consume::is_open() && !ui2::read::is_open() &&
            !ui2::world::context_menu_open() ) {
            set_help_open( true );
            return true;
        }
    }
    const bool popup_open = help_layer_open() ||
                            ( ImGui::GetCurrentContext() != nullptr &&
                              ImGui::IsPopupOpen( "", ImGuiPopupFlags_AnyPopupId |
                                                  ImGuiPopupFlags_AnyPopupLevel ) );
    // `a` uses the same activate-panel entry as ACTION_USE, but only in world
    // state: no modal business panel (the non-modal world inspector is world
    // state too), no settings/consume/read overlay, and IMGUI_PROTOTYPE on.
    const panel current_panel = active();
    const bool world_only_open = current_panel == panel::none ||
                                 current_panel == panel::world;
    const bool activate_allowed = ui2::is_enabled() && g != nullptr && world_only_open &&
                                  !ui2::settings::is_open() && !ui2::consume::is_open() &&
                                  !ui2::read::is_open() && !ui2::prompt::is_modal_active();
    switch( shell_hotkey_action( event, popup_open, ui2::aim::is_open(),
                                 activate_allowed ) ) {
        case hotkey_action::open_aim:
            // Same panel as the game's ACTION_INVENTORY binding. While the
            // overlay is open the game never receives that action, so the
            // shell has to open the direct panel itself.
            cata_imgui::trace_note( "shell_hotkey i open_aim" );
            open( panel::aim );
            return true;
        case hotkey_action::close_aim:
            // Toggle: the second `i` closes the panel and leaves the overlay up,
            // matching ACTION_INVENTORY instead of silently re-focusing it.
            cata_imgui::trace_note( "shell_hotkey i close_aim" );
            close_all();
            return true;
        case hotkey_action::open_activate:
            // Same panel as the game's ACTION_USE binding; mirrored here so a
            // visible shell bar world state routes `a` identically to the
            // hidden-overlay hotkey path and never falls through to the legacy
            // inventory menu while IMGUI_PROTOTYPE is enabled.
            cata_imgui::trace_note( "shell_hotkey a open_activate" );
            return ui2::activate::try_open_for_avatar( get_avatar() );
        case hotkey_action::none:
        default:
            return false;
    }
}

auto handle_hidden_hotkey( const hotkey_event &event ) -> bool
{
    if( event.text_input || event.repeat || event.ctrl || event.alt || !ui2::is_enabled() ) {
        return false;
    }
    const auto can_use_hand_tools = []() -> bool {
        if( g == nullptr ) {
            return false;
        }
        const avatar &you = get_avatar();
        static const trait_id trait_shell2( "SHELL2" );
        return !you.has_active_mutation( trait_shell2 ) && !you.is_mounted();
    };
    const auto can_construct = []() -> bool {
        if( g == nullptr ) {
            return false;
        }
        const avatar &you = get_avatar();
        static const trait_id trait_shell2( "SHELL2" );
        return !you.in_vehicle && !you.has_active_mutation( trait_shell2 ) && !you.is_mounted();
    };
    const auto wake = []( panel target ) {
        open_standalone( target );
        return true;
    };
    const auto wake_character = [&]( ui2::character::tab_kind tab ) {
        ui2::character::set_tab( tab );
        return wake( panel::character );
    };
    switch( event.sdl_key ) {
        case SDLK_SLASH:
            return !event.shift && can_use_hand_tools() && wake( panel::slash );
        case SDLK_A:
        case 'A':
            if( event.shift ) {
                return false;
            }
            if( g == nullptr ) {
                return false;
            }
            return ui2::activate::try_open_for_avatar( get_avatar() );
        case SDLK_I:
        case 'I':
            return !event.shift && wake( panel::aim );
        case SDLK_P:
            if( event.shift ) {
                return wake( panel::messages );
            }
            return wake_character( ui2::character::tab_kind::bionics );
        case 'P':
            return wake( panel::messages );
        case SDLK_LEFTBRACKET:
            return !event.shift && wake_character( ui2::character::tab_kind::traits );
        case SDLK_7:
            return event.shift && can_use_hand_tools() && wake( panel::craft );
        case SDLK_AMPERSAND:
            return can_use_hand_tools() && wake( panel::craft );
        case SDLK_2:
            return event.shift && wake_character( ui2::character::tab_kind::stats );
        case SDLK_AT:
            return wake_character( ui2::character::tab_kind::stats );
        case SDLK_8:
            return event.shift && can_construct() && wake( panel::construction );
        case SDLK_ASTERISK:
            return can_construct() && wake( panel::construction );
        case SDLK_M:
            return event.shift && wake( panel::missions );
        case 'M':
            return wake( panel::missions );
        case SDLK_F1:
            if( event.shift ) {
                return false;
            }
            if( !cata_imgui::is_open() ) {
                cata_imgui::toggle();
            }
            g_shell_bar_visible = false;
            g_help_restore_hidden = true;
            set_help_open( true );
            return true;
        default:
            return false;
    }
}

auto shell_escape_action( const escape_state &state ) -> escape_action
{
    // A focused text field, a popup or an active widget owns the key first.
    if( state.text_input || state.popup_open || state.item_active ) {
        return escape_action::none;
    }
    // Standalone mode has no shell bar to fall back to: one Escape leaves both.
    if( state.standalone ) {
        return escape_action::leave_overlay;
    }
    return state.panel_open ? escape_action::close_panel : escape_action::leave_overlay;
}

auto handle_escape( bool text_input ) -> bool
{
    // Map rectangle selection is its own layer: one Escape cancels the framing
    // and keeps the zone panel open; a second Escape closes the panel.
    if( ui2::zone::is_selecting() ) {
        ui2::zone::cancel_map_select();
        return true;
    }
    // The slash panel unwinds its own inner layers (row menu -> F1 table ->
    // filter focus) before the shell closes the panel.
    if( ui2::slash::is_open() && ui2::slash::handle_escape( text_input ) ) {
        return true;
    }
    if( ui2::activate::is_open() && ui2::activate::handle_escape( text_input ) ) {
        return true;
    }
    if( help_layer_open() ) {
        set_help_open( false );
        return true;
    }
    const bool has_context = ImGui::GetCurrentContext() != nullptr;
    const escape_action action = shell_escape_action( {
        .text_input = text_input,
        .popup_open = has_context && ImGui::IsPopupOpen(
            "", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel ),
        .item_active = has_context && ImGui::IsAnyItemActive(),
        .standalone = !g_shell_bar_visible,
        .panel_open = any_open(),
    } );
    if( action == escape_action::none ) {
        return false;
    }
    // The world panel keeps its own inner layer (selection / last result) and
    // must see the first Escape before the shell closes the panel.
    if( ui2::world::is_open() && ui2::world::handle_escape() ) {
        return true;
    }
    if( action == escape_action::close_panel ) {
        // close_all() re-applies the text-input owner too, so every panel-close
        // path (Esc, the shell's close buttons, return_to_game) shares it.
        close_all();
        return true;
    }
    close_all();
    g_shell_bar_visible = true;
    if( cata_imgui::is_open() ) {
        cata_imgui::toggle();
    }
    return true;
}

void close_all()
{
    close_live_help_popup();
    clear_help_state();
    for( panel p : { panel::aim, panel::gear, panel::slash, panel::craft, panel::messages,
                     panel::zone, panel::world, panel::missions, panel::trade, panel::vehicle,
                     panel::character, panel::pickup, panel::construction, panel::activate } ) {
        set_open( p, false );
    }
    ui2::consume::set_open( false );
    ui2::read::set_open( false );
    cata_imgui::clear_widget_focus();
    // Every close path funnels through here, so apply the text-input owner now
    // instead of leaving it to the next render(): a key pressed right after
    // Esc / the close buttons / F10 must already see the new owner.
    cata_imgui::sync_text_input_to_owner();
}

void open( panel target )
{
    close_all();
    if( target != panel::none ) {
        set_open( target, true );
        // close_all() synced while no panel was open; re-apply for the target
        // before any queued key can arrive.
        cata_imgui::sync_text_input_to_owner();
    }
}

void open_standalone( panel target )
{
    cata_imgui::trace_note( target == panel::aim ? "shell_open_standalone aim" :
                            "shell_open_standalone other" );
    open( target );
    if( !cata_imgui::is_open() ) {
        cata_imgui::toggle();
    }
    g_shell_bar_visible = false;
}

auto is_shell_bar_visible() -> bool
{
    return g_shell_bar_visible;
}

void set_shell_bar_visible( bool visible )
{
    g_shell_bar_visible = visible;
}

void set_panel_button_observer_for_test( panel_button_observer observer )
{
    g_panel_button_observer = observer;
}

auto topbar_layout_for_test() -> const topbar_layout_state & // *NOPAD*
{
    return g_topbar_layout;
}

auto topbar_bottom() -> float
{
    if( !g_shell_bar_visible || !g_topbar_layout.valid ) {
        return 0.0f;
    }
    return g_topbar_layout.bottom;
}

auto workspace_top() -> float
{
    const float bottom = topbar_bottom();
    return bottom > 0.0f ? bottom + k_topbar_workspace_gap :
           layout::panel_margin;
}

void reset_session()
{
    close_live_help_popup();
    clear_help_state();
    g_shell_bar_visible = true;
    g_panel_button_observer = nullptr;
    g_topbar_layout = {};
}

void on_overlay_hidden()
{
    close_live_help_popup();
    clear_help_state();
}

auto keys_help_open() -> bool
{
    return help_layer_open();
}

auto set_help_open( bool open ) -> void
{
    if( open ) {
        g_help_open = true;
        g_help_open_requested = true;
        g_help_close_requested = false;
        cata_imgui::sync_text_input_to_owner();
        return;
    }
    g_help_open = false;
    g_help_open_requested = false;
    g_help_close_requested = help_popup_open_by_id();
    if( g_help_restore_hidden && !g_all_bindings_requested ) {
        g_help_restore_hidden = false;
        g_shell_bar_visible = true;
        if( cata_imgui::is_open() ) {
            cata_imgui::toggle();
        }
    } else {
        cata_imgui::sync_text_input_to_owner();
    }
}

auto toggle_help() -> void
{
    set_help_open( !help_layer_open() );
}

auto has_deferred_action() -> bool
{
    return g_all_bindings_requested && ui2::all_bindings::is_pending();
}

auto take_deferred_action() -> bool
{
    if( !g_all_bindings_requested || !ui2::all_bindings::is_pending() ) {
        return false;
    }
    ui2::all_bindings::take();
    return true;
}

void return_to_game()
{
    close_all();
    g_shell_bar_visible = true;
    if( cata_imgui::is_open() ) {
        cata_imgui::toggle();
    }
}

void draw()
{
    if( g_all_bindings_requested && ui2::all_bindings::take_reopen_request() ) {
        g_all_bindings_requested = false;
        g_help_open = true;
        g_help_open_requested = true;
        g_help_close_requested = false;
        cata_imgui::sync_text_input_to_owner();
    }

    // If a standalone panel was closed via its window close button (X), leave
    // the overlay immediately so the player is not stranded on an empty frame.
    if( !g_shell_bar_visible && !any_open() && !ui2::consume::is_open() &&
        !ui2::read::is_open() && !help_layer_open() && !g_help_close_requested ) {
        g_shell_bar_visible = true;
        if( cata_imgui::is_open() ) {
            cata_imgui::toggle();
        }
        return;
    }

    // Escape is handled at the SDL event layer (handle_escape): layered there,
    // a press is ordered with the shell hotkeys and survives a tap that is
    // released before this 30 Hz frame runs.

    const ImVec2 display = ImGui::GetIO().DisplaySize;
    if( !g_shell_bar_visible ) {
        g_topbar_layout = {};
        draw_help_table( display );
        return;
    }

    const float margin = display.x >= 48.0f ? 12.0f : 4.0f;
    const float max_window_width = std::max( 1.0f, display.x - margin * 2.0f );
    const float max_window_height = std::max( 1.0f, display.y - margin * 2.0f );

    ImGui::SetNextWindowPos( ImVec2( margin, margin ),
                             ImGuiCond_Always, ImVec2( 0.0f, 0.0f ) );
    ImGui::SetNextWindowSizeConstraints( ImVec2( 0.0f, 0.0f ),
                                         ImVec2( max_window_width, max_window_height ) );
    ImGui::SetNextWindowBgAlpha( 0.92f );
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar |
                                   ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoScrollbar |
                                   ImGuiWindowFlags_NoScrollWithMouse |
                                   ImGuiWindowFlags_AlwaysAutoResize |
                                   ImGuiWindowFlags_NoSavedSettings;

    g_topbar_layout = {};
    if( ImGui::Begin( "##ui2_shell", nullptr, flags ) ) {
        const ImGuiStyle &style = ImGui::GetStyle();
        const float avail_width = std::max(
                                      1.0f,
                                      max_window_width -
                                      ( style.WindowPadding.x + style.WindowBorderSize ) * 2.0f );
        draw_status( avail_width );
        ImGui::Separator();

        const std::string status_label = std::string( "│ 当前：" ) + panel_name( active() );
        const std::string settings_label = std::string( _( "设置" ) ) + "##shell_settings";
        const auto *close_all_label = "全部关闭";
        const auto *hide_label = "隐藏 (F10)";

        const float status_slot_w = reserved_status_width();
        const float std_pad_x = style.FramePadding.x;
        const float std_spacing_x = style.ItemSpacing.x;
        const float cmp_pad_x = std::min( style.FramePadding.x, 5.0f );
        const float cmp_spacing_x = std::min( style.ItemSpacing.x, 4.0f );

        struct width_options {
            float pad_x = 0.0f;
            float spacing_x = 0.0f;
            float min_tab_w = 0.0f;
            float settings_min = 0.0f;
            float close_min = 0.0f;
            float hide_min = 0.0f;
            float extra_pad = 0.0f;
        };
        const auto compute_widths = [&]( const width_options &opts ) {
            struct row_metrics {
                std::array<float, k_topbar_tabs.size()> tabs{};
                float settings_w = 0.0f;
                float close_w = 0.0f;
                float hide_w = 0.0f;
                float total = 0.0f;
            };
            row_metrics metrics;
            for( std::size_t i = 0; i < k_topbar_tabs.size(); ++i ) {
                metrics.tabs[i] = std::max(
                                      opts.min_tab_w,
                                      measure_visible_text( k_topbar_tabs[i].label ) +
                                      opts.pad_x * 2.0f + opts.extra_pad );
            }
            metrics.settings_w = std::max(
                                     opts.settings_min,
                                     measure_visible_text( settings_label.c_str() ) +
                                     opts.pad_x * 2.0f + opts.extra_pad );
            metrics.close_w = std::max(
                                  opts.close_min,
                                  measure_visible_text( close_all_label ) +
                                  opts.pad_x * 2.0f + opts.extra_pad );
            metrics.hide_w = std::max(
                                 opts.hide_min,
                                 measure_visible_text( hide_label ) +
                                 opts.pad_x * 2.0f + opts.extra_pad );
            float sum = 0.0f;
            for( const float w : metrics.tabs ) {
                if( sum > 0.0f ) {
                    sum += opts.spacing_x;
                }
                sum += w;
            }
            sum += opts.spacing_x + status_slot_w;
            sum += opts.spacing_x + metrics.settings_w;
            sum += opts.spacing_x + metrics.close_w;
            sum += opts.spacing_x + metrics.hide_w;
            metrics.total = sum;
            return metrics;
        };

        const auto std_metrics = compute_widths( {
            .pad_x = std_pad_x,
            .spacing_x = std_spacing_x,
            .min_tab_w = 64.0f,
            .settings_min = 64.0f,
            .close_min = 92.0f,
            .hide_min = 100.0f,
            .extra_pad = 0.0f,
        } );
        const bool use_standard = std_metrics.total <= avail_width;
        const auto cmp_metrics = compute_widths( {
            .pad_x = cmp_pad_x,
            .spacing_x = cmp_spacing_x,
            .min_tab_w = 48.0f,
            .settings_min = 48.0f,
            .close_min = 68.0f,
            .hide_min = 76.0f,
            .extra_pad = 4.0f,
        } );
        const bool compact = !use_standard;
        const bool wrapped = compact && cmp_metrics.total > avail_width;
        const auto &chosen = use_standard ? std_metrics : cmp_metrics;
        const float spacing_x = compact ? cmp_spacing_x : std_spacing_x;
        const float button_height = std::max( 28.0f, ImGui::GetFrameHeight() );

        g_topbar_layout.compact = compact;
        g_topbar_layout.wrapped = wrapped;

        if( compact ) {
            ImGui::PushStyleVar( ImGuiStyleVar_FramePadding,
                                 ImVec2( cmp_pad_x, style.FramePadding.y ) );
        }

        float line_x = 0.0f;
        const auto place_item = [&]( float item_w ) {
            const float clamped_w = std::min( item_w, avail_width );
            if( line_x > 0.0f ) {
                if( line_x + spacing_x + clamped_w > avail_width ) {
                    line_x = 0.0f;
                    g_topbar_layout.wrapped = true;
                } else {
                    ImGui::SameLine( 0.0f, spacing_x );
                    line_x += spacing_x;
                }
            }
            line_x += clamped_w;
            return clamped_w;
        };

        for( std::size_t i = 0; i < k_topbar_tabs.size(); ++i ) {
            const float w = place_item( chosen.tabs[i] );
            draw_panel_button( k_topbar_tabs[i].label, k_topbar_tabs[i].target, w, button_height );
        }

        const float status_w = place_item( status_slot_w );
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled( "%s", status_label.c_str() );
        g_topbar_layout.status_rect = rect_from_last_item( panel::none );
        // The label slot is reserved at the widest possible name so the tabs
        // and the right-side action buttons never depend on which panel is
        // open. SameLine() anchors the next item on the last item's right edge,
        // so consume the unused part of the slot with a Dummy instead of
        // letting the settings button hug the shorter actual text.
        const float status_text_w = measure_visible_text( status_label.c_str() );
        const float status_pad_w = std::max( 0.0f, status_w - status_text_w );
        if( status_pad_w > 0.0f ) {
            ImGui::SameLine( 0.0f, 0.0f );
            ImGui::Dummy( ImVec2( status_pad_w, ImGui::GetTextLineHeight() ) );
        }

        // The shell bar is reachable from every panel, so this one entry must
        // keep working while any panel is open. It opens the same overlay the
        // item panel's F1 key table opens.
        {
            const float w = place_item( chosen.settings_w );
            if( ImGui::Button( settings_label.c_str(), ImVec2( w, button_height ) ) ) {
                ui2::settings::open( ui2::settings::entry::shell );
            }
            g_topbar_layout.action_buttons.push_back( rect_from_last_item( panel::none ) );
        }

        {
            const float w = place_item( chosen.close_w );
            const bool any_panel_open = any_open() || ui2::consume::is_open() ||
                                        ui2::read::is_open();
            ImGui::BeginDisabled( !any_panel_open );
            if( ImGui::Button( close_all_label, ImVec2( w, button_height ) ) ) {
                close_all();
            }
            ImGui::EndDisabled();
            g_topbar_layout.action_buttons.push_back( rect_from_last_item( panel::none ) );
        }

        {
            const float w = place_item( chosen.hide_w );
            if( ImGui::Button( hide_label, ImVec2( w, button_height ) ) ) {
                cata_imgui::toggle();
            }
            g_topbar_layout.action_buttons.push_back( rect_from_last_item( panel::none ) );
        }

        if( compact ) {
            ImGui::PopStyleVar();
        }

        ImGui::PushTextWrapPos( ImGui::GetCursorPosX() + avail_width );
        if( any_open() ) {
            ImGui::TextDisabled( "Esc 返回游戏  ·  一次只开一个窗口  ·  旧 UI 仍可用作回退" );
        } else {
            ImGui::TextDisabled( "选一个系统开始  ·  Esc / F10 返回游戏" );
        }
        ImGui::PopTextWrapPos();

        const ImVec2 win_pos = ImGui::GetWindowPos();
        const ImVec2 win_size = ImGui::GetWindowSize();
        g_topbar_layout.valid = true;
        g_topbar_layout.window_x = win_pos.x;
        g_topbar_layout.window_y = win_pos.y;
        g_topbar_layout.window_width = win_size.x;
        g_topbar_layout.window_height = win_size.y;
        g_topbar_layout.bottom = win_pos.y + win_size.y;
        g_topbar_layout.scroll_x = ImGui::GetScrollX();
        g_topbar_layout.max_scroll_x = ImGui::GetScrollMaxX();
    }
    ImGui::End();

    draw_help_table( display );
}

} // namespace shell
} // namespace ui2

#endif // TILES
