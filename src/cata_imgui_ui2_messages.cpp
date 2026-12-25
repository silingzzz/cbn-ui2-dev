#if defined( TILES )
#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>
#endif

#include "cata_imgui_ui2_messages.h"

#if defined( TILES )

#include <algorithm>
#include <cctype>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "cata_imgui.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_layout.h"
#include "cata_imgui_ui2_list.h"
#include "cata_imgui_ui2_shell.h"
#include "messages.h"
#include "options.h"
#include "output.h"
#include "string_formatter.h"
#include "translations.h"

namespace ui2
{
namespace messages
{

namespace
{

bool g_open = false;
char g_search[128] = {};
bool g_fixture_rows = false;
std::vector<message_row> g_rows;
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

// Clear-record confirmation layer.
bool g_confirm_open = false;
bool g_confirm_open_requested = false;
bool g_confirm_close_requested = false;
ImGuiID g_confirm_popup_id = 0;

bool g_clear_pending = false;
bool g_legacy_pending = false;
std::string g_notice;
std::string g_keybar_shown;
// Set when a navigation key moves the selection: the list scrolls the new row
// into view on the next frame without scrolling on any other frame (so F1 and
// Escape leave the scroll exactly where the player left it).
bool g_scroll_to_selection = false;
float g_list_scroll_y = 0.0f;
bool g_drawn_focus_ring = false;

auto clean( const std::string &text ) -> std::string
{
    return remove_color_tags( text );
}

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

auto confirm_layer_open() -> bool
{
    return g_confirm_open || popup_open_by_id( g_confirm_popup_id );
}

auto help_layer_open() -> bool
{
    return g_help_open || popup_open_by_id( g_help_popup_id );
}

auto refresh_rows() -> void
{
    if( g_fixture_rows ) {
        return;
    }
    if( g_clear_pending ) {
        g_rows.clear();
        return;
    }
    const std::vector<std::pair<std::string, std::string>> raw =
        Messages::recent_messages( 300 );
    g_rows.clear();
    g_rows.reserve( raw.size() );
    for( const auto &entry : raw ) {
        g_rows.push_back( { .timestamp = clean( entry.first ), .text = clean( entry.second ) } );
    }
}

auto sync_state() -> void
{
    refresh_rows();
    const std::string query( g_search );
    const bool query_changed = query != g_applied_query;
    std::vector<int> next_visible = visible_indices( g_rows, query );
    const int old_source = ui2::list::true_index( g_visible, g_viewport.selected );
    const bool visible_changed = next_visible != g_visible;
    if( visible_changed || query_changed ) {
        const bool preserve_source = !query_changed && old_source >= 0;
        g_visible = std::move( next_visible );
        g_applied_query = query;
        int display = -1;
        if( preserve_source ) {
            const auto found = std::ranges::find( g_visible, old_source );
            if( found != g_visible.end() ) {
                display = static_cast<int>( found - g_visible.begin() );
            }
        }
        if( display < 0 ) {
            if( g_visible.empty() ) {
                ui2::list::reset_view( g_viewport );
                return;
            }
            display = 0;
            if( query_changed || !preserve_source ) {
                ui2::list::reset_view( g_viewport );
            }
        }
        g_viewport.selected = display;
        if( query_changed || !preserve_source ) {
            const int page = std::max( 1, g_viewport.maxitems );
            g_viewport.start = ( display / page ) * page;
        }
        ui2::list::clamp_view( g_viewport, g_visible.size() );
    } else if( g_visible.empty() ) {
        g_viewport.selected = 0;
        g_viewport.start = 0;
    } else {
        ui2::list::clamp_view( g_viewport, g_visible.size() );
    }
}

auto selected_row_internal() -> message_row
{
    const int source = ui2::list::true_index( g_visible, g_viewport.selected );
    if( source < 0 || source >= static_cast<int>( g_rows.size() ) ) {
        return {};
    }
    return g_rows[static_cast<size_t>( source )];
}

auto counts_text_internal() -> std::string
{
    return string_format( _( "显示 %d / %d 条" ), static_cast<int>( g_visible.size() ),
                          static_cast<int>( g_rows.size() ) );
}

auto empty_state_text_internal() -> std::string
{
    return g_visible.empty() ? std::string( _( "（没有匹配的消息）" ) ) : std::string();
}

auto context_from_state() -> keybar_context
{
    keybar_context context;
    context.has_rows = !g_visible.empty();
    context.search_focused = g_focus == focus_slot::search;
    context.help_open = help_layer_open();
    context.confirm_open = confirm_layer_open();
    context.focus = g_focus;
    return context;
}

auto clear_layer_state() -> void
{
    g_help_open = false;
    g_help_open_requested = false;
    g_help_close_requested = false;
    g_help_popup_id = 0;
    g_confirm_open = false;
    g_confirm_open_requested = false;
    g_confirm_close_requested = false;
    g_confirm_popup_id = 0;
    g_keybar_shown.clear();
    g_scroll_to_selection = false;
    g_focus_sync = false;
}

auto bar_action_for( const key_entry &entry, const keybar_context &context ) -> std::string
{
    if( entry.id == key_id::dismiss ) {
        if( context.confirm_open ) {
            return _( "取消确认" );
        }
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

} // namespace

auto visible_indices( const std::vector<message_row> &rows, const std::string &query )
-> std::vector<int>
{
    const auto keep = [&rows, &query]( size_t index ) {
        const message_row &row = rows[index];
        return contains_ci( row.timestamp + " " + row.text, query );
    };
    std::vector<int> indices = ui2::list::filtered_indices( rows.size(), keep );
    // Source order is oldest first; the panel fixes newest on top by reversing
    // the shared filtered view instead of inventing a second traversal.
    std::reverse( indices.begin(), indices.end() );
    return indices;
}

auto preferred_panel_size( float display_w, float display_h, float font_scale ) -> panel_size
{
    const float scale = std::max( 1.0f, font_scale );
    const ImVec2 fitted = ui2::layout::fit_panel( ImVec2( display_w, display_h ),
                          ImVec2( 700.0f * scale, 560.0f * scale ) );
    return { .width = fitted.x, .height = fitted.y };
}

auto key_catalog() -> std::vector<key_entry>
{
    std::vector<key_entry> keys;
    keys.reserve( 12 );

    keys.push_back( { .id = key_id::nav_up, .group = key_group::nav,
                      .label = "↑", .action = _( "选择上一条消息" ),
                      .bar_action = _( "上移" ), .sdl_key = SDLK_UP } );
    keys.push_back( { .id = key_id::nav_down, .group = key_group::nav,
                      .label = "↓", .action = _( "选择下一条消息" ),
                      .bar_action = _( "下移" ), .sdl_key = SDLK_DOWN } );
    keys.push_back( { .id = key_id::page_prev, .group = key_group::nav,
                      .label = "PgUp", .action = _( "上一页消息" ),
                      .bar_action = _( "上页" ), .sdl_key = SDLK_PAGEUP } );
    keys.push_back( { .id = key_id::page_next, .group = key_group::nav,
                      .label = "PgDn", .action = _( "下一页消息" ),
                      .bar_action = _( "下页" ), .sdl_key = SDLK_PAGEDOWN } );
    keys.push_back( { .id = key_id::first_row, .group = key_group::nav,
                      .label = "Home", .action = _( "跳到最新消息" ),
                      .bar_action = _( "首项" ), .sdl_key = SDLK_HOME } );
    keys.push_back( { .id = key_id::last_row, .group = key_group::nav,
                      .label = "End", .action = _( "跳到最早消息" ),
                      .bar_action = _( "末项" ), .sdl_key = SDLK_END } );

    keys.push_back( { .id = key_id::focus_next, .group = key_group::list,
                      .label = "Tab / Shift+Tab",
                      .action = _( "切换焦点（搜索→列表→旧版界面→清空）" ),
                      .bar_action = _( "切焦点" ), .sdl_key = SDLK_TAB } );
    keys.push_back( { .id = key_id::activate_focus, .group = key_group::list,
                      .label = "Enter / Space",
                      .action = _( "激活当前焦点控件（旧版消息界面 / 清空记录）" ),
                      .bar_action = _( "激活" ), .sdl_key = SDLK_SPACE } );

    // F1 is panel-local, like the other panels' tables: it is not the
    // HELP_KEYBINDINGS binding, so the event layer maps SDLK_F1 here directly.
    keys.push_back( { .id = key_id::help_keys, .group = key_group::panel,
                      .label = "F1", .action = _( "打开 / 关闭键位表" ),
                      .bar_action = _( "键位表" ), .sdl_key = SDLK_F1 } );
    keys.push_back( { .id = key_id::dismiss, .group = key_group::panel,
                      .label = "Esc", .action = _( "关闭确认/键位表，或退出搜索/关闭面板" ),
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
            return !context.confirm_open;
        case key_id::dismiss:
            // Esc closes a sub-layer, exits text input, or leaves the panel.
            return true;
        case key_id::focus_next:
            return !context.help_open && !context.confirm_open;
        default:
            break;
    }
    if( context.help_open || context.confirm_open || context.search_focused ) {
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
        case key_id::activate_focus:
            return context.focus == focus_slot::legacy || context.focus == focus_slot::clear;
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
        if( entry.sdl_key != 0 && entry.sdl_key == sdl_key ) {
            return entry.id;
        }
    }
    return std::nullopt;
}

auto focus_enabled( focus_slot /*slot*/, const keybar_context & /*context*/ ) -> bool
{
    // All four controls stay visible in the panel; Tab always has the same
    // fixed loop.
    return true;
}

auto cycle_focus( focus_slot current, bool backwards, const keybar_context &context )
-> focus_slot
{
    static constexpr focus_slot order[] = {
        focus_slot::search,
        focus_slot::list,
        focus_slot::legacy,
        focus_slot::clear,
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

auto confirm_clear_open() -> bool
{
    return g_confirm_open;
}

auto native_nav_allowed() -> bool
{
    return !g_open || confirm_layer_open() || help_layer_open();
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

void request_clear_confirm()
{
    if( g_confirm_open ) {
        return;
    }
    g_confirm_open = true;
    g_confirm_open_requested = true;
    g_confirm_close_requested = false;
}

auto accept_clear_confirm() -> bool
{
    if( !g_confirm_open && !confirm_layer_open() ) {
        return false;
    }
    g_confirm_open = false;
    g_confirm_open_requested = false;
    g_confirm_close_requested = true;
    g_clear_pending = true;
    // Reflect the cleared log immediately; refresh_rows() keeps it empty while
    // the deferred action is still waiting to run outside the frame.
    g_rows.clear();
    g_visible.clear();
    g_applied_query = std::string( g_search );
    ui2::list::reset_view( g_viewport );
    g_scroll_to_selection = false;
    return true;
}

void cancel_clear_confirm()
{
    if( !g_confirm_open ) {
        return;
    }
    g_confirm_open = false;
    g_confirm_open_requested = false;
    g_confirm_close_requested = true;
}

void set_rows_for_test( std::vector<message_row> rows )
{
    g_fixture_rows = true;
    g_rows = std::move( rows );
    g_visible.clear();
    g_applied_query.clear();
    g_search[0] = '\0';
    ui2::list::reset_view( g_viewport );
    g_viewport.maxitems = 0;
    g_scroll_to_selection = false;
}

auto selected_source_index() -> int
{
    if( g_open ) {
        sync_state();
    }
    return ui2::list::true_index( g_visible, g_viewport.selected );
}

auto selected_message() -> message_row
{
    if( g_open ) {
        sync_state();
    }
    return selected_row_internal();
}

auto counts_text() -> std::string
{
    if( g_open ) {
        sync_state();
    }
    return counts_text_internal();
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
    } else {
        g_focus = focus_slot::list;
        g_focus_sync = true;
    }
}

bool has_deferred_action()
{
    return ui2::all_bindings::is_pending() || g_clear_pending || g_legacy_pending;
}

bool take_deferred_action()
{
    if( ui2::all_bindings::is_pending() ) {
        // The shared F1-table footer row: the same legacy screen whichever
        // panel queued it, and the requesting table is marked for reopening.
        ui2::all_bindings::take();
        return true;
    }
    if( g_legacy_pending ) {
        g_legacy_pending = false;
        set_open( false );
        cata_imgui::legacy_popup_scope imgui_gate;
        Messages::display_messages();
        return true;
    }
    if( !g_clear_pending ) {
        return false;
    }
    g_clear_pending = false;
    Messages::clear_messages();
    g_rows.clear();
    g_visible.clear();
    ui2::list::reset_view( g_viewport );
    g_notice = "消息记录已清空";
    return true;
}

void reset_session()
{
    g_search[0] = '\0';
    g_fixture_rows = false;
    g_rows.clear();
    g_visible.clear();
    g_applied_query.clear();
    g_viewport = {};
    g_focus = focus_slot::list;
    g_focus_sync = false;
    g_clear_pending = false;
    g_legacy_pending = false;
    g_notice.clear();
    g_list_scroll_y = 0.0f;
    g_drawn_focus_ring = false;
    clear_layer_state();
}

auto handle_key( int sdl_key, bool shift, bool /*num_lock*/ ) -> bool
{
    if( !g_open ) {
        return false;
    }
    sync_state();
    if( g_confirm_open ) {
        if( sdl_key == SDLK_ESCAPE ) {
            cancel_clear_confirm();
            return true;
        }
        // The confirmation modal owns the rest of the keys.
        return false;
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
            if( g_focus == focus_slot::legacy ) {
                g_legacy_pending = true;
                return true;
            }
            if( g_focus == focus_slot::clear ) {
                request_clear_confirm();
                return true;
            }
            return false;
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
    }
    sync_state();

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
    if( !ImGui::Begin( "消息记录", &g_open, ImGuiWindowFlags_NoNavInputs ) ) {
        if( confirm_layer_open() ) {
            g_confirm_close_requested = true;
        }
        if( help_layer_open() ) {
            g_help_close_requested = true;
        }
        clear_layer_state();
        ImGui::End();
        return;
    }
    g_drawn_focus_ring = false;

    const bool focus_search_now = g_focus_sync && g_focus == focus_slot::search;
    if( g_focus_sync ) {
        g_focus_sync = false;
        ImGui::ClearActiveID();
    }

    ImGui::SetNextItemWidth( 260.0f );
    if( focus_search_now ) {
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::InputTextWithHint( "##messages_search", "搜索时间或内容…", g_search,
                              IM_ARRAYSIZE( g_search ) );
    if( ImGui::IsItemActivated() ) {
        g_focus = focus_slot::search;
    }
    draw_focus_ring( g_focus == focus_slot::search );
    ImGui::SameLine();
    // Read the count after the search field: typing a filter updates the list,
    // count and detail in the same frame.
    sync_state();
    ImGui::TextDisabled( "%s", counts_text_internal().c_str() );
    ImGui::SameLine();
    if( ImGui::SmallButton( "旧版消息界面…" ) ) {
        g_legacy_pending = true;
        g_focus = focus_slot::legacy;
    }
    if( ImGui::IsItemClicked() ) {
        g_focus = focus_slot::legacy;
    }
    draw_focus_ring( g_focus == focus_slot::legacy );

    if( ImGui::Button( "清空记录" ) ) {
        g_focus = focus_slot::clear;
        request_clear_confirm();
    }
    if( ImGui::IsItemClicked() ) {
        g_focus = focus_slot::clear;
    }
    draw_focus_ring( g_focus == focus_slot::clear );
    if( !g_notice.empty() ) {
        ImGui::SameLine();
        ImGui::TextColored( ImVec4( 0.55f, 0.85f, 0.55f, 1.0f ), "%s", g_notice.c_str() );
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
    const int rows_per_page = std::max( 1, static_cast<int>( ( inner_height - 8.0f ) / row_height ) );
    if( g_viewport.maxitems != rows_per_page ) {
        g_viewport.maxitems = rows_per_page;
        ui2::list::clamp_view( g_viewport, g_visible.size() );
    }

    const ImGuiStyle &style = ImGui::GetStyle();
    const float content_width = ImGui::GetContentRegionAvail().x;
    const float list_width = std::clamp(
                                 ( content_width - style.ItemSpacing.x ) * 0.45f, 160.0f,
                                 std::max( 160.0f, content_width - style.ItemSpacing.x - 140.0f ) );

    if( ImGui::BeginChild( "messages_list", ImVec2( list_width, inner_height ), true,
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
                const message_row &row = g_rows[static_cast<size_t>( source )];
                const bool is_selected = g_viewport.selected == current;
                const ui2::list::row_cells cells{ .name = row.text };
                const ui2::list::row_colors colors =
                    ui2::list::colors_for( is_selected, c_white, false, false, false, false );
                const ui2::list::row_event event =
                    ui2::list::draw_row( current, row_width, is_selected, cells, colors );
                if( is_selected && g_focus == focus_slot::list ) {
                    draw_focus_ring( true );
                }
                if( event.hovered ) {
                    ImGui::SetTooltip( "%s", row.timestamp.c_str() );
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
    if( ImGui::BeginChild( "messages_detail", ImVec2( 0.0f, inner_height ), true,
                           ImGuiWindowFlags_NoNavInputs ) ) {
        const int source = ui2::list::true_index( g_visible, g_viewport.selected );
        if( source < 0 || source >= static_cast<int>( g_rows.size() ) ) {
            ImGui::TextDisabled( "选择一条消息查看详情。" );
        } else {
            const message_row &row = g_rows[static_cast<size_t>( source )];
            ImGui::TextDisabled( "时间：%s", row.timestamp.c_str() );
            ImGui::Separator();
            ImGui::PushTextWrapPos();
            ImGui::TextUnformatted( row.text.c_str() );
            ImGui::PopTextWrapPos();
        }
    }
    ImGui::EndChild();

    // Clear-record confirmation layer. Escape closes only this modal and leaves
    // the log, selection and scroll untouched.
    const std::string confirm_title = std::string( "确认清空" ) + "##messages_confirm";
    if( g_confirm_open && g_confirm_open_requested ) {
        g_confirm_popup_id = ImGui::GetCurrentWindow()->GetID( confirm_title.c_str() );
        ImGui::OpenPopup( confirm_title.c_str() );
        g_confirm_open_requested = false;
    }
    if( confirm_layer_open() ) {
        const float top = ui2::shell::workspace_top();
        ImGui::SetNextWindowPos( ui2::layout::workspace_center( display, top ),
                                 ImGuiCond_Always, ImVec2( 0.5f, 0.5f ) );
        ImGui::SetNextWindowSizeConstraints( ImVec2( 0.0f, 0.0f ),
                                             ui2::layout::fit_panel_below( {
            .display = display, .requested = display, .top = top,
        } ) );
        if( ImGui::BeginPopupModal( confirm_title.c_str(), nullptr,
                                    ImGuiWindowFlags_NoSavedSettings |
                                    ImGuiWindowFlags_AlwaysAutoResize ) ) {
            ImGui::TextUnformatted( "确认清空当前消息记录？不可撤销。" );
            ImGui::Separator();
            ImGui::TextDisabled( "%s", "确认后消息记录将被清空；Esc 仅关闭本确认。" );
            ImGui::Spacing();
            if( ImGui::Button( "确认清空##messages_confirm_yes", ImVec2( 140.0f, 30.0f ) ) ) {
                accept_clear_confirm();
            }
            ImGui::SameLine();
            if( ImGui::Button( "取消##messages_confirm_no", ImVec2( 100.0f, 30.0f ) ) ) {
                cancel_clear_confirm();
            }
            if( g_confirm_close_requested ) {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    }
    g_confirm_close_requested = false;
    if( g_confirm_popup_id != 0 && !popup_open_by_id( g_confirm_popup_id ) ) {
        g_confirm_open = false;
        g_confirm_open_requested = false;
        g_confirm_popup_id = 0;
    }

    // F1 key table. It renders key_table_entries(), the same catalog the
    // dispatch gate reads, so a listed key cannot be a key the panel stopped
    // handling. Escape or F1 closes it and neither touches selection or scroll.
    const std::string help_title = std::string( "键位表" ) + "##messages";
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
            ImGui::TextDisabled( "%s", "键位表 · Esc 关闭，不离开消息面板" );
            const std::pair<key_group, const char *> groups[] = {
                { key_group::nav, "导航" },
                { key_group::list, "列表与焦点" },
                { key_group::panel, "面板" },
            };
            if( ImGui::BeginChild( "##messages_keytable",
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
            ImGui::TextDisabled( "%s", "关闭后选中消息、搜索与滚动位置保持不变。" );
            const key_entry footer = key_table_all_bindings();
            const std::string footer_button =
                std::string( footer.action ) + "##messages_all_bindings";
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

} // namespace messages
} // namespace ui2

#endif // TILES
