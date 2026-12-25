#include "cata_imgui_ui2_craft.h"
#include "cata_imgui_ui2_shell.h"

#if defined( TILES )

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <optional>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>

#include "avatar.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_layout.h"
#include "cata_imgui_ui2_list.h"
#include "character.h"
#include "craft_command.h"
#include "crafting.h"
#include "inventory.h"
#include "item.h"
#include "messages.h"
#include "options.h"
#include "player_activity.h"
#include "recipe.h"
#include "recipe_dictionary.h"
#include "requirements.h"
#include "string_formatter.h"
#include "translations.h"

namespace
{

bool g_open = false;
bool g_only_craftable = false;
const recipe *g_selected = nullptr;
int g_batch = 1;
char g_search[128] = "";
// Total steps of the craft started from this window; used for the progress bar.
int g_activity_total_moves = 0;
bool g_pending_cancel = false;
bool g_pending_start = false;
bool g_legacy_pending = false;
const recipe *g_pending_recipe = nullptr;
int g_pending_batch = 1;
std::string g_notice;
bool g_notice_is_queue_pause = false;
// Tracks the ACT_CRAFT transition so completion gets its own notice.
bool g_was_crafting = false;
bool g_suppress_completion_notice = false;
// Recipe started from this window, used to tell whether the result fit in the
// backpack or was placed on the ground because of volume/weight.
const recipe *g_last_craft_recipe = nullptr;
// Result quantity before the craft. Comparing before/after avoids treating a
// pre-existing stack as the newly crafted product.
int g_last_craft_result_count = 0;
int g_last_craft_result_charges = 0;
std::string g_last_query;
bool g_last_only_craftable = false;

// The recipe list uses the same viewport/filter/row skeleton as pickup and
// container panels. Source rows are the available non-nested recipes; matches
// maps display positions to source indices through ui2::list.
std::vector<const recipe *> g_candidates;
std::vector<int> g_matches;
ui2::list::viewport g_viewport;
float g_list_scroll_y = 0.0f;

// Row right-click menu. One popup id serves every recipe row: a right click
// selects the row, remembers the pointer and opens the menu after the detail
// child so its geometry is not clipped. Every action shares the row-action
// catalog; none of them starts crafting directly.
bool g_context_menu_requested = false;
bool g_context_menu_close_requested = false;
bool g_context_menu_open = false;
bool g_context_menu_sdl_key_seen = false;
bool g_swallow_enter_text = false;
ImVec2 g_context_menu_pos( 0.0f, 0.0f );
ImVec2 g_context_menu_last_size( 0.0f, 0.0f );
int g_context_menu_cursor = -1;
ui2::craft::row_action_query g_context_menu_query;
ui2::craft::craft_context_menu_state g_context_menu_state;
std::vector<ui2::craft::craft_row_rect> g_row_rects;
std::vector<ui2::craft::row_action_item> g_inline_row_actions;
ui2::craft::row_action_query g_inline_row_action_query;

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

auto rect_from_imvec( const ImVec2 &min_pt, const ImVec2 &max_pt ) -> ui2::craft::context_menu_rect
{
    return { .x0 = min_pt.x, .y0 = min_pt.y, .x1 = max_pt.x, .y1 = max_pt.y };
}

auto clip_rect_to( const ui2::craft::context_menu_rect &rect,
                   const ImVec2 &clip_min, const ImVec2 &clip_max ) -> ui2::craft::context_menu_rect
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

// Keyboard focus ring and the F1/confirmation layers. Escape unwinds one
// layer at a time: confirmation/table first, then the panel.
ui2::craft::focus_slot g_focus = ui2::craft::focus_slot::list;
bool g_focus_sync = false;
bool g_confirm_open = false;
bool g_confirm_open_requested = false;
bool g_confirm_close_requested = false;
const recipe *g_confirm_recipe = nullptr;
int g_confirm_batch = 1;
bool g_help_open = false;
bool g_help_open_requested = false;
bool g_help_close_requested = false;
std::string g_keybar_shown;

struct queue_entry {
    const recipe *rec = nullptr;
    int batch = 1;
};
std::vector<queue_entry> g_queue;
bool g_queue_blocked = false;
// Set when the player explicitly resumes a paused queue; enqueuing alone never
// wakes the game loop or drains the queue out from under the panel.
bool g_queue_resume_pending = false;
// Panel dimensions are re-clamped whenever the draw-space viewport changes, so
// shrinking the window with SetWindowPos cannot leave a 1180x820 panel clipped
// past the bottom edge and its controls misaligned with hit testing.
bool g_panel_display_initialized = false;
float g_panel_display_w = 0.0f;
float g_panel_display_h = 0.0f;
float g_panel_workspace_top = 0.0f;
// ImGui popup IDs recorded when each popup is opened. The event-layer Escape
// guard checks the real ImGui popup state through these IDs as well as the
// logical flags, so a desynced flag can never let one Escape unwind two layers.
ImGuiID g_confirm_popup_id = 0;
ImGuiID g_help_popup_id = 0;
ui2::craft::screen_rect g_queue_add_rect;
ui2::craft::screen_rect g_queue_start_rect;
std::string g_queue_start_label;
ui2::craft::screen_rect g_confirm_yes_rect;
ui2::craft::screen_rect g_confirm_no_rect;

auto current_item_rect() -> ui2::craft::screen_rect
{
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    return ui2::craft::screen_rect{ .x0 = min.x, .y0 = min.y, .x1 = max.x, .y1 = max.y };
}

auto plain_text( const std::string &raw ) -> std::string
{
    std::string out;
    std::size_t pos = 0;
    while( pos < raw.size() ) {
        const std::size_t open = raw.find( '<', pos );
        if( open == std::string::npos ) {
            out += raw.substr( pos );
            break;
        }
        out += raw.substr( pos, open - pos );
        const std::size_t close = raw.find( '>', open );
        if( close == std::string::npos ) {
            break;
        }
        pos = close + 1;
    }
    return out;
}

auto confirm_title() -> std::string
{
    return std::string( _( "确认制作" ) ) + "##craft_confirm";
}

auto help_title() -> std::string
{
    return std::string( _( "键位表" ) ) + "##craft";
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

auto lower_copy( std::string text ) -> std::string
{
    std::transform( text.begin(), text.end(), text.begin(),
    []( unsigned char c ) {
        return static_cast<char>( std::tolower( c ) );
    } );
    return text;
}

/// All available non-nested recipes, sorted by result name. Filtering and the
/// final ordering go through ui2::list::view_indices() below.
auto build_candidates() -> std::vector<const recipe *>
{
    Character &you = get_avatar();
    const recipe_subset available = you.get_available_recipes( you.crafting_inventory() );
    std::vector<const recipe *> rows;
    rows.reserve( available.size() );
    for( const recipe *rec : available ) {
        // Learned sets can retain obsolete/migrated recipes from old saves or
        // test state; result_name() would log a missing item for them.
        if( rec != nullptr && !rec->is_nested() && !rec->obsolete &&
            rec->result().is_valid() ) {
            rows.push_back( rec );
        }
    }
    std::sort( rows.begin(), rows.end(), []( const recipe * a, const recipe * b ) {
        return lower_copy( plain_text( a->result_name() ) ) <
               lower_copy( plain_text( b->result_name() ) );
    } );
    return rows;
}

auto selected_can_make( const recipe &rec ) -> bool
{
    const inventory &inv = get_avatar().crafting_inventory();
    const int batch = std::max( 1, std::min( g_batch, 50 ) );
    return rec.deduped_requirements().can_make_with_inventory(
               inv, rec.get_component_filter(), batch );
}

auto row_action_query_now() -> ui2::craft::row_action_query
{
    ui2::craft::row_action_query query;
    query.has_selection = g_selected != nullptr;
    query.can_start = query.has_selection && selected_can_make( *g_selected );
    query.batch = std::max( 1, std::min( g_batch, 50 ) );
    return query;
}

/// Display row of the selected recipe in `g_matches`, or -1 when it is not
/// part of the current filtered view.
auto display_of_selected() -> int
{
    if( g_selected == nullptr ) {
        return -1;
    }
    for( int display = 0; display < static_cast<int>( g_matches.size() ); ++display ) {
        const auto source = static_cast<std::size_t>( g_matches[static_cast<std::size_t>( display )] );
        if( source < g_candidates.size() && g_candidates[source] == g_selected ) {
            return display;
        }
    }
    return -1;
}

/// Rebuild the source rows and shared filtered view. Query/filter changes
/// reset the selection to the first match, matching the legacy panel.
void refresh_model()
{
    g_candidates = build_candidates();
    const std::string query = g_search[0] != '\0' ?
                              lower_copy( std::string( g_search ) ) : std::string();
    const inventory &inv = get_avatar().crafting_inventory();
    const ui2::list::view_query list_query {
        .keep = [&query, &inv]( std::size_t source ) {
            const recipe *rec = g_candidates[source];
            if( rec == nullptr ) {
                return false;
            }
            if( !query.empty() &&
                lower_copy( plain_text( rec->result_name() ) ).find( query ) ==
                std::string::npos ) {
                return false;
            }
            if( g_only_craftable &&
                !rec->deduped_requirements().can_make_with_inventory(
                    inv, rec->get_component_filter(), g_batch ) ) {
                return false;
            }
            return true;
        },
        .key_of = []( std::size_t source ) {
            const recipe *rec = g_candidates[source];
            return ui2::list::sort_key{
                .category = "",
                .name = lower_copy( plain_text( rec->result_name() ) ),
            };
        },
        .order = ui2::list::sort_order::name,
    };
    g_matches = ui2::list::view_indices( g_candidates.size(), list_query );

    const bool filter_changed = query != g_last_query ||
                                g_only_craftable != g_last_only_craftable;
    if( filter_changed ) {
        g_last_query = query;
        g_last_only_craftable = g_only_craftable;
        ui2::list::reset_view( g_viewport );
        g_selected = g_matches.empty() ?
                     nullptr :
                     g_candidates[static_cast<std::size_t>( g_matches.front() )];
    } else if( g_selected == nullptr && !g_matches.empty() ) {
        g_selected = g_candidates[static_cast<std::size_t>( g_matches.front() )];
    }

    if( g_viewport.maxitems <= 0 ) {
        g_viewport.maxitems = 10;
    }
    ui2::list::clamp_view( g_viewport, g_matches.size() );
    if( !g_matches.empty() ) {
        // Do not re-anchor the selection every frame: starting a craft deducts
        // components, which can make the selected recipe disappear from the
        // craftable set mid-activity. Only follow the selection when it is
        // still visible; when the filter itself changed it was reset above.
        const int display = display_of_selected();
        if( display >= 0 && g_viewport.selected != display ) {
            g_viewport.focus( display );
        }
    }
}

void sync_selected_to_viewport()
{
    const int source = ui2::list::true_index( g_matches, g_viewport.selected );
    if( source >= 0 && static_cast<std::size_t>( source ) < g_candidates.size() ) {
        g_selected = g_candidates[static_cast<std::size_t>( source )];
    }
}

auto current_is_crafting() -> bool
{
    const Character &you = get_avatar();
    return you.activity && you.activity->id().str() == "ACT_CRAFT";
}

auto build_keybar_context() -> ui2::craft::keybar_context
{
    ui2::craft::keybar_context context;
    context.has_rows = !g_matches.empty();
    context.has_selection = g_selected != nullptr;
    context.is_crafting = current_is_crafting();
    context.confirm_open = confirm_layer_open();
    context.help_open = help_layer_open();
    context.text_input_focused = g_focus == ui2::craft::focus_slot::search ||
                                 g_focus == ui2::craft::focus_slot::batch;
    context.search_focused = g_focus == ui2::craft::focus_slot::search;
    context.focus = g_focus;
    context.batch = std::max( 1, std::min( g_batch, 50 ) );
    context.can_start = context.has_selection && g_selected != nullptr &&
                        selected_can_make( *g_selected );
    return context;
}

void draw_focus_ring( bool focused )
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
}

void clear_queue_pause_state();

void queue_current()
{
    if( g_selected == nullptr ) {
        return;
    }
    g_queue.push_back( queue_entry{ g_selected, g_batch } );
    // Any of the queue mutations (enqueue, reorder, remove) clears the pause
    // flag and its pause notice through the same path so a paused queue cannot
    // stay blocked after the player edits it.
    clear_queue_pause_state();
}

void set_notice( std::string text, bool queue_pause = false )
{
    g_notice = std::move( text );
    g_notice_is_queue_pause = queue_pause;
}

void clear_notice()
{
    g_notice.clear();
    g_notice_is_queue_pause = false;
}

void clear_queue_pause_state()
{
    g_queue_blocked = false;
    if( g_queue.empty() ) {
        g_queue_resume_pending = false;
    }
    if( g_notice_is_queue_pause ) {
        clear_notice();
    }
}

void clear_queue_state_when_empty()
{
    if( g_queue.empty() ) {
        clear_queue_pause_state();
    }
}

void request_start_confirm( const recipe &rec, int batch )
{
    g_confirm_recipe = &rec;
    g_confirm_batch = std::max( 1, std::min( batch, 50 ) );
    g_confirm_open = true;
    g_confirm_open_requested = true;
    g_confirm_close_requested = false;
}

void close_confirm()
{
    g_confirm_open = false;
    g_confirm_recipe = nullptr;
    g_confirm_open_requested = false;
    g_confirm_close_requested = true;
}

auto start_craft( const recipe &rec, int batch ) -> bool
{
    Character &you = get_avatar();
    g_last_craft_result_count = you.amount_of( rec.result(), false );
    g_last_craft_result_charges = you.charges_of( rec.result() );
    g_activity_total_moves = rec.batch_time( batch, 1.0f, 0 );
    you.make_craft( rec.ident(), batch, you.bub_pos() );
    if( you.activity && you.activity->id().str() == "ACT_CRAFT" ) {
        g_last_craft_recipe = &rec;
        set_notice( "已提交制作：" + plain_text( rec.result_name() ) + " ×" +
                    std::to_string( batch ) );
        add_msg( m_info, "新版制作：提交 %s ×%d，组件与工具仍由原制作流程检查。",
                 plain_text( rec.result_name() ).c_str(), batch );
        return true;
    }
    const bool user_canceled = you.last_craft->user_canceled();
    g_activity_total_moves = 0;
    g_last_craft_recipe = nullptr;
    g_last_craft_result_count = 0;
    g_last_craft_result_charges = 0;
    set_notice( ui2::craft::start_failure_notice( rec.result_name(), user_canceled ) );
    return false;
}

} // namespace

