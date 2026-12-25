#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <functional>
#include <optional>
#include <ranges>
#include <string>
#include <vector>

#if defined( TILES )
// Include before the game headers: debug.h defines a DebugLog macro that
// collides with ImGui's own DebugLog declaration.
#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>
#endif

#include "aim_action.h"
#include "avatar.h"
#include "catch/catch.hpp"
#include "cata_imgui.h"
#include "cata_imgui_ui2.h"
#include "cata_imgui_ui2_activate.h"
#include "cata_imgui_ui2_aim.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_construction.h"
#include "cata_imgui_ui2_map.h"
#include "cata_imgui_ui2_settings.h"
#include "cata_imgui_ui2_shell.h"
#include "cata_imgui_ui2_slash.h"
#include "detached_ptr.h"
#include "enums.h"
#include "flag.h"
#include "game.h"
#include "item.h"
#include "item_contents.h"
#include "map/map.h"
#include "options_helpers.h"
#include "player_helpers.h"
#include "slash_inventory.h"
#include "state_helpers.h"
#include "translations.h"
#include "type_id.h"
#include "ui2_runtime_fixture.h"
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

auto wear_container( avatar &you, const std::string &type ) -> item *
{
    if( you.wear_item( item::spawn( type ), false ) ) {
        return nullptr;
    }
    return you.worn.as_vector().back();
}

auto insert_into( item &container, const std::string &type ) -> item *
{
    auto piece = item::spawn( type );
    item *ptr = piece.get();
    container.contents.insert_item( std::move( piece ) );
    return ptr;
}

auto container_source( const slash_container_ref &ref ) -> slash_source
{
    slash_source source;
    source.kind = slash_source_kind::container;
    source.container = ref;
    return source;
}

auto fixed_text_width( const std::string &text ) -> float
{
    float width = 0.0f;
    std::size_t at = 0;
    while( at < text.size() ) {
        const auto lead = static_cast<unsigned char>( text[at] );
        std::size_t length = 1;
        if( lead >= 0xF0 ) {
            length = 4;
        } else if( lead >= 0xE0 ) {
            length = 3;
        } else if( lead >= 0xC0 ) {
            length = 2;
        }
        at = std::min( text.size(), at + length );
        width += lead < 0x80 ? 9.0f : 18.0f;
    }
    return width;
}

