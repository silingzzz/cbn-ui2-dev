#include "slash_inventory.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "aim_action.h"
#include "avatar.h"
#include "cata_imgui_ui2_gear.h"
#include "cata_imgui_ui2_list.h"
#include "calendar.h"
#include "character.h"
#include "enums.h"
#include "flag.h"
#include "game_constants.h"
#include "inventory.h"
#include "item.h"
#include "item_category.h"
#include "item_contents.h"
#include "map/map.h"
#include "output.h"
#include "translations.h"
#include "vehicle/vehicle.h"
#include "vehicle/vpart_position.h"

namespace
{

/// Where one stack physically lives. AIM_ALL merges stacks from up to nine
/// tiles, so every stack keeps its own origin instead of sharing the pane's
/// single source.
struct stack_origin {
    slash_source_kind kind = slash_source_kind::inventory;
    tripoint_bub_ms pos = tripoint_bub_ms::zero();
    vehicle *veh = nullptr;
    int vstor = -1;
    /// Container the stack lives in, for slash_source_kind::container.
    item *container = nullptr;
    /// Display tree position for a container source: 0 for direct contents,
    /// >0 for rows inside a nested container, and the flat stack index of the
    /// enclosing container row (-1 at the root).
    int depth = 0;
    int parent_row = -1;
    /// Shown in the AIM_ALL list so an aggregated row still says which tile it
    /// comes from. Empty for single-location panes.
    std::string label;
};

struct source_view {
    slash_source_kind kind = slash_source_kind::inventory;
    bool available = false;
    std::string problem;
    std::vector<std::vector<item *>> stacks;
    /// Parallel to `stacks`; tells the move loop where each stack lives.
    std::vector<stack_origin> origins;
    location_inventory *inv = nullptr;
    map *here = nullptr;
    tripoint_bub_ms pos = tripoint_bub_ms::zero();
    vehicle *veh = nullptr;
    int vstor = -1;
    item *container = nullptr;
};

/// Inputs for one vehicle cargo bay. An options struct because the call sites
/// pass four related values (repo rule: more than three parameters).
struct vehicle_stack_options {
    vehicle *veh = nullptr;
    int vstor = -1;
    tripoint_bub_ms pos = tripoint_bub_ms::zero();
    std::string label;
};

auto is_vehicle_source( slash_source_kind kind ) -> bool
{
    return kind == slash_source_kind::vehicle || kind == slash_source_kind::dragged_vehicle;
}

auto plain_name( const item &it ) -> std::string
{
    return remove_color_tags( it.tname() );
}

auto container_root_shell( const item &it ) -> std::string
{
    char buf[256];
    std::snprintf( buf, sizeof( buf ), "%s|%d|%d", it.typeId().str().c_str(),
                   to_turn<int>( it.birthday() ), it.damage() );
    return buf;
}

struct carried_root {
    slash_container_root source = slash_container_root::backpack;
    item *ptr = nullptr;
    std::string slot;
    int index = -1;
};

auto carried_roots( Character &who ) -> std::vector<carried_root>
{
    std::vector<carried_root> out;
    const std::vector<item *> wielded = who.wielded_items();
    for( std::size_t i = 0; i < wielded.size(); ++i ) {
        if( wielded[i] != nullptr ) {
            out.push_back( { .source = slash_container_root::wielded, .ptr = wielded[i],
                             .slot = "持握", .index = static_cast<int>( i ) } );
        }
    }
    const std::vector<item *> &worn = who.worn.as_vector();
    for( std::size_t i = 0; i < worn.size(); ++i ) {
        if( worn[i] != nullptr ) {
            out.push_back( { .source = slash_container_root::worn, .ptr = worn[i],
                             .slot = "穿戴", .index = static_cast<int>( i ) } );
        }
    }
    const location_inventory &inv = who.get_inv();
    for( int i = 0; i < static_cast<int>( inv.size() ); ++i ) {
        const std::vector<item *> &stack = inv.const_stack( i );
        if( !stack.empty() && stack.front() != nullptr ) {
            out.push_back( { .source = slash_container_root::backpack, .ptr = stack.front(),
                             .slot = "背包", .index = i } );
        }
    }
    return out;
}

/// Collect the path to one reachable item as parallel index and instance
/// chains. The caller seeds `nodes` with the root; this appends exactly one
/// item per hop, so `nodes[i]` is the child named by `trail[i - 1]`. Both
/// vectors are back at their seed state on failure.
auto find_nested_chain( item &node, item *needle, std::vector<int> &trail,
                        std::vector<item *> &nodes ) -> bool
{
    if( &node == needle ) {
        return true;
    }
    const std::vector<item *> kids = node.contents.all_items_top();
    for( std::size_t i = 0; i < kids.size(); ++i ) {
        if( kids[i] == nullptr ) {
            continue;
        }
        trail.push_back( static_cast<int>( i ) );
        nodes.push_back( kids[i] );
        if( find_nested_chain( *kids[i], needle, trail, nodes ) ) {
            return true;
        }
        nodes.pop_back();
        trail.pop_back();
    }
    return false;
}

/// The root must still be the exact captured instance. Shell alone is not
/// enough: two same-type roots can share it, and guessing would move items to
/// the wrong container.
auto match_root( Character &who, const slash_container_ref &ref ) -> item *
{
    if( ref.root_ptr == nullptr ) {
        return nullptr;
    }
    for( const carried_root &root : carried_roots( who ) ) {
        if( root.ptr != ref.root_ptr ) {
            continue;
        }
        if( root.source != ref.root || root.ptr->typeId() != ref.root_type ||
            container_root_shell( *root.ptr ) != ref.root_shell ) {
            return nullptr;
        }
        return root.ptr;
    }
    return nullptr;
}

/// Walk the captured chain, requiring index, exact address, type and shell at
/// every level. A shifted sibling fails here instead of being accepted.
auto resolve_chain( item *root, const slash_container_ref &ref ) -> item *
{
    item *cur = root;
    for( const slash_container_level &level : ref.chain ) {
        if( cur == nullptr ) {
            return nullptr;
        }
        const std::vector<item *> kids = cur->contents.all_items_top();
        if( level.index < 0 || level.index >= static_cast<int>( kids.size() ) ) {
            return nullptr;
        }
        item *at = kids[static_cast<std::size_t>( level.index )];
        if( at == nullptr || at != level.ptr || at->typeId() != level.type ||
            container_root_shell( *at ) != level.shell ) {
            return nullptr;
        }
        cur = at;
    }
    return cur;
}

auto ref_display_path( const carried_root &root, const std::vector<int> &trail,
                       const std::vector<item *> &nodes ) -> std::string
{
    std::string path = root.slot + "[" + std::to_string( root.index ) + "] " +
                       plain_name( *root.ptr );
    for( std::size_t i = 1; i < nodes.size(); ++i ) {
        path += " / " + std::to_string( trail[i - 1] ) + ":" + plain_name( *nodes[i] );
    }
    return path;
}

void append_group( std::vector<std::vector<item *>> &stacks, item *it )
{
    if( it == nullptr ) {
        return;
    }
    for( std::vector<item *> &group : stacks ) {
        if( !group.empty() && group.front() != nullptr &&
            group.front()->display_stacked_with( *it ) ) {
            group.push_back( it );
            return;
        }
    }
    stacks.push_back( { it } );
}

auto is_container_item( const item &it ) -> bool
{
    return it.is_container() || it.get_storage() > 0_ml;
}

auto has_nested_contents( const item &it ) -> bool
{
    return is_container_item( it ) && !it.contents.all_items_top().empty();
}

struct container_walk_options {
    source_view &view;
    item &container;
    int depth = 0;
    int parent_row = -1;
};

/// Append one container's contents depth-first. A nested container is its own
/// parent row (never stacked with another container that has contents), and
/// its contents become child rows whose origin names the immediate container.
void add_container_stacks( const container_walk_options &opts )
{
    std::vector<std::vector<item *>> local;
    for( item *it : opts.container.contents.all_items_top() ) {
        if( it == nullptr ) {
            continue;
        }
        if( has_nested_contents( *it ) ) {
            local.push_back( { it } );
        } else {
            append_group( local, it );
        }
    }
    for( std::vector<item *> &group : local ) {
        item *front = group.empty() ? nullptr : group.front();
        const int row_index = static_cast<int>( opts.view.stacks.size() );
        opts.view.stacks.push_back( std::move( group ) );
        opts.view.origins.push_back( { .kind = slash_source_kind::container,
                                       .container = &opts.container, .depth = opts.depth,
                                       .parent_row = opts.parent_row } );
        if( front != nullptr && has_nested_contents( *front ) ) {
            add_container_stacks( { .view = opts.view, .container = *front,
                                    .depth = opts.depth + 1, .parent_row = row_index } );
        }
    }
}

/// Append the ground stacks of one tile. Groups never merge across tiles (each
/// call starts with its own local list), so a later move always knows which
/// tile to detach from.
auto add_ground_stacks( source_view &view, const tripoint_bub_ms &pos,
                        const std::string &label ) -> void
{
    std::vector<std::vector<item *>> local;
    for( item *it : view.here->i_at( pos ) ) {
        append_group( local, it );
    }
    for( std::vector<item *> &group : local ) {
        view.stacks.push_back( std::move( group ) );
        view.origins.push_back( { .kind = slash_source_kind::ground, .pos = pos, .label = label } );
    }
}

/// Append one vehicle cargo's stacks, tagged with the tile they were found on.
auto add_vehicle_stacks( source_view &view, const vehicle_stack_options &opts ) -> void
{
    std::vector<std::vector<item *>> local;
    for( item *it : opts.veh->get_items( opts.vstor ) ) {
        append_group( local, it );
    }
    for( std::vector<item *> &group : local ) {
        view.stacks.push_back( std::move( group ) );
        view.origins.push_back( { .kind = slash_source_kind::vehicle, .pos = opts.pos,
                                  .veh = opts.veh, .vstor = opts.vstor, .label = opts.label } );
    }
}

/// AIM_ALL: the nine tiles under and around the avatar, ground plus vehicle
/// cargo, mirroring the native "Surrounding area" source.
auto add_all_around_stacks( source_view &view, Character &who ) -> void
{
    for( const aim_move_target &target : aim_move_targets() ) {
        const tripoint_bub_ms pos = who.bub_pos() + target.offset;
        add_ground_stacks( view, pos, target.label );
        if( const std::optional<vpart_reference> vp =
                view.here->veh_at( pos ).part_with_feature( "CARGO", false ) ) {
            add_vehicle_stacks( view, { .veh = &vp->vehicle(),
                                        .vstor = static_cast<int>( vp->part_index() ),
                                        .pos = pos,
                                        .label = std::string( target.label ) + " 货舱" } );
        }
    }
}

auto resolve_source( Character &who, const slash_source &source ) -> source_view
{
    source_view view;
    view.kind = source.kind;
    map &here = get_map();
    switch( source.kind ) {
        case slash_source_kind::inventory:
            view.available = true;
            view.inv = &who.get_inv();
            view.stacks.reserve( view.inv->size() );
            view.origins.reserve( view.inv->size() );
            for( int i = 0; i < static_cast<int>( view.inv->size() ); ++i ) {
                const std::vector<item *> &stack = view.inv->const_stack( i );
                if( !stack.empty() && stack.front() != nullptr ) {
                    view.stacks.push_back( stack );
                    view.origins.push_back( { .kind = slash_source_kind::inventory } );
                }
            }
            break;
        case slash_source_kind::ground:
            view.available = true;
            view.here = &here;
            view.pos = who.bub_pos() + source.offset;
            add_ground_stacks( view, view.pos, {} );
            break;
        case slash_source_kind::vehicle: {
            view.here = &here;
            view.pos = who.bub_pos() + source.offset;
            const std::optional<vpart_reference> vp =
                here.veh_at( view.pos ).part_with_feature( "CARGO", false );
            if( !vp ) {
                view.problem = "此格没有载具货舱";
                break;
            }
            view.veh = &vp->vehicle();
            view.vstor = vp->part_index();
            view.available = true;
            add_vehicle_stacks( view, { .veh = view.veh, .vstor = view.vstor, .pos = view.pos } );
            break;
        }
        case slash_source_kind::all_around:
            view.available = true;
            view.here = &here;
            view.pos = who.bub_pos();
            add_all_around_stacks( view, who );
            break;
        case slash_source_kind::container: {
            view.container = slash_resolve_container( who, source.container );
            if( view.container == nullptr ) {
                view.problem = "容器已失效或无法唯一确定，请重新选择";
                break;
            }
            view.available = true;
            add_container_stacks( { .view = view, .container = *view.container } );
            break;
        }
        case slash_source_kind::dragged_vehicle: {
            view.here = &here;
            if( get_avatar().get_grab_type() != OBJECT_VEHICLE ) {
                // Keep the native wording so the two screens describe the same
                // state, and leave the pane with no rows and no way to execute.
                view.problem = _( "Not dragging any vehicle!" );
                break;
            }
            // The dragged offset is dynamic, so read it instead of the static
            // per-pane offset (same as advanced_inv_area::init()).
            view.pos = who.bub_pos() + who.grab_point;
            const std::optional<vpart_reference> vp =
                here.veh_at( view.pos ).part_with_feature( "CARGO", false );
            if( !vp ) {
                view.problem = _( "No dragged vehicle!" );
                break;
            }
            view.veh = &vp->vehicle();
            view.vstor = vp->part_index();
            view.available = true;
            add_vehicle_stacks( view, { .veh = view.veh, .vstor = view.vstor, .pos = view.pos } );
            break;
        }
    }
    return view;
}

auto to_kg( units::mass m ) -> double
{
    return static_cast<double>( units::to_gram( m ) ) / 1000.0;
}

auto to_l( units::volume v ) -> double
{
    return static_cast<double>( units::to_milliliter( v ) ) / 1000.0;
}

auto make_row( const std::vector<item *> &group, int stack_index,
               const std::string &origin_label ) -> slash_row
{
    slash_row row;
    row.stack_index = stack_index;
    row.origin_label = origin_label;
    if( group.empty() || group.front() == nullptr ) {
        return row;
    }
    const item &first = *group.front();
    row.name = first.tname();
    row.category_id = first.get_category_id();
    row.category_name = first.get_category().name();
    row.type_id = first.typeId();
    row.by_charges = first.count_by_charges();
    row.color = first.color_in_inventory();

    units::mass weight = 0_gram;
    units::volume volume = 0_ml;
    for( const item *it : group ) {
        if( it == nullptr ) {
            continue;
        }
        weight += it->weight();
        volume += it->volume();
    }
    row.weight = weight;
    row.volume = volume;
    row.count = row.by_charges ? first.charges : static_cast<int>( group.size() );
    return row;
}

auto snapshot_from_view( const source_view &view ) -> slash_snapshot
{
    slash_snapshot snap;
    snap.available = view.available;
    snap.problem = view.problem;
    if( !view.available ) {
        return snap;
    }
    snap.rows.reserve( view.stacks.size() );
    // Stack index -> snapshot row index so a child can name its parent row.
    std::vector<int> row_of_stack( view.stacks.size(), -1 );
    for( std::size_t i = 0; i < view.stacks.size(); ++i ) {
        const std::string &origin_label = i < view.origins.size() ? view.origins[i].label : "";
        slash_row row = make_row( view.stacks[i], static_cast<int>( i ), origin_label );
        if( row.count <= 0 ) {
            continue;
        }
        if( i < view.origins.size() ) {
            row.depth = view.origins[i].depth;
            const int parent = view.origins[i].parent_row;
            if( parent >= 0 && parent < static_cast<int>( row_of_stack.size() ) ) {
                row.parent_index = row_of_stack[static_cast<std::size_t>( parent )];
            }
        }
        row_of_stack[i] = static_cast<int>( snap.rows.size() );
        // Nested rows are a breakdown of their parent container row, whose
        // weight/volume already includes its contents. Count only the roots so
        // totals never double count a nested container's contents.
        if( row.depth == 0 ) {
            snap.total_weight += row.weight;
            snap.total_volume += row.volume;
        }
        snap.rows.push_back( row );
    }
    return snap;
}

auto lower_ascii( const std::string &text ) -> std::string
{
    std::string out = text;
    for( char &c : out ) {
        const unsigned char uc = static_cast<unsigned char>( c );
        if( uc < 128 ) {
            c = static_cast<char>( std::tolower( uc ) );
        }
    }
    return out;
}

auto detach_from( const source_view &source, const stack_origin &origin, item *it )
-> detached_ptr<item>
{
    switch( origin.kind ) {
        case slash_source_kind::inventory:
            return source.inv->remove_item( it );
        case slash_source_kind::ground:
            return source.here->i_rem( origin.pos, it );
        case slash_source_kind::vehicle:
            return origin.veh->remove_item( origin.vstor, it );
        case slash_source_kind::container:
            return it->detach();
        default:
            break;
    }
    return detached_ptr<item>();
}

/// Insert one detached item into the destination source. Returns the item when
/// the destination refuses it; the caller must put that leftover back where it
/// came from instead of dropping it into the player's backpack.
auto deliver( Character &who, const source_view &dest, detached_ptr<item> piece )
-> detached_ptr<item>
{
    switch( dest.kind ) {
        case slash_source_kind::inventory:
            // The inventory always accepts the item; no fallback is involved.
            who.i_add( std::move( piece ) );
            return detached_ptr<item>();
        case slash_source_kind::ground:
            return dest.here->add_item_or_charges( dest.pos, std::move( piece ) );
        case slash_source_kind::vehicle:
        case slash_source_kind::dragged_vehicle:
            return dest.veh->add_item( dest.vstor, std::move( piece ) );
        case slash_source_kind::container:
            if( dest.container == nullptr ) {
                break;
            }
            if( !ui2::gear::container_rejection( *dest.container, *piece.get() ).empty() ) {
                return std::move( piece );
            }
            dest.container->contents.insert_item( std::move( piece ) );
            return detached_ptr<item>();
        case slash_source_kind::all_around:
            // AIM_ALL is only a source view; the move loop refuses it earlier.
            break;
    }
    return std::move( piece );
}

/// Put a refused item back into the source it was detached from. Returns the
/// leftover only when even the original source cannot hold it any more.
auto restore_to_source( const source_view &source, const stack_origin &origin,
                        detached_ptr<item> piece ) -> detached_ptr<item>
{
    switch( origin.kind ) {
        case slash_source_kind::inventory:
            source.inv->add_item( std::move( piece ), false );
            return detached_ptr<item>();
        case slash_source_kind::ground:
            return source.here->add_item_or_charges( origin.pos, std::move( piece ), false );
        case slash_source_kind::vehicle:
            return origin.veh->add_item( origin.vstor, std::move( piece ) );
        case slash_source_kind::container:
            if( origin.container != nullptr ) {
                origin.container->contents.insert_item( std::move( piece ) );
                return detached_ptr<item>();
            }
            break;
        default:
            break;
    }
    return std::move( piece );
}

auto same_container_level( const slash_container_level &a, const slash_container_level &b ) -> bool
{
    return a.index == b.index && a.ptr == b.ptr && a.type == b.type && a.shell == b.shell;
}

auto same_container_ref( const slash_container_ref &a, const slash_container_ref &b ) -> bool
{
    return a.root == b.root && a.root_type == b.root_type && a.root_shell == b.root_shell &&
           a.root_ptr == b.root_ptr && a.chain.size() == b.chain.size() &&
           std::equal( a.chain.begin(), a.chain.end(), b.chain.begin(), same_container_level ) &&
           a.container_type == b.container_type;
}

auto same_endpoint( const slash_source &a, const slash_source &b ) -> bool
{
    if( a.kind != b.kind ) {
        return false;
    }
    switch( a.kind ) {
        case slash_source_kind::inventory:
        case slash_source_kind::all_around:
        case slash_source_kind::dragged_vehicle:
            return true;
        case slash_source_kind::container:
            return same_container_ref( a.container, b.container );
        case slash_source_kind::ground:
        case slash_source_kind::vehicle:
            return a.offset == b.offset;
    }
    return false;
}

auto destination_rejection( Character &who, const source_view &dest, units::mass weight,
                            units::volume volume, int item_count, std::string &why )
-> slash_move_status
{
    switch( dest.kind ) {
        case slash_source_kind::inventory:
            if( !who.can_pick_weight( weight, true ) ) {
                char msg[192];
                std::snprintf( msg, sizeof( msg ),
                               "超出负重上限（本批 %.2f kg，已负 %.2f / %.2f kg）",
                               to_kg( weight ), to_kg( who.weight_carried() ),
                               to_kg( who.weight_capacity() ) );
                why = msg;
                return slash_move_status::overweight;
            }
            if( !who.can_pick_volume( volume ) ) {
                char msg[192];
                std::snprintf( msg, sizeof( msg ),
                               "超出体积上限（本批 %.2f L，已装 %.2f / %.2f L）",
                               to_l( volume ), to_l( who.volume_carried() ),
                               to_l( who.volume_capacity() ) );
                why = msg;
                return slash_move_status::overvolume;
            }
            return slash_move_status::ok;
        case slash_source_kind::ground:
            if( dest.here->has_flag( "DESTROY_ITEM", dest.pos ) ) {
                why = "此格会销毁物品";
                return slash_move_status::no_drop;
            }
            if( !dest.here->can_put_items( dest.pos ) ) {
                why = "此格不能放物品";
                return slash_move_status::no_space;
            }
            if( dest.here->free_volume( dest.pos ) < volume ) {
                why = "地面空间不足";
                return slash_move_status::no_space;
            }
            if( static_cast<int>( dest.here->i_at( dest.pos ).size() ) + item_count >
                MAX_ITEM_IN_SQUARE ) {
                why = "地面物品数量已满";
                return slash_move_status::no_space;
            }
            return slash_move_status::ok;
        case slash_source_kind::vehicle:
        case slash_source_kind::dragged_vehicle:
            if( dest.veh->free_volume( dest.vstor ) < volume ) {
                why = "载具货舱空间不足";
                return slash_move_status::no_space;
            }
            if( static_cast<int>( dest.veh->get_items( dest.vstor ).size() ) + item_count >
                MAX_ITEM_IN_VEHICLE_STORAGE ) {
                why = "载具货舱物品数量已满";
                return slash_move_status::no_space;
            }
            return slash_move_status::ok;
        case slash_source_kind::container:
            // Every item is checked against the container's own rules in the
            // move loop, so a batch cannot pass a per-item capacity check here.
            return slash_move_status::ok;
        case slash_source_kind::all_around:
            break;
    }
    why = "目标不可用";
    return slash_move_status::not_available;
}

} // namespace

