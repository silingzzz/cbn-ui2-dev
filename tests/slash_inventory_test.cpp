#include <optional>
#include <string>
#include <vector>

#include "aim_action.h"
#include "avatar.h"
#include "catch/catch.hpp"
#include "cata_imgui_ui2.h"
#include "cata_imgui_ui2_slash.h"
#include "enums.h"
#include "flag.h"
#include "game.h"
#include "item.h"
#include "map/map.h"
#include "player_helpers.h"
#include "slash_inventory.h"
#include "state_helpers.h"
#include "translations.h"
#include "type_id.h"
#include "vehicle/vehicle.h"
#include "vehicle/vpart_position.h"

// 0.3 card 1: `/` dual-pane data layer.
// These cover source switching, check-execute-refresh and capacity rejection
// without opening the ImGui overlay.

namespace
{

auto prepare_world( bool debug_storage = false ) -> tripoint_bub_ms
{
    clear_all_state();
    map &here = get_map();
    const tripoint_bub_ms center{ 60, 60, 0 };
    g->place_player( center );
    for( const tripoint_bub_ms &pos : here.points_in_radius( center, 2 ) ) {
        here.i_clear( pos );
    }
    clear_character( get_avatar(), debug_storage );
    return center;
}

auto find_row( const slash_snapshot &snap, const std::string &type_id ) -> const slash_row *
{
    for( const slash_row &row : snap.rows ) {
        if( row.type_id.str() == type_id ) {
            return &row;
        }
    }
    return nullptr;
}

auto requests_for( const slash_snapshot &snap ) -> std::vector<slash_move_request>
{
    std::vector<slash_move_request> requests;
    requests.reserve( snap.rows.size() );
    for( const slash_row &row : snap.rows ) {
        requests.push_back( { slash_row_key( row ) } );
    }
    return requests;
}

auto item_count( const slash_snapshot &snap ) -> int
{
    int total = 0;
    for( const slash_row &row : snap.rows ) {
        total += row.count;
    }
    return total;
}

} // namespace

TEST_CASE( "slash snapshots switch between backpack, ground and vehicle",
           "[slash][ui][pickup][inventory]" )
{
    const tripoint_bub_ms center = prepare_world();
    avatar &you = get_avatar();
    map &here = get_map();

    you.i_add( item::spawn( "bandages" ) );
    here.add_item_or_charges( center + tripoint_east, item::spawn( "rock" ) );

    const slash_source inventory{ slash_source_kind::inventory, tripoint_rel_ms::zero() };
    const slash_snapshot inv_snap = build_slash_snapshot( you, inventory );
    REQUIRE( inv_snap.available );
    CHECK( inv_snap.rows.size() == 1 );
    CHECK( find_row( inv_snap, "bandages" ) != nullptr );
    CHECK( find_row( inv_snap, "rock" ) == nullptr );
    CHECK( inv_snap.total_weight > 0_gram );

    const slash_source ground{ slash_source_kind::ground, tripoint_rel_ms::east() };
    const slash_snapshot ground_snap = build_slash_snapshot( you, ground );
    REQUIRE( ground_snap.available );
    REQUIRE( ground_snap.rows.size() == 1 );
    CHECK( find_row( ground_snap, "rock" ) != nullptr );
    CHECK( find_row( ground_snap, "bandages" ) == nullptr );

    // The empty east tile has no cargo part, so the vehicle source reports why.
    const slash_source vehicle{ slash_source_kind::vehicle, tripoint_rel_ms::east() };
    const slash_snapshot vehicle_snap = build_slash_snapshot( you, vehicle );
    CHECK_FALSE( vehicle_snap.available );
    CHECK_FALSE( vehicle_snap.problem.empty() );
}

