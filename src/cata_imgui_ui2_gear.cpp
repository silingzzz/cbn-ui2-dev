#if defined( TILES )
#include <SDL3/SDL.h>
#include <imgui.h>
#endif

#include "cata_imgui_ui2_gear.h"
#include "cata_imgui_ui2_shell.h"

#include <string>

#include "cata_imgui_ui2_text.h"
#include "item.h"
#include "item_contents.h"
#include "units.h"

namespace
{

bool can_store_items( const item &it )
{
    return it.is_container() || it.get_storage() > 0_ml;
}

bool can_accept( const item &dest, const item &child )
{
    if( dest.is_container() ) {
        return dest.can_contain( child );
    }
    // Wearable storage in this codebase is separate from type->container.
    // Keep liquids in proper liquid containers rather than clothing storage.
    return dest.get_storage() > 0_ml && !child.made_of( LIQUID );
}

auto plain_name( const item &it ) -> std::string
{
    return ui2::plain_text( it.tname() );
}

bool contains_item( const item &root, const item *needle )
{
    if( &root == needle ) {
        return true;
    }
    for( const item *kid : root.contents.all_items_top() ) {
        if( kid != nullptr && contains_item( *kid, needle ) ) {
            return true;
        }
    }
    return false;
}

} // namespace

namespace ui2
{
namespace gear
{

auto container_rejection( const item &dest, const item &child ) -> std::string
{
    if( !can_store_items( dest ) ) {
        return plain_name( dest ) + " 不是容器。";
    }
    if( child.parent_item() == &dest || contains_item( child, &dest ) ) {
        return "不能把物品移入自身或它自己的子容器。";
    }
    if( !can_accept( dest, child ) ) {
        return plain_name( dest ) + " 不能收纳 " + plain_name( child ) + "。";
    }
    if( dest.contents.item_size_modifier() + child.volume() > dest.get_total_capacity() ) {
        return plain_name( dest ) + " 装不下 " + plain_name( child ) + "。";
    }
    return {};
}

} // namespace gear
} // namespace ui2

#if defined( TILES )

#include <algorithm>
#include <cstdio>
#include <optional>
#include <ranges>
#include <vector>

#include "avatar.h"
#include "avatar_action.h"
#include "bodypart.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_layout.h"
#include "cata_imgui_ui2_style.h"
#include "character.h"
#include "inventory.h"
#include "options.h"
#include "string_formatter.h"
#include "translations.h"

namespace
{

using container_target = ui2::gear::container_target;
using container_key = ui2::gear::container_key;

bool g_open = false;
item *g_selected = nullptr;
item *g_selected_parent = nullptr;

enum class pending_kind {
    none,
    wield,
    takeoff,
    unwield,
    wear,
    move_child,
    take_child,
    use,
    drop,
    change_side,
};

struct pending_action {
    pending_kind kind = pending_kind::none;
    item *subject = nullptr;
    item *from = nullptr;
    item *dest = nullptr;
};

pending_action g_pending;
std::string g_notice;
bool g_notice_error = false;
item *g_confirm_drop = nullptr;

// The F1 key table is an ImGui modal owned by this panel. The event layer only
// records the open/close request; draw() raises or dismisses the popup, and
// g_help_shown mirrors the popup so the dispatch gate sees the same state the
// player sees.
bool g_help_requested = false;
bool g_help_close_requested = false;
bool g_help_shown = false;
std::string g_keybar_shown;
// Set when a navigation key moves the selection: the list scrolls the new row
// into view on the next frame without scrolling on any other frame (so F1 and
// Escape leave the scroll exactly where the player left it).
bool g_scroll_to_selection = false;
// Recorded inside the gear list child for the F1 regression: opening and
// closing the table must not move it.
float g_list_scroll_y = 0.0f;
// The row-action list and query the inline detail buttons read in the last
// drawn frame. Kept for the same-source regression against the future
// right-click menu entry point.
std::vector<ui2::gear::row_action_item> g_inline_row_actions;
ui2::gear::row_action_query g_inline_row_action_query;
// Inline "换侧" button geometry and the disabled-reason tooltip drawn in the
// last frame, kept for the hover regression tests.
ui2::gear::context_menu_rect g_inline_change_side_button_rect;
std::string g_last_disabled_tooltip;
ui2::gear::detail_layout_metrics g_detail_layout_metrics;

// Row right-click context menu. One popup id serves every row: a right click
// selects the row, remembers the pointer and opens the menu after the detail
// child, so its geometry is not clipped by the list. The items come from the
// same row_action_items() catalog the inline detail buttons draw.
bool g_context_menu_requested = false;
bool g_context_menu_close_requested = false;
bool g_context_menu_open = false;
// A real SDL key was already dispatched by handle_key() since the last frame,
// so draw() must not replay the same press through ImGui::IsKeyPressed().
bool g_context_menu_sdl_key_seen = false;
bool g_swallow_enter_text = false;
ImVec2 g_context_menu_pos( 0.0f, 0.0f );
int g_context_menu_cursor = -1;
ui2::gear::gear_context_menu_state g_context_menu_state;
std::vector<ui2::gear::gear_row_rect> g_row_rects;
bool g_panel_layout_initialized = false;
float g_panel_layout_display_w = 0.0f;
float g_panel_layout_display_h = 0.0f;
float g_panel_layout_workspace_top = 0.0f;
float g_panel_layout_font_scale = 1.0f;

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
    g_context_menu_cursor = -1;
    g_context_menu_state = {};
    g_row_rects.clear();
}

auto rect_from_imvec( const ImVec2 &min_pt, const ImVec2 &max_pt ) -> ui2::gear::context_menu_rect
{
    return { .x0 = min_pt.x, .y0 = min_pt.y, .x1 = max_pt.x, .y1 = max_pt.y };
}

