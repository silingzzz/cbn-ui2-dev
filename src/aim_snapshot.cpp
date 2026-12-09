#include "aim_snapshot.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <ranges>
#include <string>
#include <vector>

#include "calendar.h"
#include "character.h"
#include "inventory.h"
#include "item.h"
#include "item_category.h"
#include "item_contents.h"
#include "mtype.h"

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

/// Strip leading and trailing ASCII whitespace. A search box holding only
/// spaces is the same state as an empty box: no keyword, no filter.
auto trim_ascii( const std::string &text ) -> std::string
{
    const auto is_space = []( unsigned char c ) { return std::isspace( c ) != 0; };
    const auto first = std::ranges::find_if_not( text, is_space );
    const auto last = std::ranges::find_if_not( text.rbegin(), text.rend(), is_space ).base();
    return first < last ? std::string( first, last ) : std::string();
}

template<typename IdSet>
void append_id_set( const IdSet &ids, std::string &out )
{
    for( const auto &id : ids ) {
        out += id.str();
        out += ',';
    }
}

/// Which mutable instance state a fingerprint keeps. Deferred actions need all
/// of it; the UI's "same stack" anchor must not treat eating, filling or food
/// rotting as the stack disappearing, so it drops those fields.
struct fingerprint_options {
    bool charges = true;
    bool contents = true;
    bool rot = true;
};

/// Fields the UI anchor drops. Shared so the row's front fingerprint and every
/// member fingerprint can never drift apart.
constexpr fingerprint_options selection_fingerprint_options{
    .charges = false, .contents = false, .rot = false };

