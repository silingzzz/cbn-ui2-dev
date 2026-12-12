#include "pickup_menu.h"

#include "character.h"
#include "drop_token.h"
#include "item.h"
#include "string_formatter.h"

#include <algorithm>
#include <ranges>

namespace pickup
{

namespace
{

auto calculate_parents( const std::vector<pickup_row> &stacked_here )
-> std::vector<std::optional<size_t>>
{
    std::vector<std::optional<size_t>> parents( stacked_here.size() );
    if( !stacked_here.empty() ) {
        size_t last_parent_index = 0;
        item_drop_token last_parent_token = *( *stacked_here.front().stack.front() )->drop_token;
        for( size_t i = 1; i < stacked_here.size(); i++ ) {
            auto item_iter = *stacked_here[i].stack.front();
            const item_drop_token &this_token = *item_iter->drop_token;
            if( this_token.is_child_of( last_parent_token ) ) {
                parents[i] = last_parent_index;
            } else {
                last_parent_token = this_token;
                last_parent_index = i;
            }
        }
    }

    return parents;
}

auto charges_in( const std::list<item_stack::iterator> &stack ) -> unsigned int
{
    unsigned int charges_total = 0;
    for( const item_stack::iterator &it : stack ) {
        charges_total += ( *it )->charges;
    }
    return charges_total;
}

} // namespace

pickup_hotkeys::pickup_hotkeys( std::string chars ) : chars_( std::move( chars ) ) {}

auto pickup_hotkeys::chars() const -> const std::string &
{
    return chars_;
}

auto pickup_hotkeys::set_chars( std::string chars ) -> void
{
    chars_ = std::move( chars );
}

auto pickup_hotkeys::label( size_t index ) const -> std::string
{
    const size_t pool_size = chars_.size();
    if( pool_size == 0 ) {
        return " ";
    }
    if( index < pool_size ) {
        return std::string( 1, chars_[index] );
    }
    if( index < pool_size + pool_size * pool_size ) {
        const size_t p = index - pool_size;
        const size_t p1 = p / pool_size;
        const size_t p2 = p % pool_size;
        return string_format( "`%c%c", chars_[p1], chars_[p2] );
    }
    return " ";
}

auto pickup_hotkeys::index_for_char( char c ) const -> int
{
    const size_t found = chars_.find( c );
    return found == std::string::npos ? -1 : static_cast<int>( found );
}

auto pickup_hotkeys::index_for_two_chars( char first, char second ) const -> int
{
    const int p1 = index_for_char( first );
    const int p2 = index_for_char( second );
    if( p1 == -1 || p2 == -1 ) {
        return -1;
    }
    return static_cast<int>( chars_.size() ) + p1 * static_cast<int>( chars_.size() ) + p2;
}

auto pickup_viewport::prev_page( size_t total ) -> void
{
    if( start > 0 ) {
        start -= maxitems;
    } else {
        start = static_cast<int>( ( total - 1 ) / maxitems ) * maxitems;
    }
    selected = start;
}

auto pickup_viewport::next_page( size_t total ) -> void
{
    if( start + maxitems < static_cast<int>( total ) ) {
        start += maxitems;
    } else {
        start = 0;
    }
    selected = start;
}

auto pickup_viewport::move_up( size_t total ) -> void
{
    selected--;
    if( selected < 0 ) {
        selected = static_cast<int>( total ) - 1;
        start = static_cast<int>( total / maxitems ) * maxitems;
        if( start >= static_cast<int>( total ) ) {
            start -= maxitems;
        }
    } else if( selected < start ) {
        start -= maxitems;
    }
}

auto pickup_viewport::move_down( size_t total ) -> void
{
    selected++;
    if( selected >= static_cast<int>( total ) ) {
        selected = 0;
        start = 0;
    } else if( selected >= start + maxitems ) {
        start += maxitems;
    }
}

auto pickup_viewport::clamp_to_selection() -> void
{
    start = selected - selected % maxitems;
}

pickup_menu_model::pickup_menu_model( std::vector<std::list<item_stack::iterator>> stacked,
                                      pickup_hotkeys hotkeys, pickup_source source )
    : hotkeys_( std::move( hotkeys ) ), source_( source )
{
    rows_.reserve( stacked.size() );
    for( auto &stack : stacked ) {
        rows_.push_back( pickup_row{ .stack = std::move( stack ) } );
    }
    const auto parents = calculate_parents( rows_ );
    for( size_t i = 0; i < rows_.size(); i++ ) {
        rows_[i].parent = parents[i];
        if( parents[i] ) {
            rows_[*parents[i]].children.push_back( i );
        }
    }
}

auto pickup_menu_model::rows() const -> const std::vector<pickup_row> &
{
    return rows_;
}

auto pickup_menu_model::row( size_t index ) const -> const pickup_row &
{
    return rows_[index];
}

auto pickup_menu_model::row( size_t index ) -> pickup_row &
{
    return rows_[index];
}

auto pickup_menu_model::size() const -> size_t
{
    return rows_.size();
}

auto pickup_menu_model::empty() const -> bool
{
    return rows_.empty();
}

auto pickup_menu_model::source() const -> pickup_source
{
    return source_;
}

auto pickup_menu_model::hotkeys() const -> const pickup_hotkeys &
{
    return hotkeys_;
}

auto pickup_menu_model::set_hotkeys( std::string chars ) -> void
{
    hotkeys_.set_chars( std::move( chars ) );
}

auto pickup_menu_model::front_item( size_t index ) const -> const item &
{
    return **rows_[index].stack.front();
}

auto pickup_menu_model::row_name( const Character &who, size_t index,
                                  bool item_symbols ) const -> std::string
{
    const pickup_row &row = rows_[index];
    const std::list<item_stack::iterator> &stack = row.stack;
    const item &this_item = **stack.front();
    std::string item_name;
    if( this_item.is_money() ) {
        //Count charges
        const unsigned int charges_total = charges_in( stack );
        //Picking up none or all the cards in a stack
        if( !row.pick || !row.count ) {
            item_name = this_item.display_money( stack.size(), charges_total );
        } else {
            unsigned int charges = 0;
            int c = *row.count;
            for( auto it = stack.begin(); it != stack.end() && c > 0; ++it, --c ) {
                charges += ( **it )->charges;
            }

            item_name = this_item.display_money( *row.count, charges_total, charges );
        }
    } else {
        item_name = this_item.display_name( stack.size() );
    }
    if( stack.size() > 1 ) {
        item_name = string_format( "%d %s", stack.size(), item_name );
    }
    if( item_symbols ) {
        item_name = string_format( "%s %s", this_item.symbol().c_str(), item_name );
    }
    // if the item does not belong to your faction then add the stolen symbol
    if( !this_item.is_owned_by( who, true ) ) {
        item_name = string_format( "<color_light_red>!</color> %s", item_name );
    }
    return item_name;
}

auto pickup_menu_model::snapshot( const Character &who, bool item_symbols, size_t index ) const
-> pickup_row_snapshot
{
    const pickup_row &row = rows_[index];
    pickup_row_snapshot s;
    s.letter = hotkeys_.label( index );
    s.name = row_name( who, index, item_symbols );
    s.source = source_;
    s.quantity = row.count;
    s.picked = row.pick;
    s.counted = row.pick && row.count.has_value();
    if( row.parent ) {
        const pickup_row &parent = rows_[*row.parent];
        s.has_parent = true;
        s.parent_picked = parent.pick;
        s.parent_all_children_picked = parent.all_children_picked;
    }
    const item &stack_item = front_item( index );
    s.wearable = who.can_wear( stack_item ).success();
    s.wieldable = who.can_wield( stack_item ).success();
    return s;
}

auto pickup_menu_model::snapshots( const Character &who, bool item_symbols ) const
-> std::vector<pickup_row_snapshot>
{
    std::vector<pickup_row_snapshot> result;
    result.reserve( rows_.size() );
    for( size_t i = 0; i < rows_.size(); i++ ) {
        result.push_back( snapshot( who, item_symbols, i ) );
    }
    return result;
}

auto pickup_menu_model::has_quantity_input() const -> bool
{
    return quantity_input_.has_value();
}

auto pickup_menu_model::quantity_input() const -> int
{
    return quantity_input_.value_or( 0 );
}

auto pickup_menu_model::accumulate_digit( char digit ) -> bool
{
    if( digit < '0' || digit > '9' ) {
        return false;
    }
    const int raw_input_char_value = digit - '0';
    if( !quantity_input_ ) {
        quantity_input_.emplace( 0 );
    }
    *quantity_input_ *= 10;
    *quantity_input_ += raw_input_char_value;
    if( *quantity_input_ < 0 ) {
        *quantity_input_ = 0;
    }
    if( *quantity_input_ == 0 ) {
        quantity_input_.reset();
    }
    return true;
}

auto pickup_menu_model::reset_quantity_input() -> void
{
    quantity_input_.reset();
}

auto pickup_menu_model::set_picked( size_t index, bool picked ) -> void
{
    rows_[index].pick = picked;
}

auto pickup_menu_model::any_picked() const -> bool
{
    return std::ranges::any_of( rows_, &pickup_row::pick );
}

auto pickup_menu_model::toggle_row( size_t index, toggle_mode mode ) -> void
{
    pickup_row &selected_stack = rows_[index];
    if( quantity_input_ || selected_stack.count ) {
        const item &temp = front_item( index );
        const auto amount_available = temp.count_by_charges() ?
                                      static_cast<int>( temp.charges ) :
                                      static_cast<int>( selected_stack.stack.size() );
        if( quantity_input_ && *quantity_input_ >= amount_available ) {
            quantity_input_.reset();
        }
        selected_stack.count = quantity_input_;
        quantity_input_.reset();
    }

    // Note: this might not change the value of the row at all.
    selected_stack.pick = mode == toggle_mode::mark ? true :
                          ( mode == toggle_mode::unmark ? false :
                            !selected_stack.pick );
    if( !selected_stack.pick ) {
        selected_stack.count.reset();
    }
    selected_stack.all_children_picked = selected_stack.pick;
    for( const size_t child_index : selected_stack.children ) {
        pickup_row &child_stack = rows_[child_index];
        child_stack.pick = selected_stack.pick;
        child_stack.count.reset();
    }
    if( selected_stack.parent ) {
        pickup_row &parent_stack = rows_[*selected_stack.parent];
        if( selected_stack.pick ) {
            parent_stack.all_children_picked = std::ranges::all_of(
                                                   parent_stack.children,
            [&]( size_t child_index ) {
                return rows_[child_index].pick;
            } );
        } else {
            parent_stack.all_children_picked = false;
        }
    }
}

auto pickup_menu_model::select_all( const std::vector<int> &matches ) -> void
{
    int count = 0;
    for( auto i : matches ) {
        if( rows_[i].pick ) {
            count++;
        }
        rows_[i].pick = true;
        rows_[i].count.reset();
        // TODO: What about containers with children?
        // TODO: Recalc all_children_picked
    }
    if( count == static_cast<int>( rows_.size() ) ) {
        for( pickup_row &row : rows_ ) {
            row.pick = false;
            row.all_children_picked = false;
        }
    }
}

auto pickup_menu_model::prediction( const Character &who ) const -> pickup_prediction
{
    units::mass weight_picked_up = 0_gram;
    units::volume volume_picked_up = 0_ml;
    for( size_t i = 0; i < rows_.size(); i++ ) {
        if( rows_[i].pick ) {
            // Make a copy for calculating weight/volume
            item &temp = *item::spawn_temporary( **rows_[i].stack.front() );
            if( temp.count_by_charges() && rows_[i].count && *rows_[i].count < temp.charges ) {
                temp.charges = *rows_[i].count;
            }
            const auto num_picked = std::min( rows_[i].stack.size(),
                                              rows_[i].count ? static_cast<size_t>( *rows_[i].count ) :
                                              rows_[i].stack.size() );
            weight_picked_up += temp.weight() * num_picked;
            volume_picked_up += temp.volume() * num_picked;
        }
    }

    return { who.weight_carried() + weight_picked_up, who.volume_carried() + volume_picked_up };
}

auto pickup_menu_model::commit_plan() const -> std::vector<pickup_pick_value>
{
    std::vector<pickup_pick_value> pick_values;
    for( size_t i = 0; i < rows_.size(); i++ ) {
        const pickup_row &selection = rows_[i];
        if( !selection.pick ) {
            continue;
        }

        const std::list<item_stack::iterator> &stack = selection.stack;
        // Note: items can be both charged and stacked
        // For robustness, let's assume they can be both in the same stack
        int count = selection.count ? *selection.count : 0;
        for( const item_stack::iterator &it : stack ) {
            if( selection.count && count == 0 ) {
                break;
            }

            if( ( *it )->count_by_charges() ) {
                const int num_picked = std::min( static_cast<int>( ( *it )->charges ), count );
                pick_values.push_back( { it, num_picked } );
                count -= num_picked;
            } else {
                pick_values.push_back( { it, 0 } );
                --count;
            }
        }
    }
    return pick_values;
}

auto within_min_quick_path( size_t item_count, int min ) -> bool
{
    return min != -1 && static_cast<int>( item_count ) <= min;
}

auto direct_action_items( const pickup_menu_model &model, size_t index ) -> std::vector<item *>
{
    std::vector<item *> result;
    result.push_back( *model.row( index ).stack.front() );
    for( const size_t child_index : model.row( index ).children ) {
        result.push_back( *model.row( child_index ).stack.front() );
    }
    return result;
}

} // namespace pickup
