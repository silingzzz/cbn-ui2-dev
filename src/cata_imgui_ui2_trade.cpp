#include "cata_imgui_ui2_trade.h"

#if defined( TILES )

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <optional>
#include <ranges>
#include <string>
#include <vector>

#include <SDL3/SDL.h>
#include <imgui.h>

#include "avatar.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_layout.h"
#include "cata_imgui_ui2_shell.h"
#include "cata_imgui_ui2_style.h"
#include "cata_imgui_ui2_text.h"
#include "game.h"
#include "item.h"
#include "line.h"
#include "npc.h"
#include "options.h"
#include "output.h"
#include "translations.h"
#include "units.h"

namespace
{

bool g_open = false;
npc *g_selected = nullptr;
npc *g_cached_npc = nullptr;
npc *g_pending_legacy_trade = nullptr;
npc_trading::trade_state g_state;
bool g_state_valid = false;
std::string g_status_msg;
ui2::trade::list_tab g_tab = ui2::trade::list_tab::theirs;
char g_filter[64] = "";
bool g_panel_layout_initialized = false;
float g_panel_layout_display_w = 0.0f;
float g_panel_layout_display_h = 0.0f;
float g_panel_layout_workspace_top = 0.0f;

// The F1 key table is an ImGui modal owned by this panel. The event layer only
// records the open/close request; draw() raises or dismisses the popup, and
// g_help_shown mirrors the popup so the dispatch gate sees the same state the
// player sees.
bool g_help_requested = false;
bool g_help_close_requested = false;
bool g_help_shown = false;
std::string g_keybar_shown;
// Selected pricing row of the active tab (index into its visible rows). F1 and
// Escape never touch it; navigation and clicks do.
int g_selected_row = -1;
// Set when a navigation/tab key moves the selection: the list scrolls the new
// row into view on the next frame without scrolling on any other frame (so F1
// and Escape leave the scroll exactly where the player left it).
bool g_scroll_to_row = false;
// Set when a tab key or set_tab() asks ImGui to show the other tab next frame.
bool g_tab_switch_requested = false;
// Recorded inside the detail/list child for the F1 regression: opening and
// closing the table must not move it.
float g_list_scroll_y = 0.0f;
// The row-action list and query the inline row controls read in the last drawn
// row. Kept for the same-source regression against the right-click menu.
std::vector<ui2::trade::row_action_item> g_inline_row_actions;
ui2::trade::row_action_query g_inline_row_action_query;

// Row right-click context menu. One popup id serves every row: a right click
// selects the row, remembers the pointer and opens the menu after the detail
// child, so its geometry is not clipped by the list. The items come from the
// same row_action_items() catalog the inline controls draw, and never commit
// the trade.
bool g_context_menu_requested = false;
bool g_context_menu_close_requested = false;
bool g_context_menu_open = false;
// A real SDL key was already dispatched by handle_key() since the last frame,
// so draw() must not replay the same press through ImGui::IsKeyPressed().
bool g_context_menu_sdl_key_seen = false;
bool g_swallow_enter_text = false;
ImVec2 g_context_menu_pos( 0.0f, 0.0f );
ImVec2 g_context_menu_last_size( 0.0f, 0.0f );
int g_context_menu_cursor = -1;
ui2::trade::trade_context_menu_state g_context_menu_state;
std::vector<ui2::trade::trade_row_rect> g_row_rects;
void ( *g_legacy_trade_opener )() = nullptr;
ui2::trade::context_menu_rect g_open_legacy_button_rect;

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
    g_context_menu_state = {};
    g_row_rects.clear();
}

auto rect_from_imvec( const ImVec2 &min_pt, const ImVec2 &max_pt ) -> ui2::trade::context_menu_rect
{
    return {
        .x0 = min_pt.x,
        .y0 = min_pt.y,
        .x1 = max_pt.x,
        .y1 = max_pt.y,
    };
}

auto clip_rect_to( const ui2::trade::context_menu_rect &rect,
                   const ImVec2 &clip_min, const ImVec2 &clip_max ) -> ui2::trade::context_menu_rect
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

// One source for the trade status lines shared by the buttons and the keyboard
// dispatch; each call resolves the current translation at use time.
auto status_trade_committed() -> const char * // *NOPAD*
{
    return _( "交易已成交并实时刷新清单。" );
}

auto status_trade_refused() -> const char * // *NOPAD*
{
    return _( "当前条件未满足，无法成交。" );
}

auto status_selection_reset() -> const char * // *NOPAD*
{
    return _( "已清空当前选择。" );
}

bool contains_ci( const std::string &haystack, const std::string &needle )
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

int max_qty_for( const item_pricing &ip )
{
    return ip.charges > 0 ? ip.charges : std::max( ip.count, 1 );
}

int selected_qty_for( const item_pricing &ip, bool is_theirs )
{
    if( ip.charges > 0 ) {
        return is_theirs ? ip.u_charges : ip.npc_charges;
    }
    return is_theirs ? ip.u_has : ip.npc_has;
}

auto active_items() -> std::vector<item_pricing> & // *NOPAD*
{
    return g_tab == ui2::trade::list_tab::theirs ? g_state.theirs : g_state.yours;
}

auto visible_rows_for( const std::vector<item_pricing> &items ) -> std::vector<size_t>
{
    std::vector<size_t> rows;
    for( size_t i = 0; i < items.size(); ++i ) {
        const item_pricing &ip = items[i];
        if( ip.locs.empty() || ip.locs.front() == nullptr ) {
            continue;
        }
        const std::string name = ui2::plain_text( ip.locs.front()->display_name() );
        if( contains_ci( name, g_filter ) ) {
            rows.push_back( i );
        }
    }
    return rows;
}

void normalize_selected_row()
{
    const std::vector<size_t> rows = visible_rows_for( active_items() );
    if( rows.empty() ) {
        g_selected_row = -1;
        return;
    }
    if( g_selected_row < 0 ) {
        g_selected_row = 0;
    }
    g_selected_row = std::clamp( g_selected_row, 0, static_cast<int>( rows.size() ) - 1 );
}

void refresh_cached_state( npc &target )
{
    g_state = ui2::trade::build_preview( target );
    g_cached_npc = &target;
    g_state_valid = true;
}

