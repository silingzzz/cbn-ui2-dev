#include <imgui.h>
#include <imgui_internal.h>
#include <SDL3/SDL.h>

#include "../src/map/map.h"
#include "action.h"
#include "avatar.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_pickup.h"
#include "cata_imgui_ui2_shell.h"
#include "catch/catch.hpp"
#include "cata_utility.h"
#include "calendar.h"
#include "drop_token.h"
#include "game.h"
#include "input.h"
#include "item.h"
#include "item_stack.h"
#include "locations.h"
#include "output.h"
#include "pickup.h"
#include "pickup_menu.h"
#include "pickup_token.h"
#include "state_helpers.h"
#include "ui2_runtime_fixture.h"

#include <algorithm>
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

/// The draw path reads the selected item's temperature, and a fake location
/// debugmsgs on `where()`; a temp location reports `character` and stays
/// deterministic without a map tile.
class pickup_panel_draw_stack: public pickup_panel_testing_stack
{
    public:
        pickup_panel_draw_stack() {
            delete items;
            items = new location_vector<item>( new temp_item_location() );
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

/// Throwaway ImGui context for tests that must run the real panel. There is no
/// renderer backend here, so the font atlas is built by hand: NewFrame would
/// otherwise dereference a null font. The context is destroyed and the caller's
/// context restored in the destructor, so a failing REQUIRE cannot leak it.
struct pickup_imgui_test_context {
    ImGuiContext *previous = ImGui::GetCurrentContext();
    ImGuiContext *context = ImGui::CreateContext();
    unsigned char *font_pixels = nullptr;

    pickup_imgui_test_context() {
        if( context == nullptr ) {
            return;
        }
        ImGuiIO &io = ImGui::GetIO();
        io.DisplaySize = ImVec2( 1280.0f, 800.0f );
        io.DeltaTime = 1.0f / 60.0f;
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        int atlas_width = 0;
        int atlas_height = 0;
        io.Fonts->GetTexDataAsRGBA32( &font_pixels, &atlas_width, &atlas_height );
        io.Fonts->SetTexID( static_cast<ImTextureID>( 1 ) );
    }

    ~pickup_imgui_test_context() {
        if( context != nullptr ) {
            ImGui::DestroyContext( context );
        }
        if( previous != nullptr ) {
            ImGui::SetCurrentContext( previous );
        }
    }

    pickup_imgui_test_context( const pickup_imgui_test_context & ) = delete;
    auto operator=( const pickup_imgui_test_context & ) -> pickup_imgui_test_context & = delete;

    auto valid() const -> bool {
        return context != nullptr && font_pixels != nullptr;
    }
};

auto picked_row_count( const ui2::pickup_panel::panel_state &state ) -> int
{
    return static_cast<int>( std::ranges::count_if(
                                 state.model.rows(),
                                 []( const pickup::pickup_row &row ) { return row.pick; } ) );
}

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

TEST_CASE( "pickup key bar follows the row, checked count and table state",
           "[pickup][ui]" )
{
    namespace pp = ui2::pickup_panel;
    clear_all_state();
    pickup_panel_testing_stack stack;
    stack.insert_with_return( item::spawn( "jeans" ) );
    stack.insert_with_return( item::spawn( "longshirt" ) );
    auto state = make_state( one_row_per_item( iterators_of( stack ) ) );

    const pp::keybar_context idle = pp::keybar_context_of( state );
    REQUIRE( idle.has_rows );
    REQUIRE_FALSE( idle.selected_picked );
    REQUIRE( idle.checked == 0 );
    // An unpicked row offers Right/Mark; Left/Unmark is not "available".
    CHECK( pp::key_handles( pp::key_id::mark, idle ) );
    CHECK_FALSE( pp::key_handles( pp::key_id::unmark, idle ) );
    CHECK( pp::key_handles( pp::key_id::confirm_none, idle ) );
    CHECK_FALSE( pp::key_handles( pp::key_id::confirm_pick, idle ) );
    const std::string idle_text = pp::keybar_text( idle );
    CHECK( idle_text.find( "取消标记" ) == std::string::npos );
    CHECK( idle_text.find( "结束" ) != std::string::npos );

    // Fixed group order: navigation, row actions, batch, panel. A context
    // change may only add or remove inside a group.
    auto last_group = -1;
    for( const pp::key_entry &entry : pp::keybar_entries( idle ) ) {
        const auto group = static_cast<int>( entry.group );
        CHECK( group >= last_group );
        last_group = group;
    }

    // Mark the selected row through the real dispatch, then the same context
    // the bar reads flips to Unmark and the checked count in the bar text.
    REQUIRE( pp::apply_action( state, "RIGHT", 0 ) == pp::effect::changed );
    const pp::keybar_context picked = pp::keybar_context_of( state );
    REQUIRE( picked.checked == 1 );
    REQUIRE( picked.selected_picked );
    CHECK_FALSE( pp::key_handles( pp::key_id::mark, picked ) );
    CHECK( pp::key_handles( pp::key_id::unmark, picked ) );
    CHECK_FALSE( pp::key_handles( pp::key_id::confirm_none, picked ) );
    CHECK( pp::key_handles( pp::key_id::confirm_pick, picked ) );
    const std::string picked_text = pp::keybar_text( picked );
    CHECK( picked_text.find( "取消标记" ) != std::string::npos );
    CHECK( picked_text.find( "拿取 1 件" ) != std::string::npos );
    CHECK( picked_text.find( "结束" ) == std::string::npos );

    // With the F1 table up only the panel keys remain, in the same groups.
    pp::keybar_context help = picked;
    help.help_open = true;
    const std::string help_text = pp::keybar_text( help );
    CHECK( help_text.find( "键位表" ) != std::string::npos );
    CHECK( help_text.find( "关闭键位表" ) != std::string::npos );
    CHECK( help_text.find( "取消标记" ) == std::string::npos );
    for( const pp::key_entry &entry : pp::keybar_entries( help ) ) {
        CHECK( ( entry.id == pp::key_id::help_keys ||
                 entry.id == pp::key_id::dismiss ||
                 entry.id == pp::key_id::hide_overlay ) );
    }

    // No rows means no key to advertise except the overlay's own F10.
    const pp::keybar_context empty;
    CHECK_FALSE( pp::key_handles( pp::key_id::nav_up, empty ) );
    CHECK_FALSE( pp::key_handles( pp::key_id::help_keys, empty ) );
    CHECK( pp::keybar_entries( empty ).size() == 1 );
    CHECK( pp::keybar_entries( empty ).front().id == pp::key_id::hide_overlay );
}

TEST_CASE( "pickup F1 key table closes without moving selection checks or scroll",
           "[pickup][ui]" )
{
    namespace pp = ui2::pickup_panel;
    pickup_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    clear_all_state();
    pp::reset_session();

    pickup_panel_draw_stack stack;
    for( int i = 0; i < 25; i++ ) {
        stack.insert_with_return( item::spawn( "jeans" ) );
    }
    const auto rows = one_row_per_item( iterators_of( stack ) );
    REQUIRE( pp::open( { .rows = rows, .rows_per_page = 10 } ) );

    const auto frame = []() {
        ImGui::NewFrame();
        ui2::pickup_panel::draw();
        ImGui::EndFrame();
    };
    frame();

    // Move the selection, check one row and scroll the description away from
    // zero so "unchanged" is a real assertion.
    const std::string first_letter = pp::active_state()->model.hotkeys().label( 0 );
    REQUIRE_FALSE( first_letter.empty() );
    REQUIRE( pp::handle_text( first_letter.c_str() ) );
    REQUIRE( pp::handle_key( SDLK_DOWN, false, false ) );
    REQUIRE( pp::handle_key( SDLK_DOWN, false, false ) );
    REQUIRE( pp::handle_key( SDLK_PAGEDOWN, false, false ) );
    frame();

    const pp::panel_state *before = pp::active_state();
    REQUIRE( before != nullptr );
    const int selected_before = before->viewport.selected;
    const int start_before = before->viewport.start;
    const int scroll_before = before->scroll;
    const int picked_before = picked_row_count( *before );
    REQUIRE( selected_before == 2 );
    REQUIRE( picked_before == 1 );
    REQUIRE( scroll_before > 0 );

    // F1 opens the table; the bar behind it lists only the panel keys.
    REQUIRE( pp::handle_key( SDLK_F1, false, false ) );
    frame();
    frame();
    CHECK( pp::keys_help_open() );
    CHECK( pp::keybar_shown_text().find( "F1" ) != std::string::npos );
    CHECK( pp::keybar_shown_text().find( "关闭键位表" ) != std::string::npos );
    CHECK( pp::keybar_shown_text().find( "取消标记" ) == std::string::npos );
    REQUIRE( pp::active_state() != nullptr );
    CHECK( pp::active_state()->viewport.selected == selected_before );
    CHECK( pp::active_state()->viewport.start == start_before );
    CHECK( pp::active_state()->scroll == scroll_before );
    CHECK( picked_row_count( *pp::active_state() ) == picked_before );

    // Esc closes only the table: the panel stays, and the three states survive.
    REQUIRE( pp::handle_key( SDLK_ESCAPE, false, false ) );
    frame();
    frame();
    CHECK_FALSE( pp::keys_help_open() );
    REQUIRE( pp::active_state() != nullptr );
    CHECK( pp::active_state()->viewport.selected == selected_before );
    CHECK( pp::active_state()->viewport.start == start_before );
    CHECK( pp::active_state()->scroll == scroll_before );
    CHECK( picked_row_count( *pp::active_state() ) == picked_before );
    CHECK( pp::is_open() );
    pp::reset_session();
}

TEST_CASE( "pickup F1 table ends with all bindings and unwinds one layer",
           "[pickup][ui]" )
{
    namespace pp = ui2::pickup_panel;
    pickup_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    // Production sets this in cata_imgui::init; a bare test context does not, so
    // Tab/Enter keyboard navigation is exercised here deliberately.
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    clear_all_state();
    pp::reset_session();

    pickup_panel_draw_stack stack;
    for( int i = 0; i < 25; i++ ) {
        stack.insert_with_return( item::spawn( "jeans" ) );
    }
    const auto rows = one_row_per_item( iterators_of( stack ) );
    REQUIRE( pp::open( { .rows = rows, .rows_per_page = 10 } ) );

    const auto frame = []() {
        ImGui::NewFrame();
        ui2::pickup_panel::draw();
        ImGui::EndFrame();
    };
    frame();

    // Real panel state to protect: a moved selection, a check and a scrolled
    // description, so "unchanged" is an assertion and not a default.
    const std::string first_letter = pp::active_state()->model.hotkeys().label( 0 );
    REQUIRE_FALSE( first_letter.empty() );
    REQUIRE( pp::handle_text( first_letter.c_str() ) );
    REQUIRE( pp::handle_key( SDLK_DOWN, false, false ) );
    REQUIRE( pp::handle_key( SDLK_DOWN, false, false ) );
    REQUIRE( pp::handle_key( SDLK_PAGEDOWN, false, false ) );
    frame();

    const pp::panel_state *before = pp::active_state();
    REQUIRE( before != nullptr );
    const int selected_before = before->viewport.selected;
    const int start_before = before->viewport.start;
    const int scroll_before = before->scroll;
    const int picked_before = picked_row_count( *before );
    REQUIRE( picked_before == 1 );
    REQUIRE( scroll_before > 0 );

    // The table ends with the all-bindings row, and that row is not a key: the
    // bar and the dispatch never see it.
    const pp::key_entry footer = pp::key_table_all_bindings();
    CHECK( footer.id == pp::key_id::all_bindings );
    CHECK( footer.action == "全部键位…" );
    CHECK( pp::key_catalog().back().id == pp::key_id::all_bindings );
    CHECK_FALSE( pp::key_handles( pp::key_id::all_bindings,
                                  pp::keybar_context_of( *pp::active_state() ) ) );

    REQUIRE( pp::handle_key( SDLK_F1, false, false ) );
    frame();
    frame();
    REQUIRE( pp::keys_help_open() );

    // Tab reaches the last row and highlights it, Enter activates it. The row is
    // drawn in the popup window itself, so that window owns its ImGui id.
    ImGuiWindow *table = nullptr;
    for( ImGuiWindow *window : ImGui::GetCurrentContext()->Windows ) {
        if( std::string( window->Name ).find( "键位表" ) != std::string::npos ) {
            table = window;
            break;
        }
    }
    REQUIRE( table != nullptr );
    const std::string footer_label =
        std::string( footer.action ) + "##pickup_all_bindings";
    const ImGuiID footer_id = table->GetID( footer_label.c_str() );
    REQUIRE( footer_id != 0 );
    const auto nav_on_footer = [&]() {
        return ImGui::GetCurrentContext()->NavId == footer_id;
    };
    // The popup puts the ring on its first item with the highlight hidden. One
    // Tab is what a player presses to see and confirm that focus.
    CHECK( nav_on_footer() );
    io.AddKeyEvent( ImGuiKey_Tab, true );
    frame();
    io.AddKeyEvent( ImGuiKey_Tab, false );
    frame();
    CHECK( nav_on_footer() );
    CHECK( ImGui::GetCurrentContext()->NavCursorVisible );
    io.AddKeyEvent( ImGuiKey_Enter, true );
    frame();
    io.AddKeyEvent( ImGuiKey_Enter, false );
    frame();
    CHECK( pp::all_bindings_pending() );
    CHECK_FALSE( pp::keys_help_open() );

    // The legacy screen returned: the table comes back and the panel never
    // moved, so Escape can unwind one layer at a time.
    pp::reopen_key_table_after_all_bindings();
    frame();
    frame();
    CHECK( pp::keys_help_open() );
    CHECK_FALSE( pp::all_bindings_pending() );
    REQUIRE( pp::active_state() != nullptr );
    CHECK( pp::active_state()->viewport.selected == selected_before );
    CHECK( pp::active_state()->viewport.start == start_before );
    CHECK( pp::active_state()->scroll == scroll_before );
    CHECK( picked_row_count( *pp::active_state() ) == picked_before );

    // Esc closes only the table: the panel stays with all three states intact.
    REQUIRE( pp::handle_key( SDLK_ESCAPE, false, false ) );
    frame();
    frame();
    CHECK_FALSE( pp::keys_help_open() );
    CHECK( pp::is_open() );
    REQUIRE( pp::active_state() != nullptr );
    CHECK( pp::active_state()->viewport.selected == selected_before );
    CHECK( pp::active_state()->viewport.start == start_before );
    CHECK( pp::active_state()->scroll == scroll_before );
    CHECK( picked_row_count( *pp::active_state() ) == picked_before );

    pp::reset_session();
}

TEST_CASE( "pickup F1 table keeps production native ImGui keyboard navigation",
           "[pickup][ui][overlay_kb]" )
{
    namespace pp = ui2::pickup_panel;
    clear_all_state();
    ui2_test::cata_imgui_runtime_fixture runtime;
    REQUIRE( runtime.valid() );
    REQUIRE( ( ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_NavEnableKeyboard ) != 0 );
    ui2::all_bindings::abandon_request();
    ui2::all_bindings::take_reopen_request();
    pp::reset_session();

    pickup_panel_draw_stack stack;
    stack.insert_with_return( item::spawn( "jeans" ) );
    stack.insert_with_return( item::spawn( "longshirt" ) );
    const auto rows = one_row_per_item( iterators_of( stack ) );
    const auto cleanup = on_out_of_scope( []() {
        ui2::all_bindings::abandon_request();
        ui2::all_bindings::take_reopen_request();
        pp::reset_session();
        ui2::shell::close_all();
        ui2::shell::reset_session();
    } );
    REQUIRE( pp::open( { .rows = rows, .rows_per_page = 10 } ) );
    runtime.render();
    runtime.render();

    const auto press_key = [&runtime]( SDL_Keycode key, SDL_Scancode scancode ) {
        const SDL_Event down = ui2_test::make_key_event( runtime.window, SDL_EVENT_KEY_DOWN,
                                key, scancode );
        const bool consumed = cata_imgui::process_event( down );
        runtime.render();
        const SDL_Event up = ui2_test::make_key_event( runtime.window, SDL_EVENT_KEY_UP,
                              key, scancode );
        cata_imgui::process_event( up );
        runtime.render();
        return consumed;
    };

    REQUIRE( press_key( SDLK_F1, SDL_SCANCODE_F1 ) );
    REQUIRE( pp::keys_help_open() );
    runtime.render();
    ImGuiWindow *table = nullptr;
    for( ImGuiWindow *window : ImGui::GetCurrentContext()->Windows ) {
        if( window != nullptr && window->Active &&
            std::string( window->Name ).find( "键位表" ) != std::string::npos ) {
            table = window;
            break;
        }
    }
    REQUIRE( table != nullptr );
    const pp::key_entry footer = pp::key_table_all_bindings();
    const std::string footer_label =
        std::string( footer.action ) + "##pickup_all_bindings";
    const ImGuiID footer_id = table->GetID( footer_label.c_str() );
    REQUIRE( footer_id != 0 );
    const auto nav_on_footer = [footer_id]() {
        return ImGui::GetCurrentContext() != nullptr &&
               ImGui::GetCurrentContext()->NavId == footer_id;
    };
    // The popup initially focuses the only button with the highlight hidden;
    // one Tab is what a player presses to reveal the ring.
    press_key( SDLK_TAB, SDL_SCANCODE_TAB );
    for( int step = 0; step < 4 && !nav_on_footer(); ++step ) {
        press_key( SDLK_TAB, SDL_SCANCODE_TAB );
    }
    REQUIRE( nav_on_footer() );
    CHECK( ImGui::GetCurrentContext()->NavCursorVisible );
    REQUIRE( press_key( SDLK_RETURN, SDL_SCANCODE_RETURN ) );
    CHECK( pp::all_bindings_pending() );
    CHECK_FALSE( pp::keys_help_open() );
}

TEST_CASE( "pickup all bindings row adds no keybinding", "[pickup][ui]" )
{
    namespace pp = ui2::pickup_panel;
    const pp::key_entry footer = pp::key_table_all_bindings();
    CHECK( footer.action == "全部键位…" );
    CHECK( footer.input_action.empty() );
    CHECK( footer.raw_char == '\0' );

    const pp::keybar_context contexts[] = {
        {},
        { .has_rows = true },
        { .has_rows = true, .selected_picked = true, .checked = 2 },
        { .has_rows = true, .help_open = true },
    };
    for( const pp::keybar_context &context : contexts ) {
        CHECK_FALSE( pp::key_handles( pp::key_id::all_bindings, context ) );
        const std::vector<pp::key_entry> bar = pp::keybar_entries( context );
        CHECK( std::ranges::find( bar, pp::key_id::all_bindings, &pp::key_entry::id ) ==
               bar.end() );
    }

    // Activating the row queues only the legacy screen; it must not bind a new
    // key. The help action still belongs to the F1 row, and the global "?"
    // binding is exactly what it was before the row existed.
    const input_context pickup_before( "PICKUP" );
    const std::string pickup_desc_before = pickup_before.get_desc( "HELP_KEYBINDINGS", 1 );
    REQUIRE_FALSE( pickup_desc_before.empty() );
    pp::activate_key_table_all_bindings();
    CHECK( pp::all_bindings_pending() );
    pp::reopen_key_table_after_all_bindings();
    CHECK_FALSE( pp::all_bindings_pending() );
    const input_context pickup_after( "PICKUP" );
    CHECK( pickup_after.get_desc( "HELP_KEYBINDINGS", 1 ) == pickup_desc_before );

    const std::optional<pp::key_id> help_key =
        pp::key_for_action( "HELP_KEYBINDINGS", 0, { .has_rows = true } );
    REQUIRE( help_key.has_value() );
    CHECK( *help_key == pp::key_id::help_keys );

    CHECK( action_ident( ACTION_KEYBINDINGS ) == "HELP_KEYBINDINGS" );
    const input_context default_mode( "DEFAULTMODE" );
    CHECK( default_mode.get_desc( "HELP_KEYBINDINGS", 1 ) == "?" );
    pp::reset_session();
}

TEST_CASE( "pickup key bar and dispatch share one key predicate", "[pickup][ui]" )
{
    namespace pp = ui2::pickup_panel;
    clear_all_state();
    pickup_panel_testing_stack stack;
    for( int i = 0; i < 25; i++ ) {
        stack.insert_with_return( item::spawn( "jeans" ) );
    }
    auto state = make_state( one_row_per_item( iterators_of( stack ) ), 10 );

    const pp::keybar_context contexts[] = {
        pp::keybar_context_of( state ),
        { .has_rows = true, .selected_picked = false, .checked = 1 },
        { .has_rows = true, .selected_picked = true, .checked = 1 },
        { .has_rows = false },
        { .has_rows = true, .selected_picked = true, .checked = 2, .help_open = true },
    };
    for( const pp::keybar_context &context : contexts ) {
        const std::vector<pp::key_entry> shown = pp::keybar_entries( context );
        const std::string text = pp::keybar_text( context );
        for( const pp::key_entry &entry : shown ) {
            // Every advertised key is handled by the shared predicate...
            CHECK( pp::key_handles( entry.id, context ) );
            // ...and its dispatch action maps back to that same entry.
            if( !entry.input_action.empty() ) {
                CHECK( pp::key_for_action( entry.input_action, entry.raw_char, context ) ==
                       entry.id );
                CHECK( pp::key_handles_action( entry.input_action, entry.raw_char, context ) );
            }
            if( entry.bar_action.find( "%d" ) == std::string::npos ) {
                CHECK( text.find( entry.bar_action ) != std::string::npos );
            }
        }
        // Nothing the bar omits is accepted by the same predicate.
        for( const pp::key_entry &entry : pp::key_catalog() ) {
            if( std::ranges::find( shown, entry.id, &pp::key_entry::id ) == shown.end() ) {
                CHECK_FALSE( pp::key_handles( entry.id, context ) );
            }
        }
    }

    // The gate really decides dispatch: after the selected row is picked the
    // bar swaps Mark for Unmark, and Right is refused while Left runs.
    REQUIRE( pp::apply_action( state, "RIGHT", 0 ) == pp::effect::changed );
    const pp::keybar_context picked = pp::keybar_context_of( state );
    CHECK_FALSE( pp::key_handles_action( "RIGHT", 0, picked ) );
    CHECK( pp::apply_action( state, "RIGHT", 0 ) == pp::effect::none );
    CHECK( pp::key_handles_action( "LEFT", 0, picked ) );
    CHECK( pp::apply_action( state, "LEFT", 0 ) == pp::effect::changed );
    CHECK_FALSE( picked_row_count( state ) > 0 );
}

TEST_CASE( "pickup row action catalog is shared by inline bar and context menu",
           "[pickup][ui]" )
{
    namespace pp = ui2::pickup_panel;
    pickup_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    imgui_overlay_scope cleanup;
    clear_all_state();
    pp::reset_session();

    pickup_panel_draw_stack stack;
    stack.insert_with_return( item::spawn( "jeans" ) );
    stack.insert_with_return( item::spawn( "longshirt" ) );
    const auto rows = one_row_per_item( iterators_of( stack ) );
    REQUIRE( pp::open( { .rows = rows, .rows_per_page = 10 } ) );

    const auto frame = []() {
        ImGui::NewFrame();
        ui2::pickup_panel::draw();
        ImGui::EndFrame();
    };
    const auto check_same_source = []( const std::vector<pp::row_action_item> &inline_items,
    const std::vector<pp::row_action_item> &menu_items ) {
        REQUIRE( inline_items.size() == menu_items.size() );
        for( std::size_t i = 0; i < inline_items.size(); ++i ) {
            INFO( "row action index " << i );
            CHECK( inline_items[i].id == menu_items[i].id );
            CHECK( inline_items[i].action_id == menu_items[i].action_id );
            CHECK( inline_items[i].label == menu_items[i].label );
            CHECK( inline_items[i].enabled == menu_items[i].enabled );
            CHECK( inline_items[i].reason == menu_items[i].reason );
        }
    };

    frame();
    const pp::row_action_query unpicked_query = pp::inline_row_action_query_for_test();
    REQUIRE( unpicked_query.has_rows );
    REQUIRE( unpicked_query.has_selected_row );
    REQUIRE_FALSE( unpicked_query.selected_picked );
    const std::vector<pp::row_action_item> unpicked_inline =
        pp::inline_row_actions_for_test();
    const std::vector<pp::row_action_item> unpicked_menu =
        pp::context_menu_row_actions( unpicked_query );
    check_same_source( unpicked_inline, unpicked_menu );
    REQUIRE( unpicked_inline.size() == 4 );
    CHECK( unpicked_inline[0].id == pp::row_action_id::mark );
    CHECK( unpicked_inline[0].action_id == "mark" );
    CHECK( unpicked_inline[0].enabled );
    CHECK( unpicked_inline[1].id == pp::row_action_id::unmark );
    CHECK_FALSE( unpicked_inline[1].enabled );
    CHECK_FALSE( unpicked_inline[1].reason.empty() );
    CHECK( unpicked_inline[2].id == pp::row_action_id::wear );
    CHECK( unpicked_inline[2].enabled );
    CHECK( unpicked_inline[3].id == pp::row_action_id::wield );
    CHECK( unpicked_inline[3].enabled );

    // Mark through the real event-layer dispatch, then the same action list
    // swaps availability while inline and menu stay proven identical.
    REQUIRE( pp::handle_key( SDLK_RIGHT, false, false ) );
    frame();
    const pp::row_action_query picked_query = pp::inline_row_action_query_for_test();
    REQUIRE( picked_query.selected_picked );
    const std::vector<pp::row_action_item> picked_inline =
        pp::inline_row_actions_for_test();
    const std::vector<pp::row_action_item> picked_menu =
        pp::context_menu_row_actions( picked_query );
    check_same_source( picked_inline, picked_menu );
    CHECK_FALSE( picked_inline[0].enabled );
    CHECK_FALSE( picked_inline[0].reason.empty() );
    CHECK( picked_inline[1].enabled );
    CHECK( std::string( picked_inline[0].label ) ==
           std::string( unpicked_inline[0].label ) );

    pp::reset_session();
}

TEST_CASE( "pickup filtered row action query accepts source index past matches size",
           "[pickup][ui]" )
{
    namespace pp = ui2::pickup_panel;
    struct pickup_row_action_cleanup {
        ~pickup_row_action_cleanup() {
            ui2::pickup_panel::reset_session();
        }
    } cleanup;
    clear_all_state();
    pp::reset_session();

    pickup_panel_testing_stack stack;
    stack.insert_with_return( item::spawn( "jeans" ) );
    stack.insert_with_return( item::spawn( "longshirt" ) );
    stack.insert_with_return( item::spawn( "rag" ) );
    auto state = make_state( one_row_per_item( iterators_of( stack ) ) );
    REQUIRE( pp::apply_filter( state, "rag" ) );
    REQUIRE( state.matches.size() == 1 );
    const int selected_source = pp::selected_true_index( state );
    REQUIRE( selected_source >= static_cast<int>( state.matches.size() ) );
    REQUIRE( selected_source >= 0 );

    // The filtered list has one display row whose source index is 2, past
    // matches.size(). That is still a selected row, so Mark and the menu query
    // must not treat it as unavailable.
    const pp::row_action_query query = pp::row_action_query_of( state );
    REQUIRE( query.has_rows );
    REQUIRE( query.has_selected_row );
    REQUIRE_FALSE( query.selected_picked );
    const std::vector<pp::row_action_item> inline_items =
        pp::row_action_items( pp::row_action_offers( query ) );
    const std::vector<pp::row_action_item> menu_items =
        pp::context_menu_row_actions( query );
    REQUIRE( inline_items.size() == menu_items.size() );
    for( std::size_t i = 0; i < inline_items.size(); ++i ) {
        INFO( "filtered row action index " << i );
        CHECK( inline_items[i].id == menu_items[i].id );
        CHECK( inline_items[i].action_id == menu_items[i].action_id );
        CHECK( inline_items[i].label == menu_items[i].label );
        CHECK( inline_items[i].enabled == menu_items[i].enabled );
        CHECK( inline_items[i].reason == menu_items[i].reason );
    }
    REQUIRE( inline_items.size() == 4 );
    CHECK( inline_items[0].id == pp::row_action_id::mark );
    CHECK( inline_items[0].enabled );
    CHECK( inline_items[1].id == pp::row_action_id::unmark );
    CHECK_FALSE( inline_items[1].enabled );
    CHECK_FALSE( inline_items[1].reason.empty() );

    REQUIRE( pp::activate_row_action( query, state, pp::row_action_id::mark ) ==
             pp::effect::changed );
    REQUIRE( picked_row_count( state ) == 1 );
    const pp::row_action_query picked_query = pp::row_action_query_of( state );
    CHECK( picked_query.has_selected_row );
    CHECK( picked_query.selected_picked );
    const std::vector<pp::row_action_item> picked_menu =
        pp::context_menu_row_actions( picked_query );
    REQUIRE( picked_menu.size() == 4 );
    CHECK_FALSE( picked_menu[0].enabled );
    CHECK_FALSE( picked_menu[0].reason.empty() );
    CHECK( picked_menu[1].enabled );
    REQUIRE( pp::activate_row_action( picked_query, state, pp::row_action_id::unmark ) ==
             pp::effect::changed );
    CHECK( picked_row_count( state ) == 0 );
}

TEST_CASE( "pickup row context menu shares inline action catalog and activates entries",
           "[pickup][ui]" )
{
    namespace pp = ui2::pickup_panel;
    pickup_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    imgui_overlay_scope cleanup;
    clear_all_state();
    pp::reset_session();

    pickup_panel_draw_stack stack;
    stack.insert_with_return( item::spawn( "jeans" ) );
    stack.insert_with_return( item::spawn( "longshirt" ) );
    stack.insert_with_return( item::spawn( "rag" ) );
    const auto rows = one_row_per_item( iterators_of( stack ) );
    REQUIRE( pp::open( { .rows = rows, .rows_per_page = 10 } ) );

    ImGuiIO &io = ImGui::GetIO();
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::pickup_panel::draw();
        ImGui::EndFrame();
    };
    const auto click_button = [&]( ImGuiMouseButton button, float x, float y ) {
        io.AddMousePosEvent( x, y );
        io.AddMouseButtonEvent( button, true );
        frame();
        io.AddMouseButtonEvent( button, false );
        frame();
    };
    const auto row_rect = [&]( int display_row ) -> pp::context_menu_rect {
        const std::vector<pp::pickup_row_rect> &rects = pp::row_rects_for_test();
        const auto found = std::ranges::find( rects, display_row,
                                              &pp::pickup_row_rect::display_row );
        REQUIRE( found != rects.end() );
        return found->rect;
    };
    frame();
    frame();

    const pp::context_menu_rect row_one = row_rect( 1 );
    const float click_x = ( row_one.x0 + row_one.x1 ) * 0.5f;
    const float click_y = ( row_one.y0 + row_one.y1 ) * 0.5f;
    click_button( ImGuiMouseButton_Right, click_x, click_y );

    REQUIRE( pp::active_state() != nullptr );
    CHECK( pp::active_state()->viewport.selected == 1 );
    CHECK_FALSE( pp::active_state()->model.row( 1 ).pick );
    pp::pickup_context_menu_state menu = pp::context_menu_state_for_test();
    REQUIRE( menu.open );
    REQUIRE( menu.valid );
    CHECK( pp::context_menu_open() );
    CHECK( menu.pointer.x0 == Approx( click_x ).margin( 1.0f ) );
    CHECK( menu.pointer.y0 == Approx( click_y ).margin( 1.0f ) );

    const std::vector<pp::row_action_item> inline_items =
        pp::inline_row_actions_for_test();
    REQUIRE( inline_items.size() == 4 );
    REQUIRE( menu.items.size() == inline_items.size() );
    for( std::size_t i = 0; i < inline_items.size(); ++i ) {
        INFO( "row action index " << i );
        CHECK( menu.items[i].id == inline_items[i].id );
        CHECK( menu.items[i].action_id == inline_items[i].action_id );
        CHECK( menu.items[i].label == inline_items[i].label );
        CHECK( menu.items[i].enabled == inline_items[i].enabled );
        CHECK( menu.items[i].reason == inline_items[i].reason );
        CHECK( menu.items[i].rect.x1 > menu.items[i].rect.x0 );
        CHECK( menu.items[i].rect.y1 > menu.items[i].rect.y0 );
    }
    CHECK( menu.items[0].id == pp::row_action_id::mark );
    CHECK( menu.items[0].enabled );
    CHECK( menu.items[1].id == pp::row_action_id::unmark );
    CHECK_FALSE( menu.items[1].enabled );
    CHECK_FALSE( menu.items[1].reason.empty() );
    CHECK( menu.items[2].id == pp::row_action_id::wear );
    CHECK( menu.items[2].enabled );
    CHECK( menu.items[3].id == pp::row_action_id::wield );
    CHECK( menu.items[3].enabled );
    CHECK( menu.cancel_visible );
    CHECK( menu.cancel_rect.x1 > menu.cancel_rect.x0 );
    CHECK( menu.cancel_rect.y1 > menu.cancel_rect.y0 );
    CHECK( menu.cursor == 0 );

    // Enter confirms the focused menu entry through the shared row action
    // dispatch: the row is marked and the menu closes, while the panel stays.
    REQUIRE( pp::handle_key( SDLK_RETURN, false, false ) );
    frame();
    CHECK( pp::active_state()->model.row( 1 ).pick );
    CHECK_FALSE( pp::context_menu_state_for_test().open );
    CHECK( pp::is_open() );
    CHECK_FALSE( pp::has_deferred_action() );

    // Re-open on the now picked row: availability swaps and every record stays
    // identical to the inline list for the same selection.
    click_button( ImGuiMouseButton_Right, click_x, click_y );
    frame();
    pp::pickup_context_menu_state picked_menu = pp::context_menu_state_for_test();
    REQUIRE( picked_menu.open );
    const std::vector<pp::row_action_item> picked_inline =
        pp::inline_row_actions_for_test();
    REQUIRE( picked_inline.size() == picked_menu.items.size() );
    for( std::size_t i = 0; i < picked_inline.size(); ++i ) {
        INFO( "picked row action index " << i );
        CHECK( picked_menu.items[i].id == picked_inline[i].id );
        CHECK( picked_menu.items[i].action_id == picked_inline[i].action_id );
        CHECK( picked_menu.items[i].label == picked_inline[i].label );
        CHECK( picked_menu.items[i].enabled == picked_inline[i].enabled );
        CHECK( picked_menu.items[i].reason == picked_inline[i].reason );
    }
    CHECK_FALSE( picked_menu.items[0].enabled );
    CHECK_FALSE( picked_menu.items[0].reason.empty() );
    CHECK( picked_menu.items[1].enabled );
    CHECK( picked_menu.cursor == 1 );

    // A disabled entry ignores a mouse click and keeps the menu open.
    const pp::context_menu_item_state disabled_mark = picked_menu.items[0];
    click_button( ImGuiMouseButton_Left,
                  ( disabled_mark.rect.x0 + disabled_mark.rect.x1 ) * 0.5f,
                  ( disabled_mark.rect.y0 + disabled_mark.rect.y1 ) * 0.5f );
    frame();
    CHECK( pp::active_state()->model.row( 1 ).pick );
    CHECK( pp::context_menu_state_for_test().open );
    CHECK( pp::context_menu_open() );

    // An enabled entry activates on click: Unmark clears the row and closes.
    const pp::context_menu_item_state enabled_unmark =
        pp::context_menu_state_for_test().items[1];
    REQUIRE( enabled_unmark.enabled );
    click_button( ImGuiMouseButton_Left,
                  ( enabled_unmark.rect.x0 + enabled_unmark.rect.x1 ) * 0.5f,
                  ( enabled_unmark.rect.y0 + enabled_unmark.rect.y1 ) * 0.5f );
    frame();
    CHECK_FALSE( pp::active_state()->model.row( 1 ).pick );
    CHECK_FALSE( pp::context_menu_state_for_test().open );
    CHECK( pp::is_open() );
    CHECK_FALSE( pp::has_deferred_action() );

    // Direct wear/wield rows queue the panel's existing deferred request
    // instead of running inside the ImGui frame.
    click_button( ImGuiMouseButton_Right, click_x, click_y );
    frame();
    REQUIRE( pp::context_menu_state_for_test().open );
    const pp::context_menu_item_state wear_item =
        pp::context_menu_state_for_test().items[2];
    REQUIRE( wear_item.id == pp::row_action_id::wear );
    REQUIRE( wear_item.enabled );
    click_button( ImGuiMouseButton_Left,
                  ( wear_item.rect.x0 + wear_item.rect.x1 ) * 0.5f,
                  ( wear_item.rect.y0 + wear_item.rect.y1 ) * 0.5f );
    frame();
    CHECK( pp::has_deferred_action() );
    CHECK_FALSE( pp::context_menu_state_for_test().open );
    CHECK( pp::is_open() );
    pp::reset_session();
}

TEST_CASE( "pickup context menu blocks panel keys and layers Escape",
           "[pickup][ui]" )
{
    namespace pp = ui2::pickup_panel;
    pickup_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    imgui_overlay_scope cleanup;
    clear_all_state();
    pp::reset_session();

    pickup_panel_draw_stack stack;
    for( int i = 0; i < 25; ++i ) {
        stack.insert_with_return( item::spawn( "jeans" ) );
    }
    const auto rows = one_row_per_item( iterators_of( stack ) );
    REQUIRE( pp::open( { .rows = rows, .rows_per_page = 10 } ) );

    ImGuiIO &io = ImGui::GetIO();
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::pickup_panel::draw();
        ImGui::EndFrame();
    };
    const auto click_right = [&]( float x, float y ) {
        io.AddMousePosEvent( x, y );
        io.AddMouseButtonEvent( ImGuiMouseButton_Right, true );
        frame();
        io.AddMouseButtonEvent( ImGuiMouseButton_Right, false );
        frame();
    };
    const auto row_rect = [&]( int display_row ) -> pp::context_menu_rect {
        const std::vector<pp::pickup_row_rect> &rects = pp::row_rects_for_test();
        const auto found = std::ranges::find( rects, display_row,
                                              &pp::pickup_row_rect::display_row );
        REQUIRE( found != rects.end() );
        return found->rect;
    };
    frame();
    frame();