TEST_CASE( "slash checked move refreshes both panes in place",
           "[slash][ui][pickup][inventory]" )
{
    const tripoint_bub_ms center = prepare_world( true );
    avatar &you = get_avatar();
    map &here = get_map();

    you.i_add( item::spawn( "bandages" ) );
    you.i_add( item::spawn( "hammer" ) );

    const slash_source inventory{ slash_source_kind::inventory, tripoint_rel_ms::zero() };
    const slash_source ground{ slash_source_kind::ground, tripoint_rel_ms::east() };
    const slash_snapshot before = build_slash_snapshot( you, inventory );
    REQUIRE( before.rows.size() == 2 );
    REQUIRE( before.total_weight > 0_gram );

    const slash_move_report to_ground =
        slash_move_rows( you, inventory, ground, requests_for( before ) );
    CHECK( to_ground.status == slash_move_status::ok );
    CHECK( to_ground.moved == 2 );

    // Both panes rebuild from the live state immediately; no window close needed.
    const slash_snapshot inv_after = build_slash_snapshot( you, inventory );
    CHECK( inv_after.rows.empty() );
    CHECK( inv_after.total_weight == 0_gram );
    CHECK( inv_after.total_volume == 0_ml );

    const slash_snapshot ground_after = build_slash_snapshot( you, ground );
    REQUIRE( ground_after.rows.size() == 2 );
    CHECK( find_row( ground_after, "bandages" ) != nullptr );
    CHECK( find_row( ground_after, "hammer" ) != nullptr );
    CHECK( ground_after.total_weight > 0_gram );
    CHECK( !here.i_at( center + tripoint_east ).empty() );

    const slash_move_report back =
        slash_move_rows( you, ground, inventory, requests_for( ground_after ) );
    CHECK( back.status == slash_move_status::ok );
    CHECK( back.moved == 2 );
    CHECK( build_slash_snapshot( you, ground ).rows.empty() );
    CHECK( build_slash_snapshot( you, inventory ).rows.size() == 2 );
}

TEST_CASE( "slash move rejects overweight batches and leaves items in place",
           "[slash][ui][pickup][inventory]" )
{
    const tripoint_bub_ms center = prepare_world();
    avatar &you = get_avatar();
    map &here = get_map();

    here.add_item_or_charges( center + tripoint_east, item::spawn( "anvil" ) );

    const slash_source inventory{ slash_source_kind::inventory, tripoint_rel_ms::zero() };
    const slash_source ground{ slash_source_kind::ground, tripoint_rel_ms::east() };
    const slash_snapshot ground_snap = build_slash_snapshot( you, ground );
    REQUIRE( ground_snap.rows.size() == 1 );
    REQUIRE( find_row( ground_snap, "anvil" ) != nullptr );
    REQUIRE( ground_snap.rows.front().weight > you.weight_capacity() );

    const slash_move_report report =
        slash_move_rows( you, ground, inventory, requests_for( ground_snap ) );
    CHECK( report.status == slash_move_status::overweight );
    CHECK( report.moved == 0 );
    CHECK( report.message.find( "留在原位" ) != std::string::npos );
    CHECK( build_slash_snapshot( you, inventory ).rows.empty() );
    CHECK( build_slash_snapshot( you, ground ).rows.size() == 1 );
}

TEST_CASE( "slash move rejects overvolume batches and leaves items in place",
           "[slash][ui][pickup][inventory]" )
{
    const tripoint_bub_ms center = prepare_world();
    avatar &you = get_avatar();
    map &here = get_map();

    you.i_add( item::spawn( "2x4" ) );
    here.add_item_or_charges( center + tripoint_east, item::spawn( "2x4" ) );

    const slash_source inventory{ slash_source_kind::inventory, tripoint_rel_ms::zero() };
    const slash_source ground{ slash_source_kind::ground, tripoint_rel_ms::east() };
    const slash_snapshot ground_snap = build_slash_snapshot( you, ground );
    REQUIRE( ground_snap.rows.size() == 1 );

    const slash_move_report report =
        slash_move_rows( you, ground, inventory, requests_for( ground_snap ) );
    CHECK( report.status == slash_move_status::overvolume );
    CHECK( report.moved == 0 );
    CHECK( report.message.find( "留在原位" ) != std::string::npos );
    CHECK( build_slash_snapshot( you, ground ).rows.size() == 1 );
}

