#include "cata_imgui_ui2_slash.h"

#if defined( TILES )

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>

#include "advanced_inv.h"
#include "advanced_inv_area.h"
#include "aim_action.h"
#include "avatar.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_gear.h"
#include "cata_imgui_ui2_layout.h"
#include "cata_imgui_ui2_list.h"
#include "cata_imgui_ui2_shell.h"
#include "game.h"
#include "item.h"
#include "options.h"
#include "output.h"
#include "slash_inventory.h"
#include "translations.h"
#include "uistate.h"
#include "units.h"

namespace
{

struct pane_state {
    slash_source source;
    ui2::list::sort_order sort = ui2::list::sort_order::name;
    char filter[64] = {};
    std::string last_filter;
    std::vector<std::string> checked;
    std::vector<int> visible;
    ui2::list::viewport viewport;
    float scroll_y = 0.0f;
    bool scroll_to_selection = false;
    bool restore_scroll = false;
    float restore_scroll_y = 0.0f;
};

bool g_open = false;
bool g_started = false;
bool g_legacy_pending = false;
bool g_status_error = false;
std::string g_status = "勾选两栏物品后执行搬运；Esc 返回地图。";
pane_state g_panes[2];
slash_snapshot g_snaps[2];
bool g_pane_available[2] = {};
void ( *g_legacy_opener )() = nullptr;
ui2::slash::debug_render_state g_last_render;
ui2::slash::panel_layout g_layout;

// Experience layer: focus ring, persistent keybar and F1 key table.
ui2::slash::focus_slot g_focus = ui2::slash::focus_slot::left_list;
ui2::slash::focus_slot g_last_list_focus = ui2::slash::focus_slot::left_list;
bool g_focus_sync = false;
bool g_drawn_focus_ring = false;
bool g_help_open = false;
bool g_help_open_requested = false;
bool g_help_close_requested = false;
ImGuiID g_help_popup_id = 0;
std::string g_keybar_shown;

// Row right-click menu. One popup id serves every row of both panes: a right
// click selects the row, remembers the pointer and opens the menu after the
// panes, so its geometry is not clipped by the list child. The entries come
// from the same row-action catalog the inline row controls read.
bool g_context_menu_requested = false;
bool g_context_menu_close_requested = false;
bool g_context_menu_open = false;
bool g_context_menu_sdl_key_seen = false;
bool g_swallow_enter_text = false;
ImVec2 g_context_menu_pos( 0.0f, 0.0f );
ImVec2 g_context_menu_last_size( 0.0f, 0.0f );
int g_context_menu_cursor = -1;
ui2::slash::row_action_query g_context_menu_query;
ui2::slash::slash_context_menu_state g_context_menu_state;
std::vector<ui2::slash::slash_row_rect> g_row_rects;
std::vector<ui2::slash::row_action_item> g_inline_row_actions;
ui2::slash::row_action_query g_inline_row_action_query;

auto context_menu_active() -> bool
{
    return g_context_menu_open || g_context_menu_requested ||
           g_context_menu_close_requested;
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

auto is_filter_slot( ui2::slash::focus_slot slot ) -> bool
{
    return slot == ui2::slash::focus_slot::left_filter ||
           slot == ui2::slash::focus_slot::right_filter;
}

auto is_list_slot( ui2::slash::focus_slot slot ) -> bool
{
    return slot == ui2::slash::focus_slot::left_list ||
           slot == ui2::slash::focus_slot::right_list;
}

auto list_pane_for_slot( ui2::slash::focus_slot slot ) -> int
{
    if( slot == ui2::slash::focus_slot::right_list ||
        slot == ui2::slash::focus_slot::right_filter ) {
        return 1;
    }
    if( slot == ui2::slash::focus_slot::left_list ||
        slot == ui2::slash::focus_slot::left_filter ) {
        return 0;
    }
    return g_last_list_focus == ui2::slash::focus_slot::right_list ? 1 : 0;
}

auto clear_layer_state() -> void
{
    g_help_open = false;
    g_help_open_requested = false;
    g_help_close_requested = false;
    g_help_popup_id = 0;
    g_keybar_shown.clear();
    g_focus_sync = false;
    g_drawn_focus_ring = false;
    g_panes[0].scroll_to_selection = false;
    g_panes[1].scroll_to_selection = false;
}

auto rect_from_last_item() -> ui2::slash::layout_rect
{
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    return {
        .x = min.x,
        .y = min.y,
        .width = max.x - min.x,
        .height = max.y - min.y,
    };
}

auto unite_rect( const ui2::slash::layout_rect &a,
                 const ui2::slash::layout_rect &b ) -> ui2::slash::layout_rect
{
    if( !a.valid() ) {
        return b;
    }
    if( !b.valid() ) {
        return a;
    }
    const float x0 = std::min( a.x, b.x );
    const float y0 = std::min( a.y, b.y );
    const float x1 = std::max( a.x + a.width, b.x + b.width );
    const float y1 = std::max( a.y + a.height, b.y + b.height );
    return { .x = x0, .y = y0, .width = x1 - x0, .height = y1 - y0 };
}

auto draw_focus_rect( const ImVec2 &min, const ImVec2 &max ) -> void
{
    ImGui::GetWindowDrawList()->AddRect(
        ImVec2( min.x - 2.0f, min.y - 2.0f ),
        ImVec2( max.x + 2.0f, max.y + 2.0f ),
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

auto begin_focus_frame() -> bool
{
    const bool sync_now = g_focus_sync;
    if( g_focus_sync ) {
        g_focus_sync = false;
        if( ImGui::GetCurrentContext() != nullptr ) {
            ImGui::ClearActiveID();
        }
    }
    return sync_now;
}

void clear_context_menu()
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

auto rect_from_imvec( const ImVec2 &min_pt, const ImVec2 &max_pt ) -> ui2::slash::context_menu_rect
{
    return { .x0 = min_pt.x, .y0 = min_pt.y, .x1 = max_pt.x, .y1 = max_pt.y };
}

auto clip_rect_to( const ui2::slash::context_menu_rect &rect,
                   const ImVec2 &clip_min, const ImVec2 &clip_max ) -> ui2::slash::context_menu_rect
{
    if( rect.x1 <= rect.x0 || rect.y1 <= rect.y0 ) {
        return {};
    }
    return {
        .x0 = std::max( rect.x0, clip_min.x ),
        .y0 = std::max( rect.y0, clip_min.y ),
        .x1 = std::min( rect.x1, clip_max.x ),
        .y1 = std::min( rect.y1, clip_max.y ),
    };
}

auto measure_imgui_text( const std::string &text ) -> float
{
    return ImGui::CalcTextSize( text.c_str() ).x;
}

auto joined_line_width( const std::vector<ui2::list::text_line> &lines ) -> float
{
    float width = 0.0f;
    for( const ui2::list::text_line &line : lines ) {
        width = std::max( width, line.width );
    }
    return width;
}

auto to_kg( units::mass m ) -> double
{
    return static_cast<double>( units::to_gram( m ) ) / 1000.0;
}

auto to_l( units::volume v ) -> double
{
    return static_cast<double>( units::to_milliliter( v ) ) / 1000.0;
}

auto offset_index_of( const tripoint_rel_ms &offset ) -> int
{
    const auto &targets = aim_move_targets();
    for( int i = 0; i < static_cast<int>( targets.size() ); ++i ) {
        if( targets[static_cast<std::size_t>( i )].offset == offset ) {
            return i;
        }
    }
    return 0;
}

auto source_from_saved_area( int area ) -> slash_source
{
    switch( static_cast<aim_location>( area ) ) {
        case AIM_INVENTORY:
            return { slash_source_kind::inventory, tripoint_rel_ms::zero() };
        case AIM_SOUTHWEST:
            return { slash_source_kind::ground, tripoint_rel_ms::south_west() };
        case AIM_SOUTH:
            return { slash_source_kind::ground, tripoint_rel_ms::south() };
        case AIM_SOUTHEAST:
            return { slash_source_kind::ground, tripoint_rel_ms::south_east() };
        case AIM_WEST:
            return { slash_source_kind::ground, tripoint_rel_ms::west() };
        case AIM_CENTER:
            return { slash_source_kind::ground, tripoint_rel_ms::zero() };
        case AIM_EAST:
            return { slash_source_kind::ground, tripoint_rel_ms::east() };
        case AIM_NORTHWEST:
            return { slash_source_kind::ground, tripoint_rel_ms::north_west() };
        case AIM_NORTH:
            return { slash_source_kind::ground, tripoint_rel_ms::north() };
        case AIM_NORTHEAST:
            return { slash_source_kind::ground, tripoint_rel_ms::north_east() };
        case AIM_ALL:
            return { slash_source_kind::all_around, tripoint_rel_ms::zero() };
        case AIM_DRAGGED:
            return { slash_source_kind::dragged_vehicle, tripoint_rel_ms::zero() };
        default:
            return { slash_source_kind::inventory, tripoint_rel_ms::zero() };
    }
}

auto same_source( const slash_source &a, const slash_source &b ) -> bool
{
    if( a.kind != b.kind ) {
        return false;
    }
    switch( a.kind ) {
        case slash_source_kind::inventory:
        case slash_source_kind::all_around:
        case slash_source_kind::dragged_vehicle:
            // These kinds ignore the retained per-pane offset.
            return true;
        case slash_source_kind::container:
            return slash_same_container( a.container, b.container );
        case slash_source_kind::ground:
        case slash_source_kind::vehicle:
            return a.offset == b.offset;
    }
    return false;
}

void reset_panes()
{
    g_panes[0] = pane_state{};
    g_panes[1] = pane_state{};
    g_panes[0].source = { slash_source_kind::inventory, tripoint_rel_ms::zero() };
    g_panes[1].source = { slash_source_kind::ground, tripoint_rel_ms::zero() };
}

// The native advanced inventory can move/split stacks, so the stack_index part
// of each checked key may no longer describe the same row. Drop the selection
// and the stale notice instead of letting prune_checks quietly rematch them.
void clear_return_state()
{
    g_panes[0].checked.clear();
    g_panes[1].checked.clear();
    g_status_error = false;
    g_status = "已从原生高级整理返回；勾选已清空，请重新选择。";
}

void load_start_sources()
{
    slash_source left = source_from_saved_area( uistate.transfer_save.pane.area_idx );
    slash_source right = source_from_saved_area( uistate.transfer_save.pane_right.area_idx );
    if( same_source( left, right ) ) {
        if( left.kind == slash_source_kind::inventory ) {
            right = { slash_source_kind::ground, tripoint_rel_ms::zero() };
        } else {
            left = { slash_source_kind::inventory, tripoint_rel_ms::zero() };
        }
    }
    g_panes[0].source = left;
    g_panes[1].source = right;
}

auto row_by_key( const slash_snapshot &snap, const std::string &key ) -> const slash_row *
{
    for( const slash_row &row : snap.rows ) {
        if( slash_row_key( row ) == key ) {
            return &row;
        }
    }
    return nullptr;
}

auto is_checked( const pane_state &pane, const std::string &key ) -> bool
{
    return std::find( pane.checked.begin(), pane.checked.end(), key ) != pane.checked.end();
}

void toggle_checked( pane_state &pane, const std::string &key )
{
    const auto it = std::find( pane.checked.begin(), pane.checked.end(), key );
    if( it == pane.checked.end() ) {
        pane.checked.push_back( key );
    } else {
        pane.checked.erase( it );
    }
}

auto make_row_action_query( int pane, const std::string &key ) -> ui2::slash::row_action_query
{
    ui2::slash::row_action_query query;
    query.pane = pane;
    query.key = key;
    if( pane >= 0 && pane < 2 ) {
        query.checked = is_checked( g_panes[pane], key );
        const int other = 1 - pane;
        query.destination_available = g_pane_available[other];
        if( !query.destination_available ) {
            query.destination_problem = "对侧来源不可用";
        }
    }
    return query;
}

void prune_checks( pane_state &pane, const slash_snapshot &snap )
{
    const std::string filter_now( pane.filter );
    if( filter_now != pane.last_filter ) {
        pane.checked.clear();
        pane.last_filter = filter_now;
        ui2::list::reset_view( pane.viewport );
    }
    for( auto it = pane.checked.begin(); it != pane.checked.end(); ) {
        if( row_by_key( snap, *it ) == nullptr ) {
            it = pane.checked.erase( it );
        } else {
            ++it;
        }
    }
}

auto has_checked_ancestor( const pane_state &pane, const slash_snapshot &snap,
                           const slash_row &row ) -> bool
{
    for( int parent = row.parent_index;
         parent >= 0 && parent < static_cast<int>( snap.rows.size() );
         parent = snap.rows[static_cast<std::size_t>( parent )].parent_index ) {
        if( is_checked( pane, slash_row_key( snap.rows[static_cast<std::size_t>( parent )] ) ) ) {
            return true;
        }
    }
    return false;
}

auto checked_totals( const pane_state &pane, const slash_snapshot &snap, units::mass &weight,
                     units::volume &volume ) -> int
{
    int rows = 0;
    weight = 0_gram;
    volume = 0_ml;
    for( const std::string &key : pane.checked ) {
        const slash_row *row = row_by_key( snap, key );
        if( row == nullptr ) {
            continue;
        }
        // Selecting a container row already carries its contents; do not count
        // or move checked children twice.
        if( has_checked_ancestor( pane, snap, *row ) ) {
            continue;
        }
        ++rows;
        weight += row->weight;
        volume += row->volume;
    }
    return rows;
}

auto pane_source_label( const slash_source &source ) -> std::string
{
    switch( source.kind ) {
        case slash_source_kind::inventory:
            return "背包";
        case slash_source_kind::ground:
            return std::string( "地面 · " ) +
                   aim_move_targets()[offset_index_of( source.offset )].label;
        case slash_source_kind::vehicle:
            return std::string( "载具货舱 · " ) +
                   aim_move_targets()[offset_index_of( source.offset )].label;
        case slash_source_kind::all_around:
            return "全部周围（9 格）";
        case slash_source_kind::dragged_vehicle:
            return "Grabbed Vehicle（GR）";
        case slash_source_kind::container:
            return "容器 · " + ( source.container.path.empty() ? std::string( "未选择" ) :
                               source.container.path );
    }
    return "未知";
}

void execute_move( int from_index, bool all )
{
    avatar &you = get_avatar();
    pane_state &from_pane = g_panes[from_index];
    const slash_source from = from_pane.source;
    const slash_source to = g_panes[1 - from_index].source;

    slash_move_report report;
    if( all ) {
        report = slash_move_all( you, from, to );
    } else {
        std::vector<slash_move_request> requests;
        requests.reserve( from_pane.checked.size() );
        for( const std::string &key : from_pane.checked ) {
            requests.push_back( { key } );
        }
        report = slash_move_rows( you, from, to, requests );
    }

    g_status = pane_source_label( from ) + " → " + pane_source_label( to ) + "：" +
               report.message;
    g_status_error = report.status != slash_move_status::ok;
    if( report.status == slash_move_status::ok ) {
        from_pane.checked.clear();
    }
}

void execute_row_move( int from_index, const std::string &key )
{
    avatar &you = get_avatar();
    pane_state &from_pane = g_panes[from_index];
    const slash_source from = from_pane.source;
    const slash_source to = g_panes[1 - from_index].source;
    const slash_move_report report =
        slash_move_rows( you, from, to, { slash_move_request{ key } } );
    g_status = pane_source_label( from ) + " → " + pane_source_label( to ) + "：" +
               report.message;
    g_status_error = report.status != slash_move_status::ok;
    if( report.status == slash_move_status::ok ) {
        const auto it = std::find( from_pane.checked.begin(), from_pane.checked.end(), key );
        if( it != from_pane.checked.end() ) {
            from_pane.checked.erase( it );
        }
    }
}

auto rebuild_pane_visible( int index ) -> void
{
    if( index < 0 || index >= 2 ) {
        return;
    }
    pane_state &pane = g_panes[index];
    const slash_snapshot &snap = g_snaps[index];
    if( !snap.available ) {
        pane.visible.clear();
        ui2::list::reset_view( pane.viewport );
        return;
    }
    const ui2::list::view_query query{
        .keep = [&snap, &pane]( std::size_t i ) {
            return slash_row_matches( snap.rows[i], pane.filter );
        },
        .key_of = [&snap]( std::size_t i ) {
            return slash_sort_key( snap.rows[i] );
        },
        .order = pane.sort,
        .parent_of = [&snap]( std::size_t i ) {
            return snap.rows[i].parent_index;
        },
    };
    pane.visible = ui2::list::view_indices( snap.rows.size(), query );
    ui2::list::clamp_view( pane.viewport, pane.visible.size() );
}

auto context_from_state() -> ui2::slash::keybar_context
{
    ui2::slash::keybar_context context;
    context.left_has_rows = g_snaps[0].available && !g_panes[0].visible.empty();
    context.right_has_rows = g_snaps[1].available && !g_panes[1].visible.empty();
    context.left_has_checked = g_snaps[0].available && !g_panes[0].checked.empty();
    context.right_has_checked = g_snaps[1].available && !g_panes[1].checked.empty();
    const int active_pane = list_pane_for_slot( g_focus );
    context.active_pane_has_rows = active_pane == 0 ? context.left_has_rows : context.right_has_rows;
    context.filter_focused = is_filter_slot( g_focus );
    context.help_open = help_layer_open();
    context.menu_open = context_menu_active();
    context.focus = g_focus;
    return context;
}

auto ensure_focus_valid() -> void
{
    const ui2::slash::keybar_context context = context_from_state();
    if( !ui2::slash::focus_enabled( g_focus, context ) ) {
        g_focus = ui2::slash::focus_enabled( g_last_list_focus, context ) ?
                  g_last_list_focus : ui2::slash::focus_slot::left_list;
        g_focus_sync = true;
    }
}

auto sync_state() -> void
{
    if( g == nullptr ) {
        return;
    }
    avatar &you = get_avatar();
    for( int i = 0; i < 2; ++i ) {
        g_snaps[i] = build_slash_snapshot( you, g_panes[i].source );
        g_pane_available[i] = g_snaps[i].available;
        prune_checks( g_panes[i], g_snaps[i] );
        rebuild_pane_visible( i );
    }
    ensure_focus_valid();
}

auto bar_action_for( const ui2::slash::key_entry &entry,
                     const ui2::slash::keybar_context &context ) -> std::string
{
    if( entry.id == ui2::slash::key_id::dismiss ) {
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
    if( entry.id == ui2::slash::key_id::activate_focus && context.menu_open ) {
        return _( "确认菜单项" );
    }
    return entry.bar_action;
}

auto draw_key_table( const ImVec2 &display ) -> void
{
    const std::string help_title = std::string( "键位表" ) + "##slash";
    if( g_help_open && g_help_open_requested ) {
        g_help_popup_id = ImGui::GetCurrentWindow()->GetID( help_title.c_str() );
        ImGui::OpenPopup( help_title.c_str() );
        g_help_open_requested = false;
    }
    if( help_layer_open() ) {
        const ui2::layout::panel_placement key_table_placement = ui2::layout::centered_panel_placement( {
            .display = display,
            .size = ui2::layout::key_table_size( display, ImGui::GetStyle().FontScaleMain ),
            .top = ui2::shell::workspace_top(),
        } );
        ImGui::SetNextWindowPos( key_table_placement.pos, ImGuiCond_Always );
        ImGui::SetNextWindowSize( key_table_placement.size, ImGuiCond_Always );
        if( ImGui::BeginPopupModal( help_title.c_str(), nullptr,
                                    ImGuiWindowFlags_NoSavedSettings ) ) {
            ImGui::TextDisabled( "%s", "键位表 · Esc 关闭，不离开高级整理面板" );
            const std::pair<ui2::slash::key_group, const char *> groups[] = {
                { ui2::slash::key_group::nav, "导航" },
                { ui2::slash::key_group::list, "列表与焦点" },
                { ui2::slash::key_group::panel, "面板" },
            };
            if( ImGui::BeginChild( "##slash_keytable",
                                   ImVec2( 0.0f, -ui2::layout::key_table_footer_height( 1, 1 ) ),
                                   false ) ) {
                for( const auto &[group, title] : groups ) {
                    ImGui::Spacing();
                    ImGui::SeparatorText( title );
                    for( const ui2::slash::key_entry &entry : ui2::slash::key_table_entries() ) {
                        if( entry.id != ui2::slash::key_id::all_bindings && entry.group == group ) {
                            ImGui::Text( "%s —— %s", entry.label.c_str(), entry.action.c_str() );
                        }
                    }
                }
            }
            ImGui::EndChild();
            ImGui::Separator();
            ImGui::TextDisabled( "%s", "关闭后选中行、勾选与滚动位置保持不变。" );
            const ui2::slash::key_entry footer = ui2::slash::key_table_all_bindings();
            const std::string footer_button =
                std::string( footer.action ) + "##slash_all_bindings";
            if( ImGui::Button( footer_button.c_str() ) ) {
                ui2::slash::activate_key_table_all_bindings();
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

void draw_pane( int index, const slash_snapshot &snap, bool focus_sync_frame )
{
    pane_state &pane = g_panes[index];
    avatar &you = get_avatar();
    const bool menu_active = context_menu_active();
    const ui2::slash::focus_slot filter_slot = index == 0 ? ui2::slash::focus_slot::left_filter
                                               : ui2::slash::focus_slot::right_filter;
    const ui2::slash::focus_slot list_slot = index == 0 ? ui2::slash::focus_slot::left_list
                                             : ui2::slash::focus_slot::right_list;
    g_last_render.stats[index] = {};
    ImGui::PushID( index );
    if( ImGui::BeginChild( "pane", ImVec2( 0.0f, 0.0f ), true, ImGuiWindowFlags_NoNavInputs ) ) {
        {
            const ImVec2 pos = ImGui::GetWindowPos();
            const ImVec2 win = ImGui::GetWindowSize();
            const ui2::slash::layout_rect pane_rect{
                .x = pos.x, .y = pos.y, .width = win.x, .height = win.y
            };
            if( index == 0 ) {
                g_layout.left_pane = pane_rect;
            } else {
                g_layout.right_pane = pane_rect;
            }
        }
        // ---- source selector -------------------------------------------------
        const auto *pane_title = index == 0 ? "左栏" : "右栏";
        ImGui::TextColored( ImVec4( 0.55f, 0.82f, 1.0f, 1.0f ), "%s", pane_title );
        ImGui::SameLine();
        const ImGuiStyle &style = ImGui::GetStyle();
        const bool show_offset = pane.source.kind == slash_source_kind::ground ||
                                 pane.source.kind == slash_source_kind::vehicle;
        const float offset_width = show_offset ? 82.0f : 0.0f;
        const float sort_width = 86.0f;
        const float spacing_x = style.ItemSpacing.x;
        const float trailing = sort_width + spacing_x +
                               ( show_offset ? offset_width + spacing_x : 0.0f );
        const float kind_width = std::clamp(
                                     ImGui::GetContentRegionAvail().x - trailing,
                                     110.0f, 260.0f );
        ImGui::SetNextItemWidth( kind_width );
        const std::string kind_label = pane_source_label( pane.source );
        const std::vector<ui2::gear::container_target> targets =
            ui2::gear::container_targets( you );
        struct container_option {
            const ui2::gear::container_target *target = nullptr;
            std::optional<slash_container_ref> ref;
        };
        std::vector<container_option> options;
        options.reserve( targets.size() );
        for( const ui2::gear::container_target &target : targets ) {
            if( target.ptr != nullptr ) {
                options.push_back( { .target = &target,
                                     .ref = slash_container_ref_of( you, *target.ptr ) } );
            }
        }
        if( ImGui::BeginCombo( "##source_kind", kind_label.c_str() ) ) {
            const std::pair<slash_source_kind, const char *> kinds[] = {
                { slash_source_kind::inventory, "背包" },
                { slash_source_kind::ground, "地面" },
                { slash_source_kind::vehicle, "载具货舱" },
                { slash_source_kind::all_around, "全部周围" },
                { slash_source_kind::dragged_vehicle, "Grabbed Vehicle（GR）" },
            };
            for( const auto &[kind, label] : kinds ) {
                if( ImGui::Selectable( label, pane.source.kind == kind ) && !menu_active ) {
                    pane.source.kind = kind;
                    pane.checked.clear();
                    ui2::list::reset_view( pane.viewport );
                }
            }
            // Container sources are listed directly instead of adding a second
            // combo: selecting the source and the container is one decision.
            ImGui::Separator();
            if( options.empty() ) {
                ImGui::TextDisabled( "（身上没有可用容器）" );
            }
            int menu_index = 0;
            for( const container_option &option : options ) {
                const std::optional<slash_container_ref> &ref = option.ref;
                const bool selected = ref && pane.source.kind == slash_source_kind::container &&
                                      slash_same_container( pane.source.container, *ref );
                char label[384];
                std::snprintf( label, sizeof( label ), "容器：%s##container_menu%d",
                               option.target->path.c_str(), menu_index++ );
                if( !ref ) {
                    ImGui::BeginDisabled();
                }
                if( ImGui::Selectable( label, selected ) && ref && !menu_active ) {
                    pane.source.kind = slash_source_kind::container;
                    pane.source.container = *ref;
                    pane.checked.clear();
                    ui2::list::reset_view( pane.viewport );
                }
                if( !ref ) {
                    ImGui::EndDisabled();
                }
            }
            ImGui::EndCombo();
        }
        if( pane.source.kind == slash_source_kind::ground ||
            pane.source.kind == slash_source_kind::vehicle ) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth( 82.0f );
            const int offset_index = offset_index_of( pane.source.offset );
            if( ImGui::BeginCombo( "##source_offset",
                                   aim_move_targets()[static_cast<std::size_t>( offset_index )].label ) ) {
                for( int i = 0; i < static_cast<int>( aim_move_targets().size() ); ++i ) {
                    if( ImGui::Selectable( aim_move_targets()[static_cast<std::size_t>( i )].label,
                                           offset_index == i ) && !menu_active ) {
                        pane.source.offset = aim_move_targets()[static_cast<std::size_t>( i )].offset;
                        pane.checked.clear();
                        ui2::list::reset_view( pane.viewport );
                    }
                }
                ImGui::EndCombo();
            }
        }

        ImGui::SameLine();
        ImGui::SetNextItemWidth( 86.0f );
        const char *sort_labels[] = { "名称", "重量", "体积", "数量" };
        int sort_index = static_cast<int>( pane.sort );
        if( ImGui::BeginCombo( "##sort", sort_labels[sort_index] ) ) {
            for( int i = 0; i < 4; ++i ) {
                if( ImGui::Selectable( sort_labels[i], sort_index == i ) && !menu_active ) {
                    pane.sort = static_cast<ui2::list::sort_order>( i );
                    ui2::list::reset_view( pane.viewport );
                }
            }
            ImGui::EndCombo();
        }

        ImGui::SetNextItemWidth( -1.0f );
        ImGui::BeginDisabled( menu_active );
        if( focus_sync_frame && g_focus == filter_slot && !menu_active ) {
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::InputTextWithHint( "##filter", "过滤名称…", pane.filter, IM_ARRAYSIZE( pane.filter ) );
        if( ImGui::IsItemActivated() && !menu_active ) {
            g_focus = filter_slot;
        }
        ImGui::EndDisabled();
        draw_focus_ring( g_focus == filter_slot );
        if( index == 0 ) {
            g_layout.left_filter = rect_from_last_item();
        } else {
            g_layout.right_filter = rect_from_last_item();
        }
        if( std::string( pane.filter ) != pane.last_filter ) {
            prune_checks( pane, snap );
            rebuild_pane_visible( index );
        }

        // One-click container picks: selecting the source and the container is
        // the first step of `put into container`, so it must cost one click.
        // The row wraps instead of growing a second selector, and nested
        // containers are included so every container keeps the same cost.
        const bool any_container = std::ranges::any_of( options, []( const container_option &option ) {
            return option.ref.has_value();
        } );
        if( any_container ) {
            ImGui::TextDisabled( "容器快捷：" );
            const float available_width = ImGui::GetContentRegionAvail().x;
            float used_width = 0.0f;
            int shown = 0;
            for( const container_option &option : options ) {
                if( !option.ref ) {
                    continue;
                }
                char label[320];
                std::snprintf( label, sizeof( label ), "%s##quick_container%d",
                               option.target->path.c_str(), shown++ );
                const float button_width = ImGui::CalcTextSize( option.target->path.c_str() ).x +
                                           ImGui::GetStyle().FramePadding.x * 2.0f +
                                           ImGui::GetStyle().ItemSpacing.x;
                if( used_width > 0.0f && used_width + button_width > available_width ) {
                    used_width = 0.0f;
                } else {
                    ImGui::SameLine();
                }
                if( ImGui::SmallButton( label ) && !menu_active ) {
                    pane.source.kind = slash_source_kind::container;
                    pane.source.container = *option.ref;
                    pane.checked.clear();
                    ui2::list::reset_view( pane.viewport );
                }
                used_width += button_width;
            }
        }

        if( !snap.available ) {
            ImGui::TextColored( ImVec4( 0.95f, 0.55f, 0.35f, 1.0f ), "%s",
                                snap.problem.empty() ? "来源不可用" : snap.problem.c_str() );
            ImGui::EndChild();
            ImGui::PopID();
            return;
        }

        units::mass checked_weight = 0_gram;
        units::volume checked_volume = 0_ml;
        const int checked_rows = checked_totals( pane, snap, checked_weight, checked_volume );
        char summary_buffer[192];
        std::snprintf( summary_buffer, sizeof( summary_buffer ),
                       "共 %d 项 ｜ %.2f kg ｜ %.2f L ｜ 勾选 %d 行",
                       static_cast<int>( snap.rows.size() ), to_kg( snap.total_weight ),
                       to_l( snap.total_volume ), checked_rows );
        char estimate_buffer[128] = {};
        if( checked_rows > 0 ) {
            std::snprintf( estimate_buffer, sizeof( estimate_buffer ), "预估 %.2f kg / %.2f L",
                           to_kg( checked_weight ), to_l( checked_volume ) );
        }
        const float stats_width = ImGui::GetContentRegionAvail().x;
        const ui2::slash::stats_layout stats = ui2::slash::layout_stats_lines( {
            .summary = summary_buffer,
            .estimate = estimate_buffer,
            .max_width = stats_width,
            .gap = ImGui::GetStyle().ItemSpacing.x,
            .measure = &measure_imgui_text,
        } );
        for( const ui2::list::text_line &line : stats.summary_lines ) {
            ImGui::TextDisabled( "%s", line.text.c_str() );
        }
        const ImVec4 estimate_color( 0.55f, 0.85f, 0.55f, 1.0f );
        if( !stats.estimate_lines.empty() ) {
            if( stats.estimate_inline ) {
                ImGui::SameLine();
                ImGui::TextColored( estimate_color, "%s",
                                    stats.estimate_lines.front().text.c_str() );
            } else {
                for( const ui2::list::text_line &line : stats.estimate_lines ) {
                    ImGui::TextColored( estimate_color, "%s", line.text.c_str() );
                }
            }
        }
        ui2::slash::debug_render_state::pane_stats &captured = g_last_render.stats[index];
        captured.summary = summary_buffer;
        captured.estimate = estimate_buffer;
        captured.estimate_inline = stats.estimate_inline;
        captured.available_width = stats_width;
        for( const ui2::list::text_line &line : stats.summary_lines ) {
            captured.summary_lines.push_back( line.text );
        }
        for( const ui2::list::text_line &line : stats.estimate_lines ) {
            captured.estimate_lines.push_back( line.text );
        }
        captured.max_line_width = joined_line_width( stats.summary_lines );
        if( stats.estimate_inline ) {
            captured.max_line_width += ImGui::GetStyle().ItemSpacing.x +
                                       joined_line_width( stats.estimate_lines );
        } else {
            captured.max_line_width = std::max( captured.max_line_width,
                                                joined_line_width( stats.estimate_lines ) );
        }

        ImGui::Separator();
        const ImGuiWindowFlags list_flags = ImGuiWindowFlags_NoNavInputs |
                                            ( menu_active ? ImGuiWindowFlags_NoScrollWithMouse : 0 );
        if( pane.restore_scroll ) {
            ImGui::SetNextWindowScroll( ImVec2( 0.0f, pane.restore_scroll_y ) );
            pane.restore_scroll = false;
        }
        if( ImGui::BeginChild( "list", ImVec2( 0.0f, 0.0f ), true, list_flags ) ) {
            const ImVec2 list_pos = ImGui::GetWindowPos();
            const ImVec2 list_size = ImGui::GetWindowSize();
            const ui2::slash::layout_rect list_rect{
                .x = list_pos.x, .y = list_pos.y, .width = list_size.x, .height = list_size.y
            };
            if( index == 0 ) {
                g_layout.left_list = list_rect;
            } else {
                g_layout.right_list = list_rect;
            }
            const std::vector<int> &visible = pane.visible;
            if( visible.empty() ) {
                ImGui::Dummy( ImVec2( 0.0f, 24.0f ) );
                ImGui::TextDisabled( snap.rows.empty() ? "（此位置没有物品）" : "（没有匹配的物品）" );
                if( g_focus == list_slot ) {
                    draw_focus_rect( ImVec2( list_pos.x + 2.0f, list_pos.y + 2.0f ),
                                     ImVec2( list_pos.x + list_size.x - 2.0f,
                                             list_pos.y + list_size.y - 2.0f ) );
                }
            } else {
                const float row_height = std::max( 1.0f, ImGui::GetFrameHeightWithSpacing() );
                const float footer_height = ImGui::GetFrameHeightWithSpacing();
                pane.viewport.maxitems = std::max(
                    1, static_cast<int>( ( ImGui::GetContentRegionAvail().y - footer_height ) /
                                         row_height ) );
                ui2::list::clamp_view( pane.viewport, visible.size() );
                const int page = std::max( 1, pane.viewport.maxitems );
                const int pages = ( static_cast<int>( visible.size() ) + page - 1 ) / page;
                const int current_page = pane.viewport.start / page + 1;
                if( ImGui::SmallButton( "上页##slash_prev" ) && !menu_active ) {
                    pane.viewport.prev_page( visible.size() );
                    g_focus = list_slot;
                    g_last_list_focus = list_slot;
                }
                ImGui::SameLine();
                ImGui::TextDisabled( "第 %d / %d 页 · %d 行", current_page, pages,
                                     static_cast<int>( visible.size() ) );
                ImGui::SameLine();
                if( ImGui::SmallButton( "下页##slash_next" ) && !menu_active ) {
                    pane.viewport.next_page( visible.size() );
                    g_focus = list_slot;
                    g_last_list_focus = list_slot;
                }

                const float list_width = ImGui::GetContentRegionAvail().x;
                std::string last_category;
                const int start = pane.viewport.start;
                const int limit = pane.viewport.visible_end( visible.size() );
                for( int display = start; display < limit; ++display ) {
                    const int snapshot_index = ui2::list::true_index( visible, display );
                    if( snapshot_index < 0 ) {
                        continue;
                    }
                    const slash_row &row = snap.rows[static_cast<std::size_t>( snapshot_index )];
                    if( pane.sort == ui2::list::sort_order::name && row.depth == 0 &&
                        row.category_name != last_category ) {
                        last_category = row.category_name;
                        ImGui::Spacing();
                        ImGui::TextDisabled( "▸ %s", last_category.c_str() );
                    }
                    const std::string key = slash_row_key( row );
                    const bool checked = is_checked( pane, key );
                    const bool has_parent = row.depth > 0;
                    auto parent_picked = false;
                    auto parent_all_children_picked = false;
                    if( has_parent && row.parent_index >= 0 &&
                        row.parent_index < static_cast<int>( snap.rows.size() ) ) {
                        const slash_row &parent =
                            snap.rows[static_cast<std::size_t>( row.parent_index )];
                        parent_picked = is_checked( pane, slash_row_key( parent ) );
                        parent_all_children_picked = parent_picked;
                        for( const slash_row &candidate : snap.rows ) {
                            if( candidate.parent_index == row.parent_index &&
                                !is_checked( pane, slash_row_key( candidate ) ) ) {
                                parent_all_children_picked = false;
                                break;
                            }
                        }
                    }
                    const bool focused = display == pane.viewport.selected;
                    std::string display_name =
                        std::string( static_cast<std::size_t>( std::max( 0, row.depth ) ) * 2, ' ' ) +
                        remove_color_tags( row.name );
                    char suffix[192];
                    std::snprintf( suffix, sizeof( suffix ), " ×%d ｜ %.2f kg ｜ %.2f L",
                                   row.count, to_kg( row.weight ), to_l( row.volume ) );
                    std::string detail = suffix;
                    if( !row.origin_label.empty() ) {
                        detail += "  [" + row.origin_label + "]";
                    }
                    const ui2::list::row_cells cells{
                        .letter = ui2::list::letter_cell( " " ),
                        .parent_marker = ui2::list::parent_marker( has_parent ),
                        .selection_mark = ui2::list::selection_mark( checked, false ),
                        .name = std::move( display_name ),
                        .suffix = std::move( detail ),
                    };
                    const ui2::list::row_colors colors = ui2::list::colors_for(
                        focused, row.color, has_parent, parent_picked,
                        parent_all_children_picked, checked );
                    const ui2::list::row_event event = ui2::list::draw_row(
                        display, list_width, focused, cells, colors );
                    if( focused && g_focus == list_slot ) {
                        draw_focus_ring( true );
                    }
                    if( focused && pane.scroll_to_selection ) {
                        ImGui::SetScrollHereY( 0.5f );
                        pane.scroll_to_selection = false;
                    }
                    const ui2::slash::context_menu_rect row_rect = rect_from_imvec(
                                ImGui::GetItemRectMin(), ImGui::GetItemRectMax() );
                    auto row_right_clicked = ImGui::IsItemClicked( ImGuiMouseButton_Right );
                    const ImVec2 clip_min = ImGui::GetWindowDrawList()->GetClipRectMin();
                    const ImVec2 clip_max = ImGui::GetWindowDrawList()->GetClipRectMax();
                    const ui2::slash::context_menu_rect clipped = clip_rect_to(
                                row_rect, clip_min, clip_max );
                    const bool rect_visible = clipped.x1 > clipped.x0 &&
                                              clipped.y1 > clipped.y0;
                    if( rect_visible ) {
                        g_row_rects.push_back( {
                            .pane = index,
                            .display_row = display,
                            .snapshot_index = snapshot_index,
                            .key = key,
                            .rect = clipped,
                        } );
                    }
                    if( !row_right_clicked && rect_visible && !menu_active &&
                        ImGui::IsWindowHovered( ImGuiHoveredFlags_AllowWhenBlockedByActiveItem ) &&
                        ImGui::IsMouseClicked( ImGuiMouseButton_Right ) ) {
                        const ImVec2 mouse = ImGui::GetIO().MousePos;
                        if( mouse.x >= clipped.x0 && mouse.x <= clipped.x1 &&
                            mouse.y >= clipped.y0 && mouse.y <= clipped.y1 ) {
                            row_right_clicked = true;
                        }
                    }
                    const ui2::slash::row_action_query row_query =
                        make_row_action_query( index, key );
                    const std::vector<ui2::slash::row_action_item> row_actions =
                        ui2::slash::context_menu_row_actions( row_query );
                    if( display == pane.viewport.selected ) {
                        g_inline_row_action_query = row_query;
                        g_inline_row_actions = row_actions;
                    }
                    if( !menu_active ) {
                        if( event.clicked ) {
                            pane.viewport.selected = display;
                            g_focus = list_slot;
                            g_last_list_focus = list_slot;
                            ui2::slash::activate_row_action(
                                row_query, ui2::slash::row_action_id::toggle_checked );
                        } else if( event.hovered ) {
                            pane.viewport.selected = display;
                        }
                        if( row_right_clicked ) {
                            // Right click selects the row without toggling its
                            // check, then opens the shared-catalog menu at the
                            // pointer.
                            pane.viewport.selected = display;
                            g_focus = list_slot;
                            g_last_list_focus = list_slot;
                            g_context_menu_query = row_query;
                            g_inline_row_action_query = row_query;
                            g_inline_row_actions = row_actions;
                            g_context_menu_pos = ImGui::GetIO().MousePos;
                            g_context_menu_last_size = ImVec2( 0.0f, 0.0f );
                            g_context_menu_requested = true;
                            g_context_menu_close_requested = false;
                            g_context_menu_cursor = -1;
                        }
                    }
                }
            }
        }
        pane.scroll_y = ImGui::GetScrollY();
        ImGui::EndChild();
    }
    ImGui::EndChild();
    ImGui::PopID();
}

} // namespace

namespace ui2
{
namespace slash
{

auto is_open() -> bool
{
    return g_open;
}

void toggle()
{
    set_open( !g_open );
}

void set_open( bool open )
{
    const bool was_open = g_open;
    if( open && !g_started ) {
        load_start_sources();
        g_started = true;
    }
    g_open = open;
    if( !open ) {
        g_legacy_pending = false;
        clear_context_menu();
        clear_layer_state();
    } else if( !was_open ) {
        g_focus = focus_slot::left_list;
        g_last_list_focus = focus_slot::left_list;
        g_focus_sync = true;
    }
}

void request_legacy_fallback()
{
    g_legacy_pending = true;
}

bool has_deferred_action()
{
    return ui2::all_bindings::is_pending() || g_legacy_pending;
}

bool take_deferred_action()
{
    if( ui2::all_bindings::is_pending() ) {
        ui2::all_bindings::take();
        return true;
    }
    if( !g_legacy_pending ) {
        return false;
    }
    g_legacy_pending = false;
    // Keep this panel open across the legacy screen. legacy_popup_scope hides
    // the overlay for the duration of the old UI and restores it afterwards, so
    // Esc in the old UI comes back to a usable dual pane instead of the map.
    cata_imgui::legacy_popup_scope imgui_gate;
    if( g_legacy_opener != nullptr ) {
        g_legacy_opener();
    } else {
        create_advanced_inv();
    }
    // The native screen may have moved or split stacks, so the dual-pane
    // selection can no longer be trusted when we come back.
    clear_return_state();
    return true;
}

void set_legacy_opener_for_test( legacy_opener opener )
{
    g_legacy_opener = opener;
}

auto debug_state_for_test() -> debug_state
{
    return { .checked = { g_panes[0].checked, g_panes[1].checked },
             .status = g_status, .status_error = g_status_error,
             .viewport = { g_panes[0].viewport, g_panes[1].viewport },
             .scroll_y = { g_panes[0].scroll_y, g_panes[1].scroll_y } };
}

void set_debug_checked_for_test( int pane, std::vector<std::string> keys )
{
    if( pane >= 0 && pane < 2 ) {
        g_panes[pane].checked = std::move( keys );
    }
}

void set_debug_viewport_for_test( int pane, ui2::list::viewport viewport )
{
    if( pane >= 0 && pane < 2 ) {
        g_panes[pane].viewport = viewport;
    }
}

void set_debug_scroll_for_test( int pane, float scroll_y )
{
    if( pane >= 0 && pane < 2 ) {
        g_panes[pane].scroll_y = scroll_y;
        g_panes[pane].restore_scroll = true;
        g_panes[pane].restore_scroll_y = scroll_y;
    }
}

void set_debug_status_for_test( std::string status, bool error )
{
    g_status = std::move( status );
    g_status_error = error;
}

void debug_page_for_test( int pane, bool next, int total )
{
    if( pane < 0 || pane >= 2 || total < 0 ) {
        return;
    }
    if( next ) {
        g_panes[pane].viewport.next_page( static_cast<std::size_t>( total ) );
    } else {
        g_panes[pane].viewport.prev_page( static_cast<std::size_t>( total ) );
    }
}

auto layout_stats_lines( const stats_layout_options &opts ) -> stats_layout
{
    stats_layout layout;
    const ui2::list::text_measure &measure = opts.measure;
    if( opts.estimate.empty() ) {
        layout.summary_lines = ui2::list::wrap_text_lines( opts.summary, opts.max_width, measure );
        return layout;
    }
    const float summary_width = measure ? measure( opts.summary ) : 0.0f;
    const float estimate_width = measure ? measure( opts.estimate ) : 0.0f;
    if( summary_width + opts.gap + estimate_width <= opts.max_width ) {
        layout.estimate_inline = true;
        layout.summary_lines.push_back( { .text = opts.summary, .width = summary_width } );
        layout.estimate_lines.push_back( { .text = opts.estimate, .width = estimate_width } );
        return layout;
    }
    layout.summary_lines = ui2::list::wrap_text_lines( opts.summary, opts.max_width, measure );
    layout.estimate_lines = ui2::list::wrap_text_lines( opts.estimate, opts.max_width, measure );
    return layout;
}

auto debug_last_render_for_test() -> debug_render_state
{
    return g_last_render;
}

void reset_session()
{
    g_open = false;
    g_started = false;
    g_legacy_pending = false;
    g_legacy_opener = nullptr;
    g_status_error = false;
    g_status = "勾选两栏物品后执行搬运；Esc 返回地图。";
    g_pane_available[0] = false;
    g_pane_available[1] = false;
    g_snaps[0] = {};
    g_snaps[1] = {};
    reset_panes();
    g_last_render = {};
    g_layout = {};
    g_focus = focus_slot::left_list;
    g_last_list_focus = focus_slot::left_list;
    g_inline_row_actions.clear();
    g_inline_row_action_query = {};
    clear_context_menu();
    clear_layer_state();
}

auto context_menu_row_actions( const row_action_query &query ) ->
std::vector<row_action_item>
{
    std::vector<row_action_item> items;
    const bool has_row = query.pane >= 0 && query.pane < 2 && !query.key.empty();
    items.push_back( {
        .id = row_action_id::toggle_checked,
        .action_id = "toggle_checked",
        .label = query.checked ? "取消勾选" : "勾选",
        .enabled = has_row,
        .reason = has_row ? std::string() : std::string( "没有选中物品" ),
    } );
    items.push_back( {
        .id = row_action_id::move_to_other,
        .action_id = "move_to_other",
        .label = "移送到对侧栏",
        .enabled = has_row && query.destination_available,
        .reason = !has_row ? std::string( "没有选中物品" ) :
                  ( query.destination_available ? std::string() :
                    ( query.destination_problem.empty() ? std::string( "对侧来源不可用" ) :
                      query.destination_problem ) ),
    } );
    return items;
}

auto activate_row_action( const row_action_query &query, row_action_id id ) -> bool
{
    if( query.pane < 0 || query.pane >= 2 || query.key.empty() ) {
        return false;
    }
    switch( id ) {
        case row_action_id::toggle_checked:
            toggle_checked( g_panes[query.pane], query.key );
            return true;
        case row_action_id::move_to_other:
            if( !query.destination_available ) {
                return false;
            }
            execute_row_move( query.pane, query.key );
            return true;
    }
    return false;
}

auto row_rects_for_test() -> const std::vector<slash_row_rect>& // *NOPAD*
{
    return g_row_rects;
}

auto context_menu_state_for_test() -> const slash_context_menu_state& // *NOPAD*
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

namespace
{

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
    for( auto index = 0; index < static_cast<int>( items.size() ); ++index ) {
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

auto context_menu_activate_cursor( const row_action_query &query,
                                   const std::vector<row_action_item> &items ) -> void
{
    const auto cursor = g_context_menu_cursor;
    if( !context_menu_entry_enabled( items, cursor ) ) {
        return;
    }
    if( cursor == static_cast<int>( items.size() ) ) {
        g_context_menu_close_requested = true;
        return;
    }
    activate_row_action( query, items[static_cast<std::size_t>( cursor )].id );
    g_context_menu_close_requested = true;
}

} // namespace

auto layout_rect::valid() const -> bool
{
    return width > 0.0f && height > 0.0f;
}

auto layout_rect::intersects( const layout_rect &other ) const -> bool
{
    if( !valid() || !other.valid() ) {
        return false;
    }
    constexpr float eps = 0.5f;
    return x + width > other.x + eps && other.x + other.width > x + eps &&
           y + height > other.y + eps && other.y + other.height > y + eps;
}

auto last_layout() -> panel_layout
{
    return g_layout;
}

auto set_filter_for_test( int pane, const std::string &query ) -> void
{
    if( pane < 0 || pane >= 2 ) {
        return;
    }
    std::snprintf( g_panes[pane].filter, sizeof( g_panes[pane].filter ), "%s", query.c_str() );
    if( g_open ) {
        sync_state();
    }
}

auto filter_text_for_test( int pane ) -> std::string
{
    if( pane < 0 || pane >= 2 ) {
        return {};
    }
    return g_panes[pane].filter;
}

auto key_catalog() -> std::vector<key_entry>
{
    std::vector<key_entry> keys;
    keys.reserve( 15 );

    keys.push_back( { .id = key_id::nav_up, .group = key_group::nav,
                      .label = "↑", .action = _( "选择上一行物品" ),
                      .bar_action = _( "上移" ), .sdl_key = SDLK_UP } );
    keys.push_back( { .id = key_id::nav_down, .group = key_group::nav,
                      .label = "↓", .action = _( "选择下一行物品" ),
                      .bar_action = _( "下移" ), .sdl_key = SDLK_DOWN } );
    keys.push_back( { .id = key_id::page_prev, .group = key_group::nav,
                      .label = "PgUp", .action = _( "上一页物品" ),
                      .bar_action = _( "上页" ), .sdl_key = SDLK_PAGEUP } );
    keys.push_back( { .id = key_id::page_next, .group = key_group::nav,
                      .label = "PgDn", .action = _( "下一页物品" ),
                      .bar_action = _( "下页" ), .sdl_key = SDLK_PAGEDOWN } );
    keys.push_back( { .id = key_id::first_row, .group = key_group::nav,
                      .label = "Home", .action = _( "跳到首项物品" ),
                      .bar_action = _( "首项" ), .sdl_key = SDLK_HOME } );
    keys.push_back( { .id = key_id::last_row, .group = key_group::nav,
                      .label = "End", .action = _( "跳到末项物品" ),
                      .bar_action = _( "末项" ), .sdl_key = SDLK_END } );
    keys.push_back( { .id = key_id::pane_left, .group = key_group::nav,
                      .label = "←", .action = _( "切换到左栏列表" ),
                      .bar_action = _( "左栏" ), .sdl_key = SDLK_LEFT } );
    keys.push_back( { .id = key_id::pane_right, .group = key_group::nav,
                      .label = "→", .action = _( "切换到右栏列表" ),
                      .bar_action = _( "右栏" ), .sdl_key = SDLK_RIGHT } );

    keys.push_back( { .id = key_id::toggle_check, .group = key_group::list,
                      .label = "Space", .action = _( "勾选或取消勾选当前物品" ),
                      .bar_action = _( "勾选" ), .sdl_key = SDLK_SPACE } );
    keys.push_back( { .id = key_id::focus_next, .group = key_group::list,
                      .label = "Tab / Shift+Tab",
                      .action = _( "切换焦点（旧版界面→左过滤→左栏→右过滤→右栏→搬运按钮）" ),
                      .bar_action = _( "切焦点" ), .sdl_key = SDLK_TAB } );
    keys.push_back( { .id = key_id::activate_focus, .group = key_group::list,
                      .label = "Enter / Space",
                      .action = _( "激活当前焦点按钮（搬运 / 旧版界面）" ),
                      .bar_action = _( "激活" ), .sdl_key = SDLK_RETURN } );

    keys.push_back( { .id = key_id::help_keys, .group = key_group::panel,
                      .label = "F1", .action = _( "打开 / 关闭键位表" ),
                      .bar_action = _( "键位表" ), .sdl_key = SDLK_F1 } );
    keys.push_back( { .id = key_id::dismiss, .group = key_group::panel,
                      .label = "Esc", .action = _( "关闭右键菜单/键位表，或退出过滤/关闭面板" ),
                      .bar_action = _( "关闭/返回" ), .sdl_key = SDLK_ESCAPE } );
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
    if( context.menu_open ) {
        return id == key_id::nav_up || id == key_id::nav_down ||
               id == key_id::activate_focus;
    }
    if( context.help_open ) {
        return id == key_id::help_keys;
    }
    if( id == key_id::help_keys || id == key_id::focus_next ) {
        return true;
    }
    if( context.filter_focused ) {
        return false;
    }
    switch( id ) {
        case key_id::nav_up:
        case key_id::nav_down:
        case key_id::page_prev:
        case key_id::page_next:
        case key_id::first_row:
        case key_id::last_row:
        case key_id::toggle_check:
            return is_list_slot( context.focus ) && context.active_pane_has_rows;
        case key_id::pane_left:
            return context.focus == focus_slot::right_list;
        case key_id::pane_right:
            return context.focus == focus_slot::left_list;
        case key_id::activate_focus:
            return !is_list_slot( context.focus ) && !is_filter_slot( context.focus ) &&
                   focus_enabled( context.focus, context );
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
        case key_id::nav_up:
        case key_id::nav_down:
        case key_id::page_prev:
        case key_id::page_next:
        case key_id::first_row:
        case key_id::last_row:
        case key_id::pane_left:
        case key_id::pane_right:
        case key_id::toggle_check:
        case key_id::focus_next:
            return key_effect::changed;
        case key_id::activate_focus:
            return key_effect::activate;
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
    const key_group order[] = { key_group::nav, key_group::list, key_group::panel };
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
    if( context.filter_focused && !context.help_open && !context.menu_open ) {
        text = _( "输入过滤关键词…" );
    }
    for( const key_entry &entry : keybar_entries( context ) ) {
        if( !text.empty() ) {
            text += " · ";
        }
        const std::string label = ( entry.id == key_id::activate_focus && context.menu_open ) ?
                                  std::string( "Enter" ) : entry.label;
        text += label + " " + bar_action_for( entry, context );
    }
    return text;
}

auto keybar_context_now() -> keybar_context
{
    if( g_open ) {
        sync_state();
    }
    return context_from_state();
}

auto key_for_key( int sdl_key, bool /*shift*/, const keybar_context &context )
-> std::optional<key_id>
{
    if( sdl_key == SDLK_RETURN || sdl_key == SDLK_RETURN2 || sdl_key == SDLK_KP_ENTER ) {
        if( key_handles( key_id::activate_focus, context ) ) {
            return key_id::activate_focus;
        }
        return std::nullopt;
    }
    if( sdl_key == SDLK_SPACE ) {
        if( context.filter_focused || context.help_open || context.menu_open ) {
            return std::nullopt;
        }
        if( key_handles( key_id::toggle_check, context ) ) {
            return key_id::toggle_check;
        }
        if( key_handles( key_id::activate_focus, context ) ) {
            return key_id::activate_focus;
        }
        return std::nullopt;
    }
    for( const key_entry &entry : key_catalog() ) {
        if( entry.id == key_id::activate_focus || entry.id == key_id::toggle_check ) {
            continue;
        }
        if( entry.sdl_key != 0 && entry.sdl_key == sdl_key &&
            key_handles( entry.id, context ) ) {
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
    return g_help_open;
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

auto focus_order() -> std::vector<focus_slot>
{
    return {
        focus_slot::legacy,
        focus_slot::left_filter,
        focus_slot::left_list,
        focus_slot::right_filter,
        focus_slot::right_list,
        focus_slot::move_checked_lr,
        focus_slot::move_checked_rl,
        focus_slot::move_all_lr,
        focus_slot::move_all_rl,
    };
}

auto focus_enabled( focus_slot slot, const keybar_context &context ) -> bool
{
    switch( slot ) {
        case focus_slot::legacy:
        case focus_slot::left_filter:
        case focus_slot::left_list:
        case focus_slot::right_filter:
        case focus_slot::right_list:
            return true;
        case focus_slot::move_checked_lr:
            return context.left_has_checked;
        case focus_slot::move_checked_rl:
            return context.right_has_checked;
        case focus_slot::move_all_lr:
            return context.left_has_rows;
        case focus_slot::move_all_rl:
            return context.right_has_rows;
        default:
            return false;
    }
}

auto cycle_focus( focus_slot current, bool backwards, const keybar_context &context )
-> focus_slot
{
    const std::vector<focus_slot> order = focus_order();
    const int count = static_cast<int>( order.size() );
    int index = 0;
    for( int i = 0; i < count; ++i ) {
        if( order[static_cast<std::size_t>( i )] == current ) {
            index = i;
            break;
        }
    }
    for( int step = 0; step < count; ++step ) {
        index = ( index + ( backwards ? count - 1 : 1 ) ) % count;
        if( focus_enabled( order[static_cast<std::size_t>( index )], context ) ) {
            return order[static_cast<std::size_t>( index )];
        }
    }
    return current;
}

auto focused_slot() -> focus_slot
{
    return g_focus;
}

auto focus_ring_visible() -> bool
{
    return g_drawn_focus_ring;
}

auto active_pane_index() -> int
{
    return list_pane_for_slot( g_focus );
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
    if( is_filter_slot( g_focus ) || text_input ) {
        const focus_slot target_list =
            g_focus == focus_slot::right_filter ? focus_slot::right_list :
            ( g_focus == focus_slot::left_filter ? focus_slot::left_list : g_last_list_focus );
        g_focus = target_list;
        g_last_list_focus = target_list;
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
        // The row menu owns the keyboard while it is up: letters, panel action
        // keys and wheel input never reach the panel behind it. Only menu
        // navigation, menu confirm and a layered Escape are dispatched.
        g_context_menu_sdl_key_seen = true;
        const std::vector<row_action_item> items =
            context_menu_row_actions( g_context_menu_query );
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
    sync_state();
    const keybar_context context = context_from_state();
    const std::optional<key_id> mapped = key_for_key( sdl_key, shift, context );
    if( !mapped.has_value() ) {
        return false;
    }
    const key_id id = *mapped;
    if( !key_handles( id, context ) ) {
        return false;
    }
    const key_effect effect = key_dispatch_effect( id, context );
    if( effect == key_effect::none ) {
        return false;
    }
    switch( effect ) {
        case key_effect::help:
            if( g_help_open ) {
                g_help_open = false;
                g_help_open_requested = false;
                g_help_close_requested = true;
            } else {
                g_help_open = true;
                g_help_open_requested = true;
                g_help_close_requested = false;
            }
            return true;
        case key_effect::dismiss:
            if( handle_escape( context.filter_focused ) ) {
                return true;
            }
            if( !ui2::shell::handle_escape( false ) ) {
                ui2::shell::close_all();
            }
            return true;
        case key_effect::activate:
            switch( g_focus ) {
                case focus_slot::legacy:
                    request_legacy_fallback();
                    return true;
                case focus_slot::move_checked_lr:
                    if( context.left_has_checked ) {
                        execute_move( 0, false );
                        sync_state();
                        return true;
                    }
                    return false;
                case focus_slot::move_checked_rl:
                    if( context.right_has_checked ) {
                        execute_move( 1, false );
                        sync_state();
                        return true;
                    }
                    return false;
                case focus_slot::move_all_lr:
                    if( context.left_has_rows ) {
                        execute_move( 0, true );
                        sync_state();
                        return true;
                    }
                    return false;
                case focus_slot::move_all_rl:
                    if( context.right_has_rows ) {
                        execute_move( 1, true );
                        sync_state();
                        return true;
                    }
                    return false;
                default:
                    return false;
            }
        case key_effect::changed: {
            if( id == key_id::focus_next ) {
                g_focus = cycle_focus( g_focus, shift, context );
                if( is_list_slot( g_focus ) ) {
                    g_last_list_focus = g_focus;
                }
                g_focus_sync = true;
                return true;
            }
            if( id == key_id::pane_left ) {
                g_focus = focus_slot::left_list;
                g_last_list_focus = focus_slot::left_list;
                g_focus_sync = true;
                return true;
            }
            if( id == key_id::pane_right ) {
                g_focus = focus_slot::right_list;
                g_last_list_focus = focus_slot::right_list;
                g_focus_sync = true;
                return true;
            }
            const int pane_idx = list_pane_for_slot( g_focus );
            pane_state &pane = g_panes[pane_idx];
            const slash_snapshot &snap = g_snaps[pane_idx];
            if( pane.visible.empty() ) {
                return false;
            }
            switch( id ) {
                case key_id::nav_up:
                    pane.viewport.move_up( pane.visible.size() );
                    pane.scroll_to_selection = true;
                    return true;
                case key_id::nav_down:
                    pane.viewport.move_down( pane.visible.size() );
                    pane.scroll_to_selection = true;
                    return true;
                case key_id::page_prev:
                    pane.viewport.prev_page( pane.visible.size() );
                    pane.scroll_to_selection = true;
                    return true;
                case key_id::page_next:
                    pane.viewport.next_page( pane.visible.size() );
                    pane.scroll_to_selection = true;
                    return true;
                case key_id::first_row:
                    pane.viewport.focus( 0 );
                    pane.scroll_to_selection = true;
                    return true;
                case key_id::last_row:
                    pane.viewport.focus( static_cast<int>( pane.visible.size() ) - 1 );
                    pane.scroll_to_selection = true;
                    return true;
                case key_id::toggle_check: {
                    const int snapshot_index = ui2::list::true_index( pane.visible,
                                               pane.viewport.selected );
                    if( snapshot_index < 0 ||
                        snapshot_index >= static_cast<int>( snap.rows.size() ) ) {
                        return false;
                    }
                    const std::string key =
                        slash_row_key( snap.rows[static_cast<std::size_t>( snapshot_index )] );
                    return activate_row_action( make_row_action_query( pane_idx, key ),
                                                row_action_id::toggle_checked );
                }
                default:
                    return false;
            }
        }
        case key_effect::overlay:
            return true;
        case key_effect::none:
            return false;
    }
    return false;
}

auto handle_key_event( int sdl_key, bool shift, bool num_lock, bool repeat ) -> bool
{
    if( !g_open ) {
        return false;
    }
    if( context_menu_active() ) {
        return handle_key( sdl_key, shift, num_lock );
    }
    if( repeat && ( sdl_key == SDLK_F1 || sdl_key == SDLK_ESCAPE || sdl_key == SDLK_TAB ||
                    sdl_key == SDLK_SPACE || sdl_key == SDLK_RETURN ||
                    sdl_key == SDLK_RETURN2 || sdl_key == SDLK_KP_ENTER ) ) {
        sync_state();
        const keybar_context context = context_from_state();
        const std::optional<key_id> mapped = key_for_key( sdl_key, shift, context );
        return mapped.has_value() && key_handles( *mapped, context );
    }
    return handle_key( sdl_key, shift, num_lock );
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
        const std::string typed( text != nullptr ? text : "" );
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

void draw()
{
    if( !g_open ) {
        return;
    }

    if( ui2::all_bindings::take_reopen_request() ) {
        g_help_open = true;
        g_help_open_requested = true;
        g_help_close_requested = false;
    }

    g_row_rects.clear();
    const bool sdl_menu_key_this_frame = g_context_menu_sdl_key_seen;
    g_context_menu_sdl_key_seen = false;
    const bool menu_active = context_menu_active();

    sync_state();

    // Keep the window inside the drawable area on short displays (the 5b7a8d9
    // lesson): never compute a height/position that pushes the footer off-screen.
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const float width = std::max( 1.0f, std::min( 1180.0f, display.x - 48.0f ) );
    const float height = std::max( 1.0f, std::min( 720.0f, display.y - 48.0f ) );
    const float workspace_top = ui2::shell::workspace_top();
    const ImVec2 requested( width, height );
    const ui2::layout::panel_placement placement = ui2::layout::place_panel( {
        .display = display,
        .preferred_pos = ImVec2( std::max( 8.0f, ( display.x - width ) * 0.5f ),
                                 // Nudge up: the full-width fallback bar sits directly
                                 // under the title bar, and the old header row was clicked
                                 // around this height.
                                 std::max( 8.0f, ( display.y - height ) * 0.5f - 24.0f ) ),
        .preferred_size = requested,
        .top = workspace_top,
    } );
    ImGui::SetNextWindowPos( placement.pos, ImGuiCond_Always );
    ImGui::SetNextWindowSize( placement.size, ImGuiCond_Always );
    // The 24px upward nudge puts the full-width fallback bar under the old
    // click point without pushing the footer below the window.
    if( !ImGui::Begin( "高级整理（双栏）", &g_open, ImGuiWindowFlags_NoNavInputs ) ) {
        clear_context_menu();
        clear_layer_state();
        ImGui::End();
        return;
    }

    g_drawn_focus_ring = false;
    g_layout = {};
    {
        const ImVec2 win_pos = ImGui::GetWindowPos();
        const ImVec2 win_size = ImGui::GetWindowSize();
        g_layout.panel = {
            .x = win_pos.x, .y = win_pos.y, .width = win_size.x, .height = win_size.y
        };
    }

    const bool focus_sync_frame = begin_focus_frame();

    // Full-width top bar: the old 110px header button was easy to miss by a
    // few pixels (round 11), which made the fallback look dead even though the
    // deferred-action chain was wired.
    if( ImGui::Button( "旧版界面…（打开原生高级整理）", ImVec2( -1.0f, 34.0f ) ) &&
        !menu_active ) {
        g_focus = focus_slot::legacy;
        request_legacy_fallback();
    }
    if( ImGui::IsItemClicked() && !menu_active ) {
        g_focus = focus_slot::legacy;
    }
    draw_focus_ring( g_focus == focus_slot::legacy );
    g_layout.legacy_button = rect_from_last_item();

    ImGui::TextColored( ImVec4( 0.55f, 0.82f, 1.0f, 1.0f ), "高级整理" );
    ImGui::SameLine();
    ImGui::TextDisabled( "左：%s ｜ 右：%s", pane_source_label( g_panes[0].source ).c_str(),
                         pane_source_label( g_panes[1].source ).c_str() );
    ImGui::Separator();

    // Reserve the footer from the actual wrapped notice and keybar heights so
    // neither a rejected move's "物品留在原位" suffix nor the persistent keybar
    // falls below the window or past the right edge.
    const ImGuiStyle &style = ImGui::GetStyle();
    const float spacing_y = style.ItemSpacing.y;
    const float line_h = ImGui::GetTextLineHeightWithSpacing();
    const float status_width = std::max( 1.0f, ImGui::GetContentRegionAvail().x );
    const std::vector<ui2::list::text_line> status_lines =
        ui2::list::wrap_text_lines( g_status, status_width, &measure_imgui_text );
    const bool keybar_visible = get_option<bool>( "UI2_KEYBAR" );
    const keybar_context preview_context = context_from_state();
    const std::string keybar_preview = keybar_visible ? keybar_text( preview_context )
                                       : std::string();
    const std::vector<ui2::list::text_line> keybar_preview_lines = keybar_visible ?
            ui2::list::wrap_text_lines( keybar_preview, status_width, &measure_imgui_text ) :
            std::vector<ui2::list::text_line>{};
    const float keybar_reserve = keybar_visible ?
                                 ( 1.0f + spacing_y * 2.0f +
                                   std::max<float>( 1.0f,
                                           static_cast<float>( keybar_preview_lines.size() ) ) *
                                   line_h ) : 0.0f;
    const float footer_height = 1.0f + spacing_y * 2.0f +
                                ImGui::GetFrameHeight() + spacing_y +
                                std::max<float>( 1.0f,
                                        static_cast<float>( status_lines.size() ) ) * line_h +
                                keybar_reserve + spacing_y;
    g_last_render.status_lines.clear();
    for( const ui2::list::text_line &line : status_lines ) {
        g_last_render.status_lines.push_back( line.text );
    }
    g_last_render.status_max_line_width = joined_line_width( status_lines );
    g_last_render.status_available_width = status_width;
    g_last_render.footer_height = footer_height;
    const float body_height = std::max( 1.0f, ImGui::GetContentRegionAvail().y - footer_height );
    if( ImGui::BeginChild( "body", ImVec2( 0.0f, body_height ), false,
                           ImGuiWindowFlags_NoNavInputs ) ) {
        const ImVec2 body_pos = ImGui::GetWindowPos();
        const ImVec2 body_size = ImGui::GetWindowSize();
        g_layout.body = {
            .x = body_pos.x, .y = body_pos.y, .width = body_size.x, .height = body_size.y
        };
        const float pane_width = ( ImGui::GetContentRegionAvail().x - 8.0f ) * 0.5f;
        ImGui::BeginChild( "left_host", ImVec2( pane_width, 0.0f ), false,
                           ImGuiWindowFlags_NoNavInputs );
        draw_pane( 0, g_snaps[0], focus_sync_frame );
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginChild( "right_host", ImVec2( 0.0f, 0.0f ), false,
                           ImGuiWindowFlags_NoNavInputs );
        draw_pane( 1, g_snaps[1], focus_sync_frame );
        ImGui::EndChild();
    }
    ImGui::EndChild();

    ImGui::Separator();
    const bool left_has = g_snaps[0].available && !g_panes[0].checked.empty();
    const bool right_has = g_snaps[1].available && !g_panes[1].checked.empty();
    const bool left_any = g_snaps[0].available && !g_snaps[0].rows.empty();
    const bool right_any = g_snaps[1].available && !g_snaps[1].rows.empty();

    const auto action_button_width = [&style]( const char *label, float min_w ) -> float {
        return std::max( min_w, ImGui::CalcTextSize( label ).x + style.FramePadding.x * 2.0f + 8.0f );
    };

    layout_rect action_rect;
    ImGui::BeginDisabled( !left_has );
    if( ImGui::Button( "勾选：左 → 右",
                       ImVec2( action_button_width( "勾选：左 → 右", 130.0f ), 0.0f ) ) &&
        !menu_active ) {
        g_focus = focus_slot::move_checked_lr;
        execute_move( 0, false );
        sync_state();
    }
    if( ImGui::IsItemClicked() && left_has && !menu_active ) {
        g_focus = focus_slot::move_checked_lr;
    }
    draw_focus_ring( g_focus == focus_slot::move_checked_lr );
    action_rect = unite_rect( action_rect, rect_from_last_item() );
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled( !right_has );
    if( ImGui::Button( "勾选：右 → 左",
                       ImVec2( action_button_width( "勾选：右 → 左", 130.0f ), 0.0f ) ) &&
        !menu_active ) {
        g_focus = focus_slot::move_checked_rl;
        execute_move( 1, false );
        sync_state();
    }
    if( ImGui::IsItemClicked() && right_has && !menu_active ) {
        g_focus = focus_slot::move_checked_rl;
    }
    draw_focus_ring( g_focus == focus_slot::move_checked_rl );
    action_rect = unite_rect( action_rect, rect_from_last_item() );
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled( !left_any );
    if( ImGui::Button( "全部：左 → 右",
                       ImVec2( action_button_width( "全部：左 → 右", 120.0f ), 0.0f ) ) &&
        !menu_active ) {
        g_focus = focus_slot::move_all_lr;
        execute_move( 0, true );
        sync_state();
    }
    if( ImGui::IsItemClicked() && left_any && !menu_active ) {
        g_focus = focus_slot::move_all_lr;
    }
    draw_focus_ring( g_focus == focus_slot::move_all_lr );
    action_rect = unite_rect( action_rect, rect_from_last_item() );
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled( !right_any );
    if( ImGui::Button( "全部：右 → 左",
                       ImVec2( action_button_width( "全部：右 → 左", 120.0f ), 0.0f ) ) &&
        !menu_active ) {
        g_focus = focus_slot::move_all_rl;
        execute_move( 1, true );
        sync_state();
    }
    if( ImGui::IsItemClicked() && right_any && !menu_active ) {
        g_focus = focus_slot::move_all_rl;
    }
    draw_focus_ring( g_focus == focus_slot::move_all_rl );
    action_rect = unite_rect( action_rect, rect_from_last_item() );
    ImGui::EndDisabled();
    g_layout.action_bar = action_rect;

    layout_rect status_rect;
    ImGui::PushStyleColor( ImGuiCol_Text, g_status_error ? ImVec4( 0.95f, 0.45f, 0.35f, 1.0f )
                           : ImVec4( 0.55f, 0.85f, 0.55f, 1.0f ) );
    for( const ui2::list::text_line &line : status_lines ) {
        ImGui::TextUnformatted( line.text.c_str() );
        status_rect = unite_rect( status_rect, rect_from_last_item() );
    }
    ImGui::PopStyleColor();
    g_layout.status_area = status_rect;

    // Row right-click menu, drawn after the panes so its geometry is not
    // clipped by a list child. Every action comes from the shared row-action
    // catalog; "取消" is the trailing entry. Menu interaction never moves or
    // checks the row behind it.
    {
        g_context_menu_state = {};
        g_context_menu_state.pointer = {
            .x0 = g_context_menu_pos.x, .y0 = g_context_menu_pos.y,
            .x1 = g_context_menu_pos.x, .y1 = g_context_menu_pos.y,
        };
        const auto *row_menu_id = "##slash_row_context";
        const bool opened_now = g_context_menu_requested;
        if( opened_now ) {
            g_context_menu_requested = false;
            ImGui::OpenPopup( row_menu_id );
        }
        if( opened_now || g_context_menu_open || g_context_menu_close_requested ) {
            const std::vector<ui2::slash::row_action_item> menu_items =
                context_menu_row_actions( g_context_menu_query );
            if( opened_now ) {
                g_context_menu_cursor = context_menu_first_enabled( menu_items );
            }
            if( !sdl_menu_key_this_frame && g_context_menu_open ) {
                // Tests and platforms that deliver keys to ImGui directly still
                // navigate the menu; real SDL input already ran handle_key().
                if( ImGui::IsKeyPressed( ImGuiKey_Escape, false ) ) {
                    g_context_menu_close_requested = true;
                } else if( ImGui::IsKeyPressed( ImGuiKey_UpArrow, false ) ) {
                    context_menu_move_cursor( menu_items, -1 );
                } else if( ImGui::IsKeyPressed( ImGuiKey_DownArrow, false ) ) {
                    context_menu_move_cursor( menu_items, 1 );
                } else if( ImGui::IsKeyPressed( ImGuiKey_Enter, false ) ||
                           ImGui::IsKeyPressed( ImGuiKey_KeypadEnter, false ) ) {
                    g_swallow_enter_text = true;
                    context_menu_activate_cursor( g_context_menu_query, menu_items );
                }
            }
            const auto *cancel_label = "取消";
            const ImGuiStyle &menu_style = ImGui::GetStyle();
            auto text_width = ImGui::CalcTextSize( cancel_label ).x;
            for( const ui2::slash::row_action_item &item : menu_items ) {
                text_width = std::max( text_width,
                                       ImGui::CalcTextSize( item.label.c_str() ).x );
            }
            const ImVec2 estimate(
                std::max( text_width + menu_style.FramePadding.x * 2.0f +
                          menu_style.WindowPadding.x * 2.0f + 64.0f,
                          g_context_menu_last_size.x ),
                std::max( ( static_cast<float>( menu_items.size() ) + 1.0f ) *
                          ( ImGui::GetTextLineHeightWithSpacing() + 4.0f ) +
                          menu_style.WindowPadding.y * 2.0f + 32.0f,
                          g_context_menu_last_size.y ) );
            const ImVec2 menu_display = ImGui::GetIO().DisplaySize;
            ImVec2 menu_pos( g_context_menu_pos.x, g_context_menu_pos.y );
            if( menu_pos.x + estimate.x > menu_display.x ) {
                menu_pos.x = g_context_menu_pos.x - estimate.x;
            }
            if( menu_pos.y + estimate.y > menu_display.y ) {
                menu_pos.y = g_context_menu_pos.y - estimate.y;
            }
            menu_pos.x = std::clamp( menu_pos.x, 0.0f,
                                     std::max( 0.0f, menu_display.x - estimate.x ) );
            menu_pos.y = std::clamp( menu_pos.y, 0.0f,
                                     std::max( 0.0f, menu_display.y - estimate.y ) );
            ImGui::SetNextWindowPos( menu_pos, ImGuiCond_Always );
            if( ImGui::BeginPopup( row_menu_id ) ) {
                g_context_menu_state.valid = true;
                const ImVec2 win_pos = ImGui::GetWindowPos();
                const ImVec2 win_size = ImGui::GetWindowSize();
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
                for( std::size_t index = 0; index < menu_items.size(); ++index ) {
                    const ui2::slash::row_action_item &item = menu_items[index];
                    ImGui::BeginDisabled( !item.enabled );
                    const bool chosen = ImGui::MenuItem( item.label.c_str() );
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
                        .rect = { .x0 = item_min.x, .y0 = item_min.y,
                                  .x1 = item_max.x, .y1 = item_max.y },
                    } );
                    if( g_context_menu_cursor == static_cast<int>( index ) ) {
                        ImGui::GetWindowDrawList()->AddRect(
                            item_min, item_max,
                            ImGui::GetColorU32( ImVec4( 0.35f, 0.68f, 0.95f, 1.0f ) ),
                            0.0f, 0, 1.5f );
                    }
                    if( chosen && !close_requested && item.enabled ) {
                        activate_row_action( g_context_menu_query, item.id );
                        g_context_menu_close_requested = true;
                        close_requested = true;
                    }
                }
                ImGui::Separator();
                const bool cancel_chosen = ImGui::MenuItem( cancel_label );
                const ImVec2 cancel_min = ImGui::GetItemRectMin();
                const ImVec2 cancel_max = ImGui::GetItemRectMax();
                g_context_menu_state.cancel_visible = true;
                g_context_menu_state.cancel_rect = {
                    .x0 = cancel_min.x, .y0 = cancel_min.y,
                    .x1 = cancel_max.x, .y1 = cancel_max.y,
                };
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

    draw_key_table( display );

    const keybar_context live_context = context_from_state();
    g_keybar_shown.clear();
    if( keybar_visible ) {
        g_keybar_shown = keybar_text( live_context );
        const std::vector<ui2::list::text_line> keybar_lines =
            ui2::list::wrap_text_lines( g_keybar_shown, status_width, &measure_imgui_text );
        ImGui::Separator();
        layout_rect kb_rect;
        for( const ui2::list::text_line &line : keybar_lines ) {
            ImGui::TextDisabled( "%s", line.text.c_str() );
            kb_rect = unite_rect( kb_rect, rect_from_last_item() );
        }
        g_layout.keybar = kb_rect;
    }

    ImGui::End();
    if( !g_open ) {
        clear_context_menu();
        clear_layer_state();
    }
}

} // namespace slash
} // namespace ui2

#endif // TILES
