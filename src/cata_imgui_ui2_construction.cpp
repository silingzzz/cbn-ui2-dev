#include "cata_imgui_ui2_construction.h"

#if defined( TILES )

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "avatar.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_interaction.h"
#include "cata_imgui_ui2_layout.h"
#include "cata_imgui_ui2_list.h"
#include "cata_imgui_ui2_shell.h"
#include "cata_imgui_ui2_style.h"
#include "cata_imgui_ui2_text.h"
#include "character.h"
#include "character_functions.h"
#include "color.h"
#include "construction.h"
#include "construction_category.h"
#include "construction_group.h"
#include "game.h"
#include "inventory.h"
#include "item.h"
#include "itype.h"
#include "map/mapdata.h"
#include "messages.h"
#include "mod_manager.h"
#include "options.h"
#include "output.h"
#include "requirements.h"
#include "skill.h"
#include "string_formatter.h"
#include "string_utils.h"
#include "translations.h"
#include "uistate.h"

namespace
{

namespace con_ui = ui2::construction;

const auto construction_category_ALL = construction_category_id( "ALL" );
const auto construction_category_FAVORITE = construction_category_id( "FAVORITE" );
const auto construction_category_FILTER = construction_category_id( "FILTER" );
const auto trait_DEBUG_HS = trait_id( "DEBUG_HS" );

auto g_open = false;
auto g_only_buildable = false;
auto g_tab_index = 0;
auto g_last_tab_index = -1;
auto g_last_only_buildable = false;
auto g_last_query = std::string();
char g_search[128] = "";

auto g_tabs = std::vector<con_ui::category_tab>();
auto g_candidates = std::vector<con_ui::row_snapshot>();
auto g_matches = std::vector<int>();
auto g_viewport = ui2::list::viewport{};
auto g_selected_group = std::optional<construction_group_str_id>();
auto g_list_scroll_y = 0.0f;
auto g_notice = std::string();

// Deferred work drained safely outside ImGui from game::handle_action().
auto g_pending_place_group = std::optional<construction_group_str_id>();
auto g_legacy_pending = false;
auto g_placement_handler_for_test = con_ui::placement_handler{};

// Focus ring and layered popups (context menu -> F1 table -> search -> panel).
auto g_focus = con_ui::focus_slot::list;
auto g_focus_sync = false;
auto g_focus_ring_visible = false;
auto g_help_open = false;
auto g_help_open_requested = false;
auto g_help_close_requested = false;
auto g_help_popup_id = ImGuiID{ 0 };
auto g_keybar_shown = std::string();

// Panel viewport tracking so shrinking to 1366x768 re-clamps cleanly.
auto g_panel_display_initialized = false;
auto g_panel_display_w = 0.0f;
auto g_panel_display_h = 0.0f;
auto g_panel_workspace_top = 0.0f;

// Right-click row context menu.
auto g_context_menu_requested = false;
auto g_context_menu_close_requested = false;
auto g_context_menu_open = false;
auto g_context_menu_sdl_key_seen = false;
auto g_swallow_enter_text = false;
auto g_context_menu_pos = ImVec2( 0.0f, 0.0f );
auto g_context_menu_last_size = ImVec2( 0.0f, 0.0f );
auto g_context_menu_cursor = -1;
auto g_context_menu_query = con_ui::row_action_query{};
auto g_context_menu_state = con_ui::construction_context_menu_state{};
auto g_row_rects = std::vector<con_ui::construction_row_rect>();
auto g_inline_row_actions = std::vector<con_ui::row_action_item>();
auto g_inline_row_action_query = con_ui::row_action_query{};
auto g_detail_build_button_rect = con_ui::screen_rect{};

auto context_menu_active() -> bool
{
    return g_context_menu_open || g_context_menu_requested ||
           g_context_menu_close_requested;
}

auto clear_context_menu() -> void
{
    g_context_menu_requested = false;
    g_context_menu_close_requested = false;
    g_context_menu_open = false;
    g_context_menu_sdl_key_seen = false;
    g_swallow_enter_text = false;
    g_context_menu_pos = ImVec2( 0.0f, 0.0f );
    g_context_menu_last_size = ImVec2( 0.0f, 0.0f );
    g_context_menu_cursor = -1;
    g_context_menu_query = {};
    g_context_menu_state = {};
    g_row_rects.clear();
}

auto popup_open_by_id( ImGuiID id ) -> bool
{
    return id != 0 && ImGui::GetCurrentContext() != nullptr &&
           ImGui::IsPopupOpen( id, ImGuiPopupFlags_AnyPopupLevel );
}

auto help_layer_open() -> bool
{
    return g_help_open || popup_open_by_id( g_help_popup_id );
}

auto help_title() -> std::string
{
    return std::string( _( "键位表" ) ) + "##construction";
}

auto rect_from_imvec( const ImVec2 &min_pt, const ImVec2 &max_pt ) -> con_ui::screen_rect
{
    return { .x0 = min_pt.x, .y0 = min_pt.y, .x1 = max_pt.x, .y1 = max_pt.y };
}

auto current_item_rect() -> con_ui::screen_rect
{
    return rect_from_imvec( ImGui::GetItemRectMin(), ImGui::GetItemRectMax() );
}

auto clip_rect_to( const con_ui::screen_rect &rect,
                   const ImVec2 &clip_min, const ImVec2 &clip_max ) -> con_ui::screen_rect
{
    if( rect.empty() ) {
        return {};
    }
    return {
        .x0 = std::max( rect.x0, clip_min.x ),
        .y0 = std::max( rect.y0, clip_min.y ),
        .x1 = std::min( rect.x1, clip_max.x ),
        .y1 = std::min( rect.y1, clip_max.y ),
    };
}

auto is_favorite_group( const construction_group_str_id &group ) -> bool
{
    return uistate.favorite_construct_recipes.contains( group );
}

auto toggle_favorite_group( const construction_group_str_id &group ) -> void
{
    if( is_favorite_group( group ) ) {
        uistate.favorite_construct_recipes.erase( group );
    } else {
        uistate.favorite_construct_recipes.insert( group );
    }
}

auto variants_for_group( const construction_group_str_id &group ) -> std::vector<const ::construction *>
{
    auto result = std::vector<const ::construction *>();
    auto seen_ids = std::set<construction_str_id>();
    for( const auto &c_id : constructions::get_all_sorted() ) {
        if( !c_id.is_valid() ) {
            continue;
        }
        const auto &c = *c_id;
        if( c.group != group || !c.on_display ) {
            continue;
        }
        if( seen_ids.insert( c.id ).second ) {
            result.push_back( &c );
        }
    }
    return result;
}

auto status_label_for( con_ui::build_status status ) -> std::string
{
    switch( status ) {
        case con_ui::build_status::buildable:
            return _( "可建" );
        case con_ui::build_status::missing_materials:
            return _( "缺材料" );
        case con_ui::build_status::missing_tools:
            return _( "缺工具" );
        case con_ui::build_status::insufficient_skill:
            return _( "技能不足" );
        case con_ui::build_status::missing_terrain:
            return _( "缺地形" );
        case con_ui::build_status::too_dark:
            return _( "光线不足" );
    }
    return _( "不可建" );
}

auto status_color_nc( con_ui::build_status status ) -> nc_color
{
    switch( status ) {
        case con_ui::build_status::buildable:
            return c_light_green;
        case con_ui::build_status::missing_materials:
        case con_ui::build_status::missing_tools:
            return c_light_red;
        case con_ui::build_status::insufficient_skill:
            return c_red;
        case con_ui::build_status::too_dark:
            return c_yellow;
        case con_ui::build_status::missing_terrain:
            return c_dark_gray;
    }
    return c_light_gray;
}

auto status_color_imgui( con_ui::build_status status ) -> ImVec4
{
    switch( status ) {
        case con_ui::build_status::buildable:
            return ui2::style::accent;
        case con_ui::build_status::missing_materials:
        case con_ui::build_status::missing_tools:
        case con_ui::build_status::insufficient_skill:
            return ui2::style::danger;
        case con_ui::build_status::too_dark:
            return ui2::style::warning;
        case con_ui::build_status::missing_terrain:
            return ui2::style::text_dim;
    }
    return ui2::style::text_dim;
}

auto status_rank( con_ui::build_status status ) -> int
{
    // Higher rank means closer to being buildable, used to pick the best
    // representative variant for a multi-stage construction group.
    switch( status ) {
        case con_ui::build_status::buildable:
            return 6;
        case con_ui::build_status::too_dark:
            return 5;
        case con_ui::build_status::missing_terrain:
            return 4;
        case con_ui::build_status::missing_materials:
            return 3;
        case con_ui::build_status::missing_tools:
            return 2;
        case con_ui::build_status::insufficient_skill:
            return 1;
    }
    return 0;
}

auto owned_item_amount( const inventory &inv, const item_comp &comp ) -> int
{
    if( item::count_by_charges( comp.type ) ) {
        return inv.charges_of( comp.type, INT_MAX, is_crafting_component );
    }
    return inv.amount_of( comp.type, false, INT_MAX, is_crafting_component );
}

auto owned_tool_amount( const inventory &inv, const tool_comp &tool ) -> int
{
    if( tool.by_charges() ) {
        return inv.charges_of( tool.type, INT_MAX, return_true<item> );
    }
    return inv.amount_of( tool.type, true, INT_MAX, return_true<item> );
}

auto build_stage_detail( const ::construction &con, int stage_number,
                         Character &ch, const inventory &inv ) -> con_ui::stage_detail
{
    namespace ranges = std::ranges;
    const auto &req = con.requirements.obj();
    const auto can_make_req = req.can_make_with_inventory( inv, is_crafting_component );
    const auto debug_build = ch.has_trait( trait_DEBUG_HS );

    auto stage = con_ui::stage_detail{};
    stage.stage_number = stage_number;

    if( !con.post_terrain.is_empty() ) {
        const auto &ter = con.post_terrain.obj();
        stage.result_name = ui2::plain_text( ter.name() );
        stage.result_description = ui2::plain_text( ter.description.translated() );
        stage.movecost = ter.movecost;
        stage.bash_min = ter.bash.str_min;
        stage.bash_max = ter.bash.str_max;
    } else if( !con.post_furniture.is_empty() ) {
        const auto &furn = con.post_furniture.obj();
        stage.result_name = ui2::plain_text( furn.name() );
        stage.result_description = ui2::plain_text( furn.description.translated() );
        stage.movecost = furn.movecost;
        stage.bash_min = furn.bash.str_min;
        stage.bash_max = furn.bash.str_max;
    } else {
        stage.result_name = ui2::plain_text( con.group->name() );
    }

    if( !con.pre_furniture.is_empty() ) {
        stage.pre_requirement_name = ui2::plain_text( con.pre_furniture->name() );
        stage.pre_requirement_met = constructions::has_pre_terrain_nearby( con );
    } else if( !con.pre_terrain.is_empty() ) {
        stage.pre_requirement_name = ui2::plain_text( con.pre_terrain->name() );
        stage.pre_requirement_met = constructions::has_pre_terrain_nearby( con );
    }
    for( const auto &flag : con.pre_flags ) {
        stage.pre_flags.push_back( ui2::plain_text( con_ui::pre_flag_display_name( flag ) ) );
    }
    if( !con.pre_note.empty() ) {
        stage.pre_note = ui2::plain_text( con.pre_note.translated() );
    }

    const auto turns = time_duration::from_turns( con.adjusted_time() / 100 );
    stage.time_text = ui2::plain_text( to_string( turns ) );

    // Skills
    auto missing_skill_reason = std::string();
    for( const auto &[sk_id, req_lvl] : con.required_skills ) {
        const auto cur_lvl = ch.get_skill_level( sk_id );
        const auto met = debug_build || cur_lvl >= req_lvl;
        const auto sk_name = ui2::plain_text( sk_id.obj().name() );
        stage.skills.push_back( {
            .name = sk_name,
            .required_level = req_lvl,
            .current_level = cur_lvl,
            .satisfied = met,
        } );
        if( !met && missing_skill_reason.empty() ) {
            missing_skill_reason = string_format(
                                       _( "技能不足：%s 需 %d 级（当前 %d 级）" ),
                                       sk_name, req_lvl, cur_lvl );
        }
    }

    // Tool qualities
    auto missing_tool_reason = std::string();
    for( const auto &alt_group : req.get_qualities() ) {
        const auto group_met = debug_build || ranges::any_of( alt_group, [&]( const quality_requirement & q ) {
            return q.has( inv, return_true<item> );
        } );
        for( const auto &q : alt_group ) {
            const auto met = debug_build || q.has( inv, return_true<item> );
            const auto cur_lvl = inv.max_quality( q.type );
            const auto q_name = ui2::plain_text( con_ui::quality_display_name( q.type ) );
            stage.qualities.push_back( {
                .name = q_name,
                .required_level = q.level,
                .required_count = q.count,
                .current_level = std::max( 0, cur_lvl ),
                .satisfied = met,
            } );
            if( !group_met && missing_tool_reason.empty() ) {
                missing_tool_reason = string_format(
                                          _( "缺少工具：%s %d 级（当前 %d 级）" ),
                                          q_name, q.level, std::max( 0, cur_lvl ) );
            }
        }
    }

    // Tool items
    for( const auto &alt_group : req.get_tools() ) {
        auto group_entry = con_ui::requirement_group_entry{};
        for( const auto &tool : alt_group ) {
            const auto required = std::abs( tool.count );
            const auto owned = owned_tool_amount( inv, tool );
            const auto met = debug_build || tool.has( inv, return_true<item>, 1 );
            const auto missing = met ? 0 : ( owned == item::INFINITE_CHARGES ? 0 : std::max( 0, required - owned ) );
            const auto name = ui2::plain_text( item::nname( tool.type, tool.by_charges() ? 1 : required ) );
            group_entry.choices.push_back( {
                .name = name,
                .required = required,
                .owned = owned,
                .missing = missing,
                .by_charges = tool.by_charges(),
                .satisfied = met,
            } );
            if( met ) {
                group_entry.satisfied = true;
            }
        }
        if( !group_entry.satisfied && missing_tool_reason.empty() && !group_entry.choices.empty() ) {
            const auto &first = group_entry.choices.front();
            missing_tool_reason = string_format(
                                      _( "缺少工具：%s（需 %d，已有 %d，缺 %d）" ),
                                      first.name, first.required, first.owned, first.missing );
        }
        stage.tools.push_back( std::move( group_entry ) );
    }

    // Components
    auto missing_mat_reason = std::string();
    for( const auto &alt_group : req.get_components() ) {
        auto group_entry = con_ui::requirement_group_entry{};
        for( const auto &comp : alt_group ) {
            const auto required = std::abs( comp.count );
            const auto owned = owned_item_amount( inv, comp );
            const auto by_charges = item::count_by_charges( comp.type );
            const auto met = debug_build || comp.available == available_status::a_true;
            const auto missing = met ? 0 : ( owned == item::INFINITE_CHARGES ? 0 : std::max( 0, required - owned ) );
            const auto name = ui2::plain_text( item::nname( comp.type, by_charges ? 1 : required ) );
            group_entry.choices.push_back( {
                .name = name,
                .required = required,
                .owned = owned,
                .missing = missing,
                .by_charges = by_charges,
                .satisfied = met,
            } );
            if( met ) {
                group_entry.satisfied = true;
            }
        }
        if( !group_entry.satisfied && missing_mat_reason.empty() && !group_entry.choices.empty() ) {
            const auto &first = group_entry.choices.front();
            missing_mat_reason = string_format(
                                     _( "缺少材料：%s（需 %d，已有 %d，缺 %d）" ),
                                     first.name, first.required, first.owned, first.missing );
        }
        stage.components.push_back( std::move( group_entry ) );
    }

    const auto has_skills = debug_build || ch.meets_skill_requirements( con );
    const auto has_tools = debug_build || (
                               ranges::all_of( stage.qualities, &con_ui::quality_requirement_entry::satisfied ) &&
                               ranges::all_of( stage.tools, &con_ui::requirement_group_entry::satisfied ) );
    const auto has_materials = debug_build ||
                               ( ranges::all_of( stage.components, &con_ui::requirement_group_entry::satisfied ) &&
                                 ( !has_tools || can_make_req ) );
    const auto can_see = debug_build || character_funcs::can_see_fine_details( ch ) ||
                         con.dark_craftable;
    const auto has_terrain = debug_build || constructions::can_construct_nearby( con );

    if( !has_skills ) {
        stage.status.status = con_ui::build_status::insufficient_skill;
        stage.status.reason = missing_skill_reason.empty() ? _( "技能等级不足" ) : missing_skill_reason;
    } else if( !has_tools ) {
        stage.status.status = con_ui::build_status::missing_tools;
        stage.status.reason = missing_tool_reason.empty() ? _( "缺少所需工具或品质" ) : missing_tool_reason;
    } else if( !has_materials ) {
        stage.status.status = con_ui::build_status::missing_materials;
        stage.status.reason = missing_mat_reason.empty() ? _( "缺少所需施工材料" ) : missing_mat_reason;
    } else if( !can_see ) {
        stage.status.status = con_ui::build_status::too_dark;
        stage.status.reason = _( "光线太暗，无法看清施工" );
    } else if( !has_terrain ) {
        stage.status.status = con_ui::build_status::missing_terrain;
        stage.status.reason = stage.pre_requirement_name.empty()
                              ? _( "附近没有合适的施工地形" )
                              : string_format( _( "附近缺少前置地形或设施：%s" ), stage.pre_requirement_name );
    } else {
        stage.status.status = con_ui::build_status::buildable;
        stage.status.reason.clear();
    }
    stage.status.status_label = remove_color_tags( status_label_for( stage.status.status ) );
    stage.status.reason = remove_color_tags( stage.status.reason );
    return stage;
}

auto evaluate_group_internal( const construction_group_str_id &group,
                              Character &ch, const inventory &inv ) -> con_ui::group_status_info
{
    const auto variants = variants_for_group( group );
    if( variants.empty() ) {
        return {
            .status = con_ui::build_status::missing_terrain,
            .status_label = status_label_for( con_ui::build_status::missing_terrain ),
            .reason = _( "未找到可用的施工阶段" ),
        };
    }
    auto best = std::optional<con_ui::group_status_info>();
    auto idx = 0;
    for( const auto *con : variants ) {
        const auto stage = build_stage_detail( *con, ++idx, ch, inv );
        if( !best.has_value() || status_rank( stage.status.status ) > status_rank( best->status ) ) {
            best = stage.status;
        }
        if( best->can_build() ) {
            break;
        }
    }
    return best.value();
}

auto build_tabs() -> std::vector<con_ui::category_tab>
{
    auto result = std::vector<con_ui::category_tab>();
    result.push_back( {
        .kind = con_ui::tab_kind::all,
        .category_id = construction_category_ALL,
        .label = _( "全部" ),
    } );
    result.push_back( {
        .kind = con_ui::tab_kind::only_buildable,
        .category_id = construction_category_ALL,
        .label = _( "仅可建造" ),
    } );
    result.push_back( {
        .kind = con_ui::tab_kind::favorite,
        .category_id = construction_category_FAVORITE,
        .label = _( "收藏" ),
    } );
    for( const auto &cat : construction_categories::get_all() ) {
        if( cat.id == construction_category_ALL ||
            cat.id == construction_category_FAVORITE ||
            cat.id == construction_category_FILTER ) {
            continue;
        }
        result.push_back( {
            .kind = con_ui::tab_kind::category,
            .category_id = cat.id,
            .label = ui2::plain_text( cat.name() ),
        } );
    }
    return result;
}

auto group_matches_filter( const construction_group_str_id &group_id,
                           const std::string &filter_string ) -> bool
{
    namespace ranges = std::ranges;
    if( filter_string.empty() ) {
        return true;
    }
    const auto group_options = variants_for_group( group_id );
    if( group_options.empty() ) {
        return false;
    }
    const auto match_item = []( const item_comp & comp, const std::string & term ) -> bool {
        return lcmatch( item::nname( comp.type, comp.count ), term ) || lcmatch( comp.type.str(), term );
    };
    const auto match_tool = []( const tool_comp & tool, const std::string & term ) -> bool {
        return lcmatch( item::nname( tool.type, tool.count ), term ) || lcmatch( tool.type.str(), term );
    };
    const auto match_quality = []( const quality_requirement & q, const std::string & term ) -> bool {
        return lcmatch( con_ui::quality_display_name( q.type ), term ) || lcmatch( q.type.str(), term );
    };
    const auto match_skill = []( const skill_id & skill, const std::string & term ) -> bool {
        return lcmatch( skill.obj().name(), term ) || lcmatch( skill.str(), term );
    };
    const auto option_description_matches = []( const ::construction * con, const std::string & term ) -> bool {
        if( !con->post_terrain.is_empty() &&
            lcmatch( con->post_terrain.obj().description.translated(), term ) ) {
            return true;
        }
        if( !con->post_furniture.is_empty() &&
            lcmatch( con->post_furniture.obj().description.translated(), term ) ) {
            return true;
        }
        return false;
    };

    const auto tokens = string_split( filter_string, ',' );
    return ranges::all_of( tokens, [&]( const std::string & raw_token ) -> bool {
        const auto token = trim( raw_token );
        if( token.empty() ) {
            return true;
        }
        if( token.size() > 2 && token[1] == ':' ) {
            const auto term = trim( token.substr( 2 ) );
            if( term.empty() ) {
                return true;
            }
            switch( token[0] ) {
                case 'd':
                    return ranges::any_of( group_options, [&]( const ::construction * con ) { return option_description_matches( con, term ); } );
                case 'c':
                    return ranges::any_of( group_options, [&]( const ::construction * con ) {
                        return ranges::any_of( con->requirements->get_components(), [&]( const auto & alt ) {
                            return ranges::any_of( alt, [&]( const item_comp & comp ) { return match_item( comp, term ); } );
                        } );
                    } );
                case 't':
                    return ranges::any_of( group_options, [&]( const ::construction * con ) {
                        return ranges::any_of( con->requirements->get_tools(), [&]( const auto & alt ) {
                            return ranges::any_of( alt, [&]( const tool_comp & tool ) { return match_tool( tool, term ); } );
                        } );
                    } );
                case 'Q':
                    return ranges::any_of( group_options, [&]( const ::construction * con ) {
                        return ranges::any_of( con->requirements->get_qualities(), [&]( const auto & alt ) {
                            return ranges::any_of( alt, [&]( const quality_requirement & q ) { return match_quality( q, term ); } );
                        } );
                    } );
                case 'p':
                    return ranges::any_of( group_options, [&]( const ::construction * con ) {
                        return !con->required_skills.empty() && match_skill( con->required_skills.begin()->first, term );
                    } );
                case 's':
                    return ranges::any_of( group_options, [&]( const ::construction * con ) {
                        return ranges::any_of( con->required_skills, [&]( const auto & sk ) { return match_skill( sk.first, term ); } );
                    } );
                default:
                    return false;
            }
        }
        if( lcmatch( group_id->name(), token ) || lcmatch( group_id.str(), token ) ) {
            return true;
        }
        return ranges::any_of( group_options, [&]( const ::construction * con ) {
            if( !con->post_terrain.is_empty() && lcmatch( con->post_terrain.obj().name(), token ) ) {
                return true;
            }
            if( !con->post_furniture.is_empty() && lcmatch( con->post_furniture.obj().name(), token ) ) {
                return true;
            }
            return option_description_matches( con, token );
        } );
    } );
}

auto display_of_selected() -> int
{
    if( !g_selected_group.has_value() ) {
        return -1;
    }
    for( auto display = 0; display < static_cast<int>( g_matches.size() ); ++display ) {
        const auto source = static_cast<std::size_t>( g_matches[static_cast<std::size_t>( display )] );
        if( source < g_candidates.size() && g_candidates[source].group == *g_selected_group ) {
            return display;
        }
    }
    return -1;
}

auto selected_row_snapshot() -> const con_ui::row_snapshot *
{
    const auto display = display_of_selected();
    if( display < 0 ) {
        return nullptr;
    }
    const auto source = ui2::list::true_index( g_matches, display );
    if( source < 0 || static_cast<std::size_t>( source ) >= g_candidates.size() ) {
        return nullptr;
    }
    return &g_candidates[static_cast<std::size_t>( source )];
}

auto sync_selected_to_viewport() -> void
{
    const auto source = ui2::list::true_index( g_matches, g_viewport.selected );
    if( source >= 0 && static_cast<std::size_t>( source ) < g_candidates.size() ) {
        g_selected_group = g_candidates[static_cast<std::size_t>( source )].group;
    } else {
        g_selected_group.reset();
    }
}

auto refresh_model() -> void
{
    namespace ranges = std::ranges;
    if( g == nullptr ) {
        g_tabs.clear();
        g_candidates.clear();
        g_matches.clear();
        g_selected_group.reset();
        return;
    }
    g_tabs = build_tabs();
    if( g_tabs.empty() ) {
        g_tab_index = 0;
        g_candidates.clear();
        g_matches.clear();
        g_selected_group.reset();
        return;
    }
    g_tab_index = std::clamp( g_tab_index, 0, static_cast<int>( g_tabs.size() ) - 1 );
    const auto &active_tab = g_tabs[static_cast<std::size_t>( g_tab_index )];
    const auto effective_only_buildable = g_only_buildable ||
                                          active_tab.kind == con_ui::tab_kind::only_buildable;

    auto &ch = get_player_character();
    const auto &inv = ch.crafting_inventory();

    // Gather unique displayed groups and their categories.
    auto group_categories = std::map<construction_group_str_id, std::set<construction_category_id>>();
    for( const auto &c_id : constructions::get_all_sorted() ) {
        if( !c_id.is_valid() ) {
            continue;
        }
        const auto &c = *c_id;
        if( !c.on_display ) {
            continue;
        }
        group_categories[c.group].insert( c.category );
    }

    g_candidates.clear();
    g_candidates.reserve( group_categories.size() );
    for( const auto &[group, cats] : group_categories ) {
        const auto fav = is_favorite_group( group );
        auto tab_match = true;
        if( active_tab.kind == con_ui::tab_kind::favorite ) {
            tab_match = fav;
        } else if( active_tab.kind == con_ui::tab_kind::category ) {
            tab_match = cats.contains( active_tab.category_id );
        }
        if( !tab_match ) {
            continue;
        }
        const auto status = evaluate_group_internal( group, ch, inv );
        g_candidates.push_back( {
            .group = group,
            .name = ui2::plain_text( group->name() ),
            .favorite = fav,
            .status = status,
        } );
    }
    ranges::sort( g_candidates, []( const con_ui::row_snapshot & a, const con_ui::row_snapshot & b ) {
        return localized_compare( a.name, b.name );
    } );

    const auto query = std::string( g_search );
    const auto list_query = ui2::list::view_query{
        .keep = [&]( std::size_t source ) {
            const auto &row = g_candidates[source];
            if( effective_only_buildable && !row.status.can_build() ) {
                return false;
            }
            return group_matches_filter( row.group, query );
        },
        .key_of = [&]( std::size_t source ) {
            return ui2::list::sort_key{
                .category = "",
                .name = g_candidates[source].name,
            };
        },
        .order = ui2::list::sort_order::name,
    };
    g_matches = ui2::list::view_indices( g_candidates.size(), list_query );

    const auto filter_changed = query != g_last_query ||
                                effective_only_buildable != g_last_only_buildable ||
                                g_tab_index != g_last_tab_index;
    if( filter_changed ) {
        g_last_query = query;
        g_last_only_buildable = effective_only_buildable;
        g_last_tab_index = g_tab_index;
        ui2::list::reset_view( g_viewport );
        if( g_matches.empty() ) {
            g_selected_group.reset();
        } else {
            g_selected_group = g_candidates[static_cast<std::size_t>( g_matches.front() )].group;
        }
    } else if( !g_matches.empty() ) {
        const auto display = display_of_selected();
        if( display < 0 ) {
            g_selected_group = g_candidates[static_cast<std::size_t>( g_matches.front() )].group;
        }
    } else {
        g_selected_group.reset();
    }

    if( g_viewport.maxitems <= 0 ) {
        g_viewport.maxitems = 12;
    }
    ui2::list::clamp_view( g_viewport, g_matches.size() );
    if( !g_matches.empty() ) {
        const auto display = display_of_selected();
        if( display >= 0 && g_viewport.selected != display ) {
            g_viewport.focus( display );
        }
    }
}

auto row_action_query_now() -> con_ui::row_action_query
{
    const auto *row = selected_row_snapshot();
    const auto active_only = g_only_buildable ||
                             ( g_tab_index >= 0 && g_tab_index < static_cast<int>( g_tabs.size() ) &&
                               g_tabs[static_cast<std::size_t>( g_tab_index )].kind == con_ui::tab_kind::only_buildable );
    return {
        .has_selection = row != nullptr,
        .can_build = row != nullptr && row->status.can_build(),
        .only_buildable = active_only,
        .disabled_reason = row == nullptr ? std::string( _( "没有选中的施工配方" ) ) : row->status.reason,
    };
}

auto build_keybar_context() -> con_ui::keybar_context
{
    const auto *row = selected_row_snapshot();
    const auto active_only = g_only_buildable ||
                             ( g_tab_index >= 0 && g_tab_index < static_cast<int>( g_tabs.size() ) &&
                               g_tabs[static_cast<std::size_t>( g_tab_index )].kind == con_ui::tab_kind::only_buildable );
    return {
        .has_rows = !g_matches.empty(),
        .has_selection = row != nullptr,
        .can_build = row != nullptr && row->status.can_build(),
        .only_buildable = active_only,
        .has_search_filter = g_search[0] != '\0',
        .search_focused = g_focus == con_ui::focus_slot::search,
        .menu_open = context_menu_active(),
        .help_open = help_layer_open(),
        .focus = g_focus,
    };
}

auto draw_focus_ring( bool focused ) -> void
{
    if( !focused ) {
        return;
    }
    g_focus_ring_visible = true;
    const auto min = ImGui::GetItemRectMin();
    const auto max = ImGui::GetItemRectMax();
    ImGui::GetWindowDrawList()->AddRect(
        ImVec2( min.x - 2.0f, min.y - 2.0f ),
        ImVec2( max.x + 2.0f, max.y + 2.0f ),
        ImGui::GetColorU32( ImVec4( 1.0f, 0.78f, 0.25f, 1.0f ) ), 2.0f, 0, 2.0f );
}

auto toggle_only_buildable_filter() -> void
{
    if( g_tab_index >= 0 && g_tab_index < static_cast<int>( g_tabs.size() ) &&
        g_tabs[static_cast<std::size_t>( g_tab_index )].kind == con_ui::tab_kind::only_buildable ) {
        g_tab_index = 0;
        g_only_buildable = false;
    } else {
        g_only_buildable = !g_only_buildable;
    }
    refresh_model();
}

auto switch_tab_by_delta( int delta ) -> void
{
    if( g_tabs.empty() ) {
        return;
    }
    const auto count = static_cast<int>( g_tabs.size() );
    auto next = ( g_tab_index + delta ) % count;
    if( next < 0 ) {
        next += count;
    }
    con_ui::select_tab( next );
}

auto context_menu_entry_enabled( const std::vector<con_ui::row_action_item> &items, int index ) -> bool
{
    if( index < 0 || index > static_cast<int>( items.size() ) ) {
        return false;
    }
    if( index == static_cast<int>( items.size() ) ) {
        return true;
    }
    return items[static_cast<std::size_t>( index )].enabled;
}

auto context_menu_first_enabled( const std::vector<con_ui::row_action_item> &items ) -> int
{
    for( auto index = 0; index < static_cast<int>( items.size() ); ++index ) {
        if( items[static_cast<std::size_t>( index )].enabled ) {
            return index;
        }
    }
    return static_cast<int>( items.size() );
}

auto context_menu_move_cursor( const std::vector<con_ui::row_action_item> &items, int delta ) -> void
{
    const auto total = static_cast<int>( items.size() ) + 1;
    if( total <= 0 || delta == 0 ) {
        return;
    }
    auto start = g_context_menu_cursor;
    if( start < 0 || start >= total ) {
        start = delta > 0 ? -1 : total;
    }
    for( auto step = 1; step <= total; ++step ) {
        auto index = ( start + delta * step ) % total;
        if( index < 0 ) {
            index += total;
        }
        if( context_menu_entry_enabled( items, index ) ) {
            g_context_menu_cursor = index;
            return;
        }
    }
}

auto context_menu_activate_cursor( con_ui::row_action_query query,
                                   const std::vector<con_ui::row_action_item> &items ) -> void
{
    const auto cursor = g_context_menu_cursor;
    if( !context_menu_entry_enabled( items, cursor ) ) {
        return;
    }
    if( cursor == static_cast<int>( items.size() ) ) {
        g_context_menu_close_requested = true;
        return;
    }
    con_ui::activate_row_action( query, items[static_cast<std::size_t>( cursor )].id );
    g_context_menu_close_requested = true;
}

} // namespace

