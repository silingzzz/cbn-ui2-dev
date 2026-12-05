#include "aim_snapshot.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <string>
#include <vector>

#include "calendar.h"
#include "character.h"
#include "inventory.h"
#include "item.h"
#include "item_category.h"
#include "item_contents.h"

namespace
{

std::uint64_t g_build_counter = 0;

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

/// Append every field that distinguishes one instance from another same-type
/// instance, then recurse into contents so two identical containers that hold
/// different things do not share a fingerprint.
void append_item_fingerprint( const item &it, std::string &out )
{
    char head[256];
    std::snprintf( head, sizeof( head ), "{%s|%d|%d|%d|%d|%d|",
                   it.typeId().str().c_str(), to_turn<int>( it.birthday() ), it.damage(),
                   it.charges, it.is_favorite ? 1 : 0,
                   static_cast<int>( it.contents.all_items_top().size() ) );
    out += head;
    for( const auto &[key, value] : it.item_vars() ) {
        out += key;
        out += '=';
        out += value;
        out += ',';
    }
    out += '|';
    for( const item *kid : it.contents.all_items_top() ) {
        if( kid != nullptr ) {
            append_item_fingerprint( *kid, out );
        }
        out += ';';
    }
    out += '}';
}

auto source_prefix( aim_row_source source ) -> char
{
    switch( source ) {
        case aim_row_source::backpack:
            return 'b';
        case aim_row_source::worn:
            return 'w';
        case aim_row_source::wielded:
            return 'h';
    }
    return '?';
}

struct row_options {
    const item *first = nullptr;
    aim_row_source source = aim_row_source::backpack;
    int stack_index = -1;
    int source_index = -1;
    int count = 0;
    units::mass weight = 0_gram;
    units::volume volume = 0_ml;
};

auto make_row( const row_options &opts ) -> aim_row
{
    aim_row row;
    row.name = opts.first->tname();
    row.category_id = opts.first->get_category_id();
    row.category_name = opts.first->get_category().name();
    row.type_id = opts.first->typeId();
    row.source = opts.source;
    row.stack_index = opts.stack_index;
    row.source_index = opts.source_index;
    row.identity = { .source = opts.source,
                     .type_id = opts.first->typeId(),
                     .fingerprint = aim_item_fingerprint( *opts.first ) };
    row.by_charges = opts.first->count_by_charges();
    row.count = opts.count;
    row.weight = opts.weight;
    row.volume = opts.volume;
    return row;
}

/// Every live instance of `type` that a row of `source` could name.
auto item_candidates( Character &who, aim_row_source source, const itype_id &type ) ->
std::vector<item *>
{
    std::vector<item *> out;
    switch( source ) {
        case aim_row_source::backpack: {
            const location_inventory &inv = who.get_inv();
            for( int i = 0; i < static_cast<int>( inv.size() ); ++i ) {
                const std::vector<item *> &stack = inv.const_stack( i );
                if( !stack.empty() && stack.front() != nullptr &&
                    stack.front()->typeId() == type ) {
                    out.push_back( stack.front() );
                }
            }
            break;
        }
        case aim_row_source::worn:
            for( item *it : who.worn.as_vector() ) {
                if( it != nullptr && it->typeId() == type ) {
                    out.push_back( it );
                }
            }
            break;
        case aim_row_source::wielded:
            for( item *it : who.wielded_items() ) {
                if( it != nullptr && it->typeId() == type ) {
                    out.push_back( it );
                }
            }
            break;
    }
    return out;
}

} // namespace

