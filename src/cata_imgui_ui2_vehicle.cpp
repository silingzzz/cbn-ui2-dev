#if defined( TILES )
#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>
#endif

#include "cata_imgui_ui2_vehicle.h"

#if defined( TILES )

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

#include "avatar.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_layout.h"
#include "cata_imgui_ui2_list.h"
#include "cata_imgui_ui2_shell.h"
#include "cata_imgui_ui2_text.h"
#include "game.h"
#include "itype.h"
#include "map/map.h"
#include "options.h"
#include "player_activity.h"
#include "string_formatter.h"
#include "translations.h"
#include "units_mass.h"
#include "vehicle/veh_interact.h"
#include "vehicle/veh_type.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"
#include "vehicle/vpart_position.h"
#include "vehicle/vpart_range.h"

namespace
{

struct feature_spec {
    const char *label;
    const char *flag;
};

constexpr std::array<feature_spec, 7> k_feature_specs = { {
    { "前灯", "CONE_LIGHT" },
    { "探照灯", "CIRCLE_LIGHT" },
    { "顶灯", "DOME_LIGHT" },
    { "冰箱", "FRIDGE" },
    { "冷冻柜", "FREEZER" },
    { "充电站", "RECHARGE" },
    { "音响", "STEREO" },
} };

bool g_open = false;
vehicle *g_selected = nullptr;
vehicle *g_pending_veh = nullptr;
int g_selected_part = -1;
tripoint_mnt_veh g_pending_mount = tripoint_mnt_veh::zero();
std::string g_pending_feature;
ui2::veh::deferred_kind g_deferred = ui2::veh::deferred_kind::none;
bool g_damaged_only = false;
char g_filter[64] = "";
bool g_cargo_open = false;

std::vector<vehicle *> g_veh_source;
std::vector<ui2::veh::vehicle_row> g_veh_rows;
std::vector<int> g_veh_visible;
ui2::list::viewport g_veh_viewport;

std::vector<ui2::veh::part_row> g_part_rows;
std::vector<int> g_part_visible;
ui2::list::viewport g_part_viewport;
std::string g_applied_filter;
bool g_applied_damaged_only = false;
vehicle *g_applied_vehicle = nullptr;

std::vector<ui2::veh::feature_entry> g_features;
std::vector<ui2::veh::feature_button_rect> g_feature_button_rects;
int g_focused_feature = 0;

ui2::veh::focus_slot g_focus = ui2::veh::focus_slot::vehicle_list;
ui2::veh::focus_slot g_last_list_focus = ui2::veh::focus_slot::vehicle_list;
bool g_focus_sync = false;
bool g_drawn_focus_ring = false;
std::string g_keybar_shown;
ui2::veh::panel_layout g_layout;

bool g_veh_scroll_to_selection = false;
bool g_part_scroll_to_selection = false;
float g_veh_scroll_y = 0.0f;
float g_part_scroll_y = 0.0f;
bool g_restore_veh_scroll = false;
float g_restore_veh_scroll_y = 0.0f;
bool g_restore_part_scroll = false;
float g_restore_part_scroll_y = 0.0f;

// F1 key table: an ImGui modal owned by this panel, mirroring zone/character.
bool g_help_open = false;
bool g_help_open_requested = false;
bool g_help_close_requested = false;
ImGuiID g_help_popup_id = 0;

auto contains_ci( const std::string &haystack, const std::string &needle ) -> bool
{
    if( needle.empty() ) {
        return true;
    }
    const auto it = std::search( haystack.begin(), haystack.end(),
                                 needle.begin(), needle.end(),
    []( char a, char b ) {
        return std::tolower( static_cast<unsigned char>( a ) ) ==
               std::tolower( static_cast<unsigned char>( b ) );
    } );
    return it != haystack.end();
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

auto can_control_selected() -> bool
{
    return g != nullptr && g_selected != nullptr && g_selected->player_in_control( get_avatar() );
}

auto context_from_state() -> ui2::veh::keybar_context
{
    ui2::veh::keybar_context context;
    context.has_vehicles = !g_veh_visible.empty();
    context.has_selected_vehicle = g_selected != nullptr;
    context.has_parts = !g_part_visible.empty();
    context.has_selected_part = g_selected != nullptr && g_selected_part >= 0 && !g_part_visible.empty();
    context.has_filter_text = g_filter[0] != '\0';
    context.can_controls = can_control_selected();
    context.has_features = g_selected != nullptr && !g_features.empty();
    context.filter_focused = g_focus == ui2::veh::focus_slot::filter;
    context.help_open = help_layer_open();
    context.focus = g_focus;
    return context;
}

auto bar_action_for( const ui2::veh::key_entry &entry,
                     const ui2::veh::keybar_context &context ) -> std::string
{
    if( entry.id == ui2::veh::key_id::dismiss ) {
        if( context.help_open ) {
            return _( "关闭键位表" );
        }
        if( context.filter_focused ) {
            return _( "退出输入" );
        }
        return entry.bar_action;
    }
    if( entry.id == ui2::veh::key_id::activate_focus ) {
        switch( context.focus ) {
            case ui2::veh::focus_slot::damaged_only:
                return _( "切换过滤" );
            case ui2::veh::focus_slot::clear_filter:
                return _( "清空过滤" );
            case ui2::veh::focus_slot::full_interact:
                return _( "完整改装" );
            case ui2::veh::focus_slot::controls:
                return _( "控制菜单" );
            case ui2::veh::focus_slot::features:
                return _( "切换开关" );
            case ui2::veh::focus_slot::cargo_toggle:
                return _( "展开/收起" );
            case ui2::veh::focus_slot::locate_part:
                return _( "定位改装" );
            default:
                return entry.bar_action;
        }
    }
    return entry.bar_action;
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

auto rect_from_last_item() -> ui2::veh::layout_rect
{
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    return ui2::veh::layout_rect{
        .x = min.x, .y = min.y, .width = std::max( 0.0f, max.x - min.x ),
        .height = std::max( 0.0f, max.y - min.y )
    };
}

auto collect_features_for( const vehicle &v ) -> std::vector<ui2::veh::feature_entry>
{
    std::vector<ui2::veh::feature_entry> result;
    result.reserve( k_feature_specs.size() );
    for( const feature_spec &spec : k_feature_specs ) {
        if( ui2::veh::has_feature( v, spec.flag ) ) {
            result.push_back( ui2::veh::feature_entry{
                .label = spec.label,
                .flag = spec.flag,
                .enabled = ui2::veh::is_feature_enabled( v, spec.flag ),
            } );
        }
    }
    return result;
}

auto build_part_rows( const vehicle &v ) -> std::vector<ui2::veh::part_row>
{
    std::vector<ui2::veh::part_row> rows;
    for( const vpart_reference &vpr : v.get_all_parts() ) {
        const vehicle_part &pt = vpr.part();
        const int max_hp = vpr.info().durability;
        const bool is_broken = pt.is_broken();
        const bool is_damaged = is_broken || ( max_hp > 0 && pt.hp() < max_hp );
        rows.push_back( ui2::veh::part_row{
            .part_index = static_cast<int>( vpr.part_index() ),
            .name = ui2::plain_text( vpr.info().name() ),
            .hp = pt.hp(),
            .max_hp = max_hp,
            .broken = is_broken,
            .damaged = is_damaged,
        } );
    }
    return rows;
}

auto update_selected_vehicle_from_view() -> void
{
    const int source = ui2::list::true_index( g_veh_visible, g_veh_viewport.selected );
    if( source < 0 || source >= static_cast<int>( g_veh_source.size() ) ) {
        g_selected = nullptr;
        return;
    }
    g_selected = g_veh_source[static_cast<size_t>( source )];
}

auto update_selected_part_from_view() -> void
{
    const int source = ui2::list::true_index( g_part_visible, g_part_viewport.selected );
    if( source < 0 || source >= static_cast<int>( g_part_rows.size() ) ) {
        g_selected_part = -1;
        return;
    }
    g_selected_part = g_part_rows[static_cast<size_t>( source )].part_index;
}

auto selected_part_row_internal() -> std::optional<ui2::veh::part_row>
{
    const int source = ui2::list::true_index( g_part_visible, g_part_viewport.selected );
    if( source < 0 || source >= static_cast<int>( g_part_rows.size() ) ) {
        return std::nullopt;
    }
    return g_part_rows[static_cast<size_t>( source )];
}

auto ensure_focus_valid() -> void
{
    const ui2::veh::keybar_context context = context_from_state();
    if( ui2::veh::focus_enabled( g_focus, context ) ) {
        return;
    }
    g_focus = ui2::veh::cycle_focus( g_focus, false, context );
    g_focus_sync = true;
}

auto sync_parts_for_selected( bool vehicle_changed ) -> void
{
    if( g_selected == nullptr ) {
        g_part_rows.clear();
        g_part_visible.clear();
        g_features.clear();
        g_focused_feature = 0;
        g_selected_part = -1;
        g_applied_vehicle = nullptr;
        ui2::list::reset_view( g_part_viewport );
        return;
    }

    const std::string query( g_filter );
    const bool filter_changed = query != g_applied_filter || g_damaged_only != g_applied_damaged_only;
    const int old_part_index = vehicle_changed ? -1 : g_selected_part;

    std::vector<ui2::veh::part_row> next_rows = build_part_rows( *g_selected );
    std::vector<int> next_visible =
        ui2::veh::visible_part_indices( next_rows, g_damaged_only, query );

    int preserved_display = -1;
    if( !vehicle_changed && old_part_index >= 0 ) {
        for( int display = 0; display < static_cast<int>( next_visible.size() ); ++display ) {
            const int source = next_visible[static_cast<size_t>( display )];
            if( source >= 0 && source < static_cast<int>( next_rows.size() ) &&
                next_rows[static_cast<size_t>( source )].part_index == old_part_index ) {
                preserved_display = display;
                break;
            }
        }
    }

    g_part_rows = std::move( next_rows );
    g_part_visible = std::move( next_visible );
    g_applied_filter = query;
    g_applied_damaged_only = g_damaged_only;
    g_applied_vehicle = g_selected;

    g_features = collect_features_for( *g_selected );
    if( vehicle_changed || g_features.empty() ) {
        g_focused_feature = 0;
    } else if( g_focused_feature >= static_cast<int>( g_features.size() ) ) {
        g_focused_feature = static_cast<int>( g_features.size() ) - 1;
    }

    if( g_part_visible.empty() ) {
        ui2::list::reset_view( g_part_viewport );
        g_selected_part = -1;
        if( vehicle_changed ) {
            g_restore_part_scroll = true;
            g_restore_part_scroll_y = 0.0f;
            g_part_scroll_y = 0.0f;
        }
        return;
    }

    if( vehicle_changed ) {
        ui2::list::reset_view( g_part_viewport );
        g_restore_part_scroll = true;
        g_restore_part_scroll_y = 0.0f;
        g_part_scroll_y = 0.0f;
    } else if( preserved_display >= 0 ) {
        g_part_viewport.selected = preserved_display;
        if( filter_changed ) {
            const int page = std::max( 1, g_part_viewport.maxitems );
            g_part_viewport.start = ( preserved_display / page ) * page;
        }
    } else {
        ui2::list::reset_view( g_part_viewport );
    }
    ui2::list::clamp_view( g_part_viewport, g_part_visible.size() );
    update_selected_part_from_view();
}

auto sync_state() -> void
{
    vehicle *old_selected = g_selected;
    std::vector<vehicle *> next_source = ui2::veh::collect_nearby_vehicles();
    std::vector<ui2::veh::vehicle_row> next_rows;
    next_rows.reserve( next_source.size() );
    for( const vehicle *v : next_source ) {
        next_rows.push_back( ui2::veh::vehicle_row{
            .name = ui2::plain_text( v->name ),
            .damaged_parts = ui2::veh::count_damaged_parts( *v ),
        } );
    }
    std::vector<int> next_visible = ui2::list::all_indices( next_rows.size() );

    int preserved_display = -1;
    if( old_selected != nullptr ) {
        const auto it = std::ranges::find( next_source, old_selected );
        if( it != next_source.end() ) {
            preserved_display = static_cast<int>( it - next_source.begin() );
        }
    }

    g_veh_source = std::move( next_source );
    g_veh_rows = std::move( next_rows );
    g_veh_visible = std::move( next_visible );

    if( g_veh_visible.empty() ) {
        ui2::list::reset_view( g_veh_viewport );
        g_selected = nullptr;
    } else if( preserved_display >= 0 ) {
        g_veh_viewport.selected = preserved_display;
        ui2::list::clamp_view( g_veh_viewport, g_veh_visible.size() );
        update_selected_vehicle_from_view();
    } else {
        ui2::list::reset_view( g_veh_viewport );
        ui2::list::clamp_view( g_veh_viewport, g_veh_visible.size() );
        update_selected_vehicle_from_view();
    }

    const bool vehicle_changed = g_selected != g_applied_vehicle;
    sync_parts_for_selected( vehicle_changed );
    ensure_focus_valid();
}

auto clear_layer_state() -> void
{
    g_help_open = false;
    g_help_open_requested = false;
    g_help_close_requested = false;
    g_help_popup_id = 0;
    g_keybar_shown.clear();
    g_veh_scroll_to_selection = false;
    g_part_scroll_to_selection = false;
    g_focus_sync = false;
    g_drawn_focus_ring = false;
}

auto capture_scroll_for_restore() -> void
{
    g_restore_veh_scroll = true;
    g_restore_veh_scroll_y = g_veh_scroll_y;
    g_restore_part_scroll = true;
    g_restore_part_scroll_y = g_part_scroll_y;
}

auto queue_interact( vehicle &v, const tripoint_mnt_veh &mount ) -> void
{
    capture_scroll_for_restore();
    g_pending_veh = &v;
    g_pending_mount = mount;
    g_pending_feature.clear();
    g_deferred = ui2::veh::deferred_kind::interact;
}

auto queue_controls( vehicle &v ) -> void
{
    capture_scroll_for_restore();
    g_pending_veh = &v;
    g_pending_mount = tripoint_mnt_veh::zero();
    g_pending_feature.clear();
    g_deferred = ui2::veh::deferred_kind::controls;
}

auto queue_toggle_feature( vehicle &v, const std::string &feature ) -> void
{
    capture_scroll_for_restore();
    g_pending_veh = &v;
    g_pending_mount = tripoint_mnt_veh::zero();
    g_pending_feature = feature;
    g_deferred = ui2::veh::deferred_kind::toggle_feature;
}

auto part_status_label( const ui2::veh::part_row &row ) -> const char *
{
    if( row.broken ) {
        return _( "已损坏" );
    }
    if( row.damaged ) {
        return _( "受损" );
    }
    return _( "正常" );
}

auto part_row_cells( const ui2::veh::part_row &row ) -> ui2::list::row_cells
{
    ui2::list::row_cells cells;
    cells.name = row.name;
    if( row.broken ) {
        cells.suffix = string_format( "[%s] %d/%d", _( "已损坏" ), row.hp, row.max_hp );
    } else if( row.damaged ) {
        cells.suffix = string_format( "[%s] %d/%d", _( "受损" ), row.hp, row.max_hp );
    } else {
        cells.suffix = string_format( "%d/%d", row.hp, row.max_hp );
    }
    return cells;
}

auto part_row_color( const ui2::veh::part_row &row ) -> nc_color
{
    if( row.broken ) {
        return c_light_red;
    }
    if( row.damaged ) {
        return c_yellow;
    }
    return c_white;
}

auto empty_parts_text_internal() -> std::string
{
    if( g_selected == nullptr ) {
        return _( "选择左侧载具查看总览与控制。" );
    }
    return g_part_visible.empty() ? std::string( _( "没有符合条件的部件。" ) ) : std::string();
}

auto begin_focus_frame() -> bool
{
    const bool focus_sync_frame = g_focus_sync;
    g_focus_sync = false;
    if( focus_sync_frame ) {
        ImGui::ClearActiveID();
    }
    return focus_sync_frame;
}

auto draw_key_table( const ImVec2 &display ) -> void
{
    const std::string help_title = std::string( _( "键位表" ) ) + "##vehicle";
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
            ImGui::TextDisabled( "%s", _( "键位表 · Esc 关闭，不离开载具面板" ) );
            const std::pair<ui2::veh::key_group, const char *> groups[] = {
                { ui2::veh::key_group::nav, _( "导航" ) },
                { ui2::veh::key_group::list, _( "列表与焦点" ) },
                { ui2::veh::key_group::panel, _( "面板" ) },
            };
            if( ImGui::BeginChild( "##vehicle_keytable",
                                   ImVec2( 0.0f, -ui2::layout::key_table_footer_height( 1, 1 ) ),
                                   false ) ) {
                for( const auto &[group, title] : groups ) {
                    ImGui::Spacing();
                    ImGui::SeparatorText( title );
                    for( const ui2::veh::key_entry &entry : ui2::veh::key_table_entries() ) {
                        if( entry.id != ui2::veh::key_id::all_bindings && entry.group == group ) {
                            ImGui::Text( "%s —— %s", entry.label.c_str(), entry.action.c_str() );
                        }
                    }
                }
            }
            ImGui::EndChild();
            ImGui::Separator();
            ImGui::TextDisabled( "%s", _( "关闭后选中载具、部件与滚动位置保持不变。" ) );
            const ui2::veh::key_entry footer = ui2::veh::key_table_all_bindings();
            const std::string footer_button =
                std::string( footer.action ) + "##vehicle_all_bindings";
            if( ImGui::Button( footer_button.c_str() ) ) {
                ui2::veh::activate_key_table_all_bindings();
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

auto draw_feature_buttons( vehicle &v ) -> void
{
    g_feature_button_rects.clear();
    if( g_features.empty() ) {
        return;
    }
    const ImGuiStyle &style = ImGui::GetStyle();
    const float region_right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    ImGui::BeginGroup();
    for( size_t i = 0; i < g_features.size(); ++i ) {
        const ui2::veh::feature_entry &feat = g_features[i];
        const std::string visible_text =
            string_format( "%s: %s", feat.label, feat.enabled ? _( "开" ) : _( "关" ) );
        const float btn_width =
            ImGui::CalcTextSize( visible_text.c_str() ).x + style.FramePadding.x * 2.0f;
        if( i > 0 ) {
            const float next_x = ImGui::GetItemRectMax().x + style.ItemSpacing.x;
            if( next_x + btn_width <= region_right ) {
                ImGui::SameLine();
            }
        }
        if( feat.enabled ) {
            ImGui::PushStyleColor( ImGuiCol_Button, ImVec4( 0.20f, 0.52f, 0.30f, 1.0f ) );
            ImGui::PushStyleColor( ImGuiCol_ButtonHovered, ImVec4( 0.26f, 0.62f, 0.38f, 1.0f ) );
        }
        ImGui::PushID( feat.flag.c_str() );
        const std::string btn_label = visible_text;
        if( ImGui::Button( btn_label.c_str() ) ) {
            g_focus = ui2::veh::focus_slot::features;
            g_focused_feature = static_cast<int>( i );
            queue_toggle_feature( v, feat.flag );
        }
        if( ImGui::IsItemClicked() ) {
            g_focus = ui2::veh::focus_slot::features;
            g_focused_feature = static_cast<int>( i );
        }
        {
            const ImVec2 min = ImGui::GetItemRectMin();
            const ImVec2 max = ImGui::GetItemRectMax();
            g_feature_button_rects.push_back( {
                .flag = feat.flag,
                .rect = ui2::veh::layout_rect{ .x = min.x, .y = min.y,
                                               .width = std::max( 0.0f, max.x - min.x ),
                                               .height = std::max( 0.0f, max.y - min.y ) },
            } );
        }
        if( feat.enabled ) {
            ImGui::PopStyleColor( 2 );
        }
        if( g_focus == ui2::veh::focus_slot::features &&
            g_focused_feature == static_cast<int>( i ) ) {
            draw_focus_ring( true );
        }
        ImGui::PopID();
    }
    ImGui::EndGroup();
    g_layout.features = rect_from_last_item();
}

} // namespace

namespace ui2
{
namespace veh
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

auto toggle() -> void
{
    set_open( !g_open );
}

auto set_open( bool open ) -> void
{
    g_open = open;
    if( !open ) {
        clear_layer_state();
    } else {
        g_focus = focus_slot::vehicle_list;
        g_last_list_focus = focus_slot::vehicle_list;
        g_focus_sync = true;
        g_drawn_focus_ring = false;
    }
}

auto reset_session() -> void
{
    g_open = false;
    g_selected = nullptr;
    g_pending_veh = nullptr;
    g_selected_part = -1;
    g_pending_mount = tripoint_mnt_veh::zero();
    g_pending_feature.clear();
    g_deferred = deferred_kind::none;
    g_damaged_only = false;
    g_filter[0] = '\0';
    g_cargo_open = false;

    g_veh_source.clear();
    g_veh_rows.clear();
    g_veh_visible.clear();
    g_veh_viewport = {};

    g_part_rows.clear();
    g_part_visible.clear();
    g_part_viewport = {};
    g_applied_filter.clear();
    g_applied_damaged_only = false;
    g_applied_vehicle = nullptr;

    g_features.clear();
    g_feature_button_rects.clear();
    g_focused_feature = 0;

    g_focus = focus_slot::vehicle_list;
    g_last_list_focus = focus_slot::vehicle_list;
    g_focus_sync = false;
    g_drawn_focus_ring = false;
    g_keybar_shown.clear();
    g_layout = {};

    g_veh_scroll_to_selection = false;
    g_part_scroll_to_selection = false;
    g_veh_scroll_y = 0.0f;
    g_part_scroll_y = 0.0f;
    g_restore_veh_scroll = false;
    g_restore_veh_scroll_y = 0.0f;
    g_restore_part_scroll = false;
    g_restore_part_scroll_y = 0.0f;

    clear_layer_state();
}

auto set_damaged_only( bool damaged_only ) -> void
{
    g_damaged_only = damaged_only;
}

auto damaged_only() -> bool
{
    return g_damaged_only;
}

auto visible_part_indices( const std::vector<part_row> &rows, bool only_damaged,
                           const std::string &query ) -> std::vector<int>
{
    const auto keep = [&rows, only_damaged, &query]( size_t index ) {
        const part_row &row = rows[index];
        if( only_damaged && !row.damaged ) {
            return false;
        }
        return contains_ci( row.name, query );
    };
    return ui2::list::filtered_indices( rows.size(), keep );
}

auto set_filter_for_test( const std::string &query ) -> void
{
    std::snprintf( g_filter, sizeof( g_filter ), "%s", query.c_str() );
}

auto filter_text() -> std::string
{
    return std::string( g_filter );
}

auto visible_vehicle_names() -> std::vector<std::string>
{
    sync_state();
    std::vector<std::string> names;
    names.reserve( g_veh_visible.size() );
    for( const int source : g_veh_visible ) {
        if( source >= 0 && source < static_cast<int>( g_veh_rows.size() ) ) {
            names.push_back( g_veh_rows[static_cast<size_t>( source )].name );
        }
    }
    return names;
}

auto selected_vehicle_index() -> int
{
    sync_state();
    return g_veh_visible.empty() ? -1 : g_veh_viewport.selected;
}

auto selected_vehicle_name() -> std::string
{
    sync_state();
    return g_selected != nullptr ? ui2::plain_text( g_selected->name ) : std::string();
}

auto visible_part_rows() -> std::vector<part_row>
{
    sync_state();
    std::vector<part_row> rows;
    rows.reserve( g_part_visible.size() );
    for( const int source : g_part_visible ) {
        if( source >= 0 && source < static_cast<int>( g_part_rows.size() ) ) {
            rows.push_back( g_part_rows[static_cast<size_t>( source )] );
        }
    }
    return rows;
}

auto selected_part_display_index() -> int
{
    sync_state();
    return g_part_visible.empty() ? -1 : g_part_viewport.selected;
}

auto selected_part_index() -> int
{
    sync_state();
    return g_selected_part;
}

auto selected_part_name() -> std::string
{
    sync_state();
    const std::optional<part_row> row = selected_part_row_internal();
    return row.has_value() ? row->name : std::string();
}

auto empty_parts_text() -> std::string
{
    sync_state();
    return empty_parts_text_internal();
}

auto available_features() -> std::vector<feature_entry>
{
    sync_state();
    return g_features;
}

auto focused_feature_index() -> int
{
    sync_state();
    return g_features.empty() ? -1 : g_focused_feature;
}

auto cargo_section_open() -> bool
{
    return g_cargo_open;
}

auto set_cargo_section_open_for_test( bool open ) -> void
{
    g_cargo_open = open;
}

auto preferred_panel_size( float display_w, float display_h, float font_scale ) -> panel_size
{
    const float scale = std::max( 1.0f, font_scale );
    const ImVec2 fitted = ui2::layout::fit_panel( ImVec2( display_w, display_h ),
                          ImVec2( 1160.0f * scale, 640.0f * scale ) );
    return { .width = fitted.x, .height = fitted.y };
}

auto last_layout() -> panel_layout
{
    return g_layout;
}

auto feature_button_rects_for_test() -> const std::vector<feature_button_rect> & // *NOPAD*
{
    return g_feature_button_rects;
}

auto vehicle_list_page_start() -> int
{
    sync_state();
    return g_veh_viewport.start;
}

auto vehicle_list_scroll_y() -> float
{
    return g_veh_scroll_y;
}

auto part_list_page_start() -> int
{
    sync_state();
    return g_part_viewport.start;
}

auto part_list_scroll_y() -> float
{
    return g_part_scroll_y;
}

auto collect_nearby_vehicles() -> std::vector<vehicle *>
{
    std::vector<vehicle *> result;
    if( g == nullptr ) {
        return result;
    }
    const avatar &you = get_avatar();
    const map &here = get_map();
    const tripoint_bub_ms center = you.bub_pos();
    for( int dx = -1; dx <= 1; ++dx ) {
        for( int dy = -1; dy <= 1; ++dy ) {
            const tripoint_bub_ms p = center + point( dx, dy );
            vehicle *v = veh_pointer_or_null( here.veh_at( p ) );
            if( v != nullptr &&
                std::ranges::find( result, v ) == result.end() ) {
                result.push_back( v );
            }
        }
    }
    return result;
}

auto collect_cargo_summary( const ::vehicle &v ) -> std::vector<cargo_entry>
{
    std::vector<cargo_entry> result;
    for( const vpart_reference &vpr : v.get_all_parts() ) {
        const vehicle_part &pt = vpr.part();
        if( pt.is_broken() || !vpr.info().has_flag( "CARGO" ) ) {
            continue;
        }
        const int idx = static_cast<int>( vpr.part_index() );
        cargo_entry entry;
        entry.part_index = idx;
        entry.part_name = ui2::plain_text( vpr.info().name() );
        entry.volume_ml = units::to_milliliter( v.stored_volume( idx ) );
        entry.capacity_ml = units::to_milliliter( v.max_volume( idx ) );
        for( const item *it : v.get_items( idx ) ) {
            if( it != nullptr ) {
                ++entry.item_count;
                entry.item_names.push_back( ui2::plain_text( it->tname() ) );
            }
        }
        result.push_back( std::move( entry ) );
    }
    return result;
}

auto count_damaged_parts( const ::vehicle &v ) -> int
{
    int damaged = 0;
    for( const vpart_reference &vpr : v.get_all_parts() ) {
        const vehicle_part &pt = vpr.part();
        const int max_hp = vpr.info().durability;
        if( pt.is_broken() || ( max_hp > 0 && pt.hp() < max_hp ) ) {
            ++damaged;
        }
    }
    return damaged;
}

auto has_feature( const ::vehicle &v, const std::string &feature ) -> bool
{
    for( const vpart_reference &vpr : v.get_all_parts() ) {
        if( !vpr.part().is_broken() && vpr.info().has_flag( feature ) ) {
            return true;
        }
    }
    return false;
}

auto is_feature_enabled( const ::vehicle &v, const std::string &feature ) -> bool
{
    for( const vpart_reference &vpr : v.get_all_parts() ) {
        const vehicle_part &pt = vpr.part();
        if( !pt.is_broken() && vpr.info().has_flag( feature ) && pt.enabled ) {
            return true;
        }
    }
    return false;
}

auto toggle_feature( ::vehicle &v, const std::string &feature ) -> bool
{
    if( !has_feature( v, feature ) ) {
        return false;
    }
    const bool next_state = !is_feature_enabled( v, feature );
    for( const vpart_reference &vpr : v.get_all_parts() ) {
        vehicle_part &pt = v.part( vpr.part_index() );
        if( !pt.is_broken() && vpr.info().has_flag( feature ) ) {
            pt.enabled = next_state;
        }
    }
    v.refresh();
    if( g != nullptr ) {
        get_map().invalidate_lightmap_caches();
    }
    return true;
}

auto has_deferred_action() -> bool
{
    return ui2::all_bindings::is_pending() ||
           ( g_pending_veh != nullptr && g_deferred != deferred_kind::none );
}

auto pending_deferred_kind() -> deferred_kind
{
    return g_deferred;
}

auto clear_deferred_action_for_test() -> void
{
    g_pending_veh = nullptr;
    g_pending_mount = tripoint_mnt_veh::zero();
    g_pending_feature.clear();
    g_deferred = deferred_kind::none;
}

auto take_deferred_action() -> bool
{
    if( ui2::all_bindings::is_pending() ) {
        capture_scroll_for_restore();
        ui2::all_bindings::take();
        return true;
    }
    if( g == nullptr || g_pending_veh == nullptr || g_deferred == deferred_kind::none ) {
        return false;
    }
    vehicle *target = g_pending_veh;
    const tripoint_mnt_veh pending_mount = g_pending_mount;
    const std::string pending_feature = g_pending_feature;
    const deferred_kind kind = g_deferred;
    g_pending_veh = nullptr;
    g_pending_mount = tripoint_mnt_veh::zero();
    g_pending_feature.clear();
    g_deferred = deferred_kind::none;

    // Validate the target vehicle is still present nearby before running any
    // deferred action on it.
    const std::vector<vehicle *> nearby = collect_nearby_vehicles();
    if( std::ranges::find( nearby, target ) == nearby.end() ) {
        return false;
    }

    if( kind == deferred_kind::toggle_feature ) {
        cata_imgui::legacy_popup_scope imgui_gate;
        toggle_feature( *target, pending_feature );
        capture_scroll_for_restore();
        sync_state();
        return true;
    }
    if( kind == deferred_kind::interact ) {
        cata_imgui::legacy_popup_scope imgui_gate;
        std::unique_ptr<player_activity> act =
            veh_interact::run( *target, pending_mount );
        if( act ) {
            get_avatar().assign_activity( std::move( act ) );
        }
        capture_scroll_for_restore();
        return true;
    }
    if( kind == deferred_kind::controls ) {
        cata_imgui::legacy_popup_scope imgui_gate;
        target->use_controls( get_avatar().bub_pos() );
        capture_scroll_for_restore();
        return true;
    }
    return false;
}

auto key_catalog() -> std::vector<key_entry>
{
    std::vector<key_entry> keys;
    keys.reserve( 14 );

    keys.push_back( { .id = key_id::nav_up, .group = key_group::nav,
                      .label = "↑", .action = _( "选择上一项（载具或部件）" ),
                      .bar_action = _( "上移" ), .sdl_key = SDLK_UP } );
    keys.push_back( { .id = key_id::nav_down, .group = key_group::nav,
                      .label = "↓", .action = _( "选择下一项（载具或部件）" ),
                      .bar_action = _( "下移" ), .sdl_key = SDLK_DOWN } );
    keys.push_back( { .id = key_id::page_prev, .group = key_group::nav,
                      .label = "PgUp", .action = _( "上一页" ),
                      .bar_action = _( "上页" ), .sdl_key = SDLK_PAGEUP } );
    keys.push_back( { .id = key_id::page_next, .group = key_group::nav,
                      .label = "PgDn", .action = _( "下一页" ),
                      .bar_action = _( "下页" ), .sdl_key = SDLK_PAGEDOWN } );
    keys.push_back( { .id = key_id::first_row, .group = key_group::nav,
                      .label = "Home", .action = _( "跳到首项" ),
                      .bar_action = _( "首项" ), .sdl_key = SDLK_HOME } );
    keys.push_back( { .id = key_id::last_row, .group = key_group::nav,
                      .label = "End", .action = _( "跳到末项" ),
                      .bar_action = _( "末项" ), .sdl_key = SDLK_END } );
    keys.push_back( { .id = key_id::feature_prev, .group = key_group::nav,
                      .label = "←", .action = _( "选择上一个电器开关" ),
                      .bar_action = _( "上个电器" ), .sdl_key = SDLK_LEFT } );
    keys.push_back( { .id = key_id::feature_next, .group = key_group::nav,
                      .label = "→", .action = _( "选择下一个电器开关" ),
                      .bar_action = _( "下个电器" ), .sdl_key = SDLK_RIGHT } );
    keys.push_back( { .id = key_id::focus_next, .group = key_group::list,
                      .label = "Tab / Shift+Tab",
                      .action = _( "切换焦点（受损过滤→过滤框→载具列表→改装/控制→电器→储物→部件列表→定位改装）" ),
                      .bar_action = _( "切焦点" ), .sdl_key = SDLK_TAB } );
    keys.push_back( { .id = key_id::activate_focus, .group = key_group::list,
                      .label = "Enter / Space",
                      .action = _( "激活当前焦点控件（切换过滤器/电器开关/储物清单，或打开改装/控制菜单）" ),
                      .bar_action = _( "激活" ), .sdl_key = SDLK_SPACE } );
    keys.push_back( { .id = key_id::help_keys, .group = key_group::panel,
                      .label = "F1", .action = _( "打开 / 关闭键位表" ),
                      .bar_action = _( "键位表" ), .sdl_key = SDLK_F1 } );
    keys.push_back( { .id = key_id::dismiss, .group = key_group::panel,
                      .label = "Esc", .action = _( "关闭键位表，或退出过滤输入/关闭面板" ),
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
            return ( context.focus == focus_slot::vehicle_list && context.has_vehicles ) ||
                   ( context.focus == focus_slot::part_list && context.has_parts );
        case key_id::feature_prev:
        case key_id::feature_next:
            return context.focus == focus_slot::features && context.has_features;
        case key_id::activate_focus:
            switch( context.focus ) {
                case focus_slot::damaged_only:
                    return true;
                case focus_slot::clear_filter:
                    return context.has_filter_text;
                case focus_slot::full_interact:
                case focus_slot::cargo_toggle:
                    return context.has_selected_vehicle;
                case focus_slot::controls:
                    return context.has_selected_vehicle && context.can_controls;
                case focus_slot::features:
                    return context.has_selected_vehicle && context.has_features;
                case focus_slot::locate_part:
                    return context.has_selected_vehicle && context.has_selected_part;
                default:
                    return false;
            }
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
        case key_id::feature_prev:
        case key_id::feature_next:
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
    if( context.filter_focused && !context.help_open ) {
        text = _( "输入过滤关键词…" );
    }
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
    if( g_open ) {
        sync_state();
    }
    return context_from_state();
}

auto key_for_key( int sdl_key, bool /*shift*/, const keybar_context &context )
-> std::optional<key_id>
{
    if( sdl_key == SDLK_RETURN || sdl_key == SDLK_KP_ENTER ) {
        if( key_handles( key_id::activate_focus, context ) ) {
            return key_id::activate_focus;
        }
        return std::nullopt;
    }
    if( sdl_key == SDLK_SPACE ) {
        if( !context.filter_focused && key_handles( key_id::activate_focus, context ) ) {
            return key_id::activate_focus;
        }
        return std::nullopt;
    }
    for( const key_entry &entry : key_catalog() ) {
        if( entry.id == key_id::activate_focus ) {
            continue;
        }
        if( entry.sdl_key != 0 && entry.sdl_key == sdl_key &&
            key_handles( entry.id, context ) ) {
            return entry.id;
        }
    }
    return std::nullopt;
}

auto focus_order() -> std::vector<focus_slot>
{
    return {
        focus_slot::damaged_only,
        focus_slot::filter,
        focus_slot::clear_filter,
        focus_slot::vehicle_list,
        focus_slot::full_interact,
        focus_slot::controls,
        focus_slot::features,
        focus_slot::cargo_toggle,
        focus_slot::part_list,
        focus_slot::locate_part,
    };
}

auto focus_enabled( focus_slot slot, const keybar_context &context ) -> bool
{
    switch( slot ) {
        case focus_slot::damaged_only:
        case focus_slot::filter:
        case focus_slot::vehicle_list:
            return true;
        case focus_slot::clear_filter:
            return context.has_filter_text;
        case focus_slot::full_interact:
        case focus_slot::cargo_toggle:
        case focus_slot::part_list:
            return context.has_selected_vehicle;
        case focus_slot::controls:
            return context.has_selected_vehicle && context.can_controls;
        case focus_slot::features:
            return context.has_selected_vehicle && context.has_features;
        case focus_slot::locate_part:
            return context.has_selected_vehicle && context.has_selected_part;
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
        if( order[static_cast<size_t>( i )] == current ) {
            index = i;
            break;
        }
    }
    for( int step = 0; step < count; ++step ) {
        index = ( index + ( backwards ? count - 1 : 1 ) ) % count;
        if( focus_enabled( order[static_cast<size_t>( index )], context ) ) {
            return order[static_cast<size_t>( index )];
        }
    }
    return current;
}

auto keybar_shown_text() -> std::string
{
    return g_keybar_shown;
}

auto keys_help_open() -> bool
{
    return g_help_open;
}

auto focus_ring_visible() -> bool
{
    return g_drawn_focus_ring;
}

auto focused_slot() -> focus_slot
{
    return g_focus;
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
                g_help_close_requested = true;
            } else {
                g_help_open = true;
                g_help_open_requested = true;
            }
            return true;
        case key_effect::dismiss:
            if( g_help_open ) {
                g_help_open = false;
                g_help_close_requested = true;
                return true;
            }
            if( g_focus == focus_slot::filter ) {
                g_focus = focus_enabled( g_last_list_focus, context ) ?
                          g_last_list_focus : focus_slot::vehicle_list;
                g_focus_sync = true;
                return true;
            }
            if( !ui2::shell::handle_escape( false ) ) {
                ui2::shell::close_all();
            }
            return true;
        case key_effect::activate:
            switch( g_focus ) {
                case focus_slot::damaged_only:
                    g_damaged_only = !g_damaged_only;
                    sync_state();
                    return true;
                case focus_slot::clear_filter:
                    g_filter[0] = '\0';
                    sync_state();
                    return true;
                case focus_slot::full_interact:
                    if( g_selected != nullptr ) {
                        queue_interact( *g_selected, tripoint_mnt_veh::zero() );
                        return true;
                    }
                    return false;
                case focus_slot::controls:
                    if( g_selected != nullptr && can_control_selected() ) {
                        queue_controls( *g_selected );
                        return true;
                    }
                    return false;
                case focus_slot::features:
                    if( g_selected != nullptr && !g_features.empty() &&
                        g_focused_feature >= 0 &&
                        g_focused_feature < static_cast<int>( g_features.size() ) ) {
                        queue_toggle_feature( *g_selected,
                                              g_features[static_cast<size_t>( g_focused_feature )].flag );
                        return true;
                    }
                    return false;
                case focus_slot::cargo_toggle:
                    if( g_selected != nullptr ) {
                        g_cargo_open = !g_cargo_open;
                        return true;
                    }
                    return false;
                case focus_slot::locate_part:
                    if( g_selected != nullptr && g_selected_part >= 0 &&
                        g_selected_part < g_selected->part_count() ) {
                        queue_interact( *g_selected, g_selected->part( g_selected_part ).mount );
                        return true;
                    }
                    return false;
                default:
                    return false;
            }
        case key_effect::changed:
            if( id == key_id::focus_next ) {
                g_focus = cycle_focus( g_focus, shift, context );
                if( g_focus == focus_slot::vehicle_list || g_focus == focus_slot::part_list ) {
                    g_last_list_focus = g_focus;
                }
                g_focus_sync = true;
                return true;
            }
            if( id == key_id::feature_prev || id == key_id::feature_next ) {
                if( g_features.empty() ) {
                    return false;
                }
                const int count = static_cast<int>( g_features.size() );
                if( id == key_id::feature_prev ) {
                    g_focused_feature = ( g_focused_feature + count - 1 ) % count;
                } else {
                    g_focused_feature = ( g_focused_feature + 1 ) % count;
                }
                return true;
            }
            if( g_focus == focus_slot::vehicle_list ) {
                vehicle *before = g_selected;
                switch( id ) {
                    case key_id::nav_up:
                        g_veh_viewport.move_up( g_veh_visible.size() );
                        break;
                    case key_id::nav_down:
                        g_veh_viewport.move_down( g_veh_visible.size() );
                        break;
                    case key_id::page_prev:
                        g_veh_viewport.prev_page( g_veh_visible.size() );
                        break;
                    case key_id::page_next:
                        g_veh_viewport.next_page( g_veh_visible.size() );
                        break;
                    case key_id::first_row:
                        if( !g_veh_visible.empty() ) {
                            g_veh_viewport.focus( 0 );
                        }
                        break;
                    case key_id::last_row:
                        if( !g_veh_visible.empty() ) {
                            g_veh_viewport.focus( static_cast<int>( g_veh_visible.size() ) - 1 );
                        }
                        break;
                    default:
                        return false;
                }
                update_selected_vehicle_from_view();
                g_veh_scroll_to_selection = true;
                if( g_selected != before ) {
                    sync_parts_for_selected( true );
                    ensure_focus_valid();
                }
                return true;
            }
            if( g_focus == focus_slot::part_list ) {
                switch( id ) {
                    case key_id::nav_up:
                        g_part_viewport.move_up( g_part_visible.size() );
                        break;
                    case key_id::nav_down:
                        g_part_viewport.move_down( g_part_visible.size() );
                        break;
                    case key_id::page_prev:
                        g_part_viewport.prev_page( g_part_visible.size() );
                        break;
                    case key_id::page_next:
                        g_part_viewport.next_page( g_part_visible.size() );
                        break;
                    case key_id::first_row:
                        if( !g_part_visible.empty() ) {
                            g_part_viewport.focus( 0 );
                        }
                        break;
                    case key_id::last_row:
                        if( !g_part_visible.empty() ) {
                            g_part_viewport.focus( static_cast<int>( g_part_visible.size() ) - 1 );
                        }
                        break;
                    default:
                        return false;
                }
                update_selected_part_from_view();
                g_part_scroll_to_selection = true;
                return true;
            }
            return false;
        case key_effect::overlay:
            return true;
        case key_effect::none:
            return false;
    }
    return false;
}

auto draw() -> void
{
    if( !g_open ) {
        return;
    }
    if( ui2::all_bindings::take_reopen_request() ) {
        g_help_open = true;
        g_help_open_requested = true;
        g_help_close_requested = false;
    }

    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const panel_size size = preferred_panel_size( display.x, display.y,
                            ImGui::GetStyle().FontScaleMain );
    const float workspace_top = ui2::shell::workspace_top();
    const ui2::layout::panel_placement placement = ui2::layout::centered_panel_placement( {
        .display = display,
        .size = ImVec2( size.width, size.height ),
        .top = workspace_top,
    } );
    ImGui::SetNextWindowPos( placement.pos, ImGuiCond_Always );
    ImGui::SetNextWindowSize( placement.size, ImGuiCond_Always );
    if( !ImGui::Begin( "载具总览与控制###ui2_vehicle_window", &g_open,
                       ImGuiWindowFlags_NoNavInputs ) ) {
        if( help_layer_open() ) {
            g_help_close_requested = true;
        }
        clear_layer_state();
        ImGui::End();
        return;
    }

    g_drawn_focus_ring = false;
    g_layout = {};
    {
        const ImVec2 pos = ImGui::GetWindowPos();
        const ImVec2 win = ImGui::GetWindowSize();
        g_layout.panel = layout_rect{ .x = pos.x, .y = pos.y, .width = win.x, .height = win.y };
    }

    if( g == nullptr ) {
        ImGui::TextDisabled( "世界尚未载入。" );
        ImGui::End();
        return;
    }

    const bool focus_sync_frame = begin_focus_frame();
    const ImGuiStyle &style = ImGui::GetStyle();
    const float content_width = ImGui::GetContentRegionAvail().x;

    // Top toolbar: damaged filter checkbox, text filter, clear button, vehicle count.
    if( ImGui::Checkbox( "仅看受损/损坏部件", &g_damaged_only ) ) {
        g_focus = focus_slot::damaged_only;
    }
    if( ImGui::IsItemClicked() ) {
        g_focus = focus_slot::damaged_only;
    }
    draw_focus_ring( g_focus == focus_slot::damaged_only );
    g_layout.damaged_checkbox = rect_from_last_item();

    ImGui::SameLine();
    const float filter_width = std::clamp( content_width * 0.22f, 180.0f, 250.0f );
    ImGui::SetNextItemWidth( filter_width );
    if( focus_sync_frame && g_focus == focus_slot::filter ) {
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::InputTextWithHint( "##veh_part_filter", "过滤部件名称…",
                              g_filter, IM_ARRAYSIZE( g_filter ) );
    if( ImGui::IsItemActivated() ) {
        g_focus = focus_slot::filter;
    }
    draw_focus_ring( g_focus == focus_slot::filter );
    g_layout.filter = rect_from_last_item();

    if( g_filter[0] != '\0' ) {
        ImGui::SameLine();
        if( ImGui::Button( "清空###veh_filter_clear" ) ) {
            g_filter[0] = '\0';
            g_focus = focus_slot::filter;
            g_focus_sync = true;
        }
        if( ImGui::IsItemClicked() ) {
            g_focus = focus_slot::clear_filter;
        }
        draw_focus_ring( g_focus == focus_slot::clear_filter );
        g_layout.clear_filter = rect_from_last_item();
    }

    sync_state();

    ImGui::SameLine();
    ImGui::TextDisabled( "│ 周边载具：%d 辆（3x3 范围）",
                         static_cast<int>( g_veh_source.size() ) );

    ImGui::Separator();

    const bool keybar_visible = get_option<bool>( "UI2_KEYBAR" );
    const float keybar_line = ImGui::GetTextLineHeightWithSpacing();
    const float keybar_height = keybar_visible ?
                                keybar_line * 3.0f + style.ItemSpacing.y * 4.0f : 0.0f;
    const float main_height = std::max( 1.0f,
                                        ImGui::GetContentRegionAvail().y - keybar_height );
    const float row_height = std::max( 1.0f, ImGui::GetTextLineHeightWithSpacing() );
    const float avail_width = ImGui::GetContentRegionAvail().x;
    const float veh_list_width = std::clamp( avail_width * 0.24f, 220.0f, 280.0f );

    // Left pane: nearby vehicle list through ui2::list.
    const int veh_rows_per_page = std::max( 1,
                                            static_cast<int>( ( main_height - 8.0f ) / row_height ) );
    if( g_veh_viewport.maxitems != veh_rows_per_page ) {
        g_veh_viewport.maxitems = veh_rows_per_page;
        ui2::list::clamp_view( g_veh_viewport, g_veh_visible.size() );
        update_selected_vehicle_from_view();
    }

    if( g_restore_veh_scroll ) {
        ImGui::SetNextWindowScroll( ImVec2( 0.0f, g_restore_veh_scroll_y ) );
        g_restore_veh_scroll = false;
    }
    if( ImGui::BeginChild( "##veh_list", ImVec2( veh_list_width, main_height ), true,
                           ImGuiWindowFlags_NoNavInputs ) ) {
        const ImVec2 pos = ImGui::GetWindowPos();
        const ImVec2 win = ImGui::GetWindowSize();
        g_layout.vehicle_list = layout_rect{ .x = pos.x, .y = pos.y, .width = win.x,
                                             .height = win.y };
        if( g_veh_visible.empty() ) {
            ImGui::TextDisabled( "身边 3x3 范围内没有载具。" );
            if( g_focus == focus_slot::vehicle_list ) {
                draw_focus_rect( ImVec2( pos.x + 2.0f, pos.y + 2.0f ),
                                 ImVec2( pos.x + win.x - 2.0f, pos.y + win.y - 2.0f ) );
            }
        } else {
            const int start = g_veh_viewport.start;
            const int limit = g_veh_viewport.visible_end( g_veh_visible.size() );
            const float row_width = ImGui::GetContentRegionAvail().x;
            for( int current = start; current < limit; ++current ) {
                const int source = ui2::list::true_index( g_veh_visible, current );
                if( source < 0 || source >= static_cast<int>( g_veh_rows.size() ) ) {
                    continue;
                }
                const vehicle_row &row = g_veh_rows[static_cast<size_t>( source )];
                const bool is_selected = g_veh_viewport.selected == current;
                const ui2::list::row_cells cells{
                    .name = row.name,
                    .suffix = string_format( "受损 %d", row.damaged_parts ),
                };
                const ui2::list::row_colors colors =
                    ui2::list::colors_for( is_selected,
                                           row.damaged_parts > 0 ? c_yellow : c_white,
                                           false, false, false, false );
                const ui2::list::row_event event =
                    ui2::list::draw_row( current, row_width, is_selected, cells, colors );
                if( is_selected && g_focus == focus_slot::vehicle_list ) {
                    draw_focus_ring( true );
                }
                if( event.clicked ) {
                    vehicle *before = g_selected;
                    g_veh_viewport.selected = current;
                    update_selected_vehicle_from_view();
                    g_focus = focus_slot::vehicle_list;
                    g_last_list_focus = focus_slot::vehicle_list;
                    if( g_selected != before ) {
                        sync_parts_for_selected( true );
                        ensure_focus_valid();
                    }
                }
                if( is_selected && g_veh_scroll_to_selection ) {
                    ImGui::SetScrollHereY( 0.5f );
                    g_veh_scroll_to_selection = false;
                }
            }
        }
        g_veh_scroll_y = ImGui::GetScrollY();
    }
    ImGui::EndChild();

    // Right pane: vehicle summary + electrical switches + cargo + ui2::list parts + footer.
    ImGui::SameLine();
    if( ImGui::BeginChild( "##veh_detail", ImVec2( 0.0f, main_height ), true,
                           ImGuiWindowFlags_NoNavInputs | ImGuiWindowFlags_NoScrollbar ) ) {
        {
            const ImVec2 pos = ImGui::GetWindowPos();
            const ImVec2 win = ImGui::GetWindowSize();
            g_layout.detail = layout_rect{ .x = pos.x, .y = pos.y, .width = win.x,
                                           .height = win.y };
        }
        if( g_selected == nullptr ) {
            ImGui::TextDisabled( "选择左侧载具查看总览与控制。" );
        } else {
            vehicle &v = *g_selected;
            avatar &you = get_avatar();
            const float detail_inner_h = std::max( 1.0f, ImGui::GetContentRegionAvail().y );
            const float footer_height =
                std::max( 34.0f, ImGui::GetFrameHeightWithSpacing() + style.WindowPadding.y );
            const float max_summary_height = std::max( 120.0f, detail_inner_h * 0.44f );
            const float min_parts_height = std::max( 110.0f, detail_inner_h * 0.40f );
            const float summary_height =
                std::min( max_summary_height,
                          std::max( 96.0f, detail_inner_h - min_parts_height - footer_height -
                                    style.ItemSpacing.y * 2.0f ) );

            if( ImGui::BeginChild( "##veh_summary", ImVec2( 0.0f, summary_height ), false,
                                   ImGuiWindowFlags_NoNavInputs ) ) {
                {
                    const ImVec2 pos = ImGui::GetWindowPos();
                    const ImVec2 win = ImGui::GetWindowSize();
                    g_layout.summary = layout_rect{ .x = pos.x, .y = pos.y, .width = win.x,
                                                    .height = win.y };
                }
                const int damaged = count_damaged_parts( v );
                const auto mass_kg = units::to_kilogram( v.total_mass() );
                const std::string clean_name = ui2::plain_text( v.name );
                ImGui::TextColored( ImVec4( 0.65f, 0.88f, 1.0f, 1.0f ), "%s",
                                    clean_name.c_str() );

                const float full_btn_w =
                    ImGui::CalcTextSize( "打开完整改装界面…" ).x + style.FramePadding.x * 2.0f;
                const bool show_controls = v.player_in_control( you );
                const float ctrl_btn_w = show_controls ?
                                         ImGui::CalcTextSize( "车辆控制菜单…" ).x +
                                         style.FramePadding.x * 2.0f + style.ItemSpacing.x : 0.0f;
                const float title_right =
                    ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
                if( ImGui::GetItemRectMax().x + style.ItemSpacing.x + full_btn_w + ctrl_btn_w <=
                    title_right ) {
                    ImGui::SameLine();
                }
                if( ImGui::Button( "打开完整改装界面…###veh_full_interact" ) ) {
                    g_focus = focus_slot::full_interact;
                    queue_interact( v, tripoint_mnt_veh::zero() );
                }
                if( ImGui::IsItemClicked() ) {
                    g_focus = focus_slot::full_interact;
                }
                draw_focus_ring( g_focus == focus_slot::full_interact );

                if( show_controls ) {
                    ImGui::SameLine();
                    if( ImGui::Button( "车辆控制菜单…###veh_controls" ) ) {
                        g_focus = focus_slot::controls;
                        queue_controls( v );
                    }
                    if( ImGui::IsItemClicked() ) {
                        g_focus = focus_slot::controls;
                    }
                    draw_focus_ring( g_focus == focus_slot::controls );
                }

                ImGui::TextWrapped(
                    "速度：%d / 安全速度 %d  │  总质量：%lld kg  │  受损部件：%d  │  引擎：%s",
                    v.velocity, v.safe_velocity(),
                    static_cast<long long>( mass_kg ), damaged,
                    v.engine_on ? "运行中" : "熄火" );

                draw_feature_buttons( v );

                const std::map<itype_id, int> fuels = v.fuels_left();
                if( fuels.empty() ) {
                    ImGui::TextDisabled( "燃料/能源：无" );
                } else {
                    std::string fuel_line;
                    for( const auto &kv : fuels ) {
                        const int cap = v.fuel_capacity( kv.first );
                        if( !fuel_line.empty() ) {
                            fuel_line += "  │  ";
                        }
                        fuel_line += string_format( "%s：%d / %d",
                                                    kv.first->nname( kv.second ),
                                                    kv.second, cap );
                    }
                    ImGui::TextWrapped( "燃料/能源：%s", fuel_line.c_str() );
                }

                const std::vector<cargo_entry> cargos = collect_cargo_summary( v );
                const std::string cargo_btn_label =
                    string_format( "%s 载具储物清单 (%zu)###veh_cargo_header",
                                   g_cargo_open ? "▼" : "▶", cargos.size() );
                if( ImGui::Button( cargo_btn_label.c_str() ) ) {
                    g_cargo_open = !g_cargo_open;
                    g_focus = focus_slot::cargo_toggle;
                }
                if( ImGui::IsItemClicked() ) {
                    g_focus = focus_slot::cargo_toggle;
                }
                draw_focus_ring( g_focus == focus_slot::cargo_toggle );
                if( g_cargo_open ) {
                    if( cargos.empty() ) {
                        ImGui::TextDisabled( "该载具没有可用储物格。" );
                    } else {
                        for( const cargo_entry &ce : cargos ) {
                            ImGui::BulletText( "%s：%.2f / %.2f L (%d 件)",
                                               ce.part_name.c_str(),
                                               static_cast<double>( ce.volume_ml ) / 1000.0,
                                               static_cast<double>( ce.capacity_ml ) / 1000.0,
                                               ce.item_count );
                            for( const std::string &iname : ce.item_names ) {
                                const std::string plain = ui2::plain_text( iname );
                                if( contains_ci( plain, g_filter ) ) {
                                    ImGui::TextWrapped( "    · %s", plain.c_str() );
                                }
                            }
                        }
                    }
                }
            }
            ImGui::EndChild();

            ImGui::Separator();

            const float parts_height =
                std::max( 1.0f, ImGui::GetContentRegionAvail().y - footer_height -
                          style.ItemSpacing.y );
            const int part_rows_per_page =
                std::max( 1, static_cast<int>( ( parts_height - 8.0f ) / row_height ) );
            if( g_part_viewport.maxitems != part_rows_per_page ) {
                g_part_viewport.maxitems = part_rows_per_page;
                ui2::list::clamp_view( g_part_viewport, g_part_visible.size() );
                update_selected_part_from_view();
            }

            if( g_restore_part_scroll ) {
                ImGui::SetNextWindowScroll( ImVec2( 0.0f, g_restore_part_scroll_y ) );
                g_restore_part_scroll = false;
            }
            if( ImGui::BeginChild( "##veh_parts_list", ImVec2( 0.0f, parts_height ), true,
                                   ImGuiWindowFlags_NoNavInputs ) ) {
                const ImVec2 pos = ImGui::GetWindowPos();
                const ImVec2 win = ImGui::GetWindowSize();
                g_layout.part_list = layout_rect{ .x = pos.x, .y = pos.y, .width = win.x,
                                                  .height = win.y };
                if( g_part_visible.empty() ) {
                    ImGui::TextDisabled( "%s", empty_parts_text_internal().c_str() );
                    if( g_focus == focus_slot::part_list ) {
                        draw_focus_rect( ImVec2( pos.x + 2.0f, pos.y + 2.0f ),
                                         ImVec2( pos.x + win.x - 2.0f, pos.y + win.y - 2.0f ) );
                    }
                } else {
                    const int start = g_part_viewport.start;
                    const int limit = g_part_viewport.visible_end( g_part_visible.size() );
                    const float row_width = ImGui::GetContentRegionAvail().x;
                    for( int current = start; current < limit; ++current ) {
                        const int source = ui2::list::true_index( g_part_visible, current );
                        if( source < 0 || source >= static_cast<int>( g_part_rows.size() ) ) {
                            continue;
                        }
                        const part_row &row = g_part_rows[static_cast<size_t>( source )];
                        const bool is_selected = g_part_viewport.selected == current;
                        const ui2::list::row_cells cells = part_row_cells( row );
                        const ui2::list::row_colors colors =
                            ui2::list::colors_for( is_selected, part_row_color( row ),
                                                   false, false, false, false );
                        const ui2::list::row_event event =
                            ui2::list::draw_row( current, row_width, is_selected, cells, colors );
                        if( is_selected && g_focus == focus_slot::part_list ) {
                            draw_focus_ring( true );
                        }
                        if( event.clicked ) {
                            g_part_viewport.selected = current;
                            update_selected_part_from_view();
                            g_focus = focus_slot::part_list;
                            g_last_list_focus = focus_slot::part_list;
                        }
                        if( is_selected && g_part_scroll_to_selection ) {
                            ImGui::SetScrollHereY( 0.5f );
                            g_part_scroll_to_selection = false;
                        }
                    }
                }
                g_part_scroll_y = ImGui::GetScrollY();
            }
            ImGui::EndChild();

            if( ImGui::BeginChild( "##veh_part_footer", ImVec2( 0.0f, footer_height ), false,
                                   ImGuiWindowFlags_NoNavInputs | ImGuiWindowFlags_NoScrollbar ) ) {
                const ImVec2 pos = ImGui::GetWindowPos();
                const ImVec2 win = ImGui::GetWindowSize();
                g_layout.part_footer = layout_rect{ .x = pos.x, .y = pos.y, .width = win.x,
                                                    .height = win.y };
                const std::optional<part_row> selected_row = selected_part_row_internal();
                if( !selected_row.has_value() ) {
                    ImGui::TextDisabled( "选择上方部件查看详情并定位改装。" );
                } else {
                    const part_row &pt = *selected_row;
                    if( ImGui::Button( "定位改装…###selected_part_goto" ) ) {
                        g_focus = focus_slot::locate_part;
                        if( pt.part_index >= 0 && pt.part_index < v.part_count() ) {
                            queue_interact( v, v.part( pt.part_index ).mount );
                        }
                    }
                    if( ImGui::IsItemClicked() ) {
                        g_focus = focus_slot::locate_part;
                    }
                    draw_focus_ring( g_focus == focus_slot::locate_part );
                    g_layout.locate_button = rect_from_last_item();

                    ImGui::SameLine();
                    const float info_width = std::max( 1.0f, ImGui::GetContentRegionAvail().x );
                    const ui2::list::row_cells footer_cells{
                        .name = pt.name,
                        .suffix = string_format( "耐久：%d/%d │ 状态：%s",
                                                 pt.hp, pt.max_hp, part_status_label( pt ) ),
                    };
                    const auto measure = []( const std::string &s ) -> float {
                        return ImGui::CalcTextSize( s.c_str() ).x;
                    };
                    const ui2::list::row_layout laid =
                        ui2::list::layout_row( footer_cells, info_width, measure );
                    ImGui::TextUnformatted(
                        string_format( "%s  %s", laid.name.text, laid.suffix.text ).c_str() );
                }
            }
            ImGui::EndChild();
        }
    }
    ImGui::EndChild();

    draw_key_table( display );

    const keybar_context key_context = context_from_state();
    g_keybar_shown.clear();
    if( keybar_visible ) {
        g_keybar_shown = keybar_text( key_context );
        ImGui::Separator();
        ImGui::TextWrapped( "%s", g_keybar_shown.c_str() );
        g_layout.keybar = rect_from_last_item();
    }

    ImGui::End();

    if( !g_open ) {
        clear_layer_state();
    }
}

} // namespace veh
} // namespace ui2

#endif // TILES