auto join_lines( const std::vector<ui2::list::text_line> &lines ) -> std::string
{
    std::string joined;
    for( const ui2::list::text_line &line : lines ) {
        joined += line.text;
    }
    return joined;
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

TEST_CASE( "slash container source lists contents and keeps its identity after a move",
           "[slash][container][inventory]" )
{
    prepare_world( true );
    avatar &you = get_avatar();
    item *bag = wear_container( you, "backpack" );
    REQUIRE( bag != nullptr );
    insert_into( *bag, "bandages" );
    insert_into( *bag, "hammer" );

    const std::optional<slash_container_ref> ref = slash_container_ref_of( you, *bag );
    REQUIRE( ref );
    const slash_source source = container_source( *ref );

    const slash_snapshot snap = build_slash_snapshot( you, source );
    REQUIRE( snap.available );
    REQUIRE( snap.rows.size() == 2 );
    CHECK( find_row( snap, "bandages" ) != nullptr );
    CHECK( find_row( snap, "hammer" ) != nullptr );
    CHECK( slash_resolve_container( you, *ref ) == bag );

    const slash_source inventory{ slash_source_kind::inventory, tripoint_rel_ms::zero() };
    const slash_row *bandages = find_row( snap, "bandages" );
    REQUIRE( bandages != nullptr );
    const slash_move_report out = slash_move_rows( you, source, inventory,
                                  { { slash_row_key( *bandages ) } } );
    CHECK( out.status == slash_move_status::ok );
    CHECK( out.moved == 1 );
    CHECK( find_row( build_slash_snapshot( you, inventory ), "bandages" ) != nullptr );

    // Contents changed, but the pane still points at the same container: the
    // reference keys the container shell, not its content fingerprint.
    REQUIRE( slash_resolve_container( you, *ref ) == bag );
    const slash_snapshot after_out = build_slash_snapshot( you, source );
    REQUIRE( after_out.available );
    REQUIRE( after_out.rows.size() == 1 );
    CHECK( find_row( after_out, "hammer" ) != nullptr );

    const slash_row *remaining = find_row( after_out, "hammer" );
    REQUIRE( remaining != nullptr );
    const slash_move_report out_hammer = slash_move_rows( you, source, inventory,
                                       { { slash_row_key( *remaining ) } } );
    REQUIRE( out_hammer.status == slash_move_status::ok );
    CHECK( bag->contents.empty() );

    const slash_snapshot back = build_slash_snapshot( you, inventory );
    const slash_row *hammer = find_row( back, "hammer" );
    REQUIRE( hammer != nullptr );
    const slash_move_report in = slash_move_rows( you, inventory, source,
                                  { { slash_row_key( *hammer ) } } );
    CHECK( in.status == slash_move_status::ok );
    CHECK( in.moved == 1 );
    REQUIRE( bag->contents.all_items_top().size() == 1 );
    const slash_snapshot refilled = build_slash_snapshot( you, source );
    REQUIRE( refilled.available );
    CHECK( find_row( refilled, "hammer" ) != nullptr );
}

TEST_CASE( "slash container source includes nested containers",
           "[slash][container][inventory]" )
{
    prepare_world( true );
    avatar &you = get_avatar();
    item *bag = wear_container( you, "backpack" );
    REQUIRE( bag != nullptr );
    item *inner = insert_into( *bag, "backpack" );
    REQUIRE( inner != nullptr );
    insert_into( *inner, "rock" );

    const std::optional<slash_container_ref> ref = slash_container_ref_of( you, *inner );
    REQUIRE( ref );
    CHECK( ref->chain.size() == 1 );
    CHECK( ref->chain.front().ptr == inner );
    const slash_source source = container_source( *ref );
    const slash_snapshot snap = build_slash_snapshot( you, source );
    REQUIRE( snap.available );
    REQUIRE( snap.rows.size() == 1 );
    CHECK( find_row( snap, "rock" ) != nullptr );

    const slash_source inventory{ slash_source_kind::inventory, tripoint_rel_ms::zero() };
    const slash_row *rock = find_row( snap, "rock" );
    REQUIRE( rock != nullptr );
    const slash_move_report out = slash_move_rows( you, source, inventory,
                                  { { slash_row_key( *rock ) } } );
    CHECK( out.status == slash_move_status::ok );
    CHECK( inner->contents.empty() );
    CHECK( find_row( build_slash_snapshot( you, inventory ), "rock" ) != nullptr );
}

TEST_CASE( "slash container source reaches a depth-two nested container",
           "[slash][container][inventory]" )
{
    prepare_world( true );
    avatar &you = get_avatar();
    item *parent = wear_container( you, "backpack" );
    REQUIRE( parent != nullptr );
    item *middle = insert_into( *parent, "backpack" );
    item *leaf = insert_into( *middle, "backpack" );
    REQUIRE( middle != nullptr );
    REQUIRE( leaf != nullptr );
    insert_into( *leaf, "bandages" );
    you.i_add( item::spawn( "hammer" ) );

    const std::optional<slash_container_ref> ref = slash_container_ref_of( you, *leaf );
    REQUIRE( ref );
    REQUIRE( ref->chain.size() == 2 );
    CHECK( ref->chain[0].ptr == middle );
    CHECK( ref->chain[1].ptr == leaf );
    CHECK( ref->chain[0].index == 0 );
    CHECK( ref->chain[1].index == 0 );
    CHECK( slash_resolve_container( you, *ref ) == leaf );

    const slash_source source = container_source( *ref );
    const slash_snapshot snap = build_slash_snapshot( you, source );
    REQUIRE( snap.available );
    REQUIRE( snap.rows.size() == 1 );
    CHECK( find_row( snap, "bandages" ) != nullptr );

    const slash_source inventory{ slash_source_kind::inventory, tripoint_rel_ms::zero() };
    const slash_snapshot inv = build_slash_snapshot( you, inventory );
    const slash_row *hammer = find_row( inv, "hammer" );
    REQUIRE( hammer != nullptr );
    const slash_move_report put = slash_move_rows( you, inventory, source,
                                  { { slash_row_key( *hammer ) } } );
    CHECK( put.status == slash_move_status::ok );
    CHECK( put.moved == 1 );

    // The hammer must land in the depth-two leaf, not in the middle or root.
    const std::vector<item *> leaf_kids = leaf->contents.all_items_top();
    CHECK( std::ranges::any_of( leaf_kids, []( const item * it ) {
        return it != nullptr && it->typeId().str() == "hammer";
    } ) );
    CHECK( middle->contents.all_items_top().size() == 1 );
    CHECK( parent->contents.all_items_top().size() == 1 );
    const slash_snapshot refilled = build_slash_snapshot( you, source );
    REQUIRE( refilled.available );
    CHECK( find_row( refilled, "hammer" ) != nullptr );
}

TEST_CASE( "slash nested container never redirects to a shifted sibling",
           "[slash][container][inventory]" )
{
    prepare_world( true );
    avatar &you = get_avatar();
    item *parent = wear_container( you, "backpack" );
    REQUIRE( parent != nullptr );
    item *sibling = insert_into( *parent, "backpack" );
    item *selected = insert_into( *parent, "backpack" );
    REQUIRE( sibling != nullptr );
    REQUIRE( selected != nullptr );
    insert_into( *selected, "bandages" );
    you.i_add( item::spawn( "hammer" ) );

    const std::optional<slash_container_ref> ref = slash_container_ref_of( you, *selected );
    REQUIRE( ref );
    REQUIRE( ref->chain.size() == 1 );
    CHECK( ref->chain.front().ptr == selected );
    CHECK( slash_resolve_container( you, *ref ) == selected );
    const slash_source source = container_source( *ref );
    const slash_source inventory{ slash_source_kind::inventory, tripoint_rel_ms::zero() };

    // Remove the first sibling and append another same-type one. The captured
    // index 1 now names the new sibling at the same position the old identity
    // only checked by type; the exact-instance chain must refuse it.
    auto removed = sibling->detach();
    item *shifted_in = insert_into( *parent, "backpack" );
    REQUIRE( shifted_in != nullptr );
    REQUIRE( shifted_in != selected );

    item *resolved = slash_resolve_container( you, *ref );
    CHECK( resolved != shifted_in );
    const slash_snapshot inv = build_slash_snapshot( you, inventory );
    const slash_row *hammer = find_row( inv, "hammer" );
    REQUIRE( hammer != nullptr );

    if( resolved == nullptr ) {
        // Explicit failure, never a guess: the pane says the container is gone
        // and the put is refused with the item left in the backpack.
        const slash_snapshot invalid = build_slash_snapshot( you, source );
        CHECK_FALSE( invalid.available );
        CHECK( invalid.problem.find( "失效" ) != std::string::npos );

        const slash_move_report put = slash_move_rows( you, inventory, source,
                                      { { slash_row_key( *hammer ) } } );
        CHECK( put.status == slash_move_status::not_available );
        CHECK( put.message.find( "失效" ) != std::string::npos );
        CHECK( find_row( build_slash_snapshot( you, inventory ), "hammer" ) != nullptr );
        CHECK( selected->contents.all_items_top().size() == 1 );
        CHECK( shifted_in->contents.empty() );
    } else {
        // The other allowed outcome: still the exact original container.
        CHECK( resolved == selected );
        const slash_move_report put = slash_move_rows( you, inventory, source,
                                      { { slash_row_key( *hammer ) } } );
        CHECK( put.status == slash_move_status::ok );
        const std::vector<item *> kids = selected->contents.all_items_top();
        CHECK( std::ranges::any_of( kids, []( const item * it ) {
            return it != nullptr && it->typeId().str() == "hammer";
        } ) );
        CHECK( shifted_in->contents.empty() );
    }
    CHECK( removed.get() != nullptr );
}

TEST_CASE( "slash container refuses an oversized item and keeps both sides",
           "[slash][container][inventory]" )
{
    prepare_world();
    avatar &you = get_avatar();
    item &bottle = you.i_add( item::spawn( "bottle_plastic" ) );
    you.i_add( item::spawn( "2x4" ) );

    const std::optional<slash_container_ref> ref = slash_container_ref_of( you, bottle );
    REQUIRE( ref );
    const slash_source source = container_source( *ref );
    const slash_source inventory{ slash_source_kind::inventory, tripoint_rel_ms::zero() };
    const slash_snapshot before = build_slash_snapshot( you, inventory );
    const slash_row *plank = find_row( before, "2x4" );
    REQUIRE( plank != nullptr );

    const slash_move_report report = slash_move_rows( you, inventory, source,
                                   { { slash_row_key( *plank ) } } );
    CHECK( report.status == slash_move_status::no_space );
    CHECK( report.moved == 0 );
    CHECK( report.message.find( "留在原位" ) != std::string::npos );
    CHECK( bottle.contents.empty() );
    CHECK( find_row( build_slash_snapshot( you, inventory ), "2x4" ) != nullptr );
}

TEST_CASE( "slash move rejects two panes naming the same container",
           "[slash][container][inventory]" )
{
    prepare_world( true );
    avatar &you = get_avatar();
    item *bag = wear_container( you, "backpack" );
    REQUIRE( bag != nullptr );
    insert_into( *bag, "bandages" );

    const std::optional<slash_container_ref> ref = slash_container_ref_of( you, *bag );
    REQUIRE( ref );
    const slash_source source = container_source( *ref );
    const slash_snapshot snap = build_slash_snapshot( you, source );
    REQUIRE( snap.rows.size() == 1 );

    const slash_move_report report = slash_move_rows( you, source, source, requests_for( snap ) );
    CHECK( report.status == slash_move_status::same_source );
    CHECK( report.moved == 0 );
    CHECK( bag->contents.all_items_top().size() == 1 );
}

TEST_CASE( "slash container snapshot layers nested containers as parent and child rows",
           "[slash][container][ui][inventory]" )
{
    prepare_world( true );
    avatar &you = get_avatar();
    item *bag = wear_container( you, "backpack" );
    REQUIRE( bag != nullptr );
    insert_into( *bag, "bandages" );
    item *inner = insert_into( *bag, "backpack" );
    REQUIRE( inner != nullptr );
    insert_into( *inner, "rock" );

    const std::optional<slash_container_ref> ref = slash_container_ref_of( you, *bag );
    REQUIRE( ref );
    const slash_source source = container_source( *ref );
    const slash_snapshot snap = build_slash_snapshot( you, source );
    REQUIRE( snap.available );
    REQUIRE( snap.rows.size() == 3 );

    const slash_row *loose = find_row( snap, "bandages" );
    const slash_row *parent = find_row( snap, "backpack" );
    const slash_row *child = find_row( snap, "rock" );
    REQUIRE( loose != nullptr );
    REQUIRE( parent != nullptr );
    REQUIRE( child != nullptr );
    CHECK( loose->depth == 0 );
    CHECK( loose->parent_index == -1 );
    CHECK( parent->depth == 0 );
    CHECK( parent->parent_index == -1 );
    CHECK( child->depth == 1 );
    const int loose_index = static_cast<int>( loose - snap.rows.data() );
    const int parent_index = static_cast<int>( parent - snap.rows.data() );
    const int child_index = static_cast<int>( child - snap.rows.data() );
    CHECK( child->parent_index == parent_index );
    CHECK( child->parent_index != loose_index );
    CHECK( parent->weight > child->weight );
    CHECK( slash_row_key( *loose ) != slash_row_key( *parent ) );
    CHECK( slash_row_key( *parent ) != slash_row_key( *child ) );
    // The nested child is already inside its parent's weight; totals count
    // only root rows so it is never double counted.
    CHECK( snap.total_weight == loose->weight + parent->weight );
    CHECK( snap.total_volume == loose->volume + parent->volume );

    const auto all_rows = []( std::size_t ) {
        return true;
    };
    const auto key_of = [&snap]( std::size_t index ) {
        return slash_sort_key( snap.rows[index] );
    };
    const auto parent_of = [&snap]( std::size_t index ) {
        return snap.rows[index].parent_index;
    };
    for( const ui2::list::sort_order order : { ui2::list::sort_order::name,
            ui2::list::sort_order::weight, ui2::list::sort_order::volume,
            ui2::list::sort_order::count } ) {
        const std::vector<int> ordered = ui2::list::view_indices( snap.rows.size(), {
            .keep = all_rows,
            .key_of = key_of,
            .order = order,
            .parent_of = parent_of,
        } );
        REQUIRE( ordered.size() == 3 );
        const auto parent_pos = std::ranges::find( ordered, parent_index );
        REQUIRE( parent_pos != ordered.end() );
        REQUIRE( parent_pos + 1 != ordered.end() );
        CHECK( *( parent_pos + 1 ) == child_index );
    }
}

TEST_CASE( "slash two container transfer leaves the item only in the target",
           "[slash][container][ui][inventory]" )
{
    prepare_world( true );
    avatar &you = get_avatar();
    item *source_bag = wear_container( you, "backpack" );
    item *target_bag = wear_container( you, "backpack" );
    REQUIRE( source_bag != nullptr );
    REQUIRE( target_bag != nullptr );
    insert_into( *source_bag, "hammer" );
    insert_into( *target_bag, "bandages" );

    const std::optional<slash_container_ref> source_ref = slash_container_ref_of( you, *source_bag );
    const std::optional<slash_container_ref> target_ref = slash_container_ref_of( you, *target_bag );
    REQUIRE( source_ref );
    REQUIRE( target_ref );
    const slash_source from = container_source( *source_ref );
    const slash_source to = container_source( *target_ref );
    const slash_snapshot before = build_slash_snapshot( you, from );
    const slash_row *hammer = find_row( before, "hammer" );
    REQUIRE( hammer != nullptr );

    const slash_move_report report =
        slash_move_rows( you, from, to, { { slash_row_key( *hammer ) } } );
    CHECK( report.status == slash_move_status::ok );
    CHECK( report.moved == 1 );
    CHECK( source_bag->contents.all_items_top().empty() );
    CHECK( target_bag->contents.all_items_top().size() == 2 );
    const slash_snapshot target_after = build_slash_snapshot( you, to );
    CHECK( find_row( target_after, "hammer" ) != nullptr );
    CHECK( find_row( target_after, "bandages" ) != nullptr );
}

TEST_CASE( "slash nested container child move updates parent weight and totals",
           "[slash][container][ui][inventory]" )
{
    prepare_world( true );
    avatar &you = get_avatar();
    item *bag = wear_container( you, "backpack" );
    REQUIRE( bag != nullptr );
    item *inner = insert_into( *bag, "backpack" );
    REQUIRE( inner != nullptr );
    insert_into( *inner, "rock" );

    const std::optional<slash_container_ref> ref = slash_container_ref_of( you, *bag );
    REQUIRE( ref );
    const slash_source source = container_source( *ref );
    const slash_snapshot before = build_slash_snapshot( you, source );
    REQUIRE( before.available );
    const slash_row *parent_before = find_row( before, "backpack" );
    const slash_row *child = find_row( before, "rock" );
    REQUIRE( parent_before != nullptr );
    REQUIRE( child != nullptr );
    const units::mass parent_weight_before = parent_before->weight;
    const units::mass total_weight_before = before.total_weight;
    const std::string child_key = slash_row_key( *child );

    const slash_source inventory{ slash_source_kind::inventory, tripoint_rel_ms::zero() };
    const slash_move_report out =
        slash_move_rows( you, source, inventory, { { child_key } } );
    CHECK( out.status == slash_move_status::ok );
    CHECK( out.moved == 1 );
    CHECK( inner->contents.all_items_top().empty() );
    CHECK( bag->contents.all_items_top().size() == 1 );
    CHECK( find_row( build_slash_snapshot( you, inventory ), "rock" ) != nullptr );

    const slash_snapshot after = build_slash_snapshot( you, source );
    REQUIRE( after.available );
    CHECK( after.rows.size() == 1 );
    CHECK( find_row( after, "rock" ) == nullptr );
    const slash_row *parent_after = find_row( after, "backpack" );
    REQUIRE( parent_after != nullptr );
    CHECK( parent_after->depth == 0 );
    CHECK( parent_after->parent_index == -1 );
    CHECK( parent_after->weight < parent_weight_before );
    CHECK( after.total_weight < total_weight_before );
}

TEST_CASE( "slash nested container parent move carries its child once",
           "[slash][container][ui][inventory]" )
{
    prepare_world( true );
    avatar &you = get_avatar();
    item *bag = wear_container( you, "backpack" );
    REQUIRE( bag != nullptr );
    insert_into( *bag, "hammer" );
    item *inner = insert_into( *bag, "backpack" );
    REQUIRE( inner != nullptr );
    insert_into( *inner, "rock" );

    const std::optional<slash_container_ref> ref = slash_container_ref_of( you, *bag );
    REQUIRE( ref );
    const slash_source source = container_source( *ref );
    const slash_snapshot before = build_slash_snapshot( you, source );
    const slash_row *parent = find_row( before, "backpack" );
    const slash_row *child = find_row( before, "rock" );
    REQUIRE( parent != nullptr );
    REQUIRE( child != nullptr );

    const slash_source inventory{ slash_source_kind::inventory, tripoint_rel_ms::zero() };
    const std::vector<slash_move_request> requests = {
        { slash_row_key( *parent ) }, { slash_row_key( *child ) },
    };
    const slash_move_report out = slash_move_rows( you, source, inventory, requests );
    CHECK( out.status == slash_move_status::ok );
    CHECK( out.moved == 1 );
    CHECK( inner->contents.all_items_top().size() == 1 );
    CHECK( bag->contents.all_items_top().size() == 1 );
    const slash_snapshot before_other = build_slash_snapshot( you, source );
    REQUIRE( before_other.rows.size() == 1 );
    CHECK( find_row( before_other, "hammer" ) != nullptr );

    const slash_snapshot inv = build_slash_snapshot( you, inventory );
    REQUIRE( inv.rows.size() == 1 );
    CHECK( find_row( inv, "backpack" ) != nullptr );
    CHECK( find_row( inv, "hammer" ) == nullptr );
    CHECK( find_row( inv, "rock" ) == nullptr );
}

TEST_CASE( "slash move all moves a nested container subtree intact",
           "[slash][container][ui][inventory]" )
{
    prepare_world( true );
    avatar &you = get_avatar();
    item *bag = wear_container( you, "backpack" );
    REQUIRE( bag != nullptr );
    insert_into( *bag, "hammer" );
    item *inner = insert_into( *bag, "backpack" );
    REQUIRE( inner != nullptr );
    insert_into( *inner, "rock" );

    const std::optional<slash_container_ref> ref = slash_container_ref_of( you, *bag );
    REQUIRE( ref );
    const slash_source source = container_source( *ref );
    const slash_source inventory{ slash_source_kind::inventory, tripoint_rel_ms::zero() };
    const slash_move_report out = slash_move_all( you, source, inventory );
    CHECK( out.status == slash_move_status::ok );
    CHECK( out.moved == 2 );
    CHECK( bag->contents.all_items_top().empty() );
    CHECK( inner->contents.all_items_top().size() == 1 );

    const slash_snapshot inv = build_slash_snapshot( you, inventory );
    REQUIRE( inv.rows.size() == 2 );
    CHECK( find_row( inv, "backpack" ) != nullptr );
    CHECK( find_row( inv, "hammer" ) != nullptr );
    CHECK( find_row( inv, "rock" ) == nullptr );
}

TEST_CASE( "slash list projects rows through shared ui2 list filter and sort",
           "[slash][ui][inventory]" )
{
    slash_snapshot snap;
    const auto add_row = [&snap]( const char *category, const char *name, units::mass weight,
    units::volume volume, int count ) {
        slash_row row;
        row.category_name = category;
        row.name = name;
        row.weight = weight;
        row.volume = volume;
        row.count = count;
        snap.rows.push_back( row );
    };
    add_row( "x", "beta", 2_gram, 10_ml, 1 );
    add_row( "x", "alpha", 2_gram, 20_ml, 3 );
    add_row( "y", "gamma", 5_gram, 5_ml, 2 );

    const auto all = []( std::size_t ) {
        return true;
    };
    const auto key_of = [&snap]( std::size_t index ) {
        return slash_sort_key( snap.rows[index] );
    };
    const auto view = [&]( ui2::list::sort_order order,
    const std::function<bool( std::size_t )> &keep ) {
        return ui2::list::view_indices( snap.rows.size(), {
            .keep = keep, .key_of = key_of, .order = order,
        } );
    };
    CHECK( view( ui2::list::sort_order::name, all ) == std::vector<int>{ 1, 0, 2 } );
    CHECK( view( ui2::list::sort_order::weight, all ) == std::vector<int>{ 2, 1, 0 } );
    CHECK( view( ui2::list::sort_order::volume, all ) == std::vector<int>{ 1, 0, 2 } );
    CHECK( view( ui2::list::sort_order::count, all ) == std::vector<int>{ 1, 2, 0 } );

    // Filtering is the shared list filter with the slash row predicate, not a
    // second implementation: case-insensitive "PH" selects only alpha.
    const auto filter_match = [&snap]( std::size_t index ) {
        return slash_row_matches( snap.rows[index], "PH" );
    };
    CHECK( view( ui2::list::sort_order::name, filter_match ) == std::vector<int>{ 1 } );
    CHECK( view( ui2::list::sort_order::weight, filter_match ) == std::vector<int>{ 1 } );
}

#if defined( TILES )
TEST_CASE( "slash list paging keeps shared viewport focus and checked keys",
           "[slash][ui][inventory]" )
{
    prepare_world();
    ui2::slash::reset_session();
    ui2::slash::set_open( true );

    ui2::list::viewport view;
    view.maxitems = 10;
    ui2::slash::set_debug_viewport_for_test( 0, view );
    ui2::slash::set_debug_checked_for_test( 0, { "cat|rock|12" } );

    ui2::slash::debug_page_for_test( 0, true, 35 );
    auto state = ui2::slash::debug_state_for_test();
    CHECK( state.viewport[0].start == 10 );
    CHECK( state.viewport[0].selected == 10 );
    CHECK( state.viewport[0].visible_end( 35 ) == 20 );
    CHECK( state.checked[0] == std::vector<std::string>{ "cat|rock|12" } );

    ui2::slash::debug_page_for_test( 0, true, 35 );
    ui2::slash::debug_page_for_test( 0, true, 35 );
    state = ui2::slash::debug_state_for_test();
    CHECK( state.viewport[0].start == 30 );
    CHECK( state.viewport[0].selected == 30 );
    CHECK( state.viewport[0].visible_end( 35 ) == 35 );
    CHECK( state.checked[0] == std::vector<std::string>{ "cat|rock|12" } );

    ui2::slash::debug_page_for_test( 0, false, 35 );
    state = ui2::slash::debug_state_for_test();
    CHECK( state.viewport[0].start == 20 );
    CHECK( state.viewport[0].selected == 20 );
    CHECK( state.checked[0] == std::vector<std::string>{ "cat|rock|12" } );
    ui2::slash::reset_session();
}
#endif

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

TEST_CASE( "slash long notices and estimates keep their full tail inside the pane width",
           "[slash][ui][pickup][truncation]" )
{
    const std::string status =
        "容器·背包[9] ｜ 装有 3 件物品的 信使包 → 背包：拒绝搬运：超出体积上限"
        "（本批 0.01 L，已装 8.06 / 6.50 L）；物品留在原位";
    for( const float width : { 534.0f, 560.0f, 900.0f, 1156.0f } ) {
        const auto lines = ui2::list::wrap_text_lines( status, width, &fixed_text_width );
        REQUIRE_FALSE( lines.empty() );
        const std::string joined = join_lines( lines );
        CHECK( joined == status );
        CHECK( joined.ends_with( "物品留在原位" ) );
        for( const ui2::list::text_line &line : lines ) {
            CHECK( fixed_text_width( line.text ) <= width + 0.01f );
            CHECK( line.width <= width + 0.01f );
        }
    }

    const std::string summary = "共 36 项 ｜ 25.30 kg ｜ 20.97 L ｜ 勾选 2 行";
    const std::string estimate = "预估 6.65 kg / 7.50 L";
    for( const float width : { 534.0f, 560.0f } ) {
        const auto layout = ui2::slash::layout_stats_lines( {
            .summary = summary,
            .estimate = estimate,
            .max_width = width,
            .gap = 8.0f,
            .measure = &fixed_text_width,
        } );
        CHECK_FALSE( layout.estimate_inline );
        CHECK( join_lines( layout.summary_lines ) == summary );
        CHECK( join_lines( layout.estimate_lines ) == estimate );
        CHECK_FALSE( layout.estimate_lines.empty() );
        CHECK( layout.estimate_lines.back().text.find( "/ 7.50 L" ) != std::string::npos );
        for( const ui2::list::text_line &line : layout.summary_lines ) {
            CHECK( line.width <= width + 0.01f );
        }
        for( const ui2::list::text_line &line : layout.estimate_lines ) {
            CHECK( line.width <= width + 0.01f );
        }
    }

    const auto inline_layout = ui2::slash::layout_stats_lines( {
        .summary = summary,
        .estimate = estimate,
        .max_width = 700.0f,
        .gap = 8.0f,
        .measure = &fixed_text_width,
    } );
    CHECK( inline_layout.estimate_inline );
    REQUIRE( inline_layout.estimate_lines.size() == 1 );
    CHECK( inline_layout.summary_lines.front().width + 8.0f +
           inline_layout.estimate_lines.front().width <= 700.0f + 0.01f );
    CHECK( inline_layout.estimate_lines.front().text.ends_with( "/ 7.50 L" ) );
}

#if defined( TILES )
namespace
{

struct slash_imgui_context {
    ImGuiContext *previous = ImGui::GetCurrentContext();
    ImGuiContext *context = ImGui::CreateContext();
    unsigned char *font_pixels = nullptr;

    slash_imgui_context() {
        if( context == nullptr ) {
            return;
        }
        ImGuiIO &io = ImGui::GetIO();
        io.DisplaySize = ImVec2( 1920.0f, 1080.0f );
        io.DeltaTime = 1.0f / 60.0f;
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        int width = 0;
        int height = 0;
        io.Fonts->GetTexDataAsRGBA32( &font_pixels, &width, &height );
        io.Fonts->SetTexID( static_cast<ImTextureID>( 1 ) );
    }

    ~slash_imgui_context() {
        if( context != nullptr ) {
            ImGui::DestroyContext( context );
        }
        if( previous != nullptr ) {
            ImGui::SetCurrentContext( previous );
        }
    }

    slash_imgui_context( const slash_imgui_context & ) = delete;
    auto operator=( const slash_imgui_context & ) -> slash_imgui_context & = delete;

    auto valid() const -> bool {
        return context != nullptr && font_pixels != nullptr;
    }
};

auto join_strings( const std::vector<std::string> &lines ) -> std::string
{
    std::string joined;
    for( const std::string &line : lines ) {
        joined += line;
    }
    return joined;
}

} // namespace

TEST_CASE( "slash panel draw keeps rejection notice and checked estimate whole",
           "[slash][ui][pickup][frame][truncation]" )
{
    prepare_world();
    ui2::slash::reset_session();
    avatar &you = get_avatar();
    you.i_add( item::spawn( "bandages" ) );
    const slash_source inventory{ slash_source_kind::inventory, tripoint_rel_ms::zero() };
    const slash_snapshot snap = build_slash_snapshot( you, inventory );
    REQUIRE_FALSE( snap.rows.empty() );
    ui2::slash::set_debug_checked_for_test( 0, { slash_row_key( snap.rows.front() ) } );

    const std::string long_status =
        "容器·背包[9] ｜ 装有 3 件物品的 信使包 → 背包：拒绝搬运：超出体积上限"
        "（本批 0.01 L，已装 8.06 / 6.50 L）；物品留在原位";
    ui2::slash::set_debug_status_for_test( long_status, true );
    ui2::slash::set_open( true );

    slash_imgui_context imgui;
    REQUIRE( imgui.valid() );
    for( const ImVec2 display : { ImVec2( 1920.0f, 1080.0f ), ImVec2( 1366.0f, 768.0f ) } ) {
        ImGui::GetIO().DisplaySize = display;
        for( int frame = 0; frame < 2; ++frame ) {
            ImGui::NewFrame();
            ui2::slash::draw();
            ImGui::EndFrame();
        }
        const ui2::slash::debug_render_state render =
            ui2::slash::debug_last_render_for_test();
        REQUIRE_FALSE( render.status_lines.empty() );
        const std::string rendered_status = join_strings( render.status_lines );
        CHECK( rendered_status == long_status );
        CHECK( rendered_status.ends_with( "物品留在原位" ) );
        CHECK( render.status_available_width > 0.0f );
        CHECK( render.status_max_line_width <= render.status_available_width + 0.05f );
        CHECK( render.footer_height > 0.0f );

        const auto &stats = render.stats[0];
        REQUIRE_FALSE( stats.estimate.empty() );
        CHECK( stats.summary.find( "勾选 1 行" ) != std::string::npos );
        CHECK( join_strings( stats.summary_lines ) == stats.summary );
        CHECK( stats.estimate.find( "预估 " ) != std::string::npos );
        CHECK( stats.estimate.find( "/ " ) != std::string::npos );
        CHECK( stats.estimate.ends_with( " L" ) );
        CHECK( join_strings( stats.estimate_lines ) == stats.estimate );
        CHECK( stats.available_width > 0.0f );
        CHECK( stats.max_line_width <= stats.available_width + 0.05f );
    }
    ui2::slash::reset_session();
}

namespace
{

struct slash_context_menu_cleanup {
    ~slash_context_menu_cleanup() {
        ui2::slash::set_open( false );
        ui2::reset_session();
        clear_all_state();
    }
};

void add_many_slash_items( avatar &you )
{
    const char *const item_ids[] = {
        "bandages", "rock", "hammer", "jeans", "2x4", "rag", "paper", "thread",
        "pockknife", "scissors", "water_clean", "bottle_plastic", "aspirin",
        "backpack", "matches", "lighter", "flashlight", "battery", "nail",
        "scrap", "stick", "splinter", "towel", "tshirt", "vest", "apple",
        "banana", "bread", "garlic", "sugar",
    };
    for( const char *id : item_ids ) {
        you.i_add( item::spawn( id ) );
    }
}

} // namespace

TEST_CASE( "slash row right-click menu shares inline actions and keeps checks",
           "[slash][ui][inventory]" )
{
    slash_context_menu_cleanup cleanup;
    prepare_world();
    avatar &you = get_avatar();
    you.i_add( item::spawn( "bandages" ) );
    you.i_add( item::spawn( "hammer" ) );
    you.i_add( item::spawn( "rock" ) );

    ui2::reset_session();
    slash_imgui_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2( 1920.0f, 1080.0f );
    ui2::slash::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::slash::draw();
        ImGui::EndFrame();
    };
    const auto click_button = [&]( ImGuiMouseButton button, float x, float y ) {
        io.AddMousePosEvent( x, y );
        io.AddMouseButtonEvent( button, true );
        frame();
        io.AddMouseButtonEvent( button, false );
        frame();
    };
    frame();
    frame();

    const auto &rects = ui2::slash::row_rects_for_test();
    const auto target_it = std::ranges::find_if( rects, []( const ui2::slash::slash_row_rect & r ) {
        return r.pane == 0 && r.display_row > 0;
    } );
    REQUIRE( target_it != rects.end() );
    const ui2::slash::slash_row_rect target = *target_it;
    const float click_x = ( target.rect.x0 + target.rect.x1 ) * 0.5f;
    const float click_y = ( target.rect.y0 + target.rect.y1 ) * 0.5f;
    click_button( ImGuiMouseButton_Right, click_x, click_y );

    const auto state_before = ui2::slash::debug_state_for_test();
    CHECK( state_before.viewport[0].selected == target.display_row );
    CHECK( state_before.checked[0].empty() );
    REQUIRE( ui2::slash::context_menu_open() );
    const auto menu = ui2::slash::context_menu_state_for_test();
    REQUIRE( menu.open );
    REQUIRE( menu.valid );
    CHECK( menu.pointer.x0 == Approx( click_x ).margin( 1.0f ) );
    CHECK( menu.pointer.y0 == Approx( click_y ).margin( 1.0f ) );

    const auto inline_query = ui2::slash::inline_row_action_query_for_test();
    CHECK( inline_query.pane == 0 );
    CHECK( inline_query.key == target.key );
    const auto inline_items = ui2::slash::inline_row_actions_for_test();
    const auto shared_items = ui2::slash::context_menu_row_actions( inline_query );
    REQUIRE( inline_items.size() == 2 );
    REQUIRE( shared_items.size() == 2 );
    REQUIRE( menu.items.size() == 2 );
    for( auto i = std::size_t{ 0 }; i < shared_items.size(); ++i ) {
        INFO( "slash context menu item index " << i );
        CHECK( inline_items[i].id == shared_items[i].id );
        CHECK( inline_items[i].action_id == shared_items[i].action_id );
        CHECK( inline_items[i].label == shared_items[i].label );
        CHECK( inline_items[i].enabled == shared_items[i].enabled );
        CHECK( inline_items[i].reason == shared_items[i].reason );
        CHECK( menu.items[i].id == inline_items[i].id );
        CHECK( menu.items[i].action_id == inline_items[i].action_id );
        CHECK( menu.items[i].label == inline_items[i].label );
        CHECK( menu.items[i].enabled == inline_items[i].enabled );
        CHECK( menu.items[i].reason == inline_items[i].reason );
        CHECK( menu.items[i].rect.x1 > menu.items[i].rect.x0 );
        CHECK( menu.items[i].rect.y1 > menu.items[i].rect.y0 );
    }
    CHECK( menu.items[0].id == ui2::slash::row_action_id::toggle_checked );
    CHECK( menu.items[1].id == ui2::slash::row_action_id::move_to_other );
    CHECK( menu.cancel_visible );
    CHECK( menu.cancel_rect.x1 > menu.cancel_rect.x0 );
    CHECK( menu.cancel_rect.y1 > menu.cancel_rect.y0 );

    // Disabled entries stay visible and carry the shared refusal reason.
    ui2::slash::row_action_query unavailable = inline_query;
    unavailable.destination_available = false;
    unavailable.destination_problem = "对侧来源不可用";
    const auto disabled_items = ui2::slash::context_menu_row_actions( unavailable );
    REQUIRE( disabled_items.size() == 2 );
    CHECK_FALSE( disabled_items[1].enabled );
    CHECK( disabled_items[1].reason == "对侧来源不可用" );

    // Clicking the trailing cancel entry closes only the menu.
    click_button( ImGuiMouseButton_Left,
                  ( menu.cancel_rect.x0 + menu.cancel_rect.x1 ) * 0.5f,
                  ( menu.cancel_rect.y0 + menu.cancel_rect.y1 ) * 0.5f );
    CHECK_FALSE( ui2::slash::context_menu_open() );
    CHECK_FALSE( ui2::slash::context_menu_state_for_test().open );
    CHECK( ui2::slash::is_open() );
    const auto after_cancel = ui2::slash::debug_state_for_test();
    CHECK( after_cancel.viewport[0].selected == target.display_row );
    CHECK( after_cancel.checked[0].empty() );

    // Reopen and run the shared toggle action through the menu.
    click_button( ImGuiMouseButton_Right, click_x, click_y );
    const auto reopened = ui2::slash::context_menu_state_for_test();
    REQUIRE( reopened.open );
    REQUIRE( reopened.items.size() == 2 );
    REQUIRE( reopened.items[0].enabled );
    click_button( ImGuiMouseButton_Left,
                  ( reopened.items[0].rect.x0 + reopened.items[0].rect.x1 ) * 0.5f,
                  ( reopened.items[0].rect.y0 + reopened.items[0].rect.y1 ) * 0.5f );
    CHECK_FALSE( ui2::slash::context_menu_open() );
    const auto after_toggle = ui2::slash::debug_state_for_test();
    REQUIRE( after_toggle.checked[0].size() == 1 );
    CHECK( after_toggle.checked[0].front() == target.key );
    CHECK( after_toggle.viewport[0].selected == target.display_row );
}