/// Append every field that distinguishes one instance from another same-type
/// instance, then recurse into contents so two identical containers that hold
/// different things do not share a fingerprint.
///
/// The fields mirror what the engine uses to decide that two instances are not
/// interchangeable: a corpse carries its monster type and given name outside
/// item vars, food carries rot, and faults/tags/techniques live on the instance
/// rather than its type. Omitting them made distinct instances share a
/// fingerprint and forced the resolver to refuse a perfectly identifiable row.
void append_item_fingerprint( const item &it, std::string &out,
                              const fingerprint_options &opts = {} )
{
    char head[256];
    std::snprintf( head, sizeof( head ), "{%s|%d|%d|%d|%d|%d|",
                   it.typeId().str().c_str(), to_turn<int>( it.birthday() ), it.damage(),
                   opts.charges ? it.charges : 0, it.is_favorite ? 1 : 0,
                   opts.contents ? static_cast<int>( it.contents.all_items_top().size() ) : 0 );
    out += head;

    const mtype *corpse = it.get_corpse_mon();
    out += "rot=";
    if( opts.rot ) {
        out += std::to_string( to_turns<int>( it.get_rot() ) );
    }
    out += "|mon=";
    if( corpse != nullptr ) {
        out += corpse->id.str();
    }
    out += "|cname=";
    out += it.get_corpse_name();
    out += "|faults=";
    append_id_set( it.faults, out );
    out += "|tags=";
    append_id_set( it.item_tags, out );
    out += "|tech=";
    append_id_set( it.get_techniques(), out );
    out += "|";

    for( const auto &[key, value] : it.item_vars() ) {
        out += key;
        out += '=';
        out += value;
        out += ',';
    }
    out += '|';
    if( opts.contents ) {
        for( const item *kid : it.contents.all_items_top() ) {
            if( kid != nullptr ) {
                append_item_fingerprint( *kid, out, opts );
            }
            out += ';';
        }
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
    // Charge counts, contents and rot are deliberately left out: eating one
    // charge, filling/emptying a container or food ageing must not look like the
    // row disappearing while the stack is still the same row.
    append_item_fingerprint( *opts.first, row.selection_fingerprint,
                             selection_fingerprint_options );
    return row;
}

/// One stack member's anchor fingerprint: the same fields as a row's
/// `selection_fingerprint`, so "this row's front is still a member" compares
/// like with like.
auto member_fingerprint( const item &it ) -> std::string
{
    std::string out;
    append_item_fingerprint( it, out, selection_fingerprint_options );
    return out;
}

/// Rows of the same source and type whose front fingerprint is one of the
/// selection's recorded members. More than one means the anchor fingerprint
/// cannot tell those stacks apart.
auto count_member_rows( const aim_snapshot &snap, const aim_carried_selection &selection ) -> int
{
    return static_cast<int>(
               std::ranges::count_if( snap.rows, [&selection]( const aim_row &row ) {
        return row.source == selection.source && row.type_id == selection.type &&
               std::ranges::find( selection.members, row.selection_fingerprint ) !=
               selection.members.end();
    } ) );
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
    std::snprintf( slot, sizeof( slot ), "|%d|", row.source == aim_row_source::backpack ?
                   row.stack_index : row.source_index );
    std::string key = std::string( 1, source_prefix( row.source ) ) + "|" + row.type_id.str() + slot;

    // A backpack row names the stack at `stack_index`, not one instance inside it.
    // Moving N items out leaves the same row behind even when a different item
    // (other birthday/state) becomes the new stack front, so the instance
    // fingerprint must not be part of its selection key. Worn/wielded rows are
    // one instance per slot and keep their fingerprint.
    if( row.source != aim_row_source::backpack ) {
        key += row.identity.fingerprint;
    }
    return key;
}

auto aim_row_member_fingerprints( Character &who, const aim_row &row ) -> std::vector<std::string>
{
    std::vector<std::string> members;
    switch( row.source ) {
        case aim_row_source::backpack: {
            const location_inventory &inv = who.get_inv();
            if( row.stack_index >= 0 && row.stack_index < static_cast<int>( inv.size() ) ) {
                for( const item *member : inv.const_stack( row.stack_index ) ) {
                    if( member != nullptr ) {
                        members.push_back( member_fingerprint( *member ) );
                    }
                }
            }
            break;
        }
        case aim_row_source::worn: {
            const std::vector<item *> &worn = who.worn.as_vector();
            if( row.source_index >= 0 && row.source_index < static_cast<int>( worn.size() ) &&
                worn[row.source_index] != nullptr ) {
                members.push_back( member_fingerprint( *worn[row.source_index] ) );
            }
            break;
        }
        case aim_row_source::wielded: {
            const std::vector<item *> wielded = who.wielded_items();
            if( row.source_index >= 0 && row.source_index < static_cast<int>( wielded.size() ) &&
                wielded[row.source_index] != nullptr ) {
                members.push_back( member_fingerprint( *wielded[row.source_index] ) );
            }
            break;
        }
    }
    std::ranges::sort( members );
    // Duplicates stay: `members` is the stack's multiset, so a stack of two
    // identical items is structurally different from one holding one.
    return members;
}

auto aim_carried_selection_from( Character &who, const aim_snapshot &snap, const aim_row &row )
-> aim_carried_selection
{
    aim_carried_selection selection{
        .key = aim_row_key( row ),
        .source = row.source,
        .type = row.type_id,
        .members = aim_row_member_fingerprints( who, row ),
        .front_identity = row.identity.fingerprint,
        .count = row.count,
    };
    selection.member_rows = count_member_rows( snap, selection );
    return selection;
}

auto aim_anchor_selection( Character &who, const aim_snapshot &snap,
                           const aim_carried_selection &selection ) -> aim_anchor_result
{
    aim_anchor_result result;
    if( selection.key.empty() || selection.members.empty() ) {
        return result;
    }
    const auto holds_member = [&selection]( const aim_row &row ) {
        return std::ranges::find( selection.members, row.selection_fingerprint ) !=
               selection.members.end();
    };
    const int current_member_rows = count_member_rows( snap, selection );

    // ① Same key, and the row is still structurally the stack that was selected:
    // its front is a recorded member, its full identity (charges/contents/rot
    // included) and size are unchanged, and no colliding row appeared or
    // vanished. Return the stored record untouched; nothing is recomputed here.
    for( std::size_t i = 0; i < snap.rows.size(); ++i ) {
        const aim_row &row = snap.rows[i];
        if( aim_row_key( row ) != selection.key || !holds_member( row ) ) {
            continue;
        }
        const bool structure_unchanged = row.identity.fingerprint == selection.front_identity &&
                                         row.count == selection.count;
        if( structure_unchanged && current_member_rows == selection.member_rows ) {
            result.status = aim_anchor_status::kept;
            result.row = static_cast<int>( i );
            result.selection = selection;
            return result;
        }
        // The slot is occupied by something whose reduced fingerprint matches,
        // but a colliding row appeared or vanished. An empty container and a
        // filled one share the anchor fingerprint, so keeping the selection
        // would silently move it onto the other stack: refuse instead.
        if( current_member_rows != selection.member_rows ) {
            result.status = aim_anchor_status::ambiguous;
            return result;
        }
        // Same unique stack, but its own state drifted (a charge was eaten, the
        // container was filled, the front item was moved out). Let ② re-record
        // it below, still against this same row.
        break;
    }

    // ② The key is stale: an earlier stack left, so this stack's slot moved.
    // Exactly one same-source, same-type row may adopt the members. Zero means
    // the stack is gone; more than one is a fingerprint collision and guessing
    // would select the wrong stack.
    int match = -1;
    int matches = 0;
    for( std::size_t i = 0; i < snap.rows.size(); ++i ) {
        const aim_row &row = snap.rows[i];
        if( row.source == selection.source && row.type_id == selection.type &&
            holds_member( row ) ) {
            match = static_cast<int>( i );
            ++matches;
        }
    }
    if( matches == 1 ) {
        const aim_row &row = snap.rows[static_cast<std::size_t>( match )];
        result.status = aim_anchor_status::migrated;
        result.row = match;
        result.selection = aim_carried_selection_from( who, snap, row );
        return result;
    }
    result.status = matches > 1 ? aim_anchor_status::ambiguous : aim_anchor_status::gone;
    return result;
}

auto resolve_aim_row( Character &who, const aim_row &row ) -> aim_row_resolution
{
    std::vector<item *> matches;
    for( item *candidate : item_candidates( who, row.identity.source, row.identity.type_id ) ) {
        if( candidate != nullptr &&
            aim_item_fingerprint( *candidate ) == row.identity.fingerprint ) {
            matches.push_back( candidate );
        }
    }

    aim_row_resolution result;
    result.match_count = static_cast<int>( matches.size() );
    if( matches.size() == 1 ) {
        result.status = aim_row_resolve_status::ok;
        result.live = matches.front();
    } else if( matches.empty() ) {
        // Gone or changed since the row was built.
        result.status = aim_row_resolve_status::stale;
    } else {
        // The fingerprint cannot tell the instances apart. Refuse instead of
        // falling back to a slot index and acting on a neighbour.
        result.status = aim_row_resolve_status::ambiguous;
    }
    return result;
}

auto aim_row_item( Character &who, const aim_row &row ) -> item *
{
    return resolve_aim_row( who, row ).live;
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

auto aim_filter_rows( const aim_snapshot &snap, const std::string &category_id,
                      const std::string &needle ) -> aim_filter_view
{
    // Only the keyword decides `filtering`; the category combo is a separate,
    // visible control, so a blank keyword is always the "no filter" state no
    // matter which category is picked.
    const auto keyword = trim_ascii( needle );
    aim_filter_view view;
    view.filtering = !keyword.empty();
    view.rows = aim_visible_rows( snap, category_id, keyword );
    return view;
}

auto aim_search_clear( char *buffer, std::size_t capacity ) -> bool
{
    if( buffer == nullptr || capacity == 0 ) {
        return false;
    }
    const bool had_text = buffer[0] != '\0';
    std::fill_n( buffer, capacity, '\0' );
    return had_text;
}

auto aim_clamp_cursor( int cursor, int delta, int count ) -> int
{
    if( count <= 0 ) {
        return -1;
    }
    if( cursor < 0 ) {
        return 0;
    }
    return std::clamp( cursor + delta, 0, count - 1 );
}

auto aim_pick_cursor( int cursor, int delta, bool to_home, bool to_end, int count ) -> int
{
    if( count <= 0 ) {
        return -1;
    }
    if( to_home ) {
        return 0;
    }
    if( to_end ) {
        return count - 1;
    }
    return aim_clamp_cursor( cursor, delta, count );
}

auto aim_row_hit_band( float draw_top, float draw_height, float item_spacing_y ) -> aim_row_hit
{
    // Selectable pads with IM_TRUNC(spacing * 0.5) above and the remainder
    // below, so an odd spacing shifts the clickable centre by half a pixel.
    const float spacing_above = std::trunc( item_spacing_y * 0.5f );
    const float spacing_below = item_spacing_y - spacing_above;
    const float draw_bottom = draw_top + draw_height;
    return {
        .draw_top = draw_top,
        .draw_bottom = draw_bottom,
        .hit_top = draw_top - spacing_above,
        .hit_bottom = draw_bottom + spacing_below,
    };
}

auto aim_row_block_bands( float draw_top, float row_height, float item_spacing_y,
                          float strip_height, float reason_height ) -> aim_row_block
{
    aim_row_block block;
    block.row = aim_row_hit_band( draw_top, row_height, item_spacing_y );
    if( strip_height <= 0.0f ) {
        return block;
    }
    block.strip_top = block.row.draw_bottom + item_spacing_y;
    block.strip_bottom = block.strip_top + strip_height;
    if( reason_height > 0.0f ) {
        block.reason_top = block.strip_bottom + item_spacing_y;
        block.reason_bottom = block.reason_top + reason_height;
    }
    return block;
}

auto aim_row_draw_band( float item_min_y, float item_max_y, float item_spacing_y ) -> aim_row_hit
{
    // Selectable pads its item rect by IM_TRUNC(spacing * 0.5) above and the
    // remainder below; removing exactly that gives back the drawn row band.
    const float spacing_above = std::trunc( item_spacing_y * 0.5f );
    const float spacing_below = item_spacing_y - spacing_above;
    return {
        .draw_top = item_min_y + spacing_above,
        .draw_bottom = item_max_y - spacing_below,
        .hit_top = item_min_y,
        .hit_bottom = item_max_y,
    };
}

auto aim_row_block_ok( const aim_row_check &check ) -> bool
{
    constexpr float tolerance = 0.5f;
    const aim_row_hit drawn =
        aim_row_draw_band( check.item_min_y, check.item_max_y, check.item_spacing_y );
    const aim_row_hit model_hit =
        aim_row_hit_band( check.band.row_top, check.row_height, check.item_spacing_y );
    // Drawn vs table. The row band the layout asked for must be the band ImGui
    // actually submitted once the Selectable pad is removed, the submitted rect
    // must carry exactly that pad, and the recorded hit band must be the model's
    // (not a copy of the submitted rect, which would compare a value with
    // itself). One pixel of drift in any of these fails.
    const bool row_ok =
        std::abs( drawn.draw_top - check.band.row_top ) <= tolerance &&
        std::abs( drawn.draw_bottom - check.band.row_bottom ) <= tolerance &&
        std::abs( ( drawn.draw_bottom - drawn.draw_top ) - check.row_height ) <= tolerance &&
        std::abs( drawn.hit_top - model_hit.hit_top ) <= tolerance &&
        std::abs( drawn.hit_bottom - model_hit.hit_bottom ) <= tolerance &&
        std::abs( check.band.hit_top - model_hit.hit_top ) <= tolerance &&
        std::abs( check.band.hit_bottom - model_hit.hit_bottom ) <= tolerance;
    // A strip that is not exactly one button row tall has folded the disabled-
    // reason line into itself; that is the 56 px regression this guards.
    const bool strip_ok =
        check.band.strip_bottom <= check.band.strip_top ||
        std::abs( ( check.band.strip_bottom - check.band.strip_top ) - check.button_height ) <=
        tolerance;
    const bool strip_follows =
        check.band.strip_bottom <= check.band.strip_top ||
        check.band.row_bottom <= check.band.strip_top + tolerance;
    const bool reason_follows =
        check.band.reason_bottom <= check.band.reason_top ||
        check.band.strip_bottom <= check.band.reason_top + tolerance;
    return row_ok && strip_ok && strip_follows && reason_follows;
}

auto aim_rect_contains( const aim_rect &rect, float x, float y ) -> bool
{
    return x >= rect.x0 && x <= rect.x1 && y >= rect.y0 && y <= rect.y1;
}

auto aim_rect_center_y( const aim_rect &rect ) -> float
{
    return rect.y1 > rect.y0 ? ( rect.y0 + rect.y1 ) * 0.5f : -1.0f;
}

auto aim_rect_clip( const aim_rect &rect, const aim_rect &viewport ) -> aim_rect
{
    const float x0 = std::max( rect.x0, viewport.x0 );
    const float y0 = std::max( rect.y0, viewport.y0 );
    const float x1 = std::min( rect.x1, viewport.x1 );
    const float y1 = std::min( rect.y1, viewport.y1 );
    if( x1 <= x0 || y1 <= y0 ) {
        return aim_rect{ .x0 = 0.0f, .y0 = 0.0f, .x1 = 0.0f, .y1 = 0.0f };
    }
    return aim_rect{ .x0 = x0, .y0 = y0, .x1 = x1, .y1 = y1 };
}

auto aim_rect_is_empty( const aim_rect &rect ) -> bool
{
    return rect.x1 <= rect.x0 || rect.y1 <= rect.y0;
}

auto aim_hit_test( const aim_hit_table &table, float x, float y ) -> aim_hit_target
{
    // Buttons are submitted after their row, so they are drawn on top and win
    // any overlap. The search runs last-to-first to match that paint order.
    for( auto it = table.actions.rbegin(); it != table.actions.rend(); ++it ) {
        if( aim_rect_is_empty( it->rect ) || !aim_rect_contains( it->rect, x, y ) ) {
            continue;
        }
        return aim_hit_target{ .kind = aim_hit_kind::action,
                               .row_key = it->row_key,
                               .action_id = it->action_id,
                               .rect = it->rect,
                               .enabled = it->enabled,
                               .dy = y - aim_rect_center_y( it->rect ) };
    }
    for( auto it = table.rows.rbegin(); it != table.rows.rend(); ++it ) {
        if( !it->visible || aim_rect_is_empty( it->rect ) ||
            !aim_rect_contains( it->rect, x, y ) ) {
            continue;
        }
        return aim_hit_target{ .kind = aim_hit_kind::row,
                               .row_key = it->row_key,
                               .rect = it->rect,
                               .enabled = !it->disabled,
                               .dy = y - aim_rect_center_y( it->rect ) };
    }
    return aim_hit_target{};
}

auto aim_hit_target_activatable( const aim_hit_target &target ) -> bool
{
    return target.kind != aim_hit_kind::none && target.enabled &&
           !aim_rect_is_empty( target.rect );
}

auto aim_hit_press_from( const aim_hit_target &target ) -> aim_hit_press
{
    if( !aim_hit_target_activatable( target ) ) {
        return aim_hit_press{};
    }
    return aim_hit_press{ .valid = true,
                          .kind = target.kind,
                          .row_key = target.row_key,
                          .action_id = target.action_id };
}

auto aim_hit_release_matches( const aim_hit_press &press, const aim_hit_target &release ) -> bool
{
    if( !press.valid || !aim_hit_target_activatable( release ) ) {
        return false;
    }
    return release.kind == press.kind && release.row_key == press.row_key &&
           release.action_id == press.action_id;
}

auto aim_click_push( std::vector<aim_mouse_click> &pending, bool down, float x, float y,
                     std::size_t capacity ) -> void
{
    if( pending.size() >= capacity ) {
        pending.erase( pending.begin() );
    }
    pending.push_back( aim_mouse_click{ .down = down, .x = x, .y = y } );
}

auto aim_click_take_frame( std::vector<aim_mouse_click> &pending, bool list_drawn )
-> std::vector<aim_mouse_click>
{
    std::vector<aim_mouse_click> taken;
    if( list_drawn ) {
        taken = std::move( pending );
    }
    // Always empty, drawn or not: an unconsumed click is dropped in the frame it
    // arrived in and can never replay over a layout the user has not seen yet.
    pending.clear();
    return taken;
}

auto aim_strip_button_rects( float left, float top, float height,
                             const std::vector<float> &widths, float spacing_x )
-> std::vector<aim_rect>
{
    std::vector<aim_rect> rects;
    rects.reserve( widths.size() );
    float cursor = left;
    for( const float width : widths ) {
        rects.push_back( aim_rect{ .x0 = cursor, .y0 = top, .x1 = cursor + width,
                                   .y1 = top + height } );
        cursor += width + spacing_x;
    }
    return rects;
}

auto aim_hit_strip_button( float x, float y, const std::vector<aim_rect> &buttons ) -> int
{
    for( std::size_t i = 0; i < buttons.size(); ++i ) {
        if( aim_rect_contains( buttons[i], x, y ) ) {
            return static_cast<int>( i );
        }
    }
    return -1;
}

auto aim_list_layout( const std::vector<aim_list_row_spec> &rows, float content_top,
                      float item_spacing_y ) -> std::vector<aim_list_row_place>
{
    std::vector<aim_list_row_place> places;
    places.reserve( rows.size() );
    float cursor = content_top;
    for( std::size_t i = 0; i < rows.size(); ++i ) {
        const aim_list_row_spec &spec = rows[i];
        cursor += spec.header_height;
        const aim_row_block block =
            aim_row_block_bands( cursor, spec.height, item_spacing_y,
                                 spec.strip_height, spec.reason_height );
        aim_list_row_place place{
            .row = static_cast<int>( i ),
            .draw_top = block.row.draw_top,
            .draw_bottom = block.row.draw_bottom,
            .hit_top = block.row.hit_top,
            .hit_bottom = block.row.hit_bottom,
            .strip_top = block.strip_top,
            .strip_bottom = block.strip_bottom,
            .reason_top = block.reason_top,
            .reason_bottom = block.reason_bottom,
        };
        cursor = block.row.draw_bottom + item_spacing_y;
        if( spec.strip_height > 0.0f ) {
            cursor = block.strip_bottom + item_spacing_y;
            if( spec.reason_height > 0.0f ) {
                cursor = block.reason_bottom + item_spacing_y;
            }
        }
        places.push_back( place );
    }
    return places;
}

auto aim_hit_row( float y, const std::vector<aim_list_row_place> &places ) -> int
{
    // Hit bands are derived from the drawn bands and tile without gaps, so at
    // most one place can claim a line. Checking them last-to-first matches the
    // draw order (a later row is drawn over an earlier one if they ever overlap).
    for( auto it = places.rbegin(); it != places.rend(); ++it ) {
        if( y >= it->hit_top && y <= it->hit_bottom ) {
            return it->row;
        }
    }
    return -1;
}

auto aim_band_center( float top, float bottom ) -> float
{
    return bottom > top ? ( top + bottom ) * 0.5f : -1.0f;
}

auto aim_row_fully_visible( float row_top, float row_bottom, float view_top,
                            float view_bottom ) -> bool
{
    return row_top >= view_top && row_bottom <= view_bottom;
}

auto aim_row_scroll_anchor( int row, int last_row ) -> float
{
    return row == last_row ? 1.0f : 0.5f;
}

auto aim_zone_at_y( float y, const std::vector<aim_row_band> &bands ) -> aim_zone_hit
{
    // Row bands first: a strip is drawn from the row's own cursor, so a stray
    // overlap must still attribute to the row the user sees.
    for( const aim_row_band &band : bands ) {
        if( y >= band.row_top && y <= band.row_bottom ) {
            return aim_zone_hit{ .zone = aim_list_zone::row, .row = band.row };
        }
    }
    for( const aim_row_band &band : bands ) {
        if( band.strip_bottom > band.strip_top && y >= band.strip_top && y <= band.strip_bottom ) {
            return aim_zone_hit{ .zone = aim_list_zone::action_strip, .row = band.row };
        }
    }
    return aim_zone_hit{};
}

auto aim_click_fallback( bool imgui_pressed, bool armed, bool released_inside,
                         bool enabled ) -> bool
{
    if( !enabled ) {
        return false;
    }
    if( imgui_pressed ) {
        return true;
    }
    return armed && released_inside;
}

auto aim_row_key_fallback_allowed( bool strip_button_focused, bool row_nav_focused,
                                   bool any_item_focused ) -> bool
{
    if( strip_button_focused ) {
        return false;
    }
    return !any_item_focused || row_nav_focused;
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
