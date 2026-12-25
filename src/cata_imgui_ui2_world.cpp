#if defined( TILES )

#include <imgui.h>
#include <imgui_internal.h>
#include <SDL3/SDL_keycode.h>

#include "cata_imgui_ui2_world.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <optional>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

#include "action.h"
#include "avatar.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_layout.h"
#include "cata_imgui_ui2_shell.h"
#include "cata_imgui_ui2_style.h"
#include "cata_imgui_ui2_text.h"
#include "clzones.h"
#include "creature.h"
#include "flag.h"
#include "game.h"
#include "item.h"
#include "line.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "monster.h"
#include "npc.h"
#include "options.h"
#include "output.h"
#include "pickup.h"
#include "translations.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"
#include "vehicle/vpart_position.h"
#include "vehicle/vpart_range.h"

namespace
{

constexpr const char *k_context_popup_id = "##world_actions";
const trait_flag_str_id trait_flag_mutation_swim( "MUTATION_SWIM" );

bool g_open = false;
std::optional<tripoint_bub_ms> g_hover;
std::optional<tripoint_bub_ms> g_selected;
ui2::world::request g_request;
std::string g_result;
bool g_result_error = false;

bool g_context_requested = false;
bool g_context_close_requested = false;
bool g_context_open = false;
bool g_context_sdl_key_seen = false;
int g_context_cursor = -1;
ImVec2 g_context_pos( 0.0f, 0.0f );
ImGuiID g_context_popup_id = 0;

bool g_help_open = false;
bool g_help_open_requested = false;
bool g_help_close_requested = false;
ImGuiID g_help_popup_id = 0;

ImVec2 g_panel_min( 0.0f, 0.0f );
ImVec2 g_panel_max( 0.0f, 0.0f );
ui2::world::panel_layout g_layout;
std::string g_keybar_shown;
std::vector<ui2::world::tile_action_item> g_inline_actions;
std::vector<ui2::world::tile_action_item> g_hover_actions;
ui2::world::world_context_menu_state g_context_menu_state;

auto world_ready_now() -> bool
{
    return g != nullptr && !get_avatar().get_body().empty();
}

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

auto foreign_popup_open() -> bool
{
    if( ImGui::GetCurrentContext() == nullptr ) {
        return false;
    }
    if( !ImGui::IsPopupOpen( "", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel ) ) {
        return false;
    }
    return !help_layer_open() && !context_menu_active();
}

auto clear_context_menu() -> void
{
    g_context_requested = false;
    g_context_close_requested = false;
    g_context_open = false;
    g_context_sdl_key_seen = false;
    g_context_cursor = -1;
    g_context_popup_id = 0;
    g_context_menu_state = {};
}

auto clear_help_layer() -> void
{
    g_help_open = false;
    g_help_open_requested = false;
    g_help_close_requested = false;
    g_help_popup_id = 0;
}

auto close_world_popups() -> void
{
    if( ImGui::GetCurrentContext() == nullptr ) {
        return;
    }
    const bool context_open = g_context_popup_id != 0 &&
                              ImGui::IsPopupOpen( g_context_popup_id, ImGuiPopupFlags_AnyPopupLevel );
    const bool help_open = g_help_popup_id != 0 &&
                           ImGui::IsPopupOpen( g_help_popup_id, ImGuiPopupFlags_AnyPopupLevel );
    if( context_open || help_open ) {
        ImGui::ClosePopupToLevel( 0, true );
    }
}

auto rect_from_last_item() -> ui2::world::layout_rect
{
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    return ui2::world::layout_rect{
        .x = min.x, .y = min.y,
        .width = std::max( 0.0f, max.x - min.x ),
        .height = std::max( 0.0f, max.y - min.y ),
    };
}

auto adjacent( const avatar &you, const tripoint_bub_ms &p ) -> bool
{
    return square_dist( p.xy(), you.bub_pos().xy() ) <= 1;
}

auto inside_for( const avatar &you ) -> bool
{
    return !get_map().is_outside( you.bub_pos() );
}

auto can_open_at( const avatar &you, const tripoint_bub_ms &p ) -> bool
{
    return get_map().can_open_door( &you, p, inside_for( you ) );
}

auto can_close_at( const avatar &you, const tripoint_bub_ms &p ) -> bool
{
    map &here = get_map();
    if( const optional_vpart_position vp = here.veh_at( p ) ) {
        const bool outside =
            veh_pointer_or_null( here.veh_at( you.bub_pos() ) ) != &vp->vehicle();
        if( vp->vehicle().next_part_to_close( vp->part_index(), outside ) >= 0 ) {
            return true;
        }
    }
    return here.close_door( p, inside_for( you ), true );
}

auto has_items_at( const tripoint_bub_ms &p ) -> bool
{
    return !pickup::pickup_items_at( p ).empty();
}

auto item_stack_count_at( const tripoint_bub_ms &p ) -> size_t
{
    const std::vector<item *> items = pickup::pickup_items_at( p );
    size_t total = 0;
    for( const item *it : items ) {
        if( it != nullptr ) {
            total += static_cast<size_t>( std::max( 1, it->count() ) );
        }
    }
    return total;
}

auto is_locked_tile( const tripoint_bub_ms &p ) -> bool
{
    map &here = get_map();
    if( here.has_flag( "LOCKED", p ) ) {
        return true;
    }
    const auto lockpickable = []( const auto &result ) -> bool {
        return !result.str().empty() && !result.is_null();
    };
    if( lockpickable( here.ter( p )->lockpick_result ) ) {
        return true;
    }
    if( lockpickable( here.furn( p )->lockpick_result ) ) {
        return true;
    }
    if( const optional_vpart_position vp = here.veh_at( p ) ) {
        const auto lock = vp.part_with_feature( "DOOR_LOCKING", true );
        return lock.has_value() && lock->part().enabled;
    }
    return false;
}

auto can_move_up_at( const tripoint_bub_ms &p ) -> bool
{
    map &here = get_map();
    const avatar &you = get_avatar();
    if( here.has_flag( "SWIMMABLE", p ) && here.has_flag( "DEEP_WATER", p ) ) {
        return you.swim_speed() < 500 || you.is_wearing( itype_id( "swim_fins" ) ) ||
               you.has_trait_flag( trait_flag_mutation_swim );
    }
    return here.has_flag( "GOES_UP", p );
}

auto can_move_down_at( const tripoint_bub_ms &p ) -> bool
{
    map &here = get_map();
    const avatar &you = get_avatar();
    if( here.has_flag( "SWIMMABLE", p ) && here.has_flag( "DEEP_WATER", p ) ) {
        return !you.is_underwater() && !you.worn_with_flag( flag_FLOTATION );
    }
    return here.has_flag( "GOES_DOWN", p );
}

auto has_corpse_at( const tripoint_bub_ms &p ) -> bool
{
    for( const item *it : get_map().i_at( p ) ) {
        if( it != nullptr && it->is_corpse() ) {
            return true;
        }
    }
    return false;
}

auto has_hostile_monster_at( const tripoint_bub_ms &p ) -> bool
{
    const monster *mon = g != nullptr ? g->critter_at<monster>( p ) : nullptr;
    return mon != nullptr && mon->attitude_to( get_avatar() ) == Attitude::A_HOSTILE;
}

auto has_ranged_weapon( const avatar &you ) -> bool
{
    return you.is_armed() &&
           ( you.primary_weapon().is_gun() || you.primary_weapon().reach_range( you ) > 1 );
}

auto vehicle_controls_reachable( const tripoint_bub_ms &target,
                                 const tripoint_bub_ms &from ) -> bool
{
    map &here = get_map();
    const optional_vpart_position target_vp = here.veh_at( target );
    if( !target_vp ) {
        return false;
    }
    const vehicle *const target_vehicle = &target_vp->vehicle();
    for( const tripoint_bub_ms &pos : here.points_in_radius( from, 1 ) ) {
        const optional_vpart_position vp = here.veh_at( pos );
        if( !vp || &vp->vehicle() != target_vehicle ) {
            continue;
        }
        const vehicle &veh = vp->vehicle();
        if( veh.avail_part_with_feature( vp->part_index(), "CONTROLS", true ) >= 0 ||
            veh.avail_part_with_feature( vp->part_index(), "CONTROL_ANIMAL", true ) >= 0 ) {
            return true;
        }
    }
    return false;
}

auto action_id_string( ui2::world::action_kind kind ) -> const char *
{
    switch( kind ) {
        case ui2::world::action_kind::examine:
            return "examine";
        case ui2::world::action_kind::pickup:
            return "pickup";
        case ui2::world::action_kind::open:
            return "open";
        case ui2::world::action_kind::close:
            return "close";
        case ui2::world::action_kind::walk_to:
            return "walk_to";
        case ui2::world::action_kind::unlock:
            return "unlock";
        case ui2::world::action_kind::move_up:
            return "move_up";
        case ui2::world::action_kind::move_down:
            return "move_down";
        case ui2::world::action_kind::butcher:
            return "butcher";
        case ui2::world::action_kind::pickup_all:
            return "pickup_all";
        case ui2::world::action_kind::talk_trade:
            return "talk_trade";
        case ui2::world::action_kind::control_vehicle:
            return "control_vehicle";
        case ui2::world::action_kind::fire:
            return "fire";
        case ui2::world::action_kind::none:
        default:
            return "";
    }
}

auto action_key_string( ui2::world::action_kind kind ) -> const char *
{
    switch( kind ) {
        case ui2::world::action_kind::examine:
            return "E";
        case ui2::world::action_kind::pickup:
            return "G";
        case ui2::world::action_kind::open:
            return "O";
        case ui2::world::action_kind::close:
            return "C";
        case ui2::world::action_kind::walk_to:
            return "W";
        default:
            return "";
    }
}

auto window_label( ui2::world::action_kind kind, const tripoint_bub_ms &p,
                   const ter_str_id &terrain ) -> const char *
{
    map &here = get_map();
    if( const optional_vpart_position vp = here.veh_at( p ) ) {
        if( vp.part_with_feature( "CURTAIN", false ).has_value() ) {
            return kind == ui2::world::action_kind::open ? _( "拉开窗帘" ) : _( "拉上窗帘" );
        }
    }
    if( kind == ui2::world::action_kind::open ) {
        if( terrain == ter_str_id( "t_curtains" ) ) {
            return _( "拉开窗帘" );
        }
        if( terrain == ter_str_id( "t_window_domestic" ) ) {
            return _( "打开窗户" );
        }
        if( here.has_flag( "BARRICADABLE_WINDOW_CURTAINS", p ) ||
            here.furn( p ).id().str().find( "curtain" ) != std::string::npos ) {
            return _( "拉开窗帘" );
        }
        return here.has_flag( "WINDOW", p ) ? _( "打开窗户" ) : _( "开门" );
    }
    if( terrain == ter_str_id( "t_window_domestic" ) ) {
        return _( "拉上窗帘" );
    }
    if( terrain == ter_str_id( "t_window_open" ) ) {
        return _( "关闭窗户" );
    }
    if( terrain == ter_str_id( "t_curtains" ) ) {
        return _( "拉上窗帘" );
    }
    if( here.has_flag( "BARRICADABLE_WINDOW_CURTAINS", p ) ||
        here.furn( p ).id().str().find( "curtain" ) != std::string::npos ) {
        return _( "拉上窗帘" );
    }
    return here.has_flag( "WINDOW", p ) ? _( "关闭窗户" ) : _( "关门" );
}

auto generic_action_label( ui2::world::action_kind kind ) -> const char *
{
    switch( kind ) {
        case ui2::world::action_kind::open:
            return _( "开门" );
        case ui2::world::action_kind::close:
            return _( "关门" );
        case ui2::world::action_kind::examine:
            return _( "查看" );
        case ui2::world::action_kind::pickup:
            return _( "拾取" );
        case ui2::world::action_kind::walk_to:
            return _( "走到" );
        case ui2::world::action_kind::unlock:
            return _( "撬锁/解锁" );
        case ui2::world::action_kind::move_up:
            return _( "上楼" );
        case ui2::world::action_kind::move_down:
            return _( "下楼" );
        case ui2::world::action_kind::butcher:
            return _( "屠宰" );
        case ui2::world::action_kind::pickup_all:
            return _( "全部拾取" );
        case ui2::world::action_kind::talk_trade:
            return _( "对话 / 交易" );
        case ui2::world::action_kind::control_vehicle:
            return _( "控制/驾驶车辆" );
        case ui2::world::action_kind::fire:
            return _( "瞄准 / 射击" );
        case ui2::world::action_kind::none:
        default:
            return "";
    }
}

auto action_label( ui2::world::action_kind kind, const tripoint_bub_ms &p ) -> const char *
{
    switch( kind ) {
        case ui2::world::action_kind::open:
        case ui2::world::action_kind::close:
            return window_label( kind, p, get_map().ter( p ).id() );
        default:
            return generic_action_label( kind );
    }
}

auto extra_applicable( ui2::world::action_kind kind, const tripoint_bub_ms &p ) -> bool
{
    map &here = get_map();
    if( !here.inbounds( p ) || !world_ready_now() || !get_avatar().sees( p ) ) {
        return false;
    }
    switch( kind ) {
        case ui2::world::action_kind::unlock:
            return is_locked_tile( p );
        case ui2::world::action_kind::move_up:
            return can_move_up_at( p );
        case ui2::world::action_kind::move_down:
            return can_move_down_at( p );
        case ui2::world::action_kind::butcher:
            return has_corpse_at( p ) && can_butcher_at( p );
        case ui2::world::action_kind::pickup_all:
            return item_stack_count_at( p ) > 1;
        case ui2::world::action_kind::talk_trade: {
            const npc *who = g != nullptr ? g->critter_at<npc>( p ) : nullptr;
            return who != nullptr && !who->is_enemy();
        }
        case ui2::world::action_kind::control_vehicle:
            return static_cast<bool>( here.veh_at( p ) );
        case ui2::world::action_kind::fire:
            return has_hostile_monster_at( p ) && has_ranged_weapon( get_avatar() );
        default:
            return false;
    }
}

auto action_reason_for( ui2::world::action_kind kind, const tripoint_bub_ms &p ) -> std::string
{
    if( kind == ui2::world::action_kind::none ) {
        return {};
    }
    if( !world_ready_now() ) {
        return _( "世界尚未载入" );
    }
    if( !get_map().inbounds( p ) ) {
        return _( "看不到这个地块" );
    }
    const avatar &you = get_avatar();
    const bool seen = you.sees( p );
    const bool near = adjacent( you, p );
    if( !seen ) {
        return _( "看不到这个地块" );
    }
    switch( kind ) {
        case ui2::world::action_kind::examine:
            if( !near ) {
                return _( "太远，需站在相邻格" );
            }
            return {};
        case ui2::world::action_kind::pickup:
            if( !near ) {
                return _( "太远，需站在相邻格" );
            }
            if( !has_items_at( p ) ) {
                return _( "这里没有可拾取的物品" );
            }
            return {};
        case ui2::world::action_kind::open:
            if( !near ) {
                return _( "太远，需站在相邻格" );
            }
            if( !can_open_at( you, p ) ) {
                return _( "这里没有可打开的门/窗/窗帘" );
            }
            return {};
        case ui2::world::action_kind::close:
            if( !near ) {
                return _( "太远，需站在相邻格" );
            }
            if( !can_close_at( you, p ) ) {
                return _( "这里没有可关闭的门/窗/窗帘" );
            }
            return {};
        case ui2::world::action_kind::walk_to:
            if( p == you.bub_pos() ) {
                return _( "你已经站在这个地块上" );
            }
            if( !get_map().passable( p ) ) {
                return _( "走不到：目标格不可通行（家具/墙体阻挡）" );
            }
            return {};
        case ui2::world::action_kind::unlock:
            if( !near ) {
                return _( "太远，需站在相邻格" );
            }
            if( !is_locked_tile( p ) ) {
                return _( "这里没有上锁的门或锁" );
            }
            return {};
        case ui2::world::action_kind::move_up:
            if( p != you.bub_pos() ) {
                return _( "需站在楼梯或梯子上" );
            }
            if( !can_move_up_at( p ) ) {
                return _( "这里没有向上的楼梯或梯子" );
            }
            return {};
        case ui2::world::action_kind::move_down:
            if( p != you.bub_pos() ) {
                return _( "需站在楼梯或梯子上" );
            }
            if( !can_move_down_at( p ) ) {
                return _( "这里没有向下的楼梯或梯子" );
            }
            return {};
        case ui2::world::action_kind::butcher:
            if( p != you.bub_pos() ) {
                return _( "需站在尸体所在格" );
            }
            if( !has_corpse_at( p ) || !can_butcher_at( p ) ) {
                return _( "这里没有可屠宰的尸体或缺少屠宰工具" );
            }
            return {};
        case ui2::world::action_kind::pickup_all: {
            if( !near ) {
                return _( "太远，需站在相邻格" );
            }
            const size_t count = item_stack_count_at( p );
            if( count == 0 && get_map().has_flag( "SEALED", p ) && get_map().has_items( p ) ) {
                return _( "物品被封存在内部，无法拾取" );
            }
            if( count <= 1 ) {
                return _( "这里没有多件可拾取的物品" );
            }
            return {};
        }
        case ui2::world::action_kind::talk_trade: {
            if( !near ) {
                return _( "太远，需站在相邻格" );
            }
            const npc *who = g != nullptr ? g->critter_at<npc>( p ) : nullptr;
            if( who == nullptr || who->is_enemy() ) {
                return _( "这里没有可对话的 NPC" );
            }
            return {};
        }
        case ui2::world::action_kind::control_vehicle: {
            if( !near ) {
                return _( "太远，需靠近载具" );
            }
            const optional_vpart_position vp = get_map().veh_at( p );
            if( !vp ) {
                return _( "这里没有载具" );
            }
            if( !vehicle_controls_reachable( p, you.bub_pos() ) ) {
                return _( "够不到这辆载具的控制装置" );
            }
            return {};
        }
        case ui2::world::action_kind::fire:
            if( !has_hostile_monster_at( p ) ) {
                return _( "这里没有可瞄准的敌人" );
            }
            if( !has_ranged_weapon( you ) ) {
                return _( "需要手持远程武器" );
            }
            return {};
        case ui2::world::action_kind::none:
        default:
            return {};
    }
}

auto action_reason( ui2::world::action_kind kind ) -> std::string
{
    if( kind == ui2::world::action_kind::none ) {
        return {};
    }
    if( !g_selected ) {
        return _( "先在地图上选择一个地块" );
    }
    return action_reason_for( kind, *g_selected );
}

auto queue( ui2::world::action_kind kind ) -> void
{
    if( !g_selected ) {
        return;
    }
    const std::string reason = action_reason( kind );
    if( !reason.empty() ) {
        ui2::world::set_result( reason, true );
        return;
    }
    g_request.kind = kind;
    g_request.target = *g_selected;
}

auto queue_default() -> void
{
    if( !g_selected ) {
        return;
    }
    const ui2::world::action_kind kind = ui2::world::default_action_for( *g_selected );
    if( kind != ui2::world::action_kind::none ) {
        queue( kind );
        return;
    }
    const std::vector<ui2::world::tile_action_item> items =
        ui2::world::world_tile_action_catalog( *g_selected );
    for( const ui2::world::tile_action_item &item : items ) {
        if( !item.reason.empty() ) {
            ui2::world::set_result( item.reason, true );
            return;
        }
    }
}

auto move_selection( int dx, int dy, int dz ) -> void
{
    if( !world_ready_now() ) {
        return;
    }
    if( !g_selected ) {
        g_selected = get_avatar().bub_pos();
    }
    tripoint_bub_ms p = *g_selected;
    p.x() += dx;
    p.y() += dy;
    p.z() += dz;
    if( get_map().inbounds( p ) ) {
        g_selected = p;
        g_result.clear();
    }
}

auto context_from_state() -> ui2::world::keybar_context
{
    return ui2::world::keybar_context{
        .world_ready = world_ready_now(),
        .has_selection = g_selected.has_value(),
        .has_hover = g_hover.has_value(),
        .has_result = !g_result.empty(),
        .context_menu_open = context_menu_active(),
        .help_open = help_layer_open(),
    };
}

auto bar_action_for( const ui2::world::key_entry &entry,
                     const ui2::world::keybar_context &context ) -> std::string
{
    if( entry.id == ui2::world::key_id::dismiss ) {
        if( context.help_open ) {
            return _( "关闭键位表" );
        }
        if( context.context_menu_open ) {
            return _( "关闭菜单" );
        }
        if( context.has_selection ) {
            return _( "清除选格" );
        }
        if( context.has_result ) {
            return _( "清除提示" );
        }
        return _( "关闭面板" );
    }
    return entry.bar_action;
}

auto context_menu_entry_enabled( const std::vector<ui2::world::tile_action_item> &items,
                                 int index ) -> bool
{
    if( index < 0 || index > static_cast<int>( items.size() ) ) {
        return false;
    }
    if( index == static_cast<int>( items.size() ) ) {
        return true;
    }
    return items[static_cast<size_t>( index )].enabled;
}

auto context_menu_first_enabled( const std::vector<ui2::world::tile_action_item> &items ) -> int
{
    for( int index = 0; index < static_cast<int>( items.size() ); ++index ) {
        if( items[static_cast<size_t>( index )].enabled ) {
            return index;
        }
    }
    return static_cast<int>( items.size() );
}

auto context_menu_move_cursor( const std::vector<ui2::world::tile_action_item> &items,
                               int delta ) -> void
{
    const int total = static_cast<int>( items.size() ) + 1;
    if( total <= 0 || delta == 0 ) {
        return;
    }
    int start = g_context_cursor;
    if( start < 0 || start >= total ) {
        start = delta > 0 ? -1 : total;
    }
    for( int step = 1; step <= total; ++step ) {
        int index = ( start + delta * step ) % total;
        if( index < 0 ) {
            index += total;
        }
        if( context_menu_entry_enabled( items, index ) ) {
            g_context_cursor = index;
            return;
        }
    }
}

auto context_menu_activate_cursor( const std::vector<ui2::world::tile_action_item> &items ) -> void
{
    if( g_context_cursor < 0 || g_context_cursor > static_cast<int>( items.size() ) ) {
        g_context_cursor = context_menu_first_enabled( items );
    }
    const int cursor = g_context_cursor;
    if( !context_menu_entry_enabled( items, cursor ) ) {
        return;
    }
    if( cursor == static_cast<int>( items.size() ) ) {
        g_context_open = false;
        g_context_requested = false;
        g_context_close_requested = popup_open_by_id( g_context_popup_id );
        g_context_cursor = -1;
        return;
    }
    queue( items[static_cast<size_t>( cursor )].kind );
    g_context_open = false;
    g_context_requested = false;
    g_context_close_requested = popup_open_by_id( g_context_popup_id );
    g_context_cursor = -1;
}

auto draw_tile_contents( const tripoint_bub_ms &p ) -> void
{
    map &here = get_map();
    const tripoint_abs_ms p_abs = bub_to_abs( p );
    ImGui::TextWrapped( "(%d, %d, %d)  ·  绝对 (%d, %d, %d)", p.x(), p.y(), p.z(),
                        p_abs.x(), p_abs.y(), p_abs.z() );

    const ter_id terrain = here.ter( p );
    if( terrain ) {
        ImGui::TextWrapped( "地形：%s", terrain->name().c_str() );
        ImGui::TextDisabled( "  %s", terrain.id().str().c_str() );
    }
    const furn_id furn = here.furn( p );
    if( furn ) {
        ImGui::TextWrapped( "家具：%s", furn.obj().name().c_str() );
        ImGui::TextDisabled( "  %s", furn.id().str().c_str() );
    }

    const optional_vpart_position vp = here.veh_at( p );
    if( vp ) {
        ImGui::TextWrapped( "载具：%s", ui2::plain_text( vp->vehicle().disp_name() ).c_str() );
    }

    if( const zone_data *zone = zone_manager::get_manager().get_zone_at( p_abs ) ) {
        ImGui::TextWrapped( "区域：%s（%s，%s）", zone->get_name().c_str(),
                            zone->get_type().c_str(), zone->get_enabled() ? "启用" : "停用" );
    }

    const map_stack items = here.i_at( p );
    if( !items.empty() ) {
        ImGui::Separator();
        ImGui::Text( "地面物品：%u 件", static_cast<unsigned>( items.size() ) );
        if( ImGui::BeginChild( "##world_items", ImVec2( 0.0f, 88.0f ), true,
                               ImGuiWindowFlags_NoNavInputs ) ) {
            unsigned shown = 0;
            for( const item *it : items ) {
                ImGui::BulletText( "%s ×%d",
                                   ui2::plain_text( it->type_name( it->count() ) ).c_str(),
                                   it->count() );
                if( ++shown >= 8 ) {
                    if( items.size() > shown ) {
                        ImGui::TextDisabled( "  …还有 %u 件",
                                             static_cast<unsigned>( items.size() - shown ) );
                    }
                    break;
                }
            }
        }
        ImGui::EndChild();
    }

    Creature *critter = g->critter_at<Creature>( p );
    if( critter != nullptr ) {
        ImGui::Separator();
        if( npc *who = dynamic_cast<npc *>( critter ) ) {
            ImGui::TextWrapped( "NPC：%s", who->get_name().c_str() );
            ImGui::TextDisabled( "  态度：%s", npc_attitude_name( who->get_attitude() ).c_str() );
        } else {
            ImGui::TextWrapped( "生物：%s", ui2::plain_text( critter->disp_name() ).c_str() );
        }
    }
}

auto draw_inline_actions( const std::vector<ui2::world::tile_action_item> &actions ) -> void
{
    const ImGuiStyle &style = ImGui::GetStyle();
    const float button_height = std::max( 28.0f, ImGui::GetFrameHeight() + 4.0f );
    const float region_right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    ImGui::BeginGroup();
    for( size_t i = 0; i < actions.size(); ++i ) {
        const ui2::world::tile_action_item &act = actions[i];
        const float min_width = act.kind == ui2::world::action_kind::open ||
                                act.kind == ui2::world::action_kind::close ? 72.0f : 58.0f;
        const float text_width = ImGui::CalcTextSize( act.label.c_str() ).x +
                                 style.FramePadding.x * 2.0f + 8.0f;
        const float width = std::max( min_width, text_width );
        if( i > 0 ) {
            const float next_x = ImGui::GetItemRectMax().x + style.ItemSpacing.x;
            if( next_x + width <= region_right ) {
                ImGui::SameLine();
            }
        }
        ImGui::BeginDisabled( !act.enabled );
        const std::string btn_id = act.label + "###world_act_" + act.action_id;
        if( ImGui::Button( btn_id.c_str(), ImVec2( width, button_height ) ) ) {
            queue( act.kind );
        }
        ImGui::EndDisabled();
        if( ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) && !act.reason.empty() ) {
            ImGui::SetTooltip( "%s", act.reason.c_str() );
        }
    }
    ImGui::EndGroup();
    g_layout.actions = rect_from_last_item();
}

