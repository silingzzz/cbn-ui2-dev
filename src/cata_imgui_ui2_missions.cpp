#if defined( TILES )
#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>
#endif

#include "cata_imgui_ui2_missions.h"

#if defined( TILES )

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

#include "avatar.h"
#include "calendar.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_layout.h"
#include "cata_imgui_ui2_list.h"
#include "cata_imgui_ui2_shell.h"
#include "game.h"
#include "mission.h"
#include "npc.h"
#include "options.h"
#include "string_formatter.h"
#include "string_utils.h"
#include "translations.h"

namespace ui2
{
namespace missions
{

namespace
{

bool g_open = false;
tab_kind g_tab = tab_kind::active;
char g_search[128] = {};
bool g_tab_dirty = true;
bool g_synced_once = false;
std::vector<mission *> g_source;
std::vector<mission_row> g_rows;
std::vector<int> g_visible;
std::string g_applied_query;
ui2::list::viewport g_viewport;
focus_slot g_focus = focus_slot::list;
bool g_focus_sync = false;

// The F1 key table is an ImGui modal owned by this panel. The event layer
// records the open/close request; draw() raises or dismisses the popup, and the
// logical flags mirror the popup so dispatch sees what the player sees.
bool g_help_open = false;
bool g_help_open_requested = false;
bool g_help_close_requested = false;
ImGuiID g_help_popup_id = 0;

bool g_legacy_pending = false;
std::string g_notice;
std::string g_keybar_shown;
// Set when a navigation key moves the selection: the list scrolls the new row
// into view on the next frame without scrolling on any other frame (so F1 and
// Escape leave the scroll exactly where the player left it).
bool g_scroll_to_selection = false;
float g_list_scroll_y = 0.0f;
bool g_drawn_focus_ring = false;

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

auto format_tokenized_description( const mission &m ) -> std::string
{
    std::string formatted = m.get_description();
    for( const auto &reward : m.get_likely_rewards() ) {
        const std::string token = "<reward_count:" + reward.second.str() + ">";
        formatted = replace_all( formatted, token, string_format( "%d", reward.first ) );
    }
    return formatted;
}

auto tab_label( tab_kind tab ) -> const char *
{
    switch( tab ) {
        case tab_kind::active:
            return "进行中";
        case tab_kind::completed:
            return "已完成";
        case tab_kind::failed:
            return "已失败";
        default:
            return "进行中";
    }
}

auto tab_slot( tab_kind tab ) -> focus_slot
{
    switch( tab ) {
        case tab_kind::active:
            return focus_slot::tab_active;
        case tab_kind::completed:
            return focus_slot::tab_completed;
        case tab_kind::failed:
            return focus_slot::tab_failed;
        default:
            return focus_slot::tab_active;
    }
}

auto collect_missions( const avatar &you, tab_kind tab ) -> std::vector<mission *>
{
    switch( tab ) {
        case tab_kind::active:
            return you.get_active_missions();
        case tab_kind::completed:
            return you.get_completed_missions();
        case tab_kind::failed:
            return you.get_failed_missions();
        default:
            return {};
    }
}

auto make_row( mission &m, const avatar &you ) -> mission_row
{
    return mission_row{
        .id = m.get_id(),
        .name = m.name(),
        .description = m.get_description(),
        .tracked = you.get_active_mission() == &m,
    };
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

auto selected_mission_internal() -> mission *
{
    const int source = ui2::list::true_index( g_visible, g_viewport.selected );
    if( source < 0 || source >= static_cast<int>( g_source.size() ) ) {
        return nullptr;
    }
    return g_source[static_cast<size_t>( source )];
}

auto empty_state_text_internal() -> std::string
{
    return g_visible.empty() ? std::string( "当前分类下没有匹配的任务。" ) : std::string();
}

auto context_from_state() -> keybar_context
{
    keybar_context context;
    context.has_rows = !g_visible.empty();
    context.search_focused = g_focus == focus_slot::search;
    context.help_open = help_layer_open();
    context.focus = g_focus;
    context.tab = g_tab;
    return context;
}

auto clear_layer_state() -> void
{
    g_help_open = false;
    g_help_open_requested = false;
    g_help_close_requested = false;
    g_help_popup_id = 0;
    g_keybar_shown.clear();
    g_scroll_to_selection = false;
    g_focus_sync = false;
    g_drawn_focus_ring = false;
}

auto bar_action_for( const key_entry &entry, const keybar_context &context ) -> std::string
{
    if( entry.id == key_id::dismiss ) {
        if( context.help_open ) {
            return _( "关闭键位表" );
        }
        if( context.search_focused ) {
            return _( "退出搜索" );
        }
        return entry.bar_action;
    }
    return entry.bar_action;
}

auto draw_focus_ring( bool focused ) -> void
{
    if( !focused ) {
        return;
    }
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    ImGui::GetWindowDrawList()->AddRect(
        ImVec2( min.x - 2.0f, min.y - 2.0f ),
        ImVec2( max.x + 2.0f, max.y + 2.0f ),
        ImGui::GetColorU32( ImVec4( 1.0f, 0.78f, 0.25f, 1.0f ) ), 2.0f, 0, 2.0f );
    g_drawn_focus_ring = true;
}

auto track_button_label( bool already_tracked ) -> const char *
{
    return already_tracked ? _( "当前正在追踪" ) : _( "设为当前追踪" );
}

/// Rebuild the source rows, filtered view and selection from the live avatar
/// mission lists and search field. Switching tabs is the one rebuild that
/// always resets selection to the first visible row; in-tab refreshes keep a
/// still-visible selection and fall back to the first row otherwise.
auto sync_state() -> void
{
    if( g == nullptr ) {
        return;
    }
    const avatar &you = get_avatar();
    const std::vector<mission *> raw = collect_missions( you, g_tab );
    std::vector<mission *> next_source;
    std::vector<mission_row> next_rows;
    next_source.reserve( raw.size() );
    next_rows.reserve( raw.size() );
    for( mission *m : raw ) {
        if( m == nullptr ) {
            continue;
        }
        next_source.push_back( m );
        next_rows.push_back( make_row( *m, you ) );
    }

    const std::string query( g_search );
    const bool query_changed = query != g_applied_query;
    const bool first_sync = !g_synced_once;
    const bool tab_changed = g_tab_dirty;

    int old_selected_id = -1;
    const int old_source = ui2::list::true_index( g_visible, g_viewport.selected );
    if( old_source >= 0 && old_source < static_cast<int>( g_rows.size() ) ) {
        old_selected_id = g_rows[static_cast<size_t>( old_source )].id;
    }

    std::vector<int> next_visible = visible_indices( next_rows, query );

    int preserved_display = -1;
    if( !tab_changed && !first_sync && old_selected_id >= 0 ) {
        const auto row_it = std::ranges::find( next_rows, old_selected_id, &mission_row::id );
        if( row_it != next_rows.end() ) {
            const int source = static_cast<int>( row_it - next_rows.begin() );
            const auto vis_it = std::ranges::find( next_visible, source );
            if( vis_it != next_visible.end() ) {
                preserved_display = static_cast<int>( vis_it - next_visible.begin() );
            }
        }
    }

    g_source = std::move( next_source );
    g_rows = std::move( next_rows );
    g_visible = std::move( next_visible );
    g_applied_query = query;
    g_synced_once = true;
    g_tab_dirty = false;

    if( g_visible.empty() ) {
        ui2::list::reset_view( g_viewport );
        return;
    }
    if( tab_changed || first_sync ) {
        g_viewport.selected = 0;
        g_viewport.start = 0;
        ui2::list::clamp_view( g_viewport, g_visible.size() );
        return;
    }
    if( preserved_display >= 0 ) {
        g_viewport.selected = preserved_display;
        if( query_changed ) {
            const int page = std::max( 1, g_viewport.maxitems );
            g_viewport.start = ( preserved_display / page ) * page;
        }
        ui2::list::clamp_view( g_viewport, g_visible.size() );
        return;
    }
    ui2::list::reset_view( g_viewport );
    ui2::list::clamp_view( g_viewport, g_visible.size() );
}

} // namespace

auto visible_indices( const std::vector<mission_row> &rows, const std::string &query )
-> std::vector<int>
{
    const auto keep = [&rows, &query]( size_t index ) {
        const mission_row &row = rows[index];
        return contains_ci( row.name + " " + row.description, query );
    };
    return ui2::list::filtered_indices( rows.size(), keep );
}

auto row_text( const mission_row &row ) -> std::string
{
    return row.tracked ? "[追踪中] " + row.name : row.name;
}

auto rows_for_tab( tab_kind tab ) -> std::vector<mission_row>
{
    std::vector<mission_row> rows;
    if( g == nullptr ) {
        return rows;
    }
    const avatar &you = get_avatar();
    const std::vector<mission *> raw = collect_missions( you, tab );
    rows.reserve( raw.size() );
    for( mission *m : raw ) {
        if( m == nullptr ) {
            continue;
        }
        rows.push_back( make_row( *m, you ) );
    }
    return rows;
}

auto preferred_panel_size( float display_w, float display_h, float font_scale ) -> panel_size
{
    const float scale = std::max( 1.0f, font_scale );
    const ImVec2 fitted = ui2::layout::fit_panel( ImVec2( display_w, display_h ),
                          ImVec2( 900.0f * scale, 560.0f * scale ) );
    return { .width = fitted.x, .height = fitted.y };
}

auto key_catalog() -> std::vector<key_entry>
{
    std::vector<key_entry> keys;
    keys.reserve( 12 );

    keys.push_back( { .id = key_id::nav_up, .group = key_group::nav,
                      .label = "↑", .action = _( "选择上一个任务" ),
                      .bar_action = _( "上移" ), .sdl_key = SDLK_UP } );
    keys.push_back( { .id = key_id::nav_down, .group = key_group::nav,
                      .label = "↓", .action = _( "选择下一个任务" ),
                      .bar_action = _( "下移" ), .sdl_key = SDLK_DOWN } );
    keys.push_back( { .id = key_id::page_prev, .group = key_group::nav,
                      .label = "PgUp", .action = _( "上一页任务" ),
                      .bar_action = _( "上页" ), .sdl_key = SDLK_PAGEUP } );
    keys.push_back( { .id = key_id::page_next, .group = key_group::nav,
                      .label = "PgDn", .action = _( "下一页任务" ),
                      .bar_action = _( "下页" ), .sdl_key = SDLK_PAGEDOWN } );
    keys.push_back( { .id = key_id::first_row, .group = key_group::nav,
                      .label = "Home", .action = _( "跳到首个任务" ),
                      .bar_action = _( "首项" ), .sdl_key = SDLK_HOME } );
    keys.push_back( { .id = key_id::last_row, .group = key_group::nav,
                      .label = "End", .action = _( "跳到末个任务" ),
                      .bar_action = _( "末项" ), .sdl_key = SDLK_END } );
    keys.push_back( { .id = key_id::tab_prev, .group = key_group::nav,
                      .label = "←", .action = _( "切换到上一个页签" ),
                      .bar_action = _( "上页签" ), .sdl_key = SDLK_LEFT } );
    keys.push_back( { .id = key_id::tab_next, .group = key_group::nav,
                      .label = "→", .action = _( "切换到下一个页签" ),
                      .bar_action = _( "下页签" ), .sdl_key = SDLK_RIGHT } );

    keys.push_back( { .id = key_id::focus_next, .group = key_group::list,
                      .label = "Tab / Shift+Tab",
                      .action = _( "切换焦点（三页签→搜索→列表→设为追踪→旧版界面）" ),
                      .bar_action = _( "切焦点" ), .sdl_key = SDLK_TAB } );
    keys.push_back( { .id = key_id::activate_focus, .group = key_group::list,
                      .label = "Enter / Space",
                      .action = _( "激活当前焦点控件（页签 / 设为当前追踪 / 旧版界面）" ),
                      .bar_action = _( "激活" ), .sdl_key = SDLK_SPACE } );

    // F1 is panel-local, like the other panels' tables: it is not the
    // HELP_KEYBINDINGS binding, so the event layer maps SDLK_F1 here directly.
    keys.push_back( { .id = key_id::help_keys, .group = key_group::panel,
                      .label = "F1", .action = _( "打开 / 关闭键位表" ),
                      .bar_action = _( "键位表" ), .sdl_key = SDLK_F1 } );
    keys.push_back( { .id = key_id::dismiss, .group = key_group::panel,
                      .label = "Esc", .action = _( "关闭键位表，或退出搜索/关闭面板" ),
                      .bar_action = _( "关闭/返回" ), .sdl_key = SDLK_ESCAPE } );
    // F10 is consumed by the overlay layer (cata_imgui.cpp) before the panel
    // sees a key, so it has no panel action; it is listed to document the
    // screen the player is looking at.
    keys.push_back( { .id = key_id::hide_overlay, .group = key_group::panel,
                      .label = "F10", .action = _( "隐藏界面回到地图" ),
                      .bar_action = _( "隐藏界面" ), .sdl_key = SDLK_F10 } );
    // The table's last row is not a key. It has no input action and
    // key_handles() is false for it, so the bar and the dispatch ignore it; only
    // the F1 table draws it, as the shared legacy-keybindings button.
    keys.push_back( { .id = key_id::all_bindings, .group = key_group::panel,
                      .action = ui2::all_bindings::action_text(),
                      .hint = ui2::all_bindings::hint_text() } );
    return keys;
}

auto key_table_entries() -> std::vector<key_entry>
{
    // One source: the F1 table renders exactly the panel's catalog.
    return key_catalog();
}

auto key_handles( key_id id, const keybar_context &context ) -> bool
{
    if( id == key_id::all_bindings ) {
        // Table-only row: no key dispatches it, so it never reaches the bar.
        return false;
    }
    switch( id ) {
        case key_id::hide_overlay:
            // F10 belongs to the overlay layer, never to this dispatch.
            return true;
        case key_id::help_keys:
            return true;
        case key_id::dismiss:
            // Esc closes a sub-layer, exits text input, or leaves the panel.
            return true;
        case key_id::focus_next:
            return !context.help_open;
        default:
            break;
    }
    if( context.help_open || context.search_focused ) {
        return false;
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
            // Left/Right cycle the three state tabs from any non-text layer,
            // matching the character panel's tab keys and the key bar hint.
            return true;
        case key_id::activate_focus:
            switch( context.focus ) {
                case focus_slot::tab_active:
                case focus_slot::tab_completed:
                case focus_slot::tab_failed:
                case focus_slot::legacy:
                    return true;
                case focus_slot::track:
                    return context.tab == tab_kind::active && context.has_rows;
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
        case key_id::tab_prev:
        case key_id::tab_next:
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
    if( context.search_focused ) {
        text = _( "输入搜索关键词…" );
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
        if( key_handles( key_id::activate_focus, context ) ) {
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
        case focus_slot::track:
            // The track button only exists on the active tab with a selected row.
            return context.tab == tab_kind::active && context.has_rows;
        default:
            return true;
    }
}

auto cycle_focus( focus_slot current, bool backwards, const keybar_context &context )
-> focus_slot
{
    static constexpr focus_slot order[] = {
        focus_slot::tab_active,
        focus_slot::tab_completed,
        focus_slot::tab_failed,
        focus_slot::search,
        focus_slot::list,
        focus_slot::track,
        focus_slot::legacy,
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
    // Close only the table now; the shared request runs the legacy screen
    // outside the frame and marks this table for reopening when it returns.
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
    // Escape in the legacy screen lands here: one layer back is this table.
    g_help_open = true;
    g_help_open_requested = true;
    g_help_close_requested = false;
}

auto empty_state_text() -> std::string
{
    if( g_open ) {
        sync_state();
    }
    return empty_state_text_internal();
}

auto list_scroll_y() -> float
{
    return g_list_scroll_y;
}

auto list_page_start() -> int
{
    if( g_open ) {
        sync_state();
    }
    return g_viewport.start;
}

void set_search_for_test( const std::string &query )
{
    std::snprintf( g_search, sizeof( g_search ), "%s", query.c_str() );
}

bool is_open()
{
    return g_open;
}

void toggle()
{
    set_open( !g_open );
}

void set_open( bool open )
{
    g_open = open;
    if( !open ) {
        clear_layer_state();
        g_legacy_pending = false;
        g_notice.clear();
    } else {
        g_focus = focus_slot::list;
        g_focus_sync = true;
    }
}

bool has_deferred_action()
{
    return ui2::all_bindings::is_pending() || g_legacy_pending;
}

bool take_deferred_action()
{
    if( ui2::all_bindings::is_pending() ) {
        // The shared F1-table footer row: the same legacy screen whichever
        // panel queued it, and the requesting table is marked for reopening.
        ui2::all_bindings::take();
        return true;
    }
    if( !g_legacy_pending || g == nullptr ) {
        return false;
    }
    g_legacy_pending = false;
    set_open( false );
    cata_imgui::legacy_popup_scope imgui_gate;
    g->list_missions();
    return true;
}

void reset_session()
{
    g_open = false;
    g_tab = tab_kind::active;
    g_search[0] = '\0';
    g_tab_dirty = true;
    g_synced_once = false;
    g_source.clear();
    g_rows.clear();
    g_visible.clear();
    g_applied_query.clear();
    g_viewport = {};
    g_focus = focus_slot::list;
    g_focus_sync = false;
    g_legacy_pending = false;
    g_notice.clear();
    g_list_scroll_y = 0.0f;
    g_drawn_focus_ring = false;
    clear_layer_state();
}

void set_tab( tab_kind tab )
{
    if( g_tab == tab ) {
        return;
    }
    g_tab = tab;
    g_tab_dirty = true;
    g_notice.clear();
    if( tab != tab_kind::active && g_focus == focus_slot::track ) {
        g_focus = focus_slot::list;
        g_focus_sync = true;
    }
}

tab_kind current_tab()
{
    return g_tab;
}

namespace
{

auto focus_slot_for_tab( tab_kind tab ) -> focus_slot
{
    switch( tab ) {
        case tab_kind::active:
            return focus_slot::tab_active;
        case tab_kind::completed:
            return focus_slot::tab_completed;
        case tab_kind::failed:
            return focus_slot::tab_failed;
        default:
            return focus_slot::tab_active;
    }
}

auto is_tab_focus_slot( focus_slot slot ) -> bool
{
    return slot == focus_slot::tab_active ||
           slot == focus_slot::tab_completed ||
           slot == focus_slot::tab_failed;
}

auto switch_tab_delta( int delta ) -> bool
{
    const auto count = static_cast<int>( tab_kind::failed ) + 1;
    auto index = ( static_cast<int>( g_tab ) + delta ) % count;
    if( index < 0 ) {
        index += count;
    }
    const auto next = static_cast<tab_kind>( index );
    if( next == g_tab ) {
        return false;
    }
    const bool tab_focus = is_tab_focus_slot( g_focus );
    set_tab( next );
    if( tab_focus ) {
        g_focus = focus_slot_for_tab( next );
    }
    g_scroll_to_selection = false;
    return true;
}

} // namespace

bool track_mission( mission *target )
{
    if( g == nullptr || target == nullptr ) {
        return false;
    }
    avatar &you = get_avatar();
    const std::vector<mission *> active = you.get_active_missions();
    if( std::ranges::find( active, target ) == active.end() ) {
        return false;
    }
    you.set_active_mission( *target );
    if( g_open ) {
        sync_state();
        const auto row_it = std::ranges::find( g_rows, target->get_id(), &mission_row::id );
        if( row_it != g_rows.end() ) {
            const int source = static_cast<int>( row_it - g_rows.begin() );
            const auto vis_it = std::ranges::find( g_visible, source );
            if( vis_it != g_visible.end() ) {
                g_viewport.selected = static_cast<int>( vis_it - g_visible.begin() );
                ui2::list::clamp_view( g_viewport, g_visible.size() );
            }
        }
    }
    g_notice = string_format( "已将“%s”设为当前追踪任务。", target->name() );
    return true;
}

auto selected_mission_id() -> int
{
    if( g_open ) {
        sync_state();
    }
    const mission *selected = selected_mission_internal();
    return selected != nullptr ? selected->get_id() : -1;
}

auto selected_mission_name() -> std::string
{
    if( g_open ) {
        sync_state();
    }
    mission *selected = selected_mission_internal();
    return selected != nullptr ? selected->name() : std::string();
}

auto visible_mission_ids() -> std::vector<int>
{
    if( g_open ) {
        sync_state();
    }
    std::vector<int> ids;
    ids.reserve( g_visible.size() );
    for( const int source : g_visible ) {
        if( source >= 0 && source < static_cast<int>( g_rows.size() ) ) {
            ids.push_back( g_rows[static_cast<size_t>( source )].id );
        }
    }
    return ids;
}

auto visible_row_texts() -> std::vector<std::string>
{
    if( g_open ) {
        sync_state();
    }
    std::vector<std::string> texts;
    texts.reserve( g_visible.size() );
    for( const int source : g_visible ) {
        if( source >= 0 && source < static_cast<int>( g_rows.size() ) ) {
            texts.push_back( row_text( g_rows[static_cast<size_t>( source )] ) );
        }
    }
    return texts;
}

auto track_button_text() -> std::string
{
    if( g_open ) {
        sync_state();
    }
    if( g == nullptr || g_tab != tab_kind::active || g_visible.empty() ) {
        return {};
    }
    mission *selected = selected_mission_internal();
    if( selected == nullptr ) {
        return {};
    }
    return track_button_label( selected == get_avatar().get_active_mission() );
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
            if( g_focus == focus_slot::search ) {
                // First Escape leaves the search field; a second closes the panel.
                g_focus = focus_slot::list;
                g_focus_sync = true;
                return true;
            }
            if( !ui2::shell::handle_escape( false ) ) {
                ui2::shell::close_all();
            }
            return true;
        case key_effect::activate:
            switch( g_focus ) {
                case focus_slot::tab_active:
                    set_tab( tab_kind::active );
                    return true;
                case focus_slot::tab_completed:
                    set_tab( tab_kind::completed );
                    return true;
                case focus_slot::tab_failed:
                    set_tab( tab_kind::failed );
                    return true;
                case focus_slot::track: {
                    mission *selected = selected_mission_internal();
                    if( selected != nullptr && selected != get_avatar().get_active_mission() ) {
                        track_mission( selected );
                    }
                    return true;
                }
                case focus_slot::legacy:
                    g_legacy_pending = true;
                    return true;
                default:
                    return false;
            }
        case key_effect::changed:
            switch( id ) {
                case key_id::nav_up:
                    g_viewport.move_up( g_visible.size() );
                    g_scroll_to_selection = true;
                    return true;
                case key_id::nav_down:
                    g_viewport.move_down( g_visible.size() );
                    g_scroll_to_selection = true;
                    return true;
                case key_id::page_prev:
                    g_viewport.prev_page( g_visible.size() );
                    g_scroll_to_selection = true;
                    return true;
                case key_id::page_next:
                    g_viewport.next_page( g_visible.size() );
                    g_scroll_to_selection = true;
                    return true;
                case key_id::first_row:
                    if( !g_visible.empty() ) {
                        g_viewport.focus( 0 );
                        g_scroll_to_selection = true;
                    }
                    return true;
                case key_id::last_row:
                    if( !g_visible.empty() ) {
                        g_viewport.focus( static_cast<int>( g_visible.size() ) - 1 );
                        g_scroll_to_selection = true;
                    }
                    return true;
                case key_id::tab_prev:
                    switch_tab_delta( -1 );
                    return true;
                case key_id::tab_next:
                    switch_tab_delta( 1 );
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
    if( ui2::all_bindings::take_reopen_request() ) {
        g_help_open = true;
        g_help_open_requested = true;
        g_help_close_requested = false;
    }

    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const panel_size size = preferred_panel_size( display.x, display.y,
                            ImGui::GetStyle().FontScaleMain );
    ImGui::SetNextWindowPos(
        ImVec2( std::max( 0.0f, ( display.x - size.width ) * 0.5f ),
                std::max( 0.0f, ( display.y - size.height ) * 0.5f ) ),
        ImGuiCond_Always );
    ImGui::SetNextWindowSize( ImVec2( size.width, size.height ), ImGuiCond_Always );
    if( !ImGui::Begin( "任务追踪 (只读)###ui2_missions_window", &g_open,
                       ImGuiWindowFlags_NoNavInputs ) ) {
        if( help_layer_open() ) {
            g_help_close_requested = true;
        }
        clear_layer_state();
        ImGui::End();
        return;
    }
    g_drawn_focus_ring = false;

    if( g == nullptr ) {
        ImGui::TextDisabled( "世界尚未载入。" );
        ImGui::End();
        return;
    }

    const bool focus_search_now = g_focus_sync && g_focus == focus_slot::search;
    if( g_focus_sync ) {
        g_focus_sync = false;
        ImGui::ClearActiveID();
    }

    const auto draw_tab_button = []( tab_kind tab, focus_slot slot ) {
        const bool active_tab = g_tab == tab;
        if( active_tab ) {
            ImGui::PushStyleColor( ImGuiCol_Button, ImVec4( 0.18f, 0.38f, 0.58f, 1.0f ) );
            ImGui::PushStyleColor( ImGuiCol_ButtonHovered, ImVec4( 0.22f, 0.46f, 0.68f, 1.0f ) );
        }
        if( ImGui::Button( tab_label( tab ), ImVec2( 90.0f, 0.0f ) ) ) {
            g_focus = slot;
            set_tab( tab );
        }
        if( ImGui::IsItemClicked() ) {
            g_focus = slot;
        }
        if( active_tab ) {
            ImGui::PopStyleColor( 2 );
        }
        draw_focus_ring( g_focus == slot );
        ImGui::SameLine();
    };
    draw_tab_button( tab_kind::active, focus_slot::tab_active );
    draw_tab_button( tab_kind::completed, focus_slot::tab_completed );
    draw_tab_button( tab_kind::failed, focus_slot::tab_failed );
    ImGui::TextDisabled( "│ 当前分类：%s", tab_label( g_tab ) );

    ImGui::SetNextItemWidth( 260.0f );
    if( focus_search_now ) {
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::InputTextWithHint( "##missions_filter", "搜索任务名称或描述…",
                              g_search, IM_ARRAYSIZE( g_search ) );
    if( ImGui::IsItemActivated() ) {
        g_focus = focus_slot::search;
    }
    draw_focus_ring( g_focus == focus_slot::search );
    ImGui::SameLine();
    if( g_search[0] != '\0' ) {
        if( ImGui::Button( "清空" ) ) {
            g_search[0] = '\0';
            g_focus = focus_slot::search;
        }
        ImGui::SameLine();
    }
    if( ImGui::SmallButton( "旧版任务界面…" ) ) {
        g_legacy_pending = true;
        g_focus = focus_slot::legacy;
    }
    if( ImGui::IsItemClicked() ) {
        g_focus = focus_slot::legacy;
    }
    draw_focus_ring( g_focus == focus_slot::legacy );

    // Read state after the search field: typing or clicking a tab updates the
    // list, selection and details in the same frame.
    sync_state();

    avatar &you = get_avatar();
    mission *tracked = you.get_active_mission();
    if( tracked != nullptr ) {
        ImGui::TextColored( ImVec4( 0.45f, 0.90f, 0.55f, 1.0f ),
                            "当前追踪：%s", tracked->name().c_str() );
    } else {
        ImGui::TextDisabled( "当前没有追踪中的任务。" );
    }
    if( !g_notice.empty() ) {
        ImGui::SameLine();
        ImGui::TextColored( ImVec4( 0.45f, 0.85f, 1.0f, 1.0f ), "│ %s", g_notice.c_str() );
    }
    ImGui::Separator();

    // Reserve the key bar before sizing the two panes: they otherwise take
    // the whole content region and the bar is clipped below the window.
    const bool keybar_visible = get_option<bool>( "UI2_KEYBAR" );
    const float keybar_height = keybar_visible ?
                                ImGui::GetTextLineHeightWithSpacing() * 2.0f +
                                ImGui::GetStyle().ItemSpacing.y * 4.0f : 0.0f;
    const float inner_height = std::max( 1.0f,
                                         ImGui::GetContentRegionAvail().y - keybar_height );
    const float row_height = std::max( 1.0f, ImGui::GetTextLineHeightWithSpacing() );
    const int rows_per_page = std::max( 1,
                                        static_cast<int>( ( inner_height - 8.0f ) / row_height ) );
    if( g_viewport.maxitems != rows_per_page ) {
        g_viewport.maxitems = rows_per_page;
        ui2::list::clamp_view( g_viewport, g_visible.size() );
    }

    const ImGuiStyle &style = ImGui::GetStyle();
    const float content_width = ImGui::GetContentRegionAvail().x;
    const float list_width = std::clamp( content_width * 0.38f, 180.0f,
                                         std::max( 180.0f, content_width - style.ItemSpacing.x - 220.0f ) );

    if( ImGui::BeginChild( "##missions_list", ImVec2( list_width, inner_height ), true,
                           ImGuiWindowFlags_NoNavInputs ) ) {
        if( g_visible.empty() ) {
            ImGui::TextDisabled( "%s", empty_state_text_internal().c_str() );
        } else {
            const int start = g_viewport.start;
            const int limit = g_viewport.visible_end( g_visible.size() );
            const float row_width = ImGui::GetContentRegionAvail().x;
            for( int current = start; current < limit; ++current ) {
                const int source = ui2::list::true_index( g_visible, current );
                if( source < 0 || source >= static_cast<int>( g_rows.size() ) ) {
                    continue;
                }
                const mission_row &row = g_rows[static_cast<size_t>( source )];
                const bool is_selected = g_viewport.selected == current;
                const ui2::list::row_cells cells{ .name = row_text( row ) };
                const ui2::list::row_colors colors =
                    ui2::list::colors_for( is_selected, c_white, false, false, false, false );
                const ui2::list::row_event event =
                    ui2::list::draw_row( current, row_width, is_selected, cells, colors );
                if( is_selected && g_focus == focus_slot::list ) {
                    draw_focus_ring( true );
                }
                if( event.clicked ) {
                    g_viewport.selected = current;
                    g_focus = focus_slot::list;
                }
                if( is_selected && g_scroll_to_selection ) {
                    // Only a navigation key asks for this; F1/Escape never do.
                    ImGui::SetScrollHereY( 0.5f );
                    g_scroll_to_selection = false;
                }
            }
        }
        g_list_scroll_y = ImGui::GetScrollY();
    }
    ImGui::EndChild();

    ImGui::SameLine();
    mission *selected = selected_mission_internal();
    if( ImGui::BeginChild( "##missions_detail", ImVec2( 0.0f, inner_height ), true,
                           ImGuiWindowFlags_NoNavInputs ) ) {
        if( selected == nullptr ) {
            ImGui::TextDisabled( "选择左侧任务查看详情。" );
        } else {
            ImGui::TextColored( ImVec4( 0.65f, 0.88f, 1.0f, 1.0f ), "%s",
                                selected->name().c_str() );
            if( selected->get_npc_id().is_valid() ) {
                if( const npc *guy = g->find_npc( selected->get_npc_id() ) ) {
                    ImGui::Text( "委托人：%s", guy->disp_name().c_str() );
                }
            }
            ImGui::Text( "状态：%s%s", tab_label( g_tab ),
                         selected == tracked ? "（当前追踪）" : "" );

            if( selected->has_deadline() ) {
                const time_point deadline = selected->get_deadline();
                ImGui::Text( "截止时间：%s", to_string( deadline ).c_str() );
                if( g_tab != tab_kind::completed ) {
                    const time_duration remaining = deadline - calendar::turn;
                    if( remaining <= 0_turns ) {
                        ImGui::TextColored( ImVec4( 1.0f, 0.45f, 0.45f, 1.0f ),
                                            "剩余时间：已过期" );
                    } else if( you.has_watch() ) {
                        ImGui::Text( "剩余时间：%s", to_string( remaining ).c_str() );
                    } else {
                        ImGui::TextDisabled( "剩余时间：需要手表查看" );
                    }
                }
            } else {
                ImGui::TextDisabled( "截止时间：无限制" );
            }

            if( selected->has_target() ) {
                const tripoint_abs_omt target = selected->get_target();
                ImGui::Text( "目标大地图坐标：(%d, %d, %d)",
                             target.x(), target.y(), target.z() );
            }

            if( g_tab == tab_kind::active ) {
                ImGui::Separator();
                const bool already_tracked = ( selected == tracked );
                ImGui::BeginDisabled( already_tracked );
                if( ImGui::Button( track_button_label( already_tracked ),
                                   ImVec2( 160.0f, 0.0f ) ) ) {
                    g_focus = focus_slot::track;
                    track_mission( selected );
                }
                ImGui::EndDisabled();
                if( ImGui::IsItemClicked() ) {
                    g_focus = focus_slot::track;
                }
                draw_focus_ring( g_focus == focus_slot::track );
            }

            ImGui::Separator();
            const std::string desc = format_tokenized_description( *selected );
            if( desc.empty() ) {
                ImGui::TextDisabled( "无任务描述。" );
            } else {
                ImGui::TextWrapped( "%s", desc.c_str() );
            }
        }
    }
    ImGui::EndChild();

    // F1 key table. It renders key_table_entries(), the same catalog the
    // dispatch gate reads, so a listed key cannot be a key the panel stopped
    // handling. Escape or F1 closes it and neither touches selection or scroll.
    const std::string help_title = std::string( "键位表" ) + "##missions";
    if( g_help_open && g_help_open_requested ) {
        g_help_popup_id = ImGui::GetCurrentWindow()->GetID( help_title.c_str() );
        ImGui::OpenPopup( help_title.c_str() );
        g_help_open_requested = false;
    }
    if( help_layer_open() ) {
        ImGui::SetNextWindowPos( ImVec2( display.x * 0.5f, display.y * 0.5f ),
                                 ImGuiCond_Always, ImVec2( 0.5f, 0.5f ) );
        ImGui::SetNextWindowSize(
            ui2::layout::key_table_size( display, ImGui::GetStyle().FontScaleMain ),
            ImGuiCond_Always );
        if( ImGui::BeginPopupModal( help_title.c_str(), nullptr,
                                    ImGuiWindowFlags_NoSavedSettings ) ) {
            ImGui::TextDisabled( "%s", "键位表 · Esc 关闭，不离开任务面板" );
            const std::pair<key_group, const char *> groups[] = {
                { key_group::nav, "导航" },
                { key_group::list, "列表与焦点" },
                { key_group::panel, "面板" },
            };
            if( ImGui::BeginChild( "##missions_keytable",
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
            ImGui::TextDisabled( "%s", "关闭后选中任务、搜索与滚动位置保持不变。" );
            const key_entry footer = key_table_all_bindings();
            const std::string footer_button =
                std::string( footer.action ) + "##missions_all_bindings";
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

    // The persistent key bar: the keys this panel really dispatches in the
    // current context. It reads the same predicate as handle_key(), so the line
    // only advertises keys the same frame would handle.
    const keybar_context key_context = context_from_state();
    g_keybar_shown.clear();
    if( keybar_visible ) {
        g_keybar_shown = keybar_text( key_context );
        ImGui::Separator();
        ImGui::TextWrapped( "%s", g_keybar_shown.c_str() );
    }

    ImGui::End();
    if( !g_open ) {
        // The title-bar close button closed the panel; do not leave a popup
        // request for the next open.
        clear_layer_state();
    }
}

} // namespace missions
} // namespace ui2

#endif // TILES
