#if defined( TILES )
#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>
#endif

#include "cata_imgui_ui2_zone.h"

#if defined( TILES )

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <optional>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

#include "avatar.h"
#include "cata_imgui_ui2_aim.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_layout.h"
#include "cata_imgui_ui2_list.h"
#include "cata_imgui_ui2_shell.h"
#include "clzones.h"
#include "faction.h"
#include "game.h"
#include "messages.h"
#include "options.h"
#include "popup.h"
#include "translations.h"

namespace
{

bool g_open = false;
zone_data *g_selected = nullptr;
zone_data *g_toggle_request = nullptr;
zone_data *g_delete_candidate = nullptr;
zone_data *g_delete_request = nullptr;
bool g_delete_confirm_open = false;
bool g_open_delete_popup = false;
bool g_delete_popup_close_requested = false;
char g_filter[64] = "";

bool g_selecting = false;
bool g_map_select_request = false;
bool g_map_select_for_edit = false;
zone_data *g_edit_target = nullptr;
bool g_has_pending_rect = false;
tripoint_abs_ms g_pending_start;
tripoint_abs_ms g_pending_end;
char g_new_name[96] = "新区域";
zone_type_id g_new_type;
char g_type_filter[64] = "";
zone_data *g_rename_for = nullptr;
char g_rename[96] = "";

std::vector<ui2::zone::zone_row> g_row_data;
std::vector<zone_data *> g_row_zones;
std::vector<int> g_visible;
std::string g_applied_filter;
ui2::list::viewport g_viewport;
ui2::list::viewport g_type_viewport;
ui2::zone::focus_slot g_focus = ui2::zone::focus_slot::list;
bool g_focus_sync = false;
bool g_scroll_to_selection = false;
float g_list_scroll_y = 0.0f;
bool g_drawn_focus_ring = false;
std::string g_keybar_shown;
ui2::zone::panel_layout g_layout;

struct type_option {
    std::string name;
    zone_type_id id;
};
std::vector<type_option> g_type_options;
std::vector<int> g_type_visible;
bool g_type_list_open = false;
bool g_type_open_requested = false;
bool g_type_close_requested = false;
bool g_type_scroll_to_selection = false;

/// List selection and scroll captured before a new pending rectangle opens, so
/// cancelling creation restores the exact pre-selection row and scroll state.
struct list_snapshot {
    bool valid = false;
    zone_data *selected = nullptr;
    int selected_display = 0;
    int page_start = 0;
    int maxitems = 0;
    float scroll_y = 0.0f;
};
list_snapshot g_pre_pending;
bool g_restore_list_scroll = false;
float g_restore_scroll_y = 0.0f;

// F1 key table: an ImGui modal owned by this panel, mirroring missions and
// character. The event layer records the open/close request; draw() raises or
// dismisses the popup, and the logical flags mirror the popup so dispatch sees
// what the player sees.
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

auto context_from_state() -> ui2::zone::keybar_context
{
    ui2::zone::keybar_context context;
    context.has_rows = !g_visible.empty();
    context.pending_rect = g_has_pending_rect;
    context.has_selection = g_selected != nullptr;
    context.text_focused = g_focus == ui2::zone::focus_slot::filter ||
                           g_focus == ui2::zone::focus_slot::new_name ||
                           g_focus == ui2::zone::focus_slot::type_filter ||
                           g_focus == ui2::zone::focus_slot::rename;
    context.selecting = g_selecting;
    context.confirm_open = g_delete_confirm_open;
    context.help_open = help_layer_open();
    context.focus = g_focus;
    context.type_list_open = g_type_list_open;
    return context;
}

auto input_hint_for_focus( ui2::zone::focus_slot focus ) -> const char *
{
    switch( focus ) {
        case ui2::zone::focus_slot::new_name:
            return _( "输入新区域名称…" );
        case ui2::zone::focus_slot::type_filter:
            return _( "输入类型关键词…" );
        case ui2::zone::focus_slot::rename:
            return _( "输入新名称…" );
        case ui2::zone::focus_slot::filter:
        default:
            return _( "输入过滤关键词…" );
    }
}

auto bar_action_for( const ui2::zone::key_entry &entry,
                     const ui2::zone::keybar_context &context ) -> std::string
{
    if( entry.id == ui2::zone::key_id::dismiss ) {
        if( context.selecting ) {
            return _( "取消框选" );
        }
        if( context.help_open ) {
            return _( "关闭键位表" );
        }
        if( context.confirm_open ) {
            return _( "取消删除" );
        }
        if( context.type_list_open ) {
            return _( "关闭类型列表" );
        }
        if( context.text_focused ) {
            return _( "退出输入" );
        }
        return entry.bar_action;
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

auto rect_from_last_item() -> ui2::zone::layout_rect
{
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    return ui2::zone::layout_rect{
        .x = min.x, .y = min.y, .width = std::max( 0.0f, max.x - min.x ),
        .height = std::max( 0.0f, max.y - min.y )
    };
}

auto update_selected_from_view() -> void
{
    const int source = ui2::list::true_index( g_visible, g_viewport.selected );
    if( source < 0 || source >= static_cast<int>( g_row_zones.size() ) ) {
        g_selected = nullptr;
        return;
    }
    g_selected = g_row_zones[static_cast<size_t>( source )];
}

auto ensure_focus_valid() -> void
{
    const ui2::zone::keybar_context context = context_from_state();
    if( ui2::zone::focus_enabled( g_focus, context ) ) {
        return;
    }
    g_focus = ui2::zone::cycle_focus( g_focus, false, context );
    g_focus_sync = true;
}

auto sync_state() -> void
{
    zone_manager &mgr = zone_manager::get_manager();
    std::vector<zone_data *> next_zones;
    std::vector<ui2::zone::zone_row> next_rows;
    const auto zones = mgr.get_zones();
    next_zones.reserve( zones.size() );
    next_rows.reserve( zones.size() );
    for( const zone_manager::ref_zone_data ref : zones ) {
        zone_data &z = ref.get();
        const std::string type_name = mgr.get_name_from_type( z.get_type() );
        next_zones.push_back( &z );
        next_rows.push_back( ui2::zone::zone_row{
            .name = z.get_name(),
            .type_id = z.get_type().c_str(),
            .type_name = type_name,
            .enabled = z.get_enabled(),
        } );
    }

    const std::string query( g_filter );
    const bool query_changed = query != g_applied_filter;
    zone_data *old_selected = g_selected;
    std::vector<int> next_visible = ui2::zone::visible_indices( next_rows, query );

    int preserved_display = -1;
    if( old_selected != nullptr ) {
        for( size_t i = 0; i < next_zones.size(); ++i ) {
            if( next_zones[i] != old_selected ) {
                continue;
            }
            const auto it = std::ranges::find( next_visible, static_cast<int>( i ) );
            if( it != next_visible.end() ) {
                preserved_display = static_cast<int>( it - next_visible.begin() );
            }
            break;
        }
    }

    g_row_zones = std::move( next_zones );
    g_row_data = std::move( next_rows );
    g_visible = std::move( next_visible );
    g_applied_filter = query;

    if( g_visible.empty() ) {
        ui2::list::reset_view( g_viewport );
        g_selected = nullptr;
        g_rename_for = nullptr;
        ensure_focus_valid();
        return;
    }
    if( preserved_display >= 0 ) {
        g_viewport.selected = preserved_display;
        if( query_changed ) {
            const int page = std::max( 1, g_viewport.maxitems );
            g_viewport.start = ( preserved_display / page ) * page;
        }
    } else {
        ui2::list::reset_view( g_viewport );
    }
    ui2::list::clamp_view( g_viewport, g_visible.size() );
    update_selected_from_view();
    ensure_focus_valid();
}

auto clear_layer_state() -> void
{
    g_help_open = false;
    g_help_open_requested = false;
    g_help_close_requested = false;
    g_help_popup_id = 0;
    g_delete_confirm_open = false;
    g_open_delete_popup = false;
    g_delete_popup_close_requested = false;
    g_delete_candidate = nullptr;
    g_has_pending_rect = false;
    g_pre_pending = {};
    g_restore_list_scroll = false;
    g_type_filter[0] = '\0';
    g_type_list_open = false;
    g_type_open_requested = false;
    g_type_close_requested = false;
    g_type_scroll_to_selection = false;
    g_keybar_shown.clear();
    g_scroll_to_selection = false;
    g_focus_sync = false;
    g_drawn_focus_ring = false;
}

auto cancel_delete_internal() -> void
{
    g_delete_confirm_open = false;
    g_open_delete_popup = false;
    g_delete_popup_close_requested = true;
    g_delete_candidate = nullptr;
}

auto display_for_zone( zone_data *zone ) -> int
{
    if( zone == nullptr ) {
        return -1;
    }
    for( int display = 0; display < static_cast<int>( g_visible.size() ); ++display ) {
        const int source = g_visible[static_cast<size_t>( display )];
        if( source >= 0 && source < static_cast<int>( g_row_zones.size() ) &&
            g_row_zones[static_cast<size_t>( source )] == zone ) {
            return display;
        }
    }
    return -1;
}

auto capture_pre_pending_snapshot() -> void
{
    if( g_pre_pending.valid ) {
        return;
    }
    if( g_open ) {
        sync_state();
    }
    g_pre_pending = list_snapshot{
        .valid = true,
        .selected = g_selected,
        .selected_display = g_viewport.selected,
        .page_start = g_viewport.start,
        .maxitems = g_viewport.maxitems,
        .scroll_y = g_list_scroll_y,
    };
}

auto refresh_type_options() -> void
{
    zone_manager &mgr = zone_manager::get_manager();
    g_type_options.clear();
    for( const auto &entry : mgr.get_types() ) {
        g_type_options.push_back( type_option{ .name = entry.second.name(), .id = entry.first } );
    }
    std::sort( g_type_options.begin(), g_type_options.end(),
    []( const type_option &lhs, const type_option &rhs ) {
        if( lhs.name != rhs.name ) {
            return lhs.name < rhs.name;
        }
        return lhs.id < rhs.id;
    } );
    const auto keep_type = []( size_t index ) {
        const type_option &entry = g_type_options[index];
        return contains_ci( entry.name + " " + entry.id.c_str(), g_type_filter );
    };
    g_type_visible = ui2::list::filtered_indices( g_type_options.size(), keep_type );
}

auto cancel_pending_rect_internal() -> void
{
    if( !g_has_pending_rect ) {
        return;
    }
    g_has_pending_rect = false;
    g_type_filter[0] = '\0';
    g_type_list_open = false;
    g_type_close_requested = false;
    g_type_scroll_to_selection = false;
    if( g_pre_pending.valid ) {
        if( g_open ) {
            sync_state();
        }
        int display = display_for_zone( g_pre_pending.selected );
        if( display < 0 && g_pre_pending.selected == nullptr ) {
            display = -1;
        }
        if( display < 0 && g_pre_pending.selected_display >= 0 &&
            g_pre_pending.selected_display < static_cast<int>( g_visible.size() ) ) {
            display = g_pre_pending.selected_display;
        }
        if( display >= 0 ) {
            g_viewport.selected = display;
            g_viewport.start = g_pre_pending.page_start;
            if( g_pre_pending.maxitems > 0 ) {
                g_viewport.maxitems = g_pre_pending.maxitems;
            }
            update_selected_from_view();
        }
        g_list_scroll_y = g_pre_pending.scroll_y;
        g_restore_list_scroll = true;
        g_restore_scroll_y = g_pre_pending.scroll_y;
    }
    g_pre_pending = {};
    switch( g_focus ) {
        case ui2::zone::focus_slot::new_name:
        case ui2::zone::focus_slot::type_filter:
        case ui2::zone::focus_slot::create_zone:
        case ui2::zone::focus_slot::cancel_pending:
            g_focus = ui2::zone::focus_slot::list;
            g_focus_sync = true;
            break;
        default:
            break;
    }
    ensure_focus_valid();
}

auto toggle_zone_internal( zone_data &z ) -> void
{
    const bool enabled = !z.get_enabled();
    z.set_enabled( enabled );
    zone_manager &mgr = zone_manager::get_manager();
    mgr.zone_edited( z );
    mgr.save_zones();
    add_msg( m_info, "区域“%s”已%s。", z.get_name(), enabled ? "启用" : "停用" );
}

auto process_toggle_request() -> void
{
    if( g_toggle_request == nullptr ) {
        return;
    }
    zone_data &z = *g_toggle_request;
    g_toggle_request = nullptr;
    toggle_zone_internal( z );
}

auto process_delete_request() -> void
{
    if( g_delete_request == nullptr ) {
        return;
    }
    zone_data *target = g_delete_request;
    g_delete_request = nullptr;
    g_delete_candidate = nullptr;
    zone_manager &mgr = zone_manager::get_manager();
    bool found = false;
    for( const zone_manager::ref_zone_data ref : mgr.get_zones() ) {
        if( &ref.get() == target ) {
            found = true;
            break;
        }
    }
    if( !found ) {
        return;
    }
    const std::string name = target->get_name();
    if( mgr.remove( *target ) ) {
        mgr.save_zones();
        if( g_selected == target ) {
            g_selected = nullptr;
            g_rename_for = nullptr;
        }
        add_msg( m_info, "区域“%s”已删除。", name );
    } else {
        add_msg( m_warning, "区域“%s”删除失败。", name );
    }
}

auto create_pending_zone() -> bool
{
    if( g == nullptr ) {
        return false;
    }
    if( g_new_name[0] == '\0' || g_new_type.is_empty() ) {
        add_msg( m_warning, _( "区域名称与类型不能为空。" ) );
        return false;
    }
    zone_manager &mgr = zone_manager::get_manager();
    const std::string created_name = g_new_name;
    mgr.add( created_name, g_new_type, g->u.get_faction()->id, false, true,
             g_pending_start, g_pending_end, nullptr );
    mgr.cache_data();
    mgr.save_zones();
    add_msg( m_info, _( "区域“%s”已创建。" ), created_name.c_str() );
    g_has_pending_rect = false;
    g_pre_pending = {};
    g_type_filter[0] = '\0';
    g_type_list_open = false;
    g_selected = nullptr;
    g_rename_for = nullptr;
    g_focus = ui2::zone::focus_slot::list;
    g_focus_sync = true;
    sync_state();
    return true;
}

auto apply_rename( zone_data &z ) -> bool
{
    if( g_rename[0] == '\0' ) {
        add_msg( m_warning, _( "区域名称不能为空。" ) );
        return false;
    }
    z.set_name( g_rename );
    zone_manager &mgr = zone_manager::get_manager();
    mgr.zone_edited( z );
    mgr.save_zones();
    add_msg( m_info, _( "区域已重命名为“%s”。" ), g_rename );
    sync_state();
    return true;
}

auto request_map_select_new() -> void
{
    g_selecting = true;
    g_map_select_request = true;
    g_map_select_for_edit = false;
    g_edit_target = nullptr;
    if( ui2::aim::is_open() ) {
        ui2::aim::toggle();
    }
    add_msg( m_info, _( "在地图上点击两次选择区域范围，Esc 取消。" ) );
}

auto request_map_select_edit( zone_data &z ) -> void
{
    g_selecting = true;
    g_map_select_request = true;
    g_map_select_for_edit = true;
    g_edit_target = &z;
    if( ui2::aim::is_open() ) {
        ui2::aim::toggle();
    }
    add_msg( m_info, _( "在地图上重新框选“%s”的范围。" ), z.get_name() );
}

auto cancel_map_select_internal( bool announce ) -> void
{
    if( !g_selecting && !g_map_select_request ) {
        return;
    }
    g_selecting = false;
    g_map_select_request = false;
    g_map_select_for_edit = false;
    g_edit_target = nullptr;
    if( announce ) {
        add_msg( m_info, _( "已取消区域框选。" ) );
    }
}

auto request_delete_confirm( zone_data &z ) -> void
{
    g_delete_candidate = &z;
    g_delete_confirm_open = true;
    g_open_delete_popup = true;
    g_delete_popup_close_requested = false;
}

auto empty_state_internal() -> std::string
{
    return g_visible.empty() ? std::string( "没有匹配的区域。" ) : std::string();
}

auto selected_zone_internal() -> zone_data *
{
    return g_selected;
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

auto input_focused_now( bool focus_sync_frame, ui2::zone::focus_slot slot ) -> bool
{
    return focus_sync_frame && g_focus == slot;
}

} // namespace

namespace ui2
{
namespace zone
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

bool is_open()
{
    return g_open;
}

auto is_selecting() -> bool
{
    return g_selecting;
}

void cancel_map_select()
{
    cancel_map_select_internal( true );
}

void toggle()
{
    set_open( !g_open );
}

void set_open( bool open )
{
    g_open = open;
    if( !open ) {
        cancel_map_select_internal( false );
        clear_layer_state();
    } else {
        g_focus = focus_slot::list;
        g_focus_sync = true;
        g_drawn_focus_ring = false;
    }
}

void reset_session()
{
    g_open = false;
    g_selected = nullptr;
    g_toggle_request = nullptr;
    g_delete_candidate = nullptr;
    g_delete_request = nullptr;
    g_delete_confirm_open = false;
    g_open_delete_popup = false;
    g_delete_popup_close_requested = false;
    g_filter[0] = '\0';

    g_selecting = false;
    g_map_select_request = false;
    g_map_select_for_edit = false;
    g_edit_target = nullptr;
    g_has_pending_rect = false;
    std::snprintf( g_new_name, sizeof( g_new_name ), "%s", "新区域" );
    g_new_type = zone_type_id();
    g_type_filter[0] = '\0';
    g_rename_for = nullptr;
    g_rename[0] = '\0';

    g_row_data.clear();
    g_row_zones.clear();
    g_visible.clear();
    g_applied_filter.clear();
    g_viewport = {};
    g_type_viewport = {};
    g_type_options.clear();
    g_type_visible.clear();
    g_type_list_open = false;
    g_type_open_requested = false;
    g_type_close_requested = false;
    g_type_scroll_to_selection = false;
    g_pre_pending = {};
    g_restore_list_scroll = false;
    g_restore_scroll_y = 0.0f;
    g_focus = focus_slot::list;
    g_focus_sync = false;
    g_scroll_to_selection = false;
    g_list_scroll_y = 0.0f;
    g_drawn_focus_ring = false;
    g_keybar_shown.clear();
    g_layout = {};

    g_help_open = false;
    g_help_open_requested = false;
    g_help_close_requested = false;
    g_help_popup_id = 0;
}

auto preferred_panel_size( float display_w, float display_h, float font_scale ) -> panel_size
{
    const float scale = std::max( 1.0f, font_scale );
    const ImVec2 fitted = ui2::layout::fit_panel( ImVec2( display_w, display_h ),
                          ImVec2( 1180.0f * scale, 600.0f * scale ) );
    return { .width = fitted.x, .height = fitted.y };
}

auto visible_indices( const std::vector<zone_row> &rows, const std::string &query )
-> std::vector<int>
{
    const auto keep = [&rows, &query]( size_t index ) {
        const zone_row &row = rows[index];
        return contains_ci( row.name + " " + row.type_name + " " + row.type_id, query );
    };
    return ui2::list::filtered_indices( rows.size(), keep );
}

void set_filter_for_test( const std::string &query )
{
    std::snprintf( g_filter, sizeof( g_filter ), "%s", query.c_str() );
}

auto filter_text() -> std::string
{
    return std::string( g_filter );
}

void set_type_filter_for_test( const std::string &query )
{
    std::snprintf( g_type_filter, sizeof( g_type_filter ), "%s", query.c_str() );
}

auto visible_type_names() -> std::vector<std::string>
{
    refresh_type_options();
    std::vector<std::string> names;
    names.reserve( g_type_visible.size() );
    for( const int source : g_type_visible ) {
        if( source >= 0 && source < static_cast<int>( g_type_options.size() ) ) {
            names.push_back( g_type_options[static_cast<size_t>( source )].name );
        }
    }
    return names;
}

auto selected_type_id() -> std::string
{
    return g_new_type.is_empty() ? std::string() : std::string( g_new_type.c_str() );
}

auto selected_type_name() -> std::string
{
    if( g_new_type.is_empty() ) {
        return {};
    }
    return zone_manager::get_manager().get_name_from_type( g_new_type );
}

auto type_list_open() -> bool
{
    return g_type_list_open;
}

auto type_list_page_start() -> int
{
    return g_type_viewport.start;
}

auto type_list_selected_index() -> int
{
    return g_type_visible.empty() ? -1 : g_type_viewport.selected;
}

void open_type_list_for_test()
{
    refresh_type_options();
    g_type_open_requested = true;
}

auto new_name_text() -> std::string
{
    return std::string( g_new_name );
}

auto rename_text() -> std::string
{
    return std::string( g_rename );
}

void set_rename_for_test( const std::string &name )
{
    std::snprintf( g_rename, sizeof( g_rename ), "%s", name.c_str() );
}

auto visible_zone_names() -> std::vector<std::string>
{
    sync_state();
    std::vector<std::string> names;
    names.reserve( g_visible.size() );
    for( const int source : g_visible ) {
        if( source >= 0 && source < static_cast<int>( g_row_data.size() ) ) {
            names.push_back( g_row_data[static_cast<size_t>( source )].name );
        }
    }
    return names;
}

auto selected_zone_name() -> std::string
{
    sync_state();
    zone_data *selected = selected_zone_internal();
    return selected != nullptr ? selected->get_name() : std::string();
}

auto selected_zone_index() -> int
{
    sync_state();
    return g_visible.empty() ? -1 : g_viewport.selected;
}

auto empty_state_text() -> std::string
{
    sync_state();
    return empty_state_internal();
}

void set_pending_rect_for_test( const tripoint_abs_ms &start, const tripoint_abs_ms &end )
{
    if( !g_has_pending_rect ) {
        capture_pre_pending_snapshot();
    }
    g_pending_start = start;
    g_pending_end = end;
    g_has_pending_rect = true;
    if( g_new_type.is_empty() ) {
        g_new_type = zone_type_id( "AUTO_DRINK" );
    }
    refresh_type_options();
    ensure_focus_valid();
}

auto pending_rect_open() -> bool
{
    return g_has_pending_rect;
}

auto delete_confirm_open() -> bool
{
    return g_delete_confirm_open;
}

void cancel_delete_confirm()
{
    cancel_delete_internal();
}

auto last_layout() -> panel_layout
{
    return g_layout;
}

auto list_scroll_y() -> float
{
    return g_list_scroll_y;
}

auto list_page_start() -> int
{
    sync_state();
    return g_viewport.start;
}

auto has_deferred_action() -> bool
{
    return g_map_select_request || ui2::all_bindings::is_pending();
}

auto take_map_select_request() -> bool
{
    if( !g_map_select_request ) {
        return false;
    }
    g_map_select_request = false;
    return true;
}

auto take_deferred_action() -> bool
{
    if( ui2::all_bindings::is_pending() ) {
        ui2::all_bindings::take();
        return true;
    }
    return false;
}

void run_map_select_flow()
{
    if( g == nullptr ) {
        cancel_map_select_internal( false );
        return;
    }
    static_popup popup;
    popup.on_top( true );
    popup.message( "%s", _( "框选区域：请选择起点。" ) );

    auto center = g->u.bub_pos() + g->u.view_offset;
    const look_around_result first = g->look_around( false, center, center, false, true, false );
    if( !first.position ) {
        cancel_map_select_internal( true );
        g_open = true;
        return;
    }

    popup.message( "%s", _( "框选区域：请选择终点。" ) );
    const look_around_result second = g->look_around( false, center, *first.position,
            true, true, false );
    if( !second.position ) {
        cancel_map_select_internal( true );
        g_open = true;
        return;
    }

    const tripoint_bub_ms low( std::min( first.position->x(), second.position->x() ),
                               std::min( first.position->y(), second.position->y() ),
                               std::min( first.position->z(), second.position->z() ) );
    const tripoint_bub_ms high( std::max( first.position->x(), second.position->x() ),
                                std::max( first.position->y(), second.position->y() ),
                                std::max( first.position->z(), second.position->z() ) );
    const tripoint_abs_ms start = bub_to_abs( low );
    const tripoint_abs_ms end = bub_to_abs( high );

    if( g_map_select_for_edit && g_edit_target != nullptr ) {
        zone_data *target = g_edit_target;
        zone_manager &mgr = zone_manager::get_manager();
        bool alive = false;
        for( const zone_manager::ref_zone_data ref : mgr.get_zones() ) {
            if( &ref.get() == target ) {
                alive = true;
                break;
            }
        }
        if( alive ) {
            target->set_position( { start, end } );
            mgr.zone_edited( *target );
            mgr.save_zones();
            g_selected = target;
            add_msg( m_info, _( "区域“%s”的范围已更新。" ), target->get_name() );
        }
        g_selecting = false;
        g_map_select_for_edit = false;
        g_edit_target = nullptr;
        g_open = true;
        g_focus = focus_slot::list;
        g_focus_sync = true;
        return;
    }

    if( !g_has_pending_rect ) {
        capture_pre_pending_snapshot();
    }
    g_pending_start = start;
    g_pending_end = end;
    g_has_pending_rect = true;
    g_selecting = false;
    g_map_select_for_edit = false;
    g_edit_target = nullptr;
    g_open = true;
    g_type_filter[0] = '\0';
    refresh_type_options();
    if( g_new_type.is_empty() ) {
        g_new_type = zone_type_id( "AUTO_DRINK" );
    }
    g_focus = focus_slot::new_name;
    g_focus_sync = true;
    add_msg( m_info, _( "已框选区域范围，请在“新建区域”中确认名称与类型。" ) );
}

auto key_catalog() -> std::vector<key_entry>
{
    std::vector<key_entry> keys;
    keys.reserve( 12 );

    keys.push_back( { .id = key_id::nav_up, .group = key_group::nav,
                      .label = "↑", .action = _( "选择上一个区域" ),
                      .bar_action = _( "上移" ), .sdl_key = SDLK_UP } );
    keys.push_back( { .id = key_id::nav_down, .group = key_group::nav,
                      .label = "↓", .action = _( "选择下一个区域" ),
                      .bar_action = _( "下移" ), .sdl_key = SDLK_DOWN } );
    keys.push_back( { .id = key_id::page_prev, .group = key_group::nav,
                      .label = "PgUp", .action = _( "上一页区域" ),
                      .bar_action = _( "上页" ), .sdl_key = SDLK_PAGEUP } );
    keys.push_back( { .id = key_id::page_next, .group = key_group::nav,
                      .label = "PgDn", .action = _( "下一页区域" ),
                      .bar_action = _( "下页" ), .sdl_key = SDLK_PAGEDOWN } );
    keys.push_back( { .id = key_id::first_row, .group = key_group::nav,
                      .label = "Home", .action = _( "跳到首个区域" ),
                      .bar_action = _( "首项" ), .sdl_key = SDLK_HOME } );
    keys.push_back( { .id = key_id::last_row, .group = key_group::nav,
                      .label = "End", .action = _( "跳到末个区域" ),
                      .bar_action = _( "末项" ), .sdl_key = SDLK_END } );
    keys.push_back( { .id = key_id::focus_next, .group = key_group::list,
                      .label = "Tab / Shift+Tab",
                      .action = _( "切换焦点（过滤→框选新建→区域列表→区域操作）" ),
                      .bar_action = _( "切焦点" ), .sdl_key = SDLK_TAB } );
    keys.push_back( { .id = key_id::activate_focus, .group = key_group::list,
                      .label = "Enter / Space",
                      .action = _( "激活当前焦点控件（新建框选/创建/取消/启停/重选/删除）" ),
                      .bar_action = _( "激活" ), .sdl_key = SDLK_SPACE } );
    keys.push_back( { .id = key_id::help_keys, .group = key_group::panel,
                      .label = "F1", .action = _( "打开 / 关闭键位表" ),
                      .bar_action = _( "键位表" ), .sdl_key = SDLK_F1 } );
    keys.push_back( { .id = key_id::dismiss, .group = key_group::panel,
                      .label = "Esc",
                      .action = _( "关闭键位表/确认框，或退出输入/取消框选/关闭面板" ),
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
    if( context.selecting || context.confirm_open ) {
        return false;
    }
    if( context.type_list_open ) {
        switch( id ) {
            case key_id::nav_up:
            case key_id::nav_down:
            case key_id::page_prev:
            case key_id::page_next:
            case key_id::first_row:
            case key_id::last_row:
            case key_id::activate_focus:
                return true;
            default:
                return false;
        }
    }
    if( id == key_id::help_keys || id == key_id::focus_next ) {
        return true;
    }
    if( context.text_focused ) {
        return id == key_id::activate_focus && context.focus == focus_slot::rename;
    }
    switch( id ) {
        case key_id::nav_up:
        case key_id::nav_down:
        case key_id::page_prev:
        case key_id::page_next:
        case key_id::first_row:
        case key_id::last_row:
            return context.has_rows && context.focus == focus_slot::list;
        case key_id::activate_focus:
            switch( context.focus ) {
                case focus_slot::new_select:
                    return true;
                case focus_slot::create_zone:
                case focus_slot::cancel_pending:
                    return context.pending_rect;
                case focus_slot::toggle:
                case focus_slot::reselect:
                case focus_slot::delete_zone:
                    return context.has_selection;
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
    if( context.selecting ) {
        text = _( "框选中：键盘与鼠标归地图" );
    } else if( context.type_list_open ) {
        text = _( "选择区域类型…" );
    } else if( context.text_focused ) {
        text = input_hint_for_focus( context.focus );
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
    if( g_open && !g_selecting ) {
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
        // Space is text in a focused input box; only non-text controls use it
        // as an activation key.
        if( !context.text_focused && key_handles( key_id::activate_focus, context ) ) {
            return key_id::activate_focus;
        }
        return std::nullopt;
    }
    for( const key_entry &entry : key_catalog() ) {
        if( entry.sdl_key != 0 && entry.sdl_key == sdl_key &&
            key_handles( entry.id, context ) ) {
            return entry.id;
        }
    }
    return std::nullopt;
}

auto focus_enabled( focus_slot slot, const keybar_context &context ) -> bool
{
    switch( slot ) {
        case focus_slot::filter:
        case focus_slot::new_select:
        case focus_slot::list:
            return true;
        case focus_slot::new_name:
        case focus_slot::type_filter:
        case focus_slot::create_zone:
        case focus_slot::cancel_pending:
            return context.pending_rect;
        case focus_slot::rename:
        case focus_slot::toggle:
        case focus_slot::reselect:
        case focus_slot::delete_zone:
            return context.has_selection;
        default:
            return false;
    }
}

auto cycle_focus( focus_slot current, bool backwards, const keybar_context &context )
-> focus_slot
{
    static constexpr focus_slot order[] = {
        focus_slot::filter,
        focus_slot::new_select,
        focus_slot::new_name,
        focus_slot::type_filter,
        focus_slot::create_zone,
        focus_slot::cancel_pending,
        focus_slot::list,
        focus_slot::rename,
        focus_slot::toggle,
        focus_slot::reselect,
        focus_slot::delete_zone,
    };
    constexpr int count = static_cast<int>( sizeof( order ) / sizeof( order[0] ) );
    int index = 0;
    for( int i = 0; i < count; ++i ) {
        if( order[i] == current ) {
            index = i;
            break;
        }
    }
    for( int step = 0; step < count; ++step ) {
        index = ( index + ( backwards ? count - 1 : 1 ) ) % count;
        if( focus_enabled( order[index], context ) ) {
            return order[index];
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

void activate_key_table_all_bindings()
{
    ui2::all_bindings::request_open();
    g_help_open = false;
    g_help_close_requested = true;
}

auto all_bindings_pending() -> bool
{
    return ui2::all_bindings::is_pending();
}

void reopen_key_table_after_all_bindings()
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
    if( !g_selecting ) {
        sync_state();
    }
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
            if( context.selecting ) {
                cancel_map_select_internal( true );
                return true;
            }
            if( g_help_open ) {
                g_help_open = false;
                g_help_close_requested = true;
                return true;
            }
            if( g_delete_confirm_open ) {
                cancel_delete_internal();
                return true;
            }
            if( context.type_list_open ) {
                g_type_list_open = false;
                g_type_close_requested = true;
                return true;
            }
            if( context.text_focused ) {
                g_focus = focus_slot::list;
                g_focus_sync = true;
                return true;
            }
            if( g_has_pending_rect ) {
                cancel_pending_rect_internal();
                return true;
            }
            if( !ui2::shell::handle_escape( false ) ) {
                ui2::shell::close_all();
            }
            return true;
        case key_effect::activate:
            if( context.type_list_open ) {
                const int source = ui2::list::true_index( g_type_visible, g_type_viewport.selected );
                if( source >= 0 && source < static_cast<int>( g_type_options.size() ) ) {
                    g_new_type = g_type_options[static_cast<size_t>( source )].id;
                }
                g_type_list_open = false;
                g_type_close_requested = true;
                return true;
            }
            switch( g_focus ) {
                case focus_slot::new_select:
                    request_map_select_new();
                    return true;
                case focus_slot::create_zone:
                    create_pending_zone();
                    return true;
                case focus_slot::cancel_pending:
                    cancel_pending_rect_internal();
                    return true;
                case focus_slot::rename:
                    if( g_selected != nullptr ) {
                        apply_rename( *g_selected );
                        return true;
                    }
                    return false;
                case focus_slot::toggle:
                    if( g_selected != nullptr ) {
                        toggle_zone_internal( *g_selected );
                    }
                    return true;
                case focus_slot::reselect:
                    if( g_selected != nullptr ) {
                        request_map_select_edit( *g_selected );
                    }
                    return true;
                case focus_slot::delete_zone:
                    if( g_selected != nullptr ) {
                        request_delete_confirm( *g_selected );
                    }
                    return true;
                default:
                    return false;
            }
        case key_effect::changed:
            if( context.type_list_open ) {
                switch( id ) {
                    case key_id::nav_up:
                        g_type_viewport.move_up( g_type_visible.size() );
                        g_type_scroll_to_selection = true;
                        return true;
                    case key_id::nav_down:
                        g_type_viewport.move_down( g_type_visible.size() );
                        g_type_scroll_to_selection = true;
                        return true;
                    case key_id::page_prev:
                        g_type_viewport.prev_page( g_type_visible.size() );
                        g_type_scroll_to_selection = true;
                        return true;
                    case key_id::page_next:
                        g_type_viewport.next_page( g_type_visible.size() );
                        g_type_scroll_to_selection = true;
                        return true;
                    case key_id::first_row:
                        if( !g_type_visible.empty() ) {
                            g_type_viewport.focus( 0 );
                            g_type_scroll_to_selection = true;
                        }
                        return true;
                    case key_id::last_row:
                        if( !g_type_visible.empty() ) {
                            g_type_viewport.focus( static_cast<int>( g_type_visible.size() ) - 1 );
                            g_type_scroll_to_selection = true;
                        }
                        return true;
                    default:
                        return false;
                }
            }
            switch( id ) {
                case key_id::nav_up:
                    g_viewport.move_up( g_visible.size() );
                    update_selected_from_view();
                    g_scroll_to_selection = true;
                    return true;
                case key_id::nav_down:
                    g_viewport.move_down( g_visible.size() );
                    update_selected_from_view();
                    g_scroll_to_selection = true;
                    return true;
                case key_id::page_prev:
                    g_viewport.prev_page( g_visible.size() );
                    update_selected_from_view();
                    g_scroll_to_selection = true;
                    return true;
                case key_id::page_next:
                    g_viewport.next_page( g_visible.size() );
                    update_selected_from_view();
                    g_scroll_to_selection = true;
                    return true;
                case key_id::first_row:
                    if( !g_visible.empty() ) {
                        g_viewport.focus( 0 );
                        update_selected_from_view();
                        g_scroll_to_selection = true;
                    }
                    return true;
                case key_id::last_row:
                    if( !g_visible.empty() ) {
                        g_viewport.focus( static_cast<int>( g_visible.size() ) - 1 );
                        update_selected_from_view();
                        g_scroll_to_selection = true;
                    }
                    return true;
                case key_id::focus_next:
                    g_focus = cycle_focus( g_focus, shift, context );
                    g_focus_sync = true;
                    return true;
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

void draw()
{
    if( !g_open ) {
        return;
    }
    if( g_selecting ) {
        // Frame selection mode: the panel keeps its logical state but draws
        // nothing, so the map owns both keyboard and mouse focus.
        g_drawn_focus_ring = false;
        g_keybar_shown.clear();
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
    if( !ImGui::Begin( "区域与营地（PR-5 预览）###ui2_zone_window", &g_open,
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
    const float filter_width = std::clamp( content_width * 0.22f, 180.0f, 260.0f );
    ImGui::SetNextItemWidth( filter_width );
    if( input_focused_now( focus_sync_frame, focus_slot::filter ) ) {
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::InputTextWithHint( "##zone_filter", "按名称/类型过滤…", g_filter,
                              IM_ARRAYSIZE( g_filter ) );
    if( ImGui::IsItemActivated() ) {
        g_focus = focus_slot::filter;
    }
    draw_focus_ring( g_focus == focus_slot::filter );
    g_layout.filter = rect_from_last_item();
    ImGui::SameLine();
    zone_manager &mgr = zone_manager::get_manager();
    ImGui::TextDisabled( "共 %u 个区域", mgr.size() );
    ImGui::SameLine();
    if( ImGui::Button( "框选新建区域…", ImVec2( 150.0f, 26.0f ) ) ) {
        g_focus = focus_slot::new_select;
        request_map_select_new();
        ImGui::End();
        return;
    }
    if( ImGui::IsItemClicked() ) {
        g_focus = focus_slot::new_select;
    }
    draw_focus_ring( g_focus == focus_slot::new_select );

    sync_state();

    if( g_has_pending_rect ) {
        ImGui::Separator();
        ImGui::Text( "框选范围：(%d,%d,%d) → (%d,%d,%d)",
                     g_pending_start.x(), g_pending_start.y(), g_pending_start.z(),
                     g_pending_end.x(), g_pending_end.y(), g_pending_end.z() );
        ImGui::Text( "名称" );
        ImGui::SameLine();
        ImGui::SetNextItemWidth( 200.0f );
        if( input_focused_now( focus_sync_frame, focus_slot::new_name ) ) {
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::InputText( "##new_name", g_new_name, IM_ARRAYSIZE( g_new_name ) );
        if( ImGui::IsItemActivated() ) {
            g_focus = focus_slot::new_name;
        }
        draw_focus_ring( g_focus == focus_slot::new_name );
        g_layout.new_name = rect_from_last_item();
        ImGui::SameLine();
        ImGui::Text( "类型" );
        ImGui::SameLine();
        ImGui::SetNextItemWidth( 180.0f );
        refresh_type_options();
        if( g_type_open_requested ) {
            const ImGuiID combo_id = ImGui::GetCurrentWindow()->GetID( "##zone_type" );
            const ImGuiID popup_id = ImHashStr( "##ComboPopup", 0, combo_id );
            ImGui::OpenPopupEx( popup_id, ImGuiPopupFlags_None );
            g_type_open_requested = false;
        }
        const bool was_type_list_open = g_type_list_open;
        std::string current_type_name = g_new_type.is_empty() ? std::string( "未选择" ) :
                                        mgr.get_name_from_type( g_new_type );
        if( ImGui::BeginCombo( "##zone_type", current_type_name.c_str() ) ) {
            if( g_type_close_requested ) {
                g_type_close_requested = false;
                ImGui::CloseCurrentPopup();
            } else {
                if( !was_type_list_open ) {
                    g_type_viewport.maxitems = 8;
                    int selected_display = 0;
                    for( int display = 0; display < static_cast<int>( g_type_visible.size() );
                         ++display ) {
                        const int source = g_type_visible[static_cast<size_t>( display )];
                        if( source >= 0 && source < static_cast<int>( g_type_options.size() ) &&
                            g_type_options[static_cast<size_t>( source )].id == g_new_type ) {
                            selected_display = display;
                            break;
                        }
                    }
                    g_type_viewport.selected = selected_display;
                    g_type_viewport.focus( selected_display );
                    ui2::list::clamp_view( g_type_viewport, g_type_visible.size() );
                    g_type_scroll_to_selection = !g_type_visible.empty();
                    g_type_list_open = true;
                } else {
                    ui2::list::clamp_view( g_type_viewport, g_type_visible.size() );
                }
                const float row_height = std::max( 1.0f, ImGui::GetTextLineHeightWithSpacing() );
                bool choose_type = false;
                if( ImGui::BeginChild( "##zone_type_list",
                                       ImVec2( 240.0f, row_height * 8.0f + 8.0f ), true,
                                       ImGuiWindowFlags_NoNavInputs |
                                       ImGuiWindowFlags_AlwaysVerticalScrollbar ) ) {
                    if( g_type_visible.empty() ) {
                        ImGui::TextDisabled( "没有匹配的类型。" );
                    } else {
                        const float row_width = ImGui::GetContentRegionAvail().x;
                        for( int current = 0;
                             current < static_cast<int>( g_type_visible.size() ); ++current ) {
                            const int source = ui2::list::true_index( g_type_visible, current );
                            if( source < 0 || source >= static_cast<int>( g_type_options.size() ) ) {
                                continue;
                            }
                            const type_option &entry = g_type_options[static_cast<size_t>( source )];
                            const bool is_focused = g_type_viewport.selected == current;
                            const bool is_chosen = g_new_type == entry.id;
                            const ui2::list::row_cells cells{ .name = entry.name };
                            const ui2::list::row_colors colors =
                                ui2::list::colors_for( is_focused, c_white, false, false, false,
                                                       false );
                            const ui2::list::row_event event =
                                ui2::list::draw_row( current, row_width, is_focused || is_chosen,
                                                     cells, colors );
                            if( is_focused && g_type_scroll_to_selection ) {
                                ImGui::SetScrollHereY( 0.5f );
                                g_type_scroll_to_selection = false;
                            }
                            if( event.clicked ) {
                                g_new_type = entry.id;
                                g_type_viewport.selected = current;
                                g_type_viewport.start = ( current / std::max( 1,
                                                         g_type_viewport.maxitems ) ) *
                                                         std::max( 1, g_type_viewport.maxitems );
                                choose_type = true;
                            }
                        }
                    }
                    ImGui::EndChild();
                }
                if( choose_type ) {
                    g_type_list_open = false;
                    g_type_close_requested = false;
                    ImGui::CloseCurrentPopup();
                }
            }
            ImGui::EndCombo();
        } else {
            g_type_list_open = false;
            g_type_close_requested = false;
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth( 140.0f );
        if( input_focused_now( focus_sync_frame, focus_slot::type_filter ) ) {
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::InputTextWithHint( "##type_filter", "过滤类型…", g_type_filter,
                                  IM_ARRAYSIZE( g_type_filter ) );
        if( ImGui::IsItemActivated() ) {
            g_focus = focus_slot::type_filter;
        }
        draw_focus_ring( g_focus == focus_slot::type_filter );
        g_layout.type_filter = rect_from_last_item();

        if( ImGui::Button( "创建区域", ImVec2( 160.0f, 0.0f ) ) ) {
            g_focus = focus_slot::create_zone;
            create_pending_zone();
        }
        if( ImGui::IsItemClicked() ) {
            g_focus = focus_slot::create_zone;
        }
        draw_focus_ring( g_focus == focus_slot::create_zone );
        ImGui::SameLine();
        if( ImGui::Button( "取消框选", ImVec2( 160.0f, 0.0f ) ) ) {
            cancel_pending_rect_internal();
        }
        if( ImGui::IsItemClicked() ) {
            g_focus = focus_slot::cancel_pending;
        }
        draw_focus_ring( g_focus == focus_slot::cancel_pending );
        ImGui::SameLine();
        ImGui::TextDisabled( "确认名称与类型后创建；Esc 退出当前输入框。" );
        ImGui::Separator();
        sync_state();
    }

    ImGui::Separator();
    const bool keybar_visible = get_option<bool>( "UI2_KEYBAR" );
    const float keybar_line = ImGui::GetTextLineHeightWithSpacing();
    const float keybar_height = keybar_visible ?
                                keybar_line * 3.0f + style.ItemSpacing.y * 4.0f : 0.0f;
    const float main_height = std::max( 1.0f,
                                        ImGui::GetContentRegionAvail().y - keybar_height );
    const float row_height = std::max( 1.0f, ImGui::GetTextLineHeightWithSpacing() );
    const int rows_per_page = std::max( 1,
                                        static_cast<int>( ( main_height - 8.0f ) / row_height ) );
    if( g_viewport.maxitems != rows_per_page ) {
        g_viewport.maxitems = rows_per_page;
        ui2::list::clamp_view( g_viewport, g_visible.size() );
        update_selected_from_view();
    }

    const float content_width_now = ImGui::GetContentRegionAvail().x;
    const float list_width = std::clamp(
                                 ( content_width_now - style.ItemSpacing.x ) * 0.5f, 220.0f,
                                 std::max( 220.0f,
                                           content_width_now - style.ItemSpacing.x - 240.0f ) );

    if( g_restore_list_scroll ) {
        ImGui::SetNextWindowScroll( ImVec2( 0.0f, g_restore_scroll_y ) );
        g_restore_list_scroll = false;
    }
    if( ImGui::BeginChild( "##zone_list", ImVec2( list_width, main_height ), true,
                           ImGuiWindowFlags_NoNavInputs ) ) {
        const ImVec2 pos = ImGui::GetWindowPos();
        const ImVec2 win = ImGui::GetWindowSize();
        g_layout.list = layout_rect{ .x = pos.x, .y = pos.y, .width = win.x, .height = win.y };
        if( g_visible.empty() ) {
            ImGui::TextDisabled( "%s", empty_state_internal().c_str() );
            if( g_focus == focus_slot::list ) {
                draw_focus_rect( ImVec2( pos.x + 2.0f, pos.y + 2.0f ),
                                 ImVec2( pos.x + win.x - 2.0f, pos.y + win.y - 2.0f ) );
            }
        } else {
            const int start = g_viewport.start;
            const int limit = g_viewport.visible_end( g_visible.size() );
            const float row_width = ImGui::GetContentRegionAvail().x;
            for( int current = start; current < limit; ++current ) {
                const int source = ui2::list::true_index( g_visible, current );
                if( source < 0 || source >= static_cast<int>( g_row_data.size() ) ) {
                    continue;
                }
                const zone_row &row = g_row_data[static_cast<size_t>( source )];
                const bool is_selected = g_viewport.selected == current;
                const std::string suffix = row.type_name + " ｜ " +
                                           ( row.enabled ? "启用" : "停用" );
                const ui2::list::row_cells cells{ .name = row.name, .suffix = suffix };
                const ui2::list::row_colors colors =
                    ui2::list::colors_for( is_selected, row.enabled ? c_light_green : c_white,
                                           false, false, false, false );
                const ui2::list::row_event event =
                    ui2::list::draw_row( current, row_width, is_selected, cells, colors );
                if( is_selected && g_focus == focus_slot::list ) {
                    draw_focus_ring( true );
                }
                if( event.clicked ) {
                    g_viewport.selected = current;
                    update_selected_from_view();
                    g_focus = focus_slot::list;
                }
                if( is_selected && g_scroll_to_selection ) {
                    ImGui::SetScrollHereY( 0.5f );
                    g_scroll_to_selection = false;
                }
            }
        }
        g_list_scroll_y = ImGui::GetScrollY();
    }
    ImGui::EndChild();

    ImGui::SameLine();
    if( ImGui::BeginChild( "##zone_detail", ImVec2( 0.0f, main_height ), true,
                           ImGuiWindowFlags_NoNavInputs ) ) {
        {
            const ImVec2 pos = ImGui::GetWindowPos();
            const ImVec2 win = ImGui::GetWindowSize();
            g_layout.detail = layout_rect{ .x = pos.x, .y = pos.y, .width = win.x,
                                           .height = win.y };
        }
        zone_data *selected = selected_zone_internal();
        if( selected == nullptr ) {
            g_rename_for = nullptr;
            ImGui::TextDisabled( "选择左侧区域查看详情。" );
        } else {
            zone_data &z = *selected;
            ImGui::Text( "名称：%s", z.get_name().c_str() );
            ImGui::Text( "类型：%s（%s）", mgr.get_name_from_type( z.get_type() ).c_str(),
                         z.get_type().c_str() );
            ImGui::Text( "阵营：%s", z.get_faction().c_str() );
            ImGui::Text( "维度：%s", z.get_dimension().c_str() );
            ImGui::Text( "状态：%s", z.get_enabled() ? "启用" : "停用" );
            if( g_rename_for != &z ) {
                g_rename_for = &z;
                std::snprintf( g_rename, sizeof( g_rename ), "%s", z.get_name().c_str() );
            }
            ImGui::SetNextItemWidth( 240.0f );
            if( input_focused_now( focus_sync_frame, focus_slot::rename ) ) {
                ImGui::SetKeyboardFocusHere();
            }
            ImGui::InputText( "##zone_rename", g_rename, IM_ARRAYSIZE( g_rename ) );
            if( ImGui::IsItemActivated() ) {
                g_focus = focus_slot::rename;
            }
            draw_focus_ring( g_focus == focus_slot::rename );
            ImGui::SameLine();
            if( ImGui::Button( "重命名" ) ) {
                g_focus = focus_slot::rename;
                apply_rename( z );
            }
            if( ImGui::IsItemClicked() ) {
                g_focus = focus_slot::rename;
            }
            ImGui::Text( "范围：(%d,%d,%d) → (%d,%d,%d)", z.get_start_point().x(),
                         z.get_start_point().y(), z.get_start_point().z(),
                         z.get_end_point().x(), z.get_end_point().y(), z.get_end_point().z() );
            const std::vector<tripoint_abs_ms> covered = get_zone_covered_points( z );
            ImGui::Text( "覆盖格数：%d", static_cast<int>( covered.size() ) );
            ImGui::Text( "反转：%s ｜ 载具区域：%s", z.get_invert() ? "是" : "否",
                         z.get_is_vehicle() ? "是" : "否" );
            ImGui::Separator();
            if( ImGui::Button( z.get_enabled() ? "停用该区域" : "启用该区域",
                               ImVec2( 160.0f, 0.0f ) ) ) {
                g_focus = focus_slot::toggle;
                g_toggle_request = &z;
            }
            if( ImGui::IsItemClicked() ) {
                g_focus = focus_slot::toggle;
            }
            draw_focus_ring( g_focus == focus_slot::toggle );
            ImGui::SameLine();
            if( ImGui::Button( "重选范围…", ImVec2( 130.0f, 0.0f ) ) ) {
                g_focus = focus_slot::reselect;
                request_map_select_edit( z );
            }
            if( ImGui::IsItemClicked() ) {
                g_focus = focus_slot::reselect;
            }
            draw_focus_ring( g_focus == focus_slot::reselect );
            ImGui::SameLine();
            if( ImGui::Button( "删除该区域…", ImVec2( 130.0f, 0.0f ) ) ) {
                g_focus = focus_slot::delete_zone;
                request_delete_confirm( z );
            }
            if( ImGui::IsItemClicked() ) {
                g_focus = focus_slot::delete_zone;
            }
            draw_focus_ring( g_focus == focus_slot::delete_zone );
            ImGui::TextDisabled( "切换后由 zone_manager 保存。" );
        }
    }
    ImGui::EndChild();

    if( g_open_delete_popup ) {
        g_open_delete_popup = false;
        ImGui::OpenPopup( "确认删除区域" );
    }
    {
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        const float top = ui2::shell::workspace_top();
        ImGui::SetNextWindowPos( ui2::layout::workspace_center( display, top ),
                                 ImGuiCond_Always, ImVec2( 0.5f, 0.5f ) );
        ImGui::SetNextWindowSizeConstraints( ImVec2( 0.0f, 0.0f ),
                                             ui2::layout::fit_panel_below( {
            .display = display, .requested = display, .top = top,
        } ) );
    }
    if( ImGui::BeginPopupModal( "确认删除区域", nullptr, ImGuiWindowFlags_AlwaysAutoResize ) ) {
        if( !g_delete_confirm_open ) {
            g_delete_popup_close_requested = false;
            ImGui::CloseCurrentPopup();
        } else {
            if( g_delete_candidate != nullptr ) {
                ImGui::Text( "将删除区域“%s”（类型 %s），此操作不可撤销。",
                             g_delete_candidate->get_name().c_str(),
                             g_delete_candidate->get_type().c_str() );
            }
            ImGui::Separator();
            if( ImGui::Button( "确认删除", ImVec2( 120.0f, 0.0f ) ) ) {
                g_delete_request = g_delete_candidate;
                g_delete_confirm_open = false;
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if( ImGui::Button( "取消", ImVec2( 120.0f, 0.0f ) ) ) {
                cancel_delete_internal();
                ImGui::CloseCurrentPopup();
            }
            if( g_delete_popup_close_requested ) {
                g_delete_popup_close_requested = false;
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndPopup();
    }

    const std::string help_title = std::string( _( "键位表" ) ) + "##zone";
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
            ImGui::TextDisabled( "%s", "键位表 · Esc 关闭，不离开区域面板" );
            const std::pair<key_group, const char *> groups[] = {
                { key_group::nav, "导航" },
                { key_group::list, "列表与焦点" },
                { key_group::panel, "面板" },
            };
            if( ImGui::BeginChild( "##zone_keytable",
                                   ImVec2( 0.0f, -ui2::layout::key_table_footer_height( 1, 1 ) ),
                                   false ) ) {
                for( const auto &[group, title] : groups ) {
                    ImGui::Spacing();
                    ImGui::SeparatorText( title );
                    for( const key_entry &entry : key_table_entries() ) {
                        if( entry.id != key_id::all_bindings && entry.group == group ) {
                            ImGui::Text( "%s —— %s", entry.label.c_str(), entry.action.c_str() );
                        }
                    }
                }
            }
            ImGui::EndChild();
            ImGui::Separator();
            ImGui::TextDisabled( "%s", "关闭后选中区域、过滤条件与滚动位置保持不变。" );
            const key_entry footer = key_table_all_bindings();
            const std::string footer_button =
                std::string( footer.action ) + "##zone_all_bindings";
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

    const keybar_context key_context = context_from_state();
    g_keybar_shown.clear();
    if( keybar_visible ) {
        g_keybar_shown = keybar_text( key_context );
        ImGui::Separator();
        ImGui::TextWrapped( "%s", g_keybar_shown.c_str() );
        g_layout.keybar = rect_from_last_item();
    }

    ImGui::End();

    process_toggle_request();
    process_delete_request();
    if( !g_open ) {
        clear_layer_state();
    }
}

} // namespace zone
} // namespace ui2

#endif // TILES