TEST_CASE( "slash context menu blocks shortcuts and Escape closes only the menu",
           "[slash][ui][inventory][overlay_kb]" )
{
    slash_context_menu_cleanup cleanup;
    prepare_world();
    add_many_slash_items( get_avatar() );
    ui2::reset_session();
    slash_imgui_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2( 1920.0f, 1080.0f );
    ui2::slash::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::slash::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();
    const auto initial = ui2::slash::debug_state_for_test();
    const int page = initial.viewport[0].maxitems;
    REQUIRE( page > 0 );
    ui2::slash::debug_page_for_test( 0, true, 30 );
    frame();
    frame();
    const auto paged = ui2::slash::debug_state_for_test();
    REQUIRE( paged.viewport[0].start > 0 );

    const auto &rects = ui2::slash::row_rects_for_test();
    const auto target_it = std::ranges::find_if( rects, [&]( const ui2::slash::slash_row_rect & r ) {
        return r.pane == 0 && r.display_row >= paged.viewport[0].start;
    } );
    REQUIRE( target_it != rects.end() );
    const ui2::slash::slash_row_rect target = *target_it;
    const int selected_before = target.display_row;
    const int start_before = paged.viewport[0].start;
    const float scroll_before = paged.scroll_y[0];
    const std::string status_before = paged.status;
    const auto click_button = [&]( ImGuiMouseButton button, float x, float y ) {
        io.AddMousePosEvent( x, y );
        io.AddMouseButtonEvent( button, true );
        frame();
        io.AddMouseButtonEvent( button, false );
        frame();
    };
    const auto open_menu = [&]() {
        click_button( ImGuiMouseButton_Right,
                      ( target.rect.x0 + target.rect.x1 ) * 0.5f,
                      ( target.rect.y0 + target.rect.y1 ) * 0.5f );
        REQUIRE( ui2::slash::context_menu_open() );
        REQUIRE( ui2::slash::context_menu_state_for_test().open );
    };
    const auto state_unchanged = [&]() {
        const auto state = ui2::slash::debug_state_for_test();
        CHECK( state.viewport[0].selected == selected_before );
        CHECK( state.viewport[0].start == start_before );
        CHECK( state.scroll_y[0] == scroll_before );
        CHECK( state.status == status_before );
        CHECK( state.checked[0].empty() );
    };

    open_menu();
    // Every letter shortcut, panel action key and text/wheel event is swallowed
    // while the menu owns input; the row list behind it does not move.
    const int blocked_keys[] = {
        SDLK_Q, SDLK_1, SDLK_N, SDLK_X, SDLK_E, SDLK_F1, SDLK_TAB, SDLK_SPACE,
    };
    for( const int key : blocked_keys ) {
        INFO( "blocked slash menu key " << key );
        CHECK( ui2::slash::handle_key( key, false, false ) );
        CHECK( ui2::slash::context_menu_state_for_test().open );
        state_unchanged();
        CHECK_FALSE( ui2::slash::has_deferred_action() );
        CHECK( ui2::slash::is_open() );
    }
    for( const char *typed : { "Q", "1", "N", "e" } ) {
        INFO( "blocked slash menu text " << typed );
        CHECK( ui2::slash::handle_text( typed ) );
        CHECK( ui2::slash::context_menu_state_for_test().open );
    }
    CHECK( ui2::slash::handle_wheel( -1.0f ) );
    frame();
    CHECK( ui2::slash::context_menu_state_for_test().open );
    state_unchanged();

    // Up/Down navigate only the menu entries; the list selection/scroll stay.
    REQUIRE( ui2::slash::handle_key( SDLK_DOWN, false, false ) );
    frame();
    CHECK( ui2::slash::context_menu_state_for_test().cursor == 1 );
    state_unchanged();
    REQUIRE( ui2::slash::handle_key( SDLK_DOWN, false, false ) );
    frame();
    CHECK( ui2::slash::context_menu_state_for_test().cursor == 2 );
    REQUIRE( ui2::slash::handle_key( SDLK_UP, false, false ) );
    frame();
    CHECK( ui2::slash::context_menu_state_for_test().cursor == 1 );
    REQUIRE( ui2::slash::handle_key( SDLK_DOWN, false, false ) );
    frame();
    REQUIRE( ui2::slash::context_menu_state_for_test().cursor == 2 );

    // Enter on the cancel entry closes only the menu.
    REQUIRE( ui2::slash::handle_key( SDLK_RETURN, false, false ) );
    CHECK( ui2::slash::handle_text( "\r" ) );
    frame();
    frame();
    CHECK_FALSE( ui2::slash::context_menu_open() );
    CHECK_FALSE( ui2::slash::context_menu_state_for_test().open );
    CHECK( ui2::slash::is_open() );
    state_unchanged();

    // Escape prioritizes closing only the menu and keeps selection/scroll.
    open_menu();
    REQUIRE( ui2::slash::handle_key( SDLK_ESCAPE, false, false ) );
    frame();
    frame();
    CHECK_FALSE( ui2::slash::context_menu_open() );
    CHECK_FALSE( ui2::slash::context_menu_state_for_test().open );
    CHECK( ui2::slash::is_open() );
    state_unchanged();

    // Once closed, ordinary shortcut keys are no longer swallowed by the menu.
    CHECK_FALSE( ui2::slash::handle_key( SDLK_Q, false, false ) );

    // Clicking outside the menu closes it without changing the row selection.
    open_menu();
    click_button( ImGuiMouseButton_Left, 4.0f, 4.0f );
    CHECK_FALSE( ui2::slash::context_menu_open() );
    CHECK( ui2::slash::is_open() );
    state_unchanged();
}