    const std::string first_letter = pp::active_state()->model.hotkeys().label( 0 );
    REQUIRE_FALSE( first_letter.empty() );
    REQUIRE( pp::handle_text( first_letter.c_str() ) );
    REQUIRE( pp::handle_key( SDLK_DOWN, false, false ) );
    REQUIRE( pp::handle_key( SDLK_DOWN, false, false ) );
    REQUIRE( pp::handle_key( SDLK_PAGEDOWN, false, false ) );
    frame();
    frame();
    const int picked_before = picked_row_count( *pp::active_state() );
    REQUIRE( picked_before == 1 );
    REQUIRE( pp::active_state()->scroll > 0 );
    REQUIRE( pp::active_state()->viewport.selected == 2 );

    const pp::context_menu_rect target_row = row_rect( 4 );
    click_right( ( target_row.x0 + target_row.x1 ) * 0.5f,
                 ( target_row.y0 + target_row.y1 ) * 0.5f );
    REQUIRE( pp::context_menu_state_for_test().open );
    REQUIRE( pp::active_state()->viewport.selected == 4 );
    const int start_before = pp::active_state()->viewport.start;
    const int scroll_before = pp::active_state()->scroll;
    const int picked_after_open = picked_row_count( *pp::active_state() );
    REQUIRE( picked_after_open == picked_before );