auto draw_wrapped_disabled_text( const std::string &text ) -> void
{
    ImGui::PushStyleColor( ImGuiCol_Text, ImGui::GetStyleColorVec4( ImGuiCol_TextDisabled ) );
    ImGui::PushTextWrapPos( 0.0f );
    ImGui::TextUnformatted( text.c_str() );
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

auto draw_wrapped_colored_text( const ImVec4 &color, const std::string &text ) -> void
{
    ImGui::PushStyleColor( ImGuiCol_Text, color );
    ImGui::PushTextWrapPos( 0.0f );
    ImGui::TextUnformatted( text.c_str() );
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

auto draw_disabled_action_tooltip( const ui2::gear::row_action_item &item ) -> void
{
    if( item.enabled || item.reason.empty() ||
        !ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) ) {
        return;
    }
    g_last_disabled_tooltip = item.reason;
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos( ImGui::GetFontSize() * 24.0f );
    ImGui::TextUnformatted( item.reason.c_str() );
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

struct gear_drag_payload {
    item *subject = nullptr;
    item *parent = nullptr;
};

struct gear_row {
    item *ptr = nullptr;
    const char *slot = "";
    aim_row_source source = aim_row_source::backpack;
    int index = -1;
};

auto build_rows() -> std::vector<gear_row>
{
    std::vector<gear_row> rows;
    Character &you = get_avatar();
    const std::vector<item *> wielded = you.wielded_items();
    for( std::size_t i = 0; i < wielded.size(); ++i ) {
        if( wielded[i] != nullptr ) {
            rows.push_back( { wielded[i], "持握", aim_row_source::wielded,
                              static_cast<int>( i ) } );
        }
    }
    const std::vector<item *> &worn = you.worn.as_vector();
    for( std::size_t i = 0; i < worn.size(); ++i ) {
        if( worn[i] != nullptr ) {
            rows.push_back( { worn[i], "穿戴", aim_row_source::worn,
                              static_cast<int>( i ) } );
        }
    }
    const location_inventory &inv = you.get_inv();
    for( int i = 0; i < static_cast<int>( inv.size() ); ++i ) {
        const std::vector<item *> &stack = inv.const_stack( i );
        if( !stack.empty() && stack.front() != nullptr ) {
            rows.push_back( { stack.front(), "背包", aim_row_source::backpack, i } );
        }
    }
    return rows;
}

auto row_of( const std::vector<gear_row> &rows, item *ptr ) -> int
{
    for( std::size_t i = 0; i < rows.size(); ++i ) {
        if( rows[i].ptr == ptr ) {
            return static_cast<int>( i );
        }
    }
    return -1;
}

/// The query the current selection offers. The inline detail buttons and the
/// right-click menu both build from this, so the two surfaces show one list.
auto row_action_query_now() -> ui2::gear::row_action_query
{
    if( g_selected == nullptr ) {
        return {};
    }
    if( g_selected_parent != nullptr ) {
        return { .subject = g_selected, .parent = g_selected_parent };
    }
    const std::vector<gear_row> rows = build_rows();
    const int index = row_of( rows, g_selected );
    if( index < 0 ) {
        return {};
    }
    return { .subject = g_selected, .parent = nullptr,
             .source = rows[static_cast<std::size_t>( index )].source };
}

/// The one description of the current selection. Both the bar and the
/// event-layer dispatch build their context from it, so a displayed key and a
/// handled key see the same slot/child flags.
auto keybar_context_from_rows( const std::vector<gear_row> &rows,
                               bool help_open ) -> ui2::gear::keybar_context
{
    ui2::gear::keybar_context context;
    context.has_rows = !rows.empty();
    context.help_open = help_open;
    context.has_selection = g_selected != nullptr;
    context.selected_parented = g_selected_parent != nullptr;
    // Enter belongs to a focused widget first: that is how a Tab-focused button
    // or row activates, and the bar hides "Enter 使用" while it does.
    context.use_key_owned = ImGui::GetCurrentContext() != nullptr &&
                            ImGui::IsAnyItemFocused();
    if( g_selected == nullptr ) {
        return context;
    }
    context.selected_liquid = g_selected->made_of( LIQUID );
    if( context.selected_parented ) {
        // A nested child only has the take-out action; its slot is its parent's.
        return context;
    }
    const int index = row_of( rows, g_selected );
    if( index < 0 ) {
        return context;
    }
    context.selected_wielded = rows[index].source == aim_row_source::wielded;
    context.selected_worn = rows[index].source == aim_row_source::worn;
    context.selected_backpack = rows[index].source == aim_row_source::backpack;
    context.selected_armor = g_selected->is_armor();
    return context;
}

/// Move the selection by `delta` top-level rows, starting at the first/last row
/// when nothing is selected (or when a nested child is selected). The next draw
/// scrolls the new row into view; nothing else touches the scroll.
void move_selection( int delta )
{
    const std::vector<gear_row> rows = build_rows();
    if( rows.empty() ) {
        return;
    }
    int index = row_of( rows, g_selected );
    if( index < 0 && g_selected_parent != nullptr ) {
        index = row_of( rows, g_selected_parent );
    }
    const int last = static_cast<int>( rows.size() ) - 1;
    const int next = index < 0 ? ( delta >= 0 ? 0 : last )
                      : std::clamp( index + delta, 0, last );
    if( rows[next].ptr != g_selected ) {
        g_selected = rows[next].ptr;
        g_selected_parent = nullptr;
        g_confirm_drop = nullptr;
        g_scroll_to_selection = true;
    }
}

/// Queue the pending action the same way the detail pane's buttons do. The
/// caller has already passed the shared dispatch gate.
void apply_selected_key( ui2::gear::key_id id )
{
    item *it = g_selected;
    if( it == nullptr ) {
        return;
    }
    switch( id ) {
        case ui2::gear::key_id::wield:
            g_pending = { pending_kind::wield, it, nullptr, nullptr };
            break;
        case ui2::gear::key_id::unwield:
            g_pending = { pending_kind::unwield, it, nullptr, nullptr };
            break;
        case ui2::gear::key_id::takeoff:
            g_pending = { pending_kind::takeoff, it, nullptr, nullptr };
            break;
        case ui2::gear::key_id::wear:
            g_pending = { pending_kind::wear, it, nullptr, nullptr };
            break;
        case ui2::gear::key_id::use:
            g_pending = { pending_kind::use, it, nullptr, nullptr };
            break;
        case ui2::gear::key_id::drop:
            if( g_confirm_drop == it ) {
                g_pending = { pending_kind::drop, it, nullptr, nullptr };
                g_confirm_drop = nullptr;
            } else if( it->is_favorite || it->is_active() ) {
                // The same confirmation the button raises: a second D confirms.
                g_confirm_drop = it;
            } else {
                g_pending = { pending_kind::drop, it, nullptr, nullptr };
            }
            break;
        case ui2::gear::key_id::take_child:
            g_pending = { pending_kind::take_child, it, g_selected_parent, nullptr };
            break;
        default:
            break;
    }
}

auto contents_of( item &it ) -> std::vector<item *>
{
    return it.contents.all_items_top();
}

void collect_containers( item &root, const container_key &base,
                         std::vector<container_target> &out )
{
    if( can_store_items( root ) ) {
        out.push_back( { &root, base.path, base } );
    }
    const std::vector<item *> kids = contents_of( root );
    for( std::size_t i = 0; i < kids.size(); ++i ) {
        item *kid = kids[i];
        if( kid == nullptr ) {
            continue;
        }
        // The nested index path is part of the key: names are only display.
        container_key next = base;
        next.nested.push_back( static_cast<int>( i ) );
        next.path += " / " + std::to_string( i ) + ":" + plain_name( *kid );
        collect_containers( *kid, next, out );
    }
}

auto same_container_key( const container_key &lhs, const container_key &rhs ) -> bool
{
    return lhs.root_source == rhs.root_source && lhs.root_type == rhs.root_type &&
           lhs.root_fingerprint == rhs.root_fingerprint && lhs.nested == rhs.nested;
}

auto root_container_key( const gear_row &row ) -> container_key
{
    container_key base;
    base.root_source = row.source;
    base.root_type = row.ptr->typeId();
    base.root_fingerprint = aim_item_fingerprint( *row.ptr );
    base.path = std::string( row.slot ) + "[" + std::to_string( row.index ) + "] " +
                plain_name( *row.ptr );
    return base;
}

void draw_drag_source( item &it, item *parent )
{
    if( ImGui::BeginDragDropSource() ) {
        const gear_drag_payload payload{ &it, parent };
        ImGui::SetDragDropPayload( "GEAR_ITEM", &payload, sizeof( payload ) );
        ImGui::Text( "移动：%s", plain_name( it ).c_str() );
        ImGui::EndDragDropSource();
    }
}

void accept_container_drop( item &dest )
{
    if( !can_store_items( dest ) ) {
        return;
    }
    if( ImGui::BeginDragDropTarget() ) {
        if( const ImGuiPayload *payload = ImGui::AcceptDragDropPayload( "GEAR_ITEM" ) ) {
            if( payload->DataSize == sizeof( gear_drag_payload ) ) {
                const auto dropped = *static_cast<const gear_drag_payload *>( payload->Data );
                if( dropped.subject != nullptr ) {
                    g_pending = { pending_kind::move_child, dropped.subject, dropped.parent, &dest };
                }
            }
        }
        ImGui::EndDragDropTarget();
    }
}

void draw_item_tree( item &it, item *parent )
{
    const std::vector<item *> kids = contents_of( it );
    const ImGuiTreeNodeFlags flags = kids.empty() ? ImGuiTreeNodeFlags_Leaf :
                                     ImGuiTreeNodeFlags_OpenOnArrow;
    const bool open = ImGui::TreeNodeEx( static_cast<void *>( &it ), flags, "%s",
                                         plain_name( it ).c_str() );
    if( ImGui::IsItemClicked() ) {
        g_selected = &it;
        g_selected_parent = parent;
    }
    draw_drag_source( it, parent );
    accept_container_drop( it );
    if( open ) {
        for( item *kid : kids ) {
            if( kid != nullptr ) {
                draw_item_tree( *kid, &it );
            }
        }
        ImGui::TreePop();
    }
}

bool take_off_to_inventory( Character &you, item &it )
{
    const std::string name = plain_name( it );
    if( !you.can_takeoff( it ).success() ) {
        you.add_msg_if_player( m_info, "现在不能卸下 %s。", name );
        return false;
    }
    std::vector<detached_ptr<item>> detached;
    if( !you.takeoff( it, &detached ) ) {
        return false;
    }
    bool dropped = false;
    for( detached_ptr<item> &piece : detached ) {
        if( piece ) {
            const bool can_add = ui2::gear::can_add_to_inventory( you, *piece );
            if( you.i_add_or_drop( std::move( piece ) ) || !can_add ) {
                dropped = true;
            }
        }
    }
    if( dropped ) {
        g_notice = "已卸下 " + name + "（背包超重/超体积，已放在地面）";
    }
    return true;
}

bool move_child( Character &you, item &child, item &dest )
{
    const std::string reason = ui2::gear::container_rejection( dest, child );
    if( !reason.empty() ) {
        you.add_msg_if_player( m_info, "%s", reason );
        return false;
    }
    const std::string child_name = plain_name( child );
    const std::string dest_name = plain_name( dest );
    detached_ptr<item> piece = child.detach();
    if( !piece ) {
        return false;
    }
    // No failure path after this point: insert_item() always takes ownership.
    dest.contents.insert_item( std::move( piece ) );
    you.add_msg_if_player( m_info, "已把 %s 移入 %s。", child_name, dest_name );
    return true;
}

bool take_child_to_inventory( Character &you, item & /*parent*/, item &child )
{
    if( child.made_of( LIQUID ) ) {
        you.add_msg_if_player( m_info, "液体需要先倒入合适的容器，不能直接放入背包。" );
        return false;
    }
    const std::string child_name = plain_name( child );
    detached_ptr<item> piece = child.detach();
    if( !piece ) {
        return false;
    }
    const bool can_add = ui2::gear::can_add_to_inventory( you, *piece );
    detached_ptr<item> left = you.i_add_or_drop( std::move( piece ) );
    if( left || !can_add ) {
        you.add_msg_if_player( m_warning, "背包超重或超体积，已把 %s 放在地面。", child_name );
        g_notice = "已取出 " + child_name + "（背包超重/超体积，已放在地面）";
    } else {
        you.add_msg_if_player( m_info, "已取出 %s。", child_name );
    }
    return true;
}

void apply_pending()
{
    if( g_pending.kind == pending_kind::none || g_pending.subject == nullptr ) {
        g_pending = {};
        return;
    }
    avatar &you = get_avatar();
    item &it = *g_pending.subject;
    const std::string name = plain_name( it );
    g_notice.clear();
    g_notice_error = false;
    switch( g_pending.kind ) {
        case pending_kind::wield:
            if( !you.primary_weapon().is_null() ) {
                detached_ptr<item> old = you.remove_primary_weapon();
                if( old ) {
                    you.i_add_or_drop( std::move( old ) );
                }
            }
            if( !you.wield( it ) ) {
                you.add_msg_if_player( m_info, "不能持握 %s。", name );
                g_notice = "不能持握 " + name;
                g_notice_error = true;
            } else {
                g_notice = "已持握 " + name;
            }
            g_selected = nullptr;
            g_selected_parent = nullptr;
            break;
        case pending_kind::takeoff:
            if( ui2::gear::take_off_to_backpack( you, it ) ) {
                if( g_notice.empty() ) {
                    g_notice = "已卸下 " + name;
                }
                g_selected = nullptr;
                g_selected_parent = nullptr;
            } else {
                g_notice = "不能卸下 " + name;
                g_notice_error = true;
            }
            break;
        case pending_kind::unwield: {
            detached_ptr<item> piece = you.remove_primary_weapon();
            if( piece ) {
                you.i_add_or_drop( std::move( piece ) );
                g_notice = "已收起 " + name;
            } else {
                you.add_msg_if_player( m_warning, "不能收起 %s。", name );
                g_notice = "不能收起 " + name;
                g_notice_error = true;
            }
            g_selected = nullptr;
            g_selected_parent = nullptr;
            break;
        }
        case pending_kind::wear: {
            if( ui2::gear::wear_from_backpack( you, it ) ) {
                g_notice = "已穿上 " + name;
            } else {
                g_notice = "不能穿戴 " + name;
                g_notice_error = true;
            }
            g_selected = nullptr;
            g_selected_parent = nullptr;
            break;
        }
        case pending_kind::move_child:
            if( g_pending.dest != nullptr ) {
                if( move_child( you, it, *g_pending.dest ) ) {
                    if( g_notice.empty() ) {
                        g_notice = "已移入 " + plain_name( *g_pending.dest );
                    }
                    g_selected = g_pending.subject;
                    g_selected_parent = g_pending.dest;
                } else {
                    g_notice = "移入失败";
                    g_notice_error = true;
                }
            } else {
                g_notice = "没有可用的目标容器";
                g_notice_error = true;
            }
            break;
        case pending_kind::take_child:
            if( g_pending.from != nullptr ) {
                if( take_child_to_inventory( you, *g_pending.from, it ) ) {
                    if( g_notice.empty() ) {
                        g_notice = "已取出 " + name;
                    }
                    g_selected = nullptr;
                    g_selected_parent = nullptr;
                } else {
                    g_notice = "取出失败";
                    g_notice_error = true;
                }
            } else {
                g_notice = "原容器已失效";
                g_notice_error = true;
            }
            break;
        case pending_kind::use: {
            bool still_owned = false;
            for( const gear_row &row : build_rows() ) {
                if( row.ptr != nullptr && contains_item( *row.ptr, &it ) ) {
                    still_owned = true;
                    break;
                }
            }
            if( !still_owned ) {
                you.add_msg_if_player( m_info, "该物品已不在装备栏，取消使用。" );
                g_notice = "该物品已不在装备栏";
                g_notice_error = true;
                break;
            }
            // This function is now called from game::handle_action(), outside
            // ImGui's draw callback. Yield the overlay via legacy_popup_scope so
            // any sub-UI (Light where?, Drink anyway?, uilist) receives input and
            // restores the gear panel with the 1-frame Escape guard on return.
            g_selected = nullptr;
            g_selected_parent = nullptr;
            g_notice = "正在使用 " + name;
            {
                cata_imgui::legacy_popup_scope imgui_gate;
                avatar_action::use_item( you, &it );
            }
            break;
        }
        case pending_kind::drop: {
            bool still_owned = false;
            for( const gear_row &row : build_rows() ) {
                if( row.ptr != nullptr && contains_item( *row.ptr, &it ) ) {
                    still_owned = true;
                    break;
                }
            }
            if( !still_owned ) {
                you.add_msg_if_player( m_info, "该物品已不在装备栏，取消丢弃。" );
                g_notice = "该物品已不在装备栏";
                g_notice_error = true;
            } else {
                g_selected = nullptr;
                g_selected_parent = nullptr;
                you.drop( it, you.bub_pos() );
                g_notice = "已丢下 " + name;
            }
            break;
        }
        case pending_kind::change_side: {
            const auto rows = build_rows();
            const auto still_worn = std::ranges::any_of( rows, [&it]( const gear_row & row ) {
                return row.source == aim_row_source::worn && row.ptr == &it;
            } );
            if( !still_worn || !you.is_worn( it ) ) {
                you.add_msg_if_player( m_info, _( "该物品未穿戴，取消换侧。" ) );
                g_notice = _( "该物品未穿戴，无法换侧" );
                g_notice_error = true;
            } else if( !you.change_side( &it ) ) {
                g_notice = std::string( _( "不能换侧：" ) ) + name;
                g_notice_error = true;
            } else {
                const auto *side_label = it.get_side() == side::LEFT ? _( "左侧" )
                                         : ( it.get_side() == side::RIGHT ? _( "右侧" ) : "" );
                g_notice = side_label[0] != '\0'
                           ? std::string( _( "已换侧：" ) ) + name + "（" + side_label + "）"
                           : std::string( _( "已换侧：" ) ) + name;
            }
            break;
        }
        default:
            break;
    }
    g_pending = {};
}

} // namespace

namespace ui2
{
namespace gear
{

bool can_add_to_inventory( const Character &you, const item &it )
{
    if( it.made_of( LIQUID ) ) {
        return false;
    }
    return you.can_pick_weight( it, !get_option<bool>( "DANGEROUS_PICKUPS" ) ) &&
           you.can_pick_volume( it );
}

namespace
{

auto gear_row_action_id_text( row_action_id id ) -> const char *
{
    switch( id ) {
        case row_action_id::wield:
            return "wield";
        case row_action_id::unwield:
            return "unwield";
        case row_action_id::takeoff:
            return "takeoff";
        case row_action_id::wear:
            return "wear";
        case row_action_id::use:
            return "use";
        case row_action_id::drop:
            return "drop";
        case row_action_id::take_child:
            return "take_child";
        case row_action_id::change_side:
            return "change_side";
    }
    return "wield";
}

auto gear_row_action_label( row_action_id id ) -> const char *
{
    switch( id ) {
        case row_action_id::wield:
            return "持握";
        case row_action_id::unwield:
            return "收起（放回背包）";
        case row_action_id::takeoff:
            return "卸下（放回背包）";
        case row_action_id::wear:
            return "穿上";
        case row_action_id::use:
            return "使用";
        case row_action_id::drop:
            return "丢下到地面";
        case row_action_id::take_child:
            return "取出到背包";
        case row_action_id::change_side:
            return _( "换侧" );
    }
    return "";
}

auto gear_row_action_availability( const row_action_states &states, row_action_id id ) ->
const row_action_availability & // *NOPAD*
{
    switch( id ) {
        case row_action_id::wield:
            return states.wield;
        case row_action_id::unwield:
            return states.unwield;
        case row_action_id::takeoff:
            return states.takeoff;
        case row_action_id::wear:
            return states.wear;
        case row_action_id::use:
            return states.use;
        case row_action_id::drop:
            return states.drop;
        case row_action_id::take_child:
            return states.take_child;
        case row_action_id::change_side:
            return states.change_side;
    }
    return states.wield;
}

auto gear_row_action_item( const std::vector<row_action_item> &items, row_action_id id ) ->
const row_action_item * // *NOPAD*
{
    const auto found = std::ranges::find( items, id, &row_action_item::id );
    return found == items.end() ? nullptr : &*found;
}

} // namespace

auto row_action_offers( const row_action_query &query ) -> row_action_states
{
    row_action_states states;
    const item *it = query.subject;
    if( it == nullptr ) {
        states.wield.reason = "未选中物品";
        states.unwield.reason = "未选中物品";
        states.takeoff.reason = "未选中物品";
        states.wear.reason = "未选中物品";
        states.use.reason = "未选中物品";
        states.drop.reason = "未选中物品";
        states.take_child.reason = "未选中物品";
        states.change_side.reason = "未选中物品";
        return states;
    }
    const bool parented = query.parent != nullptr;
    if( parented ) {
        states.wield.reason = "需在装备栏顶层（先取出）";
        states.unwield.reason = "需在装备栏顶层（先取出）";
        states.takeoff.reason = "需在装备栏顶层（先取出）";
        states.wear.reason = "需在装备栏顶层（先取出）";
        states.use.reason = "需在装备栏顶层（先取出）";
        states.drop.reason = "需在装备栏顶层（先取出）";
        states.change_side.reason = "需在装备栏顶层（先取出）";
        const bool liquid = it->made_of( LIQUID );
        states.take_child = { .enabled = !liquid,
                              .reason = liquid ? "液体需倒入合适容器，不能直接取出到背包。" : "" };
        return states;
    }
    const bool wielded = query.source == aim_row_source::wielded;
    const bool worn = query.source == aim_row_source::worn;
    const bool backpack = query.source == aim_row_source::backpack;
    states.wield = { .enabled = !wielded, .reason = wielded ? "已持握" : "" };
    states.unwield = { .enabled = wielded, .reason = wielded ? "" : "未持握" };
    states.takeoff = { .enabled = worn, .reason = worn ? "" : "未穿戴" };
    const bool armor = it->is_armor();
    states.wear = { .enabled = armor && !worn,
                    .reason = worn ? "已穿戴" : ( armor ? "" : "不是可穿戴物品" ) };
    states.use = { .enabled = true };
    states.drop = { .enabled = backpack,
                    .reason = backpack ? "" : "需在背包中（先脱下/收起）" };
    states.take_child = { .enabled = false, .reason = "仅容器内子物品" };
    if( !it->is_sided() ) {
        states.change_side = { .enabled = false, .reason = _( "该物品不分左右侧" ) };
    } else if( !worn ) {
        states.change_side = { .enabled = false, .reason = _( "未穿戴" ) };
    } else {
        const auto swap_check = get_avatar().can_swap( *it );
        states.change_side = {
            .enabled = swap_check.success(),
            .reason = swap_check.success() ? "" : swap_check.str(),
        };
    }
    return states;
}

auto row_action_items( const row_action_states &states ) -> std::vector<row_action_item>
{
    const row_action_id order[] = {
        row_action_id::wield, row_action_id::unwield, row_action_id::takeoff,
        row_action_id::wear, row_action_id::use, row_action_id::drop,
        row_action_id::take_child, row_action_id::change_side,
    };
    std::vector<row_action_item> items;
    items.reserve( std::size( order ) );
    for( const row_action_id id : order ) {
        const row_action_availability &availability = gear_row_action_availability( states, id );
        items.push_back( {
            .id = id,
            .action_id = gear_row_action_id_text( id ),
            .label = gear_row_action_label( id ),
            .enabled = availability.enabled,
            .reason = availability.reason,
        } );
    }
    return items;
}

auto context_menu_row_actions( const row_action_query &query ) -> std::vector<row_action_item>
{
    return row_action_items( row_action_offers( query ) );
}

auto activate_row_action( const row_action_query &query, row_action_id id ) -> bool
{
    if( query.subject == nullptr ) {
        return false;
    }
    const row_action_states states = row_action_offers( query );
    if( !gear_row_action_availability( states, id ).enabled ) {
        return false;
    }
    item *it = query.subject;
    switch( id ) {
        case row_action_id::wield:
            g_pending = { pending_kind::wield, it, nullptr, nullptr };
            return true;
        case row_action_id::unwield:
            g_pending = { pending_kind::unwield, it, nullptr, nullptr };
            return true;
        case row_action_id::takeoff:
            g_pending = { pending_kind::takeoff, it, nullptr, nullptr };
            return true;
        case row_action_id::wear:
            g_pending = { pending_kind::wear, it, nullptr, nullptr };
            return true;
        case row_action_id::use:
            g_pending = { pending_kind::use, it, nullptr, nullptr };
            return true;
        case row_action_id::drop:
            if( g_confirm_drop == it ) {
                g_pending = { pending_kind::drop, it, nullptr, nullptr };
                g_confirm_drop = nullptr;
            } else if( it->is_favorite || it->is_active() ) {
                g_confirm_drop = it;
            } else {
                g_pending = { pending_kind::drop, it, nullptr, nullptr };
            }
            return true;
        case row_action_id::take_child:
            g_pending = { pending_kind::take_child, it, query.parent, nullptr };
            return true;
        case row_action_id::change_side:
            g_pending = { pending_kind::change_side, it, nullptr, nullptr };
            return true;
    }
    return false;
}

auto inline_row_actions_for_test() -> std::vector<row_action_item>
{
    return g_inline_row_actions;
}

auto inline_row_action_query_for_test() -> row_action_query
{
    return g_inline_row_action_query;
}

auto inline_change_side_button_rect_for_test() -> context_menu_rect
{
    return g_inline_change_side_button_rect;
}

auto last_disabled_tooltip_for_test() -> std::string
{
    return g_last_disabled_tooltip;
}

auto detail_layout_metrics_for_test() -> detail_layout_metrics
{
    return g_detail_layout_metrics;
}

auto row_rects_for_test() -> const std::vector<gear_row_rect> &
{
    return g_row_rects;
}

auto context_menu_state_for_test() -> const gear_context_menu_state &
{
    return g_context_menu_state;
}

auto context_menu_open() -> bool
{
    return context_menu_active();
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
    for( int index = 0; index < static_cast<int>( items.size() ); ++index ) {
        if( items[static_cast<std::size_t>( index )].enabled ) {
            return index;
        }
    }
    return static_cast<int>( items.size() );
}

void context_menu_move_cursor( const std::vector<row_action_item> &items, int delta )
{
    const int total = static_cast<int>( items.size() ) + 1;
    if( total <= 0 || delta == 0 ) {
        return;
    }
    int start = g_context_menu_cursor;
    if( start < 0 || start >= total ) {
        start = delta > 0 ? -1 : total;
    }
    for( int step = 1; step <= total; ++step ) {
        int index = ( start + delta * step ) % total;
        if( index < 0 ) {
            index += total;
        }
        if( context_menu_entry_enabled( items, index ) ) {
            g_context_menu_cursor = index;
            return;
        }
    }
}

void context_menu_activate_cursor( const row_action_query &query,
                                   const std::vector<row_action_item> &items )
{
    const int cursor = g_context_menu_cursor;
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

auto container_targets( Character &you ) -> std::vector<container_target>
{
    std::vector<container_target> out;
    for( const gear_row &row : build_rows() ) {
        if( row.ptr == nullptr ) {
            continue;
        }
        const container_key base = root_container_key( row );
        collect_containers( *row.ptr, base, out );
    }
    return out;
}

auto find_container_target( Character &you, const container_key &key ) ->
std::optional<container_target>
{
    std::vector<container_target> matches;
    for( const container_target &target : container_targets( you ) ) {
        if( same_container_key( target.key, key ) ) {
            matches.push_back( target );
        }
    }
    if( matches.size() != 1 ) {
        return std::nullopt;
    }
    return matches.front();
}

auto move_item_to_container( Character &you, item &child, item &dest ) -> bool
{
    return move_child( you, child, dest );
}

auto take_off_to_backpack( Character &you, item &it ) -> bool
{
    return take_off_to_inventory( you, it );
}

auto wear_from_backpack( Character &you, item &it ) -> bool
{
    const std::string name = plain_name( it );
    const auto check = you.can_wear( it );
    if( !check.success() ) {
        you.add_msg_if_player( m_info, "%s", check.c_str() );
        return false;
    }
    detached_ptr<item> piece = it.detach();
    if( !piece ) {
        return false;
    }
    detached_ptr<item> left = you.wear_item( std::move( piece ), true );
    if( left ) {
        you.i_add( std::move( left ) );
        you.add_msg_if_player( m_warning, "穿不上 %s。", name );
        return false;
    }
    return true;
}

auto key_catalog() -> std::vector<key_entry>
{
    std::vector<key_entry> keys;
    keys.reserve( 13 );

    keys.push_back( { .id = key_id::nav_up, .group = key_group::nav,
                      .label = "↑", .action = _( "上一行" ), .bar_action = _( "上移" ),
                      .sdl_key = SDLK_UP } );
    keys.push_back( { .id = key_id::nav_down, .group = key_group::nav,
                      .label = "↓", .action = _( "下一行" ), .bar_action = _( "下移" ),
                      .sdl_key = SDLK_DOWN } );

    keys.push_back( { .id = key_id::wield, .group = key_group::row_action,
                      .label = "W", .action = _( "持握选中物品" ),
                      .bar_action = _( "持握" ), .sdl_key = SDLK_W } );
    keys.push_back( { .id = key_id::unwield, .group = key_group::row_action,
                      .label = "U", .action = _( "收起持握物品放回背包" ),
                      .bar_action = _( "收起" ), .sdl_key = SDLK_U } );
    keys.push_back( { .id = key_id::takeoff, .group = key_group::row_action,
                      .label = "T", .action = _( "卸下选中穿戴放回背包" ),
                      .bar_action = _( "卸下" ), .sdl_key = SDLK_T } );
    keys.push_back( { .id = key_id::wear, .group = key_group::row_action,
                      .label = "E", .action = _( "穿上选中防具" ),
                      .bar_action = _( "穿上" ), .sdl_key = SDLK_E } );
    keys.push_back( { .id = key_id::use, .group = key_group::row_action,
                      .label = "Enter", .action = _( "使用选中物品" ),
                      .bar_action = _( "使用" ), .sdl_key = SDLK_RETURN } );
    keys.push_back( { .id = key_id::drop, .group = key_group::row_action,
                      .label = "D", .action = _( "丢下选中物品到地面" ),
                      .bar_action = _( "丢下" ), .sdl_key = SDLK_D } );
    keys.push_back( { .id = key_id::take_child, .group = key_group::row_action,
                      .label = "G", .action = _( "把容器内的选中物品取出到背包" ),
                      .bar_action = _( "取出" ), .sdl_key = SDLK_G } );

    // F1 is panel-local, like the item panel's and pickup table's: it is not
    // the HELP_KEYBINDINGS binding, so the event layer maps SDLK_F1 here.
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
        case key_id::nav_up:
        case key_id::nav_down:
            return context.has_rows && !context.help_open;
        default:
            break;
    }
    // Every row action needs a selection and a keyboard the table does not own.
    if( !context.has_selection || context.help_open ) {
        return false;
    }
    switch( id ) {
        case key_id::wield:
            return !context.selected_parented && !context.selected_wielded;
        case key_id::unwield:
            return context.selected_wielded;
        case key_id::takeoff:
            return context.selected_worn;
        case key_id::wear:
            return context.selected_armor && !context.selected_worn &&
                   !context.selected_parented;
        case key_id::use:
            return !context.selected_parented && !context.use_key_owned;
        case key_id::drop:
            return context.selected_backpack;
        case key_id::take_child:
            return context.selected_parented && !context.selected_liquid;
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
            return key_effect::changed;
        case key_id::help_keys:
            return key_effect::help;
        case key_id::dismiss:
            return key_effect::dismiss;
        case key_id::hide_overlay:
            return key_effect::overlay;
        case key_id::wield:
        case key_id::unwield:
        case key_id::takeoff:
        case key_id::wear:
        case key_id::use:
        case key_id::drop:
        case key_id::take_child:
            return key_effect::deferred;
        default:
            return key_effect::none;
    }
}

auto keybar_entries( const keybar_context &context ) -> std::vector<key_entry>
{
    // Group order is fixed (navigation, row actions, panel). A context change
    // only adds or removes entries inside a group.
    std::vector<key_entry> shown;
    const key_group order[] = { key_group::nav, key_group::row_action, key_group::panel };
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
    return keybar_context_from_rows( build_rows(), g_help_shown );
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
        // The row menu owns the keyboard while it is up: letters and panel
        // actions never reach the panel behind it. Only menu navigation,
        // confirm and a layered Escape are dispatched here.
        g_context_menu_sdl_key_seen = true;
        const row_action_query query = row_action_query_now();
        const std::vector<row_action_item> menu_items =
            context_menu_row_actions( query );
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
        // Keypad Enter is the same "use" key as Return, without a second bar row.
        id = key_id::use;
    }
    if( !id.has_value() ) {
        return false;
    }
    const keybar_context context = keybar_context_now();
    const key_effect effect = key_dispatch_effect( *id, context );
    switch( effect ) {
        case key_effect::none:
            // Esc belongs to the shell while the table is closed, and Enter
            // belongs to a focused widget. Let those keys through; any other
            // recognized panel key stays with the panel (the bar hides it, so
            // nothing runs).
            return *id != key_id::dismiss && *id != key_id::use;
        case key_effect::changed:
            move_selection( *id == key_id::nav_up ? -1 : 1 );
            return true;
        case key_effect::deferred:
            apply_selected_key( *id );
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

auto selected_index() -> int
{
    return row_of( build_rows(), g_selected );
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
    if( open ) {
        // Reopening after a drag or a resize must re-clamp below the shell
        // top bar instead of keeping the old saved window position.
        g_panel_layout_initialized = false;
    }
    if( !open ) {
        // The F1 table and the bar belong to the closed screen; no stale request
        // may raise the table on the next open.
        g_help_requested = false;
        g_help_close_requested = false;
        g_help_shown = false;
        g_keybar_shown.clear();
        g_scroll_to_selection = false;
        g_inline_row_actions.clear();
        g_inline_row_action_query = {};
        g_inline_change_side_button_rect = {};
        g_last_disabled_tooltip.clear();
        g_detail_layout_metrics = {};
        clear_context_menu();
    }
}

bool has_deferred_action()
{
    return ui2::all_bindings::is_pending() || g_pending.kind != pending_kind::none;
}

bool take_deferred_action()
{
    if( ui2::all_bindings::is_pending() ) {
        // The shared F1-table footer row: the same legacy screen whichever panel
        // queued it, and the requesting table is marked for reopening.
        ui2::all_bindings::take();
        return true;
    }
    if( g_pending.kind == pending_kind::none ) {
        return false;
    }
    apply_pending();
    return true;
}

void reset_session()
{
    g_selected = nullptr;
    g_selected_parent = nullptr;
    g_pending = {};
    g_notice.clear();
    g_notice_error = false;
    g_confirm_drop = nullptr;
    g_help_requested = false;
    g_help_close_requested = false;
    g_help_shown = false;
    g_keybar_shown.clear();
    g_scroll_to_selection = false;
    g_list_scroll_y = 0.0f;
    g_inline_row_actions.clear();
    g_inline_row_action_query = {};
    g_inline_change_side_button_rect = {};
    g_last_disabled_tooltip.clear();
    g_detail_layout_metrics = {};
    g_panel_layout_initialized = false;
    g_panel_layout_display_w = 0.0f;
    g_panel_layout_display_h = 0.0f;
    g_panel_layout_workspace_top = 0.0f;
    g_panel_layout_font_scale = 1.0f;
    clear_context_menu();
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
    g_inline_change_side_button_rect = {};
    g_last_disabled_tooltip.clear();
    g_detail_layout_metrics = {};
    const bool sdl_menu_key_this_frame = g_context_menu_sdl_key_seen;
    g_context_menu_sdl_key_seen = false;

    const std::vector<gear_row> rows = build_rows();
    if( g_selected == nullptr && !rows.empty() ) {
        g_selected = rows.front().ptr;
        g_selected_parent = nullptr;
    }
    if( g_confirm_drop != nullptr && g_selected != g_confirm_drop ) {
        g_confirm_drop = nullptr;
    }

    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const float workspace_top = ui2::shell::workspace_top();
    const auto font_scale = std::max( 1.0f, ImGui::GetStyle().FontScaleMain );
    const ui2::layout::panel_placement placement = ui2::layout::place_panel( {
        .display = display,
        .preferred_pos = ImVec2( 980.0f, 110.0f ),
        .preferred_size = ImVec2( 680.0f * font_scale, 600.0f * font_scale ),
        .top = workspace_top,
    } );
    const bool layout_changed = !g_panel_layout_initialized ||
                                g_panel_layout_display_w != display.x ||
                                g_panel_layout_display_h != display.y ||
                                g_panel_layout_workspace_top != workspace_top ||
                                g_panel_layout_font_scale != font_scale;
    const ImGuiCond position_cond = layout_changed ? ImGuiCond_Always : ImGuiCond_FirstUseEver;
    ImGui::SetNextWindowPos( placement.pos, position_cond );
    ImGui::SetNextWindowSize( placement.size, position_cond );
    if( layout_changed ) {
        g_panel_layout_initialized = true;
        g_panel_layout_display_w = display.x;
        g_panel_layout_display_h = display.y;
        g_panel_layout_workspace_top = workspace_top;
        g_panel_layout_font_scale = font_scale;
    }
    if( !ImGui::Begin( "装备与容器", &g_open ) ) {
        // A collapsed or title-bar-closed window never draws the table or the
        // bar; drop this frame's state so a later open starts clean.
        g_help_requested = false;
        g_help_shown = false;
        g_keybar_shown.clear();
        ImGui::End();
        return;
    }
    const ImVec2 main_win_pos = ImGui::GetWindowPos();
    const ImVec2 main_win_size = ImGui::GetWindowSize();
    g_detail_layout_metrics.window_rect = rect_from_imvec(
            main_win_pos, ImVec2( main_win_pos.x + main_win_size.x,
                                  main_win_pos.y + main_win_size.y ) );

    const int wielded_count = static_cast<int>( std::count_if( rows.begin(), rows.end(),
    []( const gear_row & row ) {
        return std::string( row.slot ) == "持握";
    } ) );
    const int worn_count = static_cast<int>( std::count_if( rows.begin(), rows.end(),
    []( const gear_row & row ) {
        return std::string( row.slot ) == "穿戴";
    } ) );
    const int backpack_count = static_cast<int>( std::count_if( rows.begin(), rows.end(),
    []( const gear_row & row ) {
        return std::string( row.slot ) == "背包";
    } ) );
    if( ImGui::Button( "← 背包/移动", ImVec2( 110.0f, 0.0f ) ) ) {
        ui2::shell::open( ui2::shell::panel::aim );
    }
    ImGui::SameLine();
    draw_wrapped_disabled_text(
        string_format( "持握 %d ｜ 穿戴 %d ｜ 背包 %d ｜ 点击选择，拖到容器可移入",
                       wielded_count, worn_count, backpack_count ) );
    if( !g_notice.empty() ) {
        draw_wrapped_colored_text( g_notice_error ? ImVec4( 0.95f, 0.45f, 0.35f, 1.0f )
                                   : ImVec4( 0.55f, 0.85f, 0.55f, 1.0f ),
                                   g_notice );
    }
    ImGui::Separator();

    // Reserve the key bar before sizing the two children: they otherwise take
    // the whole content region and the bar is clipped below the window.
    const bool keybar_visible = get_option<bool>( "UI2_KEYBAR" );
    const float keybar_height = keybar_visible ?
                                ImGui::GetTextLineHeightWithSpacing() * 2.0f +
                                ImGui::GetStyle().ItemSpacing.y * 4.0f : 0.0f;
    const float total_avail_w = std::max( 1.0f, ImGui::GetContentRegionAvail().x );
    const float list_width = std::clamp( total_avail_w * 0.36f, 200.0f, 250.0f );
    const float inner_height = std::max( 1.0f,
                                         ImGui::GetContentRegionAvail().y - keybar_height );
    if( ImGui::BeginChild( "gear_list", ImVec2( list_width, inner_height ), true,
                           context_menu_active() ? ImGuiWindowFlags_NoScrollWithMouse : 0 ) ) {
        if( rows.empty() ) {
            ImGui::TextDisabled( "（没有持握或穿戴物品）" );
        }
        std::string last_slot;
        for( std::size_t i = 0; i < rows.size(); ++i ) {
            const gear_row &row = rows[i];
            if( last_slot != row.slot ) {
                last_slot = row.slot;
                ImGui::Spacing();
                ImGui::TextDisabled( "▸ %s", last_slot.c_str() );
            }
            char label[256];
            std::snprintf( label, sizeof( label ), "%s##gear%zu", plain_name( *row.ptr ).c_str(), i );
            const bool row_clicked = ImGui::Selectable( label, g_selected == row.ptr );
            const bool row_right_clicked = ImGui::IsItemClicked( ImGuiMouseButton_Right );
            const ImVec2 row_min = ImGui::GetItemRectMin();
            const ImVec2 row_max = ImGui::GetItemRectMax();
            const ImVec2 clip_min = ImGui::GetWindowDrawList()->GetClipRectMin();
            const ImVec2 clip_max = ImGui::GetWindowDrawList()->GetClipRectMax();
            const gear_row_rect clipped{ .row_index = static_cast<int>( i ),
                .rect = { .x0 = std::max( row_min.x, clip_min.x ),
                          .y0 = std::max( row_min.y, clip_min.y ),
                          .x1 = std::min( row_max.x, clip_max.x ),
                          .y1 = std::min( row_max.y, clip_max.y ) } };
            if( clipped.rect.x1 > clipped.rect.x0 && clipped.rect.y1 > clipped.rect.y0 ) {
                g_row_rects.push_back( clipped );
            }
            // While the menu is up the list behind it stays frozen: a click
            // outside closes the menu without selecting or toggling a row.
            if( !context_menu_active() ) {
                if( row_clicked ) {
                    g_selected = row.ptr;
                    g_selected_parent = nullptr;
                }
                if( row_right_clicked ) {
                    // Right click selects the row without running a row action,
                    // then opens the shared-catalog menu at the pointer.
                    g_selected = row.ptr;
                    g_selected_parent = nullptr;
                    g_context_menu_pos = ImGui::GetIO().MousePos;
                    g_context_menu_requested = true;
                    g_context_menu_close_requested = false;
                    g_context_menu_cursor = -1;
                }
            }
            if( g_scroll_to_selection && g_selected == row.ptr ) {
                // Only a navigation key asks for this; F1/Escape never do.
                ImGui::SetScrollHereY( 0.5f );
                g_scroll_to_selection = false;
            }
            draw_drag_source( *row.ptr, nullptr );
            accept_container_drop( *row.ptr );
            ImGui::SameLine();
            const std::size_t kids = contents_of( *row.ptr ).size();
            ImGui::TextDisabled( kids == 0 ? "空" : "%zu 件", kids );
        }
        g_list_scroll_y = ImGui::GetScrollY();
    }
    ImGui::EndChild();

    ImGui::SameLine();
    if( ImGui::BeginChild( "gear_detail", ImVec2( 0.0f, inner_height ), true,
                           context_menu_active() ? ImGuiWindowFlags_NoScrollWithMouse : 0 ) ) {
        const ImVec2 detail_pos = ImGui::GetWindowPos();
        const ImVec2 detail_size = ImGui::GetWindowSize();
        g_detail_layout_metrics.detail_rect = rect_from_imvec(
                detail_pos, ImVec2( detail_pos.x + detail_size.x,
                                    detail_pos.y + detail_size.y ) );
        const auto track_content_right = [&]() {
            g_detail_layout_metrics.max_content_right =
                std::max( g_detail_layout_metrics.max_content_right, ImGui::GetItemRectMax().x );
        };
        const ImGuiStyle &detail_style = ImGui::GetStyle();
        const auto detail_avail_w = [&]() -> float {
            return std::max( 1.0f, ImGui::GetContentRegionAvail().x );
        };
        const auto fit_button_width = [&]( const char *label, float min_w ) -> float {
            const auto text_w = ImGui::CalcTextSize( label, nullptr, true ).x;
            const auto needed = std::max( min_w, text_w + detail_style.FramePadding.x * 2.0f + 4.0f );
            return std::min( detail_avail_w(), needed );
        };

        if( g_selected == nullptr ) {
            ImGui::Dummy( ImVec2( 0.0f, 40.0f ) );
            draw_wrapped_disabled_text( "先选中左侧装备。" );
            track_content_right();
        } else {
            item &it = *g_selected;
            ImGui::TextWrapped( "%s", plain_name( it ).c_str() );
            track_content_right();
            draw_wrapped_disabled_text(
                string_format( "重量 %.2f kg ｜ 体积 %.2f L ｜ 内容 %zu 件",
                               units::to_gram( it.weight() ) / 1000.0,
                               units::to_milliliter( it.volume() ) / 1000.0,
                               contents_of( it ).size() ) );
            track_content_right();
            if( it.is_sided() && it.get_side() != side::BOTH ) {
                const auto *side_text = it.get_side() == side::LEFT ? _( "左侧" ) : _( "右侧" );
                draw_wrapped_disabled_text( string_format( _( "穿戴侧：%s" ), side_text ) );
                track_content_right();
            }
            auto draw_move_combo = [&]() {
                draw_wrapped_disabled_text( _( "移入容器：" ) );
                track_content_right();
                ImGui::SetNextItemWidth( detail_avail_w() );
                if( ImGui::BeginCombo( "##gear_move_dest", _( "选择目标容器（含嵌套）" ) ) ) {
                    std::vector<container_target> choices;
                    for( const gear_row &row : rows ) {
                        if( row.ptr == nullptr ) {
                            continue;
                        }
                        const container_key base = root_container_key( row );
                        collect_containers( *row.ptr, base, choices );
                    }
                    for( std::size_t i = 0; i < choices.size(); ++i ) {
                        item *dest = choices[i].ptr;
                        if( dest == g_selected_parent || dest == &it || contains_item( it, dest ) ) {
                            continue;
                        }
                        char label[512];
                        std::snprintf( label, sizeof( label ), "%s##dest%zu", choices[i].path.c_str(), i );
                        if( ImGui::Selectable( label ) ) {
                            g_pending = { pending_kind::move_child, &it, g_selected_parent, dest };
                        }
                    }
                    ImGui::EndCombo();
                }
                g_detail_layout_metrics.move_combo_rect =
                    rect_from_imvec( ImGui::GetItemRectMin(), ImGui::GetItemRectMax() );
                track_content_right();
            };
            if( g_selected_parent != nullptr ) {
                draw_wrapped_disabled_text(
                    string_format( "位于：%s", plain_name( *g_selected_parent ) ) );
                track_content_right();
                ImGui::Separator();
                const row_action_query action_query{
                    .subject = &it,
                    .parent = g_selected_parent,
                };
                g_inline_row_action_query = action_query;
                g_inline_row_actions = row_action_items( row_action_offers( action_query ) );
                const row_action_item *take_item =
                    gear_row_action_item( g_inline_row_actions, row_action_id::take_child );
                const bool take_enabled = take_item != nullptr && take_item->enabled;
                const auto *take_label = take_item != nullptr ? take_item->label.c_str() : "";
                if( !take_enabled ) {
                    ImGui::BeginDisabled();
                }
                if( ImGui::Button( take_label,
                                   ImVec2( fit_button_width( take_label, 130.0f ), 0.0f ) ) ) {
                    activate_row_action( action_query, row_action_id::take_child );
                }
                track_content_right();
                if( !take_enabled ) {
                    ImGui::EndDisabled();
                    draw_wrapped_disabled_text( take_item != nullptr ? take_item->reason : "" );
                    track_content_right();
                }
                ImGui::Spacing();
                draw_move_combo();
            } else {
                const int top_row_index = row_of( rows, &it );
                if( top_row_index >= 0 ) {
                    const row_action_query action_query{
                        .subject = &it,
                        .parent = nullptr,
                        .source = rows[top_row_index].source,
                    };
                    g_inline_row_action_query = action_query;
                    g_inline_row_actions = row_action_items( row_action_offers( action_query ) );
                    const row_action_item *wield_item =
                        gear_row_action_item( g_inline_row_actions, row_action_id::wield );
                    const row_action_item *unwield_item =
                        gear_row_action_item( g_inline_row_actions, row_action_id::unwield );
                    const row_action_item *takeoff_item =
                        gear_row_action_item( g_inline_row_actions, row_action_id::takeoff );
                    const row_action_item *wear_item =
                        gear_row_action_item( g_inline_row_actions, row_action_id::wear );
                    const row_action_item *use_item =
                        gear_row_action_item( g_inline_row_actions, row_action_id::use );
                    const row_action_item *drop_item =
                        gear_row_action_item( g_inline_row_actions, row_action_id::drop );
                    const auto *change_side_item =
                        gear_row_action_item( g_inline_row_actions, row_action_id::change_side );
                    ImGui::Separator();

                    // Flow-wrap helper so action buttons never clip past the
                    // detail child's right edge at 1366x768 or 125% font scale.
                    const auto avail_row_w = detail_avail_w();
                    auto row_used_w = 0.0f;
                    const auto place_flow_button = [&]( float width ) {
                        if( row_used_w > 0.0f &&
                            row_used_w + detail_style.ItemSpacing.x + width <= avail_row_w ) {
                            ImGui::SameLine();
                            row_used_w += detail_style.ItemSpacing.x + width;
                        } else {
                            row_used_w = width;
                        }
                    };

                    if( wield_item != nullptr && wield_item->enabled ) {
                        const auto btn_w = fit_button_width( wield_item->label.c_str(), 90.0f );
                        place_flow_button( btn_w );
                        if( ImGui::Button( wield_item->label.c_str(), ImVec2( btn_w, 0.0f ) ) ) {
                            activate_row_action( action_query, wield_item->id );
                        }
                        track_content_right();
                    } else if( unwield_item != nullptr ) {
                        const auto btn_w = fit_button_width( unwield_item->label.c_str(), 150.0f );
                        place_flow_button( btn_w );
                        if( ImGui::Button( unwield_item->label.c_str(), ImVec2( btn_w, 0.0f ) ) ) {
                            activate_row_action( action_query, unwield_item->id );
                        }
                        track_content_right();
                    }
                    if( wield_item != nullptr && wield_item->enabled &&
                        takeoff_item != nullptr && takeoff_item->enabled ) {
                        const auto btn_w = fit_button_width( takeoff_item->label.c_str(), 150.0f );
                        place_flow_button( btn_w );
                        if( ImGui::Button( takeoff_item->label.c_str(), ImVec2( btn_w, 0.0f ) ) ) {
                            activate_row_action( action_query, takeoff_item->id );
                        }
                        track_content_right();
                    }
                    if( wear_item != nullptr && wear_item->enabled ) {
                        const auto btn_w = fit_button_width( wear_item->label.c_str(), 90.0f );
                        place_flow_button( btn_w );
                        if( ImGui::Button( wear_item->label.c_str(), ImVec2( btn_w, 0.0f ) ) ) {
                            activate_row_action( action_query, wear_item->id );
                        }
                        track_content_right();
                    }

                    ImGui::Spacing();
                    row_used_w = 0.0f;
                    const auto use_drawn = use_item != nullptr && use_item->enabled;
                    if( use_drawn ) {
                        const auto btn_w = fit_button_width( use_item->label.c_str(), 90.0f );
                        place_flow_button( btn_w );
                        if( ImGui::Button( use_item->label.c_str(), ImVec2( btn_w, 0.0f ) ) ) {
                            activate_row_action( action_query, use_item->id );
                        }
                        track_content_right();
                        if( ImGui::IsItemHovered() ) {
                            ImGui::SetTooltip( "暂让覆盖层给游戏原有使用界面，完成后自动恢复。" );
                        }
                    }
                    if( change_side_item != nullptr ) {
                        const auto btn_w = fit_button_width( change_side_item->label.c_str(), 90.0f );
                        place_flow_button( btn_w );
                        const auto change_side_enabled = change_side_item->enabled;
                        if( !change_side_enabled ) {
                            ImGui::BeginDisabled( true );
                        }
                        if( ImGui::Button( change_side_item->label.c_str(),
                                           ImVec2( btn_w, 0.0f ) ) ) {
                            activate_row_action( action_query, change_side_item->id );
                        }
                        g_inline_change_side_button_rect =
                            rect_from_imvec( ImGui::GetItemRectMin(), ImGui::GetItemRectMax() );
                        track_content_right();
                        if( !change_side_enabled ) {
                            ImGui::EndDisabled();
                            if( !context_menu_active() ) {
                                draw_disabled_action_tooltip( *change_side_item );
                            }
                        }
                    }
                    if( drop_item != nullptr && drop_item->enabled ) {
                        ImGui::Spacing();
                        draw_move_combo();
                        ImGui::Spacing();
                        if( g_confirm_drop == &it ) {
                            draw_wrapped_colored_text(
                                ImVec4( 0.95f, 0.45f, 0.35f, 1.0f ),
                                string_format( "危险丢弃：%s 已收藏或正在使用。",
                                               plain_name( it ) ) );
                            track_content_right();
                            row_used_w = 0.0f;
                            const auto confirm_w = fit_button_width( "确认丢下", 100.0f );
                            place_flow_button( confirm_w );
                            if( ImGui::Button( "确认丢下", ImVec2( confirm_w, 0.0f ) ) ) {
                                activate_row_action( action_query, drop_item->id );
                            }
                            track_content_right();
                            const auto cancel_w = fit_button_width( "取消", 80.0f );
                            place_flow_button( cancel_w );
                            if( ImGui::Button( "取消", ImVec2( cancel_w, 0.0f ) ) ) {
                                g_confirm_drop = nullptr;
                            }
                            track_content_right();
                        } else {
                            const auto drop_w = fit_button_width( drop_item->label.c_str(), 130.0f );
                            if( ImGui::Button( drop_item->label.c_str(),
                                               ImVec2( drop_w, 0.0f ) ) ) {
                                activate_row_action( action_query, drop_item->id );
                            }
                            track_content_right();
                            if( ImGui::IsItemHovered() ) {
                                ImGui::SetTooltip( "在当前位置丢下；面板保持打开，由游戏原有掉落动作结算。" );
                            }
                        }
                    }
                } else {
                    draw_wrapped_disabled_text( "（该物品已不在装备栏）" );
                    track_content_right();
                }
            }
            ImGui::Separator();
            const std::vector<item *> kids = contents_of( it );
            if( kids.empty() ) {
                draw_wrapped_disabled_text( "（这个物品不是容器，或容器为空）" );
                g_detail_layout_metrics.empty_hint_rect =
                    rect_from_imvec( ImGui::GetItemRectMin(), ImGui::GetItemRectMax() );
                track_content_right();
            } else {
                draw_wrapped_disabled_text( "容器内容（点击子物品可移动）" );
                track_content_right();
                for( item *kid : kids ) {
                    if( kid != nullptr ) {
                        draw_item_tree( *kid, &it );
                    }
                }
            }
        }
        g_detail_layout_metrics.detail_scroll_max_x = ImGui::GetScrollMaxX();
    }
    ImGui::EndChild();

    // Row right-click menu. One popup id serves every row: a right click
    // selects the row and opens the menu here, after the detail child, so its
    // geometry is not clipped. Every action entry comes from the same shared
    // row-action list the inline detail buttons read; "取消" is the trailing
    // entry.
    {
        g_context_menu_state = {};
        g_context_menu_state.pointer = {
            .x0 = g_context_menu_pos.x, .y0 = g_context_menu_pos.y,
            .x1 = g_context_menu_pos.x, .y1 = g_context_menu_pos.y,
        };
        const char *row_menu_id = "##gear_row_context";
        const bool opened_now = g_context_menu_requested;
        if( opened_now ) {
            g_context_menu_requested = false;
            ImGui::OpenPopup( row_menu_id );
        }
        if( opened_now || g_context_menu_open || g_context_menu_close_requested ) {
            const row_action_query menu_query = row_action_query_now();
            const std::vector<row_action_item> menu_items =
                context_menu_row_actions( menu_query );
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
            const char *cancel_label = _( "取消" );
            const ImGuiStyle &menu_style = ImGui::GetStyle();
            float text_width = ImGui::CalcTextSize( cancel_label ).x;
            for( const row_action_item &item : menu_items ) {
                text_width = std::max( text_width,
                                       ImGui::CalcTextSize( item.label.c_str() ).x );
            }
            // Conservative estimate used only for clamping: the popup still
            // auto-sizes itself, and the extra padding keeps the whole window
            // inside the display on both bottom and right edges.
            const ImVec2 estimate(
                text_width + menu_style.FramePadding.x * 2.0f +
                menu_style.WindowPadding.x * 2.0f + 64.0f,
                ( static_cast<float>( menu_items.size() ) + 1.0f ) *
                ( ImGui::GetTextLineHeightWithSpacing() + 4.0f ) +
                menu_style.WindowPadding.y * 2.0f + 32.0f );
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
                g_context_menu_state.window = {
                    .x0 = win_pos.x, .y0 = win_pos.y,
                    .x1 = win_pos.x + win_size.x, .y1 = win_pos.y + win_size.y,
                };
                if( g_context_menu_cursor < 0 ||
                    g_context_menu_cursor > static_cast<int>( menu_items.size() ) ) {
                    g_context_menu_cursor = context_menu_first_enabled( menu_items );
                }
                bool close_requested = g_context_menu_close_requested;
                for( std::size_t index = 0; index < menu_items.size(); ++index ) {
                    const row_action_item &item = menu_items[index];
                    ImGui::BeginDisabled( !item.enabled );
                    const bool chosen = ImGui::MenuItem( item.label.c_str() );
                    ImGui::EndDisabled();
                    draw_disabled_action_tooltip( item );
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
    // closes it and neither touches the selected slot nor the list scroll.
    const std::string help_title = std::string( _( "键位表" ) ) + "##gear";
    if( g_help_requested ) {
        ImGui::OpenPopup( help_title.c_str() );
        g_help_requested = false;
    }
    // Sized and centred from the live draw space every frame, like the item and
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
        ImGui::TextDisabled( "%s", _( "键位表 · Esc 关闭，不离开装备面板" ) );
        const std::pair<key_group, const char *> groups[] = {
            { key_group::nav, _( "导航" ) },
            { key_group::row_action, _( "行动作" ) },
            { key_group::panel, _( "面板" ) },
        };
        if( ImGui::BeginChild( "##gear_keytable",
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
        ImGui::TextDisabled( "%s", _( "关闭后选中槽位与滚动位置保持不变。" ) );
        // The table's last row: not a key, a button that opens the legacy global
        // keybindings screen. Tab reaches it and Enter/Space or a click
        // activates it like any other ImGui button.
        const key_entry footer = key_table_all_bindings();
        const std::string footer_button =
            std::string( footer.action ) + "##gear_all_bindings";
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
    const keybar_context key_context = keybar_context_from_rows( rows, g_help_shown );
    g_keybar_shown.clear();
    if( keybar_visible ) {
        g_keybar_shown = keybar_text( key_context );
        ImGui::Separator();
        ImGui::TextWrapped( "%s", g_keybar_shown.c_str() );
    }

    ImGui::End();
}

} // namespace gear
} // namespace ui2

#endif // TILES