TEST_CASE( "slash vehicle cargo source can move items into the backpack",
           "[slash][ui][pickup][vehicle][inventory]" )
{
    const tripoint_bub_ms center = prepare_world( true );
    avatar &you = get_avatar();
    map &here = get_map();
    const tripoint_bub_ms cart_pos = center + tripoint_east;

    auto *const cart = here.add_vehicle( vproto_id( "shopping_cart" ), cart_pos, 0_degrees, 0, 0 );
    REQUIRE( cart != nullptr );
    const std::optional<vpart_reference> cargo =
        here.veh_at( cart_pos ).part_with_feature( "CARGO", true );
    REQUIRE( cargo );
    cargo->vehicle().get_items( cargo->part_index() ).clear();
    REQUIRE_FALSE( cargo->vehicle().add_item( cargo->part(), item::spawn( "jeans" ) ) );

    const slash_source vehicle{ slash_source_kind::vehicle, tripoint_rel_ms::east() };
    const slash_snapshot vehicle_snap = build_slash_snapshot( you, vehicle );
    REQUIRE( vehicle_snap.available );
    REQUIRE( vehicle_snap.rows.size() == 1 );
    CHECK( find_row( vehicle_snap, "jeans" ) != nullptr );

    const slash_source inventory{ slash_source_kind::inventory, tripoint_rel_ms::zero() };
    const slash_move_report report =
        slash_move_rows( you, vehicle, inventory, requests_for( vehicle_snap ) );
    CHECK( report.status == slash_move_status::ok );
    CHECK( report.moved == 1 );
    CHECK( build_slash_snapshot( you, vehicle ).rows.empty() );
    CHECK( find_row( build_slash_snapshot( you, inventory ), "jeans" ) != nullptr );
}

TEST_CASE( "slash move rejects destroy-item ground and preserves both sides",
           "[slash][ui][pickup][inventory]" )
{
    const tripoint_bub_ms center = prepare_world();
    avatar &you = get_avatar();
    map &here = get_map();
    const tripoint_bub_ms target = center + tripoint_east;
    here.ter_set( target, ter_id( "t_lava" ) );
    REQUIRE( here.has_flag( "DESTROY_ITEM", target ) );

    you.i_add( item::spawn( "bandages" ) );
    you.i_add( item::spawn( "hammer" ) );

    const slash_source inventory{ slash_source_kind::inventory, tripoint_rel_ms::zero() };
    const slash_source ground{ slash_source_kind::ground, tripoint_rel_ms::east() };
    const slash_snapshot inventory_before = build_slash_snapshot( you, inventory );
    const slash_snapshot ground_before = build_slash_snapshot( you, ground );
    REQUIRE( inventory_before.rows.size() == 2 );
    const int total_before = item_count( inventory_before ) + item_count( ground_before );

    const slash_move_report report =
        slash_move_rows( you, inventory, ground, requests_for( inventory_before ) );
    CHECK( report.status == slash_move_status::no_drop );
    CHECK( report.moved == 0 );
    CHECK( report.message.find( "留在原位" ) != std::string::npos );

    const slash_snapshot inventory_after = build_slash_snapshot( you, inventory );
    const slash_snapshot ground_after = build_slash_snapshot( you, ground );
    CHECK( item_count( inventory_after ) == item_count( inventory_before ) );
    CHECK( item_count( ground_after ) == item_count( ground_before ) );
    CHECK( item_count( inventory_after ) + item_count( ground_after ) == total_before );

    // Restore the tile so later cases do not inherit the destroy-item terrain.
    here.ter_set( target, ter_id( "t_floor" ) );
}

TEST_CASE( "slash move rejects NO_DROP items on ground and preserves both sides",
           "[slash][ui][pickup][inventory]" )
{
    const tripoint_bub_ms center = prepare_world();
    avatar &you = get_avatar();
    map &here = get_map();
    const tripoint_bub_ms target = center + tripoint_east;
    here.ter_set( target, ter_id( "t_floor" ) );
    REQUIRE_FALSE( here.has_flag( "DESTROY_ITEM", target ) );

    item &held = you.i_add( item::spawn( "bandages" ) );
    held.set_flag( flag_NO_DROP );

    const slash_source inventory{ slash_source_kind::inventory, tripoint_rel_ms::zero() };
    const slash_source ground{ slash_source_kind::ground, tripoint_rel_ms::east() };
    const slash_snapshot inventory_before = build_slash_snapshot( you, inventory );
    const slash_snapshot ground_before = build_slash_snapshot( you, ground );
    REQUIRE( inventory_before.rows.size() == 1 );
    const int total_before = item_count( inventory_before ) + item_count( ground_before );

    const slash_move_report report =
        slash_move_rows( you, inventory, ground, requests_for( inventory_before ) );
    CHECK( report.status == slash_move_status::no_drop );
    CHECK( report.moved == 0 );
    CHECK( report.message.find( "留在原位" ) != std::string::npos );

    const slash_snapshot inventory_after = build_slash_snapshot( you, inventory );
    const slash_snapshot ground_after = build_slash_snapshot( you, ground );
    CHECK( item_count( inventory_after ) == item_count( inventory_before ) );
    CHECK( item_count( ground_after ) == item_count( ground_before ) );
    CHECK( item_count( inventory_after ) + item_count( ground_after ) == total_before );
    CHECK( here.i_at( target ).empty() );
}