    // Every typed letter, digit, punctuation and row hotkey is swallowed while
    // the menu owns the keyboard, even keys that would otherwise queue work.
    const std::string blocked_texts[] = {
        "W", "w", "E", "e", "T", "t", "C", "c", "D", "d", "2", "`", "/", ",",
        "?", first_letter,
    };
    for( const std::string &typed : blocked_texts ) {
        INFO( "blocked text " << typed );
        CHECK( pp::handle_text( typed.c_str() ) );
        CHECK( pp::context_menu_state_for_test().open );
        CHECK( pp::active_state()->viewport.selected == 4 );
        CHECK( pp::active_state()->viewport.start == start_before );
        CHECK( pp::active_state()->scroll == scroll_before );
        CHECK( picked_row_count( *pp::active_state() ) == picked_before );
        CHECK_FALSE( pp::active_state()->model.has_quantity_input() );
        CHECK_FALSE( pp::has_deferred_action() );
    }
    const int blocked_named_keys[] = {
        SDLK_RIGHT, SDLK_LEFT, SDLK_TAB, SDLK_PAGEUP, SDLK_PAGEDOWN, SDLK_F1,
    };
    for( const int key : blocked_named_keys ) {
        INFO( "blocked key " << key );
        CHECK( pp::handle_key( key, false, false ) );
        CHECK( pp::context_menu_state_for_test().open );
        CHECK( pp::active_state()->viewport.selected == 4 );
        CHECK( pp::active_state()->viewport.start == start_before );
        CHECK( pp::active_state()->scroll == scroll_before );
        CHECK( picked_row_count( *pp::active_state() ) == picked_before );
        CHECK_FALSE( pp::keys_help_open() );
        CHECK_FALSE( pp::has_deferred_action() );
    }
    CHECK( pp::handle_wheel( -1.0f ) );
    CHECK( pp::active_state()->scroll == scroll_before );
    frame();

