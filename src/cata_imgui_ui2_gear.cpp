#include "cata_imgui_ui2_gear.h"
#include "cata_imgui_ui2_shell.h"

#if defined( TILES )

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include <imgui.h>

#include "avatar.h"
#include "avatar_action.h"
#include "cata_imgui.h"
#include "character.h"
#include "inventory.h"
#include "item.h"
#include "item_contents.h"
#include "options.h"
#include "units.h"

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

auto contents_of( item &it ) -> std::vector<item *>
{
    return it.contents.all_items_top();
}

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
    const std::string raw = it.tname();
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
}

bool has_deferred_action()
{
    return g_pending.kind != pending_kind::none;
}

bool take_deferred_action()
{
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
}

void draw()
{
    if( !g_open ) {
        return;
    }

    const std::vector<gear_row> rows = build_rows();
    if( g_selected == nullptr && !rows.empty() ) {
        g_selected = rows.front().ptr;
        g_selected_parent = nullptr;
    }
    if( g_confirm_drop != nullptr && g_selected != g_confirm_drop ) {
        g_confirm_drop = nullptr;
    }

    ImGui::SetNextWindowPos( ImVec2( 980.0f, 110.0f ), ImGuiCond_FirstUseEver );
    ImGui::SetNextWindowSize( ImVec2( 520.0f, 600.0f ), ImGuiCond_FirstUseEver );
    if( !ImGui::Begin( "装备与容器", &g_open ) ) {
        ImGui::End();
        return;
    }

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
    ImGui::TextDisabled( "持握 %d ｜ 穿戴 %d ｜ 背包 %d ｜ 点击选择，拖到容器可移入",
                         wielded_count, worn_count, backpack_count );
    if( !g_notice.empty() ) {
        ImGui::TextColored( g_notice_error ? ImVec4( 0.95f, 0.45f, 0.35f, 1.0f )
                            : ImVec4( 0.55f, 0.85f, 0.55f, 1.0f ),
                            "%s", g_notice.c_str() );
    }
    ImGui::Separator();

    const float inner_height = ImGui::GetContentRegionAvail().y;
    if( ImGui::BeginChild( "gear_list", ImVec2( 220.0f, inner_height ), true ) ) {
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
            if( ImGui::Selectable( label, g_selected == row.ptr ) ) {
                g_selected = row.ptr;
                g_selected_parent = nullptr;
            }
            draw_drag_source( *row.ptr, nullptr );
            accept_container_drop( *row.ptr );
            ImGui::SameLine();
            const std::size_t kids = contents_of( *row.ptr ).size();
            ImGui::TextDisabled( kids == 0 ? "空" : "%zu 件", kids );
        }
    }
    ImGui::EndChild();

    ImGui::SameLine();
    if( ImGui::BeginChild( "gear_detail", ImVec2( 0.0f, inner_height ), true ) ) {
        if( g_selected == nullptr ) {
            ImGui::Dummy( ImVec2( 0.0f, 40.0f ) );
            ImGui::TextDisabled( "先选中左侧装备。" );
        } else {
            item &it = *g_selected;
            ImGui::TextUnformatted( plain_name( it ).c_str() );
            ImGui::TextDisabled( "重量 %.2f kg ｜ 体积 %.2f L ｜ 内容 %zu 件",
                                 units::to_gram( it.weight() ) / 1000.0,
                                 units::to_milliliter( it.volume() ) / 1000.0,
                                 contents_of( it ).size() );
            auto draw_move_combo = [&]() {
                ImGui::SetNextItemWidth( 240.0f );
                if( ImGui::BeginCombo( "移入容器", "选择目标容器（含嵌套）" ) ) {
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
            };
            if( g_selected_parent != nullptr ) {
                ImGui::TextDisabled( "位于：%s", plain_name( *g_selected_parent ).c_str() );
                ImGui::Separator();
                if( it.made_of( LIQUID ) ) {
                    ImGui::BeginDisabled();
                }
                if( ImGui::Button( "取出到背包", ImVec2( 130.0f, 0.0f ) ) ) {
                    g_pending = { pending_kind::take_child, &it, g_selected_parent, nullptr };
                }
                if( it.made_of( LIQUID ) ) {
                    ImGui::EndDisabled();
                    ImGui::TextDisabled( "液体需倒入合适容器，不能直接取出到背包。" );
                } else {
                    ImGui::SameLine();
                }
                draw_move_combo();
            } else {
                const int top_row_index = row_of( rows, &it );
                if( top_row_index >= 0 ) {
                    const std::string slot = rows[top_row_index].slot;
                    const bool wielded = slot == "持握";
                    ImGui::Separator();
                    if( wielded ) {
                        if( ImGui::Button( "收起（放回背包）", ImVec2( 170.0f, 0.0f ) ) ) {
                            g_pending = { pending_kind::unwield, &it, nullptr, nullptr };
                        }
                    } else {
                        if( ImGui::Button( "持握", ImVec2( 90.0f, 0.0f ) ) ) {
                            g_pending = { pending_kind::wield, &it, nullptr, nullptr };
                        }
                        ImGui::SameLine();
                        if( slot == "穿戴" ) {
                            if( ImGui::Button( "卸下（放回背包）", ImVec2( 170.0f, 0.0f ) ) ) {
                                g_pending = { pending_kind::takeoff, &it, nullptr, nullptr };
                            }
                        }
                    }
                    if( it.is_armor() && slot != "穿戴" ) {
                        if( wielded ) {
                            ImGui::SameLine();
                        }
                        if( ImGui::Button( "穿上", ImVec2( 90.0f, 0.0f ) ) ) {
                            g_pending = { pending_kind::wear, &it, nullptr, nullptr };
                        }
                    }
                    ImGui::Spacing();
                    if( ImGui::Button( "使用", ImVec2( 90.0f, 0.0f ) ) ) {
                        g_pending = { pending_kind::use, &it, nullptr, nullptr };
                    }
                    if( ImGui::IsItemHovered() ) {
                        ImGui::SetTooltip( "暂让覆盖层给游戏原有使用界面，完成后自动恢复。" );
                    }
                    if( slot == "背包" ) {
                        draw_move_combo();
                        ImGui::Spacing();
                        if( g_confirm_drop == &it ) {
                            ImGui::TextColored( ImVec4( 0.95f, 0.45f, 0.35f, 1.0f ),
                                                "危险丢弃：%s 已收藏或正在使用。", plain_name( it ).c_str() );
                            if( ImGui::Button( "确认丢下", ImVec2( 100.0f, 0.0f ) ) ) {
                                g_pending = { pending_kind::drop, &it, nullptr, nullptr };
                                g_confirm_drop = nullptr;
                            }
                            ImGui::SameLine();
                            if( ImGui::Button( "取消", ImVec2( 80.0f, 0.0f ) ) ) {
                                g_confirm_drop = nullptr;
                            }
                        } else if( ImGui::Button( "丢下到地面", ImVec2( 130.0f, 0.0f ) ) ) {
                            if( it.is_favorite || it.is_active() ) {
                                g_confirm_drop = &it;
                            } else {
                                g_pending = { pending_kind::drop, &it, nullptr, nullptr };
                            }
                        }
                        if( ImGui::IsItemHovered() ) {
                            ImGui::SetTooltip( "在当前位置丢下；面板保持打开，由游戏原有掉落动作结算。" );
                        }
                    }
                } else {
                    ImGui::TextDisabled( "（该物品已不在装备栏）" );
                }
            }
            ImGui::Separator();
            const std::vector<item *> kids = contents_of( it );
            if( kids.empty() ) {
                ImGui::TextDisabled( "（这个物品不是容器，或容器为空）" );
            } else {
                ImGui::TextDisabled( "容器内容（点击子物品可移动）" );
                for( item *kid : kids ) {
                    if( kid != nullptr ) {
                        draw_item_tree( *kid, &it );
                    }
                }
            }
        }
    }
    ImGui::EndChild();

    ImGui::End();
}

} // namespace gear
} // namespace ui2

#endif // TILES