TEST_CASE( "slash all-around aggregates the nine tiles and refreshes in place",
           "[slash][ui][pickup][inventory]" )
{
    const tripoint_bub_ms center = prepare_world( true );
    avatar &you = get_avatar();
    map &here = get_map();

    // Distinct types so every tile can be compared one by one.
    here.add_item_or_charges( center, item::spawn( "bandages" ) );
    here.add_item_or_charges( center + tripoint_north, item::spawn( "rock" ) );
    here.add_item_or_charges( center + tripoint_east, item::spawn( "hammer" ) );
    here.add_item_or_charges( center + tripoint_south_west, item::spawn( "jeans" ) );
    here.add_item_or_charges( center + tripoint_north_east, item::spawn( "2x4" ) );

    const slash_source all{ slash_source_kind::all_around, tripoint_rel_ms::zero() };
    const slash_snapshot all_snap = build_slash_snapshot( you, all );
    REQUIRE( all_snap.available );
    REQUIRE( all_snap.rows.size() == 5 );

    // Per-tile comparison: every row a single-tile pane sees must appear in the
    // aggregate with the same count, weight and volume, and nothing extra.
    int expected_rows = 0;
    units::mass expected_weight = 0_gram;
    units::volume expected_volume = 0_ml;
    for( const aim_move_target &target : aim_move_targets() ) {
        const slash_snapshot tile =
            build_slash_snapshot( you, { slash_source_kind::ground, target.offset } );
        REQUIRE( tile.available );
        for( const slash_row &row : tile.rows ) {
            const slash_row *aggregated = find_row( all_snap, row.type_id.str() );
            REQUIRE( aggregated != nullptr );
            CHECK( aggregated->count == row.count );
            CHECK( aggregated->weight == row.weight );
            CHECK( aggregated->volume == row.volume );
        }
        expected_rows += static_cast<int>( tile.rows.size() );
        expected_weight += tile.total_weight;
        expected_volume += tile.total_volume;
    }
    CHECK( static_cast<int>( all_snap.rows.size() ) == expected_rows );
    CHECK( all_snap.total_weight == expected_weight );
    CHECK( all_snap.total_volume == expected_volume );

    // Check two rows and move them out. Both panes are rebuilt from the live
    // state, so the aggregate shrinks in place and the backpack grows in place.
    const slash_row *rock = find_row( all_snap, "rock" );
    const slash_row *hammer = find_row( all_snap, "hammer" );
    REQUIRE( rock != nullptr );
    REQUIRE( hammer != nullptr );
    const int moved_rows = 2;
    const slash_source inventory{ slash_source_kind::inventory, tripoint_rel_ms::zero() };
    const std::vector<slash_move_request> pick = {
        { slash_row_key( *rock ) }, { slash_row_key( *hammer ) },
    };
    const slash_move_report out =
        slash_move_rows( you, all, inventory, pick );
    CHECK( out.status == slash_move_status::ok );
    CHECK( out.moved == moved_rows );

    const slash_snapshot all_after = build_slash_snapshot( you, all );
    CHECK( static_cast<int>( all_after.rows.size() ) == expected_rows - moved_rows );
    CHECK( all_after.total_weight < expected_weight );
    CHECK( all_after.total_volume < expected_volume );
    CHECK( here.i_at( center + tripoint_north ).empty() );
    CHECK( here.i_at( center + tripoint_east ).empty() );
    const slash_snapshot inventory_after = build_slash_snapshot( you, inventory );
    CHECK( find_row( inventory_after, "rock" ) != nullptr );
    CHECK( find_row( inventory_after, "hammer" ) != nullptr );

    // Move the same rows back onto one tile and confirm the aggregate returns.
    const slash_source east{ slash_source_kind::ground, tripoint_rel_ms::east() };
    const slash_move_report back =
        slash_move_rows( you, inventory, east, requests_for( inventory_after ) );
    CHECK( back.status == slash_move_status::ok );
    const slash_snapshot restored = build_slash_snapshot( you, all );
    CHECK( static_cast<int>( restored.rows.size() ) == expected_rows );
    CHECK( restored.total_weight == expected_weight );
    CHECK( restored.total_volume == expected_volume );

    // Vehicle cargo under a surrounding tile is part of the aggregate too.
    const tripoint_bub_ms cart_pos = center + tripoint_south;
    auto *const cart = here.add_vehicle( vproto_id( "shopping_cart" ), cart_pos, 0_degrees, 0, 0 );
    REQUIRE( cart != nullptr );
    const std::optional<vpart_reference> cargo =
        here.veh_at( cart_pos ).part_with_feature( "CARGO", true );
    REQUIRE( cargo );
    cargo->vehicle().get_items( cargo->part_index() ).clear();
    REQUIRE_FALSE( cargo->vehicle().add_item( cargo->part(), item::spawn( "rag" ) ) );

    const slash_snapshot with_cargo = build_slash_snapshot( you, all );
    const slash_row *rag = find_row( with_cargo, "rag" );
    REQUIRE( rag != nullptr );
    CHECK( rag->origin_label.find( "货舱" ) != std::string::npos );
    CHECK( static_cast<int>( with_cargo.rows.size() ) == expected_rows + 1 );
}