    // Up/Down navigate the enabled entries in order (skipping the disabled
    // Unmark row) and wrap through the trailing Cancel entry.
    REQUIRE( pp::context_menu_state_for_test().cursor == 0 );
    REQUIRE( pp::handle_key( SDLK_DOWN, false, false ) );
    frame();
    CHECK( pp::context_menu_state_for_test().cursor == 2 );
    REQUIRE( pp::handle_key( SDLK_DOWN, false, false ) );
    frame();
    CHECK( pp::context_menu_state_for_test().cursor == 3 );
    REQUIRE( pp::handle_key( SDLK_DOWN, false, false ) );
    frame();
    CHECK( pp::context_menu_state_for_test().cursor == 4 );
    REQUIRE( pp::handle_key( SDLK_DOWN, false, false ) );
    frame();
    CHECK( pp::context_menu_state_for_test().cursor == 0 );
    REQUIRE( pp::handle_key( SDLK_UP, false, false ) );
    frame();
    CHECK( pp::context_menu_state_for_test().cursor == 4 );

    // Escape closes only the menu: selection, page, scroll, checks and panel
    // stay exactly where they were.
    REQUIRE( pp::handle_key( SDLK_ESCAPE, false, false ) );
    frame();
    frame();
    CHECK_FALSE( pp::context_menu_state_for_test().open );
    CHECK_FALSE( pp::context_menu_open() );
    CHECK( pp::is_open() );
    REQUIRE( pp::active_state() != nullptr );
    CHECK( pp::active_state()->viewport.selected == 4 );
    CHECK( pp::active_state()->viewport.start == start_before );
    CHECK( pp::active_state()->scroll == scroll_before );
    CHECK( picked_row_count( *pp::active_state() ) == picked_before );
    CHECK_FALSE( pp::has_deferred_action() );

