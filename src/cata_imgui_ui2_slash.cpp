#include "cata_imgui_ui2_slash.h"

#if defined( TILES )

#include <algorithm>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>
#include <imgui.h>

#include "advanced_inv.h"
#include "advanced_inv_area.h"
#include "aim_action.h"
#include "avatar.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2_gear.h"
#include "cata_imgui_ui2_list.h"
#include "item.h"
#include "output.h"
#include "slash_inventory.h"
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
    ui2::list::viewport viewport;
    float scroll_y = 0.0f;
};

bool g_open = false;
bool g_started = false;
bool g_legacy_pending = false;
bool g_status_error = false;
std::string g_status = "勾选两栏物品后执行搬运；Esc 返回地图。";
pane_state g_panes[2];
bool g_pane_available[2] = {};
void ( *g_legacy_opener )() = nullptr;
ui2::slash::debug_render_state g_last_render;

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

void draw_pane( int index, const slash_snapshot &snap )
{
    pane_state &pane = g_panes[index];
    avatar &you = get_avatar();
    const bool menu_active = context_menu_active();
    g_last_render.stats[index] = {};
    ImGui::PushID( index );
    if( ImGui::BeginChild( "pane", ImVec2( 0.0f, 0.0f ), true ) ) {
        // ---- source selector -------------------------------------------------
        ImGui::TextColored( ImVec4( 0.55f, 0.82f, 1.0f, 1.0f ), "%s", index == 0 ? "左栏" : "右栏" );
        ImGui::SameLine();
        ImGui::SetNextItemWidth( 260.0f );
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
        ImGui::InputTextWithHint( "##filter", "过滤名称…", pane.filter, IM_ARRAYSIZE( pane.filter ) );
        ImGui::EndDisabled();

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
        const ImGuiWindowFlags list_flags = menu_active ? ImGuiWindowFlags_NoScrollWithMouse : 0;
        if( ImGui::BeginChild( "list", ImVec2( 0.0f, 0.0f ), true, list_flags ) ) {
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
            const std::vector<int> visible = ui2::list::view_indices( snap.rows.size(), query );
            if( visible.empty() ) {
                ImGui::Dummy( ImVec2( 0.0f, 24.0f ) );
                ImGui::TextDisabled( snap.rows.empty() ? "（此位置没有物品）" : "（没有匹配的物品）" );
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
                }
                ImGui::SameLine();
                ImGui::TextDisabled( "第 %d / %d 页 · %d 行", current_page, pages,
                                     static_cast<int>( visible.size() ) );
                ImGui::SameLine();
                if( ImGui::SmallButton( "下页##slash_next" ) && !menu_active ) {
                    pane.viewport.next_page( visible.size() );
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
    g_open = !g_open;
}

void set_open( bool open )
{
    if( open && !g_started ) {
        load_start_sources();
        g_started = true;
    }
    g_open = open;
    if( !open ) {
        g_legacy_pending = false;
        clear_context_menu();
    }
}

void request_legacy_fallback()
{
    g_legacy_pending = true;
}

bool has_deferred_action()
{
    return g_legacy_pending;
}

bool take_deferred_action()
{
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
    reset_panes();
    g_last_render = {};
    g_inline_row_actions.clear();
    g_inline_row_action_query = {};
    clear_context_menu();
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

auto handle_key( int sdl_key, bool /*shift*/, bool /*num_lock*/ ) -> bool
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

    g_row_rects.clear();
    const bool sdl_menu_key_this_frame = g_context_menu_sdl_key_seen;
    g_context_menu_sdl_key_seen = false;
    const bool menu_active = context_menu_active();

    avatar &you = get_avatar();
    slash_snapshot snaps[2];
    for( int i = 0; i < 2; ++i ) {
        snaps[i] = build_slash_snapshot( you, g_panes[i].source );
        g_pane_available[i] = snaps[i].available;
        prune_checks( g_panes[i], snaps[i] );
    }

    // Keep the window inside the drawable area on short displays (the 5b7a8d9
    // lesson): never compute a height/position that pushes the footer off-screen.
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const float width = std::max( 1.0f, std::min( 1180.0f, display.x - 48.0f ) );
    const float height = std::max( 1.0f, std::min( 720.0f, display.y - 48.0f ) );
    const ImVec2 pos( std::max( 8.0f, ( display.x - width ) * 0.5f ),
                      // Nudge up: the full-width fallback bar sits directly
                      // under the title bar, and the old header row was clicked
                      // around this height.
                      std::max( 8.0f, ( display.y - height ) * 0.5f - 24.0f ) );
    ImGui::SetNextWindowPos( pos, ImGuiCond_Always );
    ImGui::SetNextWindowSize( ImVec2( width, height ), ImGuiCond_Always );
    // The 24px upward nudge puts the full-width fallback bar under the old
    // click point without pushing the footer below the window.
    if( !ImGui::Begin( "高级整理（双栏）", &g_open ) ) {
        clear_context_menu();
        ImGui::End();
        return;
    }

    // Full-width top bar: the old 110px header button was easy to miss by a
    // few pixels (round 11), which made the fallback look dead even though the
    // deferred-action chain was wired.
    if( ImGui::Button( "旧版界面…（打开原生高级整理）", ImVec2( -1.0f, 34.0f ) ) &&
        !menu_active ) {
        request_legacy_fallback();
    }
    ImGui::TextColored( ImVec4( 0.55f, 0.82f, 1.0f, 1.0f ), "高级整理" );
    ImGui::SameLine();
    ImGui::TextDisabled( "左：%s ｜ 右：%s", pane_source_label( g_panes[0].source ).c_str(),
                         pane_source_label( g_panes[1].source ).c_str() );
    ImGui::Separator();

    // Reserve the footer from the actual wrapped notice height so a rejected
    // move's "物品留在原位" suffix stays inside the window instead of falling
    // below the old fixed 58px footer or past the right edge.
    const float spacing_y = ImGui::GetStyle().ItemSpacing.y;
    const float status_width = ImGui::GetContentRegionAvail().x;
    const std::vector<ui2::list::text_line> status_lines =
        ui2::list::wrap_text_lines( g_status, status_width, &measure_imgui_text );
    const float footer_height = 1.0f + spacing_y +
                                ImGui::GetFrameHeight() + spacing_y +
                                static_cast<float>( status_lines.size() ) *
                                ImGui::GetTextLineHeightWithSpacing() + spacing_y;
    g_last_render.status_lines.clear();
    for( const ui2::list::text_line &line : status_lines ) {
        g_last_render.status_lines.push_back( line.text );
    }
    g_last_render.status_max_line_width = joined_line_width( status_lines );
    g_last_render.status_available_width = status_width;
    g_last_render.footer_height = footer_height;
    if( ImGui::BeginChild( "body", ImVec2( 0.0f, -footer_height ), false ) ) {
        const float pane_width = ( ImGui::GetContentRegionAvail().x - 8.0f ) * 0.5f;
        ImGui::BeginChild( "left_host", ImVec2( pane_width, 0.0f ), false );
        draw_pane( 0, snaps[0] );
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginChild( "right_host", ImVec2( 0.0f, 0.0f ), false );
        draw_pane( 1, snaps[1] );
        ImGui::EndChild();
    }
    ImGui::EndChild();

    ImGui::Separator();
    const bool left_has = snaps[0].available && !g_panes[0].checked.empty();
    const bool right_has = snaps[1].available && !g_panes[1].checked.empty();
    const bool left_any = snaps[0].available && !snaps[0].rows.empty();
    const bool right_any = snaps[1].available && !snaps[1].rows.empty();

    ImGui::BeginDisabled( !left_has );
    if( ImGui::Button( "勾选：左 → 右", ImVec2( 130.0f, 0.0f ) ) && !menu_active ) {
        execute_move( 0, false );
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled( !right_has );
    if( ImGui::Button( "勾选：右 → 左", ImVec2( 130.0f, 0.0f ) ) && !menu_active ) {
        execute_move( 1, false );
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled( !left_any );
    if( ImGui::Button( "全部：左 → 右", ImVec2( 120.0f, 0.0f ) ) && !menu_active ) {
        execute_move( 0, true );
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled( !right_any );
    if( ImGui::Button( "全部：右 → 左", ImVec2( 120.0f, 0.0f ) ) && !menu_active ) {
        execute_move( 1, true );
    }
    ImGui::EndDisabled();

    ImGui::PushStyleColor( ImGuiCol_Text, g_status_error ? ImVec4( 0.95f, 0.45f, 0.35f, 1.0f )
                           : ImVec4( 0.55f, 0.85f, 0.55f, 1.0f ) );
    for( const ui2::list::text_line &line : status_lines ) {
        ImGui::TextUnformatted( line.text.c_str() );
    }
    ImGui::PopStyleColor();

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

    ImGui::End();
}

} // namespace slash
} // namespace ui2

#endif // TILES