TEST_CASE( "slash context menu clamps inside 1920x1080 and 1366x768 displays",
           "[slash][ui][inventory]" )
{
    const ImVec2 displays[] = { ImVec2( 1920.0f, 1080.0f ), ImVec2( 1366.0f, 768.0f ) };
    for( const ImVec2 display : displays ) {
        slash_context_menu_cleanup cleanup;
        prepare_world();
        add_many_slash_items( get_avatar() );
        ui2::reset_session();
        slash_imgui_context imgui;
        REQUIRE( imgui.valid() );
        ImGuiIO &io = ImGui::GetIO();
        io.DisplaySize = display;
        ui2::slash::set_open( true );
        const auto frame = []() {
            ImGui::NewFrame();
            ui2::slash::draw();
            ImGui::EndFrame();
        };
        frame();
        frame();

        const auto &rects = ui2::slash::row_rects_for_test();
        const auto pane_rows = std::ranges::count_if( rects,
        []( const ui2::slash::slash_row_rect & r ) {
            return r.pane == 0;
        } );
        REQUIRE( pane_rows > 0 );
        const auto last_it = std::ranges::find_if( rects.rbegin(), rects.rend(),
        []( const ui2::slash::slash_row_rect & r ) {
            return r.pane == 0;
        } );
        REQUIRE( last_it != rects.rend() );
        const auto last_row = last_it->rect;
        const float click_x = last_row.x1 - 2.0f;
        const float click_y = last_row.y1 - 2.0f;
        io.AddMousePosEvent( click_x, click_y );
        io.AddMouseButtonEvent( ImGuiMouseButton_Right, true );
        frame();
        io.AddMouseButtonEvent( ImGuiMouseButton_Right, false );
        frame();

        const auto menu = ui2::slash::context_menu_state_for_test();
        INFO( "display " << display.x << "x" << display.y );
        REQUIRE( menu.open );
        REQUIRE( menu.valid );
        CHECK( menu.window.x0 >= 0.0f );
        CHECK( menu.window.y0 >= 0.0f );
        CHECK( menu.window.x1 <= display.x + 0.5f );
        CHECK( menu.window.y1 <= display.y + 0.5f );
        CHECK( menu.pointer.x0 == Approx( click_x ).margin( 1.0f ) );
        CHECK( menu.pointer.y0 == Approx( click_y ).margin( 1.0f ) );
        REQUIRE( menu.items.size() == 2 );
        for( auto i = std::size_t{ 0 }; i < menu.items.size(); ++i ) {
            const auto &item = menu.items[i];
            CAPTURE( item.action_id );
            CHECK( item.rect.x0 >= menu.window.x0 - 0.5f );
            CHECK( item.rect.y0 >= menu.window.y0 - 0.5f );
            CHECK( item.rect.x1 <= menu.window.x1 + 0.5f );
            CHECK( item.rect.y1 <= menu.window.y1 + 0.5f );
            CHECK( item.rect.x1 > item.rect.x0 );
            CHECK( item.rect.y1 > item.rect.y0 );
            CHECK_FALSE( item.label.empty() );
            if( i > 0 ) {
                CHECK( item.rect.y0 >= menu.items[i - 1].rect.y1 - 0.5f );
            }
        }
        CHECK( menu.cancel_visible );
        CHECK( menu.cancel_rect.x0 >= menu.window.x0 - 0.5f );
        CHECK( menu.cancel_rect.x1 <= menu.window.x1 + 0.5f );
        CHECK( menu.cancel_rect.y0 >= menu.items.back().rect.y1 - 0.5f );
        CHECK( menu.cancel_rect.y1 <= menu.window.y1 + 0.5f );
        CHECK( menu.cancel_rect.y1 > menu.cancel_rect.y0 );

        REQUIRE( ui2::slash::handle_key( SDLK_ESCAPE, false, false ) );
        frame();
        frame();
        CHECK_FALSE( ui2::slash::context_menu_state_for_test().open );
    }
}

