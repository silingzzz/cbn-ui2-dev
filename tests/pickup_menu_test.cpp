#include "../src/map/map.h"
#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "drop_token.h"
#include "game.h"
#include "item.h"
#include "item_stack.h"
#include "locations.h"
#include "pickup_menu.h"
#include "pickup_token.h"
#include "state_helpers.h"
#include "type_id.h"

#include <algorithm>
#include <climits>
#include <limits>
#include <list>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

namespace
{

constexpr std::string_view legacy_pickup_chars =
    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ:;";

/// Standalone item stack so the model can be exercised without the map.
class pickup_testing_stack: public item_stack
{
    public:
        pickup_testing_stack(): item_stack( new location_vector<item>( new fake_item_location() ) ) {}
        ~pickup_testing_stack() override
        {
            delete items;
        }

        auto insert_with_return( detached_ptr<item> &&newitem ) -> item_stack::iterator
        {
            return items->insert( items->end(), std::move( newitem ) );
        }
        void insert( detached_ptr<item> &&newitem ) override
        {
            insert_with_return( std::move( newitem ) );
        }
        auto remove( item * /*to_remove*/ ) -> detached_ptr<item> override
        {
            return detached_ptr<item>();
        }
        auto erase( const_iterator it, detached_ptr<item> *out = nullptr ) -> iterator override
        {
            return items->erase( it, out );
        }
        auto count_limit() const -> int override
        {
            return INT_MAX;
        }
        auto max_volume() const -> units::volume override
        {
            return units::from_milliliter( std::numeric_limits<units::volume::value_type>::max() );
        }
};

auto iterators_of( item_stack &stack ) -> std::vector<item_stack::iterator>
{
    std::vector<item_stack::iterator> result;
    std::ranges::for_each( std::views::iota( stack.begin(), stack.end() ),
                           [&]( const item_stack::iterator iter ) {
        result.push_back( iter );
    } );
    return result;
}

auto one_row_per_item( const std::vector<item_stack::iterator> &iters )
-> std::vector<std::list<item_stack::iterator>>
{
    std::vector<std::list<item_stack::iterator>> rows;
    rows.reserve( iters.size() );
    for( const item_stack::iterator &iter : iters ) {
        rows.emplace_back( std::list<item_stack::iterator>{ iter } );
    }
    return rows;
}

auto make_model( std::vector<std::list<item_stack::iterator>> rows,
                 pickup::pickup_source source = pickup::pickup_source::ground )
-> pickup::pickup_menu_model
{
    return pickup::pickup_menu_model( std::move( rows ),
                                      pickup::pickup_hotkeys( std::string( legacy_pickup_chars ) ), source );
}

auto add_parent_with_children( pickup_testing_stack &stack ) -> void
{
    stack.insert_with_return( item::spawn( "backpack" ) );
    stack.insert_with_return( item::spawn( "jeans" ) );
    stack.insert_with_return( item::spawn( "longshirt" ) );
    // Inserting into a location_vector reallocates the item pointer buffer behind
    // every iterator it handed out before, so capture them only once it is full.
    const auto iters = iterators_of( stack );

    drop_token_provider &provider = drop_token::get_provider();
    const item_drop_token parent_token = provider.make_next( calendar::turn );
    *( *iters[0] )->drop_token = parent_token;
    for( const item_stack::iterator &child : { iters[1], iters[2] } ) {
        *( *child )->drop_token = provider.make_next( calendar::turn );
        ( *child )->drop_token->parent_number = parent_token.drop_number;
    }
}

struct parent_child_rows {
    size_t parent = 0;
    std::vector<size_t> children;
};

auto find_parent_child_rows( const pickup::pickup_menu_model &model ) -> parent_child_rows
{
    parent_child_rows rows;
    for( size_t i = 0; i < model.size(); i++ ) {
        if( model.row( i ).parent ) {
            rows.children.push_back( i );
        } else if( !model.row( i ).children.empty() ) {
            rows.parent = i;
        }
    }
    return rows;
}

} // namespace