auto slash_row_key( const slash_row &row ) -> std::string
{
    return row.category_id + "|" + row.type_id.str() + "|" +
           std::to_string( row.stack_index );
}

auto slash_sort_key( const slash_row &row ) -> ui2::list::sort_key
{
    return { .category = row.category_name, .name = row.name,
             .weight = row.weight, .volume = row.volume, .count = row.count };
}

auto slash_container_ref_of( Character &who, item &container )
-> std::optional<slash_container_ref>
{
    for( const carried_root &root : carried_roots( who ) ) {
        if( root.ptr == nullptr ) {
            continue;
        }
        std::vector<int> trail;
        // Seed with the root so nodes[i] pairs with trail[i - 1] at every depth.
        std::vector<item *> nodes{ root.ptr };
        if( !find_nested_chain( *root.ptr, &container, trail, nodes ) ) {
            continue;
        }
        slash_container_ref ref;
        ref.root = root.source;
        ref.root_type = root.ptr->typeId();
        ref.root_shell = container_root_shell( *root.ptr );
        ref.root_ptr = root.ptr;
        for( std::size_t i = 1; i < nodes.size(); ++i ) {
            ref.chain.push_back( { .index = trail[i - 1], .ptr = nodes[i],
                                   .type = nodes[i]->typeId(),
                                   .shell = container_root_shell( *nodes[i] ) } );
        }
        ref.container_type = container.typeId();
        ref.path = ref_display_path( root, trail, nodes );
        return ref;
    }
    return std::nullopt;
}

