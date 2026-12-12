#include "../src/map/map.h"
#include "avatar.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2_pickup.h"
#include "cata_imgui_ui2_shell.h"
#include "catch/catch.hpp"
#include "calendar.h"
#include "drop_token.h"
#include "game.h"
#include "input.h"
#include "item.h"
#include "item_stack.h"
#include "locations.h"
#include "pickup.h"
#include "pickup_menu.h"
#include "pickup_token.h"
#include "state_helpers.h"

#include <climits>
#include <limits>
#include <list>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

namespace
{

constexpr std::string_view legacy_pickup_chars =
    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ:;";

class pickup_panel_testing_stack: public item_stack
{
    public:
        pickup_panel_testing_stack(): item_stack( new location_vector<item>( new fake_item_location() ) ) {}
        ~pickup_panel_testing_stack() override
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

auto make_state( std::vector<std::list<item_stack::iterator>> rows, int rows_per_page = 10 )
-> ui2::pickup_panel::panel_state
{
    return ui2::pickup_panel::panel_state( {
        .rows = std::move( rows ),
        .rows_per_page = rows_per_page,
    } );
}

auto add_parent_with_children( pickup_panel_testing_stack &stack ) -> void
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

/// Restores the ImGui overlay and the shell after a case that brings them up
/// headless, so the next case starts from the same closed state. Every piece of
/// global state the case can touch is saved and put back, including the shell
/// bar the standalone open hides and the panel session a case may leave open;
/// the destructor runs on REQUIRE failures too, so a red case cannot leak it.
struct imgui_overlay_scope {
    imgui_overlay_scope()
        : was_open( cata_imgui::is_open() )
        , was_shell_bar_visible( ui2::shell::is_shell_bar_visible() ) {}
    ~imgui_overlay_scope() {
        ui2::shell::close_all();
        ui2::shell::set_shell_bar_visible( was_shell_bar_visible );
        // The panel rows hold item_stack iterators into the case's stack; that
        // stack dies with the case, so the session must not outlive it.
        ui2::pickup_panel::reset_session();
        if( cata_imgui::is_open() != was_open ) {
            cata_imgui::toggle();
        }
    }
    imgui_overlay_scope( const imgui_overlay_scope & ) = delete;
    auto operator=( const imgui_overlay_scope & ) -> imgui_overlay_scope & = delete;
    bool was_open;
    bool was_shell_bar_visible;
};

} // namespace

TEST_CASE( "pickup panel opens and closes around the same model", "[pickup][pickup_panel]" )
{
    clear_all_state();
    pickup_panel_testing_stack stack;
    stack.insert_with_return( item::spawn( "jeans" ) );
    stack.insert_with_return( item::spawn( "longshirt" ) );
    const auto rows = one_row_per_item( iterators_of( stack ) );

    REQUIRE( ui2::pickup_panel::open( { .rows = rows, .rows_per_page = 10 } ) );
    CHECK( ui2::pickup_panel::is_open() );
    CHECK_FALSE( ui2::pickup_panel::has_deferred_action() );

    ui2::pickup_panel::close();
    CHECK_FALSE( ui2::pickup_panel::is_open() );
    CHECK_FALSE( ui2::pickup_panel::has_deferred_action() );

    REQUIRE( ui2::pickup_panel::open( { .rows = rows, .rows_per_page = 10 } ) );
    CHECK( ui2::pickup_panel::is_open() );
    ui2::pickup_panel::reset_session();
    CHECK_FALSE( ui2::pickup_panel::is_open() );
}

TEST_CASE( "pickup panel letters, digits and two-letter codes drive the model",
           "[pickup][pickup_panel]" )
{
    clear_all_state();
    pickup_panel_testing_stack stack;
    for( int i = 0; i < 60; i++ ) {
        stack.insert_with_return( item::spawn( "jeans" ) );
    }
    REQUIRE( stack.size() == 60 );
    auto state = make_state( one_row_per_item( iterators_of( stack ) ) );
    REQUIRE( state.matches.size() == 60 );

    CHECK( ui2::pickup_panel::apply_letter( state, 'a' ) ==
           ui2::pickup_panel::effect::changed );
    CHECK( state.model.row( 0 ).pick );
    CHECK( state.viewport.selected == 0 );

    CHECK( ui2::pickup_panel::apply_letter( state, 'a' ) ==
           ui2::pickup_panel::effect::changed );
    CHECK_FALSE( state.model.row( 0 ).pick );

    // Digits accumulate into the quantity prefix. A row with one item cannot
    // hold 2, so the legacy rule resets the prefix and selects the whole row.
    CHECK( ui2::pickup_panel::apply_letter( state, '2' ) ==
           ui2::pickup_panel::effect::changed );
    REQUIRE( state.model.has_quantity_input() );
    CHECK( state.model.quantity_input() == 2 );
    CHECK( ui2::pickup_panel::apply_letter( state, 'b' ) ==
           ui2::pickup_panel::effect::changed );
    CHECK( state.model.row( 1 ).pick );
    CHECK_FALSE( state.model.row( 1 ).count );
    CHECK_FALSE( state.model.has_quantity_input() );

    // Two-letter codes address the pool exactly like the legacy formula.
    CHECK( ui2::pickup_panel::apply_two_chars( state, 'a', 'a' ) ==
           ui2::pickup_panel::effect::changed );
    CHECK( state.model.row( 54 ).pick );
    CHECK( state.viewport.selected == 54 );
    CHECK( ui2::pickup_panel::apply_two_chars( state, '?', 'a' ) ==
           ui2::pickup_panel::effect::none );
}

TEST_CASE( "pickup panel hides fully for F10 and recaptures on reopen",
           "[pickup][pickup_panel]" )
{
    clear_all_state();
    pickup_panel_testing_stack stack;
    stack.insert_with_return( item::spawn( "jeans" ) );
    stack.insert_with_return( item::spawn( "longshirt" ) );
    stack.insert_with_return( item::spawn( "backpack" ) );
    REQUIRE( stack.size() == 3 );
    const auto rows = one_row_per_item( iterators_of( stack ) );

    REQUIRE( ui2::pickup_panel::open( { .rows = rows, .rows_per_page = 10 } ) );
    REQUIRE( ui2::pickup_panel::active_state() != nullptr );
    CHECK( ui2::pickup_panel::active_state()->model.size() == 3 );

    // F10 hides the overlay while the world becomes playable. Choice (a): the
    // panel closes and drops every map iterator instead of keeping them alive.
    ui2::pickup_panel::on_overlay_hidden();
    CHECK_FALSE( ui2::pickup_panel::is_open() );
    CHECK( ui2::pickup_panel::active_state() == nullptr );
    CHECK_FALSE( ui2::pickup_panel::has_deferred_action() );

    // The world changed while the panel was gone; reopening must recapture.
    stack.insert_with_return( item::spawn( "longshirt" ) );
    stack.insert_with_return( item::spawn( "backpack" ) );
    REQUIRE( stack.size() == 5 );
    const auto fresh_rows = one_row_per_item( iterators_of( stack ) );
    REQUIRE( ui2::pickup_panel::open( { .rows = fresh_rows, .rows_per_page = 10 } ) );
    REQUIRE( ui2::pickup_panel::active_state() != nullptr );
    CHECK( ui2::pickup_panel::active_state()->model.size() == 5 );
    CHECK( ui2::pickup_panel::active_state()->matches.size() == 5 );
    ui2::pickup_panel::reset_session();
}

TEST_CASE( "pickup panel filters its hotkey pool before the first frame",
           "[pickup][pickup_panel]" )
{
    clear_all_state();
    pickup_panel_testing_stack stack;
    stack.insert_with_return( item::spawn( "jeans" ) );
    const auto rows = one_row_per_item( iterators_of( stack ) );

    REQUIRE( ui2::pickup_panel::open( { .rows = rows, .rows_per_page = 10 } ) );
    REQUIRE( ui2::pickup_panel::active_state() != nullptr );
    const auto &hotkeys = ui2::pickup_panel::active_state()->model.hotkeys();
    const auto &all = pickup::all_hotkey_chars();
    // Action bindings take letters out of the pool; the first label must already
    // use the filtered pool, not the unfiltered 54-character one.
    CHECK( hotkeys.chars() != all );
    CHECK( hotkeys.chars().size() < all.size() );
    REQUIRE( !hotkeys.chars().empty() );
    CHECK( hotkeys.label( 0 ) == std::string( 1, hotkeys.chars()[0] ) );
    ui2::pickup_panel::reset_session();
}

TEST_CASE( "pickup panel recomputes rows per page after a resize",
           "[pickup][pickup_panel]" )
{
    clear_all_state();
    pickup_panel_testing_stack stack;
    for( int i = 0; i < 25; i++ ) {
        stack.insert_with_return( item::spawn( "jeans" ) );
    }
    auto state = make_state( one_row_per_item( iterators_of( stack ) ), 10 );

    ui2::pickup_panel::apply_terminal_height( state, 60 );
    CHECK( state.viewport.maxitems == 25 );
    state.viewport.selected = 24;
    state.viewport.start = 20;
    ui2::pickup_panel::apply_terminal_height( state, 40 );
    CHECK( state.viewport.maxitems == 17 );
    CHECK( state.viewport.start == 17 );
    ui2::pickup_panel::apply_terminal_height( state, 20 );
    CHECK( state.viewport.maxitems == 9 );
    CHECK( state.viewport.start == 18 );
}

TEST_CASE( "pickup panel digit prefix becomes an explicit stack quantity",
           "[pickup][pickup_panel]" )
{
    clear_all_state();
    pickup_panel_testing_stack stack;
    for( int i = 0; i < 5; i++ ) {
        stack.insert_with_return( item::spawn( "jeans" ) );
    }
    const auto iters = iterators_of( stack );
    auto state = make_state( { std::list<item_stack::iterator>{ iters.begin(), iters.end() } } );
    REQUIRE( state.model.size() == 1 );
    REQUIRE( state.model.row( 0 ).stack.size() == 5 );

    CHECK( ui2::pickup_panel::apply_letter( state, '3' ) ==
           ui2::pickup_panel::effect::changed );
    CHECK( ui2::pickup_panel::apply_letter( state, 'a' ) ==
           ui2::pickup_panel::effect::changed );
    REQUIRE( state.model.row( 0 ).pick );
    REQUIRE( state.model.row( 0 ).count );
    CHECK( *state.model.row( 0 ).count == 3 );
    CHECK( state.model.commit_plan().size() == 3 );
}

TEST_CASE( "pickup panel keeps tab, page and description scroll semantics",
           "[pickup][pickup_panel]" )
{
    clear_all_state();
    pickup_panel_testing_stack stack;
    for( int i = 0; i < 25; i++ ) {
        stack.insert_with_return( item::spawn( "jeans" ) );
    }
    auto state = make_state( one_row_per_item( iterators_of( stack ) ), 10 );
    REQUIRE( state.matches.size() == 25 );

    // Tab = next page, Shift-Tab = previous page; they wrap like the legacy viewport.
    CHECK( ui2::pickup_panel::apply_action( state, "NEXT_TAB", 0 ) ==
           ui2::pickup_panel::effect::changed );
    CHECK( state.viewport.start == 10 );
    CHECK( state.viewport.selected == 10 );
    CHECK( ui2::pickup_panel::apply_action( state, "NEXT_TAB", 0 ) ==
           ui2::pickup_panel::effect::changed );
    CHECK( state.viewport.start == 20 );
    CHECK( ui2::pickup_panel::apply_action( state, "NEXT_TAB", 0 ) ==
           ui2::pickup_panel::effect::changed );
    CHECK( state.viewport.start == 0 );

    state.viewport.selected = 0;
    CHECK( ui2::pickup_panel::apply_action( state, "PREV_TAB", 0 ) ==
           ui2::pickup_panel::effect::changed );
    CHECK( state.viewport.start == 20 );
    CHECK( state.viewport.selected == 20 );

    // PgUp/PgDn scroll the item description, they never move the page.
    state.viewport.start = 0;
    state.viewport.selected = 0;
    state.scroll = 0;
    CHECK( ui2::pickup_panel::apply_action( state, "SCROLL_UP", 0 ) ==
           ui2::pickup_panel::effect::none );
    CHECK( state.scroll == 0 );
    CHECK( state.viewport.start == 0 );
    CHECK( ui2::pickup_panel::apply_action( state, "SCROLL_DOWN", 0 ) ==
           ui2::pickup_panel::effect::none );
    CHECK( state.scroll == 1 );
    CHECK( state.viewport.start == 0 );
    CHECK( state.viewport.selected == 0 );

    // Up/down wrap and scroll the row window, matching pickup_viewport.
    CHECK( ui2::pickup_panel::apply_action( state, "UP", 0 ) ==
           ui2::pickup_panel::effect::changed );
    CHECK( state.viewport.selected == 24 );
    CHECK( state.viewport.start == 20 );
    CHECK( state.scroll == 0 );
}

TEST_CASE( "pickup panel parent and child rows stay linked", "[pickup][pickup_panel]" )
{
    clear_all_state();
    pickup_panel_testing_stack stack;
    add_parent_with_children( stack );
    auto state = make_state( pickup::flatten( pickup::stack_for_pickup_ui( iterators_of( stack ) ) ) );

    auto parent = size_t{ 0 };
    std::vector<size_t> children;
    for( size_t i = 0; i < state.model.size(); i++ ) {
        if( state.model.row( i ).parent ) {
            children.push_back( i );
        } else if( !state.model.row( i ).children.empty() ) {
            parent = i;
        }
    }
    REQUIRE( children.size() == 2 );

    state.viewport.selected = static_cast<int>( parent );
    CHECK( ui2::pickup_panel::apply_action( state, "RIGHT", 0 ) ==
           ui2::pickup_panel::effect::changed );
    CHECK( state.model.row( parent ).pick );
    CHECK( state.model.row( parent ).all_children_picked );
    for( const size_t child : children ) {
        CHECK( state.model.row( child ).pick );
    }

    state.viewport.selected = static_cast<int>( children[0] );
    CHECK( ui2::pickup_panel::apply_action( state, "LEFT", 0 ) ==
           ui2::pickup_panel::effect::changed );
    CHECK_FALSE( state.model.row( children[0] ).pick );
    CHECK_FALSE( state.model.row( parent ).all_children_picked );
    CHECK( state.model.row( parent ).pick );
}

TEST_CASE( "pickup panel W and w request the immediate path for the selected row",
           "[pickup][pickup_panel]" )
{
    clear_all_state();
    pickup_panel_testing_stack stack;
    stack.insert_with_return( item::spawn( "jeans" ) );
    stack.insert_with_return( item::spawn( "longshirt" ) );
    auto state = make_state( one_row_per_item( iterators_of( stack ) ) );

    state.viewport.selected = 1;
    CHECK( ui2::pickup_panel::apply_action( state, "WEAR", 0 ) ==
           ui2::pickup_panel::effect::direct_wear );
    CHECK( ui2::pickup_panel::apply_action( state, "WIELD", 0 ) ==
           ui2::pickup_panel::effect::direct_wield );

    // Mouse clicks select and toggle the row, hover only selects it.
    CHECK( ui2::pickup_panel::apply_mouse_row( state, 0, false ) ==
           ui2::pickup_panel::effect::changed );
    CHECK( state.viewport.selected == 0 );
    CHECK_FALSE( state.model.row( 0 ).pick );
    state.scroll = 7;
    CHECK( ui2::pickup_panel::apply_mouse_row( state, 0, true ) ==
           ui2::pickup_panel::effect::changed );
    CHECK( state.model.row( 0 ).pick );
    CHECK( state.model.row( 1 ).pick == false );
    // Legacy SELECT resets the description scroll; hover alone leaves it.
    CHECK( state.scroll == 0 );
    state.scroll = 5;
    CHECK( ui2::pickup_panel::apply_mouse_row( state, 1, false ) ==
           ui2::pickup_panel::effect::changed );
    CHECK( state.scroll == 5 );
}

TEST_CASE( "pickup panel resolves all 18 registered actions and any-input fallback",
           "[pickup][pickup_panel]" )
{
    input_context ctxt( "PICKUP" );
    pickup::register_actions( ctxt );
    const auto expected = std::vector<std::string>{
        "UP", "DOWN", "RIGHT", "LEFT", "NEXT_TAB", "PREV_TAB", "SCROLL_UP",
        "SCROLL_DOWN", "MOUSE_MOVE", "SELECT", "CONFIRM", "SELECT_ALL", "QUIT",
        "ANY_INPUT", "HELP_KEYBINDINGS", "FILTER", "WEAR", "WIELD",
    };
    CHECK( ctxt.get_registered_actions_copy() == expected );

    const auto resolve = []( int key ) {
        return ui2::pickup_panel::resolve_action( input_event( key, input_event_t::keyboard ) );
    };
    CHECK( resolve( 'k' ) == "UP" );
    CHECK( resolve( 'j' ) == "DOWN" );
    CHECK( resolve( 'l' ) == "RIGHT" );
    CHECK( resolve( 'h' ) == "LEFT" );
    CHECK( resolve( '\t' ) == "NEXT_TAB" );
    CHECK( resolve( KEY_BTAB ) == "PREV_TAB" );
    CHECK( resolve( KEY_PPAGE ) == "SCROLL_UP" );
    CHECK( resolve( KEY_NPAGE ) == "SCROLL_DOWN" );
    CHECK( resolve( '\n' ) == "CONFIRM" );
    CHECK( resolve( ',' ) == "SELECT_ALL" );
    CHECK( resolve( KEY_ESCAPE ) == "QUIT" );
    CHECK( resolve( ' ' ) == "QUIT" );
    CHECK( resolve( '?' ) == "HELP_KEYBINDINGS" );
    CHECK( resolve( '/' ) == "FILTER" );
    CHECK( resolve( 'W' ) == "WEAR" );
    CHECK( resolve( 'w' ) == "WIELD" );
    // A row letter is not an action: it reaches ANY_INPUT with its raw char.
    CHECK( resolve( 'a' ) == "ANY_INPUT" );
    CHECK( resolve( '5' ) == "ANY_INPUT" );
    CHECK( resolve( '`' ) == "ANY_INPUT" );
    // The letter pool is still the legacy 54-character set.
    CHECK( pickup::all_hotkey_chars() == std::string( legacy_pickup_chars ) );
}

TEST_CASE( "pickup panel builds its state without an ImGui context",
           "[pickup][pickup_panel]" )
{
    clear_all_state();
    ui2::pickup_panel::reset_session();
    const imgui_overlay_scope overlay;
    pickup_panel_testing_stack stack;
    stack.insert_with_return( item::spawn( "jeans" ) );
    const auto rows = one_row_per_item( iterators_of( stack ) );

    // The test binary never creates an ImGui context, so this is exactly the
    // fresh-session state: the gate reports unavailable.
    REQUIRE_FALSE( cata_imgui::initialized() );
    CHECK_FALSE( ui2::pickup_panel::available() );
    CHECK_FALSE( pickup::uses_imgui_panel() );

    // open() only builds the state; it never raises the overlay on its own, so
    // there is no second judgment that could disagree with the caller.
    REQUIRE( ui2::pickup_panel::open( { .rows = rows, .rows_per_page = 10 } ) );
    CHECK( ui2::pickup_panel::is_open() );
    CHECK( cata_imgui::is_open() == overlay.was_open );
    CHECK( ui2::shell::is_shell_bar_visible() == overlay.was_shell_bar_visible );
}

TEST_CASE( "pickup keeps the legacy window when the overlay is unavailable",
           "[pickup][pickup_panel]" )
{
    clear_all_state();
    ui2::pickup_panel::reset_session();
    const imgui_overlay_scope overlay;
    pickup_panel_testing_stack stack;
    stack.insert_with_return( item::spawn( "jeans" ) );
    const auto rows = one_row_per_item( iterators_of( stack ) );

    REQUIRE_FALSE( ui2::pickup_panel::available() );
    REQUIRE_FALSE( pickup::uses_imgui_panel() );

    // The production call with the gate answer the caller really computed.
    // false is the legacy branch: the caller falls through to the window, and
    // the panel must not have swallowed the screen on the way there.
    CHECK_FALSE( pickup::try_open_imgui_panel( {
        .rows = rows,
        .source = pickup::pickup_source::ground,
        .panel_available = false,
    } ) );
    CHECK_FALSE( ui2::pickup_panel::is_open() );
    CHECK( ui2::pickup_panel::active_state() == nullptr );
    CHECK( cata_imgui::is_open() == overlay.was_open );
}

TEST_CASE( "pickup hands the screen to the panel when the gate reports available",
           "[pickup][pickup_panel]" )
{
    clear_all_state();
    ui2::pickup_panel::reset_session();
    const imgui_overlay_scope overlay;
    pickup_panel_testing_stack stack;
    stack.insert_with_return( item::spawn( "jeans" ) );
    const auto rows = one_row_per_item( iterators_of( stack ) );

    // The test stands in for a live overlay: it tells the branch chooser that
    // the gate passed. Production always passes uses_imgui_panel(), never a
    // constant. Taking the panel must also raise the overlay, or the pickup
    // screen would vanish; open_standalone hides the shell bar while it does.
    REQUIRE_FALSE( cata_imgui::initialized() );
    REQUIRE( pickup::try_open_imgui_panel( {
        .rows = rows,
        .source = pickup::pickup_source::ground,
        .panel_available = true,
    } ) );
    CHECK( ui2::pickup_panel::is_open() );
    CHECK( ui2::pickup_panel::active_state() != nullptr );
    CHECK( cata_imgui::is_open() );
    CHECK_FALSE( ui2::shell::is_shell_bar_visible() );
}