namespace ui2
{
namespace craft
{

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
    if( open ) {
        g_panel_display_initialized = false;
    }
    if( !open ) {
        if( confirm_layer_open() ) {
            g_confirm_close_requested = true;
        }
        if( help_layer_open() ) {
            g_help_close_requested = true;
        }
        g_help_open = false;
        g_help_open_requested = false;
        g_confirm_open = false;
        g_confirm_recipe = nullptr;
        g_confirm_open_requested = false;
        g_keybar_shown.clear();
        g_focus_sync = false;
        clear_context_menu();
    } else {
        g_focus = focus_slot::list;
        g_focus_sync = true;
    }
}

bool has_deferred_action()
{
    if( ui2::all_bindings::is_pending() ) {
        return true;
    }
    if( g_pending_cancel || g_pending_start || g_legacy_pending ||
        g_queue_resume_pending ) {
        return true;
    }
    // Enqueuing a recipe is a panel edit, not a wake request: only an explicit
    // resume (or a start/cancel/legacy handoff) drains the queue. Reporting an
    // idle non-empty queue here made the input wait fabricate a wake click on
    // the very same tick as Q/"加入队列", immediately starting and closing the
    // panel with an empty queue.
    return false;
}

void request_cancel()
{
    g_pending_cancel = true;
}

bool take_deferred_cancel()
{
    if( !g_pending_cancel ) {
        return false;
    }
    g_pending_cancel = false;
    Character &you = get_avatar();
    if( you.activity && you.activity->id().str() == "ACT_CRAFT" ) {
        you.cancel_activity();
        you.invalidate_crafting_inventory();
        g_activity_total_moves = 0;
        g_was_crafting = false;
        g_suppress_completion_notice = false;
        g_last_craft_recipe = nullptr;
        g_last_craft_result_count = 0;
        g_last_craft_result_charges = 0;
        g_queue_blocked = !g_queue.empty();
        set_notice( g_queue.empty() ? "已取消当前制作。" : "已取消当前制作，队列暂停。",
                    !g_queue.empty() );
    } else {
        set_notice( "当前没有可取消的制作。" );
    }
    return true;
}

void reset_session()
{
    g_selected = nullptr;
    g_batch = 1;
    g_only_craftable = false;
    g_search[0] = '\0';
    g_last_query.clear();
    g_last_only_craftable = false;
    g_activity_total_moves = 0;
    g_pending_cancel = false;
    g_pending_start = false;
    g_legacy_pending = false;
    g_pending_recipe = nullptr;
    g_pending_batch = 1;
    clear_notice();
    g_was_crafting = false;
    g_suppress_completion_notice = false;
    g_last_craft_recipe = nullptr;
    g_last_craft_result_count = 0;
    g_last_craft_result_charges = 0;
    g_queue.clear();
    g_queue_blocked = false;
    g_queue_resume_pending = false;
    g_panel_display_initialized = false;
    g_panel_display_w = 0.0f;
    g_panel_display_h = 0.0f;
    g_panel_workspace_top = 0.0f;
    g_confirm_popup_id = 0;
    g_help_popup_id = 0;
    g_queue_add_rect = {};
    g_queue_start_rect = {};
    g_queue_start_label.clear();
    g_confirm_yes_rect = {};
    g_confirm_no_rect = {};
    g_candidates.clear();
    g_matches.clear();
    ui2::list::reset_view( g_viewport );
    g_viewport.maxitems = 0;
    g_focus = focus_slot::list;
    g_focus_sync = false;
    g_confirm_open = false;
    g_confirm_open_requested = false;
    g_confirm_close_requested = false;
    g_confirm_recipe = nullptr;
    g_confirm_batch = 1;
    g_help_open = false;
    g_help_open_requested = false;
    g_help_close_requested = false;
    g_keybar_shown.clear();
    g_list_scroll_y = 0.0f;
    g_inline_row_actions.clear();
    g_inline_row_action_query = {};
    clear_context_menu();
    ui2::all_bindings::abandon_request();
    ui2::all_bindings::take_reopen_request();
}

bool take_deferred_action()
{
    if( ui2::all_bindings::is_pending() ) {
        ui2::all_bindings::take();
        return true;
    }
    if( g_legacy_pending ) {
        g_legacy_pending = false;
        set_open( false );
        cata_imgui::legacy_popup_scope imgui_gate;
        get_avatar().craft();
        return true;
    }
    if( take_deferred_cancel() ) {
        return true;
    }
    Character &you = get_avatar();
    if( g_pending_start ) {
        g_pending_start = false;
        g_queue_resume_pending = false;
        const recipe *rec = g_pending_recipe;
        g_pending_recipe = nullptr;
        if( rec == nullptr ) {
            set_notice( "没有选中的配方。" );
            return true;
        }
        if( start_craft( *rec, std::max( 1, std::min( g_pending_batch, 50 ) ) ) ) {
            ui2::shell::return_to_game();
        }
        return true;
    }
    if( g_open && !g_queue_blocked && !you.activity && !g_queue.empty() ) {
        g_queue_resume_pending = false;
        const queue_entry entry = g_queue.front();
        const inventory &inv = you.crafting_inventory();
        if( entry.rec != nullptr && entry.rec->deduped_requirements().can_make_with_inventory(
                inv, entry.rec->get_component_filter(), entry.batch ) ) {
            if( start_craft( *entry.rec, entry.batch ) ) {
                g_queue.erase( g_queue.begin() );
                clear_queue_state_when_empty();
                ui2::shell::return_to_game();
            } else {
                g_queue_blocked = true;
                if( g_notice.starts_with( "已取消制作" ) ) {
                    set_notice( g_notice + "队列已暂停。", true );
                } else {
                    set_notice( "队列首项未能启动，队列已暂停。", true );
                }
            }
        } else {
            g_queue_blocked = true;
            set_notice( "队列首项材料不足，队列已暂停。", true );
        }
        return true;
    }
    return false;
}

auto key_catalog() -> std::vector<key_entry>
{
    std::vector<key_entry> keys;
    keys.reserve( 16 );
    keys.push_back( { .id = key_id::nav_up, .group = key_group::nav,
                      .label = "↑", .action = _( "上一配方" ),
                      .bar_action = _( "上移" ), .sdl_key = SDLK_UP } );
    keys.push_back( { .id = key_id::nav_down, .group = key_group::nav,
                      .label = "↓", .action = _( "下一配方" ),
                      .bar_action = _( "下移" ), .sdl_key = SDLK_DOWN } );
    keys.push_back( { .id = key_id::page_prev, .group = key_group::nav,
                      .label = "PgUp", .action = _( "上一页（翻到末页）" ),
                      .bar_action = _( "上页" ), .sdl_key = SDLK_PAGEUP } );
    keys.push_back( { .id = key_id::page_next, .group = key_group::nav,
                      .label = "PgDn", .action = _( "下一页（翻回首行）" ),
                      .bar_action = _( "下页" ), .sdl_key = SDLK_PAGEDOWN } );
    keys.push_back( { .id = key_id::first_row, .group = key_group::nav,
                      .label = "Home", .action = _( "跳到首个配方" ),
                      .bar_action = _( "首项" ), .sdl_key = SDLK_HOME } );
    keys.push_back( { .id = key_id::last_row, .group = key_group::nav,
                      .label = "End", .action = _( "跳到末尾配方" ),
                      .bar_action = _( "末项" ), .sdl_key = SDLK_END } );

    keys.push_back( { .id = key_id::select_row, .group = key_group::list,
                      .label = "Enter", .action = _( "选中当前配方（不开始制作）" ),
                      .bar_action = _( "选中" ), .sdl_key = SDLK_RETURN } );
    keys.push_back( { .id = key_id::activate_focus, .group = key_group::list,
                      .label = "Enter / Space", .action = _( "勾选或激活当前焦点控件" ),
                      .bar_action = _( "激活" ), .sdl_key = SDLK_SPACE } );
    keys.push_back( { .id = key_id::focus_next, .group = key_group::list,
                      .label = "Tab / Shift+Tab",
                      .action = _( "切换焦点（搜索→筛选→列表→批量→按钮）" ),
                      .bar_action = _( "切焦点" ), .sdl_key = SDLK_TAB } );

    keys.push_back( { .id = key_id::queue_selected, .group = key_group::craft,
                      .label = "Q", .action = _( "加入队列（当前配方 ×N）" ),
                      .bar_action = _( "入队 ×%d" ), .sdl_key = SDLK_Q } );
    keys.push_back( { .id = key_id::start_one, .group = key_group::craft,
                      .label = "1", .action = _( "打开确认后开始制作 1 份" ),
                      .bar_action = _( "制作 1" ), .sdl_key = SDLK_1 } );
    keys.push_back( { .id = key_id::start_n, .group = key_group::craft,
                      .label = "N", .action = _( "打开确认后开始制作批量 N 份" ),
                      .bar_action = _( "制作 ×%d" ), .sdl_key = SDLK_N } );
    keys.push_back( { .id = key_id::cancel_craft, .group = key_group::craft,
                      .label = "X", .action = _( "取消当前制作（丢弃已预扣组件）" ),
                      .bar_action = _( "取消制作" ), .sdl_key = SDLK_X } );

    keys.push_back( { .id = key_id::help_keys, .group = key_group::panel,
                      .label = "F1", .action = _( "打开 / 关闭键位表" ),
                      .bar_action = _( "键位表" ), .sdl_key = SDLK_F1 } );
    keys.push_back( { .id = key_id::dismiss, .group = key_group::panel,
                      .label = "Esc",
                      .action = _( "关闭确认/键位表，或退出搜索/关闭制作面板" ),
                      .bar_action = _( "关闭/返回" ), .sdl_key = SDLK_ESCAPE } );
    keys.push_back( { .id = key_id::hide_overlay, .group = key_group::panel,
                      .label = "F10", .action = _( "隐藏界面回到地图" ),
                      .bar_action = _( "隐藏界面" ), .sdl_key = SDLK_F10 } );
    keys.push_back( { .id = key_id::all_bindings, .group = key_group::panel,
                      .action = ui2::all_bindings::action_text(),
                      .hint = ui2::all_bindings::hint_text() } );
    return keys;
}

auto focus_enabled( focus_slot slot, const keybar_context &context ) -> bool
{
    switch( slot ) {
        case focus_slot::search:
        case focus_slot::only_craftable:
        case focus_slot::list:
        case focus_slot::batch:
            return true;
        case focus_slot::queue_selected:
            return context.has_selection;
        case focus_slot::start_one:
        case focus_slot::start_n:
            return context.has_selection && context.can_start;
        case focus_slot::cancel_craft:
            return context.is_crafting;
        default:
            return false;
    }
}

auto cycle_focus( focus_slot current, bool backwards, const keybar_context &context )
-> focus_slot
{
    static constexpr focus_slot order[] = {
        focus_slot::search,
        focus_slot::only_craftable,
        focus_slot::list,
        focus_slot::batch,
        focus_slot::queue_selected,
        focus_slot::start_one,
        focus_slot::start_n,
        focus_slot::cancel_craft,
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
        case key_id::dismiss:
            // Escape closes a sub-layer, exits text input, or leaves the panel.
            return true;
        case key_id::help_keys:
            return !context.confirm_open;
        case key_id::focus_next:
            return !context.help_open && !context.confirm_open;
        case key_id::select_row:
            return context.has_rows && !context.help_open && !context.confirm_open &&
                   !context.text_input_focused && context.focus == focus_slot::list;
        case key_id::activate_focus:
            return !context.help_open && !context.confirm_open &&
                   !context.text_input_focused &&
                   focus_enabled( context.focus, context ) &&
                   ( context.focus == focus_slot::only_craftable ||
                     context.focus == focus_slot::queue_selected ||
                     context.focus == focus_slot::start_one ||
                     context.focus == focus_slot::start_n ||
                     context.focus == focus_slot::cancel_craft );
        case key_id::nav_up:
        case key_id::nav_down:
        case key_id::page_prev:
        case key_id::page_next:
        case key_id::first_row:
        case key_id::last_row:
            return context.has_rows && !context.help_open && !context.confirm_open &&
                   !context.text_input_focused && context.focus == focus_slot::list;
        case key_id::queue_selected:
            return context.has_selection && !context.help_open &&
                   !context.confirm_open && !context.text_input_focused;
        case key_id::start_one:
        case key_id::start_n:
            return context.has_selection && context.can_start &&
                   !context.help_open && !context.confirm_open &&
                   !context.text_input_focused;
        case key_id::cancel_craft:
            return context.is_crafting && !context.help_open &&
                   !context.confirm_open && !context.text_input_focused;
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
        case key_id::select_row:
        case key_id::activate_focus:
        case key_id::focus_next:
        case key_id::nav_up:
        case key_id::nav_down:
        case key_id::page_prev:
        case key_id::page_next:
        case key_id::first_row:
        case key_id::last_row:
        case key_id::queue_selected:
            return key_effect::changed;
        case key_id::start_one:
        case key_id::start_n:
            return key_effect::confirm_start;
        case key_id::cancel_craft:
            return key_effect::cancel_craft;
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
    const key_group order[] = {
        key_group::nav, key_group::list, key_group::craft, key_group::panel
    };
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
    } else if( context.text_input_focused ) {
        text = _( "输入批量数字…" );
    }
    for( const key_entry &entry : keybar_entries( context ) ) {
        std::string action = entry.bar_action;
        if( action.find( "%d" ) != std::string::npos ) {
            action = string_format( action, context.batch );
        }
        if( !text.empty() ) {
            text += " · ";
        }
        text += entry.label + " " + action;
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
    if( sdl_key == SDLK_RETURN || sdl_key == SDLK_KP_ENTER ) {
        if( context.focus != focus_slot::list &&
            key_handles( key_id::activate_focus, context ) ) {
            return key_id::activate_focus;
        }
        if( key_handles( key_id::select_row, context ) ) {
            return key_id::select_row;
        }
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

auto keybar_shown_text() -> std::string
{
    return g_keybar_shown;
}

auto keys_help_open() -> bool
{
    return g_help_open;
}

auto confirm_start_open() -> bool
{
    return g_confirm_open;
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
    // Escape in the legacy screen lands here: one layer back is this table.
    g_help_open = true;
    g_help_open_requested = true;
    g_help_close_requested = false;
}

auto accept_confirm_start() -> bool
{
    if( !g_confirm_open || g_confirm_recipe == nullptr ) {
        return false;
    }
    g_pending_recipe = g_confirm_recipe;
    g_pending_batch = std::max( 1, std::min( g_confirm_batch, 50 ) );
    g_pending_start = true;
    close_confirm();
    return true;
}

auto request_start( int batch ) -> bool
{
    if( g_selected == nullptr || !selected_can_make( *g_selected ) ) {
        return false;
    }
    request_start_confirm( *g_selected, batch );
    return true;
}

auto context_menu_row_actions( const row_action_query &query ) ->
std::vector<row_action_item>
{
    const int batch = std::max( 1, std::min( query.batch, 50 ) );
    std::vector<row_action_item> items;
    items.push_back( {
        .id = row_action_id::queue_selected,
        .action_id = "queue_selected",
        .label = "加入制作队列（×" + std::to_string( batch ) + "）",
        .enabled = query.has_selection,
        .reason = query.has_selection ? std::string() : std::string( "没有选中的配方" ),
    } );
    items.push_back( {
        .id = row_action_id::open_confirm,
        .action_id = "open_confirm",
        .label = "打开制作确认…",
        .enabled = query.has_selection && query.can_start,
        .reason = !query.has_selection ? std::string( "没有选中的配方" ) :
                  ( query.can_start ? std::string() : std::string( "材料或工具不足" ) ),
    } );
    return items;
}

auto activate_row_action( const row_action_query &query, row_action_id id ) -> bool
{
    switch( id ) {
        case row_action_id::queue_selected:
            if( !query.has_selection || g_selected == nullptr ) {
                return false;
            }
            queue_current();
            return true;
        case row_action_id::open_confirm:
            if( !query.has_selection || !query.can_start || g_selected == nullptr ) {
                return false;
            }
            return request_start( std::max( 1, std::min( query.batch, 50 ) ) );
    }
    return false;
}

auto row_rects_for_test() -> const std::vector<craft_row_rect>& // *NOPAD*
{
    return g_row_rects;
}

auto context_menu_state_for_test() -> const craft_context_menu_state& // *NOPAD*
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

auto list_scroll_y() -> float
{
    return g_list_scroll_y;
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

auto reopen_during_craft_activity( const std::string &action, bool overlay_initialized ) -> bool
{
    if( !overlay_initialized || action != "craft" || !current_is_crafting() ) {
        return false;
    }
    ui2::shell::open_standalone( ui2::shell::panel::craft );
    return is_open();
}

auto preferred_panel_size( float display_w, float display_h ) -> panel_size
{
    constexpr float panel_x = 60.0f;
    constexpr float panel_y = 110.0f;
    constexpr float margin = 12.0f;
    const float max_width = std::max( 320.0f, display_w - panel_x - margin );
    const float max_height = std::max( 240.0f, display_h - panel_y - margin );
    return panel_size{
        .width = std::min( 1180.0f, max_width ),
        .height = std::min( 820.0f, max_height ),
    };
}

auto queue_reserved_height( float text_line_height, float frame_height, float item_spacing ) -> float
{
    // Queue title (one text line), the separator above it and three rows of
    // queue entries (text plus buttons). Padding above the separator is covered
    // by the detail body's item spacing.
    return text_line_height + frame_height * 3.0f + item_spacing * 4.0f + 3.0f;
}

auto confirm_start_batch() -> int
{
    return g_confirm_batch;
}

auto start_failure_notice( const std::string &result_name, bool canceled ) -> std::string
{
    const std::string name = plain_text( result_name );
    if( canceled ) {
        return "已取消制作：" + name + "（未选择组件或工具）。";
    }
    return "未能启动制作：" + name;
}

void queue_move_to_front( std::size_t index )
{
    if( index == 0 || index >= g_queue.size() ) {
        return;
    }
    const queue_entry moved = g_queue[index];
    g_queue.erase( g_queue.begin() + static_cast<std::ptrdiff_t>( index ) );
    g_queue.insert( g_queue.begin(), moved );
    clear_queue_pause_state();
}

void queue_move_up( std::size_t index )
{
    if( index == 0 || index >= g_queue.size() ) {
        return;
    }
    std::swap( g_queue[index], g_queue[index - 1] );
    clear_queue_pause_state();
}

void queue_remove( std::size_t index )
{
    if( index >= g_queue.size() ) {
        return;
    }
    g_queue.erase( g_queue.begin() + static_cast<std::ptrdiff_t>( index ) );
    clear_queue_pause_state();
}

auto queue_count() -> std::size_t
{
    return g_queue.size();
}

auto queue_paused() -> bool
{
    return g_queue_blocked;
}

auto notice_text() -> const std::string &
{
    return g_notice;
}

auto handle_key( int sdl_key, bool shift, bool /*num_lock*/ ) -> bool
{
    if( !g_open ) {
        return false;
    }
    if( context_menu_active() ) {
        // The row menu owns the keyboard while it is up: letters, panel action
        // keys (Q/1/N/Enter etc.) and wheel input never reach the panel behind
        // it. Only menu navigation, menu confirm and a layered Escape are
        // dispatched.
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
    refresh_model();
    if( confirm_layer_open() &&
        ( sdl_key == SDLK_RETURN || sdl_key == SDLK_KP_ENTER ) ) {
        if( g_confirm_open ) {
            accept_confirm_start();
        }
        return true;
    }
    const keybar_context context = build_keybar_context();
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
            if( confirm_layer_open() ) {
                close_confirm();
                return true;
            }
            if( help_layer_open() ) {
                g_help_open = false;
                g_help_close_requested = true;
                return true;
            }
            if( g_focus == focus_slot::search || g_focus == focus_slot::batch ) {
                // First Escape leaves the text field, a second closes the panel.
                g_focus = focus_slot::list;
                g_focus_sync = true;
                return true;
            }
            // Esc never cancels the active craft or clears the queue; it only
            // leaves the panel through the shell's Escape layering.
            if( !ui2::shell::handle_escape( false ) ) {
                ui2::shell::close_all();
            }
            return true;
        case key_effect::cancel_craft:
            request_cancel();
            return true;
        case key_effect::confirm_start:
            request_start( id == key_id::start_one ? 1 : context.batch );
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
                case key_id::select_row:
                    // Enter only commits the focused row as the selection; it
                    // never starts crafting or deducts components.
                    sync_selected_to_viewport();
                    return true;
                case key_id::focus_next:
                    g_focus = cycle_focus( g_focus, shift, context );
                    g_focus_sync = true;
                    return true;
                case key_id::activate_focus:
                    switch( g_focus ) {
                        case focus_slot::only_craftable:
                            g_only_craftable = !g_only_craftable;
                            refresh_model();
                            return true;
                        case focus_slot::queue_selected:
                            queue_current();
                            return true;
                        case focus_slot::start_one:
                            request_start( 1 );
                            return true;
                        case focus_slot::start_n:
                            request_start( g_batch );
                            return true;
                        case focus_slot::cancel_craft:
                            request_cancel();
                            return true;
                        default:
                            return true;
                    }
                case key_id::queue_selected:
                    queue_current();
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

auto focused_slot() -> focus_slot
{
    return g_focus;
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

auto selected_recipe_name() -> std::string
{
    refresh_model();
    return g_selected == nullptr ? std::string() : plain_text( g_selected->result_name() );
}

auto confirm_button_rect( bool confirm ) -> screen_rect
{
    return confirm ? g_confirm_yes_rect : g_confirm_no_rect;
}

auto queue_add_button_rect() -> screen_rect
{
    return g_queue_add_rect;
}

auto queue_start_button_rect() -> screen_rect
{
    return g_queue_start_rect;
}

auto queue_start_button_label() -> std::string
{
    return g_queue_start_label;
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
    g_row_rects.clear();
    const bool sdl_menu_key_this_frame = g_context_menu_sdl_key_seen;
    g_context_menu_sdl_key_seen = false;
    const bool menu_active = context_menu_active();
    refresh_model();
    Character &you = get_avatar();
    const bool now_crafting = current_is_crafting();
    if( g_was_crafting && !now_crafting ) {
        if( !g_suppress_completion_notice ) {
            if( g_last_craft_recipe != nullptr ) {
                const itype_id result = g_last_craft_recipe->result();
                const int now_count = you.amount_of( result, false );
                const int now_charges = you.charges_of( result );
                if( now_count > g_last_craft_result_count ||
                    now_charges > g_last_craft_result_charges ) {
                    set_notice( "制作完成，产物已入背包。" );
                } else {
                    set_notice( "制作完成，背包已满，产物放在地面。" );
                }
            } else {
                set_notice( "制作完成。" );
            }
        }
        g_suppress_completion_notice = false;
        g_last_craft_recipe = nullptr;
        g_last_craft_result_count = 0;
        g_last_craft_result_charges = 0;
    }
    g_was_crafting = now_crafting;

    const ImVec2 display_size = ImGui::GetIO().DisplaySize;
    const panel_size panel = preferred_panel_size( display_size.x, display_size.y );
    const float workspace_top = ui2::shell::workspace_top();
    const ui2::layout::panel_placement placement = ui2::layout::place_panel( {
        .display = display_size,
        .preferred_pos = ImVec2( 60.0f, 110.0f ),
        .preferred_size = ImVec2( panel.width, panel.height ),
        .top = workspace_top,
    } );
    const bool display_changed = !g_panel_display_initialized ||
                                 g_panel_display_w != display_size.x ||
                                 g_panel_display_h != display_size.y ||
                                 g_panel_workspace_top != workspace_top;
    const ImGuiCond layout_cond = display_changed ? ImGuiCond_Always : ImGuiCond_FirstUseEver;
    ImGui::SetNextWindowPos( placement.pos, layout_cond );
    if( display_changed ) {
        // First use and every viewport/top-bar change (e.g. SetWindowPos
        // shrinking the window to 1366x768) apply the clamped preferred size
        // below the shell bar. Keeping FirstUseEver here left the 1180x820
        // panel larger than the new screen after a resize, pushing controls
        // outside and out of sync with the draw space.
        ImGui::SetNextWindowSize( placement.size, ImGuiCond_Always );
        g_panel_display_initialized = true;
        g_panel_display_w = display_size.x;
        g_panel_display_h = display_size.y;
        g_panel_workspace_top = workspace_top;
    }
    if( !ImGui::Begin( "制作", &g_open, ImGuiWindowFlags_NoNavInputs ) ) {
        if( confirm_layer_open() ) {
            g_confirm_close_requested = true;
        }
        if( help_layer_open() ) {
            g_help_close_requested = true;
        }
        g_help_open = false;
        g_help_open_requested = false;
        g_confirm_open = false;
        g_confirm_recipe = nullptr;
        g_keybar_shown.clear();
        clear_context_menu();
        ImGui::End();
        return;
    }

    const bool focus_search_now = g_focus_sync && g_focus == focus_slot::search;
    const bool focus_batch_now = g_focus_sync && g_focus == focus_slot::batch;
    if( g_focus_sync ) {
        g_focus_sync = false;
        ImGui::ClearActiveID();
    }

    ImGui::SetNextItemWidth( 280.0f );
    if( focus_search_now ) {
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::BeginDisabled( menu_active );
    ImGui::InputTextWithHint( "##craft_search", "搜索产物名称…", g_search, IM_ARRAYSIZE( g_search ) );
    ImGui::EndDisabled();
    if( ImGui::IsItemActivated() && !menu_active ) {
        g_focus = focus_slot::search;
    }
    draw_focus_ring( g_focus == focus_slot::search );
    ImGui::SameLine();
    ImGui::TextDisabled( "可用配方 %d ｜ 批量 %d ｜ 组件/工具由游戏检查",
                         static_cast<int>( g_matches.size() ), g_batch );
    ImGui::SameLine();
    ImGui::BeginDisabled( menu_active );
    ImGui::Checkbox( "仅材料齐全", &g_only_craftable );
    ImGui::EndDisabled();
    if( ImGui::IsItemClicked() && !menu_active ) {
        g_focus = focus_slot::only_craftable;
    }
    draw_focus_ring( g_focus == focus_slot::only_craftable );
    ImGui::SameLine();
    if( ImGui::SmallButton( "旧版制作界面…" ) && !menu_active ) {
        g_legacy_pending = true;
    }
    // Keep top action buttons on a fixed row above the notice text so notices
    // appearing or changing length never shift the cancel button vertically.
    if( g_selected == nullptr ) {
        ImGui::BeginDisabled();
    }
    if( ImGui::Button( "加入队列（当前配方 ×N）" ) && !menu_active ) {
        queue_current();
    }
    g_queue_add_rect = current_item_rect();
    if( ImGui::IsItemClicked() && !menu_active ) {
        g_focus = focus_slot::queue_selected;
    }
    draw_focus_ring( g_focus == focus_slot::queue_selected && g_selected != nullptr );
    if( g_selected == nullptr ) {
        ImGui::EndDisabled();
    }
    const bool show_queue_start = !g_queue.empty() &&
                                  ( !now_crafting || g_queue_blocked || g_queue_resume_pending );
    g_queue_start_rect = {};
    g_queue_start_label.clear();
    if( now_crafting ) {
        ImGui::SameLine();
        if( ImGui::Button( "取消当前制作（丢弃已预扣组件）", ImVec2( 340.0f, 0.0f ) ) &&
            !menu_active ) {
            request_cancel();
        }
        if( ImGui::IsItemClicked() && !menu_active ) {
            g_focus = focus_slot::cancel_craft;
        }
        draw_focus_ring( g_focus == focus_slot::cancel_craft );
        ImGui::SameLine();
        ImGui::TextDisabled( "%s", _( "取消会丢弃已预扣的组件。" ) );
    }
    if( show_queue_start ) {
        // Queue entries are never started implicitly while idle. Show the
        // explicit action as soon as anything is queued (or paused), so the
        // player can accumulate entries and then choose when the queue starts.
        ImGui::SameLine();
        const char *start_label = g_queue_blocked ? _( "继续队列" ) : _( "开始队列" );
        if( ImGui::Button( start_label, ImVec2( 160.0f, 0.0f ) ) && !menu_active ) {
            clear_queue_pause_state();
            g_queue_resume_pending = true;
        }
        g_queue_start_rect = current_item_rect();
        g_queue_start_label = start_label;
        ImGui::SameLine();
        if( g_queue_blocked ) {
            ImGui::TextDisabled( "%s", _( "队列已暂停；继续后会尝试下一项。" ) );
        } else if( g_queue_resume_pending ) {
            ImGui::TextDisabled( "%s", _( "已请求开始队列，等待处理。" ) );
        } else {
            ImGui::TextDisabled( "%s", _( "队列已保留；点击开始后按顺序制作。" ) );
        }
    }
    if( !g_notice.empty() ) {
        ImGui::TextColored( ImVec4( 0.55f, 0.85f, 0.55f, 1.0f ), "%s", g_notice.c_str() );
    }
    ImGui::Separator();

    // Reserve the key bar before sizing the two children: they otherwise take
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
        ui2::list::clamp_view( g_viewport, g_matches.size() );
        const int display = display_of_selected();
        if( display >= 0 ) {
            g_viewport.focus( display );
        }
    }

    const ImGuiWindowFlags list_flags = ImGuiWindowFlags_NoNavInputs |
                                        ( menu_active ? ImGuiWindowFlags_NoScrollWithMouse : 0 );
    if( ImGui::BeginChild( "craft_list", ImVec2( 520.0f, inner_height ), true,
                           list_flags ) ) {
        if( g_matches.empty() ) {
            ImGui::TextDisabled( "（没有匹配的可用配方）" );
        } else {
            const int start = g_viewport.start;
            const int limit = g_viewport.visible_end( g_matches.size() );
            const float row_width = ImGui::GetContentRegionAvail().x;
            const ui2::craft::row_action_query selected_query_now = row_action_query_now();
            const std::vector<ui2::craft::row_action_item> selected_actions =
                context_menu_row_actions( selected_query_now );
            for( int cur = start; cur < limit; ++cur ) {
                const int source = ui2::list::true_index( g_matches, cur );
                if( source < 0 || static_cast<std::size_t>( source ) >= g_candidates.size() ) {
                    continue;
                }
                const recipe *rec = g_candidates[static_cast<std::size_t>( source )];
                const bool is_selected = g_selected == rec;
                const ui2::list::row_cells cells {
                    .name = plain_text( rec->result_name() ),
                    .meta = string_format( _( "难度 %d ｜ %d 步" ), rec->difficulty,
                                           rec->batch_time( 1, 1.0f, 0 ) ),
                };
                const ui2::list::row_colors colors =
                    ui2::list::colors_for( is_selected, c_white, false, false, false, false );
                const ui2::list::row_event event =
                    ui2::list::draw_row( cur, row_width, is_selected, cells, colors );
                const ui2::craft::context_menu_rect row_rect = rect_from_imvec(
                            ImGui::GetItemRectMin(), ImGui::GetItemRectMax() );
                auto row_right_clicked = ImGui::IsItemClicked( ImGuiMouseButton_Right );
                if( is_selected && g_focus == focus_slot::list ) {
                    draw_focus_ring( true );
                }
                const ImVec2 clip_min = ImGui::GetWindowDrawList()->GetClipRectMin();
                const ImVec2 clip_max = ImGui::GetWindowDrawList()->GetClipRectMax();
                const ui2::craft::context_menu_rect clipped = clip_rect_to(
                            row_rect, clip_min, clip_max );
                const bool rect_visible = clipped.x1 > clipped.x0 && clipped.y1 > clipped.y0;
                if( rect_visible ) {
                    g_row_rects.push_back( { .display_row = cur, .rect = clipped } );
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
                if( is_selected ) {
                    g_inline_row_action_query = selected_query_now;
                    g_inline_row_actions = selected_actions;
                }
                if( !menu_active ) {
                    if( event.clicked ) {
                        g_selected = rec;
                        g_viewport.focus( cur );
                        g_focus = focus_slot::list;
                    }
                    if( row_right_clicked ) {
                        // Right click selects the recipe without starting it,
                        // then opens the shared-catalog menu at the pointer.
                        g_selected = rec;
                        g_viewport.focus( cur );
                        g_focus = focus_slot::list;
                        const ui2::craft::row_action_query row_query = row_action_query_now();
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
    const ImGuiWindowFlags detail_flags = ImGuiWindowFlags_NoNavInputs |
                                          ( menu_active ? ImGuiWindowFlags_NoScrollWithMouse : 0 );
    if( ImGui::BeginChild( "craft_detail", ImVec2( 0.0f, inner_height ), true,
                           detail_flags ) ) {
        const ImGuiStyle &style = ImGui::GetStyle();
        const float queue_height = queue_reserved_height( ImGui::GetTextLineHeight(),
                                   ImGui::GetFrameHeight(), style.ItemSpacing.y );
        const float body_height = std::max(
                                      1.0f, ImGui::GetContentRegionAvail().y - queue_height -
                                      style.ItemSpacing.y );
        if( ImGui::BeginChild( "craft_detail_body", ImVec2( 0.0f, body_height ), false,
                               detail_flags ) ) {
            if( g_selected == nullptr ) {
                ImGui::TextDisabled( "先选中左侧配方。" );
            } else {
                const recipe &rec = *g_selected;
                ImGui::TextUnformatted( plain_text( rec.result_name() ).c_str() );
                ImGui::TextDisabled( "分类：%s ｜ 难度：%d ｜ 制作步数：%d",
                                     rec.category.c_str(), rec.difficulty,
                                     rec.batch_time( 1, 1.0f, 0 ) );
                ImGui::TextDisabled( "技能：%s",
                                     plain_text( rec.primary_skill_string( &get_avatar(), true ) ).c_str() );
                ImGui::TextDisabled( "相关技能：%s",
                                     plain_text( rec.required_all_skills_string() ).c_str() );

                const inventory &inv = you.crafting_inventory();
                const int batch = std::max( 1, std::min( g_batch, 50 ) );
                const bool can_make = rec.deduped_requirements().can_make_with_inventory(
                                          inv, rec.get_component_filter(), batch );
                ImGui::TextColored( can_make ? ImVec4( 0.55f, 0.90f, 0.55f, 1.0f )
                                     : ImVec4( 0.95f, 0.60f, 0.55f, 1.0f ),
                                     can_make ? "当前批次 %d：材料与工具齐全" : "当前批次 %d：材料或工具不足",
                                     batch );
                if( !can_make ) {
                    const std::string missing =
                        plain_text( rec.simple_requirements().list_missing() );
                    if( !missing.empty() ) {
                        ImGui::TextWrapped( "%s", missing.c_str() );
                    }
                }
                if( !menu_active && ImGui::TreeNode( "全部需求（组件 / 工具 / 质量）" ) ) {
                    const std::string all = plain_text( rec.simple_requirements().list_all() );
                    ImGui::TextWrapped( "%s", all.empty() ? "（无组件或工具要求）" : all.c_str() );
                    ImGui::TreePop();
                }
                bool is_crafting = false;
                if( you.activity ) {
                    const std::string act_id = you.activity->id().str();
                    is_crafting = act_id == "ACT_CRAFT";
                    ImGui::TextDisabled( "当前活动：%s", act_id.c_str() );
                    if( is_crafting ) {
                        const int moves_left = std::max( 0, you.activity->get_moves_left() );
                        if( g_activity_total_moves > 0 ) {
                            const float pct = std::clamp(
                                                  1.0f - static_cast<float>( moves_left ) /
                                                  static_cast<float>( g_activity_total_moves ),
                                                  0.0f, 1.0f );
                            const char *overlay = pct >= 1.0f ? "即将完成" : nullptr;
                            ImGui::ProgressBar( pct, ImVec2( -1.0f, 0.0f ), overlay );
                            ImGui::TextDisabled( "剩余 %d 步（总 %d 步）", moves_left,
                                                 g_activity_total_moves );
                        } else {
                            ImGui::TextDisabled( "剩余 %d 步", moves_left );
                        }
                    }
                } else {
                    ImGui::TextDisabled( "当前没有进行中的活动" );
                }
                ImGui::Separator();
                ImGui::SetNextItemWidth( 100.0f );
                if( focus_batch_now && !menu_active ) {
                    ImGui::SetKeyboardFocusHere();
                }
                ImGui::BeginDisabled( menu_active );
                ImGui::InputInt( "##craft_batch", &g_batch, 1, 10 );
                ImGui::EndDisabled();
                if( ImGui::IsItemActivated() && !menu_active ) {
                    g_focus = focus_slot::batch;
                }
                draw_focus_ring( g_focus == focus_slot::batch );
                g_batch = std::max( 1, std::min( g_batch, 50 ) );
                // Put the action buttons on a fresh row.  The numeric input's
                // spinner buttons extend past its nominal width and used to leave
                // the left half of "制作 1 次" non-clickable.
                ImGui::NewLine();
                if( !can_make ) {
                    ImGui::BeginDisabled();
                }
                if( ImGui::Button( "制作 1 次" ) && !menu_active ) {
                    request_start( 1 );
                }
                if( ImGui::IsItemClicked() && !menu_active ) {
                    g_focus = focus_slot::start_one;
                }
                draw_focus_ring( g_focus == focus_slot::start_one && can_make );
                if( ImGui::Button( "制作 N 次" ) && !menu_active ) {
                    request_start( g_batch );
                }
                if( ImGui::IsItemClicked() && !menu_active ) {
                    g_focus = focus_slot::start_n;
                }
                draw_focus_ring( g_focus == focus_slot::start_n && can_make );
                if( !can_make ) {
                    ImGui::EndDisabled();
                    ImGui::SameLine();
                    ImGui::TextDisabled( "（材料或工具不足，已禁用）" );
                }
                if( is_crafting ) {
                    ImGui::TextDisabled( "制作进行中；进度与剩余步数见上，可用顶部按钮取消。" );
                } else {
                    ImGui::TextDisabled( "%s", _( "加入队列会保留配方；可置顶 / 上移 / 移除。" ) );
                }
            }
        }
        ImGui::EndChild();

        ImGui::Separator();
        if( ImGui::BeginChild( "craft_queue", ImVec2( 0.0f, 0.0f ), false,
                               ImGuiWindowFlags_NoNavInputs ) ) {
            ImGui::Text( "制作队列：%d 项", static_cast<int>( g_queue.size() ) );
            if( g_queue_blocked ) {
                ImGui::SameLine();
                ImGui::TextColored( ImVec4( 0.95f, 0.60f, 0.55f, 1.0f ), "（已暂停）" );
            }
            if( g_queue.empty() ) {
                ImGui::TextDisabled( "（空）" );
            }
            for( std::size_t i = 0; i < g_queue.size(); ++i ) {
                const queue_entry &entry = g_queue[i];
                ImGui::PushID( static_cast<int>( i ) );
                ImGui::Text( "%zu. %s ×%d", i + 1,
                             plain_text( entry.rec->result_name() ).c_str(), entry.batch );
                ImGui::SameLine( 300.0f );
                if( i > 0 && ImGui::SmallButton( "置顶" ) && !menu_active ) {
                    queue_move_to_front( i );
                    ImGui::PopID();
                    break;
                }
                if( i > 0 ) {
                    ImGui::SameLine();
                    if( ImGui::SmallButton( "上移" ) && !menu_active ) {
                        queue_move_up( i );
                    }
                    ImGui::SameLine();
                }
                if( ImGui::Button( "移除", ImVec2( 56.0f, 22.0f ) ) && !menu_active ) {
                    queue_remove( i );
                    ImGui::PopID();
                    break;
                }
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
    }
    ImGui::EndChild();

    // Row right-click menu, drawn after the children so its geometry is not
    // clipped. Every entry comes from the shared row-action catalog and none
    // starts crafting directly: "打开制作确认…" only raises the explicit
    // confirmation layer, and "取消" is the trailing entry.
    {
        g_context_menu_state = {};
        g_context_menu_state.pointer = {
            .x0 = g_context_menu_pos.x, .y0 = g_context_menu_pos.y,
            .x1 = g_context_menu_pos.x, .y1 = g_context_menu_pos.y,
        };
        const auto *row_menu_id = "##craft_row_context";
        const bool opened_now = g_context_menu_requested;
        if( opened_now ) {
            g_context_menu_requested = false;
            ImGui::OpenPopup( row_menu_id );
        }
        if( opened_now || g_context_menu_open || g_context_menu_close_requested ) {
            const std::vector<ui2::craft::row_action_item> menu_items =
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
            for( const ui2::craft::row_action_item &item : menu_items ) {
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
                    const ui2::craft::row_action_item &item = menu_items[index];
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

    // Start confirmation layer. Starting by keyboard or mouse always lands
    // here first; Escape closes only this modal and leaves the selected recipe
    // untouched.
    const std::string confirm_popup_title = confirm_title();
    if( g_confirm_open && g_confirm_open_requested ) {
        g_confirm_popup_id = ImGui::GetCurrentWindow()->GetID( confirm_popup_title.c_str() );
        ImGui::OpenPopup( confirm_popup_title.c_str() );
        g_confirm_open_requested = false;
    }
    if( confirm_layer_open() ) {
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        const float top = ui2::shell::workspace_top();
        ImGui::SetNextWindowPos( layout::workspace_center( display, top ),
                                 ImGuiCond_Always, ImVec2( 0.5f, 0.5f ) );
        ImGui::SetNextWindowSizeConstraints( ImVec2( 0.0f, 0.0f ),
                                             layout::fit_panel_below( {
            .display = display, .requested = display, .top = top,
        } ) );
        if( ImGui::BeginPopupModal( confirm_popup_title.c_str(), nullptr,
                                    ImGuiWindowFlags_NoSavedSettings |
                                    ImGuiWindowFlags_AlwaysAutoResize ) ) {
            if( g_confirm_recipe != nullptr ) {
                ImGui::Text( "确认开始制作：%s ×%d",
                             plain_text( g_confirm_recipe->result_name() ).c_str(),
                             g_confirm_batch );
            }
            ImGui::Separator();
            ImGui::TextDisabled( "开始制作会预扣组件并进入耗时活动；Esc 仅关闭本确认。" );
            ImGui::Spacing();
            // Generous fixed targets so the whole drawn button is clickable and
            // the hover colour is not confined to a one-line-tall strip.
            if( ImGui::Button( "确认开始##craft_confirm_yes", ImVec2( 160.0f, 30.0f ) ) ) {
                accept_confirm_start();
            }
            g_confirm_yes_rect = current_item_rect();
            ImGui::SameLine();
            if( ImGui::Button( "取消##craft_confirm_no", ImVec2( 120.0f, 30.0f ) ) ) {
                close_confirm();
            }
            g_confirm_no_rect = current_item_rect();
            if( g_confirm_close_requested ) {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    }
    g_confirm_close_requested = false;
    if( g_confirm_popup_id != 0 && !popup_open_by_id( g_confirm_popup_id ) ) {
        // ImGui closed the popup itself (e.g. an outside dismissal or a failed
        // open): resync the logical layer so the next Escape is not swallowed.
        g_confirm_open = false;
        g_confirm_recipe = nullptr;
        g_confirm_open_requested = false;
        g_confirm_popup_id = 0;
    }

    // F1 key table. It renders the same catalog the dispatch gate reads, so a
    // listed key cannot be a key the panel stopped handling. Escape or F1
    // closes it and neither touches the selected recipe, search or scroll.
    const std::string help_popup_title = help_title();
    if( g_help_open && g_help_open_requested ) {
        g_help_popup_id = ImGui::GetCurrentWindow()->GetID( help_popup_title.c_str() );
        ImGui::OpenPopup( help_popup_title.c_str() );
        g_help_open_requested = false;
    }
    const ImVec2 help_display = ImGui::GetIO().DisplaySize;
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
            ImGui::TextDisabled( "%s", _( "键位表 · Esc 关闭，不离开制作面板" ) );
            const std::pair<key_group, const char *> groups[] = {
                { key_group::nav, _( "导航" ) },
                { key_group::list, _( "列表与焦点" ) },
                { key_group::craft, _( "制作" ) },
                { key_group::panel, _( "面板" ) },
            };
            if( ImGui::BeginChild( "##craft_keytable",
                                   ImVec2( 0.0f, -layout::key_table_footer_height( 1, 1 ) ),
                                   false ) ) {
                // The table is the same predicate as the bar/dispatch: list only
                // the keys this panel really handles in the current context (with
                // the table's own layer ignored so opening it does not hide rows).
                keybar_context table_context = build_keybar_context();
                table_context.help_open = false;
                table_context.confirm_open = false;
                for( const auto &[group, title] : groups ) {
                    ImGui::Spacing();
                    ImGui::SeparatorText( title );
                    for( const key_entry &entry : key_catalog() ) {
                        if( entry.id != key_id::all_bindings && entry.group == group &&
                            key_handles( entry.id, table_context ) ) {
                            ImGui::Text( "%s —— %s", entry.label.c_str(), entry.action.c_str() );
                        }
                    }
                }
            }
            ImGui::EndChild();
            ImGui::Separator();
            ImGui::TextDisabled( "%s", _( "关闭后选中配方、搜索与滚动位置保持不变。" ) );
            const key_entry footer = key_table_all_bindings();
            const std::string footer_button =
                std::string( footer.action ) + "##craft_all_bindings";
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

    const keybar_context key_context = build_keybar_context();
    g_keybar_shown.clear();
    if( keybar_visible ) {
        g_keybar_shown = keybar_text( key_context );
        ImGui::Separator();
        ImGui::TextWrapped( "%s", g_keybar_shown.c_str() );
    }

    ImGui::End();
}

} // namespace craft
} // namespace ui2

#endif // TILES