auto slash_resolve_container( Character &who, const slash_container_ref &ref ) -> item *
{
    item *root = match_root( who, ref );
    if( root == nullptr ) {
        return nullptr;
    }
    item *container = resolve_chain( root, ref );
    if( container == nullptr || container->typeId() != ref.container_type ) {
        return nullptr;
    }
    return container;
}

auto slash_same_container( const slash_container_ref &a, const slash_container_ref &b ) -> bool
{
    return same_container_ref( a, b );
}

auto slash_source_label( const slash_source &source ) -> std::string
{
    switch( source.kind ) {
        case slash_source_kind::inventory:
            return "背包";
        case slash_source_kind::ground:
            return "地面";
        case slash_source_kind::vehicle:
            return "载具货舱";
        case slash_source_kind::all_around:
            return "全部周围";
        case slash_source_kind::dragged_vehicle:
            return "Grabbed Vehicle（GR）";
        case slash_source_kind::container:
            return "容器";
    }
    return "未知";
}

auto build_slash_snapshot( Character &who, const slash_source &source ) -> slash_snapshot
{
    slash_snapshot snap = snapshot_from_view( resolve_source( who, source ) );
    snap.label = slash_source_label( source );
    return snap;
}

auto slash_row_matches( const slash_row &row, const std::string &needle ) -> bool
{
    if( needle.empty() ) {
        return true;
    }
    return lower_ascii( row.name ).find( lower_ascii( needle ) ) != std::string::npos;
}