    // ImGui-delivered Escape behaves the same way.
    click_right( ( target_row.x0 + target_row.x1 ) * 0.5f,
                 ( target_row.y0 + target_row.y1 ) * 0.5f );
    REQUIRE( pp::context_menu_state_for_test().open );
    io.AddKeyEvent( ImGuiKey_Escape, true );
    frame();
    io.AddKeyEvent( ImGuiKey_Escape, false );
    frame();
    CHECK_FALSE( pp::context_menu_state_for_test().open );
    CHECK( pp::is_open() );
    CHECK( pp::active_state()->viewport.selected == 4 );
    CHECK( pp::active_state()->scroll == scroll_before );

    // A click outside the menu closes it without selecting or toggling the row
    // under the pointer, and leaves the panel open.
    click_right( ( target_row.x0 + target_row.x1 ) * 0.5f,
                 ( target_row.y0 + target_row.y1 ) * 0.5f );
    REQUIRE( pp::context_menu_state_for_test().open );
    io.AddMousePosEvent( 4.0f, 4.0f );
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, true );
    frame();
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, false );
    frame();
    frame();
    CHECK_FALSE( pp::context_menu_state_for_test().open );
    CHECK( pp::is_open() );
    CHECK( pp::active_state()->viewport.selected == 4 );
    CHECK( pp::active_state()->viewport.start == start_before );
    CHECK( pp::active_state()->scroll == scroll_before );
    CHECK( picked_row_count( *pp::active_state() ) == picked_before );

    // Choosing Cancel also closes the menu without touching protected state.
    click_right( ( target_row.x0 + target_row.x1 ) * 0.5f,
                 ( target_row.y0 + target_row.y1 ) * 0.5f );
    REQUIRE( pp::context_menu_state_for_test().open );
    const pp::context_menu_rect cancel_rect =
        pp::context_menu_state_for_test().cancel_rect;
    REQUIRE( cancel_rect.x1 > cancel_rect.x0 );
    io.AddMousePosEvent( ( cancel_rect.x0 + cancel_rect.x1 ) * 0.5f,
                         ( cancel_rect.y0 + cancel_rect.y1 ) * 0.5f );
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, true );
    frame();
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, false );
    frame();
    frame();
    CHECK_FALSE( pp::context_menu_state_for_test().open );
    CHECK( pp::is_open() );
    CHECK( pp::active_state()->viewport.selected == 4 );
    CHECK( pp::active_state()->scroll == scroll_before );
    CHECK( picked_row_count( *pp::active_state() ) == picked_before );
    CHECK_FALSE( pp::has_deferred_action() );
    pp::reset_session();
}