auto draw_hover_action_directory( const std::vector<ui2::world::tile_action_item> &actions ) -> void
{
    std::string available;
    for( const ui2::world::tile_action_item &act : actions ) {
        if( !act.enabled ) {
            continue;
        }
        if( !available.empty() ) {
            available += " · ";
        }
        available += act.label;
        if( !act.key_label.empty() ) {
            available += " (" + act.key_label + ")";
        }
    }
    ImGui::Separator();
    if( !available.empty() ) {
        ImGui::TextWrapped( "选中后可用动作：%s", available.c_str() );
    } else {
        ImGui::TextDisabled( "选中后暂无直接可用动作（可先走到相邻格）" );
    }
}

auto draw_key_table( const ImVec2 &display ) -> void
{
    const std::string help_title = std::string( _( "键位表" ) ) + "##world";
    if( g_help_open && g_help_open_requested ) {
        g_help_popup_id = ImGui::GetCurrentWindow()->GetID( help_title.c_str() );
        ImGui::OpenPopup( help_title.c_str() );
        g_help_open_requested = false;
    }
    if( help_layer_open() || g_help_close_requested ) {
        const ui2::layout::panel_placement key_table_placement = ui2::layout::centered_panel_placement( {
            .display = display,
            .size = ui2::layout::key_table_size( display, ImGui::GetStyle().FontScaleMain ),
            .top = ui2::shell::workspace_top(),
        } );
        ImGui::SetNextWindowPos( key_table_placement.pos, ImGuiCond_Always );
        ImGui::SetNextWindowSize( key_table_placement.size, ImGuiCond_Always );
        if( ImGui::BeginPopupModal( help_title.c_str(), nullptr,
                                    ImGuiWindowFlags_NoSavedSettings ) ) {
            ImGui::TextDisabled( "%s", _( "键位表 · Esc 关闭，保持当前选格不变" ) );
            const std::pair<ui2::world::key_group, const char *> groups[] = {
                { ui2::world::key_group::nav, _( "选格导航" ) },
                { ui2::world::key_group::action, _( "地块动作" ) },
                { ui2::world::key_group::menu, _( "右键菜单" ) },
                { ui2::world::key_group::panel, _( "面板" ) },
            };
            if( ImGui::BeginChild( "##world_keytable",
                                   ImVec2( 0.0f, -ui2::layout::key_table_footer_height( 1, 1 ) ),
                                   false ) ) {
                for( const auto &[group, title] : groups ) {
                    ImGui::Spacing();
                    ImGui::SeparatorText( title );
                    for( const ui2::world::key_entry &entry : ui2::world::key_table_entries() ) {
                        if( entry.id != ui2::world::key_id::all_bindings && entry.group == group ) {
                            ImGui::Text( "%s —— %s", entry.label.c_str(), entry.action.c_str() );
                        }
                    }
                }
            }
            ImGui::EndChild();
            ImGui::Separator();
            ImGui::TextDisabled( "%s", _( "关闭后当前选中的地块保持不变。" ) );
            const ui2::world::key_entry footer = ui2::world::key_table_all_bindings();
            const std::string footer_button =
                std::string( footer.action ) + "##world_all_bindings";
            if( ImGui::Button( footer_button.c_str() ) ) {
                ui2::world::activate_key_table_all_bindings();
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
    g_context_menu_state = {};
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
    if( !g_selected ) {
        clear_context_menu();
        return;
    }
    const std::vector<ui2::world::tile_action_item> menu_items =
        ui2::world::tile_actions_for( *g_selected );

    if( !sdl_menu_key_this_frame && !g_context_close_requested ) {
        if( ImGui::IsKeyPressed( ImGuiKey_Escape, false ) ) {
            g_context_close_requested = true;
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
    text_width = std::max( text_width, ImGui::CalcTextSize( _( "地块动作" ) ).x );
    for( const ui2::world::tile_action_item &act : menu_items ) {
        text_width = std::max( text_width, ImGui::CalcTextSize( act.label.c_str() ).x );
    }
    // Conservative estimate for clamping so the menu never overflows either
    // edge at 1920x1080 or 1366x768.
    const ImVec2 estimate(
        text_width + menu_style.FramePadding.x * 2.0f + menu_style.WindowPadding.x * 2.0f + 64.0f,
        ( static_cast<float>( menu_items.size() ) + 2.0f ) *
        ( ImGui::GetTextLineHeightWithSpacing() + 4.0f ) +
        menu_style.WindowPadding.y * 2.0f + 36.0f );
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImVec2 menu_pos = g_context_pos;
    if( menu_pos.x + estimate.x > display.x ) {
        menu_pos.x = g_context_pos.x - estimate.x;
    }
    if( menu_pos.y + estimate.y > display.y ) {
        menu_pos.y = g_context_pos.y - estimate.y;
    }
    menu_pos.x = std::clamp( menu_pos.x, 0.0f, std::max( 0.0f, display.x - estimate.x ) );
    const float min_menu_y = ui2::shell::workspace_top();
    menu_pos.y = std::clamp( menu_pos.y, min_menu_y,
                             std::max( min_menu_y, display.y - estimate.y ) );
    ImGui::SetNextWindowPos( menu_pos, ImGuiCond_Always );

    if( !ImGui::BeginPopup( k_context_popup_id, ImGuiWindowFlags_NoNavInputs ) ) {
        g_context_open = false;
        g_context_close_requested = false;
        g_context_cursor = -1;
        g_context_popup_id = 0;
        return;
    }

    g_context_open = true;
    g_context_menu_state.valid = true;
    g_context_menu_state.open = true;
    const ImVec2 win_pos = ImGui::GetWindowPos();
    const ImVec2 win_size = ImGui::GetWindowSize();
    g_context_menu_state.window = ui2::world::layout_rect{
        .x = win_pos.x, .y = win_pos.y, .width = win_size.x, .height = win_size.y,
    };

    if( g_context_cursor < 0 || g_context_cursor > static_cast<int>( menu_items.size() ) ) {
        g_context_cursor = context_menu_first_enabled( menu_items );
    }

    ImGui::TextDisabled( "%s", _( "地块动作" ) );
    ImGui::Separator();

    bool close_now = g_context_close_requested;
    for( size_t index = 0; index < menu_items.size(); ++index ) {
        const ui2::world::tile_action_item &act = menu_items[index];
        ImGui::BeginDisabled( !act.enabled );
        const std::string menu_label = act.label + "###world_ctx_" + act.action_id;
        const bool chosen = ImGui::MenuItem( menu_label.c_str(), act.key_label.c_str() );
        if( !act.enabled && !act.reason.empty() &&
            ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) ) {
            ImGui::SetTooltip( "%s", act.reason.c_str() );
        }
        ImGui::EndDisabled();

        const ui2::world::layout_rect item_rect = rect_from_last_item();
        g_context_menu_state.items.push_back( ui2::world::context_menu_item_state{
            .kind = act.kind,
            .action_id = act.action_id,
            .label = act.label,
            .key_label = act.key_label,
            .enabled = act.enabled,
            .reason = act.reason,
            .rect = item_rect,
        } );
        if( g_context_cursor == static_cast<int>( index ) ) {
            ImGui::GetWindowDrawList()->AddRect(
                ImVec2( item_rect.x, item_rect.y ),
                ImVec2( item_rect.x + item_rect.width, item_rect.y + item_rect.height ),
                ImGui::GetColorU32( ui2::style::accent ), 0.0f, 0, 1.5f );
        }
        if( chosen && !close_now && act.enabled ) {
            queue( act.kind );
            close_now = true;
        }
    }

    ImGui::Separator();
    const bool cancel_chosen = ImGui::MenuItem( cancel_label );
    const ui2::world::layout_rect cancel_rect = rect_from_last_item();
    g_context_menu_state.cancel_visible = true;
    g_context_menu_state.cancel_rect = cancel_rect;
    if( g_context_cursor == static_cast<int>( menu_items.size() ) ) {
        ImGui::GetWindowDrawList()->AddRect(
            ImVec2( cancel_rect.x, cancel_rect.y ),
            ImVec2( cancel_rect.x + cancel_rect.width, cancel_rect.y + cancel_rect.height ),
            ImGui::GetColorU32( ui2::style::accent ), 0.0f, 0, 1.5f );
    }
    g_context_menu_state.cursor = g_context_cursor;

    if( cancel_chosen || close_now ) {
        ImGui::CloseCurrentPopup();
        g_context_open = false;
        g_context_close_requested = false;
        g_context_cursor = -1;
        g_context_popup_id = 0;
        g_context_menu_state.open = false;
    }
    ImGui::EndPopup();
}

auto normalize_key( int sdl_key ) -> int
{
    if( sdl_key >= 'A' && sdl_key <= 'Z' ) {
        return std::tolower( sdl_key );
    }
    return sdl_key;
}

} // namespace

namespace ui2
{
namespace world
{

auto layout_rect::valid() const -> bool
{
    return width > 0.0f && height > 0.0f;
}

auto layout_rect::intersects( const layout_rect &other ) const -> bool
{
    return x < other.x + other.width && other.x < x + width &&
           y < other.y + other.height && other.y < y + height;
}

auto is_open() -> bool
{
    return g_open;
}

auto mouse_over_panel( float x, float y ) -> bool
{
    return g_open && x >= g_panel_min.x && x <= g_panel_max.x &&
           y >= g_panel_min.y && y <= g_panel_max.y;
}

void set_open( bool open )
{
    g_open = open;
    cata_imgui::set_mouse_passthrough( open );
    if( !open ) {
        g_hover.reset();
        g_selected.reset();
        g_request = request{};
        g_result.clear();
        g_result_error = false;
        g_keybar_shown.clear();
        g_inline_actions.clear();
        g_hover_actions.clear();
        g_layout = {};
        close_world_popups();
        clear_context_menu();
        clear_help_layer();
    }
}

void set_hover( const tripoint_bub_ms &pos )
{
    g_hover = pos;
}

void clear_hover()
{
    g_hover.reset();
}

void on_left_click( const tripoint_bub_ms &pos )
{
    if( context_menu_active() ) {
        g_context_open = false;
        g_context_requested = false;
        g_context_close_requested = true;
        g_context_cursor = -1;
    }
    if( !g_open ) {
        // Without the companion panel there is no visible selection UI: a map
        // left click runs the catalog's default action directly.
        g_selected = pos;
        g_result.clear();
        queue_default();
        return;
    }
    if( !g_selected || *g_selected != pos ) {
        g_selected = pos;
        g_result.clear();
        return;
    }
    queue_default();
}

void on_right_click( const tripoint_bub_ms &pos )
{
    g_selected = pos;
    g_result.clear();
    if( help_layer_open() ) {
        g_help_open = false;
        g_help_open_requested = false;
        g_help_close_requested = popup_open_by_id( g_help_popup_id );
    }
    if( ImGui::GetCurrentContext() != nullptr ) {
        g_context_pos = ImGui::GetIO().MousePos;
    }
    g_context_requested = true;
    g_context_close_requested = false;
    g_context_cursor = -1;
    // Opening the menu turns off SDL text input for every other owner right
    // away instead of waiting for the next frame.
    cata_imgui::sync_text_input_to_owner();
}

void on_overlay_hidden()
{
    close_world_popups();
    clear_context_menu();
    clear_help_layer();
    clear_hover();
    g_context_sdl_key_seen = false;
    g_context_pos = ImVec2( 0.0f, 0.0f );
    g_context_menu_state = {};
    // The overlay is hidden; the world panel keeps its logical open state for
    // the next F10, but no popup may hold SDL mouse capture meanwhile.
    cata_imgui::set_mouse_passthrough( false );
}

auto world_tile_action_catalog( const tripoint_bub_ms &pos ) -> std::vector<tile_action_item>
{
    if( !get_map().inbounds( pos ) ) {
        return {};
    }
    const bool ready = world_ready_now();
    const bool visible = ready && get_avatar().sees( pos );
    const std::array<action_kind, 5> base_kinds = {
        action_kind::examine,
        action_kind::pickup,
        action_kind::open,
        action_kind::close,
        action_kind::walk_to,
    };
    const std::array<action_kind, 8> extra_kinds = {
        action_kind::unlock,
        action_kind::move_up,
        action_kind::move_down,
        action_kind::butcher,
        action_kind::pickup_all,
        action_kind::talk_trade,
        action_kind::control_vehicle,
        action_kind::fire,
    };
    const auto make_item = [&]( action_kind kind ) -> tile_action_item {
        const auto reason = action_reason_for( kind, pos );
        const auto terrain_sensitive = kind == action_kind::open || kind == action_kind::close;
        const auto *label = ready && ( !terrain_sensitive || visible )
                            ? action_label( kind, pos )
                            : generic_action_label( kind );
        return tile_action_item{
            .kind = kind,
            .action_id = action_id_string( kind ),
            .label = label,
            .key_label = action_key_string( kind ),
            .enabled = reason.empty(),
            .reason = reason,
        };
    };
    std::vector<tile_action_item> items;
    items.reserve( base_kinds.size() + extra_kinds.size() );
    for( const action_kind kind : base_kinds ) {
        items.push_back( make_item( kind ) );
    }
    if( visible ) {
        for( const action_kind kind : extra_kinds ) {
            if( extra_applicable( kind, pos ) ) {
                items.push_back( make_item( kind ) );
            }
        }
    }
    return items;
}

auto tile_actions_for( const tripoint_bub_ms &pos ) -> std::vector<tile_action_item>
{
    return world_tile_action_catalog( pos );
}

auto default_action_for( const tripoint_bub_ms &pos ) -> action_kind
{
    const std::vector<tile_action_item> items = world_tile_action_catalog( pos );
    const std::array<action_kind, 13> priority = {
        action_kind::close,
        action_kind::open,
        action_kind::pickup,
        action_kind::examine,
        action_kind::walk_to,
        action_kind::unlock,
        action_kind::move_up,
        action_kind::move_down,
        action_kind::butcher,
        action_kind::pickup_all,
        action_kind::talk_trade,
        action_kind::control_vehicle,
        action_kind::fire,
    };
    for( const action_kind kind : priority ) {
        const auto found = std::ranges::find( items, kind, &tile_action_item::kind );
        if( found != items.end() && found->enabled ) {
            return kind;
        }
    }
    return action_kind::none;
}

auto inline_actions_for_test() -> std::vector<tile_action_item>
{
    return g_inline_actions;
}

auto hover_actions_for_test() -> std::vector<tile_action_item>
{
    return g_hover_actions;
}

auto context_menu_open() -> bool
{
    return context_menu_active();
}

auto context_menu_state_for_test() -> const world_context_menu_state & // *NOPAD*
{
    return g_context_menu_state;
}

auto selected_tile() -> std::optional<tripoint_bub_ms>
{
    return g_selected;
}

auto hovered_tile() -> std::optional<tripoint_bub_ms>
{
    return g_hover;
}

auto last_result() -> std::string
{
    return g_result;
}

auto preferred_panel_rect( float display_w, float display_h, float font_scale ) -> layout_rect
{
    const float margin = ui2::layout::panel_margin;
    const float scale = std::max( 1.0f, font_scale );
    // Place the companion panel over the map's upper-right quadrant, clear of
    // the character sidebar and the shell top bar, clamped inside the display.
    const float top = std::max( 116.0f, ui2::shell::workspace_top() );
    const ImVec2 size = layout::fit_panel_below( {
        .display = ImVec2( display_w, display_h ),
        .requested = ImVec2( 460.0f * scale, 580.0f * scale ),
        .top = top,
        .margin = margin,
    } );
    const float x = std::clamp( display_w - 1100.0f, margin,
                                std::max( margin, display_w - size.x - margin ) );
    return layout_rect{ .x = x, .y = top, .width = size.x, .height = size.y };
}

auto last_layout() -> panel_layout
{
    return g_layout;
}

auto key_catalog() -> std::vector<key_entry>
{
    std::vector<key_entry> keys;
    keys.reserve( 18 );

    keys.push_back( { .id = key_id::move_up, .group = key_group::nav,
                      .label = "↑", .action = _( "选中格上移一格" ),
                      .bar_action = _( "上移" ), .sdl_key = SDLK_UP } );
    keys.push_back( { .id = key_id::move_down, .group = key_group::nav,
                      .label = "↓", .action = _( "选中格下移一格" ),
                      .bar_action = _( "下移" ), .sdl_key = SDLK_DOWN } );
    keys.push_back( { .id = key_id::move_left, .group = key_group::nav,
                      .label = "←", .action = _( "选中格左移一格" ),
                      .bar_action = _( "左移" ), .sdl_key = SDLK_LEFT } );
    keys.push_back( { .id = key_id::move_right, .group = key_group::nav,
                      .label = "→", .action = _( "选中格右移一格" ),
                      .bar_action = _( "右移" ), .sdl_key = SDLK_RIGHT } );
    keys.push_back( { .id = key_id::level_down, .group = key_group::nav,
                      .label = "Shift+<", .action = _( "选中格下切一层" ),
                      .bar_action = _( "下层" ), .sdl_key = SDLK_COMMA,
                      .require_shift = true } );
    keys.push_back( { .id = key_id::level_up, .group = key_group::nav,
                      .label = "Shift+>", .action = _( "选中格上切一层" ),
                      .bar_action = _( "上层" ), .sdl_key = SDLK_PERIOD,
                      .require_shift = true } );

    keys.push_back( { .id = key_id::act_examine, .group = key_group::action,
                      .label = "E", .action = _( "查看当前选中地块" ),
                      .bar_action = _( "查看" ), .sdl_key = 'e' } );
    keys.push_back( { .id = key_id::act_pickup, .group = key_group::action,
                      .label = "G", .action = _( "拾取当前选中地块物品" ),
                      .bar_action = _( "拾取" ), .sdl_key = 'g' } );
    keys.push_back( { .id = key_id::act_open, .group = key_group::action,
                      .label = "O", .action = _( "打开当前选中地块门/窗/窗帘" ),
                      .bar_action = _( "打开" ), .sdl_key = 'o' } );
    keys.push_back( { .id = key_id::act_close, .group = key_group::action,
                      .label = "C", .action = _( "关闭当前选中地块门/窗/窗帘" ),
                      .bar_action = _( "关闭" ), .sdl_key = 'c' } );
    keys.push_back( { .id = key_id::act_walk_to, .group = key_group::action,
                      .label = "W", .action = _( "走到当前选中地块" ),
                      .bar_action = _( "走到" ), .sdl_key = 'w' } );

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
                      .label = "Esc", .action = _( "逐层退出（键位表→菜单→选格→面板）" ),
                      .bar_action = _( "逐层退出" ), .sdl_key = SDLK_ESCAPE } );
    keys.push_back( { .id = key_id::hide_overlay, .group = key_group::panel,
                      .label = "F10", .action = _( "隐藏界面回到地图" ),
                      .bar_action = _( "隐藏界面" ), .sdl_key = SDLK_F10 } );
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
    if( id == key_id::hide_overlay || id == key_id::dismiss ) {
        return true;
    }
    if( context.help_open ) {
        return id == key_id::help_keys;
    }
    if( context.context_menu_open ) {
        return id == key_id::menu_up || id == key_id::menu_down || id == key_id::menu_confirm;
    }
    if( id == key_id::help_keys ) {
        return true;
    }
    if( !context.world_ready ) {
        return false;
    }
    switch( id ) {
        case key_id::move_up:
        case key_id::move_down:
        case key_id::move_left:
        case key_id::move_right:
        case key_id::level_down:
        case key_id::level_up:
            return true;
        case key_id::act_examine:
        case key_id::act_pickup:
        case key_id::act_open:
        case key_id::act_close:
        case key_id::act_walk_to:
            return context.has_selection;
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
        case key_id::move_up:
        case key_id::move_down:
        case key_id::move_left:
        case key_id::move_right:
        case key_id::level_down:
        case key_id::level_up:
            return key_effect::move_selection;
        case key_id::act_examine:
        case key_id::act_pickup:
        case key_id::act_open:
        case key_id::act_close:
        case key_id::act_walk_to:
            return key_effect::tile_action;
        case key_id::menu_up:
        case key_id::menu_down:
            return key_effect::menu_nav;
        case key_id::menu_confirm:
            return key_effect::menu_activate;
        case key_id::help_keys:
            return key_effect::help;
        case key_id::dismiss:
            return key_effect::dismiss;
        case key_id::hide_overlay:
            return key_effect::overlay;
        default:
            return key_effect::none;
    }
}

auto keybar_entries( const keybar_context &context ) -> std::vector<key_entry>
{
    std::vector<key_entry> shown;
    const key_group order[] = { key_group::nav, key_group::action, key_group::menu,
                                key_group::panel };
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
    const int normalized = normalize_key( sdl_key );
    for( const key_entry &entry : key_catalog() ) {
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

auto keybar_shown_text() -> std::string
{
    return g_keybar_shown;
}

auto keys_help_open() -> bool
{
    return help_layer_open();
}

auto key_table_all_bindings() -> key_entry
{
    const std::vector<key_entry> catalog = key_catalog();
    const auto found = std::ranges::find( catalog, key_id::all_bindings, &key_entry::id );
    return found == catalog.end() ? key_entry{} : *found;
}

auto activate_key_table_all_bindings() -> void
{
    ui2::all_bindings::request_open();
    g_help_open = false;
    g_help_open_requested = false;
    g_help_close_requested = true;
}

auto all_bindings_pending() -> bool
{
    return ui2::all_bindings::is_pending();
}

auto reopen_key_table_after_all_bindings() -> void
{
    ui2::all_bindings::abandon_request();
    ui2::all_bindings::take_reopen_request();
    g_help_open = true;
    g_help_open_requested = true;
    g_help_close_requested = false;
}

auto handle_escape() -> bool
{
    if( help_layer_open() ) {
        g_help_open = false;
        g_help_open_requested = false;
        g_help_close_requested = popup_open_by_id( g_help_popup_id );
        return true;
    }
    if( context_menu_active() ) {
        g_context_open = false;
        g_context_requested = false;
        g_context_close_requested = popup_open_by_id( g_context_popup_id );
        g_context_cursor = -1;
        return true;
    }
    if( g_selected ) {
        g_selected.reset();
        g_result.clear();
        return true;
    }
    if( !g_result.empty() ) {
        g_result.clear();
        return true;
    }
    return false;
}

auto handle_key( int sdl_key, bool shift ) -> bool
{
    if( !g_open && !context_menu_active() ) {
        return false;
    }
    if( foreign_popup_open() ) {
        return false;
    }
    const keybar_context context = context_from_state();
    if( !context.help_open && !context.context_menu_open &&
        sdl_key != SDLK_F1 && sdl_key != SDLK_ESCAPE &&
        ImGui::GetCurrentContext() != nullptr && ImGui::IsAnyItemActive() ) {
        return false;
    }

    const std::optional<key_id> mapped = key_for_key( sdl_key, shift, context );
    if( !mapped.has_value() ) {
        // While our F1 help modal or right-click menu is open, swallow
        // unmapped keys so letters never leak to the map or shell behind them.
        if( context.context_menu_open ) {
            g_context_sdl_key_seen = true;
            return true;
        }
        return context.help_open;
    }

    const key_id id = *mapped;
    const key_effect effect = key_dispatch_effect( id, context );
    if( effect == key_effect::none ) {
        return context.context_menu_open || context.help_open;
    }

    switch( effect ) {
        case key_effect::help:
            if( help_layer_open() ) {
                g_help_open = false;
                g_help_open_requested = false;
                g_help_close_requested = popup_open_by_id( g_help_popup_id );
            } else {
                if( context_menu_active() ) {
                    g_context_open = false;
                    g_context_requested = false;
                    g_context_close_requested = popup_open_by_id( g_context_popup_id );
                    g_context_cursor = -1;
                }
                g_help_open = true;
                g_help_open_requested = true;
                g_help_close_requested = false;
            }
            return true;
        case key_effect::dismiss:
            if( context.context_menu_open ) {
                g_context_sdl_key_seen = true;
            }
            if( handle_escape() ) {
                return true;
            }
            if( !ui2::shell::handle_escape( false ) ) {
                ui2::shell::close_all();
            }
            return true;
        case key_effect::menu_nav:
        case key_effect::menu_activate: {
            g_context_sdl_key_seen = true;
            if( !g_selected ) {
                clear_context_menu();
                return true;
            }
            const std::vector<tile_action_item> items = tile_actions_for( *g_selected );
            if( id == key_id::menu_up ) {
                context_menu_move_cursor( items, -1 );
            } else if( id == key_id::menu_down ) {
                context_menu_move_cursor( items, 1 );
            } else if( id == key_id::menu_confirm ) {
                context_menu_activate_cursor( items );
            }
            return true;
        }
        case key_effect::move_selection:
            switch( id ) {
                case key_id::move_up:
                    move_selection( 0, -1, 0 );
                    return true;
                case key_id::move_down:
                    move_selection( 0, 1, 0 );
                    return true;
                case key_id::move_left:
                    move_selection( -1, 0, 0 );
                    return true;
                case key_id::move_right:
                    move_selection( 1, 0, 0 );
                    return true;
                case key_id::level_down:
                    move_selection( 0, 0, -1 );
                    return true;
                case key_id::level_up:
                    move_selection( 0, 0, 1 );
                    return true;
                default:
                    return false;
            }
        case key_effect::tile_action:
            switch( id ) {
                case key_id::act_examine:
                    queue( action_kind::examine );
                    return true;
                case key_id::act_pickup:
                    queue( action_kind::pickup );
                    return true;
                case key_id::act_open:
                    queue( action_kind::open );
                    return true;
                case key_id::act_close:
                    queue( action_kind::close );
                    return true;
                case key_id::act_walk_to:
                    queue( action_kind::walk_to );
                    return true;
                default:
                    return false;
            }
        case key_effect::overlay:
            return true;
        case key_effect::none:
        default:
            return false;
    }
}

void draw()
{
    if( !g_open ) {
        // With the right-side companion panel collapsed, the shared catalog
        // context menu still draws over the map while the UI2 shell is open.
        const bool sdl_menu_key_this_frame = g_context_sdl_key_seen;
        g_context_sdl_key_seen = false;
        if( context_menu_active() || g_context_close_requested ||
            popup_open_by_id( g_context_popup_id ) ) {
            draw_context_menu( sdl_menu_key_this_frame );
        }
        return;
    }
    if( ui2::all_bindings::take_reopen_request() ) {
        g_help_open = true;
        g_help_open_requested = true;
        g_help_close_requested = false;
    }

    const bool sdl_menu_key_this_frame = g_context_sdl_key_seen;
    g_context_sdl_key_seen = false;

    const ImGuiIO &io = ImGui::GetIO();
    const ImVec2 display = io.DisplaySize;
    const layout_rect target = preferred_panel_rect( display.x, display.y,
                               ImGui::GetStyle().FontScaleMain );
    g_panel_min = ImVec2( target.x, target.y );
    g_panel_max = ImVec2( target.x + target.width, target.y + target.height );
    ImGui::SetNextWindowPos( g_panel_min, ImGuiCond_Always );
    ImGui::SetNextWindowSize( ImVec2( target.width, target.height ), ImGuiCond_Always );
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoScrollbar |
                                   ImGuiWindowFlags_NoScrollWithMouse |
                                   ImGuiWindowFlags_NoNavInputs;

    g_layout = {};
    g_inline_actions.clear();
    g_hover_actions.clear();
    g_keybar_shown.clear();

    if( !ImGui::Begin( "##world_inspect", nullptr, flags ) ) {
        ImGui::End();
        return;
    }

    {
        const ImVec2 pos = ImGui::GetWindowPos();
        const ImVec2 win = ImGui::GetWindowSize();
        g_layout.panel = layout_rect{ .x = pos.x, .y = pos.y, .width = win.x, .height = win.y };
        g_panel_min = pos;
        g_panel_max = ImVec2( pos.x + win.x, pos.y + win.y );
    }

    ImGui::TextColored( style::accent, "%s", _( "世界查看" ) );
    ImGui::SameLine();
    if( ImGui::SmallButton( "×" ) ) {
        set_open( false );
        ImGui::End();
        return;
    }
    ImGui::SameLine();
    ImGui::TextDisabled( "%s", _( "F1 键位表 · Esc 逐层退出" ) );

    const ImGuiStyle &style = ImGui::GetStyle();
    const bool keybar_visible = get_option<bool>( "UI2_KEYBAR" );
    const keybar_context key_context = context_from_state();
    const std::string keybar_line_text = keybar_visible ? keybar_text( key_context ) : std::string();
    const float avail_width = std::max( 1.0f, ImGui::GetContentRegionAvail().x );
    const float keybar_text_height = keybar_visible ?
                                     ImGui::CalcTextSize( keybar_line_text.c_str(), nullptr,
                                             false, avail_width ).y : 0.0f;
    const float keybar_reserve = keybar_visible ?
                                 keybar_text_height + style.ItemSpacing.y * 3.0f + 4.0f : 0.0f;

    if( !world_ready_now() ) {
        ImGui::Separator();
        const float body_height = std::max( 40.0f, ImGui::GetContentRegionAvail().y - keybar_reserve );
        if( ImGui::BeginChild( "##world_body", ImVec2( 0.0f, body_height ), false,
                               ImGuiWindowFlags_NoNavInputs ) ) {
            const ImVec2 pos = ImGui::GetWindowPos();
            const ImVec2 win = ImGui::GetWindowSize();
            g_layout.body = layout_rect{ .x = pos.x, .y = pos.y, .width = win.x, .height = win.y };
            ImGui::TextDisabled( "%s", _( "请先载入或开始游戏后再使用世界查看。" ) );
        }
        ImGui::EndChild();
        draw_key_table( display );
        if( keybar_visible ) {
            g_keybar_shown = keybar_line_text;
            ImGui::Separator();
            ImGui::TextWrapped( "%s", g_keybar_shown.c_str() );
            g_layout.keybar = rect_from_last_item();
        }
        ImGui::End();
        return;
    }

    ImGui::TextWrapped( "%s", _( "悬停高亮 · 单击选格 · 再次单击执行默认动作 · 右键动作菜单" ) );
    ImGui::Separator();

    const float body_height = std::max( 60.0f, ImGui::GetContentRegionAvail().y - keybar_reserve );
    if( ImGui::BeginChild( "##world_body", ImVec2( 0.0f, body_height ), false,
                           ImGuiWindowFlags_NoNavInputs ) ) {
        const ImVec2 pos = ImGui::GetWindowPos();
        const ImVec2 win = ImGui::GetWindowSize();
        g_layout.body = layout_rect{ .x = pos.x, .y = pos.y, .width = win.x, .height = win.y };

        if( !g_selected ) {
            ImGui::TextColored( style::warning, "%s", _( "未选中地块" ) );
            if( g_hover ) {
                ImGui::TextDisabled( "%s", _( "悬停格（点击选中）" ) );
                draw_tile_contents( *g_hover );
                g_hover_actions = tile_actions_for( *g_hover );
                draw_hover_action_directory( g_hover_actions );
            } else {
                ImGui::TextWrapped( "%s", _( "把鼠标移到地图上，或按方向键移动选中格。" ) );
            }
        } else {
            draw_tile_contents( *g_selected );
            ImGui::Separator();
            ImGui::TextDisabled( "%s", _( "可用动作（禁用项悬停显示原因）" ) );
            g_inline_actions = tile_actions_for( *g_selected );
            draw_inline_actions( g_inline_actions );

            const avatar &you = get_avatar();
            const bool near = adjacent( you, *g_selected );
            if( can_open_at( you, *g_selected ) ) {
                ImGui::TextDisabled( "%s：当前可开",
                                     action_label( action_kind::open, *g_selected ) );
            } else if( can_close_at( you, *g_selected ) ) {
                ImGui::TextDisabled( "%s：当前可关",
                                     action_label( action_kind::close, *g_selected ) );
            } else if( near ) {
                ImGui::TextDisabled( "%s", _( "门/窗/窗帘：相邻格没有可开关的目标" ) );
            }

            if( !near ) {
                ImGui::TextColored( style::warning, "距离：%d 格，查看/拾取/开门/关门需相邻",
                                    square_dist( g_selected->xy(), you.bub_pos().xy() ) );
            }
        }

        if( !g_result.empty() ) {
            ImGui::Separator();
            ImGui::TextColored( g_result_error ? style::danger : style::accent, "%s",
                                g_result.c_str() );
        }
    }
    ImGui::EndChild();

    draw_key_table( display );

    if( keybar_visible ) {
        g_keybar_shown = keybar_line_text;
        ImGui::Separator();
        ImGui::TextWrapped( "%s", g_keybar_shown.c_str() );
        g_layout.keybar = rect_from_last_item();
    }

    ImGui::End();

    // Keyboard shortcuts (arrows, Shift+< / >, E/G/O/C/W, F1, Esc, menu nav)
    // are owned by handle_key() at the SDL event layer; draw_context_menu()
    // falls back to ImGui keys only when no SDL key was dispatched this frame.
    draw_context_menu( sdl_menu_key_this_frame );
}

void highlight_tile()
{
    if( ( !g_open && !context_menu_active() ) || !world_ready_now() ) {
        return;
    }
    if( g_selected ) {
        g->draw_highlight( *g_selected );
    } else if( g_hover ) {
        g->draw_highlight( *g_hover );
    }
}

auto has_request() -> bool
{
    return g_request.kind != action_kind::none || ( g_open && ui2::all_bindings::is_pending() );
}

auto take_request( request &out ) -> bool
{
    if( g_open && ui2::all_bindings::is_pending() ) {
        ui2::all_bindings::take();
        out = request{};
        if( world_ready_now() ) {
            out.target = get_avatar().bub_pos();
        }
        return true;
    }
    if( g_request.kind == action_kind::none ) {
        return false;
    }
    out = g_request;
    g_request = request{};
    return true;
}

void set_result( const std::string &text, bool error )
{
    g_result = text;
    g_result_error = error;
}

void reset_session()
{
    g_hover.reset();
    g_selected.reset();
    g_request = request{};
    g_result.clear();
    g_result_error = false;
    g_keybar_shown.clear();
    g_inline_actions.clear();
    g_hover_actions.clear();
    g_layout = {};
    clear_context_menu();
    clear_help_layer();
}

} // namespace world
} // namespace ui2

#endif // TILES
