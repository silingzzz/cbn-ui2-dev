#if defined( TILES )

#include "cata_imgui.h"

#include <imgui.h>

#include "cata_imgui_ui2_layout.h"
#include "cata_imgui_ui2_map.h"
#include "cata_imgui_ui2_shell.h"
#include "cata_imgui_ui2_text.h"
#include "cata_imgui_ui2_world.h"

#include "clzones.h"
#include "creature.h"
#include "game.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "npc.h"
#include "vehicle/vehicle.h"

#include <algorithm>
#include <optional>

namespace
{

std::optional<tripoint_bub_ms> g_hover;
ui2::mapview::card_rect g_last_rect;
int g_last_flags = 0;

} // namespace

namespace ui2
{
namespace mapview
{

void set_hover( const tripoint_bub_ms &pos )
{
    g_hover = pos;
}

void clear_hover()
{
    g_hover.reset();
    g_last_rect = {};
    g_last_flags = 0;
}

auto last_card_rect() -> card_rect
{
    return g_last_rect;
}

auto last_card_flags() -> int
{
    return g_last_flags;
}

void draw()
{
    g_last_rect = {};
    g_last_flags = 0;
    // The world inspector owns tile readout while it is open; two floating
    // cards describing the same tile just fight for the same corner.
    if( ui2::world::is_open() ) {
        return;
    }
    if( !g_hover || g == nullptr || ImGui::GetIO().WantCaptureMouse ) {
        return;
    }
    const tripoint_bub_ms p = *g_hover;
    map &here = get_map();

    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const float margin = ui2::layout::panel_margin;
    const float scale = std::max( 1.0f, ImGui::GetStyle().FontScaleMain );
    const float top = std::max( margin, ui2::shell::workspace_top() );
    const ImVec2 max_size = ui2::layout::fit_panel_below( {
        .display = display,
        .requested = ImVec2( 360.0f * scale, display.y ),
        .top = top,
        .margin = margin,
    } );
    const ImVec2 anchor( std::max( margin, display.x - margin ),
                         std::max( margin, display.y - margin ) );
    ImGui::SetNextWindowPos( anchor, ImGuiCond_Always, ImVec2( 1.0f, 1.0f ) );
    ImGui::SetNextWindowSizeConstraints( ImVec2( 0.0f, 0.0f ), max_size );
    ImGui::SetNextWindowBgAlpha( 0.88f );
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize;
    if( !ImGui::Begin( "##map_hover", nullptr, flags ) ) {
        ImGui::End();
        return;
    }
    const ImVec2 win_pos = ImGui::GetWindowPos();
    const ImVec2 win_size = ImGui::GetWindowSize();
    g_last_rect = card_rect{ .x = win_pos.x, .y = win_pos.y,
                             .width = win_size.x, .height = win_size.y };
    g_last_flags = static_cast<int>( flags );

    const float wrap_x = std::max( 60.0f, max_size.x - ImGui::GetStyle().WindowPadding.x * 2.0f );
    ImGui::PushTextWrapPos( wrap_x );

    ImGui::TextColored( ImVec4( 0.7f, 0.9f, 1.0f, 1.0f ), "地图对象" );
    const tripoint_abs_ms p_abs = bub_to_abs( p );
    ImGui::Text( "(%d, %d, %d) 绝对格", p_abs.x(), p_abs.y(), p_abs.z() );
    ImGui::Separator();

    const ter_id terrain = here.ter( p );
    if( terrain ) {
        ImGui::Text( "地形：%s", terrain->name().c_str() );
        ImGui::TextDisabled( "  %s", terrain.id().str().c_str() );
    }
    const furn_id furn = here.furn( p );
    if( furn ) {
        ImGui::Text( "家具：%s", furn.obj().name().c_str() );
        ImGui::TextDisabled( "  %s", furn.id().str().c_str() );
    }

    const optional_vpart_position vp = here.veh_at( p );
    if( vp ) {
        ImGui::Text( "载具：%s", vp->vehicle().disp_name().c_str() );
    }

    const map_stack items = here.i_at( p );
    if( !items.empty() ) {
        ImGui::Separator();
        ImGui::Text( "物品：%u 件", static_cast<unsigned>( items.size() ) );
        unsigned shown = 0;
        for( const item *it : items ) {
            ImGui::BulletText( "%s ×%d", ui2::plain_text( it->tname() ).c_str(), it->count() );
            if( ++shown >= 6 ) {
                if( items.size() > shown ) {
                    ImGui::TextDisabled( "  …还有 %u 件",
                                         static_cast<unsigned>( items.size() - shown ) );
                }
                break;
            }
        }
    }

    Creature *critter = g->critter_at<Creature>( p );
    if( critter != nullptr ) {
        ImGui::Separator();
        if( npc *who = dynamic_cast<npc *>( critter ) ) {
            ImGui::Text( "NPC：%s", who->get_name().c_str() );
            ImGui::TextDisabled( "  态度：%s", npc_attitude_name( who->get_attitude() ).c_str() );
        } else {
            ImGui::Text( "生物：%s", critter->disp_name().c_str() );
        }
    }

    const zone_manager &mgr = zone_manager::get_manager();
    if( const zone_data *zone = mgr.get_zone_at( bub_to_abs( p ) ) ) {
        ImGui::Separator();
        ImGui::Text( "区域：%s（%s，%s）", zone->get_name().c_str(),
                     zone->get_type().c_str(), zone->get_enabled() ? "启用" : "停用" );
    }

    ImGui::PopTextWrapPos();
    ImGui::End();
}

} // namespace mapview
} // namespace ui2

#endif // TILES