TEST_CASE( "slash dragged vehicle reports both grab states and refreshes in place",
           "[slash][ui][pickup][vehicle][inventory]" )
{
    const tripoint_bub_ms center = prepare_world( true );
    avatar &you = get_avatar();
    map &here = get_map();
    const slash_source inventory{ slash_source_kind::inventory, tripoint_rel_ms::zero() };
    const slash_source dragged{ slash_source_kind::dragged_vehicle, tripoint_rel_ms::zero() };

    // Not grabbing anything: reachable, native wording, no rows, no execution.
    const slash_snapshot idle = build_slash_snapshot( you, dragged );
    CHECK_FALSE( idle.available );
    CHECK( idle.rows.empty() );
    CHECK( idle.problem == _( "Not dragging any vehicle!" ) );

    const tripoint_bub_ms cart_pos = center + tripoint_east;
    auto *const cart = here.add_vehicle( vproto_id( "shopping_cart" ), cart_pos, 0_degrees, 0, 0 );
    REQUIRE( cart != nullptr );
    const std::optional<vpart_reference> cargo =
        here.veh_at( cart_pos ).part_with_feature( "CARGO", true );
    REQUIRE( cargo );
    cargo->vehicle().get_items( cargo->part_index() ).clear();
    REQUIRE_FALSE( cargo->vehicle().add_item( cargo->part(), item::spawn( "jeans" ) ) );

    you.grab( OBJECT_VEHICLE, cart_pos - center );
    REQUIRE( you.get_grab_type() == OBJECT_VEHICLE );

    // Grabbed: the cargo bay of that vehicle is the source.
    const slash_snapshot held = build_slash_snapshot( you, dragged );
    REQUIRE( held.available );
    REQUIRE( held.rows.size() == 1 );
    CHECK( find_row( held, "jeans" ) != nullptr );

    const slash_move_report out =
        slash_move_rows( you, dragged, inventory, requests_for( held ) );
    CHECK( out.status == slash_move_status::ok );
    CHECK( out.moved == 1 );
    CHECK( build_slash_snapshot( you, dragged ).rows.empty() );
    CHECK( find_row( build_slash_snapshot( you, inventory ), "jeans" ) != nullptr );

    // One row from the backpack goes back into the grabbed cargo bay.
    you.i_add( item::spawn( "hammer" ) );
    const slash_snapshot inventory_before = build_slash_snapshot( you, inventory );
    const slash_row *hammer = find_row( inventory_before, "hammer" );
    REQUIRE( hammer != nullptr );
    const slash_move_report in = slash_move_rows( you, inventory, dragged,
                                  { { slash_row_key( *hammer ) } } );
    CHECK( in.status == slash_move_status::ok );
    CHECK( in.moved == 1 );
    const slash_snapshot refilled = build_slash_snapshot( you, dragged );
    REQUIRE( refilled.rows.size() == 1 );
    CHECK( find_row( refilled, "hammer" ) != nullptr );
    CHECK( find_row( build_slash_snapshot( you, inventory ), "hammer" ) == nullptr );

    // Dropping the grab returns the pane to the native not-dragging state.
    you.grab( OBJECT_NONE );
    const slash_snapshot released = build_slash_snapshot( you, dragged );
    CHECK_FALSE( released.available );
    CHECK( released.rows.empty() );
    CHECK( released.problem == _( "Not dragging any vehicle!" ) );
}

