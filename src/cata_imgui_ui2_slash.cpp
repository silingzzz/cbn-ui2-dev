#include "cata_imgui_ui2_slash.h"

#if defined( TILES )

#include <algorithm>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include <imgui.h>

#include "advanced_inv.h"
#include "advanced_inv_area.h"
#include "aim_action.h"
#include "avatar.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2_gear.h"
#include "item.h"
#include "slash_inventory.h"
#include "uistate.h"
#include "units.h"

namespace
{

struct pane_state {
    slash_source source;
    slash_sort sort = slash_sort::name;
    char filter[64] = {};
    std::string last_filter;
    std::vector<std::string> checked;
};

bool g_open = false;
bool g_started = false;
bool g_legacy_pending = false;
bool g_status_error = false;
std::string g_status = "勾选两栏物品后执行搬运；Esc 返回地图。";
pane_state g_panes[2];
void ( *g_legacy_opener )() = nullptr;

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

void prune_checks( pane_state &pane, const slash_snapshot &snap )
{
    const std::string filter_now( pane.filter );
    if( filter_now != pane.last_filter ) {
        pane.checked.clear();
        pane.last_filter = filter_now;
    }
    for( auto it = pane.checked.begin(); it != pane.checked.end(); ) {
        if( row_by_key( snap, *it ) == nullptr ) {
            it = pane.checked.erase( it );
        } else {
            ++it;
        }
    }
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

void draw_pane( int index, const slash_snapshot &snap )
{
    pane_state &pane = g_panes[index];
    avatar &you = get_avatar();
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
                if( ImGui::Selectable( label, pane.source.kind == kind ) ) {
                    pane.source.kind = kind;
                    pane.checked.clear();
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
                if( ImGui::Selectable( label, selected ) && ref ) {
                    pane.source.kind = slash_source_kind::container;
                    pane.source.container = *ref;
                    pane.checked.clear();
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
                                           offset_index == i ) ) {
                        pane.source.offset = aim_move_targets()[static_cast<std::size_t>( i )].offset;
                        pane.checked.clear();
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
                if( ImGui::Selectable( sort_labels[i], sort_index == i ) ) {
                    pane.sort = static_cast<slash_sort>( i );
                }
            }
            ImGui::EndCombo();
        }

        ImGui::SetNextItemWidth( -1.0f );
        ImGui::InputTextWithHint( "##filter", "过滤名称…", pane.filter, IM_ARRAYSIZE( pane.filter ) );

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
                if( ImGui::SmallButton( label ) ) {
                    pane.source.kind = slash_source_kind::container;
                    pane.source.container = *option.ref;
                    pane.checked.clear();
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
        ImGui::TextDisabled( "共 %d 项 ｜ %.2f kg ｜ %.2f L ｜ 勾选 %d 行",
                             static_cast<int>( snap.rows.size() ), to_kg( snap.total_weight ),
                             to_l( snap.total_volume ), checked_rows );
        if( checked_rows > 0 ) {
            ImGui::SameLine();
            ImGui::TextColored( ImVec4( 0.55f, 0.85f, 0.55f, 1.0f ), "预估 %.2f kg / %.2f L",
                                to_kg( checked_weight ), to_l( checked_volume ) );
        }

        ImGui::Separator();
        if( ImGui::BeginChild( "list", ImVec2( 0.0f, 0.0f ), true ) ) {
            const std::vector<std::size_t> visible =
                slash_visible_rows( snap, pane.filter, pane.sort );
            if( visible.empty() ) {
                ImGui::Dummy( ImVec2( 0.0f, 24.0f ) );
                ImGui::TextDisabled( snap.rows.empty() ? "（此位置没有物品）" : "（没有匹配的物品）" );
            } else {
                std::string last_category;
                for( const std::size_t idx : visible ) {
                    const slash_row &row = snap.rows[idx];
                    if( pane.sort == slash_sort::name && row.category_name != last_category ) {
                        last_category = row.category_name;
                        ImGui::Spacing();
                        ImGui::TextDisabled( "▸ %s", last_category.c_str() );
                    }
                    const std::string key = slash_row_key( row );
                    bool checked = is_checked( pane, key );
                    ImGui::PushID( static_cast<int>( idx ) );
                    if( ImGui::Checkbox( "##check", &checked ) ) {
                        toggle_checked( pane, key );
                    }
                    ImGui::SameLine( 0.0f, 6.0f );
                    char label[320];
                    std::snprintf( label, sizeof( label ), "%s ×%d ｜ %.2f kg ｜ %.2f L",
                                   row.name.c_str(), row.count, to_kg( row.weight ),
                                   to_l( row.volume ) );
                    if( ImGui::Selectable( label, checked ) ) {
                        toggle_checked( pane, key );
                    }
                    if( !row.origin_label.empty() ) {
                        ImGui::SameLine( 0.0f, 8.0f );
                        ImGui::TextDisabled( "[%s]", row.origin_label.c_str() );
                    }
                    ImGui::PopID();
                }
            }
        }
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
             .status = g_status, .status_error = g_status_error };
}

void set_debug_checked_for_test( int pane, std::vector<std::string> keys )
{
    if( pane >= 0 && pane < 2 ) {
        g_panes[pane].checked = std::move( keys );
    }
}

void reset_session()
{
    g_open = false;
    g_started = false;
    g_legacy_pending = false;
    g_legacy_opener = nullptr;
    g_status_error = false;
    g_status = "勾选两栏物品后执行搬运；Esc 返回地图。";
    reset_panes();
}

void draw()
{
    if( !g_open ) {
        return;
    }

    avatar &you = get_avatar();
    slash_snapshot snaps[2];
    for( int i = 0; i < 2; ++i ) {
        snaps[i] = build_slash_snapshot( you, g_panes[i].source );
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
    // Keep the regular (12,10) WindowPadding: the footer needs 63px but only
    // reserves 58px, so the 10px bottom padding is what keeps the status line
    // inside the window. The 24px upward nudge alone puts the full-width
    // fallback bar under the old click point.
    if( !ImGui::Begin( "高级整理（双栏）", &g_open ) ) {
        ImGui::End();
        return;
    }

    // Full-width top bar: the old 110px header button was easy to miss by a
    // few pixels (round 11), which made the fallback look dead even though the
    // deferred-action chain was wired.
    if( ImGui::Button( "旧版界面…（打开原生高级整理）", ImVec2( -1.0f, 34.0f ) ) ) {
        request_legacy_fallback();
    }
    ImGui::TextColored( ImVec4( 0.55f, 0.82f, 1.0f, 1.0f ), "高级整理" );
    ImGui::SameLine();
    ImGui::TextDisabled( "左：%s ｜ 右：%s", pane_source_label( g_panes[0].source ).c_str(),
                         pane_source_label( g_panes[1].source ).c_str() );
    ImGui::Separator();

    const float footer_height = 58.0f;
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
    if( ImGui::Button( "勾选：左 → 右", ImVec2( 130.0f, 0.0f ) ) ) {
        execute_move( 0, false );
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled( !right_has );
    if( ImGui::Button( "勾选：右 → 左", ImVec2( 130.0f, 0.0f ) ) ) {
        execute_move( 1, false );
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled( !left_any );
    if( ImGui::Button( "全部：左 → 右", ImVec2( 120.0f, 0.0f ) ) ) {
        execute_move( 0, true );
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled( !right_any );
    if( ImGui::Button( "全部：右 → 左", ImVec2( 120.0f, 0.0f ) ) ) {
        execute_move( 1, true );
    }
    ImGui::EndDisabled();

    ImGui::PushStyleColor( ImGuiCol_Text, g_status_error ? ImVec4( 0.95f, 0.45f, 0.35f, 1.0f )
                           : ImVec4( 0.55f, 0.85f, 0.55f, 1.0f ) );
    ImGui::TextWrapped( "%s", g_status.c_str() );
    ImGui::PopStyleColor();

    ImGui::End();
}

} // namespace slash
} // namespace ui2

#endif // TILES
