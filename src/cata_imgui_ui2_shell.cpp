#include "cata_imgui_ui2_shell.h"

#if defined( TILES )

#include <imgui.h>
#include <imgui_internal.h>

#include <string>

#include "avatar.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2_aim.h"
#include "cata_imgui_ui2_craft.h"
#include "cata_imgui_ui2_gear.h"
#include "cata_imgui_ui2_messages.h"
#include "cata_imgui_ui2_missions.h"
#include "cata_imgui_ui2_pickup.h"
#include "cata_imgui_ui2_settings.h"
#include "cata_imgui_ui2_slash.h"
#include "cata_imgui_ui2_trade.h"
#include "cata_imgui_ui2_vehicle.h"
#include "cata_imgui_ui2_character.h"
#include "cata_imgui_ui2_zone.h"
#include "cata_imgui_ui2_world.h"
#include "game.h"
#include "translations.h"

namespace ui2
{
namespace shell
{

namespace
{

bool g_shell_bar_visible = true;
panel_button_observer g_panel_button_observer = nullptr;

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
        case panel::none:
        default:
            return "无";
    }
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
        case panel::none:
        default:
            break;
    }
}

void draw_status()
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
    ImGui::TextColored( ImVec4( 0.55f, 0.82f, 1.0f, 1.0f ), "CBN UI 2.0" );
    ImGui::SameLine();
    ImGui::Text( "│ %s", you.get_name().c_str() );
    ImGui::SameLine();
    ImGui::Text( "│ HP %d / %d", you.get_hp(), you.get_hp_max() );
    if( you.get_hp_max() > 0 ) {
        ImGui::SameLine();
        ImGui::ProgressBar( static_cast<float>( you.get_hp() ) /
                            static_cast<float>( you.get_hp_max() ),
                            ImVec2( 120.0f, 0.0f ) );
    }
}

void draw_panel_button( const char *label, panel target )
{
    const bool on = active() == target;
    if( on ) {
        ImGui::PushStyleColor( ImGuiCol_Button, ImVec4( 0.18f, 0.38f, 0.58f, 1.0f ) );
        ImGui::PushStyleColor( ImGuiCol_ButtonHovered, ImVec4( 0.22f, 0.46f, 0.68f, 1.0f ) );
    }
    const auto pressed = ImGui::Button( label, ImVec2( 64.0f, 28.0f ) );
    if( g_panel_button_observer != nullptr ) {
        const auto min = ImGui::GetItemRectMin();
        const auto max = ImGui::GetItemRectMax();
        g_panel_button_observer( {
            .target = target,
            .x = min.x,
            .y = min.y,
            .width = max.x - min.x,
            .height = max.y - min.y,
        } );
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
    return panel::none;
}

auto any_open() -> bool
{
    return active() != panel::none;
}

auto shell_hotkey_action( const hotkey_event &event, bool popup_open,
                          bool aim_open ) -> hotkey_action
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
        default:
            return hotkey_action::none;
    }
}

auto handle_hotkey( const hotkey_event &event ) -> bool
{
    const bool popup_open = ImGui::GetCurrentContext() != nullptr &&
                            ImGui::IsPopupOpen( "", ImGuiPopupFlags_AnyPopupId |
                                                ImGuiPopupFlags_AnyPopupLevel );
    switch( shell_hotkey_action( event, popup_open, ui2::aim::is_open() ) ) {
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
        case hotkey_action::none:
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
    for( panel p : { panel::aim, panel::gear, panel::slash, panel::craft, panel::messages,
                     panel::zone, panel::world, panel::missions, panel::trade, panel::vehicle,
                     panel::character, panel::pickup } ) {
        set_open( p, false );
    }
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

void reset_session()
{
    g_shell_bar_visible = true;
    g_panel_button_observer = nullptr;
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
    // If a standalone panel was closed via its window close button (X), leave
    // the overlay immediately so the player is not stranded on an empty frame.
    if( !g_shell_bar_visible && !any_open() ) {
        g_shell_bar_visible = true;
        if( cata_imgui::is_open() ) {
            cata_imgui::toggle();
        }
        return;
    }

    // Escape is handled at the SDL event layer (handle_escape): layered there,
    // a press is ordered with the shell hotkeys and survives a tap that is
    // released before this 30 Hz frame runs.

    if( !g_shell_bar_visible ) {
        return;
    }

    ImGui::SetNextWindowPos( ImVec2( 12.0f, 12.0f ),
                             ImGuiCond_Always, ImVec2( 0.0f, 0.0f ) );
    ImGui::SetNextWindowBgAlpha( 0.92f );
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar |
                                   ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoScrollbar |
                                   ImGuiWindowFlags_AlwaysAutoResize |
                                   ImGuiWindowFlags_NoSavedSettings;

    if( ImGui::Begin( "##ui2_shell", nullptr, flags ) ) {
        draw_status();
        ImGui::Separator();

        draw_panel_button( "物品", panel::aim );
        ImGui::SameLine();
        draw_panel_button( "装备", panel::gear );
        ImGui::SameLine();
        draw_panel_button( "整理", panel::slash );
        ImGui::SameLine();
        draw_panel_button( "制作", panel::craft );
        ImGui::SameLine();
        draw_panel_button( "消息", panel::messages );
        ImGui::SameLine();
        draw_panel_button( "区域", panel::zone );
        ImGui::SameLine();
        draw_panel_button( "世界", panel::world );
        ImGui::SameLine();
        draw_panel_button( "任务", panel::missions );
        ImGui::SameLine();
        draw_panel_button( "交易", panel::trade );
        ImGui::SameLine();
        draw_panel_button( "载具", panel::vehicle );
        ImGui::SameLine();
        draw_panel_button( "人物", panel::character );
        ImGui::SameLine();
        ImGui::TextDisabled( "│ 当前：%s", panel_name( active() ) );

        // The shell bar is reachable from every panel, so this one entry must
        // keep working while any panel is open. It opens the same overlay the
        // item panel's F1 key table opens.
        ImGui::SameLine();
        const std::string settings_label = std::string( _( "设置" ) ) + "##shell_settings";
        if( ImGui::Button( settings_label.c_str(), ImVec2( 64.0f, 28.0f ) ) ) {
            ui2::settings::open( ui2::settings::entry::shell );
        }

        ImGui::SameLine();
        ImGui::BeginDisabled( !any_open() );
        if( ImGui::Button( "全部关闭", ImVec2( 92.0f, 28.0f ) ) ) {
            close_all();
        }
        ImGui::EndDisabled();

        ImGui::SameLine();
        if( ImGui::Button( "隐藏 (F10)", ImVec2( 100.0f, 28.0f ) ) ) {
            cata_imgui::toggle();
        }

        if( any_open() ) {
            ImGui::TextDisabled( "Esc 返回游戏  ·  一次只开一个窗口  ·  旧 UI 仍可用作回退" );
        } else {
            ImGui::TextDisabled( "选一个系统开始  ·  Esc / F10 返回游戏" );
        }
    }
    ImGui::End();
}

} // namespace shell
} // namespace ui2

#endif // TILES