TEST_CASE( "pickup menu letters follow the legacy pool order", "[pickup][pickup_menu]" )
{
    clear_all_state();
    pickup_testing_stack stack;
    for( int i = 0; i < 60; i++ ) {
        stack.insert_with_return( item::spawn( "jeans" ) );
    }
    REQUIRE( stack.size() == 60 );

    const auto model = make_model( one_row_per_item( iterators_of( stack ) ) );
    const auto snapshots = model.snapshots( get_avatar(), false );
    REQUIRE( snapshots.size() == 60 );

    for( size_t i = 0; i < legacy_pickup_chars.size(); i++ ) {
        CHECK( snapshots[i].letter == std::string( 1, legacy_pickup_chars[i] ) );
    }
    CHECK( snapshots[54].letter == "`aa" );
    CHECK( snapshots[55].letter == "`ab" );
    CHECK( snapshots[59].letter == "`af" );

    CHECK( model.hotkeys().index_for_char( 'a' ) == 0 );
    CHECK( model.hotkeys().index_for_char( 'Z' ) == 51 );
    CHECK( model.hotkeys().index_for_char( ':' ) == 52 );
    CHECK( model.hotkeys().index_for_char( ';' ) == 53 );
    CHECK( model.hotkeys().index_for_char( '?' ) == -1 );
    CHECK( model.hotkeys().index_for_two_chars( 'a', 'a' ) == 54 );
    CHECK( model.hotkeys().index_for_two_chars( 'a', 'b' ) == 55 );
    CHECK( model.hotkeys().index_for_two_chars( '?', 'a' ) == -1 );
}

TEST_CASE( "pickup menu viewport keeps tab and page semantics", "[pickup][pickup_menu]" )
{
    pickup::pickup_viewport viewport;
    viewport.maxitems = 10;

    // PgUp on the first page wraps to the last page.
    viewport.prev_page( 25 );
    CHECK( viewport.start == 20 );
    CHECK( viewport.selected == 20 );

    // Tab past the last page wraps to the first.
    viewport.next_page( 25 );
    CHECK( viewport.start == 0 );
    CHECK( viewport.selected == 0 );

    viewport.next_page( 25 );
    CHECK( viewport.start == 10 );
    viewport.next_page( 25 );
    CHECK( viewport.start == 20 );
    viewport.next_page( 25 );
    CHECK( viewport.start == 0 );

    // PgDn (prev) moves one page up while possible.
    viewport.start = 10;
    viewport.prev_page( 25 );
    CHECK( viewport.start == 0 );

    // Up from the first row wraps to the last page.
    viewport.move_up( 25 );
    CHECK( viewport.selected == 24 );
    CHECK( viewport.start == 20 );

    // Down from the last row wraps to the first.
    viewport.move_down( 25 );
    CHECK( viewport.selected == 0 );
    CHECK( viewport.start == 0 );

    // Down scrolls the window when the next row is off-screen.
    viewport.selected = 9;
    viewport.start = 0;
    viewport.move_down( 25 );
    CHECK( viewport.selected == 10 );
    CHECK( viewport.start == 10 );

    // Up scrolls the window when the previous row is off-screen.
    viewport.move_up( 25 );
    CHECK( viewport.selected == 9 );
    CHECK( viewport.start == 0 );

    // Resize clamps the first visible row to the selected page.
    viewport.selected = 13;
    viewport.start = 0;
    viewport.clamp_to_selection();
    CHECK( viewport.start == 10 );
}