namespace
{

struct slash_ux_scope {
    bool was_overlay = cata_imgui::is_open();

    slash_ux_scope() {
        ui2::list::set_row_draw_observer_for_test( nullptr );
        ui2::shell::set_panel_button_observer_for_test( nullptr );
        ui2::all_bindings::abandon_request();
        ui2::all_bindings::take_reopen_request();
        ui2::slash::set_open( false );
        ui2::reset_session();
        clear_all_state();
    }

    ~slash_ux_scope() {
        ui2::list::set_row_draw_observer_for_test( nullptr );
        ui2::shell::set_panel_button_observer_for_test( nullptr );
        ui2::all_bindings::abandon_request();
        ui2::all_bindings::take_reopen_request();
        ui2::slash::set_open( false );
        ui2::reset_session();
        if( cata_imgui::initialized() && cata_imgui::is_open() != was_overlay ) {
            cata_imgui::toggle();
        }
        clear_all_state();
    }

    slash_ux_scope( const slash_ux_scope & ) = delete;
    auto operator=( const slash_ux_scope & ) -> slash_ux_scope & = delete;
};

auto button_rects_overlap( const ui2::shell::panel_button_rect &a,
                           const ui2::shell::panel_button_rect &b ) -> bool
{
    constexpr float eps = 0.5f;
    return a.x + a.width > b.x + eps && b.x + b.width > a.x + eps &&
           a.y + a.height > b.y + eps && b.y + b.height > a.y + eps;
}

auto slash_rect_contains( const ui2::slash::layout_rect &outer,
                          const ui2::slash::layout_rect &inner ) -> bool
{
    constexpr float tol = 0.5f;
    return inner.x >= outer.x - tol &&
           inner.y >= outer.y - tol &&
           inner.x + inner.width <= outer.x + outer.width + tol &&
           inner.y + inner.height <= outer.y + outer.height + tol;
}

auto find_slash_active_window( const char *needle ) -> ImGuiWindow *
{
    if( ImGui::GetCurrentContext() == nullptr ) {
        return nullptr;
    }
    for( ImGuiWindow *window : ImGui::GetCurrentContext()->Windows ) {
        if( window != nullptr && window->Active &&
            std::string( window->Name ).find( needle ) != std::string::npos ) {
            return window;
        }
    }
    return nullptr;
}

std::vector<ui2::list::row_layout> g_slash_observed_rows;

auto observe_slash_row_layout( const ui2::list::row_layout &layout ) -> void
{
    g_slash_observed_rows.push_back( layout );
}

auto press_slash_tab_until( ui2::slash::focus_slot target ) -> void
{
    for( int step = 0; step < 24 && ui2::slash::focused_slot() != target; ++step ) {
        REQUIRE( ui2::slash::handle_key( SDLK_TAB, false, false ) );
    }
    REQUIRE( ui2::slash::focused_slot() == target );
}

auto send_runtime_key( ui2_test::cata_imgui_runtime_fixture &runtime, SDL_Keycode key,
                       SDL_Scancode scancode, SDL_Keymod mod = SDL_KMOD_NONE ) -> bool
{
    const SDL_Event down = ui2_test::make_key_event( runtime.window, SDL_EVENT_KEY_DOWN,
                            key, scancode, false, mod );
    const bool consumed = cata_imgui::process_event( down );
    runtime.render();
    const SDL_Event up = ui2_test::make_key_event( runtime.window, SDL_EVENT_KEY_UP,
                          key, scancode, false, mod );
    cata_imgui::process_event( up );
    runtime.render();
    return consumed;
}

auto send_runtime_click( ui2_test::cata_imgui_runtime_fixture &runtime, float x, float y ) -> bool
{
    const SDL_Event move = ui2_test::make_mouse_motion( runtime.window, x, y );
    const bool move_owned = cata_imgui::process_event( move );
    runtime.render();
    const SDL_Event down = ui2_test::make_mouse_button( runtime.window, true, x, y );
    const bool down_owned = cata_imgui::process_event( down );
    runtime.render();
    const SDL_Event up = ui2_test::make_mouse_button( runtime.window, false, x, y );
    const bool up_owned = cata_imgui::process_event( up );
    runtime.render();
    runtime.render();
    return move_owned && down_owned && up_owned;
}

} // namespace

TEST_CASE( "ui2 shell topbar fits 1366x768 and 1920x1080 without horizontal scroll or overlap",
           "[ui][overlay_kb]" )
{
    slash_ux_scope scope;
    prepare_world();
    slash_imgui_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();

    const std::array<ui2::shell::panel, 13> expected_tabs = {
        ui2::shell::panel::aim,
        ui2::shell::panel::gear,
        ui2::shell::panel::activate,
        ui2::shell::panel::slash,
        ui2::shell::panel::craft,
        ui2::shell::panel::construction,
        ui2::shell::panel::messages,
        ui2::shell::panel::zone,
        ui2::shell::panel::world,
        ui2::shell::panel::missions,
        ui2::shell::panel::trade,
        ui2::shell::panel::vehicle,
        ui2::shell::panel::character,
    };

    for( const ImVec2 display : { ImVec2( 1366.0f, 768.0f ), ImVec2( 1920.0f, 1080.0f ) } ) {
        for( const float font_scale : { 1.0f, 1.15f, 1.25f } ) {
            INFO( "display " << display.x << "x" << display.y << " scale=" << font_scale );
            io.DisplaySize = display;
            ImGui::GetStyle().FontScaleMain = font_scale;
            ui2::shell::set_shell_bar_visible( true );
            for( int frame = 0; frame < 3; ++frame ) {
                ImGui::NewFrame();
                ui2::shell::draw();
                ImGui::EndFrame();
            }

            const ui2::shell::topbar_layout_state &bar = ui2::shell::topbar_layout_for_test();
            REQUIRE( bar.valid );
            CHECK( bar.scroll_x == Approx( 0.0f ) );
            CHECK( bar.max_scroll_x == Approx( 0.0f ) );
            CHECK( bar.window_x >= 0.0f );
            CHECK( bar.window_x + bar.window_width <= display.x );
            CHECK( bar.window_y >= 0.0f );
            CHECK( bar.window_y + bar.window_height <= display.y );
            REQUIRE( bar.tab_buttons.size() == expected_tabs.size() );
            REQUIRE( bar.action_buttons.size() == 3 );
            for( const ui2::shell::panel tab : expected_tabs ) {
                CHECK( std::ranges::count( bar.tab_buttons, tab,
                                           &ui2::shell::panel_button_rect::target ) == 1 );
            }

            std::vector<ui2::shell::panel_button_rect> all_controls = bar.tab_buttons;
            all_controls.push_back( bar.status_rect );
            all_controls.insert( all_controls.end(), bar.action_buttons.begin(),
                                 bar.action_buttons.end() );
            for( std::size_t i = 0; i < all_controls.size(); ++i ) {
                const auto &ctrl = all_controls[i];
                CHECK( ctrl.width > 0.0f );
                CHECK( ctrl.height > 0.0f );
                CHECK( ctrl.x >= bar.window_x - 0.5f );
                CHECK( ctrl.x + ctrl.width <= display.x );
                CHECK( ctrl.x + ctrl.width <= bar.window_x + bar.window_width + 0.5f );
                CHECK( ctrl.y >= bar.window_y - 0.5f );
                CHECK( ctrl.y + ctrl.height <= bar.window_y + bar.window_height + 0.5f );
                for( std::size_t j = i + 1; j < all_controls.size(); ++j ) {
                    CHECK_FALSE( button_rects_overlap( ctrl, all_controls[j] ) );
                }
            }
        }
    }
    ImGui::GetStyle().FontScaleMain = 1.0f;
}

TEST_CASE( "ui2 shell topbar click at 1366x768 opens slash panel and real SDL keys work",
           "[slash][ui][overlay_kb]" )
{
    slash_ux_scope scope;
    prepare_world( true );
    avatar &you = get_avatar();
    you.i_add( item::spawn( "bandages" ) );
    you.i_add( item::spawn( "hammer" ) );
    const override_option keybar( "UI2_KEYBAR", "true" );

    ui2_test::cata_imgui_runtime_fixture runtime( 1366, 768 );
    REQUIRE( runtime.valid() );
    runtime.render();
    runtime.render();

    const ui2::shell::topbar_layout_state &bar = ui2::shell::topbar_layout_for_test();
    REQUIRE( bar.valid );
    CHECK( bar.scroll_x == Approx( 0.0f ) );
    CHECK( bar.max_scroll_x == Approx( 0.0f ) );
    CHECK( bar.window_x + bar.window_width <= 1366.5f );

    const auto slash_tab = std::ranges::find( bar.tab_buttons, ui2::shell::panel::slash,
                           &ui2::shell::panel_button_rect::target );
    REQUIRE( slash_tab != bar.tab_buttons.end() );
    CHECK( slash_tab->x + slash_tab->width <= 1366.5f );
    REQUIRE( send_runtime_click( runtime, slash_tab->x + slash_tab->width * 0.5f,
                                 slash_tab->y + slash_tab->height * 0.5f ) );
    REQUIRE( ui2::shell::active() == ui2::shell::panel::slash );
    REQUIRE( ui2::slash::is_open() );
    CHECK( ui2::slash::focused_slot() == ui2::slash::focus_slot::left_list );
    CHECK_FALSE( ui2::slash::keybar_shown_text().empty() );

    // Real F1 opens the key table; real Esc closes only the key table.
    REQUIRE( send_runtime_key( runtime, SDLK_F1, SDL_SCANCODE_F1 ) );
    CHECK( ui2::slash::keys_help_open() );
    CHECK( find_slash_active_window( "键位表" ) != nullptr );
    REQUIRE( send_runtime_key( runtime, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE ) );
    CHECK_FALSE( ui2::slash::keys_help_open() );
    CHECK( ui2::slash::is_open() );

    // Real Shift+Tab lands on left filter; real Esc leaves filter without closing panel;
    // second real Esc closes the slash panel back to the shell bar.
    REQUIRE( send_runtime_key( runtime, SDLK_TAB, SDL_SCANCODE_TAB, SDL_KMOD_SHIFT ) );
    CHECK( ui2::slash::focused_slot() == ui2::slash::focus_slot::left_filter );
    REQUIRE( send_runtime_key( runtime, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE ) );
    CHECK( ui2::slash::focused_slot() == ui2::slash::focus_slot::left_list );
    CHECK( ui2::slash::is_open() );
    REQUIRE( send_runtime_key( runtime, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE ) );
    CHECK_FALSE( ui2::slash::is_open() );
    CHECK( ui2::shell::active() == ui2::shell::panel::none );
}