auto slash_move_rows( Character &who, const slash_source &from, const slash_source &to,
                      const std::vector<slash_move_request> &requests ) -> slash_move_report
{
    slash_move_report report;
    if( requests.empty() ) {
        report.status = slash_move_status::no_selection;
        report.message = "没有勾选任何物品";
        return report;
    }
    if( same_endpoint( from, to ) ) {
        report.status = slash_move_status::same_source;
        report.message = "两栏指向同一个位置";
        return report;
    }
    if( to.kind == slash_source_kind::all_around ) {
        // AIM_ALL is an aggregate view, not a storage location: the native
        // screen asks for a concrete destination instead, so this pane does too.
        report.status = slash_move_status::not_available;
        report.message = "「全部周围」只能作为来源，请在对侧选一个具体位置";
        return report;
    }

    const source_view from_view = resolve_source( who, from );
    const source_view to_view = resolve_source( who, to );
    if( !from_view.available ) {
        report.status = slash_move_status::not_available;
        report.message = from_view.problem.empty() ? "来源不可用" : from_view.problem;
        return report;
    }
    if( !to_view.available ) {
        report.status = slash_move_status::not_available;
        report.message = to_view.problem.empty() ? "目标不可用" : to_view.problem;
        return report;
    }
    if( from_view.veh != nullptr && from_view.veh == to_view.veh &&
        from_view.vstor == to_view.vstor ) {
        // A dragged vehicle and a specific tile can name the same cargo bay.
        report.status = slash_move_status::same_source;
        report.message = "两栏指向同一个位置";
        return report;
    }

    const slash_snapshot snap = snapshot_from_view( from_view );
    std::vector<int> selected;
    selected.reserve( requests.size() );
    for( const slash_move_request &request : requests ) {
        int found = -1;
        for( std::size_t i = 0; i < snap.rows.size(); ++i ) {
            if( slash_row_key( snap.rows[i] ) == request.key ) {
                found = static_cast<int>( i );
                break;
            }
        }
        if( found < 0 ) {
            report.status = slash_move_status::stale_selection;
            report.message = "来源已变化，请重新勾选";
            return report;
        }
        const int group = snap.rows[static_cast<std::size_t>( found )].stack_index;
        if( std::find( selected.begin(), selected.end(), group ) == selected.end() ) {
            selected.push_back( group );
        }
    }
    if( selected.empty() ) {
        report.status = slash_move_status::no_selection;
        report.message = "没有可搬运的物品";
        return report;
    }

    // AIM_ALL also lists the tile the other pane points at. Native hides those
    // rows from the aggregate; here they stay visible (so the list always equals
    // the nine per-tile lists), but they are left out of the batch to avoid
    // detaching and immediately re-adding them.
    const auto at_destination = [&to_view, &from_view]( int group ) -> bool {
        if( group < 0 || group >= static_cast<int>( from_view.origins.size() ) ) {
            return false;
        }
        const stack_origin &origin = from_view.origins[static_cast<std::size_t>( group )];
        if( to_view.kind == slash_source_kind::ground ) {
            return origin.kind == slash_source_kind::ground && origin.pos == to_view.pos;
        }
        if( is_vehicle_source( to_view.kind ) ) {
            return origin.kind == slash_source_kind::vehicle && origin.veh == to_view.veh &&
                   origin.vstor == to_view.vstor;
        }
        return false;
    };
    const std::size_t requested_groups = selected.size();
    std::erase_if( selected, at_destination );
    if( selected.empty() && requested_groups > 0 ) {
        report.status = slash_move_status::no_selection;
        report.message = "选中物品已在目标位置，无需搬运";
        return report;
    }
    // Moving a container row carries its contents with it. Drop any selected
    // descendant whose ancestor row is also selected so it is not detached a
    // second time from the container that just moved.
    const auto covered_by_selected_ancestor = [&from_view, &selected]( int group ) -> bool {
        for( int parent = from_view.origins[static_cast<std::size_t>( group )].parent_row;
             parent >= 0; parent = from_view.origins[static_cast<std::size_t>( parent )].parent_row ) {
            if( std::ranges::find( selected, parent ) != selected.end() ) {
                return true;
            }
        }
        return false;
    };
    std::erase_if( selected, covered_by_selected_ancestor );

    units::mass total_weight = 0_gram;
    units::volume total_volume = 0_ml;
    int total_items = 0;
    for( const int group : selected ) {
        if( group < 0 || group >= static_cast<int>( from_view.stacks.size() ) ) {
            report.status = slash_move_status::stale_selection;
            report.message = "来源已变化，请重新勾选";
            return report;
        }
        for( const item *it : from_view.stacks[static_cast<std::size_t>( group )] ) {
            if( it == nullptr ) {
                continue;
            }
            if( it->made_of( LIQUID ) ) {
                report.status = slash_move_status::liquid;
                report.message = "液体需用容器转移；物品留在原位";
                return report;
            }
            if( to_view.kind != slash_source_kind::inventory &&
                to_view.kind != slash_source_kind::container &&
                ( it->has_flag( flag_NO_DROP ) || it->has_flag( flag_DESTROY_ON_DROP ) ) ) {
                report.status = slash_move_status::no_drop;
                report.message = "目标只能容纳容器内物品；物品留在原位";
                return report;
            }
            if( to_view.kind == slash_source_kind::container ) {
                const std::string reason =
                    ui2::gear::container_rejection( *to_view.container, *it );
                if( !reason.empty() ) {
                    report.status = slash_move_status::no_space;
                    report.message = "拒绝搬运：" + reason + "；物品留在原位";
                    return report;
                }
            }
            total_weight += it->weight();
            total_volume += it->volume();
            ++total_items;
        }
    }

    std::string why;
    const slash_move_status reject = destination_rejection( who, to_view, total_weight,
                                   total_volume, total_items, why );
    if( reject != slash_move_status::ok ) {
        report.status = reject;
        report.message = "拒绝搬运：" + why + "；物品留在原位";
        return report;
    }

    int moved = 0;
    for( const int group : selected ) {
        const stack_origin &origin = from_view.origins[static_cast<std::size_t>( group )];
        for( item *it : from_view.stacks[static_cast<std::size_t>( group )] ) {
            if( it == nullptr ) {
                continue;
            }
            detached_ptr<item> piece = detach_from( from_view, origin, it );
            if( !piece ) {
                report.status = slash_move_status::stale_selection;
                report.message = "来源已变化，请重新勾选";
                report.moved = moved;
                return report;
            }
            detached_ptr<item> refused = deliver( who, to_view, std::move( piece ) );
            if( refused ) {
                // The destination rejected this piece. Return it to where it came
                // from; if even that fails, keep it in the backpack rather than
                // letting the detached pointer destroy it.
                detached_ptr<item> unplaced = restore_to_source( from_view, origin,
                        std::move( refused ) );
                if( unplaced ) {
                    who.i_add( std::move( unplaced ) );
                }
                char msg[224];
                std::snprintf( msg, sizeof( msg ),
                               "目标拒收第 %d 件；已搬运 %d 件，物品已留在原位",
                               moved + 1, moved );
                report.status = slash_move_status::no_space;
                report.moved = moved;
                report.message = msg;
                return report;
            }
            ++moved;
        }
    }

    char msg[192];
    std::snprintf( msg, sizeof( msg ), "已搬运 %d 件（%.2f kg / %.2f L）",
                   moved, to_kg( total_weight ), to_l( total_volume ) );
    report.moved = moved;
    report.status = slash_move_status::ok;
    report.message = msg;
    return report;
}

auto slash_move_all( Character &who, const slash_source &from, const slash_source &to )
-> slash_move_report
{
    const slash_snapshot snap = build_slash_snapshot( who, from );
    if( !snap.available ) {
        slash_move_report report;
        report.status = slash_move_status::not_available;
        report.message = snap.problem;
        return report;
    }
    std::vector<slash_move_request> requests;
    requests.reserve( snap.rows.size() );
    for( const slash_row &row : snap.rows ) {
        requests.push_back( { slash_row_key( row ) } );
    }
    return slash_move_rows( who, from, to, requests );
}