TEST_CASE( "pickup context menu stays inside both reference resolutions",
           "[pickup][ui]" )
{
    namespace pp = ui2::pickup_panel;
    const ImVec2 displays[] = { ImVec2( 1920.0f, 1080.0f ), ImVec2( 1366.0f, 768.0f ) };
    for( const ImVec2 display : displays ) {
        pickup_imgui_test_context imgui;
        REQUIRE( imgui.valid() );
        imgui_overlay_scope cleanup;
        clear_all_state();
        pp::reset_session();
        ImGuiIO &io = ImGui::GetIO();
        io.DisplaySize = display;

        pickup_panel_draw_stack stack;
        for( int i = 0; i < 24; ++i ) {
            stack.insert_with_return( item::spawn( "jeans" ) );
        }
        const auto rows = one_row_per_item( iterators_of( stack ) );
        REQUIRE( pp::open( { .rows = rows, .rows_per_page = 10 } ) );
        const auto frame = []() {
            ImGui::NewFrame();
            ui2::pickup_panel::draw();
            ImGui::EndFrame();
        };
        frame();
        frame();
        REQUIRE_FALSE( pp::row_rects_for_test().empty() );
        const pp::context_menu_rect last_row =
            pp::row_rects_for_test().back().rect;
        const float click_x = last_row.x1 - 2.0f;
        const float click_y = last_row.y1 - 2.0f;
        io.AddMousePosEvent( click_x, click_y );
        io.AddMouseButtonEvent( ImGuiMouseButton_Right, true );
        frame();
        io.AddMouseButtonEvent( ImGuiMouseButton_Right, false );
        frame();

        const pp::pickup_context_menu_state menu =
            pp::context_menu_state_for_test();
        INFO( "display " << display.x << "x" << display.y );
        REQUIRE( menu.open );
        CHECK( menu.window.x0 >= 0.0f );
        CHECK( menu.window.y0 >= 0.0f );
        CHECK( menu.window.x1 <= display.x + 0.5f );
        CHECK( menu.window.y1 <= display.y + 0.5f );
        CHECK( menu.pointer.x0 == Approx( click_x ).margin( 1.0f ) );
        CHECK( menu.pointer.y0 == Approx( click_y ).margin( 1.0f ) );
        REQUIRE( menu.items.size() == 4 );
        for( const pp::context_menu_item_state &item : menu.items ) {
            CAPTURE( item.action_id );
            CHECK( item.rect.x0 >= menu.window.x0 - 0.5f );
            CHECK( item.rect.y0 >= menu.window.y0 - 0.5f );
            CHECK( item.rect.x1 <= menu.window.x1 + 0.5f );
            CHECK( item.rect.y1 <= menu.window.y1 + 0.5f );
            CHECK( item.rect.x1 > item.rect.x0 );
            CHECK( item.rect.y1 > item.rect.y0 );
            CHECK_FALSE( item.label.empty() );
        }
        CHECK( menu.cancel_visible );
        CHECK( menu.cancel_rect.x0 >= menu.window.x0 - 0.5f );
        CHECK( menu.cancel_rect.x1 <= menu.window.x1 + 0.5f );
        CHECK( menu.cancel_rect.y1 <= menu.window.y1 + 0.5f );
        CHECK( menu.cancel_rect.y1 > menu.cancel_rect.y0 );

        if( display.x == 1366.0f ) {
            // Tight viewport exercises the same clamp/flip path when the menu
            // would otherwise spill off both edges.
            io.DisplaySize = ImVec2( 640.0f, 260.0f );
            frame();
            const pp::pickup_context_menu_state tight =
                pp::context_menu_state_for_test();
            REQUIRE( tight.open );
            CHECK( tight.window.x0 >= 0.0f );
            CHECK( tight.window.y0 >= 0.0f );
            CHECK( tight.window.x1 <= 640.5f );
            CHECK( tight.window.y1 <= 260.5f );
        }
        pp::reset_session();
    }
}