TEST_CASE( "ui2 shell topbar fits 1366x768 with real font at 1.0/1.15/1.25 and opens activate/construction",
           "[ui][overlay_kb][ui2_activate][ui2_construction]" )
{
    slash_ux_scope scope;
    prepare_world( true );
    ui2_test::cata_imgui_runtime_fixture runtime( 1366, 768 );
    REQUIRE( runtime.valid() );

    const std::array<ui2::shell::panel, 13> expected_tabs = {
        ui2::shell::panel::aim,
        ui2::shell::panel::gear,
        ui2::shell::panel::activate,
        ui2::shell::panel::slash,
        ui2::shell::panel::craft,
        ui2::shell::panel::construction,
        ui2::shell::panel::messages,
        ui2::shell::panel::zone,
        ui2::shell::panel::world,
        ui2::shell::panel::missions,
        ui2::shell::panel::trade,
        ui2::shell::panel::vehicle,
        ui2::shell::panel::character,
    };

    for( const float font_scale : { 1.0f, 1.15f, 1.25f } ) {
        INFO( "real runtime 1366x768 scale=" << font_scale );
        ImGui::GetStyle().FontScaleMain = font_scale;
        ui2::shell::set_shell_bar_visible( true );
        runtime.render();
        runtime.render();
        runtime.render();

        const ui2::shell::topbar_layout_state &bar = ui2::shell::topbar_layout_for_test();
        REQUIRE( bar.valid );
        CHECK( bar.scroll_x == Approx( 0.0f ) );
        CHECK( bar.max_scroll_x == Approx( 0.0f ) );
        CHECK( bar.window_x >= 0.0f );
        CHECK( bar.window_x + bar.window_width <= 1366.0f );
        CHECK( bar.window_y >= 0.0f );
        CHECK( bar.window_y + bar.window_height <= 768.0f );
        REQUIRE( bar.tab_buttons.size() == expected_tabs.size() );
        REQUIRE( bar.action_buttons.size() == 3 );
        for( const ui2::shell::panel tab : expected_tabs ) {
            CHECK( std::ranges::count( bar.tab_buttons, tab,
                                       &ui2::shell::panel_button_rect::target ) == 1 );
        }

        std::vector<ui2::shell::panel_button_rect> all_controls = bar.tab_buttons;
        all_controls.push_back( bar.status_rect );
        all_controls.insert( all_controls.end(), bar.action_buttons.begin(),
                             bar.action_buttons.end() );
        for( std::size_t i = 0; i < all_controls.size(); ++i ) {
            const auto &ctrl = all_controls[i];
            CHECK( ctrl.width > 0.0f );
            CHECK( ctrl.height > 0.0f );
            CHECK( ctrl.x >= bar.window_x - 0.5f );
            CHECK( ctrl.x + ctrl.width <= 1366.0f );
            CHECK( ctrl.x + ctrl.width <= bar.window_x + bar.window_width + 0.5f );
            CHECK( ctrl.y >= bar.window_y - 0.5f );
            CHECK( ctrl.y + ctrl.height <= bar.window_y + bar.window_height + 0.5f );
            for( std::size_t j = i + 1; j < all_controls.size(); ++j ) {
                CHECK_FALSE( button_rects_overlap( ctrl, all_controls[j] ) );
            }
        }
    }

    ImGui::GetStyle().FontScaleMain = 1.0f;
    runtime.render();
    runtime.render();
    const ui2::shell::topbar_layout_state &bar = ui2::shell::topbar_layout_for_test();

    const auto activate_tab = std::ranges::find( bar.tab_buttons, ui2::shell::panel::activate,
                              &ui2::shell::panel_button_rect::target );
    REQUIRE( activate_tab != bar.tab_buttons.end() );
    REQUIRE( send_runtime_click( runtime, activate_tab->x + activate_tab->width * 0.5f,
                                 activate_tab->y + activate_tab->height * 0.5f ) );
    CHECK( ui2::shell::active() == ui2::shell::panel::activate );
    CHECK( ui2::activate::is_open() );
    REQUIRE( send_runtime_key( runtime, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE ) );
    CHECK_FALSE( ui2::activate::is_open() );

    const auto construction_tab = std::ranges::find(
                                      ui2::shell::topbar_layout_for_test().tab_buttons,
                                      ui2::shell::panel::construction,
                                      &ui2::shell::panel_button_rect::target );
    REQUIRE( construction_tab != ui2::shell::topbar_layout_for_test().tab_buttons.end() );
    REQUIRE( send_runtime_click( runtime, construction_tab->x + construction_tab->width * 0.5f,
                                 construction_tab->y + construction_tab->height * 0.5f ) );
    CHECK( ui2::shell::active() == ui2::shell::panel::construction );
    CHECK( ui2::construction::is_open() );
    REQUIRE( send_runtime_key( runtime, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE ) );
    CHECK_FALSE( ui2::construction::is_open() );
    CHECK( ui2::shell::active() == ui2::shell::panel::none );
}