void draw_pricing_list( npc_trading::trade_state &state, const npc &target, bool is_theirs )
{
    g_inline_row_action_query = {};
    g_inline_row_actions.clear();
    normalize_selected_row();
    std::vector<item_pricing> &items = is_theirs ? state.theirs : state.yours;
    const std::vector<size_t> rows = visible_rows_for( items );
    for( size_t pos = 0; pos < rows.size(); ++pos ) {
        const size_t i = rows[pos];
        item_pricing &ip = items[i];
        const item *it = ip.locs.front();
        const std::string name = ui2::plain_text( it->display_name() );
        const int max_qty = max_qty_for( ip );
        const int cur_qty = selected_qty_for( ip, is_theirs );
        const ui2::trade::row_action_query action_query = ui2::trade::make_row_action_query( {
            .state = &state,
            .target = &target,
            .is_theirs = is_theirs,
            .item_index = i,
        } );
        const std::vector<ui2::trade::row_action_item> action_items =
            ui2::trade::row_action_items( ui2::trade::row_action_offers( action_query ) );
        const bool row_focused = g_selected_row == static_cast<int>( pos );
        if( row_focused ) {
            g_inline_row_action_query = action_query;
            g_inline_row_actions = action_items;
        }
        const auto action_item = [&action_items]( ui2::trade::row_action_id id )
        -> const ui2::trade::row_action_item * {
            const auto found = std::ranges::find( action_items, id,
                                                 &ui2::trade::row_action_item::id );
            return found == action_items.end() ? nullptr : &*found;
        };
        const ui2::trade::row_action_item *toggle_item =
            action_item( ui2::trade::row_action_id::item_toggle );
        const ui2::trade::row_action_item *minus_item =
            action_item( ui2::trade::row_action_id::qty_minus );
        const ui2::trade::row_action_item *plus_item =
            action_item( ui2::trade::row_action_id::qty_plus );
        bool checked = cur_qty > 0;

        ImGui::PushID( static_cast<int>( i ) );
        if( row_focused ) {
            ImGui::TextColored( ImVec4( 0.65f, 0.88f, 1.0f, 1.0f ), "▸" );
        } else {
            ImGui::TextDisabled( " " );
        }
        auto row_min = ImGui::GetItemRectMin();
        auto row_max = ImGui::GetItemRectMax();
        const auto extend_row_rect = [&]() {
            const auto item_min = ImGui::GetItemRectMin();
            const auto item_max = ImGui::GetItemRectMax();
            row_min.x = std::min( row_min.x, item_min.x );
            row_min.y = std::min( row_min.y, item_min.y );
            row_max.x = std::max( row_max.x, item_max.x );
            row_max.y = std::max( row_max.y, item_max.y );
        };
        auto row_right_clicked = ImGui::IsItemClicked( ImGuiMouseButton_Right );

        ImGui::SameLine();
        if( ImGui::Checkbox( "##sel", &checked ) && !context_menu_active() ) {
            g_selected_row = static_cast<int>( pos );
            if( toggle_item != nullptr && toggle_item->enabled ) {
                ui2::trade::activate_row_action( action_query, toggle_item->id );
            }
        }
        const auto checkbox_rect = rect_from_imvec( ImGui::GetItemRectMin(), ImGui::GetItemRectMax() );
        extend_row_rect();
        row_right_clicked = row_right_clicked || ImGui::IsItemClicked( ImGuiMouseButton_Right );

        auto minus_rect = ui2::trade::context_menu_rect{};
        auto plus_rect = ui2::trade::context_menu_rect{};
        if( max_qty > 1 ) {
            ImGui::SameLine();
            ImGui::BeginDisabled( minus_item == nullptr || !minus_item->enabled );
            if( ImGui::SmallButton( minus_item != nullptr ? minus_item->label.c_str() : "" ) &&
                !context_menu_active() ) {
                g_selected_row = static_cast<int>( pos );
                if( minus_item != nullptr && minus_item->enabled ) {
                    ui2::trade::activate_row_action( action_query, minus_item->id );
                }
            }
            if( minus_item != nullptr && !minus_item->enabled && !minus_item->reason.empty() &&
                ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) ) {
                ImGui::SetTooltip( "%s", minus_item->reason.c_str() );
            }
            ImGui::EndDisabled();
            minus_rect = rect_from_imvec( ImGui::GetItemRectMin(), ImGui::GetItemRectMax() );
            extend_row_rect();
            row_right_clicked = row_right_clicked || ImGui::IsItemClicked( ImGuiMouseButton_Right );

            ImGui::SameLine();
            ImGui::Text( "%d/%d", cur_qty, max_qty );
            extend_row_rect();
            row_right_clicked = row_right_clicked || ImGui::IsItemClicked( ImGuiMouseButton_Right );

            ImGui::SameLine();
            ImGui::BeginDisabled( plus_item == nullptr || !plus_item->enabled );
            if( ImGui::SmallButton( plus_item != nullptr ? plus_item->label.c_str() : "" ) &&
                !context_menu_active() ) {
                g_selected_row = static_cast<int>( pos );
                if( plus_item != nullptr && plus_item->enabled ) {
                    ui2::trade::activate_row_action( action_query, plus_item->id );
                }
            }
            if( plus_item != nullptr && !plus_item->enabled && !plus_item->reason.empty() &&
                ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) ) {
                ImGui::SetTooltip( "%s", plus_item->reason.c_str() );
            }
            ImGui::EndDisabled();
            plus_rect = rect_from_imvec( ImGui::GetItemRectMin(), ImGui::GetItemRectMax() );
            extend_row_rect();
            row_right_clicked = row_right_clicked || ImGui::IsItemClicked( ImGuiMouseButton_Right );
        }
        ImGui::SameLine();
        const double unit_val = static_cast<double>( ip.price ) / 100.0;
        const double total_val = unit_val * max_qty;
        const int weight_g = units::to_gram( ip.weight );
        const int vol_ml = units::to_milliliter( ip.vol );
        char row_text[512];
        std::snprintf( row_text, sizeof( row_text ),
                       "%s x%d  │  单价 $%.2f / 小计 $%.2f  │  %dg / %dml##trade_row",
                       name.c_str(), max_qty, unit_val, total_val,
                       weight_g, vol_ml );
        const auto row_clicked = ImGui::Selectable( row_text, row_focused );
        const auto text_rect = rect_from_imvec( ImGui::GetItemRectMin(), ImGui::GetItemRectMax() );
        extend_row_rect();
        row_right_clicked = row_right_clicked || ImGui::IsItemClicked( ImGuiMouseButton_Right );

        const auto clip_min = ImGui::GetWindowDrawList()->GetClipRectMin();
        const auto clip_max = ImGui::GetWindowDrawList()->GetClipRectMax();
        const auto clipped = ui2::trade::trade_row_rect{
            .visible_row = static_cast<int>( pos ),
            .item_index = i,
            .is_theirs = is_theirs,
            .rect = clip_rect_to( rect_from_imvec( row_min, row_max ), clip_min, clip_max ),
            .checkbox_rect = clip_rect_to( checkbox_rect, clip_min, clip_max ),
            .minus_rect = clip_rect_to( minus_rect, clip_min, clip_max ),
            .plus_rect = clip_rect_to( plus_rect, clip_min, clip_max ),
            .text_rect = clip_rect_to( text_rect, clip_min, clip_max ),
        };
        const auto rect_visible = clipped.rect.x1 > clipped.rect.x0 &&
                                  clipped.rect.y1 > clipped.rect.y0;
        if( rect_visible ) {
            g_row_rects.push_back( clipped );
        }
        if( !row_right_clicked && rect_visible &&
            ImGui::IsWindowHovered( ImGuiHoveredFlags_AllowWhenBlockedByActiveItem ) &&
            ImGui::IsMouseClicked( ImGuiMouseButton_Right ) ) {
            const auto mouse = ImGui::GetIO().MousePos;
            if( mouse.x >= clipped.rect.x0 && mouse.x <= clipped.rect.x1 &&
                mouse.y >= clipped.rect.y0 && mouse.y <= clipped.rect.y1 ) {
                row_right_clicked = true;
            }
        }
        // While the menu is up the list behind it stays frozen: a click outside
        // closes the menu without changing selection or running any action.
        if( !context_menu_active() ) {
            if( row_clicked ) {
                g_selected_row = static_cast<int>( pos );
            }
            if( row_right_clicked ) {
                // Right click selects the row without running a row action or
                // committing the trade, then opens the shared-catalog menu at
                // the pointer.
                g_selected_row = static_cast<int>( pos );
                g_inline_row_action_query = action_query;
                g_inline_row_actions = action_items;
                g_context_menu_pos = ImGui::GetIO().MousePos;
                g_context_menu_last_size = ImVec2( 0.0f, 0.0f );
                g_context_menu_requested = true;
                g_context_menu_close_requested = false;
                g_context_menu_cursor = -1;
            }
        }
        if( row_focused && g_scroll_to_row ) {
            // Only a navigation key asks for this; F1/Escape never do.
            ImGui::SetScrollHereY( 0.5f );
            g_scroll_to_row = false;
        }
        ImGui::PopID();
    }
    if( rows.empty() ) {
        ImGui::TextDisabled( "没有符合条件的可交易物品。" );
    }
}

