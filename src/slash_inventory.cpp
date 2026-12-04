#include "slash_inventory.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>

#include "character.h"
#include "flag.h"
#include "game_constants.h"
#include "inventory.h"
#include "item.h"
#include "item_category.h"
#include "map/map.h"
#include "vehicle/vehicle.h"
#include "vehicle/vpart_position.h"

namespace
{

struct source_view {
    slash_source_kind kind = slash_source_kind::inventory;
    bool available = false;
    std::string problem;
    std::vector<std::vector<item *>> stacks;
    location_inventory *inv = nullptr;
    map *here = nullptr;
    tripoint_bub_ms pos = tripoint_bub_ms::zero();
    vehicle *veh = nullptr;
    int vstor = -1;
};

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
            for( int i = 0; i < static_cast<int>( view.inv->size() ); ++i ) {
                const std::vector<item *> &stack = view.inv->const_stack( i );
                if( !stack.empty() && stack.front() != nullptr ) {
                    view.stacks.push_back( stack );
                }
            }
            break;
        case slash_source_kind::ground:
            view.available = true;
            view.here = &here;
            view.pos = who.bub_pos() + source.offset;
            for( item *it : here.i_at( view.pos ) ) {
                append_group( view.stacks, it );
            }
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
            for( item *it : view.veh->get_items( view.vstor ) ) {
                append_group( view.stacks, it );
            }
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

auto make_row( const std::vector<item *> &group, int stack_index ) -> slash_row
{
    slash_row row;
    row.stack_index = stack_index;
    if( group.empty() || group.front() == nullptr ) {
        return row;
    }
    const item &first = *group.front();
    row.name = first.tname();
    row.category_id = first.get_category_id();
    row.category_name = first.get_category().name();
    row.type_id = first.typeId();
    row.by_charges = first.count_by_charges();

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
    for( std::size_t i = 0; i < view.stacks.size(); ++i ) {
        const slash_row row = make_row( view.stacks[i], static_cast<int>( i ) );
        if( row.count <= 0 ) {
            continue;
        }
        snap.total_weight += row.weight;
        snap.total_volume += row.volume;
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

auto detach_from( const source_view &source, item *it ) -> detached_ptr<item>
{
    switch( source.kind ) {
        case slash_source_kind::inventory:
            return source.inv->remove_item( it );
        case slash_source_kind::ground:
            return source.here->i_rem( source.pos, it );
        case slash_source_kind::vehicle:
            return source.veh->remove_item( source.vstor, it );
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
            return dest.veh->add_item( dest.vstor, std::move( piece ) );
    }
    return std::move( piece );
}

/// Put a refused item back into the source it was detached from. Returns the
/// leftover only when even the original source cannot hold it any more.
auto restore_to_source( const source_view &source, detached_ptr<item> piece )
-> detached_ptr<item>
{
    switch( source.kind ) {
        case slash_source_kind::inventory:
            source.inv->add_item( std::move( piece ), false );
            return detached_ptr<item>();
        case slash_source_kind::ground:
            return source.here->add_item_or_charges( source.pos, std::move( piece ), false );
        case slash_source_kind::vehicle:
            return source.veh->add_item( source.vstor, std::move( piece ) );
    }
    return std::move( piece );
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

auto slash_source_label( const slash_source &source ) -> std::string
{
    switch( source.kind ) {
        case slash_source_kind::inventory:
            return "背包";
        case slash_source_kind::ground:
            return "地面";
        case slash_source_kind::vehicle:
            return "载具货舱";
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

auto slash_visible_rows( const slash_snapshot &snap, const std::string &needle,
                         slash_sort order ) -> std::vector<std::size_t>
{
    std::vector<std::size_t> out;
    out.reserve( snap.rows.size() );
    for( std::size_t i = 0; i < snap.rows.size(); ++i ) {
        if( slash_row_matches( snap.rows[i], needle ) ) {
            out.push_back( i );
        }
    }
    std::stable_sort( out.begin(), out.end(),
    [&snap, order]( std::size_t a, std::size_t b ) {
        const slash_row &ra = snap.rows[a];
        const slash_row &rb = snap.rows[b];
        switch( order ) {
            case slash_sort::weight:
                if( ra.weight != rb.weight ) {
                    return ra.weight > rb.weight;
                }
                break;
            case slash_sort::volume:
                if( ra.volume != rb.volume ) {
                    return ra.volume > rb.volume;
                }
                break;
            case slash_sort::count:
                if( ra.count != rb.count ) {
                    return ra.count > rb.count;
                }
                break;
            case slash_sort::name:
                break;
        }
        if( ra.category_name != rb.category_name ) {
            return ra.category_name < rb.category_name;
        }
        return ra.name < rb.name;
    } );
    return out;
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
    if( from.kind == to.kind &&
        ( from.kind == slash_source_kind::inventory || from.offset == to.offset ) ) {
        report.status = slash_move_status::same_source;
        report.message = "两栏指向同一个位置";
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
                ( it->has_flag( flag_NO_DROP ) || it->has_flag( flag_DESTROY_ON_DROP ) ) ) {
                report.status = slash_move_status::no_drop;
                report.message = "目标只能容纳容器内物品；物品留在原位";
                return report;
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
        for( item *it : from_view.stacks[static_cast<std::size_t>( group )] ) {
            if( it == nullptr ) {
                continue;
            }
            detached_ptr<item> piece = detach_from( from_view, it );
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
                detached_ptr<item> unplaced = restore_to_source( from_view, std::move( refused ) );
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