TEST_CASE( "slash keybar and F1 key table stay single-source across all contexts",
           "[slash][ui][overlay_kb]" )
{
    slash_ux_scope scope;
    namespace sl = ui2::slash;

    const std::vector<sl::key_entry> catalog = sl::key_catalog();
    const std::vector<sl::key_entry> table = sl::key_table_entries();
    REQUIRE( catalog == table );
    REQUIRE_FALSE( catalog.empty() );

    const sl::key_entry footer = sl::key_table_all_bindings();
    CHECK( catalog.back() == footer );
    CHECK( footer.id == sl::key_id::all_bindings );
    CHECK( footer.action == ui2::all_bindings::action_text() );
    CHECK( footer.hint == ui2::all_bindings::hint_text() );
    CHECK( footer.sdl_key == 0 );

    const sl::keybar_context left_list_ctx{
        .active_pane_has_rows = true,
        .left_has_checked = false,
        .right_has_checked = false,
        .left_has_rows = true,
        .right_has_rows = true,
        .filter_focused = false,
        .help_open = false,
        .menu_open = false,
        .focus = sl::focus_slot::left_list,
    };
    const sl::keybar_context right_list_ctx{
        .active_pane_has_rows = true,
        .left_has_checked = true,
        .right_has_checked = false,
        .left_has_rows = true,
        .right_has_rows = true,
        .filter_focused = false,
        .help_open = false,
        .menu_open = false,
        .focus = sl::focus_slot::right_list,
    };
    const sl::keybar_context filter_ctx{
        .active_pane_has_rows = true,
        .left_has_checked = false,
        .right_has_checked = false,
        .left_has_rows = true,
        .right_has_rows = false,
        .filter_focused = true,
        .help_open = false,
        .menu_open = false,
        .focus = sl::focus_slot::left_filter,
    };
    const sl::keybar_context action_ctx{
        .active_pane_has_rows = true,
        .left_has_checked = true,
        .right_has_checked = false,
        .left_has_rows = true,
        .right_has_rows = false,
        .filter_focused = false,
        .help_open = false,
        .menu_open = false,
        .focus = sl::focus_slot::move_checked_lr,
    };
    const sl::keybar_context help_ctx{
        .active_pane_has_rows = true,
        .left_has_checked = true,
        .right_has_checked = false,
        .left_has_rows = true,
        .right_has_rows = true,
        .filter_focused = false,
        .help_open = true,
        .menu_open = false,
        .focus = sl::focus_slot::left_list,
    };
    const sl::keybar_context menu_ctx{
        .active_pane_has_rows = true,
        .left_has_checked = false,
        .right_has_checked = false,
        .left_has_rows = true,
        .right_has_rows = true,
        .filter_focused = false,
        .help_open = false,
        .menu_open = true,
        .focus = sl::focus_slot::left_list,
    };

    const sl::keybar_context contexts[] = {
        left_list_ctx, right_list_ctx, filter_ctx, action_ctx, help_ctx, menu_ctx,
    };
    for( const sl::keybar_context &ctx : contexts ) {
        const std::vector<sl::key_entry> bar = sl::keybar_entries( ctx );
        for( const sl::key_entry &entry : catalog ) {
            const bool handled = sl::key_handles( entry.id, ctx );
            const bool in_bar = std::ranges::find( bar, entry.id, &sl::key_entry::id ) != bar.end();
            CHECK( in_bar == handled );
            if( entry.id == sl::key_id::all_bindings ) {
                CHECK_FALSE( handled );
                CHECK( sl::key_dispatch_effect( entry.id, ctx ) == sl::key_effect::none );
                CHECK_FALSE( sl::key_for_key( 0, false, ctx ).has_value() );
                continue;
            }
            if( handled ) {
                CHECK( sl::key_dispatch_effect( entry.id, ctx ) != sl::key_effect::none );
                if( entry.id == sl::key_id::activate_focus ) {
                    CHECK( sl::key_for_key( SDLK_RETURN, false, ctx ) == entry.id );
                    if( !ctx.menu_open ) {
                        CHECK( sl::key_for_key( SDLK_SPACE, false, ctx ) == entry.id );
                    } else {
                        CHECK_FALSE( sl::key_for_key( SDLK_SPACE, false, ctx ).has_value() );
                    }
                } else {
                    CHECK( sl::key_for_key( entry.sdl_key, false, ctx ) == entry.id );
                }
            } else {
                CHECK( sl::key_dispatch_effect( entry.id, ctx ) == sl::key_effect::none );
                const std::optional<sl::key_id> mapped = sl::key_for_key( entry.sdl_key, false, ctx );
                CHECK( mapped != entry.id );
            }
        }
        CHECK_FALSE( sl::keybar_text( ctx ).empty() );
    }

    // List navigation and filter input hint never coexist.
    const std::string list_bar = sl::keybar_text( left_list_ctx );
    CHECK( list_bar.find( "↑ 上移" ) != std::string::npos );
    CHECK( list_bar.find( "Space 勾选" ) != std::string::npos );
    CHECK( list_bar.find( "→ 右栏" ) != std::string::npos );
    CHECK( list_bar.find( "F1 键位表" ) != std::string::npos );
    CHECK( list_bar.find( "输入过滤关键词…" ) == std::string::npos );

    const std::string filter_bar = sl::keybar_text( filter_ctx );
    CHECK( filter_bar.find( "输入过滤关键词…" ) != std::string::npos );
    CHECK( filter_bar.find( "Esc 退出过滤" ) != std::string::npos );
    CHECK( filter_bar.find( "↑ 上移" ) == std::string::npos );
    CHECK( filter_bar.find( "Space 勾选" ) == std::string::npos );

    const std::string help_bar = sl::keybar_text( help_ctx );
    CHECK( help_bar.find( "F1 键位表" ) != std::string::npos );
    CHECK( help_bar.find( "Esc 关闭键位表" ) != std::string::npos );
    CHECK( help_bar.find( "Tab / Shift+Tab" ) == std::string::npos );

    const std::string menu_bar = sl::keybar_text( menu_ctx );
    CHECK( menu_bar.find( "Enter 确认菜单项" ) != std::string::npos );
    CHECK( menu_bar.find( "Esc 关闭菜单" ) != std::string::npos );
    CHECK( menu_bar.find( "F1 键位表" ) == std::string::npos );

    // F1 footer "全部键位…" queues the shared global bindings screen and reopens F1.
    sl::set_open( true );
    REQUIRE( sl::handle_key( SDLK_F1, false, false ) );
    CHECK( sl::keys_help_open() );
    sl::activate_key_table_all_bindings();
    CHECK( sl::all_bindings_pending() );
    CHECK_FALSE( sl::keys_help_open() );
    CHECK( sl::has_deferred_action() );
    sl::reopen_key_table_after_all_bindings();
    CHECK_FALSE( sl::all_bindings_pending() );
    CHECK( sl::keys_help_open() );
    CHECK_FALSE( sl::has_deferred_action() );
    REQUIRE( sl::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( sl::keys_help_open() );
    CHECK( sl::is_open() );
}

TEST_CASE( "slash Tab focus ring and layered Escape preserve selection and scroll",
           "[slash][ui][ui2_list][overlay_kb]" )
{
    slash_ux_scope scope;
    const tripoint_bub_ms center = prepare_world( true );
    avatar &you = get_avatar();
    map &here = get_map();
    add_many_slash_items( you );
    here.add_item_or_charges( center, item::spawn( "rock" ) );

    const override_option keybar( "UI2_KEYBAR", "true" );
    slash_imgui_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2( 1366.0f, 768.0f );

    ui2::shell::open( ui2::shell::panel::slash );
    REQUIRE( ui2::slash::is_open() );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::slash::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();

    // Navigate down and page down on left list, check an item with Space, and verify focus ring.
    REQUIRE( ui2::slash::focused_slot() == ui2::slash::focus_slot::left_list );
    REQUIRE( ui2::slash::handle_key( SDLK_DOWN, false, false ) );
    REQUIRE( ui2::slash::handle_key( SDLK_DOWN, false, false ) );
    REQUIRE( ui2::slash::handle_key( SDLK_SPACE, false, false ) );
    frame();
    frame();
    const auto after_pick = ui2::slash::debug_state_for_test();
    CHECK( after_pick.viewport[0].selected == 2 );
    REQUIRE( after_pick.checked[0].size() == 1 );
    const float saved_scroll = after_pick.scroll_y[0];
    CHECK( ui2::slash::focus_ring_visible() );

    // Right arrow switches to right list; Left arrow returns to left list.
    REQUIRE( ui2::slash::handle_key( SDLK_RIGHT, false, false ) );
    CHECK( ui2::slash::focused_slot() == ui2::slash::focus_slot::right_list );
    CHECK( ui2::slash::active_pane_index() == 1 );
    REQUIRE( ui2::slash::handle_key( SDLK_LEFT, false, false ) );
    CHECK( ui2::slash::focused_slot() == ui2::slash::focus_slot::left_list );
    CHECK( ui2::slash::active_pane_index() == 0 );

    // Tab into left_filter: activates real ImGui text input and isolates panel hotkeys.
    press_slash_tab_until( ui2::slash::focus_slot::left_filter );
    for( int settle = 0; settle < 3; ++settle ) {
        frame();
    }
    REQUIRE( ui2::slash::focused_slot() == ui2::slash::focus_slot::left_filter );
    REQUIRE( io.WantTextInput );
    CHECK_FALSE( ui2::slash::handle_key( SDLK_DOWN, false, false ) );
    CHECK_FALSE( ui2::slash::handle_key( SDLK_SPACE, false, false ) );
    CHECK( ui2::slash::keybar_shown_text().find( "输入过滤关键词…" ) != std::string::npos );

    // From filter focus: F1 opens key table -> Esc #1 closes F1 (stays on filter) ->
    // Esc #2 exits filter back to left_list without losing selection or scroll ->
    // Esc #3 closes panel.
    REQUIRE( ui2::slash::handle_key( SDLK_F1, false, false ) );
    frame();
    CHECK( ui2::slash::keys_help_open() );
    CHECK( find_slash_active_window( "键位表" ) != nullptr );

    REQUIRE( ui2::slash::handle_key( SDLK_ESCAPE, false, false ) );
    frame();
    frame();
    CHECK_FALSE( ui2::slash::keys_help_open() );
    CHECK( ui2::slash::is_open() );
    CHECK( ui2::slash::focused_slot() == ui2::slash::focus_slot::left_filter );

    REQUIRE( ui2::slash::handle_key( SDLK_ESCAPE, false, false ) );
    frame();
    frame();
    CHECK( ui2::slash::is_open() );
    CHECK( ui2::slash::focused_slot() == ui2::slash::focus_slot::left_list );
    CHECK_FALSE( io.WantTextInput );
    const auto after_unwind = ui2::slash::debug_state_for_test();
    CHECK( after_unwind.viewport[0].selected == 2 );
    CHECK( after_unwind.scroll_y[0] == Approx( saved_scroll ) );
    CHECK( after_unwind.checked[0].size() == 1 );

    // Tab to move_checked_lr and press Enter to execute the transfer via keyboard.
    press_slash_tab_until( ui2::slash::focus_slot::move_checked_lr );
    frame();
    CHECK( ui2::slash::focus_ring_visible() );
    REQUIRE( ui2::slash::handle_key( SDLK_RETURN, false, false ) );
    frame();
    CHECK( ui2::slash::debug_state_for_test().checked[0].empty() );
    CHECK( ui2::slash::focused_slot() != ui2::slash::focus_slot::move_checked_lr );

    // Final Escape closes the panel.
    REQUIRE( ui2::slash::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( ui2::slash::is_open() );
}

TEST_CASE( "slash layout fits 1366x768 and 1920x1080 without clipping or row text overlap",
           "[slash][ui][ui2_list][overlay_kb]" )
{
    slash_ux_scope scope;
    const tripoint_bub_ms center = prepare_world( true );
    avatar &you = get_avatar();
    map &here = get_map();
    add_many_slash_items( you );
    here.add_item_or_charges( center, item::spawn( "bandages" ) );
    here.add_item_or_charges( center, item::spawn( "hammer" ) );

    const override_option keybar( "UI2_KEYBAR", "true" );
    slash_imgui_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    ui2::slash::set_open( true );
    ui2::list::set_row_draw_observer_for_test( observe_slash_row_layout );

    const auto frame = []() {
        g_slash_observed_rows.clear();
        ImGui::NewFrame();
        ui2::slash::draw();
        ImGui::EndFrame();
    };

    for( const ImVec2 display : { ImVec2( 1366.0f, 768.0f ), ImVec2( 1920.0f, 1080.0f ) } ) {
        INFO( "display " << display.x << "x" << display.y );
        io.DisplaySize = display;
        frame();
        frame();

        ImGuiWindow *panel = find_slash_active_window( "高级整理（双栏）" );
        REQUIRE( panel != nullptr );
        CHECK( panel->Pos.x >= 0.0f );
        CHECK( panel->Pos.y >= 0.0f );
        CHECK( panel->Pos.x + panel->Size.x <= display.x + 0.5f );
        CHECK( panel->Pos.y + panel->Size.y <= display.y + 0.5f );
        CHECK( panel->ContentSize.x <= panel->Size.x + 1.0f );
        CHECK( panel->ContentSize.y <= panel->Size.y + 1.0f );

        const ui2::slash::panel_layout layout = ui2::slash::last_layout();
        REQUIRE( layout.panel.valid() );
        REQUIRE( layout.legacy_button.valid() );
        REQUIRE( layout.body.valid() );
        REQUIRE( layout.left_pane.valid() );
        REQUIRE( layout.right_pane.valid() );
        REQUIRE( layout.left_filter.valid() );
        REQUIRE( layout.right_filter.valid() );
        REQUIRE( layout.left_list.valid() );
        REQUIRE( layout.right_list.valid() );
        REQUIRE( layout.action_bar.valid() );
        REQUIRE( layout.status_area.valid() );
        REQUIRE( layout.keybar.valid() );

        CHECK( slash_rect_contains( layout.panel, layout.legacy_button ) );
        CHECK( slash_rect_contains( layout.panel, layout.body ) );
        CHECK( slash_rect_contains( layout.body, layout.left_pane ) );
        CHECK( slash_rect_contains( layout.body, layout.right_pane ) );
        CHECK( slash_rect_contains( layout.left_pane, layout.left_filter ) );
        CHECK( slash_rect_contains( layout.right_pane, layout.right_filter ) );
        CHECK( slash_rect_contains( layout.left_pane, layout.left_list ) );
        CHECK( slash_rect_contains( layout.right_pane, layout.right_list ) );
        CHECK( slash_rect_contains( layout.panel, layout.action_bar ) );
        CHECK( slash_rect_contains( layout.panel, layout.status_area ) );
        CHECK( slash_rect_contains( layout.panel, layout.keybar ) );

        CHECK_FALSE( layout.left_pane.intersects( layout.right_pane ) );
        CHECK_FALSE( layout.body.intersects( layout.action_bar ) );
        CHECK_FALSE( layout.action_bar.intersects( layout.status_area ) );
        CHECK_FALSE( layout.status_area.intersects( layout.keybar ) );
        CHECK_FALSE( layout.body.intersects( layout.keybar ) );

        REQUIRE_FALSE( g_slash_observed_rows.empty() );
        for( const ui2::list::row_layout &row : g_slash_observed_rows ) {
            CHECK( row.row_width > 0.0f );
            if( !row.suffix.text.empty() ) {
                CHECK( row.name.right() <= row.suffix.x + 0.5f );
                CHECK( row.suffix.right() <= row.row_width + 0.5f );
            } else {
                CHECK( row.name.right() <= row.row_width + 0.5f );
            }
        }

        CHECK_FALSE( ui2::slash::keybar_shown_text().empty() );
        CHECK( ui2::slash::keybar_shown_text() ==
               ui2::slash::keybar_text( ui2::slash::keybar_context_now() ) );
        CHECK( ui2::slash::focus_ring_visible() );

        // F1 key table fits inside the viewport without clipping.
        REQUIRE( ui2::slash::handle_key( SDLK_F1, false, false ) );
        frame();
        frame();
        ImGuiWindow *table = find_slash_active_window( "键位表" );
        REQUIRE( table != nullptr );
        CHECK( table->Pos.x >= -0.5f );
        CHECK( table->Pos.y >= -0.5f );
        CHECK( table->Pos.x + table->Size.x <= display.x + 0.5f );
        CHECK( table->Pos.y + table->Size.y <= display.y + 0.5f );
        CHECK( table->ContentSize.x <= table->Size.x + 1.0f );
        CHECK( table->ContentSize.y <= table->Size.y + 1.0f );
        REQUIRE( ui2::slash::handle_key( SDLK_ESCAPE, false, false ) );
        frame();
        frame();
        CHECK_FALSE( ui2::slash::keys_help_open() );
        CHECK( find_slash_active_window( "键位表" ) == nullptr );
        CHECK( ui2::slash::is_open() );
    }
}

TEST_CASE( "ui2 shell panels and subwindows stay inside the workspace at 1366x768 and 1024x600",
           "[ui][ui2_shell][overlay_kb]" )
{
    struct panel_case {
        ui2::shell::panel panel = ui2::shell::panel::none;
        const char *window_needle = "";
    };
    const std::array<panel_case, 13> cases = { {
        { ui2::shell::panel::aim, "新版 AIM" },
        { ui2::shell::panel::gear, "装备与容器" },
        { ui2::shell::panel::activate, "激活 / 使用物品" },
        { ui2::shell::panel::slash, "高级整理" },
        { ui2::shell::panel::craft, "制作" },
        { ui2::shell::panel::construction, "施工建造" },
        { ui2::shell::panel::messages, "消息记录" },
        { ui2::shell::panel::zone, "区域与营地" },
        { ui2::shell::panel::world, "##world_inspect" },
        { ui2::shell::panel::missions, "任务追踪" },
        { ui2::shell::panel::trade, "交易 (实时交互)" },
        { ui2::shell::panel::vehicle, "载具总览" },
        { ui2::shell::panel::character, "人物总览" },
    } };
    struct display_case {
        int width = 0;
        int height = 0;
    };
    for( const display_case display : { display_case{ 1920, 1080 }, display_case{ 1366, 768 },
                                        display_case{ 1024, 600 } } ) {
        INFO( "display " << display.width << "x" << display.height );
        slash_ux_scope scope;
        struct ground_reset {
            ~ground_reset() {
                ui2::aim::set_ground_open_for_test( false );
                ui2::mapview::clear_hover();
            }
        } ground_guard;
        const tripoint_bub_ms center = prepare_world();
        ui2_test::cata_imgui_runtime_fixture runtime( display.width, display.height );
        REQUIRE( runtime.valid() );
        ui2::shell::set_shell_bar_visible( true );
        runtime.render();
        runtime.render();

        const ui2::shell::topbar_layout_state &bar = ui2::shell::topbar_layout_for_test();
        REQUIRE( bar.valid );
        const float topbar_bottom = ui2::shell::topbar_bottom();
        const float workspace_top = ui2::shell::workspace_top();
        REQUIRE( topbar_bottom >= bar.window_y + bar.window_height - 0.5f );
        CHECK( workspace_top >= topbar_bottom + 4.0f - 0.5f );

        const auto check_all_ui_windows = [&]( const char *label ) {
            ImGuiContext *context = ImGui::GetCurrentContext();
            REQUIRE( context != nullptr );
            int checked = 0;
            for( ImGuiWindow *window : context->Windows ) {
                if( window == nullptr || !window->Active || !window->WasActive ||
                    window->Hidden ) {
                    continue;
                }
                const std::string name( window->Name );
                if( name.find( "##ui2_shell" ) != std::string::npos ) {
                    continue;
                }
                INFO( "display " << display.width << "x" << display.height
                      << " label=" << label << " window=" << name );
                CHECK( window->Pos.x >= -0.5f );
                CHECK( window->Pos.y >= workspace_top - 0.5f );
                CHECK( window->Pos.y >= topbar_bottom - 0.5f );
                CHECK( window->Pos.x + window->Size.x <= display.width + 0.5f );
                CHECK( window->Pos.y + window->Size.y <= display.height + 0.5f );
                ++checked;
            }
            CHECK( checked >= 1 );
        };

        const auto check_panel_window = [&]( const char *needle, const char *label ) {
            ImGuiWindow *panel = find_slash_active_window( needle );
            INFO( "display " << display.width << "x" << display.height
                  << " panel window " << needle );
            REQUIRE( panel != nullptr );
            const ui2::shell::panel_button_rect panel_rect{
                .x = panel->Pos.x,
                .y = panel->Pos.y,
                .width = panel->Size.x,
                .height = panel->Size.y,
            };
            CHECK( panel->Pos.x >= 0.0f );
            CHECK( panel->Pos.y >= workspace_top - 0.5f );
            CHECK( panel->Pos.y >= topbar_bottom + 4.0f - 0.5f );
            CHECK( panel->Pos.x + panel->Size.x <= display.width + 0.5f );
            CHECK( panel->Pos.y + panel->Size.y <= display.height + 0.5f );
            std::vector<ui2::shell::panel_button_rect> controls = bar.tab_buttons;
            controls.push_back( bar.status_rect );
            controls.insert( controls.end(), bar.action_buttons.begin(), bar.action_buttons.end() );
            for( const ui2::shell::panel_button_rect &ctrl : controls ) {
                CHECK_FALSE( button_rects_overlap( panel_rect, ctrl ) );
            }
            check_all_ui_windows( label );
        };

        for( const panel_case &entry : cases ) {
            if( entry.panel == ui2::shell::panel::aim ) {
                ui2::aim::set_ground_open_for_test( true );
            }
            ui2::shell::open( entry.panel );
            runtime.render();
            runtime.render();
            runtime.render();
            check_panel_window( entry.window_needle, entry.window_needle );
            if( entry.panel == ui2::shell::panel::aim ) {
                ImGuiWindow *ground = find_slash_active_window( "##aim_ground" );
                INFO( "display " << display.width << "x" << display.height
                      << " aim_ground window" );
                REQUIRE( ground != nullptr );
                CHECK( ground->Pos.y >= workspace_top - 0.5f );
                CHECK( ground->Pos.y + ground->Size.y <= display.height + 0.5f );
                ui2::aim::set_ground_open_for_test( false );
            }

            // F1 opens the panel's own key-table subwindow through the real
            // event router; it must stay below the top bar and on screen too.
            REQUIRE( send_runtime_key( runtime, SDLK_F1, SDL_SCANCODE_F1 ) );
            runtime.render();
            runtime.render();
            ImGuiWindow *table = find_slash_active_window( "键位表" );
            INFO( "display " << display.width << "x" << display.height
                  << " key table for " << entry.window_needle );
            REQUIRE( table != nullptr );
            check_all_ui_windows( "key_table" );
            REQUIRE( send_runtime_key( runtime, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE ) );
            runtime.render();
            runtime.render();
            CHECK( find_slash_active_window( "键位表" ) == nullptr );
        }

        ui2::shell::close_all();
        runtime.render();
        runtime.render();
        // Move the real pointer over the map so the shell bar no longer owns
        // mouse input, then verify the hover card also stays below the bar.
        const SDL_Event away = ui2_test::make_mouse_motion( runtime.window,
                                static_cast<float>( display.width ) * 0.5f,
                                static_cast<float>( display.height ) * 0.6f );
        cata_imgui::process_event( away );
        ui2::mapview::set_hover( center );
        runtime.render();
        runtime.render();
        ImGuiWindow *hover = find_slash_active_window( "##map_hover" );
        INFO( "display " << display.width << "x" << display.height << " map_hover" );
        REQUIRE( hover != nullptr );
        CHECK( hover->Pos.y >= workspace_top - 0.5f );
        CHECK( hover->Pos.x + hover->Size.x <= display.width + 0.5f );
        CHECK( hover->Pos.y + hover->Size.y <= display.height + 0.5f );
        ui2::mapview::clear_hover();

        ui2::settings::set_open( true );
        runtime.render();
        runtime.render();
        runtime.render();
        check_panel_window( "##ui2_settings", "settings" );
        ui2::settings::close();
    }
}

TEST_CASE( "ui2 shell tab rectangles stay fixed across active panels at 1920x1080 and 1366x768",
           "[ui][ui2_shell][overlay_kb]" )
{
    const std::array<ui2::shell::panel, 13> panels = {
        ui2::shell::panel::aim,
        ui2::shell::panel::gear,
        ui2::shell::panel::activate,
        ui2::shell::panel::slash,
        ui2::shell::panel::craft,
        ui2::shell::panel::construction,
        ui2::shell::panel::messages,
        ui2::shell::panel::zone,
        ui2::shell::panel::world,
        ui2::shell::panel::missions,
        ui2::shell::panel::trade,
        ui2::shell::panel::vehicle,
        ui2::shell::panel::character,
    };
    struct display_case {
        int width = 0;
        int height = 0;
    };
    for( const display_case display : { display_case{ 1920, 1080 }, display_case{ 1366, 768 } } ) {
        INFO( "display " << display.width << "x" << display.height );
        slash_ux_scope scope;
        prepare_world( true );
        ui2_test::cata_imgui_runtime_fixture runtime( display.width, display.height );
        REQUIRE( runtime.valid() );
        ui2::shell::set_shell_bar_visible( true );
        runtime.render();
        runtime.render();

        const ui2::shell::topbar_layout_state &initial = ui2::shell::topbar_layout_for_test();
        REQUIRE( initial.valid );
        REQUIRE( initial.tab_buttons.size() == 13 );
        REQUIRE( initial.action_buttons.size() == 3 );
        const std::vector<ui2::shell::panel_button_rect> reference = initial.tab_buttons;
        const std::vector<ui2::shell::panel_button_rect> reference_actions =
            initial.action_buttons;
        std::vector<float> status_widths;
        status_widths.push_back( initial.status_rect.width );

        for( const ui2::shell::panel active_panel : panels ) {
            ui2::shell::open( active_panel );
            runtime.render();
            runtime.render();
            const ui2::shell::topbar_layout_state &layout =
                ui2::shell::topbar_layout_for_test();
            REQUIRE( layout.valid );
            REQUIRE( layout.tab_buttons.size() == reference.size() );
            REQUIRE( layout.action_buttons.size() == reference_actions.size() );
            status_widths.push_back( layout.status_rect.width );
            for( std::size_t i = 0; i < reference.size(); ++i ) {
                INFO( "display " << display.width << "x" << display.height
                      << " tab " << i << " active panel "
                      << static_cast<int>( active_panel ) );
                CHECK( std::abs( layout.tab_buttons[i].x - reference[i].x ) < 0.5f );
                CHECK( std::abs( layout.tab_buttons[i].y - reference[i].y ) < 0.5f );
                CHECK( std::abs( layout.tab_buttons[i].width - reference[i].width ) < 0.5f );
                CHECK( std::abs( layout.tab_buttons[i].height - reference[i].height ) < 0.5f );
            }
            for( std::size_t i = 0; i < reference_actions.size(); ++i ) {
                INFO( "display " << display.width << "x" << display.height
                      << " action button " << i << " active panel "
                      << static_cast<int>( active_panel ) );
                CHECK( std::abs( layout.action_buttons[i].x - reference_actions[i].x ) < 0.5f );
                CHECK( std::abs( layout.action_buttons[i].y - reference_actions[i].y ) < 0.5f );
                CHECK( std::abs( layout.action_buttons[i].width -
                                 reference_actions[i].width ) < 0.5f );
                CHECK( std::abs( layout.action_buttons[i].height -
                                 reference_actions[i].height ) < 0.5f );
            }
        }
        const auto [min_status, max_status] =
            std::ranges::minmax_element( status_widths );
        CHECK( *max_status - *min_status > 1.0f );
        std::printf( "ui2 shell tab geometry %dx%d: tab0.x=%.2f tab0.right=%.2f "
                     "tab12.x=%.2f tab12.right=%.2f status_w=[%.2f,%.2f] "
                     "panels=%zu\n",
                     display.width, display.height,
                     reference.front().x, reference.front().x + reference.front().width,
                     reference.back().x, reference.back().x + reference.back().width,
                     *min_status, *max_status, panels.size() );
    }
}

TEST_CASE( "ui2 shell draggable panels re-clamp below the top bar when reopened",
           "[ui][ui2_shell][overlay_kb]" )
{
    slash_ux_scope scope;
    prepare_world();
    ui2_test::cata_imgui_runtime_fixture runtime( 1366, 768 );
    REQUIRE( runtime.valid() );
    ui2::shell::set_shell_bar_visible( true );
    runtime.render();
    runtime.render();
    const float workspace_top = ui2::shell::workspace_top();

    struct panel_case {
        ui2::shell::panel panel = ui2::shell::panel::none;
        const char *window_needle = "";
    };
    const std::array<panel_case, 5> cases = { {
        { ui2::shell::panel::aim, "新版 AIM" },
        { ui2::shell::panel::gear, "装备与容器" },
        { ui2::shell::panel::trade, "交易 (实时交互)" },
        { ui2::shell::panel::craft, "制作" },
        { ui2::shell::panel::construction, "施工建造" },
    } };
    for( const panel_case &entry : cases ) {
        INFO( "panel " << entry.window_needle );
        ui2::shell::open( entry.panel );
        runtime.render();
        runtime.render();
        ImGuiWindow *panel = find_slash_active_window( entry.window_needle );
        INFO( "panel " << entry.window_needle );
        REQUIRE( panel != nullptr );
        // Simulate the player dragging the window above the top bar.
        ImGui::SetWindowPos( panel, ImVec2( panel->Pos.x, 0.0f ), ImGuiCond_Always );
        runtime.render();
        panel = find_slash_active_window( entry.window_needle );
        REQUIRE( panel != nullptr );
        CHECK( panel->Pos.y < workspace_top - 1.0f );

        // Close/reopen the same panel: the reopen must re-clamp below the bar.
        ui2::shell::open( entry.panel );
        runtime.render();
        runtime.render();
        panel = find_slash_active_window( entry.window_needle );
        REQUIRE( panel != nullptr );
        CHECK( panel->Pos.y >= workspace_top - 0.5f );
        CHECK( panel->Pos.y + panel->Size.y <= 768.5f );
    }
}
#endif
#endif