TEST_CASE( "pickup menu parents and children select together", "[pickup][pickup_menu]" )
{
    clear_all_state();
    pickup_testing_stack stack;
    add_parent_with_children( stack );
    auto model = make_model( pickup::flatten( pickup::stack_for_pickup_ui( iterators_of( stack ) ) ) );
    const parent_child_rows rows = find_parent_child_rows( model );
    REQUIRE( rows.children.size() == 2 );
    REQUIRE( model.row( rows.parent ).children.size() == 2 );

    model.toggle_row( rows.parent, pickup::pickup_menu_model::toggle_mode::flip );
    CHECK( model.row( rows.parent ).pick );
    CHECK( model.row( rows.parent ).all_children_picked );
    for( const size_t child : rows.children ) {
        CHECK( model.row( child ).pick );
    }

    model.toggle_row( rows.parent, pickup::pickup_menu_model::toggle_mode::flip );
    CHECK_FALSE( model.row( rows.parent ).pick );
    CHECK_FALSE( model.row( rows.parent ).all_children_picked );
    for( const size_t child : rows.children ) {
        CHECK_FALSE( model.row( child ).pick );
    }

    // Marking one child is not enough to call the parent complete.
    model.toggle_row( rows.children[0], pickup::pickup_menu_model::toggle_mode::mark );
    CHECK( model.row( rows.children[0] ).pick );
    CHECK_FALSE( model.row( rows.parent ).all_children_picked );

    model.toggle_row( rows.children[1], pickup::pickup_menu_model::toggle_mode::mark );
    CHECK( model.row( rows.parent ).all_children_picked );
    CHECK_FALSE( model.row( rows.parent ).pick );

    model.toggle_row( rows.children[1], pickup::pickup_menu_model::toggle_mode::unmark );
    CHECK_FALSE( model.row( rows.parent ).all_children_picked );
}

TEST_CASE( "pickup menu direct wear and wield include children", "[pickup][pickup_menu]" )
{
    clear_all_state();
    pickup_testing_stack stack;
    add_parent_with_children( stack );
    auto model = make_model( pickup::flatten( pickup::stack_for_pickup_ui( iterators_of( stack ) ) ) );
    const parent_child_rows rows = find_parent_child_rows( model );
    REQUIRE( rows.children.size() == 2 );

    const auto items = pickup::direct_action_items( model, rows.parent );
    REQUIRE( items.size() == 3 );
    CHECK( items[0]->typeId() == itype_id( "backpack" ) );
    CHECK( items[1] != items[0] );
    CHECK( items[2] != items[0] );

    // The direct W/w path feeds these into optimize_pickup; the parent must stay
    // a single target carrying the children so a wield picks up everything at once.
    const std::vector<int> quantities( items.size(), 0 );
    const auto targets = pickup::optimize_pickup( items, quantities );
    REQUIRE( targets.size() == 1 );
    CHECK( targets.front().target.get() == items[0] );
    CHECK( targets.front().children.size() == 2 );
}

TEST_CASE( "pickup min quick path keeps its bound", "[pickup][pickup_menu]" )
{
    // min is the largest item count that skips the menu; 0 and -1 keep it open.
    CHECK_FALSE( pickup::within_min_quick_path( 1, 0 ) );
    CHECK( pickup::within_min_quick_path( 5, 5 ) );
    CHECK_FALSE( pickup::within_min_quick_path( 6, 5 ) );
    CHECK( pickup::within_min_quick_path( 5, 10 ) );
    CHECK_FALSE( pickup::within_min_quick_path( 5, -1 ) );
}