TEST_CASE( "pickup right-click menu leaves existing left and double click interactions intact",
           "[pickup][ui]" )
{
    namespace pp = ui2::pickup_panel;
    pickup_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    imgui_overlay_scope cleanup;
    clear_all_state();
    pp::reset_session();

    pickup_panel_draw_stack stack;
    stack.insert_with_return( item::spawn( "jeans" ) );
    stack.insert_with_return( item::spawn( "longshirt" ) );
    stack.insert_with_return( item::spawn( "rag" ) );
    stack.insert_with_return( item::spawn( "backpack" ) );
    const auto rows = one_row_per_item( iterators_of( stack ) );
    REQUIRE( pp::open( { .rows = rows, .rows_per_page = 10 } ) );

    ImGuiIO &io = ImGui::GetIO();
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::pickup_panel::draw();
        ImGui::EndFrame();
    };
    const auto row_rect = [&]( int display_row ) -> pp::context_menu_rect {
        const std::vector<pp::pickup_row_rect> &rects = pp::row_rects_for_test();
        const auto found = std::ranges::find( rects, display_row,
                                              &pp::pickup_row_rect::display_row );
        REQUIRE( found != rects.end() );
        return found->rect;
    };
    const auto left_click = [&]( float x, float y ) {
        io.AddMousePosEvent( x, y );
        io.AddMouseButtonEvent( ImGuiMouseButton_Left, true );
        frame();
        io.AddMouseButtonEvent( ImGuiMouseButton_Left, false );
        frame();
    };
    frame();
    frame();

    // Left click still selects and toggles the row check; a second click
    // toggles it back.
    const pp::context_menu_rect row_one = row_rect( 1 );
    const float row_one_x = ( row_one.x0 + row_one.x1 ) * 0.5f;
    const float row_one_y = ( row_one.y0 + row_one.y1 ) * 0.5f;
    left_click( row_one_x, row_one_y );
    CHECK( pp::active_state()->viewport.selected == 1 );
    CHECK( pp::active_state()->model.row( 1 ).pick );
    CHECK( picked_row_count( *pp::active_state() ) == 1 );
    left_click( row_one_x, row_one_y );
    CHECK( pp::active_state()->viewport.selected == 1 );
    CHECK_FALSE( pp::active_state()->model.row( 1 ).pick );
    CHECK( picked_row_count( *pp::active_state() ) == 0 );

    // Hover still selects without toggling the row check.
    const pp::context_menu_rect row_two = row_rect( 2 );
    io.AddMousePosEvent( ( row_two.x0 + row_two.x1 ) * 0.5f,
                         ( row_two.y0 + row_two.y1 ) * 0.5f );
    frame();
    CHECK( pp::active_state()->viewport.selected == 2 );
    CHECK_FALSE( pp::active_state()->model.row( 2 ).pick );

    // Right click selects without toggling, and after closing the menu the
    // ordinary left-click path still works.
    const pp::context_menu_rect row_zero = row_rect( 0 );
    const float row_zero_x = ( row_zero.x0 + row_zero.x1 ) * 0.5f;
    const float row_zero_y = ( row_zero.y0 + row_zero.y1 ) * 0.5f;
    io.AddMousePosEvent( row_zero_x, row_zero_y );
    io.AddMouseButtonEvent( ImGuiMouseButton_Right, true );
    frame();
    io.AddMouseButtonEvent( ImGuiMouseButton_Right, false );
    frame();
    REQUIRE( pp::context_menu_state_for_test().open );
    CHECK( pp::active_state()->viewport.selected == 0 );
    CHECK_FALSE( pp::active_state()->model.row( 0 ).pick );
    REQUIRE( pp::handle_key( SDLK_ESCAPE, false, false ) );
    frame();
    frame();
    CHECK_FALSE( pp::context_menu_state_for_test().open );
    CHECK_FALSE( pp::active_state()->model.row( 0 ).pick );
    left_click( row_zero_x, row_zero_y );
    CHECK( pp::active_state()->viewport.selected == 0 );
    CHECK( pp::active_state()->model.row( 0 ).pick );

    // Double click still runs the plain two-click toggle path (no menu opens).
    const pp::context_menu_rect row_three = row_rect( 3 );
    const float row_three_x = ( row_three.x0 + row_three.x1 ) * 0.5f;
    const float row_three_y = ( row_three.y0 + row_three.y1 ) * 0.5f;
    io.AddMousePosEvent( row_three_x, row_three_y );
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, true );
    frame();
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, false );
    frame();
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, true );
    frame();
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, false );
    frame();
    CHECK( pp::active_state()->viewport.selected == 3 );
    CHECK_FALSE( pp::context_menu_state_for_test().open );
    CHECK_FALSE( pp::active_state()->model.row( 3 ).pick );
    CHECK( pp::active_state()->model.row( 0 ).pick );
    CHECK_FALSE( pp::has_deferred_action() );
    pp::reset_session();
}