#if defined( TILES )
namespace
{
int g_legacy_opener_calls = 0;
void count_legacy_opener()
{
    ++g_legacy_opener_calls;
}
} // namespace

TEST_CASE( "slash legacy fallback click reaches the input wake and keeps the panel",
           "[slash][ui][inventory]" )
{
    prepare_world();
    ui2::reset_session();
    g_legacy_opener_calls = 0;
    ui2::slash::set_legacy_opener_for_test( &count_legacy_opener );

    ui2::slash::set_open( true );
    REQUIRE( ui2::slash::is_open() );

    // The button only queues work; this is exactly what the input loop polls
    // before it synthesises the wake click for game::handle_action().
    ui2::slash::request_legacy_fallback();
    CHECK( ui2::slash::has_deferred_action() );
    CHECK( ui2::has_pending_deferred_action() );

    // handle_action consumes the request and opens the native screen once.
    CHECK( ui2::slash::take_deferred_action() );
    CHECK( g_legacy_opener_calls == 1 );
    CHECK_FALSE( ui2::has_pending_deferred_action() );

    // Returning from the native screen must leave the dual pane usable.
    CHECK( ui2::slash::is_open() );

    // One request can only open the legacy screen once.
    CHECK_FALSE( ui2::slash::take_deferred_action() );
    CHECK( g_legacy_opener_calls == 1 );

    ui2::slash::set_legacy_opener_for_test( nullptr );
    ui2::reset_session();
}

TEST_CASE( "slash legacy fallback return clears stale checks and notice",
           "[slash][ui][inventory]" )
{
    prepare_world();
    ui2::reset_session();
    g_legacy_opener_calls = 0;
    ui2::slash::set_legacy_opener_for_test( &count_legacy_opener );

    ui2::slash::set_open( true );
    REQUIRE( ui2::slash::is_open() );

    // Native advanced inventory may move/split stacks, so seed keys whose
    // stack_index would no longer match after the screen closes.
    ui2::slash::set_debug_checked_for_test( 0, { "bandages:0:1" } );
    ui2::slash::set_debug_checked_for_test( 1, { "rock:0:2", "hammer:0:3" } );
    const auto before = ui2::slash::debug_state_for_test();
    REQUIRE( before.checked[0].size() == 1 );
    REQUIRE( before.checked[1].size() == 2 );

    ui2::slash::request_legacy_fallback();
    REQUIRE( ui2::slash::take_deferred_action() );
    CHECK( g_legacy_opener_calls == 1 );

    const auto after = ui2::slash::debug_state_for_test();
    CHECK( after.checked[0].empty() );
    CHECK( after.checked[1].empty() );
    CHECK_FALSE( after.status_error );
    CHECK( after.status.find( "已从原生" ) != std::string::npos );

    ui2::slash::set_legacy_opener_for_test( nullptr );
    ui2::reset_session();
}

TEST_CASE( "slash legacy fallback has no pending deferred action at rest",
           "[slash][ui][inventory]" )
{
    ui2::reset_session();
    CHECK_FALSE( ui2::has_pending_deferred_action() );
    CHECK_FALSE( ui2::slash::has_deferred_action() );
    // Nothing was queued, so the consumer must not report work either.
    CHECK_FALSE( ui2::slash::take_deferred_action() );
    CHECK_FALSE( ui2::has_pending_deferred_action() );
}
#endif