TEST_CASE( "pickup menu quantity, select all and load prediction", "[pickup][pickup_menu]" )
{
    clear_all_state();
    pickup_testing_stack stack;
    for( int i = 0; i < 21; i++ ) {
        stack.insert_with_return( item::spawn( "jeans" ) );
    }
    stack.insert_with_return( item::spawn( "longshirt" ) );
    REQUIRE( stack.size() == 22 );

    // Capture the iterators only after the stack is complete: each insert may
    // reallocate the vector behind them and dangle the ones captured earlier.
    const auto row_items = iterators_of( stack );
    std::vector<std::list<item_stack::iterator>> rows;
    rows.emplace_back( row_items.begin(), row_items.begin() + 20 );
    rows.emplace_back( std::list<item_stack::iterator>{ row_items[20] } );
    rows.emplace_back( std::list<item_stack::iterator>{ row_items[21] } );
    auto model = make_model( std::move( rows ) );
    REQUIRE( model.size() == 3 );
    REQUIRE( model.row( 0 ).stack.size() == 20 );

    // Digits accumulate into the quantity prefix and the next toggle consumes it.
    REQUIRE( model.accumulate_digit( '1' ) );
    REQUIRE( model.accumulate_digit( '2' ) );
    CHECK( model.has_quantity_input() );
    CHECK( model.quantity_input() == 12 );
    model.toggle_row( 0, pickup::pickup_menu_model::toggle_mode::mark );
    CHECK_FALSE( model.has_quantity_input() );
    CHECK( model.row( 0 ).pick );
    CHECK( model.row( 0 ).count == 12 );

    // Toggling again drops the explicit count.
    model.toggle_row( 0, pickup::pickup_menu_model::toggle_mode::flip );
    CHECK_FALSE( model.row( 0 ).pick );
    CHECK_FALSE( model.row( 0 ).count );

    // A typed zero resets the prefix instead of selecting a quantity.
    REQUIRE( model.accumulate_digit( '0' ) );
    CHECK_FALSE( model.has_quantity_input() );

    // Select all marks everything; pressing it again clears everything.
    std::vector<int> all{ 0, 1, 2 };
    model.select_all( all );
    CHECK( model.any_picked() );
    for( const int i : all ) {
        CHECK( model.row( static_cast<size_t>( i ) ).pick );
    }
    model.select_all( all );
    CHECK_FALSE( model.any_picked() );

    // A filtered subset being fully picked does not trigger the clear-all quirk.
    std::vector<int> subset{ 0, 1 };
    model.select_all( subset );
    model.select_all( subset );
    CHECK( model.row( 0 ).pick );
    CHECK( model.row( 1 ).pick );
    CHECK_FALSE( model.row( 2 ).pick );

    // Load prediction counts the selected stack size.
    const auto prediction = model.prediction( get_avatar() );
    const auto jeans = item::spawn_temporary( "jeans" );
    CHECK( prediction.weight - get_avatar().weight_carried() == jeans->weight() * 21 );
    CHECK( prediction.volume - get_avatar().volume_carried() == jeans->volume() * 21 );
}

TEST_CASE( "pickup menu commit plan respects partial quantities", "[pickup][pickup_menu]" )
{
    clear_all_state();
    pickup_testing_stack stack;
    stack.insert_with_return( item::spawn( "jeans" ) );
    stack.insert_with_return( item::spawn( "longshirt" ) );
    stack.insert_with_return( item::spawn( "backpack" ) );
    REQUIRE( stack.size() == 3 );

    // Group all three non-charged items into one row and pick only two of them.
    auto iters = iterators_of( stack );
    std::vector<std::list<item_stack::iterator>> rows;
    rows.emplace_back( iters.begin(), iters.end() );
    auto model = make_model( std::move( rows ) );
    REQUIRE( model.row( 0 ).stack.size() == 3 );
    REQUIRE( model.accumulate_digit( '2' ) );
    REQUIRE( model.quantity_input() == 2 );
    model.toggle_row( 0, pickup::pickup_menu_model::toggle_mode::mark );
    REQUIRE( model.row( 0 ).count == 2 );

    const auto plan = model.commit_plan();
    REQUIRE( plan.size() == 2 );
    CHECK( plan[0].quantity == 0 );
    CHECK( plan[1].quantity == 0 );
}

TEST_CASE( "pickup menu commit plan takes requested charges", "[pickup][pickup_menu]" )
{
    clear_all_state();
    pickup_testing_stack stack;
    stack.insert_with_return(
        item::spawn( "battery", calendar::start_of_cataclysm, item::default_charges_tag() ) );
    REQUIRE( stack.size() == 1 );
    REQUIRE( ( *stack.begin() )->count_by_charges() );
    REQUIRE( ( *stack.begin() )->charges >= 5 );

    auto model = make_model( one_row_per_item( iterators_of( stack ) ) );
    model.accumulate_digit( '5' );
    model.toggle_row( 0, pickup::pickup_menu_model::toggle_mode::mark );
    REQUIRE( model.row( 0 ).count == 5 );

    const auto plan = model.commit_plan();
    REQUIRE( plan.size() == 1 );
    CHECK( plan[0].quantity == 5 );
}
