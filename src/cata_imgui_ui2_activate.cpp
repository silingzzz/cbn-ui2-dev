#include "cata_imgui_ui2_activate.h"

#if defined( TILES )

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

#include "avatar.h"
#include "avatar_functions.h"
#include "bionics.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_interaction.h"
#include "cata_imgui_ui2_layout.h"
#include "cata_imgui_ui2_list.h"
#include "cata_imgui_ui2_shell.h"
#include "cata_imgui_ui2_style.h"
#include "cata_utility.h"
#include "catacharset.h"
#include "color.h"
#include "flag.h"
#include "game.h"
#include "item.h"
#include "item_category.h"
#include "item_contents.h"
#include "item_stack.h"
#include "iteminfo_query.h"
#include "itype.h"
#include "line.h"
#include "map/map.h"
#include "messages.h"
#include "options.h"
#include "output.h"
#include "ret_val.h"
#include "string_formatter.h"
#include "string_utils.h"
#include "translations.h"
#include "units_utility.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"
#include "vehicle/vpart_position.h"
#include "vehicle/vpart_range.h"

namespace ui2
{
namespace activate
{

namespace
{

const std::string iuse_toggle_ups_charging( "TOGGLE_UPS_CHARGING" );

struct pending_activation {
    bool active = false;
    bool cancel_only = false;
    source_kind source = source_kind::inventory;
    item *ptr = nullptr;
    itype_id fake_type;
    std::string key;
    std::string name;
};

bool g_open = false;
std::vector<entry_info> g_entries;
std::vector<int> g_visible;
ui2::list::viewport g_viewport;
category_tab g_tab = category_tab::all;
category_tab g_applied_tab = category_tab::all;
std::array<char, 128> g_filter_buf{};
std::string g_applied_filter;
bool g_filter_focused = false;
bool g_request_filter_focus = false;
bool g_request_tab_select = false;
focus_slot g_focus = focus_slot::list;
bool g_focus_sync = false;
bool g_drawn_focus_ring = false;
bool g_scroll_to_selection = false;
float g_list_scroll_y = 0.0f;

// F1 key table layer state.
bool g_help_open = false;
bool g_help_open_requested = false;
bool g_help_close_requested = false;
ImGuiID g_help_popup_id = 0;

// Right-click context menu layer state.
bool g_context_menu_requested = false;
bool g_context_menu_close_requested = false;
bool g_context_menu_open = false;
bool g_context_menu_sdl_key_seen = false;
ImVec2 g_context_menu_pos( 0.0f, 0.0f );
int g_context_menu_cursor = -1;
row_action_query g_context_menu_query;
context_menu_state g_context_menu_state;
std::vector<row_rect> g_row_rects;

// Telemetry and notices.
std::string g_keybar_shown;
std::vector<row_action_item> g_inline_row_actions;
row_action_query g_inline_row_action_query;
std::string g_status;
bool g_status_error = false;
std::string g_details_viewed_key;
bool g_scroll_detail_top = false;

pending_activation g_pending;

auto effective_usable_item( const item &loc ) -> const item & // *NOPAD*
{
    if( !loc.is_container_empty() && loc.get_contained().is_medication() &&
        loc.get_contained().type->has_use() ) {
        return loc.get_contained();
    }
    return loc;
}

auto is_activatable_item( const item &loc ) -> bool
{
    if( !loc.is_container_empty() && loc.get_contained().is_medication() &&
        loc.get_contained().type->has_use() ) {
        return true;
    }
    return loc.type->has_use();
}

auto activation_action_name( const item &it ) -> std::string
{
    const auto &uses = it.type->use_methods;
    if( uses.size() == 1 ) {
        return uses.begin()->second.get_name();
    }
    if( uses.size() > 1 ) {
        return _( "…" );
    }
    return {};
}

auto activation_denial( const avatar &you, const item &loc ) -> std::string
{
    const item &it = effective_usable_item( loc );
    const auto &uses = it.type->use_methods;

    if( uses.size() == 1 ) {
        const auto ret = uses.begin()->second.can_call( you, it, false, you.bub_pos() );
        if( !ret.success() ) {
            return trim_punctuation_marks( ret.str() );
        }
    }

    if( it.is_medication() && !you.can_use_heal_item( it ) && !it.is_craft() ) {
        return _( "Your biology is not compatible with that item." );
    }

    if( !you.has_enough_charges( it, false ) && !uses.contains( iuse_toggle_ups_charging ) ) {
        return string_format(
                   vgettext( "Needs at least %d charge",
                             "Needs at least %d charges", loc.ammo_required() ),
                   loc.ammo_required() );
    }

    if( !it.has_flag( flag_ALLOWS_REMOTE_USE ) && !it.has_flag( flag_TEMPORARY_ITEM ) ) {
        if( !you.has_item( loc ) && loc.made_of( LIQUID ) ) {
            return _( "Can't pick up spilt liquids" );
        }
    }

    return {};
}

auto source_badge( source_kind source ) -> std::string
{
    switch( source ) {
        case source_kind::wielded:
            return _( "持握" );
        case source_kind::worn:
            return _( "穿戴" );
        case source_kind::inventory:
            return _( "背包" );
        case source_kind::ground:
            return _( "地面" );
        case source_kind::vehicle:
            return _( "载具" );
        case source_kind::fake:
            return _( "内置" );
    }
    return {};
}

auto source_sort_prefix( source_kind source ) -> std::string
{
    switch( source ) {
        case source_kind::wielded:
            return "0";
        case source_kind::worn:
            return "1";
        case source_kind::inventory:
            return "2";
        case source_kind::fake:
            return "3";
        case source_kind::ground:
            return "4";
        case source_kind::vehicle:
            return "5";
    }
    return "9";
}

auto format_detail_text( const item &it ) -> std::string
{
    std::string out;
    for( const iteminfo &ii : it.info() ) {
        std::string line = ii.bDrawName ? ii.sName : "";
        if( ii.sType != "DESCRIPTION" ) {
            const std::string &fmt = ii.sFmt;
            const auto num_pos = fmt.find( "<num>" );
            if( num_pos != std::string::npos ) {
                line += fmt.substr( 0, num_pos );
                if( ii.sValue != "-999" ) {
                    line += ii.sValue;
                }
                line += fmt.substr( num_pos + 5 );
            } else {
                line += fmt;
            }
        }
        line = remove_color_tags( line );
        if( !line.empty() ) {
            if( !out.empty() ) {
                out.push_back( '\n' );
            }
            out += line;
        }
    }
    return out;
}

struct make_entry_options {
    const avatar *you = nullptr;
    source_kind source = source_kind::inventory;
    std::string source_detail;
    item *ptr = nullptr;
    const item *inspect = nullptr;
    itype_id fake_type;
    int count = 1;
    int ordinal = 0;
};

auto make_entry( const make_entry_options &opts ) -> entry_info
{
    const item &loc = *opts.inspect;
    const item &eff = effective_usable_item( loc );
    const auto denial = activation_denial( *opts.you, loc );
    const auto is_consumable = eff.is_comestible() || eff.is_medication() || eff.is_food() ||
                               loc.is_comestible() || loc.is_medication();
    const auto is_gear_weapon = opts.source == source_kind::wielded ||
                                opts.source == source_kind::worn ||
                                loc.is_armor() || loc.is_gun() || loc.is_gunmod();
    const auto is_tool = loc.is_tool() || loc.is_toolmod() || loc.is_bionic() ||
                         loc.is_book() || opts.source == source_kind::fake ||
                         ( !is_consumable && !is_gear_weapon );

    const auto disp_name = remove_color_tags(
                               opts.count > 1 ? loc.display_name( opts.count ) : loc.display_name() );
    const auto cat_name = remove_color_tags( loc.get_category().name() );
    const auto key = string_format( "%d:%s:%d", static_cast<int>( opts.source ),
                                    loc.typeId().str(), opts.ordinal );

    return {
        .key = key,
        .source = opts.source,
        .source_label = opts.source_detail.empty() ? source_badge( opts.source ) : opts.source_detail,
        .ptr = opts.ptr,
        .fake_type = opts.fake_type,
        .invlet = loc.invlet,
        .name = disp_name,
        .action_name = remove_color_tags( activation_action_name( eff ) ),
        .category_name = cat_name,
        .count = std::max( 1, opts.count ),
        .charges = loc.charges,
        .counted_by_charges = loc.count_by_charges(),
        .weight = loc.weight(),
        .volume = loc.volume(),
        .color = loc.color_in_inventory(),
        .denial = remove_color_tags( denial ),
        .usable = denial.empty(),
        .in_tools = is_tool,
        .in_consumables = is_consumable,
        .in_gear_weapons = is_gear_weapon,
        .detail_text = format_detail_text( loc ),
    };
}

auto matches_tab( const entry_info &entry, category_tab tab ) -> bool
{
    switch( tab ) {
        case category_tab::all:
            return true;
        case category_tab::tools:
            return entry.in_tools;
        case category_tab::consumables:
            return entry.in_consumables;
        case category_tab::gear_weapons:
            return entry.in_gear_weapons;
    }
    return true;
}

auto contains_icase( const std::string &haystack, const std::string &needle ) -> bool
{
    if( needle.empty() ) {
        return true;
    }
    return lcmatch( haystack, needle );
}

auto matches_filter( const entry_info &entry, const std::string &query ) -> bool
{
    if( query.empty() ) {
        return true;
    }
    return contains_icase( entry.name, query ) ||
           contains_icase( entry.action_name, query ) ||
           contains_icase( entry.source_label, query ) ||
           contains_icase( entry.category_name, query ) ||
           contains_icase( entry.denial, query );
}

auto sort_key_of( const entry_info &entry ) -> ui2::list::sort_key
{
    return {
        .category = source_sort_prefix( entry.source ) + ":" + entry.category_name,
        .name = entry.name,
        .weight = entry.weight,
        .volume = entry.volume,
        .count = entry.count,
    };
}

auto filter_string() -> std::string
{
    return std::string( g_filter_buf.data() );
}

auto context_menu_active() -> bool
{
    return g_context_menu_open || g_context_menu_requested || g_context_menu_close_requested;
}

auto help_layer_open() -> bool
{
    return g_help_open || g_help_open_requested;
}

auto clear_context_menu() -> void
{
    g_context_menu_requested = false;
    g_context_menu_close_requested = false;
    g_context_menu_open = false;
    g_context_menu_sdl_key_seen = false;
    g_context_menu_pos = ImVec2( 0.0f, 0.0f );
    g_context_menu_cursor = -1;
    g_context_menu_query = {};
    g_context_menu_state = {};
    g_row_rects.clear();
}

auto clear_layer_state() -> void
{
    g_help_open = false;
    g_help_open_requested = false;
    g_help_close_requested = false;
    g_help_popup_id = 0;
    g_filter_focused = false;
    g_request_filter_focus = false;
    g_request_tab_select = false;
    g_focus = focus_slot::list;
    g_focus_sync = false;
    g_drawn_focus_ring = false;
    g_scroll_to_selection = false;
    g_scroll_detail_top = false;
    g_keybar_shown.clear();
    g_inline_row_actions.clear();
    g_inline_row_action_query = {};
    clear_context_menu();
}

auto selected_entry_ptr() -> const entry_info * // *NOPAD*
{
    const auto source_index = ui2::list::true_index( g_visible, g_viewport.selected );
    if( source_index < 0 || static_cast<std::size_t>( source_index ) >= g_entries.size() ) {
        return nullptr;
    }
    return &g_entries[static_cast<std::size_t>( source_index )];
}

auto rebuild_visible( bool force_reset ) -> void
{
    const auto query = filter_string();
    const auto tab_changed = g_tab != g_applied_tab;
    const auto query_changed = query != g_applied_filter;
    const auto reset_requested = force_reset || tab_changed || query_changed;

    std::string old_key;
    if( const auto *cur = selected_entry_ptr(); cur != nullptr ) {
        old_key = cur->key;
    }

    auto next_visible = ui2::list::view_indices( g_entries.size(), {
        .keep = [&query]( std::size_t idx ) {
            return matches_tab( g_entries[idx], g_tab ) && matches_filter( g_entries[idx], query );
        },
        .key_of = []( std::size_t idx ) {
            return sort_key_of( g_entries[idx] );
        },
        .order = ui2::list::sort_order::name,
    } );

    g_visible = std::move( next_visible );
    g_applied_tab = g_tab;
    g_applied_filter = query;

    if( g_visible.empty() ) {
        ui2::list::reset_view( g_viewport );
        return;
    }

    if( reset_requested || old_key.empty() ) {
        ui2::list::reset_view( g_viewport );
        ui2::list::clamp_view( g_viewport, g_visible.size() );
        return;
    }

    for( std::size_t display = 0; display < g_visible.size(); ++display ) {
        const auto idx = static_cast<std::size_t>( g_visible[display] );
        if( idx < g_entries.size() && g_entries[idx].key == old_key ) {
            g_viewport.selected = static_cast<int>( display );
            ui2::list::clamp_view( g_viewport, g_visible.size() );
            return;
        }
    }

    ui2::list::reset_view( g_viewport );
    ui2::list::clamp_view( g_viewport, g_visible.size() );
}

auto context_from_state() -> keybar_context
{
    namespace ranges = std::ranges;
    const auto *sel = selected_entry_ptr();
    const auto has_invlets = ranges::any_of( g_visible, []( int idx ) {
        return idx >= 0 && static_cast<std::size_t>( idx ) < g_entries.size() &&
               g_entries[static_cast<std::size_t>( idx )].invlet != '\0';
    } );
    return {
        .has_rows = !g_visible.empty(),
        .has_invlets = has_invlets,
        .selected_usable = sel != nullptr && sel->usable,
        .filter_focused = g_filter_focused || g_focus == focus_slot::filter,
        .help_open = help_layer_open(),
        .menu_open = context_menu_active(),
        .focus = g_focus,
    };
}

auto ensure_focus_valid() -> void
{
    const auto context = context_from_state();
    if( !focus_enabled( g_focus, context ) ) {
        g_focus = focus_slot::list;
        g_focus_sync = true;
    }
}

auto query_for_entry( const entry_info *entry ) -> row_action_query
{
    if( entry == nullptr ) {
        return {};
    }
    return {
        .has_selection = true,
        .usable = entry->usable,
        .denial = entry->denial,
        .key = entry->key,
    };
}

auto queue_activate_entry( entry_info entry ) -> bool
{
    if( !entry.usable ) {
        g_status = entry.denial.empty() ? std::string( _( "该物品当前不可使用" ) ) : entry.denial;
        g_status_error = true;
        return false;
    }
    g_pending = {
        .active = true,
        .cancel_only = false,
        .source = entry.source,
        .ptr = entry.ptr,
        .fake_type = entry.fake_type,
        .key = entry.key,
        .name = entry.name,
    };
    g_status = string_format( _( "准备使用：%s" ), entry.name );
    g_status_error = false;
    ui2::shell::return_to_game();
    return true;
}

auto queue_cancel_panel() -> void
{
    if( ui2::shell::is_shell_bar_visible() ) {
        ui2::shell::close_all();
        return;
    }
    g_pending = {
        .active = true,
        .cancel_only = true,
    };
    ui2::shell::return_to_game();
}

auto trigger_details_for( const std::string &key ) -> bool
{
    if( key.empty() ) {
        return false;
    }
    g_details_viewed_key = key;
    g_scroll_detail_top = true;
    g_focus = focus_slot::detail;
    g_focus_sync = true;
    g_status = _( "已在右侧定位物品详情" );
    g_status_error = false;
    return true;
}

auto find_entry_by_key( const std::string &key ) -> const entry_info * // *NOPAD*
{
    namespace ranges = std::ranges;
    const auto it = ranges::find_if( g_entries, [&key]( const entry_info & entry ) {
        return entry.key == key;
    } );
    return it != g_entries.end() ? &*it : nullptr;
}

auto select_display_row( int display ) -> void
{
    if( !ui2::list::valid( g_visible, display ) ) {
        return;
    }
    g_viewport.focus( display );
    ui2::list::clamp_view( g_viewport, g_visible.size() );
    g_scroll_to_selection = true;
}

auto switch_tab_delta( int delta ) -> bool
{
    constexpr auto count = static_cast<int>( category_tab::gear_weapons ) + 1;
    auto index = ( static_cast<int>( g_tab ) + delta ) % count;
    if( index < 0 ) {
        index += count;
    }
    const auto next = static_cast<category_tab>( index );
    if( next == g_tab ) {
        return false;
    }
    g_tab = next;
    g_request_tab_select = true;
    g_scroll_to_selection = true;
    rebuild_visible( true );
    ensure_focus_valid();
    return true;
}

auto context_menu_entry_enabled( const std::vector<row_action_item> &items, int index ) -> bool
{
    if( index < 0 || index > static_cast<int>( items.size() ) ) {
        return false;
    }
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

auto context_menu_move_cursor( const std::vector<row_action_item> &items, int delta ) -> void
{
    const auto total = static_cast<int>( items.size() ) + 1;
    if( total <= 0 || delta == 0 ) {
        return;
    }
    auto start = g_context_menu_cursor;
    if( start < 0 || start >= total ) {
        start = delta > 0 ? -1 : total;
    }
    for( int step = 1; step <= total; ++step ) {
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

auto dispatch_row_action_in_frame( const row_action_query &query, row_action_id id,
                                   std::optional<entry_info> &deferred_activate ) -> bool
{
    if( !query.has_selection || query.key.empty() ) {
        return false;
    }
    const auto *entry = find_entry_by_key( query.key );
    if( entry == nullptr ) {
        return false;
    }
    switch( id ) {
        case row_action_id::activate:
            if( !deferred_activate.has_value() ) {
                deferred_activate = *entry;
            }
            return entry->usable;
        case row_action_id::details:
            return trigger_details_for( entry->key );
    }
    return false;
}

auto context_menu_activate_cursor( const row_action_query &query,
                                   const std::vector<row_action_item> &items,
                                   std::optional<entry_info> *deferred_activate = nullptr ) -> void
{
    const auto cancel_index = static_cast<int>( items.size() );
    if( g_context_menu_cursor >= 0 && g_context_menu_cursor < cancel_index ) {
        const auto &item = items[static_cast<std::size_t>( g_context_menu_cursor )];
        if( item.enabled ) {
            if( deferred_activate != nullptr ) {
                dispatch_row_action_in_frame( query, item.id, *deferred_activate );
            } else {
                activate_row_action( query, item.id );
            }
            g_context_menu_close_requested = true;
        }
        return;
    }
    if( g_context_menu_cursor == cancel_index ) {
        g_context_menu_close_requested = true;
    }
}

auto draw_focus_rect( const ImVec2 &min_pt, const ImVec2 &max_pt ) -> void
{
    ImGui::GetWindowDrawList()->AddRect(
        ImVec2( min_pt.x - 2.0f, min_pt.y - 2.0f ),
        ImVec2( max_pt.x + 2.0f, max_pt.y + 2.0f ),
        ImGui::GetColorU32( ImVec4( 1.0f, 0.78f, 0.25f, 1.0f ) ), 2.0f, 0, 2.0f );
    g_drawn_focus_ring = true;
}

auto draw_focus_ring( bool focused ) -> void
{
    if( !focused ) {
        return;
    }
    draw_focus_rect( ImGui::GetItemRectMin(), ImGui::GetItemRectMax() );
}

auto rect_from_imvec( const ImVec2 &min_pt, const ImVec2 &max_pt ) -> context_menu_rect
{
    return { .x0 = min_pt.x, .y0 = min_pt.y, .x1 = max_pt.x, .y1 = max_pt.y };
}

auto tab_label( category_tab tab ) -> const char * // *NOPAD*
{
    switch( tab ) {
        case category_tab::all:
            return _( "全部" );
        case category_tab::tools:
            return _( "工具与电子" );
        case category_tab::consumables:
            return _( "消耗品" );
        case category_tab::gear_weapons:
            return _( "穿戴与武器" );
    }
    return _( "全部" );
}

auto bar_action_for( const key_entry &entry, const keybar_context &context ) -> std::string
{
    if( entry.id == key_id::dismiss ) {
        if( context.menu_open ) {
            return _( "关闭菜单" );
        }
        if( context.help_open ) {
            return _( "关闭键位表" );
        }
        if( context.filter_focused ) {
            return _( "退出过滤" );
        }
        return entry.bar_action;
    }
    if( entry.id == key_id::activate_focus ) {
        if( context.menu_open ) {
            return _( "确认菜单项" );
        }
        switch( context.focus ) {
            case focus_slot::tabs:
                return _( "切页签" );
            case focus_slot::close_button:
                return _( "关闭面板" );
            case focus_slot::detail:
                return _( "查看详情" );
            case focus_slot::list:
            case focus_slot::use_button:
            case focus_slot::filter:
            default:
                return entry.bar_action;
        }
    }
    return entry.bar_action;
}

auto execute_real_activation( avatar &you, item &target ) -> void
{
    if( !target.has_flag( flag_ALLOWS_REMOTE_USE ) ) {
        const auto obtain_cost = target.obtain_cost( you );
        if( !target.has_flag( flag_TEMPORARY_ITEM ) ) {
            target.obtain( you );
        }
        you.mod_moves( obtain_cost );
    }
    avatar_funcs::use_item( you, target );
    you.invalidate_crafting_inventory();
}

auto draw_key_table( const ImVec2 &display ) -> void
{
    const auto help_title = std::string( _( "键位表" ) ) + "##activate";
    if( g_help_open && g_help_open_requested ) {
        g_help_popup_id = ImGui::GetCurrentWindow()->GetID( help_title.c_str() );
        ImGui::OpenPopup( help_title.c_str() );
        g_help_open_requested = false;
    }
    const ui2::layout::panel_placement key_table_placement = ui2::layout::centered_panel_placement( {
        .display = display,
        .size = ui2::layout::key_table_size( display, ImGui::GetStyle().FontScaleMain ),
        .top = ui2::shell::workspace_top(),
    } );
    ImGui::SetNextWindowPos( key_table_placement.pos, ImGuiCond_Always );
    ImGui::SetNextWindowSize( key_table_placement.size, ImGuiCond_Always );
    if( ImGui::BeginPopupModal( help_title.c_str(), nullptr,
                                ImGuiWindowFlags_NoSavedSettings ) ) {
        ImGui::TextDisabled( "%s", _( "键位表 · Esc 关闭，不离开激活物品面板" ) );
        const std::array<std::pair<key_group, const char *>, 3> groups = { {
            { key_group::nav, _( "导航" ) },
            { key_group::action, _( "选择与激活" ) },
            { key_group::panel, _( "过滤与面板" ) },
        } };
        const auto footer_height = layout::key_table_footer_height( 1, 1 );
        if( ImGui::BeginChild( "##activate_keytable", ImVec2( 0.0f, -footer_height ), false ) ) {
            for( const auto &[group, title] : groups ) {
                ImGui::Spacing();
                ImGui::SeparatorText( title );
                for( const auto &entry : key_table_entries() ) {
                    if( entry.id != key_id::all_bindings && entry.group == group ) {
                        ImGui::Text( "%s —— %s", entry.label.c_str(), entry.action.c_str() );
                    }
                }
            }
        }
        ImGui::EndChild();
        ImGui::Separator();
        const auto footer = key_table_all_bindings();
        const auto footer_button = footer.action + "##activate_all_bindings";
        if( ImGui::Button( footer_button.c_str() ) ) {
            activate_key_table_all_bindings();
        }
        ui2::interaction::hover_cursor( ui2::interaction::cursor::hand );
        ImGui::SameLine();
        ImGui::TextDisabled( "%s", footer.hint.c_str() );
        ImGui::Separator();
        ImGui::TextDisabled( "%s", _( "关闭后选中行、分类与过滤状态保持不变。" ) );
        if( g_help_close_requested ) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    const auto popup_open = ImGui::IsPopupOpen( help_title.c_str() );
    if( g_help_close_requested ) {
        g_help_close_requested = false;
        g_help_open = false;
    } else if( !popup_open && !g_help_open_requested ) {
        g_help_open = false;
    }
}

auto draw_context_menu( bool sdl_menu_key_this_frame,
                        std::optional<entry_info> &deferred_activate ) -> void
{
    g_context_menu_state = {};
    g_context_menu_state.pointer = {
        .x0 = g_context_menu_pos.x, .y0 = g_context_menu_pos.y,
        .x1 = g_context_menu_pos.x, .y1 = g_context_menu_pos.y,
    };
    const auto *row_menu_id = "##activate_row_context";
    const auto opened_now = g_context_menu_requested;
    const auto menu_items = context_menu_row_actions( g_context_menu_query );
    if( opened_now ) {
        g_context_menu_requested = false;
        ImGui::OpenPopup( row_menu_id );
        g_context_menu_cursor = context_menu_first_enabled( menu_items );
    }
    if( opened_now || g_context_menu_open || g_context_menu_close_requested ) {
        if( !sdl_menu_key_this_frame && g_context_menu_open ) {
            if( ImGui::IsKeyPressed( ImGuiKey_Escape, false ) ) {
                g_context_menu_close_requested = true;
            } else if( ImGui::IsKeyPressed( ImGuiKey_UpArrow, false ) ) {
                context_menu_move_cursor( menu_items, -1 );
            } else if( ImGui::IsKeyPressed( ImGuiKey_DownArrow, false ) ) {
                context_menu_move_cursor( menu_items, 1 );
            } else if( ImGui::IsKeyPressed( ImGuiKey_Enter, false ) ||
                       ImGui::IsKeyPressed( ImGuiKey_KeypadEnter, false ) ) {
                context_menu_activate_cursor( g_context_menu_query, menu_items,
                                              &deferred_activate );
            }
        }
        const auto *cancel_label = _( "取消" );
        const ImGuiStyle &menu_style = ImGui::GetStyle();
        auto text_width = ImGui::CalcTextSize( cancel_label ).x;
        for( const auto &item : menu_items ) {
            text_width = std::max( text_width, ImGui::CalcTextSize( item.label.c_str() ).x );
        }
        const ImVec2 estimate(
            text_width + menu_style.FramePadding.x * 2.0f +
            menu_style.WindowPadding.x * 2.0f + 64.0f,
            ( static_cast<float>( menu_items.size() ) + 1.0f ) *
            ( ImGui::GetTextLineHeightWithSpacing() + 4.0f ) +
            menu_style.WindowPadding.y * 2.0f + 32.0f );
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        ImVec2 menu_pos( g_context_menu_pos.x, g_context_menu_pos.y );
        if( menu_pos.x + estimate.x > display.x ) {
            menu_pos.x = g_context_menu_pos.x - estimate.x;
        }
        if( menu_pos.y + estimate.y > display.y ) {
            menu_pos.y = g_context_menu_pos.y - estimate.y;
        }
        menu_pos.x = std::clamp( menu_pos.x, 0.0f, std::max( 0.0f, display.x - estimate.x ) );
        menu_pos.y = std::clamp( menu_pos.y, 0.0f, std::max( 0.0f, display.y - estimate.y ) );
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
            auto close_requested = g_context_menu_close_requested;
            for( std::size_t index = 0; index < menu_items.size(); ++index ) {
                const auto &item = menu_items[index];
                ImGui::BeginDisabled( !item.enabled );
                const auto chosen = ImGui::MenuItem( item.label.c_str() );
                if( item.enabled ) {
                    ui2::interaction::hover_cursor( ui2::interaction::cursor::hand );
                }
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
                    .rect = rect_from_imvec( item_min, item_max ),
                } );
                if( g_context_menu_cursor == static_cast<int>( index ) ) {
                    ImGui::GetWindowDrawList()->AddRect(
                        item_min, item_max, ImGui::GetColorU32( style::accent ), 0.0f, 0, 1.5f );
                }
                if( chosen && !close_requested && item.enabled ) {
                    dispatch_row_action_in_frame( g_context_menu_query, item.id,
                                                  deferred_activate );
                    g_context_menu_close_requested = true;
                    close_requested = true;
                }
            }
            ImGui::Separator();
            const auto cancel_chosen = ImGui::MenuItem( cancel_label );
            ui2::interaction::hover_cursor( ui2::interaction::cursor::hand );
            const ImVec2 cancel_min = ImGui::GetItemRectMin();
            const ImVec2 cancel_max = ImGui::GetItemRectMax();
            g_context_menu_state.cancel_visible = true;
            g_context_menu_state.cancel_rect = rect_from_imvec( cancel_min, cancel_max );
            if( g_context_menu_cursor == static_cast<int>( menu_items.size() ) ) {
                ImGui::GetWindowDrawList()->AddRect(
                    cancel_min, cancel_max, ImGui::GetColorU32( style::accent ), 0.0f, 0, 1.5f );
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

} // namespace

auto available() -> bool
{
    return ui2::is_enabled() && cata_imgui::initialized();
}

auto collect_entries( avatar &you ) -> std::vector<entry_info>
{
    you.inv_restack();
    std::vector<entry_info> out;
    auto ordinal = 0;

    // 1. Wielded & worn items (matching inventory_selector::add_character_items).
    you.visit_items( [&out, &you, &ordinal]( item * it ) {
        if( it == nullptr ) {
            return VisitResponse::NEXT;
        }
        if( you.is_wielding( *it ) ) {
            if( is_activatable_item( *it ) ) {
                out.push_back( make_entry( {
                    .you = &you,
                    .source = source_kind::wielded,
                    .ptr = it,
                    .inspect = it,
                    .count = 1,
                    .ordinal = ordinal++,
                } ) );
            }
        } else if( you.is_worn( *it ) ) {
            if( is_activatable_item( *it ) ) {
                out.push_back( make_entry( {
                    .you = &you,
                    .source = source_kind::worn,
                    .ptr = it,
                    .inspect = it,
                    .count = 1,
                    .ordinal = ordinal++,
                } ) );
            }
        }
        return VisitResponse::NEXT;
    } );

    // 2. Inventory stacks (matching inventory_selector::add_character_items).
    for( const auto &slice : you.inv_const_slice() ) {
        if( slice == nullptr || slice->empty() ) {
            continue;
        }
        item *front = slice->front();
        if( front == nullptr || !is_activatable_item( *front ) ) {
            continue;
        }
        const auto stack_count = front->count_by_charges() ? 1 :
                                 static_cast<int>( slice->size() );
        out.push_back( make_entry( {
            .you = &you,
            .source = source_kind::inventory,
            .ptr = front,
            .inspect = front,
            .count = stack_count,
            .ordinal = ordinal++,
        } ) );
    }

    // 3. Nearby map & vehicle cargo items within radius 1 (matching add_nearby_items(1)).
    map &here = get_map();
    for( const tripoint_bub_ms &pos : closest_points_first( you.bub_pos(), 1 ) ) {
        if( you.bub_pos() != pos &&
            !here.clear_path( you.bub_pos(), pos, rl_dist( you.bub_pos(), pos ), 1, 100 ) ) {
            continue;
        }
        if( here.accessible_items( pos ) ) {
            const auto tile_name = remove_color_tags( here.name( pos ) );
            const auto label = tile_name.empty() ? source_badge( source_kind::ground ) :
                               string_format( _( "地面 · %s" ), tile_name );
            std::vector<std::vector<item *>> stacks;
            for( item *const it : here.i_at( pos ) ) {
                if( it == nullptr || !is_activatable_item( *it ) ) {
                    continue;
                }
                auto merged = false;
                for( auto &group : stacks ) {
                    if( group.front()->stacks_with( *it ) ) {
                        group.push_back( it );
                        merged = true;
                        break;
                    }
                }
                if( !merged ) {
                    stacks.push_back( { it } );
                }
            }
            for( const auto &group : stacks ) {
                item *front = group.front();
                const auto stack_count = front->count_by_charges() ? 1 :
                                         static_cast<int>( group.size() );
                out.push_back( make_entry( {
                    .you = &you,
                    .source = source_kind::ground,
                    .source_detail = label,
                    .ptr = front,
                    .inspect = front,
                    .count = stack_count,
                    .ordinal = ordinal++,
                } ) );
            }
        }
        const std::optional<vpart_reference> vp = here.veh_at( pos ).part_with_feature( "CARGO", true );
        if( vp ) {
            vehicle &veh = vp->vehicle();
            const auto part = vp->part_index();
            const auto part_name = remove_color_tags( veh.part( part ).name() );
            const auto label = part_name.empty() ? source_badge( source_kind::vehicle ) :
                               string_format( _( "载具 · %s" ), part_name );
            std::vector<std::vector<item *>> stacks;
            for( item *const it : veh.get_items( part ) ) {
                if( it == nullptr || !is_activatable_item( *it ) ) {
                    continue;
                }
                auto merged = false;
                for( auto &group : stacks ) {
                    if( group.front()->stacks_with( *it ) ) {
                        group.push_back( it );
                        merged = true;
                        break;
                    }
                }
                if( !merged ) {
                    stacks.push_back( { it } );
                }
            }
            for( const auto &group : stacks ) {
                item *front = group.front();
                const auto stack_count = front->count_by_charges() ? 1 :
                                         static_cast<int>( group.size() );
                out.push_back( make_entry( {
                    .you = &you,
                    .source = source_kind::vehicle,
                    .source_detail = label,
                    .ptr = front,
                    .inspect = front,
                    .count = stack_count,
                    .ordinal = ordinal++,
                } ) );
            }
        }
    }

    // 4. Bionic and enchantment fake items (matching add_fake_items(you)).
    // Use local temporary instances for inspection so opening/refreshing never
    // leaks duplicate fake items into game::fake_items.
    const auto inspect_fake = [&]( const itype_id & fake ) {
        if( fake.is_null() || fake.str().empty() ) {
            return;
        }
        detached_ptr<item> tmp = item::spawn( fake );
        if( !tmp || !is_activatable_item( *tmp ) ) {
            return;
        }
        out.push_back( make_entry( {
            .you = &you,
            .source = source_kind::fake,
            .ptr = nullptr,
            .inspect = &*tmp,
            .fake_type = fake,
            .count = 1,
            .ordinal = ordinal++,
        } ) );
    };

    for( const bionic &bio : you.get_bionic_collection() ) {
        const itype_id &fake = bio.info().fake_item;
        if( bio.info().has_flag( flag_BIONIC_TOOLS ) && !fake.is_null() && !fake.str().empty() ) {
            inspect_fake( fake );
        }
    }
    for( const itype_id &fake : you.get_enchantment_fake_items() ) {
        inspect_fake( fake );
    }

    return out;
}

auto try_open_for_avatar( avatar &you ) -> bool
{
    if( !available() ) {
        return false;
    }
    ui2::shell::open_standalone( ui2::shell::panel::activate );
    return open( you );
}

auto open( avatar &you ) -> bool
{
    clear_layer_state();
    g_pending = {};
    g_tab = category_tab::all;
    g_applied_tab = category_tab::all;
    g_filter_buf.fill( '\0' );
    g_applied_filter.clear();
    g_status.clear();
    g_status_error = false;
    g_details_viewed_key.clear();
    g_entries = collect_entries( you );
    g_open = true;
    g_viewport = {};
    g_viewport.maxitems = 12;
    rebuild_visible( true );
    ensure_focus_valid();
    cata_imgui::sync_text_input_to_owner();
    return true;
}

auto refresh( avatar &you ) -> void
{
    g_entries = collect_entries( you );
    rebuild_visible( false );
    ensure_focus_valid();
}

auto is_open() -> bool
{
    return g_open;
}

auto set_open( bool open_flag ) -> void
{
    if( !open_flag ) {
        close();
        return;
    }
    if( !g_open ) {
        if( g != nullptr ) {
            open( get_avatar() );
        } else {
            g_open = true;
            cata_imgui::sync_text_input_to_owner();
        }
    }
}

auto close() -> void
{
    const auto was_open = g_open;
    g_open = false;
    g_entries.clear();
    g_visible.clear();
    g_viewport = {};
    clear_layer_state();
    if( was_open ) {
        cata_imgui::clear_widget_focus();
        cata_imgui::sync_text_input_to_owner();
    }
}

auto on_overlay_hidden() -> void
{
    if( g_open ) {
        close();
    }
}

auto reset_session() -> void
{
    g_open = false;
    g_entries.clear();
    g_visible.clear();
    g_viewport = {};
    g_tab = category_tab::all;
    g_applied_tab = category_tab::all;
    g_filter_buf.fill( '\0' );
    g_applied_filter.clear();
    g_list_scroll_y = 0.0f;
    g_status.clear();
    g_status_error = false;
    g_details_viewed_key.clear();
    g_pending = {};
    clear_layer_state();
}

auto has_deferred_action() -> bool
{
    return ui2::all_bindings::is_pending() || g_pending.active;
}

auto take_deferred_action() -> bool
{
    if( ui2::all_bindings::is_pending() ) {
        ui2::all_bindings::take();
        return true;
    }
    if( !g_pending.active ) {
        return false;
    }
    const pending_activation req = g_pending;
    g_pending = {};

    if( req.cancel_only ) {
        add_msg( _( "Never mind." ) );
        return true;
    }
    if( g == nullptr ) {
        return true;
    }

    avatar &you = get_avatar();
    if( req.source == source_kind::fake ) {
        if( req.fake_type.is_null() ) {
            add_msg( m_info, _( "该物品已不可用，取消激活。" ) );
            return true;
        }
        // Verify the bionic / enchantment still grants this fake tool.
        const auto fresh = collect_entries( you );
        const auto found = std::ranges::find_if( fresh, [&req]( const entry_info & e ) {
            return e.source == source_kind::fake && e.fake_type == req.fake_type && e.usable;
        } );
        if( found == fresh.end() ) {
            add_msg( m_info, _( "该物品当前已不可用，取消激活。" ) );
            return true;
        }
        item *fake_item = g->add_fake_item( item::spawn( req.fake_type ) );
        if( fake_item != nullptr ) {
            cata_imgui::legacy_popup_scope imgui_gate;
            execute_real_activation( you, *fake_item );
        }
        return true;
    }

    // Re-verify raw pointer against live collect_entries() before dereferencing.
    const auto fresh = collect_entries( you );
    const auto found = std::ranges::find_if( fresh, [&req]( const entry_info & e ) {
        return e.ptr != nullptr && e.ptr == req.ptr;
    } );
    if( found == fresh.end() ) {
        add_msg( m_info, _( "该物品已移走或失效，取消激活。" ) );
        return true;
    }
    if( !found->usable ) {
        add_msg( m_info, "%s", found->denial.c_str() );
        return true;
    }
    {
        cata_imgui::legacy_popup_scope imgui_gate;
        execute_real_activation( you, *found->ptr );
    }
    return true;
}

auto set_tab( category_tab tab ) -> void
{
    if( g_tab == tab ) {
        return;
    }
    g_tab = tab;
    g_request_tab_select = true;
    rebuild_visible( true );
    ensure_focus_valid();
}

auto current_tab() -> category_tab
{
    return g_tab;
}

auto set_filter( const std::string &text ) -> void
{
    g_filter_buf.fill( '\0' );
    const auto copy_len = std::min( text.size(), g_filter_buf.size() - 1 );
    std::copy_n( text.begin(), copy_len, g_filter_buf.begin() );
    rebuild_visible( true );
    ensure_focus_valid();
}

auto filter_text() -> std::string
{
    return filter_string();
}

auto filter_focused() -> bool
{
    return g_filter_focused || g_focus == focus_slot::filter;
}

auto entries() -> const std::vector<entry_info> & // *NOPAD*
{
    return g_entries;
}

auto visible_indices() -> const std::vector<int> & // *NOPAD*
{
    return g_visible;
}

auto visible_entries() -> std::vector<entry_info>
{
    using namespace std::views;
    namespace ranges = std::ranges;
    return g_visible
           | filter( []( int idx ) { return idx >= 0 && static_cast<std::size_t>( idx ) < g_entries.size(); } )
           | transform( []( int idx ) { return g_entries[static_cast<std::size_t>( idx )]; } )
           | ranges::to<std::vector>();
}

auto selected_display_index() -> int
{
    return g_visible.empty() ? -1 : g_viewport.selected;
}

auto selected_entry() -> std::optional<entry_info>
{
    const auto *entry = selected_entry_ptr();
    return entry != nullptr ? std::optional<entry_info>( *entry ) : std::nullopt;
}

auto list_scroll_y() -> float
{
    return g_list_scroll_y;
}

auto row_action_query_now() -> row_action_query
{
    return query_for_entry( selected_entry_ptr() );
}

auto row_action_items( const row_action_query &query ) -> std::vector<row_action_item>
{
    std::vector<row_action_item> items;
    const auto activate_enabled = query.has_selection && query.usable;
    const auto activate_reason = !query.has_selection
                                 ? std::string( _( "未选择物品" ) )
                                 : ( query.usable
                                     ? std::string()
                                     : ( query.denial.empty()
                                         ? std::string( _( "该物品当前不可使用" ) )
                                         : query.denial ) );
    items.push_back( {
        .id = row_action_id::activate,
        .action_id = "activate",
        .label = _( "使用/激活" ),
        .enabled = activate_enabled,
        .reason = activate_reason,
    } );
    items.push_back( {
        .id = row_action_id::details,
        .action_id = "details",
        .label = _( "查看详情" ),
        .enabled = query.has_selection,
        .reason = query.has_selection ? std::string() : std::string( _( "未选择物品" ) ),
    } );
    return items;
}

auto context_menu_row_actions( const row_action_query &query ) -> std::vector<row_action_item>
{
    return row_action_items( query );
}

auto activate_row_action( const row_action_query &query, row_action_id id ) -> bool
{
    if( !query.has_selection || query.key.empty() ) {
        return false;
    }
    const auto *entry = find_entry_by_key( query.key );
    if( entry == nullptr ) {
        return false;
    }
    const entry_info entry_copy = *entry;
    switch( id ) {
        case row_action_id::activate:
            return queue_activate_entry( entry_copy );
        case row_action_id::details:
            return trigger_details_for( entry_copy.key );
    }
    return false;
}

auto apply_invlet( char invlet ) -> bool
{
    if( !g_open || invlet == '\0' || context_menu_active() || help_layer_open() ||
        filter_focused() ) {
        return false;
    }
    for( std::size_t display = 0; display < g_visible.size(); ++display ) {
        const auto idx = static_cast<std::size_t>( g_visible[display] );
        if( idx < g_entries.size() && g_entries[idx].invlet == invlet ) {
            select_display_row( static_cast<int>( display ) );
            const entry_info entry_copy = g_entries[idx];
            queue_activate_entry( entry_copy );
            return true;
        }
    }
    return false;
}

auto key_catalog() -> std::vector<key_entry>
{
    return {
        {
            .id = key_id::nav_up,
            .group = key_group::nav,
            .label = "↑",
            .action = _( "上移选中物品" ),
            .bar_action = _( "上移" ),
            .sdl_key = SDLK_UP,
        },
        {
            .id = key_id::nav_down,
            .group = key_group::nav,
            .label = "↓",
            .action = _( "下移选中物品" ),
            .bar_action = _( "下移" ),
            .sdl_key = SDLK_DOWN,
        },
        {
            .id = key_id::page_prev,
            .group = key_group::nav,
            .label = "PgUp",
            .action = _( "向上翻页" ),
            .bar_action = _( "上页" ),
            .sdl_key = SDLK_PAGEUP,
        },
        {
            .id = key_id::page_next,
            .group = key_group::nav,
            .label = "PgDn",
            .action = _( "向下翻页" ),
            .bar_action = _( "下页" ),
            .sdl_key = SDLK_PAGEDOWN,
        },
        {
            .id = key_id::first_row,
            .group = key_group::nav,
            .label = "Home",
            .action = _( "跳到首项" ),
            .bar_action = _( "首项" ),
            .sdl_key = SDLK_HOME,
        },
        {
            .id = key_id::last_row,
            .group = key_group::nav,
            .label = "End",
            .action = _( "跳到末项" ),
            .bar_action = _( "末项" ),
            .sdl_key = SDLK_END,
        },
        {
            .id = key_id::tab_prev,
            .group = key_group::nav,
            .label = "←",
            .action = _( "上一分类页签" ),
            .bar_action = _( "左页签" ),
            .sdl_key = SDLK_LEFT,
        },
        {
            .id = key_id::tab_next,
            .group = key_group::nav,
            .label = "→",
            .action = _( "下一分类页签" ),
            .bar_action = _( "右页签" ),
            .sdl_key = SDLK_RIGHT,
        },
        {
            .id = key_id::invlet_use,
            .group = key_group::action,
            .label = _( "字母" ),
            .action = _( "按物品热键（invlet）直接激活" ),
            .bar_action = _( "热键直选" ),
            .sdl_key = 0,
        },
        {
            .id = key_id::activate_focus,
            .group = key_group::action,
            .label = "Enter",
            .action = _( "使用/激活当前物品或触发聚焦控件" ),
            .bar_action = _( "使用" ),
            .sdl_key = SDLK_RETURN,
        },
        {
            .id = key_id::focus_next,
            .group = key_group::panel,
            .label = "Tab / Shift+Tab",
            .action = _( "在页签、过滤框、列表、操作按钮间切换焦点" ),
            .bar_action = _( "切焦点" ),
            .sdl_key = SDLK_TAB,
        },
        {
            .id = key_id::help_keys,
            .group = key_group::panel,
            .label = "F1",
            .action = _( "打开或关闭本面板键位表" ),
            .bar_action = _( "键位表" ),
            .sdl_key = SDLK_F1,
        },
        {
            .id = key_id::dismiss,
            .group = key_group::panel,
            .label = "Esc",
            .action = _( "依次关闭右键菜单、键位表、退出过滤或关闭面板" ),
            .bar_action = _( "关闭" ),
            .sdl_key = SDLK_ESCAPE,
        },
        {
            .id = key_id::hide_overlay,
            .group = key_group::panel,
            .label = "F10",
            .action = _( "隐藏 UI2 覆盖层并返回地图" ),
            .bar_action = _( "隐藏" ),
            .sdl_key = SDLK_F10,
        },
        key_table_all_bindings(),
    };
}

auto key_table_entries() -> std::vector<key_entry>
{
    return key_catalog();
}

auto key_table_all_bindings() -> key_entry
{
    return {
        .id = key_id::all_bindings,
        .group = key_group::panel,
        .label = {},
        .action = ui2::all_bindings::action_text(),
        .bar_action = {},
        .sdl_key = 0,
        .hint = ui2::all_bindings::hint_text(),
    };
}

auto activate_key_table_all_bindings() -> void
{
    g_help_open = false;
    g_help_open_requested = false;
    g_help_close_requested = true;
    ui2::all_bindings::request_open();
}

auto all_bindings_pending() -> bool
{
    return ui2::all_bindings::is_pending();
}

auto reopen_key_table_after_all_bindings() -> void
{
    g_help_open = true;
    g_help_open_requested = true;
    g_help_close_requested = false;
}

auto key_handles( key_id id, const keybar_context &context ) -> bool
{
    if( id == key_id::all_bindings ) {
        return false;
    }
    if( context.menu_open ) {
        return id == key_id::nav_up || id == key_id::nav_down ||
               id == key_id::activate_focus || id == key_id::dismiss;
    }
    if( context.help_open ) {
        return id == key_id::help_keys || id == key_id::dismiss;
    }
    if( context.filter_focused ) {
        return id == key_id::focus_next || id == key_id::help_keys || id == key_id::dismiss;
    }
    switch( id ) {
        case key_id::nav_up:
        case key_id::nav_down:
        case key_id::page_prev:
        case key_id::page_next:
        case key_id::first_row:
        case key_id::last_row:
            return context.has_rows && context.focus == focus_slot::list;
        case key_id::tab_prev:
        case key_id::tab_next:
            return context.focus == focus_slot::tabs || context.focus == focus_slot::list;
        case key_id::invlet_use:
            return context.has_rows && context.has_invlets;
        case key_id::activate_focus:
            if( context.focus == focus_slot::list || context.focus == focus_slot::use_button ) {
                return context.has_rows && context.selected_usable;
            }
            return context.focus == focus_slot::tabs ||
                   context.focus == focus_slot::detail ||
                   context.focus == focus_slot::close_button;
        case key_id::focus_next:
        case key_id::help_keys:
        case key_id::dismiss:
        case key_id::hide_overlay:
            return true;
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
            return key_effect::changed;
        case key_id::invlet_use:
        case key_id::activate_focus:
            return key_effect::activate;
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
    using namespace std::views;
    namespace ranges = std::ranges;
    return key_catalog()
           | filter( [&context]( const key_entry & entry ) {
        return entry.id != key_id::hide_overlay && key_handles( entry.id, context );
    } )
           | ranges::to<std::vector>();
}

auto keybar_text( const keybar_context &context ) -> std::string
{
    std::string out;
    for( const auto &entry : keybar_entries( context ) ) {
        if( !out.empty() ) {
            out += " · ";
        }
        out += entry.label;
        out.push_back( ' ' );
        out += bar_action_for( entry, context );
    }
    return out;
}

auto keybar_context_now() -> keybar_context
{
    return context_from_state();
}

auto key_for_key( int sdl_key, bool /*shift*/, const keybar_context &context )
-> std::optional<key_id>
{
    if( sdl_key == SDLK_RETURN || sdl_key == SDLK_RETURN2 || sdl_key == SDLK_KP_ENTER ) {
        return key_handles( key_id::activate_focus, context )
               ? std::optional<key_id>( key_id::activate_focus )
               : std::nullopt;
    }
    if( sdl_key == SDLK_SPACE && !context.filter_focused && !context.help_open &&
        !context.menu_open ) {
        return key_handles( key_id::activate_focus, context )
               ? std::optional<key_id>( key_id::activate_focus )
               : std::nullopt;
    }
    for( const auto &entry : key_catalog() ) {
        if( entry.sdl_key != 0 && entry.sdl_key == sdl_key && key_handles( entry.id, context ) ) {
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

auto native_nav_allowed() -> bool
{
    return help_layer_open() || context_menu_active();
}

auto focus_order() -> std::vector<focus_slot>
{
    return {
        focus_slot::tabs,
        focus_slot::filter,
        focus_slot::list,
        focus_slot::use_button,
        focus_slot::detail,
        focus_slot::close_button,
    };
}

auto focus_enabled( focus_slot slot, const keybar_context &context ) -> bool
{
    switch( slot ) {
        case focus_slot::tabs:
        case focus_slot::filter:
        case focus_slot::list:
        case focus_slot::close_button:
            return true;
        case focus_slot::use_button:
            return context.has_rows && context.selected_usable;
        case focus_slot::detail:
            return context.has_rows;
    }
    return false;
}

auto cycle_focus( focus_slot current, bool backwards, const keybar_context &context ) -> focus_slot
{
    const auto order = focus_order();
    const auto count = order.size();
    std::size_t start = 0;
    for( std::size_t i = 0; i < count; ++i ) {
        if( order[i] == current ) {
            start = i;
            break;
        }
    }
    for( std::size_t step = 1; step <= count; ++step ) {
        const auto next_idx = backwards
                              ? ( start + count - ( step % count ) ) % count
                              : ( start + step ) % count;
        if( focus_enabled( order[next_idx], context ) ) {
            return order[next_idx];
        }
    }
    return focus_slot::list;
}

auto focused_slot() -> focus_slot
{
    return g_focus;
}

auto focus_ring_visible() -> bool
{
    return g_drawn_focus_ring;
}

auto handle_escape( bool text_input ) -> bool
{
    if( !g_open ) {
        return false;
    }
    if( context_menu_active() ) {
        g_context_menu_sdl_key_seen = true;
        g_context_menu_close_requested = true;
        return true;
    }
    if( help_layer_open() ) {
        g_help_open = false;
        g_help_open_requested = false;
        g_help_close_requested = true;
        return true;
    }
    if( g_filter_focused || g_focus == focus_slot::filter || text_input ) {
        g_filter_focused = false;
        g_request_filter_focus = false;
        g_focus = focus_slot::list;
        g_focus_sync = true;
        if( ImGui::GetCurrentContext() != nullptr ) {
            ImGui::ClearActiveID();
        }
        return true;
    }
    return false;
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
                context_menu_activate_cursor( g_context_menu_query, items );
                break;
            default:
                break;
        }
        return true;
    }
    if( help_layer_open() ) {
        if( sdl_key == SDLK_ESCAPE || sdl_key == SDLK_F1 ) {
            g_help_open = false;
            g_help_open_requested = false;
            g_help_close_requested = true;
            return true;
        }
        // Allow ImGui modal navigation (Tab/Enter/Space) to operate the
        // "全部键位…" button, while consuming ordinary letters so nothing leaks.
        if( sdl_key == SDLK_TAB || sdl_key == SDLK_RETURN ||
            sdl_key == SDLK_RETURN2 || sdl_key == SDLK_KP_ENTER ||
            sdl_key == SDLK_SPACE ) {
            return false;
        }
        return true;
    }

    const auto context = context_from_state();
    const auto mapped = key_for_key( sdl_key, shift, context );
    if( !mapped.has_value() ) {
        return false;
    }
    const auto id = *mapped;
    const auto effect = key_dispatch_effect( id, context );
    if( effect == key_effect::none ) {
        return false;
    }

    switch( id ) {
        case key_id::nav_up:
            g_viewport.move_up( g_visible.size() );
            g_scroll_to_selection = true;
            ensure_focus_valid();
            return true;
        case key_id::nav_down:
            g_viewport.move_down( g_visible.size() );
            g_scroll_to_selection = true;
            ensure_focus_valid();
            return true;
        case key_id::page_prev:
            g_viewport.prev_page( g_visible.size() );
            g_scroll_to_selection = true;
            ensure_focus_valid();
            return true;
        case key_id::page_next:
            g_viewport.next_page( g_visible.size() );
            g_scroll_to_selection = true;
            ensure_focus_valid();
            return true;
        case key_id::first_row:
            if( !g_visible.empty() ) {
                select_display_row( 0 );
                ensure_focus_valid();
            }
            return true;
        case key_id::last_row:
            if( !g_visible.empty() ) {
                select_display_row( static_cast<int>( g_visible.size() ) - 1 );
                ensure_focus_valid();
            }
            return true;
        case key_id::tab_prev:
            return switch_tab_delta( -1 );
        case key_id::tab_next:
            return switch_tab_delta( 1 );
        case key_id::focus_next: {
            const auto next = cycle_focus( g_focus, shift, context );
            g_focus = next;
            g_filter_focused = next == focus_slot::filter;
            g_request_filter_focus = next == focus_slot::filter;
            g_focus_sync = true;
            if( next != focus_slot::filter && ImGui::GetCurrentContext() != nullptr ) {
                ImGui::ClearActiveID();
            }
            return true;
        }
        case key_id::activate_focus:
            switch( g_focus ) {
                case focus_slot::tabs:
                    return switch_tab_delta( 1 );
                case focus_slot::close_button:
                    queue_cancel_panel();
                    return true;
                case focus_slot::detail:
                    if( const auto *sel = selected_entry_ptr(); sel != nullptr ) {
                        return trigger_details_for( sel->key );
                    }
                    return false;
                case focus_slot::list:
                case focus_slot::use_button:
                    if( const auto *sel = selected_entry_ptr(); sel != nullptr ) {
                        const entry_info entry_copy = *sel;
                        return queue_activate_entry( entry_copy );
                    }
                    return false;
                case focus_slot::filter:
                    return false;
            }
            return false;
        case key_id::help_keys:
            g_help_open = true;
            g_help_open_requested = true;
            g_help_close_requested = false;
            return true;
        case key_id::dismiss:
            if( handle_escape( context.filter_focused ) ) {
                return true;
            }
            queue_cancel_panel();
            return true;
        case key_id::hide_overlay:
        case key_id::invlet_use:
        case key_id::all_bindings:
            return false;
    }
    return false;
}

auto handle_text( const char *text ) -> bool
{
    if( !g_open || text == nullptr || text[0] == '\0' ) {
        return false;
    }
    if( context_menu_active() || help_layer_open() ) {
        return true;
    }
    if( filter_focused() ) {
        return false;
    }
    if( text[1] == '\0' ) {
        const auto ch = text[0];
        if( std::isprint( static_cast<unsigned char>( ch ) ) != 0 ) {
            apply_invlet( ch );
        }
    }
    return true;
}

auto handle_wheel( float delta ) -> bool
{
    if( !g_open || context_menu_active() || help_layer_open() || g_visible.empty() ) {
        return false;
    }
    if( delta > 0.0f ) {
        g_viewport.move_up( g_visible.size() );
        g_scroll_to_selection = true;
        return true;
    }
    if( delta < 0.0f ) {
        g_viewport.move_down( g_visible.size() );
        g_scroll_to_selection = true;
        return true;
    }
    return false;
}

auto draw() -> void
{
    if( !g_open || ImGui::GetCurrentContext() == nullptr ) {
        return;
    }

    if( ui2::all_bindings::take_reopen_request() ) {
        reopen_key_table_after_all_bindings();
    }

    const auto sdl_menu_key_this_frame = g_context_menu_sdl_key_seen;
    g_context_menu_sdl_key_seen = false;
    g_drawn_focus_ring = false;
    g_row_rects.clear();

    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const auto font_scale = std::max( 1.0f, ImGui::GetStyle().FontScaleMain );
    const float workspace_top = ui2::shell::workspace_top();
    const auto placement = layout::centered_panel_placement( {
        .display = display,
        .size = ImVec2( std::min( display.x * 0.88f, 980.0f * font_scale ),
                        std::min( display.y * 0.84f, 640.0f * font_scale ) ),
        .top = workspace_top,
    } );

    ImGui::SetNextWindowPos( placement.pos, ImGuiCond_Always );
    ImGui::SetNextWindowSize( placement.size, ImGuiCond_Always );

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse |
                                   ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoNavInputs;

    auto keep_open = true;
    auto frame_cancel = false;
    std::optional<entry_info> frame_activate_entry;
    const auto title = std::string( _( "激活 / 使用物品" ) ) + " (a)##ui2_activate";
    if( !ImGui::Begin( title.c_str(), &keep_open, flags ) ) {
        ImGui::End();
        if( !keep_open ) {
            queue_cancel_panel();
        }
        return;
    }

    // Header row: count summary + close button.
    const auto usable_count = std::ranges::count_if( g_visible, []( int idx ) {
        return idx >= 0 && static_cast<std::size_t>( idx ) < g_entries.size() &&
               g_entries[static_cast<std::size_t>( idx )].usable;
    } );
    ImGui::TextDisabled( _( "当前显示 %d 项（可用 %d 项 / 总计 %d 项）" ),
                         static_cast<int>( g_visible.size() ),
                         static_cast<int>( usable_count ),
                         static_cast<int>( g_entries.size() ) );
    ImGui::SameLine();
    const auto *close_text = _( "关闭 (Esc)" );
    const auto close_w = ImGui::CalcTextSize( close_text ).x +
                         ImGui::GetStyle().FramePadding.x * 2.0f + 8.0f;
    const auto right_x = ImGui::GetWindowContentRegionMax().x - close_w;
    if( right_x > ImGui::GetCursorPosX() ) {
        ImGui::SetCursorPosX( right_x );
    }
    if( ImGui::Button( close_text ) ) {
        frame_cancel = true;
    }
    ui2::interaction::hover_cursor( ui2::interaction::cursor::hand );
    draw_focus_ring( g_focus == focus_slot::close_button );

    // Category tab bar.
    {
        const ImVec2 tabs_min = ImGui::GetCursorScreenPos();
        if( ImGui::BeginTabBar( "##activate_tabs" ) ) {
            const std::array<category_tab, 4> tabs = {
                category_tab::all,
                category_tab::tools,
                category_tab::consumables,
                category_tab::gear_weapons,
            };
            for( const category_tab tab : tabs ) {
                ImGuiTabItemFlags tab_flags = ImGuiTabItemFlags_None;
                if( g_request_tab_select && g_tab == tab ) {
                    tab_flags |= ImGuiTabItemFlags_SetSelected;
                }
                if( ImGui::BeginTabItem( tab_label( tab ), nullptr, tab_flags ) ) {
                    if( !g_request_tab_select && g_tab != tab ) {
                        g_tab = tab;
                        rebuild_visible( true );
                        ensure_focus_valid();
                    }
                    ImGui::EndTabItem();
                }
                ui2::interaction::hover_cursor( ui2::interaction::cursor::hand );
            }
            g_request_tab_select = false;
            ImGui::EndTabBar();
        }
        const ImVec2 tabs_max( ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x,
                               ImGui::GetCursorScreenPos().y - ImGui::GetStyle().ItemSpacing.y );
        if( g_focus == focus_slot::tabs ) {
            draw_focus_rect( tabs_min, tabs_max );
        }
    }

    // Search filter bar.
    {
        const auto focus_filter_now = ( g_focus_sync && g_focus == focus_slot::filter ) ||
                                      g_request_filter_focus;
        if( g_focus_sync ) {
            g_focus_sync = false;
            ImGui::ClearActiveID();
        }
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted( _( "搜索过滤：" ) );
        ImGui::SameLine();
        if( focus_filter_now ) {
            ImGui::SetKeyboardFocusHere();
            g_request_filter_focus = false;
        }
        const auto *clear_label = _( "清空" );
        const auto clear_w = ImGui::CalcTextSize( clear_label ).x +
                             ImGui::GetStyle().FramePadding.x * 2.0f + 8.0f;
        const auto input_w = std::max( 120.0f, ImGui::GetContentRegionAvail().x - clear_w -
                                       ImGui::GetStyle().ItemSpacing.x );
        ImGui::SetNextItemWidth( input_w );
        const auto edited = ImGui::InputTextWithHint(
                                "##activate_filter",
                                _( "按名称、动作、来源或分类筛选…" ),
                                g_filter_buf.data(), g_filter_buf.size() );
        ui2::interaction::hover_cursor( ui2::interaction::cursor::ibeam );
        if( ImGui::IsItemClicked( ImGuiMouseButton_Left ) ) {
            g_filter_focused = true;
            g_focus = focus_slot::filter;
        } else if( g_focus != focus_slot::filter ) {
            if( ImGui::IsItemActive() ) {
                // Cancel any delayed SetKeyboardFocusHere() activation queued
                // on the previous frame before Escape/Tab left the filter slot.
                ImGui::ClearActiveID();
            }
            g_filter_focused = false;
        } else if( ImGui::IsItemActive() ) {
            g_filter_focused = true;
        }
        draw_focus_ring( g_focus == focus_slot::filter );
        if( edited ) {
            rebuild_visible( true );
            ensure_focus_valid();
        }
        ImGui::SameLine();
        const auto has_filter = g_filter_buf[0] != '\0';
        ImGui::BeginDisabled( !has_filter );
        if( ImGui::Button( clear_label ) ) {
            set_filter( {} );
        }
        if( has_filter ) {
            ui2::interaction::hover_cursor( ui2::interaction::cursor::hand );
        }
        ImGui::EndDisabled();
    }

    ImGui::Separator();

    // Reserve footer space for status message + persistent keybar.
    const auto keybar_on = get_option<bool>( "UI2_KEYBAR" );
    const auto footer_lines = ( g_status.empty() ? 0.0f : 1.4f ) + ( keybar_on ? 2.2f : 0.4f );
    const auto body_height = std::max( 120.0f,
                                       ImGui::GetContentRegionAvail().y -
                                       ImGui::GetTextLineHeightWithSpacing() * footer_lines );

    const auto total_w = ImGui::GetContentRegionAvail().x;
    const auto list_w = std::max( 240.0f, total_w * 0.62f );
    const auto detail_w = std::max( 180.0f, total_w - list_w - ImGui::GetStyle().ItemSpacing.x );

    // Left pane: item list built on ui2::list.
    {
        const ImVec2 list_min = ImGui::GetCursorScreenPos();
        if( ImGui::BeginChild( "##activate_list", ImVec2( list_w, body_height ), true ) ) {
            const auto line_h = std::max( 1.0f, ImGui::GetTextLineHeightWithSpacing() );
            g_viewport.maxitems = std::max( 1, static_cast<int>( std::floor( body_height / line_h ) ) );
            ui2::list::clamp_view( g_viewport, g_visible.size() );

            if( g_entries.empty() ) {
                ImGui::TextDisabled( "%s", _( "你没有任何可以使用的物品。" ) );
            } else if( g_visible.empty() ) {
                ImGui::TextDisabled( "%s", _( "当前分类或过滤条件下没有匹配的可使用物品。" ) );
            } else {
                const auto *use_btn_label = _( "使用" );
                const auto use_btn_w = ImGui::CalcTextSize( use_btn_label ).x +
                                       ImGui::GetStyle().FramePadding.x * 2.0f + 8.0f;
                const auto avail_row_w = std::max( 120.0f, ImGui::GetContentRegionAvail().x -
                                                   use_btn_w - ImGui::GetStyle().ItemSpacing.x );

                for( int display = 0; display < static_cast<int>( g_visible.size() ); ++display ) {
                    const auto source_idx = g_visible[static_cast<std::size_t>( display )];
                    if( source_idx < 0 || static_cast<std::size_t>( source_idx ) >= g_entries.size() ) {
                        continue;
                    }
                    const entry_info &entry = g_entries[static_cast<std::size_t>( source_idx )];
                    const auto selected = display == g_viewport.selected;

                    const auto letter_str = entry.invlet != '\0'
                                            ? std::string( 1, entry.invlet )
                                            : std::string();
                    const auto meta = entry.action_name.empty()
                                      ? string_format( "[%s]", entry.source_label )
                                      : string_format( "[%s] %s", entry.source_label, entry.action_name );
                    const auto suffix = entry.usable
                                        ? ( entry.counted_by_charges
                                            ? string_format( "(%d)", entry.charges )
                                            : ( entry.count > 1 ? string_format( "x%d", entry.count ) : std::string() ) )
                                        : string_format( "[%s]", _( "不可用" ) );

                    const ui2::list::row_cells cells{
                        .letter = ui2::list::letter_cell( letter_str ),
                        .parent_marker = ui2::list::parent_marker( false ),
                        .selection_mark = {},
                        .name = entry.name,
                        .meta = meta,
                        .suffix = suffix,
                    };
                    const auto item_col = entry.usable ? entry.color : c_dark_gray;
                    const auto colors = ui2::list::colors_for(
                                            selected, item_col, false, false, false, false );

                    const auto ev = ui2::list::draw_row( display, avail_row_w, selected, cells, colors );
                    const ImVec2 row_min = ImGui::GetItemRectMin();
                    const ImVec2 row_max = ImGui::GetItemRectMax();

                    if( selected && g_scroll_to_selection ) {
                        ImGui::SetScrollHereY( 0.35f );
                        g_scroll_to_selection = false;
                    }
                    if( ImGui::IsItemHovered() ) {
                        ui2::interaction::hover_cursor( ui2::interaction::cursor::hand );
                    }
                    if( ev.clicked ) {
                        select_display_row( display );
                        g_focus = focus_slot::list;
                        g_filter_focused = false;
                        ensure_focus_valid();
                    }
                    if( ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked( ImGuiMouseButton_Left ) ) {
                        select_display_row( display );
                        if( !frame_activate_entry.has_value() ) {
                            frame_activate_entry = entry;
                        }
                    }
                    if( ImGui::IsItemClicked( ImGuiMouseButton_Right ) ) {
                        select_display_row( display );
                        g_focus = focus_slot::list;
                        g_filter_focused = false;
                        g_context_menu_query = query_for_entry( &entry );
                        g_context_menu_pos = ImGui::GetIO().MousePos;
                        g_context_menu_requested = true;
                        g_context_menu_close_requested = false;
                    }

                    ImGui::SameLine();
                    ImGui::PushID( display );
                    ImGui::BeginDisabled( !entry.usable );
                    const auto use_clicked = ImGui::SmallButton( use_btn_label );
                    if( entry.usable ) {
                        ui2::interaction::hover_cursor( ui2::interaction::cursor::hand );
                    }
                    if( !entry.usable && !entry.denial.empty() &&
                        ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) ) {
                        ImGui::SetTooltip( "%s", entry.denial.c_str() );
                    }
                    ImGui::EndDisabled();
                    const ImVec2 btn_min = ImGui::GetItemRectMin();
                    const ImVec2 btn_max = ImGui::GetItemRectMax();
                    if( selected && g_focus == focus_slot::use_button ) {
                        draw_focus_rect( btn_min, btn_max );
                    }
                    if( use_clicked && entry.usable ) {
                        select_display_row( display );
                        if( !frame_activate_entry.has_value() ) {
                            frame_activate_entry = entry;
                        }
                    }
                    ImGui::PopID();

                    g_row_rects.push_back( {
                        .display_row = display,
                        .source_index = source_idx,
                        .key = entry.key,
                        .rect = rect_from_imvec( row_min, row_max ),
                        .use_button_rect = rect_from_imvec( btn_min, btn_max ),
                    } );
                }
            }
            g_list_scroll_y = ImGui::GetScrollY();
        }
        ImGui::EndChild();
        const ImVec2 list_max( list_min.x + list_w, list_min.y + body_height );
        if( g_focus == focus_slot::list ) {
            draw_focus_rect( list_min, list_max );
        }
    }

    ImGui::SameLine();

    // Right pane: selected item details & inline actions from the shared catalog.
    const auto action_query = row_action_query_now();
    const auto action_items = row_action_items( action_query );
    g_inline_row_action_query = action_query;
    g_inline_row_actions = action_items;

    {
        const ImVec2 detail_min = ImGui::GetCursorScreenPos();
        if( ImGui::BeginChild( "##activate_detail", ImVec2( detail_w, body_height ), true ) ) {
            if( g_scroll_detail_top ) {
                ImGui::SetScrollY( 0.0f );
                g_scroll_detail_top = false;
            }
            if( const auto *sel = selected_entry_ptr(); sel != nullptr ) {
                ImGui::TextWrapped( "%s", sel->name.c_str() );
                if( sel->invlet != '\0' ) {
                    ImGui::TextDisabled( _( "热键：%c · 来源：%s" ),
                                         sel->invlet, sel->source_label.c_str() );
                } else {
                    ImGui::TextDisabled( _( "来源：%s" ), sel->source_label.c_str() );
                }
                if( !sel->action_name.empty() ) {
                    ImGui::TextColored( style::accent, _( "动作：%s" ), sel->action_name.c_str() );
                }
                if( !sel->usable ) {
                    ImGui::TextColored( style::danger, _( "不可用：%s" ), sel->denial.c_str() );
                }

                // Inline action buttons sharing the exact row_action_items() source.
                for( std::size_t i = 0; i < action_items.size(); ++i ) {
                    if( i > 0 ) {
                        ImGui::SameLine();
                    }
                    const auto &act = action_items[i];
                    ImGui::BeginDisabled( !act.enabled );
                    const auto btn_id = act.label + "##activate_inline_" + act.action_id;
                    const auto pressed = ImGui::Button( btn_id.c_str() );
                    if( act.enabled ) {
                        ui2::interaction::hover_cursor( ui2::interaction::cursor::hand );
                    }
                    if( !act.enabled && !act.reason.empty() &&
                        ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) ) {
                        ImGui::SetTooltip( "%s", act.reason.c_str() );
                    }
                    ImGui::EndDisabled();
                    if( pressed && act.enabled ) {
                        dispatch_row_action_in_frame( action_query, act.id,
                                                      frame_activate_entry );
                    }
                }

                ImGui::Separator();
                if( !sel->detail_text.empty() ) {
                    ImGui::TextWrapped( "%s", sel->detail_text.c_str() );
                } else {
                    ImGui::TextDisabled( "%s", _( "无更多物品说明。" ) );
                }
            } else {
                ImGui::TextDisabled( "%s", _( "选择左侧物品查看详情与激活说明。" ) );
            }
        }
        ImGui::EndChild();
        const ImVec2 detail_max( detail_min.x + detail_w, detail_min.y + body_height );
        if( g_focus == focus_slot::detail ) {
            draw_focus_rect( detail_min, detail_max );
        }
    }

    // Status message line (e.g. denial feedback when trying to use a disabled item).
    if( !g_status.empty() ) {
        ImGui::TextColored( g_status_error ? style::warning : style::accent, "%s", g_status.c_str() );
    }

    // Persistent 0-step context key bar.
    const auto key_context = context_from_state();
    g_keybar_shown.clear();
    if( keybar_on ) {
        g_keybar_shown = keybar_text( key_context );
        ImGui::Separator();
        ImGui::TextWrapped( "%s", g_keybar_shown.c_str() );
    }

    draw_context_menu( sdl_menu_key_this_frame, frame_activate_entry );
    draw_key_table( display );

    ImGui::End();

    // Execute panel-closing actions only after the full frame (list loop,
    // detail pane, context menu and keybar) finishes reading g_entries.
    if( frame_activate_entry.has_value() ) {
        queue_activate_entry( *frame_activate_entry );
    } else if( frame_cancel || !keep_open ) {
        queue_cancel_panel();
    }
}

auto row_rects_for_test() -> const std::vector<row_rect> & // *NOPAD*
{
    return g_row_rects;
}

auto context_menu_state_for_test() -> const context_menu_state & // *NOPAD*
{
    return g_context_menu_state;
}

auto context_menu_open() -> bool
{
    return context_menu_active();
}

auto inline_row_actions_for_test() -> std::vector<row_action_item>
{
    return g_inline_row_actions;
}

auto inline_row_action_query_for_test() -> row_action_query
{
    return g_inline_row_action_query;
}

auto status_message_for_test() -> std::string
{
    return g_status;
}

auto details_viewed_key_for_test() -> std::string
{
    return g_details_viewed_key;
}

} // namespace activate
} // namespace ui2

#endif // TILES