void move_selected_row( int delta )
{
    const std::vector<size_t> rows = visible_rows_for( active_items() );
    if( rows.empty() ) {
        return;
    }
    const int last = static_cast<int>( rows.size() ) - 1;
    const int next = g_selected_row < 0 ? ( delta >= 0 ? 0 : last )
                      : std::clamp( g_selected_row + delta, 0, last );
    if( next != g_selected_row ) {
        g_selected_row = next;
        g_scroll_to_row = true;
    }
}

auto selected_pricing_row() -> item_pricing * // *NOPAD*
{
    if( !g_state_valid || g_cached_npc != g_selected || g_selected == nullptr ) {
        return nullptr;
    }
    const std::vector<size_t> rows = visible_rows_for( active_items() );
    if( g_selected_row < 0 || g_selected_row >= static_cast<int>( rows.size() ) ) {
        return nullptr;
    }
    return &active_items()[rows[g_selected_row]];
}

/// The query the active tab's selected pricing row offers. Both inline row
/// controls and the right-click menu read this single source.
auto row_action_query_now() -> ui2::trade::row_action_query
{
    if( !g_state_valid || g_cached_npc != g_selected || g_selected == nullptr ) {
        return {};
    }
    const auto is_theirs = g_tab == ui2::trade::list_tab::theirs;
    const auto rows = visible_rows_for( is_theirs ? g_state.theirs : g_state.yours );
    if( g_selected_row < 0 || g_selected_row >= static_cast<int>( rows.size() ) ) {
        return {};
    }
    return ui2::trade::make_row_action_query( {
        .state = &g_state,
        .target = g_selected,
        .is_theirs = is_theirs,
        .item_index = rows[static_cast<std::size_t>( g_selected_row )],
    } );
}

void toggle_selected_item()
{
    item_pricing *ip = selected_pricing_row();
    if( ip == nullptr ) {
        return;
    }
    const std::vector<size_t> rows = visible_rows_for( active_items() );
    const size_t index = rows[g_selected_row];
    const bool is_theirs = g_tab == ui2::trade::list_tab::theirs;
    const int cur = selected_qty_for( *ip, is_theirs );
    ui2::trade::set_item_selection( g_state, *g_selected, is_theirs, index,
                                    cur > 0 ? 0 : max_qty_for( *ip ) );
}

void adjust_selected_quantity( int delta )
{
    item_pricing *ip = selected_pricing_row();
    if( ip == nullptr ) {
        return;
    }
    const std::vector<size_t> rows = visible_rows_for( active_items() );
    const size_t index = rows[g_selected_row];
    const bool is_theirs = g_tab == ui2::trade::list_tab::theirs;
    const int cur = selected_qty_for( *ip, is_theirs );
    const int next = std::clamp( cur + delta, 0, max_qty_for( *ip ) );
    if( next != cur ) {
        ui2::trade::set_item_selection( g_state, *g_selected, is_theirs, index, next );
    }
}

} // namespace