namespace ui2
{
namespace construction
{

auto should_use_ui2( bool option_enabled, bool runtime_initialized ) -> bool
{
    return option_enabled && runtime_initialized;
}

auto should_use_ui2() -> bool
{
    return should_use_ui2( get_option<bool>( "IMGUI_PROTOTYPE" ), cata_imgui::initialized() );
}

auto quality_display_name( const quality_id &id ) -> std::string
{
    const translation &name = id.obj().name;
    const std::string raw( name.debug_get_raw() );
    const std::string translated = name.translated();
    if( translated != raw ) {
        return translated;
    }
    // Some locale catalogs translate tool quality names under the plain
    // msgid while the JSON data adds the "tool quality name" context. Retry
    // without context before falling back to the raw English name.
    return to_translation( raw ).translated();
}

auto pre_flag_display_name( const std::string &flag ) -> std::string
{
    if( flag == "BARRICADABLE_DOOR" ) {
        return _( "barricadable door" );
    }
    if( flag == "BARRICADABLE_DOOR_DAMAGED" ) {
        return _( "damaged barricadable door" );
    }
    if( flag == "BARRICADABLE_DOOR_REINFORCED" ) {
        return _( "reinforced barricadable door" );
    }
    if( flag == "BARRICADABLE_DOOR_REINFORCED_DAMAGED" ) {
        return _( "damaged reinforced barricadable door" );
    }
    if( flag == "BARRICADABLE_WINDOW" ) {
        return _( "barricadable window" );
    }
    if( flag == "BARRICADABLE_WINDOW_CURTAINS" ) {
        return _( "barricadable window with curtains" );
    }
    if( flag == "CHIP" ) {
        return _( "chippable stone" );
    }
    if( flag == "CHIP_FORTIFICATION" ) {
        return _( "chippable fortification" );
    }
    if( flag == "CURRENT" ) {
        return _( "flowing water" );
    }
    if( flag == "EASY_DECONSTRUCT" ) {
        return _( "easily deconstructible" );
    }
    if( flag == "FLAT" ) {
        return _( "flat ground" );
    }
    if( flag == "PIT_DEEP" ) {
        return _( "deep pit" );
    }
    if( flag == "PIT_SHALLOW" ) {
        return _( "shallow pit" );
    }
    if( flag == "ROOF" ) {
        return _( "roofed tile" );
    }
    if( flag == "SMALL_PASSAGE" ) {
        return _( "small passage" );
    }
    if( flag == "WALL" ) {
        return _( "wall" );
    }
    if( flag == "WELDABLE_BARS" ) {
        return _( "weldable metal bars" );
    }
    if( flag == "WELDABLE_DOOR" ) {
        return _( "weldable metal door" );
    }
    if( flag == "SUPPORTS_ROOF" ) {
        return _( "roof-supporting structure" );
    }
    if( flag == "DIGGABLE" ) {
        return _( "diggable ground" );
    }
    if( flag == "MINEABLE" ) {
        return _( "mineable rock" );
    }
    if( flag == "MOUNTABLE" ) {
        return _( "mountable surface" );
    }
    if( flag == "TRANSPARENT" ) {
        return _( "transparent terrain" );
    }
    if( flag == "FLAMMABLE" || flag == "FLAMMABLE_ASH" ) {
        return _( "flammable terrain" );
    }
    if( flag == "INDOORS" ) {
        return _( "indoors" );
    }
    if( flag == "PLANTABLE" ) {
        return _( "plantable soil" );
    }
    if( flag == "PLOWABLE" ) {
        return _( "plowable ground" );
    }
    if( flag == "SHRUB" ) {
        return _( "shrub" );
    }
    if( flag == "TREE" ) {
        return _( "tree" );
    }
    if( flag == "WATER" ) {
        return _( "water" );
    }
    if( flag == "WINDOW" ) {
        return _( "window" );
    }
    if( flag == "DOOR" ) {
        return _( "doorway" );
    }
    if( flag == "NOITEM" ) {
        return _( "no items allowed" );
    }
    if( flag == "NOCOLLIDE" ) {
        return _( "non-blocking" );
    }
    if( flag == "ROUGH" ) {
        return _( "rough terrain" );
    }
    if( flag == "SWIMMABLE" ) {
        return _( "swimmable water" );
    }
    // Fallback for unknown/mod terrain flags: render lowercase words instead of
    // screaming ALL_CAPS identifiers.
    auto readable = std::string();
    readable.reserve( flag.size() );
    for( const char ch : flag ) {
        if( ch == '_' ) {
            readable.push_back( ' ' );
        } else {
            readable.push_back( static_cast<char>( std::tolower( static_cast<unsigned char>( ch ) ) ) );
        }
    }
    return readable;
}

auto is_open() -> bool
{
    return g_open;
}

auto toggle() -> void
{
    set_open( !g_open );
}

auto set_open( bool open ) -> void
{
    g_open = open;
    if( open ) {
        g_panel_display_initialized = false;
    }
    if( !open ) {
        if( help_layer_open() ) {
            g_help_close_requested = true;
        }
        g_help_open = false;
        g_help_open_requested = false;
        g_keybar_shown.clear();
        g_focus_sync = false;
        g_focus_ring_visible = false;
        clear_context_menu();
    } else {
        g_focus = focus_slot::list;
        g_focus_sync = true;
        g_notice.clear();
        refresh_model();
    }
}

auto reset_session() -> void
{
    g_open = false;
    g_only_buildable = false;
    g_tab_index = 0;
    g_last_tab_index = -1;
    g_last_only_buildable = false;
    g_last_query.clear();
    g_search[0] = '\0';
    g_tabs.clear();
    g_candidates.clear();
    g_matches.clear();
    ui2::list::reset_view( g_viewport );
    g_viewport.maxitems = 0;
    g_selected_group.reset();
    g_list_scroll_y = 0.0f;
    g_notice.clear();
    g_pending_place_group.reset();
    g_legacy_pending = false;
    g_placement_handler_for_test = {};
    g_focus = focus_slot::list;
    g_focus_sync = false;
    g_focus_ring_visible = false;
    g_help_open = false;
    g_help_open_requested = false;
    g_help_close_requested = false;
    g_help_popup_id = 0;
    g_keybar_shown.clear();
    g_panel_display_initialized = false;
    g_panel_display_w = 0.0f;
    g_panel_display_h = 0.0f;
    g_panel_workspace_top = 0.0f;
    g_inline_row_actions.clear();
    g_inline_row_action_query = {};
    g_detail_build_button_rect = {};
    clear_context_menu();
    ui2::all_bindings::abandon_request();
    ui2::all_bindings::take_reopen_request();
}

auto has_deferred_action() -> bool
{
    return ui2::all_bindings::is_pending() || g_pending_place_group.has_value() || g_legacy_pending;
}

auto take_deferred_action() -> bool
{
    if( ui2::all_bindings::is_pending() ) {
        ui2::all_bindings::take();
        return true;
    }
    if( g_legacy_pending ) {
        g_legacy_pending = false;
        set_open( false );
        cata_imgui::legacy_popup_scope imgui_gate;
        constructions::construction_menu_legacy( false );
        return true;
    }
    if( g_pending_place_group.has_value() ) {
        const auto target_group = *g_pending_place_group;
        g_pending_place_group.reset();
        cata_imgui::legacy_popup_scope imgui_gate;
        if( g_placement_handler_for_test ) {
            g_placement_handler_for_test( target_group );
            return true;
        }
        auto &ch = get_player_character();
        const auto &inv = ch.crafting_inventory();
        if( !constructions::player_can_build_group( ch, inv, target_group ) ) {
            add_msg( m_info, _( "你无法建造该项目。" ) );
            return true;
        }
        if( !constructions::player_can_see_group( ch, target_group ) ) {
            add_msg( m_info, _( "It is too dark to construct right now." ) );
            return true;
        }
        uistate.last_construction = target_group;
        constructions::place_construction_group( target_group );
        return true;
    }
    return false;
}

auto set_placement_handler_for_test( placement_handler handler ) -> void
{
    g_placement_handler_for_test = std::move( handler );
}

auto pending_placement_group() -> std::optional<construction_group_str_id>
{
    return g_pending_place_group;
}

auto preferred_panel_size( float display_w, float display_h ) -> panel_size
{
    const auto margin = layout::panel_margin;
    const auto max_width = std::max( 320.0f, display_w - margin * 2.0f );
    const auto max_height = std::max( 240.0f, display_h - margin * 2.0f );
    return {
        .width = std::min( 1180.0f, max_width ),
        .height = std::min( 820.0f, max_height ),
    };
}

auto evaluate_group_status( const construction_group_str_id &group ) -> group_status_info
{
    auto &ch = get_player_character();
    return evaluate_group_internal( group, ch, ch.crafting_inventory() );
}

auto tabs() -> std::vector<category_tab>
{
    if( g_tabs.empty() ) {
        g_tabs = build_tabs();
    }
    return g_tabs;
}

auto current_tab_index() -> int
{
    return g_tab_index;
}

auto select_tab( int index ) -> void
{
    g_tabs = build_tabs();
    if( g_tabs.empty() ) {
        g_tab_index = 0;
        return;
    }
    const auto prev_only_tab = g_tab_index >= 0 && g_tab_index < static_cast<int>( g_tabs.size() ) &&
                               g_tabs[static_cast<std::size_t>( g_tab_index )].kind == tab_kind::only_buildable;
    g_tab_index = std::clamp( index, 0, static_cast<int>( g_tabs.size() ) - 1 );
    const auto &now_tab = g_tabs[static_cast<std::size_t>( g_tab_index )];
    if( now_tab.kind == tab_kind::only_buildable ) {
        g_only_buildable = true;
    } else if( prev_only_tab && now_tab.kind == tab_kind::all ) {
        g_only_buildable = false;
    }
    refresh_model();
}

auto select_category( const construction_category_id &cat_id ) -> bool
{
    g_tabs = build_tabs();
    for( auto idx = 0; idx < static_cast<int>( g_tabs.size() ); ++idx ) {
        const auto &tab = g_tabs[static_cast<std::size_t>( idx )];
        if( ( cat_id == construction_category_ALL && tab.kind == tab_kind::all ) ||
            ( cat_id == construction_category_FAVORITE && tab.kind == tab_kind::favorite ) ||
            ( tab.kind == tab_kind::category && tab.category_id == cat_id ) ) {
            select_tab( idx );
            return true;
        }
    }
    return false;
}

auto only_buildable() -> bool
{
    if( g_tab_index >= 0 && g_tab_index < static_cast<int>( g_tabs.size() ) &&
        g_tabs[static_cast<std::size_t>( g_tab_index )].kind == tab_kind::only_buildable ) {
        return true;
    }
    return g_only_buildable;
}

auto set_only_buildable( bool enabled ) -> void
{
    g_only_buildable = enabled;
    if( !enabled && g_tab_index >= 0 && g_tab_index < static_cast<int>( g_tabs.size() ) &&
        g_tabs[static_cast<std::size_t>( g_tab_index )].kind == tab_kind::only_buildable ) {
        g_tab_index = 0;
    }
    refresh_model();
}

auto search_text() -> std::string
{
    return std::string( g_search );
}

auto set_search_for_test( const std::string &query ) -> void
{
    std::snprintf( g_search, sizeof( g_search ), "%s", query.c_str() );
    refresh_model();
}

auto visible_row_count() -> int
{
    refresh_model();
    return static_cast<int>( g_matches.size() );
}

auto selected_row() -> int
{
    refresh_model();
    return display_of_selected();
}

auto selected_group() -> std::optional<construction_group_str_id>
{
    refresh_model();
    return g_selected_group;
}

auto visible_groups() -> std::vector<construction_group_str_id>
{
    refresh_model();
    auto out = std::vector<construction_group_str_id>();
    out.reserve( g_matches.size() );
    for( const auto source : g_matches ) {
        if( source >= 0 && static_cast<std::size_t>( source ) < g_candidates.size() ) {
            out.push_back( g_candidates[static_cast<std::size_t>( source )].group );
        }
    }
    return out;
}

auto row_snapshot_at( int display_row ) -> std::optional<row_snapshot>
{
    refresh_model();
    const auto source = ui2::list::true_index( g_matches, display_row );
    if( source < 0 || static_cast<std::size_t>( source ) >= g_candidates.size() ) {
        return std::nullopt;
    }
    return g_candidates[static_cast<std::size_t>( source )];
}

auto detail_snapshot_for( const construction_group_str_id &group ) -> detail_snapshot
{
    namespace ranges = std::ranges;
    auto &ch = get_player_character();
    const auto &inv = ch.crafting_inventory();
    const auto variants = variants_for_group( group );

    auto snap = detail_snapshot{};
    snap.group = group;
    snap.name = ui2::plain_text( group->name() );
    snap.favorite = is_favorite_group( group );
    snap.status = evaluate_group_internal( group, ch, inv );

    const auto &all_cats = construction_categories::get_all();
    for( const auto *con : variants ) {
        const auto cat_it = ranges::find( all_cats, con->category, &construction_category::id );
        if( cat_it != all_cats.end() ) {
            snap.category_name = ui2::plain_text( cat_it->name() );
            break;
        }
    }

    const auto origin_from_tile = []( const auto & tile ) -> std::optional<std::string> {
        if( tile.src.empty() ) {
            return std::nullopt;
        }
        return enumerate_as_string( tile.src.begin(), tile.src.end(), []( const auto & src ) {
            return string_format( "'%s'", remove_color_tags( src.second->name() ) );
        }, enumeration_conjunction::arrow );
    };
    auto origin_opt = std::optional<std::string>();
    for( const auto *con : variants ) {
        if( !con->post_terrain.is_empty() ) {
            origin_opt = origin_from_tile( con->post_terrain.obj() );
            break;
        }
        if( !con->post_furniture.is_empty() ) {
            origin_opt = origin_from_tile( con->post_furniture.obj() );
            break;
        }
    }
    snap.origin = remove_color_tags(
                      origin_opt.value_or( string_format( "'%s'", _( "Bright Nights" ) ) ) );

    auto stage_idx = 0;
    snap.stages.reserve( variants.size() );
    for( const auto *con : variants ) {
        snap.stages.push_back( build_stage_detail( *con, ++stage_idx, ch, inv ) );
    }
    return snap;
}

auto detail_snapshot_for_selected() -> std::optional<detail_snapshot>
{
    refresh_model();
    if( !g_selected_group.has_value() ) {
        return std::nullopt;
    }
    return detail_snapshot_for( *g_selected_group );
}

auto context_menu_row_actions( const row_action_query &query ) -> std::vector<row_action_item>
{
    auto items = std::vector<row_action_item>();
    items.push_back( {
        .id = row_action_id::select_and_place,
        .action_id = "select_and_place",
        .label = _( "选择并放置…" ),
        .enabled = query.has_selection && query.can_build,
        .reason = !query.has_selection
                  ? std::string( _( "没有选中的施工配方" ) )
                  : ( query.can_build ? std::string()
                      : ( query.disabled_reason.empty() ? std::string( _( "当前无法建造" ) )
                          : query.disabled_reason ) ),
    } );
    items.push_back( {
        .id = row_action_id::toggle_only_buildable,
        .action_id = "toggle_only_buildable",
        .label = _( "切换仅看可建造" ),
        .enabled = true,
        .reason = std::string(),
    } );
    return items;
}

auto confirm_selected_for_placement() -> bool
{
    refresh_model();
    const auto *row = selected_row_snapshot();
    if( row == nullptr ) {
        g_notice = _( "没有选中的施工配方。" );
        return false;
    }
    if( !row->status.can_build() ) {
        g_notice = row->status.reason.empty() ? _( "当前无法建造该配方。" ) : row->status.reason;
        return false;
    }
    g_pending_place_group = row->group;
    g_notice.clear();
    ui2::shell::return_to_game();
    return true;
}

auto activate_row_action( const row_action_query &query, row_action_id id ) -> bool
{
    switch( id ) {
        case row_action_id::select_and_place:
            if( !query.has_selection || !query.can_build ) {
                return false;
            }
            return confirm_selected_for_placement();
        case row_action_id::toggle_only_buildable:
            toggle_only_buildable_filter();
            return true;
    }
    return false;
}

auto row_rects_for_test() -> const std::vector<construction_row_rect>& // *NOPAD*
{
    return g_row_rects;
}

auto context_menu_state_for_test() -> const construction_context_menu_state& // *NOPAD*
{
    return g_context_menu_state;
}

auto context_menu_open() -> bool
{
    return context_menu_active();
}

auto open_context_menu_for_test( int display_row ) -> bool
{
    refresh_model();
    const auto source = ui2::list::true_index( g_matches, display_row );
    if( source < 0 || static_cast<std::size_t>( source ) >= g_candidates.size() ) {
        return false;
    }
    g_selected_group = g_candidates[static_cast<std::size_t>( source )].group;
    g_viewport.focus( display_row );
    g_focus = focus_slot::list;
    g_context_menu_query = row_action_query_now();
    g_inline_row_action_query = g_context_menu_query;
    g_inline_row_actions = context_menu_row_actions( g_context_menu_query );
    g_context_menu_pos = ImVec2( 160.0f, 160.0f );
    g_context_menu_last_size = ImVec2( 0.0f, 0.0f );
    g_context_menu_requested = true;
    g_context_menu_close_requested = false;
    g_context_menu_cursor = context_menu_first_enabled( g_inline_row_actions );
    return true;
}

auto inline_row_actions_for_test() -> std::vector<row_action_item>
{
    return g_inline_row_actions;
}

auto inline_row_action_query_for_test() -> row_action_query
{
    return g_inline_row_action_query;
}

auto detail_build_button_rect_for_test() -> screen_rect
{
    return g_detail_build_button_rect;
}

auto list_scroll_y() -> float
{
    return g_list_scroll_y;
}

auto notice_text() -> const std::string& // *NOPAD*
{
    return g_notice;
}

auto key_catalog() -> std::vector<key_entry>
{
    auto keys = std::vector<key_entry>();
    keys.reserve( 17 );
    keys.push_back( { .id = key_id::nav_up, .group = key_group::nav,
                      .label = "↑", .action = _( "上一施工配方" ),
                      .bar_action = _( "上移" ), .sdl_key = SDLK_UP } );
    keys.push_back( { .id = key_id::nav_down, .group = key_group::nav,
                      .label = "↓", .action = _( "下一施工配方" ),
                      .bar_action = _( "下移" ), .sdl_key = SDLK_DOWN } );
    keys.push_back( { .id = key_id::page_prev, .group = key_group::nav,
                      .label = "PgUp", .action = _( "上一页配方" ),
                      .bar_action = _( "上页" ), .sdl_key = SDLK_PAGEUP } );
    keys.push_back( { .id = key_id::page_next, .group = key_group::nav,
                      .label = "PgDn", .action = _( "下一页配方" ),
                      .bar_action = _( "下页" ), .sdl_key = SDLK_PAGEDOWN } );
    keys.push_back( { .id = key_id::first_row, .group = key_group::nav,
                      .label = "Home", .action = _( "跳到首个施工配方" ),
                      .bar_action = _( "首项" ), .sdl_key = SDLK_HOME } );
    keys.push_back( { .id = key_id::last_row, .group = key_group::nav,
                      .label = "End", .action = _( "跳到末尾施工配方" ),
                      .bar_action = _( "末项" ), .sdl_key = SDLK_END } );

    keys.push_back( { .id = key_id::tab_prev, .group = key_group::list,
                      .label = "←", .action = _( "切换到上一施工分类" ),
                      .bar_action = _( "上分类" ), .sdl_key = SDLK_LEFT } );
    keys.push_back( { .id = key_id::tab_next, .group = key_group::list,
                      .label = "→", .action = _( "切换到下一施工分类" ),
                      .bar_action = _( "下分类" ), .sdl_key = SDLK_RIGHT } );
    keys.push_back( { .id = key_id::focus_next, .group = key_group::list,
                      .label = "Tab / Shift+Tab",
                      .action = _( "切换焦点（分类→搜索→筛选→列表→按钮）" ),
                      .bar_action = _( "切焦点" ), .sdl_key = SDLK_TAB } );

    keys.push_back( { .id = key_id::confirm_build, .group = key_group::action,
                      .label = "Enter", .action = _( "选择并进入地图选址" ),
                      .bar_action = _( "建造" ), .sdl_key = SDLK_RETURN } );
    keys.push_back( { .id = key_id::activate_focus, .group = key_group::action,
                      .label = "Space", .action = _( "激活当前焦点控件" ),
                      .bar_action = _( "激活" ), .sdl_key = SDLK_SPACE } );
    keys.push_back( { .id = key_id::toggle_buildable, .group = key_group::action,
                      .label = "U", .action = _( "切换仅看可建造" ),
                      .bar_action = _( "仅可建" ), .sdl_key = SDLK_U } );
    keys.push_back( { .id = key_id::toggle_favorite, .group = key_group::action,
                      .label = "F", .action = _( "加入或移出施工收藏" ),
                      .bar_action = _( "收藏" ), .sdl_key = SDLK_F } );

    keys.push_back( { .id = key_id::help_keys, .group = key_group::panel,
                      .label = "F1", .action = _( "打开 / 关闭键位表" ),
                      .bar_action = _( "键位表" ), .sdl_key = SDLK_F1 } );
    keys.push_back( { .id = key_id::dismiss, .group = key_group::panel,
                      .label = "Esc",
                      .action = _( "依次关闭菜单/键位表、退出搜索/过滤或关闭面板" ),
                      .bar_action = _( "返回/关闭" ), .sdl_key = SDLK_ESCAPE } );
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

auto focus_enabled( focus_slot slot, const keybar_context &context ) -> bool
{
    switch( slot ) {
        case focus_slot::tabs:
        case focus_slot::search:
        case focus_slot::only_buildable:
        case focus_slot::list:
        case focus_slot::legacy_button:
            return true;
        case focus_slot::build_button:
            return context.has_selection && context.can_build;
        case focus_slot::favorite_button:
            return context.has_selection;
    }
    return false;
}

auto cycle_focus( focus_slot current, bool backwards, const keybar_context &context )
-> focus_slot
{
    static constexpr focus_slot order[] = {
        focus_slot::tabs,
        focus_slot::search,
        focus_slot::only_buildable,
        focus_slot::list,
        focus_slot::build_button,
        focus_slot::favorite_button,
        focus_slot::legacy_button,
    };
    constexpr auto count = static_cast<int>( sizeof( order ) / sizeof( order[0] ) );
    auto index = 0;
    for( auto i = 0; i < count; ++i ) {
        if( order[i] == current ) {
            index = i;
            break;
        }
    }
    for( auto step = 0; step < count; ++step ) {
        index = ( index + ( backwards ? count - 1 : 1 ) ) % count;
        if( focus_enabled( order[index], context ) ) {
            return order[index];
        }
    }
    return current;
}

auto key_handles( key_id id, const keybar_context &context ) -> bool
{
    if( id == key_id::all_bindings ) {
        return false;
    }
    if( context.menu_open ) {
        return id == key_id::nav_up || id == key_id::nav_down ||
               id == key_id::confirm_build || id == key_id::dismiss;
    }
    switch( id ) {
        case key_id::hide_overlay:
        case key_id::dismiss:
            return true;
        case key_id::help_keys:
            return true;
        case key_id::focus_next:
            return !context.help_open;
        case key_id::nav_up:
        case key_id::nav_down:
        case key_id::page_prev:
        case key_id::page_next:
        case key_id::first_row:
        case key_id::last_row:
            return context.has_rows && !context.help_open && !context.search_focused &&
                   context.focus == focus_slot::list;
        case key_id::tab_prev:
        case key_id::tab_next:
            return !context.help_open && !context.search_focused &&
                   ( context.focus == focus_slot::list || context.focus == focus_slot::tabs );
        case key_id::confirm_build:
            return !context.help_open && !context.search_focused &&
                   context.focus == focus_slot::list && context.has_selection;
        case key_id::activate_focus:
            return !context.help_open && !context.search_focused &&
                   focus_enabled( context.focus, context ) &&
                   ( context.focus == focus_slot::only_buildable ||
                     context.focus == focus_slot::build_button ||
                     context.focus == focus_slot::favorite_button ||
                     context.focus == focus_slot::legacy_button );
        case key_id::toggle_buildable:
            return !context.help_open && !context.search_focused;
        case key_id::toggle_favorite:
            return !context.help_open && !context.search_focused && context.has_selection;
        case key_id::all_bindings:
            return false;
    }
    return false;
}

auto key_dispatch_effect( key_id id, const keybar_context &context ) -> key_effect
{
    if( !key_handles( id, context ) ) {
        return key_effect::none;
    }
    switch( id ) {
        case key_id::nav_up:
        case key_id::nav_down:
        case key_id::page_prev:
        case key_id::page_next:
        case key_id::first_row:
        case key_id::last_row:
        case key_id::tab_prev:
        case key_id::tab_next:
        case key_id::focus_next:
        case key_id::activate_focus:
        case key_id::toggle_buildable:
        case key_id::toggle_favorite:
            return key_effect::changed;
        case key_id::confirm_build:
            return key_effect::confirm_build;
        case key_id::help_keys:
            return key_effect::help;
        case key_id::dismiss:
            return key_effect::dismiss;
        case key_id::hide_overlay:
            return key_effect::overlay;
        case key_id::all_bindings:
            return key_effect::none;
    }
    return key_effect::none;
}

auto keybar_entries( const keybar_context &context ) -> std::vector<key_entry>
{
    auto shown = std::vector<key_entry>();
    const key_group order[] = {
        key_group::nav, key_group::list, key_group::action, key_group::panel
    };
    for( const auto group : order ) {
        for( const auto &entry : key_catalog() ) {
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
    if( context.menu_open ) {
        return _( "右键菜单：↑ 上移 · ↓ 下移 · Enter 确认 · Esc 关闭菜单" );
    }
    if( context.search_focused ) {
        text = _( "输入施工搜索关键词…" );
    }
    for( const auto &entry : keybar_entries( context ) ) {
        if( !text.empty() ) {
            text += " · ";
        }
        text += entry.label + " " + entry.bar_action;
    }
    return text;
}

auto keybar_context_now() -> keybar_context
{
    if( g_open ) {
        refresh_model();
    }
    return build_keybar_context();
}

auto key_for_key( int sdl_key, bool /*shift*/, const keybar_context &context )
-> std::optional<key_id>
{
    if( sdl_key == SDLK_RETURN || sdl_key == SDLK_RETURN2 || sdl_key == SDLK_KP_ENTER ) {
        if( context.focus != focus_slot::list &&
            key_handles( key_id::activate_focus, context ) ) {
            return key_id::activate_focus;
        }
        if( key_handles( key_id::confirm_build, context ) ) {
            return key_id::confirm_build;
        }
        return std::nullopt;
    }
    if( sdl_key == SDLK_SPACE ) {
        if( key_handles( key_id::activate_focus, context ) ) {
            return key_id::activate_focus;
        }
        return std::nullopt;
    }
    if( sdl_key == SDLK_LEFTBRACKET ) {
        return key_id::tab_prev;
    }
    if( sdl_key == SDLK_RIGHTBRACKET ) {
        return key_id::tab_next;
    }
    for( const auto &entry : key_catalog() ) {
        if( entry.sdl_key != 0 && entry.sdl_key == sdl_key ) {
            return entry.id;
        }
    }
    return std::nullopt;
}

auto focused_slot() -> focus_slot
{
    return g_focus;
}

auto focus_ring_visible() -> bool
{
    return g_focus_ring_visible;
}

auto native_nav_allowed() -> bool
{
    return help_layer_open();
}

auto keybar_shown_text() -> std::string
{
    return g_keybar_shown;
}

auto keys_help_open() -> bool
{
    return g_help_open;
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
    ui2::all_bindings::request_open();
    g_help_open = false;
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

auto handle_key( int sdl_key, bool shift, bool /*num_lock*/ ) -> bool
{
    if( !g_open ) {
        return false;
    }
    if( context_menu_active() ) {
        g_context_menu_sdl_key_seen = true;
        const auto items = context_menu_row_actions( g_context_menu_query );
        switch( sdl_key ) {
            case SDLK_ESCAPE:
                g_context_menu_close_requested = true;
                break;
            case SDLK_UP:
                context_menu_move_cursor( items, -1 );
                break;
            case SDLK_DOWN:
                context_menu_move_cursor( items, 1 );
                break;
            case SDLK_RETURN:
            case SDLK_RETURN2:
            case SDLK_KP_ENTER:
                g_swallow_enter_text = true;
                context_menu_activate_cursor( g_context_menu_query, items );
                break;
            default:
                break;
        }
        return true;
    }

    refresh_model();
    const auto context = build_keybar_context();
    const auto mapped = key_for_key( sdl_key, shift, context );
    if( !mapped.has_value() ) {
        return false;
    }
    const auto id = *mapped;
    if( !key_handles( id, context ) ) {
        return false;
    }
    const auto effect = key_dispatch_effect( id, context );
    if( effect == key_effect::none ) {
        return false;
    }

    switch( effect ) {
        case key_effect::help:
            if( g_help_open ) {
                g_help_open = false;
                g_help_close_requested = true;
            } else {
                g_help_open = true;
                g_help_open_requested = true;
            }
            return true;
        case key_effect::dismiss:
            // Layered Escape: context menu (handled above) -> F1 table ->
            // exit search focus -> clear active search filter -> close panel.
            if( help_layer_open() ) {
                g_help_open = false;
                g_help_close_requested = true;
                return true;
            }
            if( g_focus == focus_slot::search ) {
                g_focus = focus_slot::list;
                g_focus_sync = true;
                return true;
            }
            if( g_search[0] != '\0' ) {
                g_search[0] = '\0';
                refresh_model();
                return true;
            }
            if( !ui2::shell::handle_escape( false ) ) {
                ui2::shell::close_all();
            }
            return true;
        case key_effect::confirm_build:
            confirm_selected_for_placement();
            return true;
        case key_effect::changed:
            switch( id ) {
                case key_id::nav_up:
                    g_viewport.move_up( g_matches.size() );
                    sync_selected_to_viewport();
                    return true;
                case key_id::nav_down:
                    g_viewport.move_down( g_matches.size() );
                    sync_selected_to_viewport();
                    return true;
                case key_id::page_prev:
                    g_viewport.prev_page( g_matches.size() );
                    sync_selected_to_viewport();
                    return true;
                case key_id::page_next:
                    g_viewport.next_page( g_matches.size() );
                    sync_selected_to_viewport();
                    return true;
                case key_id::first_row:
                    if( !g_matches.empty() ) {
                        g_viewport.focus( 0 );
                        sync_selected_to_viewport();
                    }
                    return true;
                case key_id::last_row:
                    if( !g_matches.empty() ) {
                        g_viewport.focus( static_cast<int>( g_matches.size() ) - 1 );
                        sync_selected_to_viewport();
                    }
                    return true;
                case key_id::tab_prev:
                    switch_tab_by_delta( -1 );
                    return true;
                case key_id::tab_next:
                    switch_tab_by_delta( 1 );
                    return true;
                case key_id::focus_next:
                    g_focus = cycle_focus( g_focus, shift, context );
                    g_focus_sync = true;
                    return true;
                case key_id::toggle_buildable:
                    toggle_only_buildable_filter();
                    return true;
                case key_id::toggle_favorite:
                    if( g_selected_group.has_value() ) {
                        toggle_favorite_group( *g_selected_group );
                        refresh_model();
                    }
                    return true;
                case key_id::activate_focus:
                    switch( g_focus ) {
                        case focus_slot::only_buildable:
                            toggle_only_buildable_filter();
                            return true;
                        case focus_slot::build_button:
                            confirm_selected_for_placement();
                            return true;
                        case focus_slot::favorite_button:
                            if( g_selected_group.has_value() ) {
                                toggle_favorite_group( *g_selected_group );
                                refresh_model();
                            }
                            return true;
                        case focus_slot::legacy_button:
                            g_legacy_pending = true;
                            return true;
                        default:
                            return true;
                    }
                default:
                    return false;
            }
        case key_effect::overlay:
            return true;
        case key_effect::none:
            return false;
    }
    return false;
}

auto handle_text( const char *text ) -> bool
{
    if( !g_open ) {
        return false;
    }
    if( context_menu_active() ) {
        g_swallow_enter_text = false;
        return true;
    }
    if( g_swallow_enter_text ) {
        g_swallow_enter_text = false;
        const auto typed = std::string( text != nullptr ? text : "" );
        if( typed == "\r" || typed == "\n" ) {
            return true;
        }
    }
    return false;
}

auto handle_wheel( float /*delta*/ ) -> bool
{
    if( !g_open ) {
        return false;
    }
    return context_menu_active();
}

auto draw() -> void
{
    if( !g_open ) {
        return;
    }

    if( ui2::all_bindings::take_reopen_request() ) {
        g_help_open = true;
        g_help_open_requested = true;
    }
    g_row_rects.clear();
    g_detail_build_button_rect = {};
    g_focus_ring_visible = false;
    const auto sdl_menu_key_this_frame = g_context_menu_sdl_key_seen;
    g_context_menu_sdl_key_seen = false;
    const auto menu_active = context_menu_active();
    refresh_model();

    const auto display_size = ImGui::GetIO().DisplaySize;
    const auto panel = preferred_panel_size( display_size.x, display_size.y );
    const float workspace_top = ui2::shell::workspace_top();
    const auto placement = layout::centered_panel_placement( {
        .display = display_size,
        .size = ImVec2( panel.width, panel.height ),
        .top = workspace_top,
    } );
    const auto display_changed = !g_panel_display_initialized ||
                                 g_panel_display_w != display_size.x ||
                                 g_panel_display_h != display_size.y ||
                                 g_panel_workspace_top != workspace_top;
    if( display_changed ) {
        ImGui::SetNextWindowPos( placement.pos, ImGuiCond_Always );
        ImGui::SetNextWindowSize( placement.size, ImGuiCond_Always );
        g_panel_display_initialized = true;
        g_panel_display_w = display_size.x;
        g_panel_display_h = display_size.y;
        g_panel_workspace_top = workspace_top;
    }

    const auto window_title = std::string( _( "施工建造" ) ) + "###ui2_construction";
    if( !ImGui::Begin( window_title.c_str(), &g_open, ImGuiWindowFlags_NoNavInputs ) ) {
        if( help_layer_open() ) {
            g_help_close_requested = true;
        }
        g_help_open = false;
        g_help_open_requested = false;
        g_keybar_shown.clear();
        clear_context_menu();
        ImGui::End();
        return;
    }

    const auto focus_search_now = g_focus_sync && g_focus == focus_slot::search;
    if( g_focus_sync ) {
        g_focus_sync = false;
        ImGui::ClearActiveID();
    }

    // Actions that mutate g_candidates/g_tabs or close the panel are deferred
    // until after their owning loops / ImGui::End() so no drawn frame can
    // dereference invalidated vector references.
    auto confirm_requested = false;
    auto toggle_favorite_target = std::optional<construction_group_str_id>();
    auto pending_menu_action = std::optional<row_action_id>();
    auto pending_menu_query = row_action_query{};

    // Category tabs strip (wraps smoothly on narrower displays).
    {
        const auto style = ImGui::GetStyle();
        const auto avail_right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        auto clicked_tab = std::optional<int>();
        ImGui::BeginDisabled( menu_active );
        for( auto idx = 0; idx < static_cast<int>( g_tabs.size() ); ++idx ) {
            const auto tab_label = g_tabs[static_cast<std::size_t>( idx )].label;
            const auto is_current = idx == g_tab_index;
            if( idx > 0 ) {
                const auto next_w = ImGui::CalcTextSize( tab_label.c_str() ).x +
                                    style.FramePadding.x * 2.0f + style.ItemSpacing.x;
                if( ImGui::GetItemRectMax().x + next_w < avail_right ) {
                    ImGui::SameLine();
                }
            }
            if( is_current ) {
                ImGui::PushStyleColor( ImGuiCol_Button, ui2::style::active_bg );
                ImGui::PushStyleColor( ImGuiCol_ButtonHovered, ui2::style::active_bg );
            }
            ImGui::PushID( idx );
            if( ImGui::SmallButton( tab_label.c_str() ) && !menu_active ) {
                clicked_tab = idx;
            }
            interaction::hover_cursor( interaction::cursor::hand );
            if( is_current && g_focus == focus_slot::tabs ) {
                draw_focus_ring( true );
            }
            ImGui::PopID();
            if( is_current ) {
                ImGui::PopStyleColor( 2 );
            }
        }
        ImGui::EndDisabled();
        if( clicked_tab.has_value() ) {
            select_tab( *clicked_tab );
            g_focus = focus_slot::tabs;
        }
    }

    ImGui::Separator();

    // Search + filter toolbar
    ImGui::SetNextItemWidth( 300.0f );
    if( focus_search_now && !menu_active ) {
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::BeginDisabled( menu_active );
    ImGui::InputTextWithHint( "##construction_search", _( "搜索施工名称 / 材料 / 工具…" ),
                              g_search, IM_ARRAYSIZE( g_search ) );
    ImGui::EndDisabled();
    interaction::hover_cursor( interaction::cursor::ibeam );
    if( ImGui::IsItemActivated() && !menu_active ) {
        g_focus = focus_slot::search;
    }
    draw_focus_ring( g_focus == focus_slot::search );

    ImGui::SameLine();
    auto only_b = only_buildable();
    ImGui::BeginDisabled( menu_active );
    if( ImGui::Checkbox( _( "仅看可建造" ), &only_b ) && !menu_active ) {
        set_only_buildable( only_b );
        g_focus = focus_slot::only_buildable;
    }
    ImGui::EndDisabled();
    interaction::hover_cursor( interaction::cursor::hand );
    draw_focus_ring( g_focus == focus_slot::only_buildable );

    ImGui::SameLine();
    ImGui::TextDisabled( _( "配方 %d / %d" ),
                         static_cast<int>( g_matches.size() ),
                         static_cast<int>( g_candidates.size() ) );

    ImGui::SameLine();
    ImGui::BeginDisabled( menu_active );
    if( ImGui::SmallButton( _( "旧版施工界面…" ) ) && !menu_active ) {
        g_legacy_pending = true;
        g_focus = focus_slot::legacy_button;
    }
    ImGui::EndDisabled();
    interaction::hover_cursor( interaction::cursor::hand );
    draw_focus_ring( g_focus == focus_slot::legacy_button );

    if( !g_notice.empty() ) {
        ImGui::TextColored( ui2::style::warning, "%s", g_notice.c_str() );
    }
    ImGui::Separator();

    // Reserve footer space for the 0-step keybar.
    const auto keybar_visible = get_option<bool>( "UI2_KEYBAR" );
    const auto keybar_height = keybar_visible
                               ? ImGui::GetTextLineHeightWithSpacing() * 2.0f +
                                 ImGui::GetStyle().ItemSpacing.y * 4.0f
                               : 0.0f;
    const auto inner_height = std::max( 1.0f, ImGui::GetContentRegionAvail().y - keybar_height );
    const auto row_height = std::max( 1.0f, ImGui::GetFrameHeightWithSpacing() );
    const auto rows_per_page = std::max( 1, static_cast<int>( ( inner_height - 8.0f ) / row_height ) );
    if( g_viewport.maxitems != rows_per_page ) {
        g_viewport.maxitems = rows_per_page;
        ui2::list::clamp_view( g_viewport, g_matches.size() );
        const auto display = display_of_selected();
        if( display >= 0 ) {
            g_viewport.focus( display );
        }
    }

    const auto list_width = std::clamp( ImGui::GetContentRegionAvail().x * 0.44f, 340.0f, 520.0f );
    const auto list_flags = ImGuiWindowFlags_NoNavInputs |
                            ( menu_active ? ImGuiWindowFlags_NoScrollWithMouse : 0 );
    if( ImGui::BeginChild( "construction_list", ImVec2( list_width, inner_height ), true,
                           list_flags ) ) {
        if( g_matches.empty() ) {
            ImGui::TextDisabled( "%s", _( "（没有匹配的施工配方）" ) );
        } else {
            const auto start = g_viewport.start;
            const auto limit = g_viewport.visible_end( g_matches.size() );
            const auto full_avail_w = ImGui::GetContentRegionAvail().x;
            const auto inline_btn_w = 68.0f;
            const auto spacing_x = ImGui::GetStyle().ItemSpacing.x;
            const auto selected_query_now = row_action_query_now();
            const auto selected_actions = context_menu_row_actions( selected_query_now );

            for( auto cur = start; cur < limit; ++cur ) {
                const auto source = ui2::list::true_index( g_matches, cur );
                if( source < 0 || static_cast<std::size_t>( source ) >= g_candidates.size() ) {
                    continue;
                }
                // Snapshot fields by value so nothing in this loop can hold a
                // dangling reference into g_candidates.
                const auto row = g_candidates[static_cast<std::size_t>( source )];
                const auto is_selected = g_selected_group.has_value() && *g_selected_group == row.group;
                const auto can_build_row = row.status.can_build();
                const auto draw_width = is_selected
                                        ? std::max( 80.0f, full_avail_w - inline_btn_w - spacing_x )
                                        : full_avail_w;
                const auto cells = ui2::list::row_cells{
                    .name = row.favorite ? ( "* " + row.name ) : row.name,
                    .suffix = row.status.status_label,
                };
                const auto colors = ui2::list::colors_for(
                                        is_selected, status_color_nc( row.status.status ),
                                        false, false, false, false );
                const auto event = ui2::list::draw_row( cur, draw_width, is_selected, cells, colors );
                interaction::hover_cursor( interaction::cursor::hand );
                const auto row_rect = current_item_rect();
                auto row_right_clicked = ImGui::IsItemClicked( ImGuiMouseButton_Right );
                if( is_selected && g_focus == focus_slot::list ) {
                    draw_focus_ring( true );
                }
                if( !can_build_row && !row.status.reason.empty() &&
                    ImGui::IsItemHovered() && !menu_active ) {
                    ImGui::SetTooltip( "%s", row.status.reason.c_str() );
                }

                auto build_btn_rect = screen_rect{};
                if( is_selected ) {
                    g_inline_row_action_query = selected_query_now;
                    g_inline_row_actions = selected_actions;
                    ImGui::SameLine();
                    ImGui::PushID( cur );
                    ImGui::BeginDisabled( menu_active || !can_build_row );
                    if( ImGui::SmallButton( _( "建造…" ) ) && !menu_active ) {
                        confirm_requested = true;
                    }
                    ImGui::EndDisabled();
                    build_btn_rect = current_item_rect();
                    if( !can_build_row && !row.status.reason.empty() &&
                        ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) && !menu_active ) {
                        ImGui::SetTooltip( "%s", row.status.reason.c_str() );
                    }
                    ImGui::PopID();
                }

                const auto clip_min = ImGui::GetWindowDrawList()->GetClipRectMin();
                const auto clip_max = ImGui::GetWindowDrawList()->GetClipRectMax();
                const auto clipped = clip_rect_to( row_rect, clip_min, clip_max );
                const auto rect_visible = !clipped.empty();
                if( rect_visible ) {
                    g_row_rects.push_back( {
                        .display_row = cur,
                        .rect = clipped,
                        .build_button_rect = clip_rect_to( build_btn_rect, clip_min, clip_max ),
                    } );
                }
                if( !row_right_clicked && rect_visible && !menu_active &&
                    ImGui::IsWindowHovered( ImGuiHoveredFlags_AllowWhenBlockedByActiveItem ) &&
                    ImGui::IsMouseClicked( ImGuiMouseButton_Right ) ) {
                    const auto mouse = ImGui::GetIO().MousePos;
                    if( mouse.x >= clipped.x0 && mouse.x <= clipped.x1 &&
                        mouse.y >= clipped.y0 && mouse.y <= clipped.y1 ) {
                        row_right_clicked = true;
                    }
                }
                if( !menu_active ) {
                    if( event.clicked ) {
                        g_selected_group = row.group;
                        g_viewport.focus( cur );
                        g_focus = focus_slot::list;
                    }
                    if( row_right_clicked ) {
                        g_selected_group = row.group;
                        g_viewport.focus( cur );
                        g_focus = focus_slot::list;
                        const auto row_query = row_action_query_now();
                        g_context_menu_query = row_query;
                        g_inline_row_action_query = row_query;
                        g_inline_row_actions = context_menu_row_actions( row_query );
                        g_context_menu_pos = ImGui::GetIO().MousePos;
                        g_context_menu_last_size = ImVec2( 0.0f, 0.0f );
                        g_context_menu_requested = true;
                        g_context_menu_close_requested = false;
                        g_context_menu_cursor = -1;
                    }
                }
            }
        }
        g_list_scroll_y = ImGui::GetScrollY();
    }
    ImGui::EndChild();

    ImGui::SameLine();
    const auto detail_flags = ImGuiWindowFlags_NoNavInputs |
                              ( menu_active ? ImGuiWindowFlags_NoScrollWithMouse : 0 );
    if( ImGui::BeginChild( "construction_detail", ImVec2( 0.0f, inner_height ), true,
                           detail_flags ) ) {
        const auto detail_opt = detail_snapshot_for_selected();
        if( !detail_opt.has_value() ) {
            ImGui::TextDisabled( "%s", _( "请在左侧选择一个施工配方。" ) );
        } else {
            const auto &detail = *detail_opt;
            ImGui::TextUnformatted( detail.name.c_str() );
            ImGui::TextDisabled( _( "分类：%s ｜ 来源：%s" ),
                                 detail.category_name.empty() ? _( "其他" ) : detail.category_name.c_str(),
                                 detail.origin.c_str() );
            ImGui::TextColored( status_color_imgui( detail.status.status ),
                                _( "状态：%s%s%s" ),
                                detail.status.status_label.c_str(),
                                detail.status.reason.empty() ? "" : " — ",
                                detail.status.reason.c_str() );

            // Primary action buttons
            ImGui::BeginDisabled( menu_active || !detail.status.can_build() );
            const auto detail_build_label = std::string( _( "建造…" ) ) + "##detail_build";
            if( ImGui::Button( detail_build_label.c_str(), ImVec2( 120.0f, 0.0f ) ) && !menu_active ) {
                confirm_requested = true;
            }
            ImGui::EndDisabled();
            g_detail_build_button_rect = current_item_rect();
            interaction::hover_cursor( interaction::cursor::hand );
            if( ImGui::IsItemClicked() && !menu_active && detail.status.can_build() ) {
                g_focus = focus_slot::build_button;
            }
            draw_focus_ring( g_focus == focus_slot::build_button && detail.status.can_build() );
            if( !detail.status.can_build() && !detail.status.reason.empty() &&
                ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) && !menu_active ) {
                ImGui::SetTooltip( "%s", detail.status.reason.c_str() );
            }

            ImGui::SameLine();
            ImGui::BeginDisabled( menu_active );
            const auto *fav_label = detail.favorite ? _( "取消收藏" ) : _( "加入收藏" );
            if( ImGui::Button( fav_label ) && !menu_active ) {
                toggle_favorite_target = detail.group;
                g_focus = focus_slot::favorite_button;
            }
            ImGui::EndDisabled();
            interaction::hover_cursor( interaction::cursor::hand );
            draw_focus_ring( g_focus == focus_slot::favorite_button );

            ImGui::Separator();

            for( const auto &stage : detail.stages ) {
                if( detail.stages.size() > 1 ) {
                    ImGui::SeparatorText( string_format( _( "阶段/变体 #%d：%s" ),
                                                         stage.stage_number, stage.result_name ).c_str() );
                } else {
                    ImGui::Text( _( "产物：%s" ), stage.result_name.c_str() );
                }
                if( !stage.result_description.empty() ) {
                    ImGui::TextWrapped( "%s", stage.result_description.c_str() );
                }
                if( stage.movecost > 0 || stage.bash_min != -1 || stage.bash_max != -1 ) {
                    const auto bash_text = ( stage.bash_min == -1 && stage.bash_max == -1 )
                                           ? std::string( _( "不可破坏" ) )
                                           : string_format( "%d - %d", stage.bash_min, stage.bash_max );
                    ImGui::TextDisabled( _( "移动消耗：%d ｜ 破坏强度：%s" ),
                                         stage.movecost, bash_text.c_str() );
                }
                if( !stage.pre_requirement_name.empty() ) {
                    ImGui::TextColored( stage.pre_requirement_met ? ui2::style::accent : ui2::style::danger,
                                        _( "前置地形/设施：%s（%s）" ),
                                        stage.pre_requirement_name.c_str(),
                                        stage.pre_requirement_met ? _( "附近满足" ) : _( "附近缺少" ) );
                }
                if( !stage.pre_flags.empty() ) {
                    auto flags_str = std::string();
                    for( const auto &fl : stage.pre_flags ) {
                        if( !flags_str.empty() ) {
                            flags_str += ", ";
                        }
                        flags_str += fl;
                    }
                    ImGui::PushStyleColor( ImGuiCol_Text,
                                           ImGui::GetStyleColorVec4( ImGuiCol_TextDisabled ) );
                    ImGui::PushTextWrapPos( 0.0f );
                    ImGui::TextUnformatted(
                        string_format( _( "地形标签要求：%s" ), flags_str ).c_str() );
                    ImGui::PopTextWrapPos();
                    ImGui::PopStyleColor();
                }
                if( !stage.pre_note.empty() ) {
                    ImGui::TextWrapped( _( "说明：%s" ), stage.pre_note.c_str() );
                }
                if( !stage.time_text.empty() ) {
                    ImGui::Text( _( "预计耗时：%s" ), stage.time_text.c_str() );
                }

                // Skills section
                ImGui::Spacing();
                ImGui::TextUnformatted( _( "技能要求：" ) );
                if( stage.skills.empty() ) {
                    ImGui::TextColored( ui2::style::accent, "  %s", _( "无需技能" ) );
                } else {
                    for( const auto &sk : stage.skills ) {
                        ImGui::TextColored(
                            sk.satisfied ? ui2::style::accent : ui2::style::danger,
                            _( "  • %s：需要 %d 级（当前 %d 级）" ),
                            sk.name.c_str(), sk.required_level, sk.current_level );
                    }
                }

                // Tools & Qualities section
                ImGui::Spacing();
                ImGui::TextUnformatted( _( "工具与品质要求：" ) );
                if( stage.qualities.empty() && stage.tools.empty() ) {
                    ImGui::TextColored( ui2::style::accent, "  %s", _( "无需工具" ) );
                } else {
                    for( const auto &q : stage.qualities ) {
                        ImGui::TextColored(
                            q.satisfied ? ui2::style::accent : ui2::style::danger,
                            _( "  • %s %d 级（需 %d 件，当前最高 %d 级）" ),
                            q.name.c_str(), q.required_level, q.required_count, q.current_level );
                    }
                    for( const auto &group_entry : stage.tools ) {
                        auto line = std::string( "  • " );
                        for( auto i = std::size_t{ 0 }; i < group_entry.choices.size(); ++i ) {
                            const auto &ch_entry = group_entry.choices[i];
                            if( i > 0 ) {
                                line += _( " 或 " );
                            }
                            if( ch_entry.owned == item::INFINITE_CHARGES ) {
                                line += string_format( _( "%s（需 %d，无限）" ),
                                                       ch_entry.name, ch_entry.required );
                            } else if( ch_entry.missing > 0 ) {
                                line += string_format( _( "%s（需 %d，已有 %d，缺 %d）" ),
                                                       ch_entry.name, ch_entry.required,
                                                       ch_entry.owned, ch_entry.missing );
                            } else {
                                line += string_format( _( "%s（需 %d，已有 %d）" ),
                                                       ch_entry.name, ch_entry.required,
                                                       ch_entry.owned );
                            }
                        }
                        ImGui::TextColored(
                            group_entry.satisfied ? ui2::style::accent : ui2::style::danger,
                            "%s", line.c_str() );
                    }
                }

                // Components section
                ImGui::Spacing();
                ImGui::TextUnformatted( _( "材料消耗：" ) );
                if( stage.components.empty() ) {
                    ImGui::TextColored( ui2::style::accent, "  %s", _( "无需材料" ) );
                } else {
                    for( const auto &group_entry : stage.components ) {
                        auto line = std::string( "  • " );
                        for( auto i = std::size_t{ 0 }; i < group_entry.choices.size(); ++i ) {
                            const auto &ch_entry = group_entry.choices[i];
                            if( i > 0 ) {
                                line += _( " 或 " );
                            }
                            if( ch_entry.owned == item::INFINITE_CHARGES ) {
                                line += string_format( _( "%s（需 %d，无限）" ),
                                                       ch_entry.name, ch_entry.required );
                            } else if( ch_entry.missing > 0 ) {
                                line += string_format( _( "%s（需 %d，已有 %d，缺 %d）" ),
                                                       ch_entry.name, ch_entry.required,
                                                       ch_entry.owned, ch_entry.missing );
                            } else {
                                line += string_format( _( "%s（需 %d，已有 %d）" ),
                                                       ch_entry.name, ch_entry.required,
                                                       ch_entry.owned );
                            }
                        }
                        ImGui::TextColored(
                            group_entry.satisfied ? ui2::style::accent : ui2::style::danger,
                            "%s", line.c_str() );
                    }
                }
                ImGui::Spacing();
            }
        }
    }
    ImGui::EndChild();

    // Right-click context menu (drawn outside child regions so it is never clipped).
    {
        g_context_menu_state = {};
        g_context_menu_state.pointer = {
            .x0 = g_context_menu_pos.x, .y0 = g_context_menu_pos.y,
            .x1 = g_context_menu_pos.x, .y1 = g_context_menu_pos.y,
        };
        const auto *row_menu_id = "##construction_row_context";
        const auto opened_now = g_context_menu_requested;
        if( opened_now ) {
            g_context_menu_requested = false;
            ImGui::OpenPopup( row_menu_id );
        }
        if( opened_now || g_context_menu_open || g_context_menu_close_requested ) {
            const auto menu_items = context_menu_row_actions( g_context_menu_query );
            if( opened_now ) {
                g_context_menu_cursor = context_menu_first_enabled( menu_items );
            }
            if( !sdl_menu_key_this_frame && g_context_menu_open ) {
                if( ImGui::IsKeyPressed( ImGuiKey_Escape, false ) ) {
                    g_context_menu_close_requested = true;
                } else if( ImGui::IsKeyPressed( ImGuiKey_UpArrow, false ) ) {
                    context_menu_move_cursor( menu_items, -1 );
                } else if( ImGui::IsKeyPressed( ImGuiKey_DownArrow, false ) ) {
                    context_menu_move_cursor( menu_items, 1 );
                } else if( ImGui::IsKeyPressed( ImGuiKey_Enter, false ) ||
                           ImGui::IsKeyPressed( ImGuiKey_KeypadEnter, false ) ) {
                    g_swallow_enter_text = true;
                    const auto cursor = g_context_menu_cursor;
                    if( context_menu_entry_enabled( menu_items, cursor ) ) {
                        if( cursor < static_cast<int>( menu_items.size() ) ) {
                            pending_menu_action = menu_items[static_cast<std::size_t>( cursor )].id;
                            pending_menu_query = g_context_menu_query;
                        }
                        g_context_menu_close_requested = true;
                    }
                }
            }
            const auto *cancel_label = _( "取消" );
            const auto &menu_style = ImGui::GetStyle();
            auto text_width = ImGui::CalcTextSize( cancel_label ).x;
            for( const auto &item : menu_items ) {
                text_width = std::max( text_width, ImGui::CalcTextSize( item.label.c_str() ).x );
            }
            const auto estimate = ImVec2(
                                      std::max( text_width + menu_style.FramePadding.x * 2.0f +
                                                menu_style.WindowPadding.x * 2.0f + 64.0f,
                                                g_context_menu_last_size.x ),
                                      std::max( ( static_cast<float>( menu_items.size() ) + 1.0f ) *
                                                ( ImGui::GetTextLineHeightWithSpacing() + 4.0f ) +
                                                menu_style.WindowPadding.y * 2.0f + 32.0f,
                                                g_context_menu_last_size.y ) );
            const auto menu_display = ImGui::GetIO().DisplaySize;
            auto menu_pos = ImVec2( g_context_menu_pos.x, g_context_menu_pos.y );
            if( menu_pos.x + estimate.x > menu_display.x ) {
                menu_pos.x = g_context_menu_pos.x - estimate.x;
            }
            if( menu_pos.y + estimate.y > menu_display.y ) {
                menu_pos.y = g_context_menu_pos.y - estimate.y;
            }
            menu_pos.x = std::clamp( menu_pos.x, 0.0f, std::max( 0.0f, menu_display.x - estimate.x ) );
            menu_pos.y = std::clamp( menu_pos.y, 0.0f, std::max( 0.0f, menu_display.y - estimate.y ) );
            ImGui::SetNextWindowPos( menu_pos, ImGuiCond_Always );
            if( ImGui::BeginPopup( row_menu_id ) ) {
                g_context_menu_state.valid = true;
                const auto win_pos = ImGui::GetWindowPos();
                const auto win_size = ImGui::GetWindowSize();
                g_context_menu_last_size = win_size;
                g_context_menu_state.window = {
                    .x0 = win_pos.x, .y0 = win_pos.y,
                    .x1 = win_pos.x + win_size.x, .y1 = win_pos.y + win_size.y,
                };
                if( g_context_menu_cursor < 0 ||
                    g_context_menu_cursor > static_cast<int>( menu_items.size() ) ) {
                    g_context_menu_cursor = context_menu_first_enabled( menu_items );
                }
                auto close_requested = g_context_menu_close_requested;
                for( auto index = std::size_t{ 0 }; index < menu_items.size(); ++index ) {
                    const auto &item = menu_items[index];
                    ImGui::BeginDisabled( !item.enabled );
                    const auto chosen = ImGui::MenuItem( item.label.c_str() );
                    if( !item.enabled && !item.reason.empty() &&
                        ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) ) {
                        ImGui::SetTooltip( "%s", item.reason.c_str() );
                    }
                    ImGui::EndDisabled();
                    const auto item_min = ImGui::GetItemRectMin();
                    const auto item_max = ImGui::GetItemRectMax();
                    g_context_menu_state.items.push_back( {
                        .id = item.id,
                        .action_id = item.action_id,
                        .label = item.label,
                        .enabled = item.enabled,
                        .reason = item.reason,
                        .rect = rect_from_imvec( item_min, item_max ),
                    } );
                    if( g_context_menu_cursor == static_cast<int>( index ) ) {
                        ImGui::GetWindowDrawList()->AddRect(
                            item_min, item_max,
                            ImGui::GetColorU32( ImVec4( 0.35f, 0.68f, 0.95f, 1.0f ) ),
                            0.0f, 0, 1.5f );
                    }
                    if( chosen && !close_requested && item.enabled ) {
                        pending_menu_action = item.id;
                        pending_menu_query = g_context_menu_query;
                        g_context_menu_close_requested = true;
                        close_requested = true;
                    }
                }
                ImGui::Separator();
                const auto cancel_chosen = ImGui::MenuItem( cancel_label );
                const auto cancel_min = ImGui::GetItemRectMin();
                const auto cancel_max = ImGui::GetItemRectMax();
                g_context_menu_state.cancel_visible = true;
                g_context_menu_state.cancel_rect = rect_from_imvec( cancel_min, cancel_max );
                if( g_context_menu_cursor == static_cast<int>( menu_items.size() ) ) {
                    ImGui::GetWindowDrawList()->AddRect(
                        cancel_min, cancel_max,
                        ImGui::GetColorU32( ImVec4( 0.35f, 0.68f, 0.95f, 1.0f ) ),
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
                g_context_menu_last_size = ImVec2( 0.0f, 0.0f );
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

    // F1 single-source key table (last row: "全部键位…").
    const auto help_popup_title = help_title();
    if( g_help_open && g_help_open_requested ) {
        g_help_popup_id = ImGui::GetCurrentWindow()->GetID( help_popup_title.c_str() );
        ImGui::OpenPopup( help_popup_title.c_str() );
        g_help_open_requested = false;
    }
    const auto help_display = ImGui::GetIO().DisplaySize;
    if( help_layer_open() ) {
        const ui2::layout::panel_placement key_table_placement = ui2::layout::centered_panel_placement( {
            .display = help_display,
            .size = ui2::layout::key_table_size( help_display, ImGui::GetStyle().FontScaleMain ),
            .top = ui2::shell::workspace_top(),
        } );
        ImGui::SetNextWindowPos( key_table_placement.pos, ImGuiCond_Always );
        ImGui::SetNextWindowSize( key_table_placement.size, ImGuiCond_Always );
        if( ImGui::BeginPopupModal( help_popup_title.c_str(), nullptr,
                                    ImGuiWindowFlags_NoSavedSettings ) ) {
            ImGui::TextDisabled( "%s", _( "键位表 · Esc 关闭，不离开施工建造面板" ) );
            const std::pair<key_group, const char *> groups[] = {
                { key_group::nav, _( "导航" ) },
                { key_group::list, _( "分类与焦点" ) },
                { key_group::action, _( "施工操作" ) },
                { key_group::panel, _( "面板" ) },
            };
            if( ImGui::BeginChild( "##construction_keytable",
                                   ImVec2( 0.0f, -layout::key_table_footer_height( 1, 1 ) ),
                                   false ) ) {
                for( const auto &[group, title] : groups ) {
                    ImGui::Spacing();
                    ImGui::SeparatorText( title );
                    for( const auto &entry : key_catalog() ) {
                        if( entry.id != key_id::all_bindings && entry.group == group ) {
                            ImGui::Text( "%s —— %s", entry.label.c_str(), entry.action.c_str() );
                        }
                    }
                }
            }
            ImGui::EndChild();
            ImGui::Separator();
            ImGui::TextDisabled( "%s", _( "关闭后选中施工配方、搜索与滚动位置保持不变。" ) );
            const auto footer = key_table_all_bindings();
            const auto footer_button = std::string( footer.action ) + "##construction_all_bindings";
            if( ImGui::Button( footer_button.c_str() ) ) {
                activate_key_table_all_bindings();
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

    // 0-step contextual keybar
    const auto key_context = build_keybar_context();
    g_keybar_shown.clear();
    if( keybar_visible ) {
        g_keybar_shown = keybar_text( key_context );
        ImGui::Separator();
        ImGui::TextWrapped( "%s", g_keybar_shown.c_str() );
    }

    ImGui::End();

    // Execute deferred frame-mutating / panel-closing actions after ImGui::End()
    // so no widget loop or detail section can observe cleared state or dangling refs.
    if( toggle_favorite_target.has_value() ) {
        toggle_favorite_group( *toggle_favorite_target );
        refresh_model();
    }
    if( pending_menu_action.has_value() ) {
        activate_row_action( pending_menu_query, *pending_menu_action );
    } else if( confirm_requested ) {
        confirm_selected_for_placement();
    }
}

} // namespace construction
} // namespace ui2

#endif // TILES