TEST_CASE( "pickup panel stays below the shell top bar and inside 1366x768",
           "[pickup][pickup_panel][ui]" )
{
    clear_all_state();
    ui2_test::cata_imgui_runtime_fixture runtime( 1366, 768 );
    REQUIRE( runtime.valid() );
    imgui_overlay_scope cleanup;
    struct termy_scope {
        int saved = TERMY;
        termy_scope() {
            TERMY = 60;
        }
        ~termy_scope() {
            TERMY = saved;
        }
        termy_scope( const termy_scope & ) = delete;
        auto operator=( const termy_scope & ) -> termy_scope & = delete;
    } termy;
    ui2::shell::set_shell_bar_visible( true );
    if( !cata_imgui::is_open() ) {
        cata_imgui::toggle();
    }
    runtime.render();
    runtime.render();
    const float workspace_top = ui2::shell::workspace_top();

    pickup_panel_draw_stack stack;
    for( int i = 0; i < 24; ++i ) {
        stack.insert_with_return( item::spawn( "jeans" ) );
    }
    const auto rows = one_row_per_item( iterators_of( stack ) );
    REQUIRE( ui2::pickup_panel::open( { .rows = rows, .rows_per_page = 10 } ) );
    for( int i = 0; i < 4; ++i ) {
        runtime.render();
    }
    ImGuiWindow *panel = ImGui::FindWindowByName( "##ui2_pickup" );
    REQUIRE( panel != nullptr );
    CHECK( panel->Pos.x >= -0.5f );
    CHECK( panel->Pos.y >= workspace_top - 0.5f );
    CHECK( panel->Pos.x + panel->Size.x <= 1366.5f );
    CHECK( panel->Pos.y + panel->Size.y <= 768.5f );
    ui2::pickup_panel::reset_session();
}