namespace ui2
{
namespace trade
{

bool is_open()
{
    return g_open;
}

void toggle()
{
    g_open = !g_open;
}

void set_open( bool open )
{
    g_open = open;
    if( open ) {
        g_panel_layout_initialized = false;
    }
    if( !open ) {
        // The F1 table and the bar belong to the closed screen; no stale request
        // may raise the table on the next open.
        g_help_requested = false;
        g_help_close_requested = false;
        g_help_shown = false;
        g_keybar_shown.clear();
        g_scroll_to_row = false;
        g_tab_switch_requested = false;
        g_inline_row_actions.clear();
        g_inline_row_action_query = {};
        g_open_legacy_button_rect = {};
        clear_context_menu();
    }
}

void reset_session()
{
    g_open = false;
    g_selected = nullptr;
    g_cached_npc = nullptr;
    g_pending_legacy_trade = nullptr;
    g_state = npc_trading::trade_state{};
    g_state_valid = false;
    g_status_msg.clear();
    g_tab = list_tab::theirs;
    g_filter[0] = '\0';
    g_help_requested = false;
    g_help_close_requested = false;
    g_help_shown = false;
    g_keybar_shown.clear();
    g_selected_row = -1;
    g_scroll_to_row = false;
    g_tab_switch_requested = false;
    g_list_scroll_y = 0.0f;
    g_inline_row_actions.clear();
    g_inline_row_action_query = {};
    g_panel_layout_initialized = false;
    g_panel_layout_display_w = 0.0f;
    g_panel_layout_display_h = 0.0f;
    g_panel_layout_workspace_top = 0.0f;
    g_open_legacy_button_rect = {};
    g_legacy_trade_opener = nullptr;
    clear_context_menu();
}

void set_tab( list_tab tab )
{
    if( g_tab != tab ) {
        g_tab = tab;
        g_selected_row = 0;
        g_tab_switch_requested = true;
        clear_context_menu();
    }
}

list_tab current_tab()
{
    return g_tab;
}

auto collect_nearby_tradable_npcs( int max_range ) -> std::vector<npc *>
{
    std::vector<npc *> result;
    if( g == nullptr ) {
        return result;
    }
    const avatar &you = get_avatar();
    const tripoint_bub_ms you_pos = you.bub_pos();
    for( npc &guy : g->all_npcs() ) {
        if( guy.is_dead() || guy.is_hallucination() || guy.guaranteed_hostile() ) {
            continue;
        }
        if( rl_dist( you_pos, guy.bub_pos() ) <= max_range ) {
            result.push_back( &guy );
        }
    }
    std::sort( result.begin(), result.end(), [&]( const npc * a, const npc * b ) {
        return rl_dist( you_pos, a->bub_pos() ) < rl_dist( you_pos, b->bub_pos() );
    } );
    return result;
}

auto build_preview( npc &target, int cost ) -> npc_trading::trade_state
{
    npc_trading::trade_state state;
    if( g == nullptr ) {
        return state;
    }
    npc_trading::setup_trade_state( state, cost, target );
    state.volume_left = target.volume_capacity() - target.volume_carried();
    state.weight_left = target.weight_capacity() - target.weight_carried();
    return state;
}

void recalculate_balance_and_capacity( npc_trading::trade_state &state, const npc &target,
                                       int cost )
{
    state.your_balance = target.will_exchange_items_freely() ? 0 : ( target.op_of_u.owed - cost );
    state.volume_left = target.volume_capacity() - target.volume_carried();
    state.weight_left = target.weight_capacity() - target.weight_carried();

    const bool free_trade = target.will_exchange_items_freely();
    for( const item_pricing &ip : state.theirs ) {
        const int qty = selected_qty_for( ip, true );
        if( qty <= 0 ) {
            continue;
        }
        if( !free_trade ) {
            state.your_balance -= static_cast<int>( ip.price * qty );
        }
        state.volume_left += ip.vol * qty;
        state.weight_left += ip.weight * qty;
    }
    for( const item_pricing &ip : state.yours ) {
        const int qty = selected_qty_for( ip, false );
        if( qty <= 0 ) {
            continue;
        }
        if( !free_trade ) {
            state.your_balance += static_cast<int>( ip.price * qty );
        }
        state.volume_left -= ip.vol * qty;
        state.weight_left -= ip.weight * qty;
    }
}

bool set_item_selection( npc_trading::trade_state &state, const npc &target, bool is_theirs,
                         size_t index, int qty )
{
    std::vector<item_pricing> &items = is_theirs ? state.theirs : state.yours;
    if( index >= items.size() ) {
        return false;
    }
    item_pricing &ip = items[index];
    const int max_qty = max_qty_for( ip );
    const int clamped = std::clamp( qty, 0, max_qty );
    if( ip.charges > 0 ) {
        if( is_theirs ) {
            ip.u_charges = clamped;
            ip.u_has = 0;
        } else {
            ip.npc_charges = clamped;
            ip.npc_has = 0;
        }
    } else {
        if( is_theirs ) {
            ip.u_has = clamped;
            ip.u_charges = 0;
        } else {
            ip.npc_has = clamped;
            ip.npc_charges = 0;
        }
    }
    ip.selected = clamped > 0;
    recalculate_balance_and_capacity( state, target );
    return true;
}

namespace
{

auto trade_row_action_id_text( row_action_id id ) -> const char *
{
    switch( id ) {
        case row_action_id::item_toggle:
            return "item_toggle";
        case row_action_id::qty_minus:
            return "qty_minus";
        case row_action_id::qty_plus:
            return "qty_plus";
    }
    return "item_toggle";
}

auto trade_row_action_label( row_action_id id ) -> const char *
{
    switch( id ) {
        case row_action_id::item_toggle:
            return _( "勾选 / 取消选中行" );
        case row_action_id::qty_minus:
            return "-";
        case row_action_id::qty_plus:
            return "+";
    }
    return "";
}

auto trade_row_action_availability( const row_action_states &states, row_action_id id ) ->
const row_action_availability & // *NOPAD*
{
    switch( id ) {
        case row_action_id::item_toggle:
            return states.item_toggle;
        case row_action_id::qty_minus:
            return states.qty_minus;
        case row_action_id::qty_plus:
            return states.qty_plus;
    }
    return states.item_toggle;
}

} // namespace

auto make_row_action_query( const row_action_query_options &options ) -> row_action_query
{
    row_action_query query;
    if( options.state == nullptr || options.target == nullptr ) {
        return query;
    }
    const std::vector<item_pricing> &items =
        options.is_theirs ? options.state->theirs : options.state->yours;
    if( options.item_index >= items.size() ) {
        return query;
    }
    const item_pricing &ip = items[options.item_index];
    query.has_row = !ip.locs.empty() && ip.locs.front() != nullptr;
    if( !query.has_row ) {
        return query;
    }
    query.quantity = selected_qty_for( ip, options.is_theirs );
    query.max_quantity = max_qty_for( ip );
    query.state = options.state;
    query.target = options.target;
    query.is_theirs = options.is_theirs;
    query.item_index = options.item_index;
    return query;
}

auto row_action_offers( const row_action_query &query ) -> row_action_states
{
    row_action_states states;
    if( !query.has_row ) {
        states.item_toggle.reason = "未选中可交易物品";
        states.qty_minus.reason = "未选中可交易物品";
        states.qty_plus.reason = "未选中可交易物品";
        return states;
    }
    states.item_toggle = { .enabled = true };
    const bool splittable = query.max_quantity > 1;
    states.qty_minus = {
        .enabled = splittable && query.quantity > 0,
        .reason = !splittable ? "该物品不可拆分数量" :
        ( query.quantity <= 0 ? "数量已是 0" : "" ),
    };
    states.qty_plus = {
        .enabled = splittable && query.quantity < query.max_quantity,
        .reason = !splittable ? "该物品不可拆分数量" :
        ( query.quantity >= query.max_quantity ? "已达最大数量" : "" ),
    };
    return states;
}

auto row_action_items( const row_action_states &states ) -> std::vector<row_action_item>
{
    const row_action_id order[] = {
        row_action_id::item_toggle,
        row_action_id::qty_minus,
        row_action_id::qty_plus,
    };
    std::vector<row_action_item> items;
    items.reserve( std::size( order ) );
    for( const row_action_id id : order ) {
        const row_action_availability &availability =
            trade_row_action_availability( states, id );
        items.push_back( {
            .id = id,
            .action_id = trade_row_action_id_text( id ),
            .label = trade_row_action_label( id ),
            .enabled = availability.enabled,
            .reason = availability.reason,
        } );
    }
    return items;
}

auto context_menu_row_actions( const row_action_query &query ) ->
std::vector<row_action_item>
{
    return row_action_items( row_action_offers( query ) );
}

auto activate_row_action( const row_action_query &query, row_action_id id ) -> bool
{
    if( query.state == nullptr || query.target == nullptr || !query.has_row ) {
        return false;
    }
    const row_action_states states = row_action_offers( query );
    if( !trade_row_action_availability( states, id ).enabled ) {
        return false;
    }
    int next = query.quantity;
    switch( id ) {
        case row_action_id::item_toggle:
            next = query.quantity > 0 ? 0 : query.max_quantity;
            break;
        case row_action_id::qty_minus:
            next = std::max( 0, query.quantity - 1 );
            break;
        case row_action_id::qty_plus:
            next = query.quantity + 1;
            break;
    }
    return set_item_selection( *query.state, *query.target, query.is_theirs,
                               query.item_index, next );
}

auto inline_row_actions_for_test() -> std::vector<row_action_item>
{
    return g_inline_row_actions;
}

auto inline_row_action_query_for_test() -> row_action_query
{
    return g_inline_row_action_query;
}

auto row_rects_for_test() -> const std::vector<trade_row_rect>& // *NOPAD*
{
    return g_row_rects;
}

auto context_menu_state_for_test() -> const trade_context_menu_state& // *NOPAD*
{
    return g_context_menu_state;
}

auto context_menu_open() -> bool
{
    return context_menu_active();
}

auto open_legacy_button_rect_for_test() -> context_menu_rect
{
    return g_open_legacy_button_rect;
}

void set_legacy_trade_opener_for_test( legacy_trade_opener opener )
{
    g_legacy_trade_opener = opener;
}

namespace
{

auto context_menu_entry_enabled( const std::vector<row_action_item> &items, int index ) -> bool
{
    if( index < 0 || index > static_cast<int>( items.size() ) ) {
        return false;
    }
    // The final entry is the always-available cancel item.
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
    // Row context menu actions only edit row selection/quantity and never
    // commit the trade.
    activate_row_action( query, items[static_cast<std::size_t>( cursor )].id );
    g_context_menu_close_requested = true;
}

} // namespace

bool has_selected_items( const npc_trading::trade_state &state )
{
    const auto any_sel = []( const std::vector<item_pricing> &list ) {
        return std::any_of( list.begin(), list.end(), []( const item_pricing & ip ) {
            return ip.selected && ( ip.u_has + ip.npc_has + ip.u_charges + ip.npc_charges ) > 0;
        } );
    };
    return any_sel( state.theirs ) || any_sel( state.yours );
}

bool can_commit( const npc_trading::trade_state &state, const npc &target )
{
    if( !has_selected_items( state ) ) {
        return false;
    }
    if( !npc_trading::npc_will_accept_trade( state, target ) ) {
        return false;
    }
    if( !target.will_exchange_items_freely() &&
        ( state.volume_left < 0_ml || state.weight_left < 0_gram ) ) {
        return false;
    }
    return true;
}

bool commit_trade( npc_trading::trade_state &state, npc &target )
{
    if( g == nullptr || !can_commit( state, target ) ) {
        return false;
    }
    avatar &you = get_avatar();
    npc_trading::transfer_items( state.yours, you, target, false );
    npc_trading::transfer_items( state.theirs, target, you, true );
    if( !target.will_exchange_items_freely() ) {
        npc_trading::update_npc_owed( state, target );
    }
    return true;
}

bool has_deferred_action()
{
    return ui2::all_bindings::is_pending() || g_pending_legacy_trade != nullptr;
}

bool take_deferred_action()
{
    if( ui2::all_bindings::is_pending() ) {
        // The shared F1-table footer row: the same legacy screen whichever panel
        // queued it, and the requesting table is marked for reopening.
        ui2::all_bindings::take();
        return true;
    }
    if( g == nullptr || g_pending_legacy_trade == nullptr ) {
        return false;
    }
    npc *target = g_pending_legacy_trade;
    g_pending_legacy_trade = nullptr;
    // Same yield/restore contract as every other legacy handoff: the native
    // trade screen owns input while it runs, and the panel is restored under
    // one guard frame when it returns. npc_trading::trade() also enters its own
    // scope, so this nests cleanly and keeps the handoff explicit here.
    cata_imgui::legacy_popup_scope imgui_gate;
    if( g_legacy_trade_opener != nullptr ) {
        g_legacy_trade_opener();
    } else {
        npc_trading::trade( *target, 0, "" );
    }
    g_state_valid = false;
    return true;
}

auto key_catalog() -> std::vector<key_entry>
{
    std::vector<key_entry> keys;
    keys.reserve( 14 );

    keys.push_back( { .id = key_id::nav_up, .group = key_group::nav,
                      .label = "↑", .action = _( "上一行" ), .bar_action = _( "上移" ),
                      .sdl_key = SDLK_UP } );
    keys.push_back( { .id = key_id::nav_down, .group = key_group::nav,
                      .label = "↓", .action = _( "下一行" ), .bar_action = _( "下移" ),
                      .sdl_key = SDLK_DOWN } );

    keys.push_back( { .id = key_id::item_toggle, .group = key_group::row_action,
                      .label = "Space", .action = _( "勾选 / 取消选中行" ),
                      .bar_action = _( "勾选" ), .sdl_key = SDLK_SPACE } );
    keys.push_back( { .id = key_id::qty_minus, .group = key_group::row_action,
                      .label = "-", .action = _( "选中行数量减 1" ),
                      .bar_action = _( "减量" ), .sdl_key = SDLK_MINUS } );
    keys.push_back( { .id = key_id::qty_plus, .group = key_group::row_action,
                      .label = "+", .action = _( "选中行数量加 1" ),
                      .bar_action = _( "加量" ), .sdl_key = SDLK_EQUALS } );

    keys.push_back( { .id = key_id::tab_prev, .group = key_group::page,
                      .label = "[", .action = _( "切换到上一个清单" ),
                      .bar_action = _( "上清单" ), .sdl_key = SDLK_LEFTBRACKET } );
    keys.push_back( { .id = key_id::tab_next, .group = key_group::page,
                      .label = "]", .action = _( "切换到下一个清单" ),
                      .bar_action = _( "下清单" ), .sdl_key = SDLK_RIGHTBRACKET } );
    keys.push_back( { .id = key_id::confirm_trade, .group = key_group::page,
                      .label = "Enter", .action = _( "确认交易" ),
                      .bar_action = _( "确认" ), .sdl_key = SDLK_RETURN } );
    keys.push_back( { .id = key_id::reset_selection, .group = key_group::page,
                      .label = "R", .action = _( "重置选择" ),
                      .bar_action = _( "重置" ), .sdl_key = SDLK_R } );
    keys.push_back( { .id = key_id::open_legacy, .group = key_group::page,
                      .label = "L", .action = _( "打开完整交易界面…" ),
                      .bar_action = _( "完整交易" ), .sdl_key = SDLK_L } );

    // F1 is panel-local, like the item and gear tables: it is not the
    // HELP_KEYBINDINGS binding, so the event layer maps SDLK_F1 here.
    keys.push_back( { .id = key_id::help_keys, .group = key_group::panel,
                      .label = "F1", .action = _( "打开 / 关闭键位表" ),
                      .bar_action = _( "键位表" ), .sdl_key = SDLK_F1 } );
    keys.push_back( { .id = key_id::dismiss, .group = key_group::panel,
                      .label = "Esc", .action = _( "关闭键位表（留在面板）" ),
                      .bar_action = _( "关闭键位表" ), .sdl_key = SDLK_ESCAPE } );
    // F10 is consumed by the overlay layer (cata_imgui.cpp) before the panel
    // sees a key, so it is listed here to document the screen the player sees.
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

auto key_handles( key_id id, const keybar_context &context ) -> bool
{
    switch( id ) {
        case key_id::all_bindings:
            // Table-only row: no key dispatches it, so it never reaches the bar.
            return false;
        case key_id::hide_overlay:
            // F10 belongs to the overlay layer, never to this dispatch.
            return true;
        case key_id::help_keys:
            // F1 opens the table or closes it while the modal is up.
            return true;
        case key_id::dismiss:
            // Escape closes only an open table; otherwise it belongs to the
            // shell, which closes the panel.
            return context.help_open;
        default:
            break;
    }
    if( context.help_open || context.text_input_focused ) {
        return false;
    }
    switch( id ) {
        case key_id::nav_up:
        case key_id::nav_down:
            return context.has_rows;
        case key_id::tab_prev:
        case key_id::tab_next:
        case key_id::open_legacy:
            return context.has_target;
        case key_id::confirm_trade:
            return context.has_target && context.can_commit && !context.any_item_focused;
        case key_id::reset_selection:
            return context.has_target && context.has_selection;
        default:
            break;
    }
    // Row actions need a selected pricing row and a keyboard the table does
    // not own.
    if( !context.has_rows || !context.has_selected_row ) {
        return false;
    }
    switch( id ) {
        case key_id::item_toggle:
            // A focused checkbox/button activates with Space itself.
            return !context.any_item_focused;
        case key_id::qty_minus:
            return context.can_decrease;
        case key_id::qty_plus:
            return context.can_increase;
        default:
            return false;
    }
}

auto key_dispatch_effect( key_id id, const keybar_context &context ) -> key_effect
{
    // The one gate: the bar, this function and handle_key() all start here, so
    // a key the bar hides is never dispatched.
    if( !key_handles( id, context ) ) {
        return key_effect::none;
    }
    switch( id ) {
        case key_id::nav_up:
        case key_id::nav_down:
        case key_id::item_toggle:
        case key_id::qty_minus:
        case key_id::qty_plus:
        case key_id::tab_prev:
        case key_id::tab_next:
        case key_id::confirm_trade:
        case key_id::reset_selection:
            return key_effect::changed;
        case key_id::open_legacy:
            return key_effect::deferred;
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
    // Group order is fixed (navigation, row actions, trade/page, panel). A
    // context change only adds or removes entries inside a group.
    std::vector<key_entry> shown;
    const key_group order[] = { key_group::nav, key_group::row_action,
                                key_group::page, key_group::panel };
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
    for( const key_entry &entry : keybar_entries( context ) ) {
        if( !text.empty() ) {
            text += " · ";
        }
        text += entry.label + " " + entry.bar_action;
    }
    return text;
}

auto keybar_context_now() -> keybar_context
{
    keybar_context context;
    context.has_target = g_selected != nullptr;
    context.help_open = g_help_shown;
    context.text_input_focused = ImGui::GetCurrentContext() != nullptr &&
                                 ImGui::GetIO().WantTextInput;
    context.any_item_focused = ImGui::GetCurrentContext() != nullptr &&
                               ImGui::IsAnyItemFocused();
    if( !context.has_target || !g_state_valid || g_cached_npc != g_selected ) {
        return context;
    }
    normalize_selected_row();
    const std::vector<size_t> rows = visible_rows_for( active_items() );
    context.has_rows = !rows.empty();
    if( g_selected_row >= 0 && g_selected_row < static_cast<int>( rows.size() ) ) {
        context.has_selected_row = true;
        const item_pricing &ip = active_items()[rows[g_selected_row]];
        const bool is_theirs = g_tab == list_tab::theirs;
        const int qty = selected_qty_for( ip, is_theirs );
        context.row_selected = qty > 0;
        context.can_decrease = qty > 0;
        context.can_increase = qty < max_qty_for( ip );
    }
    context.has_selection = has_selected_items( g_state );
    context.can_commit = can_commit( g_state, *g_selected );
    return context;
}

auto keybar_shown_text() -> std::string
{
    return g_keybar_shown;
}

auto keys_help_open() -> bool
{
    return g_help_shown;
}

auto key_table_all_bindings() -> key_entry
{
    const std::vector<key_entry> catalog = key_catalog();
    const auto found = std::ranges::find( catalog, key_id::all_bindings, &key_entry::id );
    return found == catalog.end() ? key_entry{} : *found;
}

auto activate_key_table_all_bindings() -> void
{
    // Close only the table now; the shared request runs the legacy screen
    // outside the frame and marks this table for reopening when it returns.
    ui2::all_bindings::request_open();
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
    g_help_requested = true;
}

auto handle_key( int sdl_key, bool /*shift*/, bool /*num_lock*/ ) -> bool
{
    if( !g_open ) {
        return false;
    }
    if( context_menu_active() ) {
        // The row menu owns the keyboard while it is up: letters, panel action
        // keys and trade confirmation never reach the panel behind it. Only
        // menu navigation, menu confirm and a layered Escape are dispatched.
        g_context_menu_sdl_key_seen = true;
        const auto query = row_action_query_now();
        const auto menu_items = context_menu_row_actions( query );
        switch( sdl_key ) {
            case SDLK_ESCAPE:
                g_context_menu_close_requested = true;
                break;
            case SDLK_UP:
                context_menu_move_cursor( menu_items, -1 );
                break;
            case SDLK_DOWN:
                context_menu_move_cursor( menu_items, 1 );
                break;
            case SDLK_RETURN:
            case SDLK_RETURN2:
            case SDLK_KP_ENTER:
                g_swallow_enter_text = true;
                context_menu_activate_cursor( query, menu_items );
                break;
            default:
                break;
        }
        return true;
    }
    // The catalog is also the one key map: the bar's label and this lookup are
    // the same entry, so a displayed key cannot be unmapped or vice versa.
    std::optional<key_id> id;
    for( const key_entry &entry : key_catalog() ) {
        if( entry.sdl_key != 0 && entry.sdl_key == sdl_key ) {
            id = entry.id;
            break;
        }
    }
    if( !id.has_value() && sdl_key == SDLK_KP_ENTER ) {
        // Keypad Enter is the same "confirm" key as Return, without a second
        // bar row.
        id = key_id::confirm_trade;
    }
    if( !id.has_value() && sdl_key == SDLK_KP_MINUS ) {
        // Keypad minus is the same "decrease quantity" key as the catalog's
        // "-" entry, without a second bar row.
        id = key_id::qty_minus;
    }
    if( !id.has_value() && ( sdl_key == SDLK_KP_PLUS || sdl_key == SDLK_PLUS ) ) {
        // The shifted/plus keypad alias is the same "increase quantity" key as
        // the catalog's "=" entry, without a second bar row.
        id = key_id::qty_plus;
    }
    if( !id.has_value() ) {
        return false;
    }
    const keybar_context context = keybar_context_now();
    const key_effect effect = key_dispatch_effect( *id, context );
    switch( effect ) {
        case key_effect::none:
            // A focused text field owns every key this panel does not handle:
            // let typed characters, arrows and closed-table Esc pass to it.
            if( context.text_input_focused ) {
                return false;
            }
            // Esc belongs to the shell while the table is closed, and
            // Enter/Space belong to a focused ImGui widget. Let those keys
            // through; any other recognized panel key stays with the panel
            // (the bar hides it, so nothing runs).
            return *id != key_id::dismiss && *id != key_id::confirm_trade &&
                   *id != key_id::item_toggle;
        case key_effect::changed:
            switch( *id ) {
                case key_id::nav_up:
                    move_selected_row( -1 );
                    break;
                case key_id::nav_down:
                    move_selected_row( 1 );
                    break;
                case key_id::item_toggle:
                    toggle_selected_item();
                    break;
                case key_id::qty_minus:
                    adjust_selected_quantity( -1 );
                    break;
                case key_id::qty_plus:
                    adjust_selected_quantity( 1 );
                    break;
                case key_id::tab_prev:
                case key_id::tab_next:
                    set_tab( g_tab == list_tab::theirs ? list_tab::yours :
                             list_tab::theirs );
                    break;
                case key_id::confirm_trade:
                    if( g_selected != nullptr ) {
                        if( commit_trade( g_state, *g_selected ) ) {
                            refresh_cached_state( *g_selected );
                            g_status_msg = status_trade_committed();
                        } else {
                            g_status_msg = status_trade_refused();
                        }
                    }
                    break;
                case key_id::reset_selection:
                    if( g_selected != nullptr ) {
                        refresh_cached_state( *g_selected );
                        g_status_msg = status_selection_reset();
                    }
                    break;
                default:
                    break;
            }
            return true;
        case key_effect::deferred:
            if( *id == key_id::open_legacy && g_selected != nullptr ) {
                g_pending_legacy_trade = g_selected;
            }
            return true;
        case key_effect::help:
            if( context.help_open ) {
                g_help_close_requested = true;
            } else {
                g_help_requested = true;
            }
            return true;
        case key_effect::dismiss:
            g_help_close_requested = true;
            return true;
        case key_effect::overlay:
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

auto selected_row() -> int
{
    return g_selected_row;
}

auto selected_quantity() -> int
{
    item_pricing *ip = selected_pricing_row();
    if( ip == nullptr ) {
        return 0;
    }
    return selected_qty_for( *ip, g_tab == list_tab::theirs );
}

auto list_scroll_y() -> float
{
    return g_list_scroll_y;
}

void draw()
{
    if( !g_open ) {
        return;
    }
    // The legacy global keybindings screen returned: one layer back is this
    // table, so raise it again instead of dropping the player on the panel.
    if( ui2::all_bindings::take_reopen_request() ) {
        g_help_requested = true;
    }
    g_row_rects.clear();
    g_open_legacy_button_rect = {};
    const auto sdl_menu_key_this_frame = g_context_menu_sdl_key_seen;
    g_context_menu_sdl_key_seen = false;

    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const float workspace_top = ui2::shell::workspace_top();
    const ui2::layout::panel_placement placement = ui2::layout::place_panel( {
        .display = display,
        .preferred_pos = ImVec2( 12.0f, 132.0f ),
        .preferred_size = ImVec2( 940.0f, 560.0f ),
        .top = workspace_top,
    } );
    const bool layout_changed = !g_panel_layout_initialized ||
                                g_panel_layout_display_w != display.x ||
                                g_panel_layout_display_h != display.y ||
                                g_panel_layout_workspace_top != workspace_top;
    const ImGuiCond position_cond = layout_changed ? ImGuiCond_Always : ImGuiCond_FirstUseEver;
    ImGui::SetNextWindowPos( placement.pos, position_cond );
    ImGui::SetNextWindowSize( placement.size, position_cond );
    if( layout_changed ) {
        g_panel_layout_initialized = true;
        g_panel_layout_display_w = display.x;
        g_panel_layout_display_h = display.y;
        g_panel_layout_workspace_top = workspace_top;
    }
    if( !ImGui::Begin( "交易 (实时交互)###ui2_trade_window", &g_open ) ) {
        // A collapsed or title-bar-closed window never draws the table or the
        // bar; drop this frame's state so a later open starts clean.
        g_help_requested = false;
        g_help_shown = false;
        g_keybar_shown.clear();
        clear_context_menu();
        ImGui::End();
        return;
    }

    if( g == nullptr ) {
        clear_context_menu();
        ImGui::TextDisabled( "世界尚未载入。" );
        ImGui::End();
        return;
    }

    const std::vector<npc *> nearby = collect_nearby_tradable_npcs();
    if( std::find( nearby.begin(), nearby.end(), g_selected ) == nearby.end() ) {
        g_selected = nearby.empty() ? nullptr : nearby.front();
        g_state_valid = false;
        g_selected_row = -1;
        clear_context_menu();
    }

    ImGui::SetNextItemWidth( 240.0f );
    ImGui::InputTextWithHint( "##trade_item_filter", "过滤物品名称…",
                              g_filter, IM_ARRAYSIZE( g_filter ) );
    if( g_filter[0] != '\0' ) {
        ImGui::SameLine();
        if( ImGui::Button( "清空" ) && !context_menu_active() ) {
            g_filter[0] = '\0';
        }
    }
    ImGui::SameLine();
    ImGui::TextDisabled( "│ 周边可交易 NPC：%d 人（10 格内）", static_cast<int>( nearby.size() ) );

    ImGui::Separator();

    const avatar &you = get_avatar();
    const tripoint_bub_ms you_pos = you.bub_pos();

    // Reserve the key bar before sizing the two children: they otherwise take
    // the whole content region and the bar is clipped below the window.
    const bool keybar_visible = get_option<bool>( "UI2_KEYBAR" );
    const float keybar_height = keybar_visible ?
                                ImGui::GetTextLineHeightWithSpacing() * 2.0f +
                                ImGui::GetStyle().ItemSpacing.y * 4.0f : 0.0f;
    const float inner_height = std::max( 1.0f,
                                         ImGui::GetContentRegionAvail().y - keybar_height );

    const auto child_flags = context_menu_active() ? ImGuiWindowFlags_NoScrollWithMouse : 0;
    ImGui::BeginChild( "##trade_npc_list", ImVec2( 240.0f, inner_height ), true, child_flags );
    if( nearby.empty() ) {
        // Long CJK prompts exceed the 240 px column on one line: wrap at the
        // child's right edge instead of letting the text clip.
        ImGui::PushTextWrapPos( 0.0f );
        ImGui::TextDisabled( "附近 10 格内没有可交易的 NPC。" );
        ImGui::PopTextWrapPos();
    } else {
        for( size_t i = 0; i < nearby.size(); ++i ) {
            npc *guy = nearby[i];
            const int dist = rl_dist( you_pos, guy->bub_pos() );
            const char *tag = guy->will_exchange_items_freely() ? "自由" :
                              ( guy->is_shopkeeper() ? "店主" : "普通" );
            char label[256];
            std::snprintf( label, sizeof( label ), "%s [%s · %d格]##npc_%zu",
                           guy->get_name().c_str(), tag, dist, i );
            if( ImGui::Selectable( label, g_selected == guy ) && !context_menu_active() ) {
                g_selected = guy;
                g_state_valid = false;
                g_status_msg.clear();
                g_selected_row = 0;
            }
        }
    }
    ImGui::EndChild();

    ImGui::SameLine();
    ImGui::BeginChild( "##trade_detail", ImVec2( 0.0f, inner_height ), true, child_flags );
    if( g_selected == nullptr ) {
        clear_context_menu();
        ImGui::TextDisabled( "选择左侧 NPC 进行实时交易。" );
    } else {
        npc &target = *g_selected;
        if( !g_state_valid || g_cached_npc != &target ) {
            refresh_cached_state( target );
        }

        const double adj = npc_trading::net_price_adjustment( you, target );
        const double balance = static_cast<double>( g_state.your_balance ) / 100.0;
        const double max_credit = static_cast<double>( target.max_credit_extended() ) / 100.0;
        const bool acceptable = can_commit( g_state, target );

        ImGui::TextColored( ImVec4( 0.65f, 0.88f, 1.0f, 1.0f ), "%s",
                            target.get_name().c_str() );
        ImGui::SameLine();
        ImGui::BeginDisabled( !acceptable );
        if( ImGui::Button( "确认交易" ) && !context_menu_active() ) {
            if( commit_trade( g_state, target ) ) {
                refresh_cached_state( target );
                g_status_msg = status_trade_committed();
            } else {
                g_status_msg = status_trade_refused();
            }
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if( ImGui::Button( "重置选择" ) && !context_menu_active() ) {
            refresh_cached_state( target );
            g_status_msg = status_selection_reset();
        }
        ImGui::SameLine();
        const bool open_legacy_clicked = ImGui::Button( "打开完整交易界面…" );
        g_open_legacy_button_rect = rect_from_imvec(
                                        ImGui::GetItemRectMin(), ImGui::GetItemRectMax() );
        if( open_legacy_clicked && !context_menu_active() ) {
            g_pending_legacy_trade = &target;
        }

        ImGui::Text( "议价倍率：%.2fx  │  结算差额：$%.2f  │  可赊账上限：$%.2f  │  %s",
                     adj, balance, max_credit,
                     target.will_exchange_items_freely() ? "友方自由交换" :
                     ( npc_trading::npc_will_accept_trade( g_state, target ) ? "NPC 可接受" : "差额不足" ) );
        if( !g_status_msg.empty() ) {
            ImGui::TextColored( ImVec4( 0.45f, 0.92f, 0.55f, 1.0f ), "%s",
                                g_status_msg.c_str() );
        }

        ImGui::Separator();

        if( ImGui::BeginTabBar( "##trade_preview_tabs" ) ) {
            char theirs_title[64];
            std::snprintf( theirs_title, sizeof( theirs_title ),
                           "对方可售 (%zu)###tab_theirs", g_state.theirs.size() );
            const ImGuiTabItemFlags theirs_flags =
                g_tab == list_tab::theirs && g_tab_switch_requested ?
                ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
            if( ImGui::BeginTabItem( theirs_title, nullptr, theirs_flags ) ) {
                g_tab = list_tab::theirs;
                draw_pricing_list( g_state, target, true );
                ImGui::EndTabItem();
            }

            char yours_title[64];
            std::snprintf( yours_title, sizeof( yours_title ),
                           "我方可售 (%zu)###tab_yours", g_state.yours.size() );
            const ImGuiTabItemFlags yours_flags =
                g_tab == list_tab::yours && g_tab_switch_requested ?
                ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
            if( ImGui::BeginTabItem( yours_title, nullptr, yours_flags ) ) {
                g_tab = list_tab::yours;
                draw_pricing_list( g_state, target, false );
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
            g_tab_switch_requested = false;
        }
    }
    g_list_scroll_y = ImGui::GetScrollY();
    ImGui::EndChild();

    // Row right-click menu. One popup id serves every row: a right click
    // selects the row and opens the menu here, after the detail child, so its
    // geometry is not clipped. Every action entry comes from the same shared
    // row-action list the inline row controls read; "取消" is the trailing
    // entry. Interacting with the menu never commits the trade.
    {
        g_context_menu_state = {};
        g_context_menu_state.pointer = {
            .x0 = g_context_menu_pos.x, .y0 = g_context_menu_pos.y,
            .x1 = g_context_menu_pos.x, .y1 = g_context_menu_pos.y,
        };
        const auto *row_menu_id = "##trade_row_context";
        const auto opened_now = g_context_menu_requested;
        if( opened_now ) {
            g_context_menu_requested = false;
            ImGui::OpenPopup( row_menu_id );
        }
        if( opened_now || g_context_menu_open || g_context_menu_close_requested ) {
            const auto menu_query = row_action_query_now();
            const auto menu_items = context_menu_row_actions( menu_query );
            if( opened_now ) {
                g_context_menu_cursor = context_menu_first_enabled( menu_items );
            }
            if( !sdl_menu_key_this_frame && g_context_menu_open ) {
                // Tests and platforms that deliver keys to ImGui directly still
                // navigate the menu. Real SDL input already ran handle_key()
                // this frame, so it is never applied twice.
                if( ImGui::IsKeyPressed( ImGuiKey_Escape, false ) ) {
                    g_context_menu_close_requested = true;
                } else if( ImGui::IsKeyPressed( ImGuiKey_UpArrow, false ) ) {
                    context_menu_move_cursor( menu_items, -1 );
                } else if( ImGui::IsKeyPressed( ImGuiKey_DownArrow, false ) ) {
                    context_menu_move_cursor( menu_items, 1 );
                } else if( ImGui::IsKeyPressed( ImGuiKey_Enter, false ) ||
                           ImGui::IsKeyPressed( ImGuiKey_KeypadEnter, false ) ) {
                    context_menu_activate_cursor( menu_query, menu_items );
                }
            }
            const auto *cancel_label = _( "取消" );
            const auto &menu_style = ImGui::GetStyle();
            auto text_width = ImGui::CalcTextSize( cancel_label ).x;
            for( const auto &item : menu_items ) {
                text_width = std::max( text_width,
                                       ImGui::CalcTextSize( item.label.c_str() ).x );
            }
            // Conservative estimate used only for clamping: the popup still
            // auto-sizes itself, and the extra padding keeps the whole window
            // inside the display on both bottom and right edges.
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
            menu_pos.x = std::clamp( menu_pos.x, 0.0f,
                                     std::max( 0.0f, menu_display.x - estimate.x ) );
            menu_pos.y = std::clamp( menu_pos.y, 0.0f,
                                     std::max( 0.0f, menu_display.y - estimate.y ) );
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
                        .rect = { .x0 = item_min.x, .y0 = item_min.y,
                                  .x1 = item_max.x, .y1 = item_max.y },
                    } );
                    if( g_context_menu_cursor == static_cast<int>( index ) ) {
                        ImGui::GetWindowDrawList()->AddRect(
                            item_min, item_max, ImGui::GetColorU32( style::accent ),
                            0.0f, 0, 1.5f );
                    }
                    if( chosen && !close_requested && item.enabled ) {
                        activate_row_action( menu_query, item.id );
                        g_context_menu_close_requested = true;
                        close_requested = true;
                    }
                }
                ImGui::Separator();
                const auto cancel_chosen = ImGui::MenuItem( cancel_label );
                const auto cancel_min = ImGui::GetItemRectMin();
                const auto cancel_max = ImGui::GetItemRectMax();
                g_context_menu_state.cancel_visible = true;
                g_context_menu_state.cancel_rect = {
                    .x0 = cancel_min.x, .y0 = cancel_min.y,
                    .x1 = cancel_max.x, .y1 = cancel_max.y,
                };
                if( g_context_menu_cursor == static_cast<int>( menu_items.size() ) ) {
                    ImGui::GetWindowDrawList()->AddRect(
                        cancel_min, cancel_max, ImGui::GetColorU32( style::accent ),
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

    // F1 key table. It renders the same catalog the dispatch gate reads, so a
    // listed key cannot be a key the panel stopped handling. Escape or F1
    // closes it and neither touches the selected row, the quantity input nor
    // the list scroll.
    const std::string help_title = std::string( _( "键位表" ) ) + "##trade";
    if( g_help_requested ) {
        ImGui::OpenPopup( help_title.c_str() );
        g_help_requested = false;
    }
    // Sized and centred from the live draw space every frame, like the gear and
    // pickup tables, so a resize cannot leave it pinned off-screen.
    const ImVec2 help_display = ImGui::GetIO().DisplaySize;
    const ui2::layout::panel_placement key_table_placement = ui2::layout::centered_panel_placement( {
        .display = help_display,
        .size = ui2::layout::key_table_size( help_display, ImGui::GetStyle().FontScaleMain ),
        .top = ui2::shell::workspace_top(),
    } );
    ImGui::SetNextWindowPos( key_table_placement.pos, ImGuiCond_Always );
    ImGui::SetNextWindowSize( key_table_placement.size, ImGuiCond_Always );
    if( ImGui::BeginPopupModal( help_title.c_str(), nullptr,
                                ImGuiWindowFlags_NoSavedSettings ) ) {
        ImGui::TextDisabled( "%s", _( "键位表 · Esc 关闭，不离开交易面板" ) );
        const std::pair<key_group, const char *> groups[] = {
            { key_group::nav, _( "导航" ) },
            { key_group::row_action, _( "行选择与数量" ) },
            { key_group::page, _( "交易与页面" ) },
            { key_group::panel, _( "面板" ) },
        };
        if( ImGui::BeginChild( "##trade_keytable",
                               ImVec2( 0.0f, -layout::key_table_footer_height( 1, 1 ) ),
                               false ) ) {
            for( const auto &[group, title] : groups ) {
                ImGui::Spacing();
                ImGui::SeparatorText( title );
                for( const key_entry &entry : key_catalog() ) {
                    if( entry.id != key_id::all_bindings && entry.group == group ) {
                        ImGui::Text( "%s —— %s", entry.label.c_str(), entry.action.c_str() );
                    }
                }
            }
        }
        ImGui::EndChild();
        ImGui::Separator();
        ImGui::TextDisabled( "%s", _( "关闭后选中行、数量输入与滚动位置保持不变。" ) );
        // The table's last row: not a key, a button that opens the legacy global
        // keybindings screen. Tab reaches it and Enter/Space or a click
        // activates it like any other ImGui button.
        const key_entry footer = key_table_all_bindings();
        const std::string footer_button =
            std::string( footer.action ) + "##trade_all_bindings";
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
    // Set every frame, open or closed: a quick F1 then Escape inside one frame
    // still lands in the closed state, and the bar sees the same flag.
    g_help_close_requested = false;
    g_help_shown = ImGui::IsPopupOpen( help_title.c_str() );

    // The persistent key bar: the keys this panel really dispatches in the
    // current context. It reads the same predicate as handle_key(), so the line
    // only advertises keys the same frame would handle.
    const keybar_context key_context = keybar_context_now();
    g_keybar_shown.clear();
    if( keybar_visible ) {
        g_keybar_shown = keybar_text( key_context );
        ImGui::Separator();
        ImGui::TextWrapped( "%s", g_keybar_shown.c_str() );
    }

    ImGui::End();
}

} // namespace trade
} // namespace ui2

#endif // TILES
