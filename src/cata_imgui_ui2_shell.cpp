#include "cata_imgui_ui2_shell.h"

#if defined( TILES )

#include <imgui.h>
#include <imgui_internal.h>

#include "avatar.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2_aim.h"
#include "cata_imgui_ui2_craft.h"
#include "cata_imgui_ui2_gear.h"
#include "cata_imgui_ui2_messages.h"
#include "cata_imgui_ui2_missions.h"
#include "cata_imgui_ui2_slash.h"
#include "cata_imgui_ui2_trade.h"
#include "cata_imgui_ui2_vehicle.h"
#include "cata_imgui_ui2_character.h"
#include "cata_imgui_ui2_zone.h"
#include "cata_imgui_ui2_world.h"
#include "game.h"

namespace ui2
{
namespace shell
{

namespace
{

bool g_shell_bar_visible = true;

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
    if( ImGui::Button( label, ImVec2( 64.0f, 28.0f ) ) ) {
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
    return panel::none;
}

auto any_open() -> bool
{
    return active() != panel::none;
}

auto handle_hotkey( int sdl_key, bool text_input ) -> bool
{
    // A focused text field owns letters; never steal them from the search box.
    if( text_input ) {
        return false;
    }
    // A dropdown/menu owns the key next. An *active widget* must not block the
    // hotkey: after a panel closes the shell may still have an active id, and
    // that used to make `i` a silent no-op.
    if( ImGui::GetCurrentContext() != nullptr &&
        ImGui::IsPopupOpen( "", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel ) ) {
        return false;
    }
    switch( sdl_key ) {
        case 'i':
        case 'I':
            // Same panel as the game's ACTION_INVENTORY binding. While the
            // overlay is open the game never receives that action, so the
            // shell has to open the direct panel itself. Accept the shifted
            // keysym too because SDL reports 'I' when CapsLock/shift is active.
            cata_imgui::trace_note( "shell_hotkey i open_aim" );
            open( panel::aim );
            return true;
        default:
            return false;
    }
}

void close_all()
{
    for( panel p : { panel::aim, panel::gear, panel::slash, panel::craft, panel::messages,
                     panel::zone, panel::world, panel::missions, panel::trade, panel::vehicle,
                     panel::character } ) {
        set_open( p, false );
    }
    cata_imgui::clear_widget_focus();
}

void open( panel target )
{
    close_all();
    if( target != panel::none ) {
        set_open( target, true );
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

void reset_session()
{
    g_shell_bar_visible = true;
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

    // Escape is the single return path: close the active panel first, then
    // close the overlay. In standalone mode, Escape closes both in one step.
    // Use the pre-frame popup snapshot as well: ImGui's nav pass closes a
    // dropdown inside NewFrame(), so IsPopupOpen() is already false by the time
    // the shell draws and one Escape would otherwise close two layers.
    const bool popup_open = cata_imgui::popup_open_at_frame_start() ||
                            ImGui::IsPopupOpen( "", ImGuiPopupFlags_AnyPopupId |
                                                ImGuiPopupFlags_AnyPopupLevel );
    if( ImGui::IsKeyPressed( ImGuiKey_Escape ) && !popup_open && !ImGui::IsAnyItemActive() ) {
        if( ui2::world::is_open() && ui2::world::handle_escape() ) {
            // The world panel consumes the first Escape to clear selection or
            // the last result; the next Escape closes the panel itself.
        } else if( !g_shell_bar_visible ) {
            close_all();
            g_shell_bar_visible = true;
            if( cata_imgui::is_open() ) {
                cata_imgui::toggle();
            }
            return;
        } else if( any_open() ) {
            close_all();
        } else if( cata_imgui::is_open() ) {
            cata_imgui::toggle();
        }
    }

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