aim_snapshot build_aim_snapshot( Character &who )
{
    aim_snapshot snap;
    snap.build_id = ++g_build_counter;

    // Wielded and worn items are listed first so the panel can offer the
    // take-off / drop / use actions inline. They are never movable to the map
    // until the player takes them off; the UI enforces that.
    const std::vector<item *> wielded = who.wielded_items();
    for( std::size_t i = 0; i < wielded.size(); ++i ) {
        const item *it = wielded[i];
        if( it == nullptr ) {
            continue;
        }
        snap.rows.push_back( make_row( { .first = it,
                                         .source = aim_row_source::wielded,
                                         .source_index = static_cast<int>( i ),
                                         .count = std::max( 1, it->count() ),
                                         .weight = it->weight(),
                                         .volume = it->volume() } ) );
    }

    const std::vector<item *> &worn = who.worn.as_vector();
    for( std::size_t i = 0; i < worn.size(); ++i ) {
        const item *it = worn[i];
        if( it == nullptr ) {
            continue;
        }
        snap.rows.push_back( make_row( { .first = it,
                                         .source = aim_row_source::worn,
                                         .source_index = static_cast<int>( i ),
                                         .count = std::max( 1, it->count() ),
                                         .weight = it->weight(),
                                         .volume = it->volume() } ) );
    }

    const location_inventory &inv = who.get_inv();
    const int stacks = static_cast<int>( inv.size() );
    snap.rows.reserve( snap.rows.size() + static_cast<std::size_t>( stacks ) );

    for( int i = 0; i < stacks; ++i ) {
        const std::vector<item *> &stack = inv.const_stack( i );
        if( stack.empty() || stack.front() == nullptr ) {
            continue;
        }
        const item &first = *stack.front();

        units::mass weight = 0_gram;
        units::volume volume = 0_ml;
        for( const item *it : stack ) {
            if( it == nullptr ) {
                continue;
            }
            weight += it->weight();
            volume += it->volume();
        }
        const int count = first.count_by_charges() ? first.charges :
                          static_cast<int>( stack.size() );
        if( count <= 0 ) {
            continue;
        }

        snap.rows.push_back( make_row( { .first = &first,
                                         .source = aim_row_source::backpack,
                                         .stack_index = i,
                                         .count = count,
                                         .weight = weight,
                                         .volume = volume } ) );

        // The panel's advertised load stays backpack-only.
        snap.total_weight += weight;
        snap.total_volume += volume;
    }

    return snap;
}

auto aim_item_fingerprint( const item &it ) -> std::string
{
    std::string out;
    append_item_fingerprint( it, out );
    return out;
}

auto aim_row_key( const aim_row &row ) -> std::string
{
    char slot[32];
    if( row.source == aim_row_source::backpack ) {
        std::snprintf( slot, sizeof( slot ), "|%d|", row.stack_index );
    } else {
        std::snprintf( slot, sizeof( slot ), "|%d|", row.source_index );
    }
    return std::string( 1, source_prefix( row.source ) ) + "|" + row.type_id.str() + slot +
           row.identity.fingerprint;
}

auto aim_row_item( Character &who, const aim_row &row ) -> item *
{
    std::vector<item *> matches;
    for( item *candidate : item_candidates( who, row.identity.source, row.identity.type_id ) ) {
        if( candidate != nullptr &&
            aim_item_fingerprint( *candidate ) == row.identity.fingerprint ) {
            matches.push_back( candidate );
        }
    }
    // Zero means the instance is gone or changed; more than one means the
    // fingerprint cannot tell two instances apart. Both refuse instead of
    // falling back to a slot index and acting on a neighbour.
    if( matches.size() != 1 ) {
        return nullptr;
    }
    return matches.front();
}

auto aim_row_matches( const aim_row &row, const std::string &needle ) -> bool
{
    if( needle.empty() ) {
        return true;
    }
    return lower_ascii( row.name ).find( lower_ascii( needle ) ) != std::string::npos;
}

auto aim_visible_rows( const aim_snapshot &snap, const std::string &category_id,
                       const std::string &needle ) -> std::vector<std::size_t>
{
    std::vector<std::size_t> out;
    for( std::size_t i = 0; i < snap.rows.size(); ++i ) {
        const aim_row &row = snap.rows[i];
        if( !category_id.empty() && row.category_id != category_id ) {
            continue;
        }
        if( !aim_row_matches( row, needle ) ) {
            continue;
        }
        out.push_back( i );
    }
    std::stable_sort( out.begin(), out.end(), [&snap]( std::size_t a, std::size_t b ) {
        const aim_row &ra = snap.rows[a];
        const aim_row &rb = snap.rows[b];
        if( ra.category_name != rb.category_name ) {
            return ra.category_name < rb.category_name;
        }
        return ra.name < rb.name;
    } );
    return out;
}

auto aim_categories( const aim_snapshot &snap ) -> std::vector<std::string>
{
    std::vector<std::string> out;
    for( const aim_row &row : snap.rows ) {
        if( std::find( out.begin(), out.end(), row.category_id ) == out.end() ) {
            out.push_back( row.category_id );
        }
    }
    return out;
}
