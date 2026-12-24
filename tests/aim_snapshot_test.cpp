#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <imgui.h>
#include <imgui_internal.h>

#include "action.h"
#include "aim_action.h"
#include "aim_snapshot.h"
#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "cata_imgui.h"
#include "cata_imgui_ui2.h"
#include "cata_imgui_ui2_aim.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_gear.h"
#include "cata_imgui_ui2_layout.h"
#include "cata_imgui_ui2_pickup.h"
#include "cata_imgui_ui2_settings.h"
#include "cata_imgui_ui2_shell.h"
#include "cata_imgui_ui2_style.h"
#include "game.h"
#include "input.h"
#include "inventory.h"
#include "item.h"
#include "item_category.h"
#include "item_move_skip.h"
#include "map/map.h"
#include "options.h"
#include "options_helpers.h"
#include "path_info.h"
#include "player_activity.h"
#include "player_helpers.h"

// PR-2A AIM-1: unit tests for the read-only backpack snapshot layer.
// These cover the pure data/adaptation logic; anything that needs a live game
// world (real rendering, pick up / drop refresh) moves to save-game acceptance.

/// Friend of game (see src/game.h): runs one real game::handle_action() so a
/// queued input event goes through the production wiring instead of a replica.
struct game_action_input_probe {
    static auto handle_action( game &g ) -> bool {
        return g.handle_action();
    }
};

namespace
{

/// Adds `count` separate light items so stacking behaviour can be observed.
void add_items( avatar &who, const std::string &type, int count )
{
    for( int i = 0; i < count; ++i ) {
        who.i_add( item::spawn( type ) );
    }
}

/// Restores the avatar on scope exit so a failed REQUIRE (for example the
/// dead-avatar probe that zeroes every part) cannot leak hp=0 into later cases.
struct avatar_reset_guard {
    ~avatar_reset_guard() { clear_avatar(); }
};

auto find_row( const aim_snapshot &snap, const std::string &type_id ) -> const aim_row *
{
    for( const aim_row &row : snap.rows ) {
        if( row.type_id.str() == type_id ) {
            return &row;
        }
    }
    return nullptr;
}

} // namespace

TEST_CASE( "aim snapshot of an empty backpack", "[aim][snapshot]" )
{
    clear_avatar();
    avatar &dummy = get_avatar();

    const aim_snapshot snap = build_aim_snapshot( dummy );
    CHECK( snap.rows.empty() );
    CHECK( snap.total_weight == 0_gram );
    CHECK( snap.total_volume == 0_ml );
    CHECK( snap.build_id > 0 );
}

TEST_CASE( "aim snapshot of a single item", "[aim][snapshot]" )
{
    clear_avatar();
    avatar &dummy = get_avatar();
    add_items( dummy, "bandages", 1 );

    const aim_snapshot snap = build_aim_snapshot( dummy );
    REQUIRE( snap.rows.size() == 1 );
    const aim_row &row = snap.rows.front();
    CHECK( row.type_id.str() == "bandages" );
    CHECK( row.by_charges == dummy.get_inv().const_stack( 0 ).front()->count_by_charges() );
    // Compare against the live item rather than assuming a non-empty category.
    const item &live = *dummy.get_inv().const_stack( 0 ).front();
    CHECK( row.name == live.tname() );
    CHECK( row.category_id == live.get_category_id() );
    CHECK( row.category_name == live.get_category().name() );
    CHECK( !row.name.empty() );
}

TEST_CASE( "aim snapshot groups multiple categories", "[aim][snapshot]" )
{
    clear_avatar();
    avatar &dummy = get_avatar();
    add_items( dummy, "bandages", 1 );
    add_items( dummy, "hammer", 1 );
    add_items( dummy, "rag", 1 );

    const aim_snapshot snap = build_aim_snapshot( dummy );
    CHECK( snap.rows.size() == 3 );

    const std::vector<std::string> categories = aim_categories( snap );
    CHECK( categories.size() >= 2 );
    // Every row's category must match the live item it was built from.
    const location_inventory &inv = dummy.get_inv();
    for( const aim_row &row : snap.rows ) {
        REQUIRE( row.stack_index >= 0 );
        REQUIRE( row.stack_index < static_cast<int>( inv.size() ) );
        const item &live = *inv.const_stack( row.stack_index ).front();
        CHECK( row.category_id == live.get_category_id() );
    }
}

TEST_CASE( "aim snapshot records stacked item counts", "[aim][snapshot]" )
{
    clear_avatar();
    avatar &dummy = get_avatar();
    add_items( dummy, "hammer", 3 );

    const aim_snapshot snap = build_aim_snapshot( dummy );
    const aim_row *row = find_row( snap, "hammer" );
    REQUIRE( row != nullptr );
    // Either the game merged them into one stack, or three separate stacks; the
    // total count must be three in both cases.
    int total = 0;
    for( const aim_row &r : snap.rows ) {
        if( r.type_id.str() == "hammer" ) {
            total += r.count;
        }
    }
    CHECK( total == 3 );
}

TEST_CASE( "aim snapshot weight and volume match the items", "[aim][snapshot]" )
{
    clear_avatar();
    avatar &dummy = get_avatar();
    add_items( dummy, "bandages", 1 );
    add_items( dummy, "hammer", 1 );

    const aim_snapshot snap = build_aim_snapshot( dummy );
    units::mass live_weight = 0_gram;
    units::volume live_volume = 0_ml;
    const location_inventory &inv = dummy.get_inv();
    for( int i = 0; i < static_cast<int>( inv.size() ); ++i ) {
        for( const item *it : inv.const_stack( i ) ) {
            live_weight += it->weight();
            live_volume += it->volume();
        }
    }
    CHECK( snap.total_weight == live_weight );
    CHECK( snap.total_volume == live_volume );
}

TEST_CASE( "aim search and category filters", "[aim][snapshot]" )
{
    clear_avatar();
    avatar &dummy = get_avatar();
    add_items( dummy, "bandages", 1 );
    add_items( dummy, "hammer", 1 );

    const aim_snapshot snap = build_aim_snapshot( dummy );
    REQUIRE( snap.rows.size() == 2 );

    // No filter: everything is visible.
    CHECK( aim_visible_rows( snap, "", "" ).size() == 2 );

    // Search is a case-insensitive substring match on the display name.
    const aim_row &first = snap.rows.front();
    CHECK( aim_row_matches( first, "" ) );
    CHECK( aim_row_matches( first, first.name ) );
    CHECK_FALSE( aim_row_matches( first, "zzz-no-such-item" ) );
    CHECK( aim_visible_rows( snap, "", "zzz-no-such-item" ).empty() );

    // Category filter keeps only rows of that category.
    const std::vector<std::size_t> only_category = aim_visible_rows( snap, first.category_id, "" );
    REQUIRE( !only_category.empty() );
    for( const std::size_t idx : only_category ) {
        CHECK( snap.rows[idx].category_id == first.category_id );
    }
}

TEST_CASE( "aim search clear returns the full list", "[aim][snapshot]" )
{
    clear_avatar();
    avatar &dummy = get_avatar();
    add_items( dummy, "bandages", 1 );
    add_items( dummy, "hammer", 1 );
    add_items( dummy, "jeans", 1 );

    const aim_snapshot snap = build_aim_snapshot( dummy );
    REQUIRE( snap.rows.size() == 3 );

    // An empty keyword is "no filter", so it must show every row instead of an
    // empty remembered match set.
    const auto unfiltered = aim_filter_rows( snap, "", "" );
    CHECK_FALSE( unfiltered.filtering );
    CHECK( unfiltered.rows.size() == snap.rows.size() );
    // A box that only holds whitespace is the same state as an empty box.
    const auto blank = aim_filter_rows( snap, "", "   " );
    CHECK_FALSE( blank.filtering );
    CHECK( blank.rows.size() == snap.rows.size() );

    // A keyword narrows to the row whose name contains it.
    char box[32] = "hammer";
    const auto matched = aim_filter_rows( snap, "", box );
    REQUIRE( matched.filtering );
    REQUIRE( matched.rows.size() == 1 );
    CHECK( snap.rows[matched.rows.front()].type_id.str() == "hammer" );

    // Clearing a non-empty box puts every row back.
    CHECK( aim_search_clear( box, sizeof( box ) ) );
    CHECK( std::string( box ).empty() );
    const auto restored = aim_filter_rows( snap, "", box );
    CHECK_FALSE( restored.filtering );
    CHECK( restored.rows.size() == snap.rows.size() );

    // Clearing again changes nothing and reports itself as a no-op.
    CHECK_FALSE( aim_search_clear( box, sizeof( box ) ) );
    CHECK( std::string( box ).empty() );
    CHECK( aim_filter_rows( snap, "", box ).rows.size() == snap.rows.size() );

    // The view is display-only: filtering never touches the snapshot or the
    // inventory behind it.
    CHECK( snap.rows.size() == 3 );
    CHECK( static_cast<int>( dummy.get_inv().size() ) == 3 );

    // A keyword that matches nothing is still reported as "filtering", so the
    // panel can name the reason instead of blaming an empty category.
    const auto none = aim_filter_rows( snap, "", "zzz-no-such-item" );
    CHECK( none.filtering );
    CHECK( none.rows.empty() );
}

TEST_CASE( "aim snapshot rebuild notices inventory changes", "[aim][snapshot]" )
{
    clear_avatar();
    avatar &dummy = get_avatar();
    add_items( dummy, "bandages", 1 );

    const aim_snapshot before = build_aim_snapshot( dummy );
    REQUIRE( before.rows.size() == 1 );

    add_items( dummy, "hammer", 1 );
    const aim_snapshot after = build_aim_snapshot( dummy );
    CHECK( after.rows.size() == 2 );
    CHECK( after.build_id > before.build_id );
}

TEST_CASE( "aim snapshot includes worn rows and resolves them back", "[aim][snapshot]" )
{
    clear_avatar();
    avatar &dummy = get_avatar();
    REQUIRE_FALSE( dummy.wear_item( item::spawn( "jeans" ), false ) );
    add_items( dummy, "bandages", 1 );

    const aim_snapshot snap = build_aim_snapshot( dummy );
    const aim_row *worn_row = nullptr;
    for( const aim_row &row : snap.rows ) {
        if( row.source == aim_row_source::worn && row.type_id.str() == "jeans" ) {
            worn_row = &row;
            break;
        }
    }
    REQUIRE( worn_row != nullptr );
    // Worn rows are not backpack stacks, so they carry no movable stack slot.
    CHECK( worn_row->stack_index == -1 );
    CHECK( worn_row->source_index >= 0 );
    item *live = aim_row_item( dummy, *worn_row );
    REQUIRE( live != nullptr );
    CHECK( live->typeId() == worn_row->type_id );
}

TEST_CASE( "aim selection recovers safely when the item disappears", "[aim][snapshot]" )
{
    clear_avatar();
    avatar &dummy = get_avatar();
    add_items( dummy, "bandages", 1 );
    add_items( dummy, "hammer", 1 );

    const aim_snapshot before = build_aim_snapshot( dummy );
    REQUIRE( before.rows.size() == 2 );

    // Remember the identity a UI would keep: (category, type, stack slot).
    const aim_row &target = before.rows.front();
    const std::string key = target.category_id + "|" + target.type_id.str();

    // Remove everything; the remembered identity must no longer resolve.
    dummy.inv_dump_remove();
    const aim_snapshot after = build_aim_snapshot( dummy );

    bool found = false;
    for( const aim_row &row : after.rows ) {
        if( ( row.category_id + "|" + row.type_id.str() ) == key ) {
            found = true;
            break;
        }
    }
    CHECK_FALSE( found );
    // The UI contract: when the remembered row is gone, selection is dropped.
    CHECK( after.rows.empty() );
}

TEST_CASE( "aim row visibility decides whether a click scrolls the list",
           "[aim][snapshot][ui]" )
{
    // Fully inside: a mouse click on a visible row must not move the list,
    // otherwise the next click lands on the shifted layout.
    CHECK( aim_row_fully_visible( 300.0f, 320.0f, 210.0f, 660.0f ) );
    // Partly or fully clipped: keyboard navigation still needs to scroll.
    CHECK_FALSE( aim_row_fully_visible( 650.0f, 680.0f, 210.0f, 660.0f ) );
    CHECK_FALSE( aim_row_fully_visible( 190.0f, 230.0f, 210.0f, 660.0f ) );
    // Edges are inclusive.
    CHECK( aim_row_fully_visible( 210.0f, 660.0f, 210.0f, 660.0f ) );
}

TEST_CASE( "aim row scroll anchor centres rows and pins the last one",
           "[aim][snapshot][ui]" )
{
    CHECK( aim_row_scroll_anchor( 0, 11 ) == 0.5f );
    CHECK( aim_row_scroll_anchor( 5, 11 ) == 0.5f );
    CHECK( aim_row_scroll_anchor( 11, 11 ) == 1.0f );
    // Degenerate single-row list still anchors to the bottom.
    CHECK( aim_row_scroll_anchor( 0, 0 ) == 1.0f );
}

TEST_CASE( "aim hover zone names the action strip instead of a missing row",
           "[aim][snapshot][ui]" )
{
    const std::vector<aim_row_band> bands = {
        { .row = 0, .row_top = 100.0f, .row_bottom = 124.0f },
        { .row = 1, .row_top = 128.0f, .row_bottom = 152.0f,
          .strip_top = 152.0f, .strip_bottom = 214.0f },
        { .row = 2, .row_top = 218.0f, .row_bottom = 242.0f },
    };
    // Pointer over a row: reported as that row, edges inclusive.
    CHECK( aim_zone_at_y( 100.0f, bands ).zone == aim_list_zone::row );
    CHECK( aim_zone_at_y( 100.0f, bands ).row == 0 );
    CHECK( aim_zone_at_y( 140.0f, bands ).row == 1 );
    CHECK( aim_zone_at_y( 242.0f, bands ).row == 2 );
    // Over the selected row's inline action strip / disabled-reason text: a real
    // zone, not a broken row hit test.
    CHECK( aim_zone_at_y( 153.0f, bands ).zone == aim_list_zone::action_strip );
    CHECK( aim_zone_at_y( 180.0f, bands ).zone == aim_list_zone::action_strip );
    CHECK( aim_zone_at_y( 180.0f, bands ).row == 1 );
    // The acceptance sample (row=-1 at mouse y=504): below every band, so the
    // right answer is "blank", not "the hit test is a few rows off".
    CHECK( aim_zone_at_y( 504.0f, bands ).zone == aim_list_zone::blank );
    CHECK( aim_zone_at_y( 504.0f, bands ).row == -1 );
    CHECK( aim_zone_at_y( 126.0f, bands ).zone == aim_list_zone::blank );
    // Empty list: nothing claims the line.
    CHECK( aim_zone_at_y( 120.0f, {} ).zone == aim_list_zone::blank );
    CHECK( aim_zone_at_y( 120.0f, {} ).row == -1 );
}

TEST_CASE( "aim button fallback only completes a click ImGui dropped",
           "[aim][snapshot][ui]" )
{
    // ImGui reported the press: exactly one activation, and a following release
    // must not activate the same button again.
    CHECK( aim_click_fallback( true, false, false, true ) );
    CHECK( aim_click_fallback( true, true, true, true ) );
    // ImGui lost the press/release pair, the panel saw both inside one rect.
    CHECK( aim_click_fallback( false, true, true, true ) );
    // Half a click never activates: no press inside the rect, or released outside.
    CHECK_FALSE( aim_click_fallback( false, false, true, true ) );
    CHECK_FALSE( aim_click_fallback( false, true, false, true ) );
    // Disabled buttons stay inert on both paths.
    CHECK_FALSE( aim_click_fallback( true, true, true, false ) );
    CHECK_FALSE( aim_click_fallback( false, true, true, false ) );
}

#if defined( TILES )

#include <SDL3/SDL_keycode.h>

// Action-path tests for the deferred inline actions. They all use the same
// queue/apply entry points as the buttons, and assert on live item counts and
// positions rather than on status text alone.
namespace
{

/// Spawn `type`, mark it with a per-instance var so two same-type items form
/// distinct stacks and get distinct fingerprints, then put it in the backpack.
auto add_tagged_item( avatar &who, const std::string &type, const std::string &tag ) -> item *
{
    auto fresh = item::spawn( type );
    fresh->set_var( "aim_test_tag", tag );
    return &who.i_add( std::move( fresh ) );
}

auto count_avatar_items( avatar &who, const std::string &type ) -> int
{
    int total = 0;
    const location_inventory &inv = who.get_inv();
    for( int i = 0; i < static_cast<int>( inv.size() ); ++i ) {
        for( const item *stack_item : inv.const_stack( i ) ) {
            if( stack_item != nullptr && stack_item->typeId().str() == type ) {
                ++total;
            }
        }
    }
    for( const item *worn : who.worn.as_vector() ) {
        if( worn != nullptr && worn->typeId().str() == type ) {
            ++total;
        }
    }
    for( const item *held : who.wielded_items() ) {
        if( held != nullptr && held->typeId().str() == type ) {
            ++total;
        }
    }
    return total;
}

auto find_tagged_avatar_item( avatar &who, const std::string &type,
                              const std::string &tag ) -> item *
{
    const location_inventory &inv = who.get_inv();
    for( int i = 0; i < static_cast<int>( inv.size() ); ++i ) {
        for( item *stack_item : inv.const_stack( i ) ) {
            if( stack_item != nullptr && stack_item->typeId().str() == type &&
                stack_item->get_var( "aim_test_tag" ) == tag ) {
                return stack_item;
            }
        }
    }
    return nullptr;
}

auto row_for_pointer( avatar &who, const aim_snapshot &snap, item *target ) ->
std::optional<aim_row>
{
    for( const aim_row &row : snap.rows ) {
        if( aim_row_item( who, row ) == target ) {
            return row;
        }
    }
    return std::nullopt;
}

/// Key the panel should hold after an action if it really kept `target`.
auto selected_key_for( avatar &who, item *target ) -> std::string
{
    const aim_snapshot snap = build_aim_snapshot( who );
    const std::optional<aim_row> row = row_for_pointer( who, snap, target );
    return row ? aim_row_key( *row ) : std::string();
}

auto find_container_target_for( avatar &who, item *container ) ->
std::optional<ui2::gear::container_target>
{
    for( const ui2::gear::container_target &target : ui2::gear::container_targets( who ) ) {
        if( target.ptr == container ) {
            return target;
        }
    }
    return std::nullopt;
}

auto finish_activity( avatar &who ) -> void
{
    for( int guard = 0; who.activity && guard < 100; ++guard ) {
        who.moves = 100;
        who.activity->do_turn( who );
    }
}

/// Remove the sibling stack and add a same-type decoy at the tail, so any
/// index-based lookup would now point at the decoy instead of the target.
auto shift_backpack_slot( avatar &who, item *sibling, const std::string &type ) -> item *
{
    auto removed = who.inv_remove_item( sibling );
    CHECK( removed );
    return add_tagged_item( who, type, "decoy" );
}

/// Row the checked anchor currently names, resolved through the same identity
/// rule the panel runs; -1 when it names no live row. Tests assert "same row"
/// this way instead of comparing row-key strings, because a backpack key is only
/// slot + type and cannot tell two instances apart.
auto anchored_row( avatar &who, const aim_snapshot &snap,
                   const aim_carried_selection &anchor ) -> int
{
    const aim_anchor_result anchored =
        aim_anchor_selection( who, snap, { .selection = anchor } );
    return anchored.status == aim_anchor_status::kept ||
           anchored.status == aim_anchor_status::migrated ? anchored.row : -1;
}

/// Drawn frames a regression may take to flush a held status line. Generous
/// relative to the hold itself, so tests wait for the real transition instead of
/// pinning the implementation's frame count.
constexpr int status_flush_frame_budget = 120;

} // namespace

TEST_CASE( "aim inline wear keeps the selection on the same instance",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    item *target = add_tagged_item( you, "jeans", "target" );
    REQUIRE( target != nullptr );

    const aim_snapshot snap = build_aim_snapshot( you );
    const std::optional<aim_row> target_row = row_for_pointer( you, snap, target );
    REQUIRE( target_row );
    REQUIRE( target_row->source == aim_row_source::backpack );
    REQUIRE( ui2::aim::queue_row_action( *target_row, ui2::aim::row_action::wear ) );
    REQUIRE( ui2::aim::take_deferred_action() );

    REQUIRE( you.is_worn( *target ) );
    const std::string expected = selected_key_for( you, target );
    REQUIRE_FALSE( expected.empty() );
    CHECK( ui2::aim::selected_key() == expected );
    const aim_snapshot after = build_aim_snapshot( you );
    const std::optional<aim_row> worn_row = row_for_pointer( you, after, target );
    REQUIRE( worn_row );
    CHECK( worn_row->source == aim_row_source::worn );
    CHECK( ui2::aim::selected_key() == aim_row_key( *worn_row ) );
    ui2::aim::reset_session();
}

TEST_CASE( "aim inline takeoff keeps the selection on the same instance",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    auto piece = item::spawn( "jeans" );
    piece->set_var( "aim_test_tag", "target" );
    item *target = piece.get();
    REQUIRE( target != nullptr );
    REQUIRE_FALSE( you.wear_item( std::move( piece ), false ) );

    const aim_snapshot snap = build_aim_snapshot( you );
    const std::optional<aim_row> target_row = row_for_pointer( you, snap, target );
    REQUIRE( target_row );
    REQUIRE( target_row->source == aim_row_source::worn );
    REQUIRE( ui2::aim::queue_row_action( *target_row, ui2::aim::row_action::takeoff ) );
    REQUIRE( ui2::aim::take_deferred_action() );

    CHECK_FALSE( you.is_worn( *target ) );
    const std::string expected = selected_key_for( you, target );
    REQUIRE_FALSE( expected.empty() );
    CHECK( ui2::aim::selected_key() == expected );
    const aim_snapshot after = build_aim_snapshot( you );
    const std::optional<aim_row> backpack_row = row_for_pointer( you, after, target );
    REQUIRE( backpack_row );
    CHECK( backpack_row->source == aim_row_source::backpack );
    CHECK( ui2::aim::selected_key() == aim_row_key( *backpack_row ) );
    ui2::aim::reset_session();
}

TEST_CASE( "aim inline eat keeps the selection after charges change",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    you.stomach.empty();
    you.set_stored_kcal( 0 );
    you.set_thirst( 0 );
    add_tagged_item( you, "bread", "decoy" );
    item *target = add_tagged_item( you, "bread", "target" );
    REQUIRE( target != nullptr );
    const int target_charges = target->charges;
    REQUIRE( target_charges > 0 );

    const aim_snapshot snap = build_aim_snapshot( you );
    const std::optional<aim_row> target_row = row_for_pointer( you, snap, target );
    REQUIRE( target_row );
    REQUIRE( ui2::aim::queue_row_action( *target_row, ui2::aim::row_action::eat ) );
    REQUIRE( ui2::aim::take_deferred_action() );
    finish_activity( you );

    CHECK( target->charges == target_charges - 1 );
    const std::string expected = selected_key_for( you, target );
    REQUIRE_FALSE( expected.empty() );
    CHECK( ui2::aim::selected_key() == expected );
    ui2::aim::reset_session();
}

TEST_CASE( "aim move one item out of a stack keeps the row selected",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();

    // Two knives in one backpack stack but with different birthdays.
    // stacks_with() ignores birthdays, so they share the stack; the old
    // fingerprint-only key did not, so moving the front one out (x2 -> x1)
    // replaced the key and the panel dropped the selection.
    item *first = &you.i_add( item::spawn( "pockknife" ) );
    auto newer = item::spawn( "pockknife" );
    newer->set_birthday( calendar::turn + 1_hours );
    item *second = &you.i_add( std::move( newer ) );
    REQUIRE( first != nullptr );
    REQUIRE( second != nullptr );

    const aim_snapshot snap = build_aim_snapshot( you );
    const aim_row *row = find_row( snap, "pockknife" );
    REQUIRE( row != nullptr );
    REQUIRE( row->source == aim_row_source::backpack );
    REQUIRE( row->count == 2 );
    REQUIRE( row->identity.fingerprint != aim_item_fingerprint( *second ) );
    // This is what the panel stores in g_selected_key before the action.
    const std::string selected_key = aim_row_key( *row );
    REQUIRE_FALSE( selected_key.empty() );

    REQUIRE( aim_move_items( you, row->stack_index, row->type_id, 1,
                             tripoint_rel_ms::zero() ) == aim_move_result::started );
    finish_activity( you );

    const aim_snapshot after = build_aim_snapshot( you );
    const aim_row *remaining = find_row( after, "pockknife" );
    REQUIRE( remaining != nullptr );
    CHECK( remaining->count == 1 );
    // The panel re-validates every frame by comparing row keys; an unchanged
    // key keeps the row selected and the detail pane shows the remaining count.
    CHECK( aim_row_key( *remaining ) == selected_key );
    ui2::aim::reset_session();
}

TEST_CASE( "aim wear action follows the selected instance after a slot shift",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    add_tagged_item( you, "jeans", "sibling" );
    item *target = add_tagged_item( you, "jeans", "target" );
    REQUIRE( target != nullptr );
    const aim_snapshot snap = build_aim_snapshot( you );
    const std::optional<aim_row> target_row = row_for_pointer( you, snap, target );
    REQUIRE( target_row );
    CHECK( target_row->stack_index == 1 );   // the selected one, not the sibling

    item *decoy = shift_backpack_slot( you, find_tagged_avatar_item( you, "jeans", "sibling" ),
                                       "jeans" );
    REQUIRE( decoy != nullptr );
    REQUIRE( ui2::aim::queue_row_action( *target_row, ui2::aim::row_action::wear ) );
    CHECK( ui2::aim::take_deferred_action() );

    CHECK( you.is_worn( *target ) );
    CHECK_FALSE( you.is_worn( *decoy ) );
    CHECK( find_tagged_avatar_item( you, "jeans", "decoy" ) == decoy );
    CHECK( count_avatar_items( you, "jeans" ) == 2 );
    ui2::aim::reset_session();
}

TEST_CASE( "aim takeoff action follows the selected instance after a worn-slot shift",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();

    auto sibling = item::spawn( "jeans" );
    sibling->set_var( "aim_test_tag", "sibling" );
    REQUIRE_FALSE( you.wear_item( std::move( sibling ), false ) );
    auto target_ptr = item::spawn( "jeans" );
    target_ptr->set_var( "aim_test_tag", "target" );
    item *target = target_ptr.get();
    REQUIRE( target != nullptr );
    REQUIRE_FALSE( you.wear_item( std::move( target_ptr ), false ) );
    REQUIRE( you.worn.as_vector().size() == 2 );

    const aim_snapshot snap = build_aim_snapshot( you );
    const std::optional<aim_row> target_row = row_for_pointer( you, snap, target );
    REQUIRE( target_row );
    REQUIRE( target_row->source == aim_row_source::worn );
    CHECK( target_row->source_index == 1 );   // the selected one, not the sibling

    auto removed = you.i_rem( -2 );   // worn index 0 (the sibling)
    CHECK( removed );
    // Same instance still resolves after its worn index shifted from 1 to 0.
    CHECK( aim_row_item( you, *target_row ) == target );

    auto decoy_ptr = item::spawn( "jeans" );
    decoy_ptr->set_var( "aim_test_tag", "decoy" );
    item *decoy = decoy_ptr.get();
    REQUIRE( decoy != nullptr );
    REQUIRE_FALSE( you.wear_item( std::move( decoy_ptr ), false ) );

    REQUIRE( ui2::aim::queue_row_action( *target_row, ui2::aim::row_action::takeoff ) );
    CHECK( ui2::aim::take_deferred_action() );

    CHECK_FALSE( you.is_worn( *target ) );
    CHECK( you.is_worn( *decoy ) );
    CHECK( find_tagged_avatar_item( you, "jeans", "target" ) == target );
    CHECK( count_avatar_items( you, "jeans" ) == 2 );
    ui2::aim::reset_session();
}

TEST_CASE( "aim use action follows the selected instance after a slot shift",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    add_tagged_item( you, "flashlight", "sibling" );
    item *target = add_tagged_item( you, "flashlight", "target" );
    REQUIRE( target != nullptr );
    target->ammo_set( itype_id( "battery" ), 10 );

    const aim_snapshot snap = build_aim_snapshot( you );
    const std::optional<aim_row> target_row = row_for_pointer( you, snap, target );
    REQUIRE( target_row );
    CHECK( target_row->stack_index == 1 );   // the selected one, not the sibling

    item *decoy = shift_backpack_slot( you, find_tagged_avatar_item( you, "flashlight", "sibling" ),
                                       "flashlight" );
    REQUIRE( decoy != nullptr );
    REQUIRE( ui2::aim::queue_row_action( *target_row, ui2::aim::row_action::use ) );
    CHECK( ui2::aim::take_deferred_action() );

    CHECK( target->typeId().str() == "flashlight_on" );
    CHECK( decoy->typeId().str() == "flashlight" );
    CHECK( count_avatar_items( you, "flashlight" ) == 1 );
    CHECK( count_avatar_items( you, "flashlight_on" ) == 1 );
    ui2::aim::reset_session();
}

TEST_CASE( "aim eat action follows the selected instance after a slot shift",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    // clear_avatar() eats one debug_nutrition ration (2100 kcal); empty the
    // stomach again so the "too full, eat anyway?" prompt cannot veto the test.
    you.stomach.empty();
    you.set_stored_kcal( 0 );
    you.set_thirst( 0 );
    add_tagged_item( you, "bread", "sibling" );
    item *target = add_tagged_item( you, "bread", "target" );
    REQUIRE( target != nullptr );
    const int target_charges = target->charges;
    REQUIRE( target_charges > 0 );
    CHECK( target->where() == item_location_type::character );
    CHECK( you.can_eat( *target ).success() );

    const aim_snapshot snap = build_aim_snapshot( you );
    const std::optional<aim_row> target_row = row_for_pointer( you, snap, target );
    REQUIRE( target_row );
    CHECK( target_row->stack_index == 1 );   // the selected one, not the sibling

    item *decoy = shift_backpack_slot( you, find_tagged_avatar_item( you, "bread", "sibling" ),
                                       "bread" );
    REQUIRE( decoy != nullptr );
    const int decoy_charges = decoy->charges;
    REQUIRE( ui2::aim::queue_row_action( *target_row, ui2::aim::row_action::eat ) );
    CHECK( ui2::aim::take_deferred_action() );

    // Bread is eaten by the charge: the selected instance lost one, the decoy
    // and the item count stayed put.
    CHECK( target->charges == target_charges - 1 );
    CHECK( decoy->charges == decoy_charges );
    CHECK( count_avatar_items( you, "bread" ) == 2 );
    CHECK( find_tagged_avatar_item( you, "bread", "target" ) == target );
    CHECK( find_tagged_avatar_item( you, "bread", "decoy" ) == decoy );
    ui2::aim::reset_session();
}

TEST_CASE( "aim drop action follows the selected instance after a slot shift",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    add_tagged_item( you, "lighter", "sibling" );
    item *target = add_tagged_item( you, "lighter", "target" );
    REQUIRE( target != nullptr );

    const aim_snapshot snap = build_aim_snapshot( you );
    const std::optional<aim_row> target_row = row_for_pointer( you, snap, target );
    REQUIRE( target_row );
    CHECK( target_row->stack_index == 1 );   // the selected one, not the sibling

    item *decoy = shift_backpack_slot( you, find_tagged_avatar_item( you, "lighter", "sibling" ),
                                       "lighter" );
    REQUIRE( decoy != nullptr );
    REQUIRE( ui2::aim::queue_row_action( *target_row, ui2::aim::row_action::drop ) );
    CHECK( ui2::aim::take_deferred_action() );
    finish_activity( you );

    bool on_ground = false;
    for( item *ground_item : get_map().i_at( you.bub_pos() ) ) {
        if( ground_item == target ) {
            on_ground = true;
        }
    }
    CHECK( on_ground );
    CHECK( find_tagged_avatar_item( you, "lighter", "decoy" ) == decoy );
    CHECK( count_avatar_items( you, "lighter" ) == 1 );
    ui2::aim::reset_session();
}

TEST_CASE( "aim to_container action follows the selected instance after a slot shift",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    REQUIRE_FALSE( you.wear_item( item::spawn( "backpack" ), false ) );
    item *container = you.worn.as_vector().front();
    REQUIRE( container != nullptr );

    add_tagged_item( you, "lighter", "sibling" );
    item *target = add_tagged_item( you, "lighter", "target" );
    REQUIRE( target != nullptr );

    const aim_snapshot snap = build_aim_snapshot( you );
    const std::optional<aim_row> target_row = row_for_pointer( you, snap, target );
    REQUIRE( target_row );
    CHECK( target_row->stack_index == 1 );   // the selected one, not the sibling
    const std::optional<ui2::gear::container_target> dest =
        find_container_target_for( you, container );
    REQUIRE( dest );

    item *decoy = shift_backpack_slot( you, find_tagged_avatar_item( you, "lighter", "sibling" ),
                                       "lighter" );
    REQUIRE( decoy != nullptr );
    REQUIRE( ui2::aim::queue_container_action( *target_row, dest->key ) );
    CHECK( ui2::aim::take_deferred_action() );

    const std::vector<item *> contents = container->contents.all_items_top();
    REQUIRE( contents.size() == 1 );
    CHECK( contents.front() == target );
    CHECK( find_tagged_avatar_item( you, "lighter", "decoy" ) == decoy );
    CHECK( count_avatar_items( you, "lighter" ) == 1 );
    ui2::aim::reset_session();
}

TEST_CASE( "aim to_container refuses a full container and keeps the item",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    item *bottle = add_tagged_item( you, "bottle_plastic", "bottle" );
    item *plank = add_tagged_item( you, "2x4", "plank" );
    REQUIRE( bottle != nullptr );
    REQUIRE( plank != nullptr );
    const int plank_position = you.get_inv().position_by_item( plank );

    const aim_snapshot snap = build_aim_snapshot( you );
    const std::optional<aim_row> plank_row = row_for_pointer( you, snap, plank );
    const std::optional<ui2::gear::container_target> dest =
        find_container_target_for( you, bottle );
    REQUIRE( plank_row );
    REQUIRE( dest );
    REQUIRE( ui2::aim::queue_container_action( *plank_row, dest->key ) );
    CHECK( ui2::aim::take_deferred_action() );

    CHECK( count_avatar_items( you, "2x4" ) == 1 );
    CHECK( you.get_inv().position_by_item( plank ) == plank_position );
    CHECK( bottle->contents.empty() );
    CHECK( ui2::aim::status_text().find( "装不下" ) != std::string::npos );
    ui2::aim::reset_session();
}

TEST_CASE( "aim to_container refuses an incompatible container and keeps the item",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    REQUIRE_FALSE( you.wear_item( item::spawn( "backpack" ), false ) );
    item *backpack = you.worn.as_vector().front();
    REQUIRE( backpack != nullptr );
    item *water = add_tagged_item( you, "water_clean", "water" );
    REQUIRE( water != nullptr );
    const int water_position = you.get_inv().position_by_item( water );

    const aim_snapshot snap = build_aim_snapshot( you );
    const std::optional<aim_row> water_row = row_for_pointer( you, snap, water );
    const std::optional<ui2::gear::container_target> dest =
        find_container_target_for( you, backpack );
    REQUIRE( water_row );
    REQUIRE( dest );
    REQUIRE( ui2::aim::queue_container_action( *water_row, dest->key ) );
    CHECK( ui2::aim::take_deferred_action() );

    CHECK( count_avatar_items( you, "water_clean" ) == 1 );
    CHECK( you.get_inv().position_by_item( water ) == water_position );
    CHECK( backpack->contents.empty() );
    CHECK( ui2::aim::status_text().find( "不能收纳" ) != std::string::npos );
    ui2::aim::reset_session();
}

TEST_CASE( "aim wear refuses an occupied slot and keeps both items",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    auto first = item::spawn( "backpack_hiking" );
    item *worn_first = first.get();
    REQUIRE( worn_first != nullptr );
    REQUIRE_FALSE( you.wear_item( std::move( first ), false ) );
    item *second = add_tagged_item( you, "backpack_hiking", "second" );
    REQUIRE( second != nullptr );

    const aim_snapshot snap = build_aim_snapshot( you );
    const std::optional<aim_row> second_row = row_for_pointer( you, snap, second );
    REQUIRE( second_row );
    REQUIRE( ui2::aim::queue_row_action( *second_row, ui2::aim::row_action::wear ) );
    CHECK( ui2::aim::take_deferred_action() );

    CHECK( you.worn.as_vector().size() == 1 );
    CHECK( you.is_worn( *worn_first ) );
    CHECK_FALSE( you.is_worn( *second ) );
    CHECK( find_tagged_avatar_item( you, "backpack_hiking", "second" ) == second );
    CHECK( count_avatar_items( you, "backpack_hiking" ) == 2 );
    CHECK( ui2::aim::status_text().find( "不能穿" ) != std::string::npos );
    ui2::aim::reset_session();
}

TEST_CASE( "aim to_container fails safely when the container is removed",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    REQUIRE_FALSE( you.wear_item( item::spawn( "backpack" ), false ) );
    item *backpack = you.worn.as_vector().front();
    REQUIRE( backpack != nullptr );
    item *target = add_tagged_item( you, "lighter", "target" );
    REQUIRE( target != nullptr );

    const aim_snapshot snap = build_aim_snapshot( you );
    const std::optional<aim_row> target_row = row_for_pointer( you, snap, target );
    const std::optional<ui2::gear::container_target> dest =
        find_container_target_for( you, backpack );
    REQUIRE( target_row );
    REQUIRE( dest );

    REQUIRE( ui2::aim::queue_container_action( *target_row, dest->key ) );
    // The container goes away after the click but before handle_action runs.
    auto removed = you.i_rem( -2 );
    CHECK( removed );
    CHECK( ui2::aim::take_deferred_action() );

    CHECK( count_avatar_items( you, "lighter" ) == 1 );
    CHECK( find_tagged_avatar_item( you, "lighter", "target" ) == target );
    CHECK( ui2::aim::status_text().find( "已不存在" ) != std::string::npos );
    ui2::aim::reset_session();
}

TEST_CASE( "aim fingerprint distinguishes rot and instance faults", "[aim][snapshot]" )
{
    auto fresh = item::spawn( "bologna" );
    auto aged = item::spawn( "bologna" );
    REQUIRE( fresh );
    REQUIRE( aged );
    CHECK( aim_item_fingerprint( *fresh ) == aim_item_fingerprint( *aged ) );
    CHECK( fresh->stacks_with( *aged ) );

    // Stacks_with depends on the configured merge mode, so only assert the
    // fingerprint separates the two states.
    aged->mod_rot( 5_minutes );
    CHECK( aim_item_fingerprint( *fresh ) != aim_item_fingerprint( *aged ) );

    auto plain_gun = item::spawn( "glock_17" );
    auto faulty_gun = item::spawn( "glock_17" );
    REQUIRE( plain_gun );
    REQUIRE( faulty_gun );
    CHECK( aim_item_fingerprint( *plain_gun ) == aim_item_fingerprint( *faulty_gun ) );
    faulty_gun->faults.insert( fault_id( "fault_gun_blackpowder" ) );
    CHECK( aim_item_fingerprint( *plain_gun ) != aim_item_fingerprint( *faulty_gun ) );
}

TEST_CASE( "aim ambiguous instance refuses without changing inventory",
           "[aim][ui][gear][snapshot]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();

    // Start with one worn instance and remember its row while it is still the
    // only match.
    auto first = item::spawn( "jeans" );
    item *first_ptr = first.get();
    REQUIRE( first_ptr != nullptr );
    REQUIRE_FALSE( you.wear_item( std::move( first ), false ) );
    const aim_snapshot snap = build_aim_snapshot( you );
    const std::optional<aim_row> target_row = row_for_pointer( you, snap, first_ptr );
    REQUIRE( target_row );
    REQUIRE( ui2::aim::queue_row_action( *target_row, ui2::aim::row_action::takeoff ) );

    // A second, state-identical instance appears after the click. The deferred
    // action must now refuse instead of taking off whichever copy it guesses.
    REQUIRE( you.worn.as_vector().size() == 1 );
    REQUIRE_FALSE( you.wear_item( item::spawn( "jeans" ), false ) );
    REQUIRE( you.worn.as_vector().size() == 2 );
    REQUIRE( aim_item_fingerprint( *you.worn.as_vector()[0] ) ==
             aim_item_fingerprint( *you.worn.as_vector()[1] ) );

    const aim_row_resolution resolution = resolve_aim_row( you, *target_row );
    CHECK( resolution.status == aim_row_resolve_status::ambiguous );
    CHECK( resolution.match_count == 2 );

    CHECK( ui2::aim::take_deferred_action() );
    CHECK( you.worn.as_vector().size() == 2 );
    CHECK( you.is_worn( *first_ptr ) );
    CHECK( count_avatar_items( you, "jeans" ) == 2 );
    CHECK( ui2::aim::status_text().find( "无法唯一确定目标物品" ) != std::string::npos );

    // A fresh click is refused up front with the same reason and still changes
    // nothing.
    ui2::aim::reset_session();
    CHECK_FALSE( ui2::aim::queue_row_action( *target_row, ui2::aim::row_action::takeoff ) );
    CHECK( ui2::aim::status_text().find( "无法唯一确定目标物品" ) != std::string::npos );
    CHECK( you.worn.as_vector().size() == 2 );
    CHECK( count_avatar_items( you, "jeans" ) == 2 );
    ui2::aim::reset_session();
}

TEST_CASE( "aim deferred action is consumed exactly once", "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    item *target = add_tagged_item( you, "jeans", "target" );
    REQUIRE( target != nullptr );

    const aim_snapshot snap = build_aim_snapshot( you );
    const std::optional<aim_row> target_row = row_for_pointer( you, snap, target );
    REQUIRE( target_row );
    REQUIRE( ui2::aim::queue_row_action( *target_row, ui2::aim::row_action::wear ) );
    CHECK( ui2::aim::has_deferred_action() );

    // Two consecutive frames call apply; only the first may move the item.
    CHECK( ui2::aim::take_deferred_action() );
    CHECK_FALSE( ui2::aim::has_deferred_action() );
    CHECK_FALSE( ui2::aim::take_deferred_action() );

    CHECK( you.worn.as_vector().size() == 1 );
    CHECK( you.is_worn( *target ) );
    CHECK( count_avatar_items( you, "jeans" ) == 1 );
    ui2::aim::reset_session();
}

TEST_CASE( "aim drop action drops a worn item to the ground", "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    auto piece = item::spawn( "wristwatch" );
    piece->set_var( "aim_test_tag", "target" );
    item *target = piece.get();
    REQUIRE( target != nullptr );
    REQUIRE_FALSE( you.wear_item( std::move( piece ), false ) );
    REQUIRE( you.is_worn( *target ) );

    const aim_snapshot snap = build_aim_snapshot( you );
    const std::optional<aim_row> worn_row = row_for_pointer( you, snap, target );
    REQUIRE( worn_row );
    CHECK( worn_row->source == aim_row_source::worn );

    // Worn items are droppable: Character::drop performs the implicit take-off.
    REQUIRE( ui2::aim::queue_row_action( *worn_row, ui2::aim::row_action::drop ) );
    CHECK( ui2::aim::take_deferred_action() );
    finish_activity( you );

    CHECK_FALSE( you.is_worn( *target ) );
    bool on_ground = false;
    for( item *ground_item : get_map().i_at( you.bub_pos() ) ) {
        if( ground_item == target ) {
            on_ground = true;
        }
    }
    CHECK( on_ground );
    // It left the character entirely (not carried/worn any more).
    CHECK( count_avatar_items( you, "wristwatch" ) == 0 );
    ui2::aim::reset_session();
}

TEST_CASE( "aim pointer mapping keeps a click in the drawn space", "[aim][ui]" )
{
    using cata_imgui::pointer_pos;
    // Same size: the mapping is the identity, so a 1:1 window cannot acquire an
    // offset from this conversion.
    const pointer_pos same = cata_imgui::pointer_to_draw_space( 330.0f, 348.0f, 1920.0f, 1080.0f,
                               1920.0f, 1080.0f );
    CHECK( same.x == 330.0f );
    CHECK( same.y == 348.0f );

    // Display scale 1.25: window coordinates are points, the frame is drawn in
    // pixels, so both axes scale by exactly the same factor.
    const pointer_pos dpi = cata_imgui::pointer_to_draw_space( 100.0f, 200.0f, 1536.0f, 864.0f,
                             1920.0f, 1080.0f );
    CHECK( dpi.x == 125.0f );
    CHECK( dpi.y == 250.0f );

    // SCALING_FACTOR logical presentation: the frame is drawn at half the window
    // size, so the pointer follows the frame, not the window.
    const pointer_pos half = cata_imgui::pointer_to_draw_space( 100.0f, 200.0f, 1920.0f, 1080.0f,
                              960.0f, 540.0f );
    CHECK( half.x == 50.0f );
    CHECK( half.y == 100.0f );

    // The top-left corner never moves: there is no additive term, which is what
    // a constant "hit is N pixels lower than the drawn row" needs.
    const pointer_pos origin = cata_imgui::pointer_to_draw_space( 0.0f, 0.0f, 1536.0f, 864.0f,
                               1920.0f, 1080.0f );
    CHECK( origin.x == 0.0f );
    CHECK( origin.y == 0.0f );

    // Two rows 24 px apart stay 24 px apart in draw space (scaled, not shifted).
    const pointer_pos a = cata_imgui::pointer_to_draw_space( 10.0f, 300.0f, 1536.0f, 864.0f,
                           1920.0f, 1080.0f );
    const pointer_pos b = cata_imgui::pointer_to_draw_space( 10.0f, 324.0f, 1536.0f, 864.0f,
                           1920.0f, 1080.0f );
    CHECK( b.y - a.y == 30.0f );

    // Round trip returns the window position for every case.
    const pointer_pos back = cata_imgui::pointer_to_window_space( dpi.x, dpi.y, 1536.0f, 864.0f,
                             1920.0f, 1080.0f );
    CHECK( back.x == 100.0f );
    CHECK( back.y == 200.0f );

    // A degenerate size (window or draw size still zero before the first frame)
    // is passed through unchanged instead of dividing by zero.
    const pointer_pos degenerate = cata_imgui::pointer_to_draw_space( 7.0f, 9.0f, 0.0f, 0.0f,
                                    1920.0f, 1080.0f );
    CHECK( degenerate.x == 7.0f );
    CHECK( degenerate.y == 9.0f );
}

TEST_CASE( "aim row hit band is centred on the drawn row", "[aim][snapshot][ui]" )
{
    // Real project metrics: 18 px font, FramePadding.y 4, ItemSpacing.y 6, so a
    // row's frame (the Selectable that owns the row band) is 26 px tall. The
    // Selectable pads its box by half an item spacing above and below.
    const aim_row_hit row = aim_row_hit_band( 336.0f, 26.0f, 6.0f );
    CHECK( row.draw_top == 336.0f );
    CHECK( row.draw_bottom == 362.0f );
    CHECK( row.hit_top == 333.0f );
    CHECK( row.hit_bottom == 365.0f );

    // The invariant the trace checks at runtime: the clickable band is centred on
    // the drawn row, so clicking the drawn centre cannot select a neighbour.
    const float draw_y = aim_band_center( row.draw_top, row.draw_bottom );
    const float hit_y = aim_band_center( row.hit_top, row.hit_bottom );
    CHECK( draw_y == 349.0f );
    CHECK( hit_y == 349.0f );
    CHECK( hit_y - draw_y == 0.0f );
    CHECK( std::abs( hit_y - draw_y ) <= 2.0f );

    // Adjacent rows tile without a dead line: the next row starts one item
    // spacing below the drawn band, and its padded top is exactly this band's
    // padded bottom. A click in the gap therefore belongs to one of the rows
    // instead of falling through to the list background.
    const aim_row_hit next = aim_row_hit_band( 368.0f, 26.0f, 6.0f );
    CHECK( next.hit_top == row.hit_bottom );

    // Different row heights keep the centre invariant (worn rows used to be 20 px
    // while movable rows were 26 px, which made the pitch depend on the row kind).
    for( const float height : { 18.0f, 20.0f, 22.0f, 26.0f, 32.0f } ) {
        const aim_row_hit any = aim_row_hit_band( 100.0f, height, 6.0f );
        CHECK( aim_band_center( any.hit_top, any.hit_bottom ) ==
               aim_band_center( any.draw_top, any.draw_bottom ) );
    }
    // An odd spacing splits by IM_TRUNC, so the centres differ by half a pixel at
    // most, never by a clickable amount.
    const aim_row_hit odd = aim_row_hit_band( 100.0f, 26.0f, 7.0f );
    CHECK( odd.hit_top == 97.0f );
    CHECK( odd.hit_bottom == 130.0f );
    CHECK( std::abs( aim_band_center( odd.hit_top, odd.hit_bottom ) -
                     aim_band_center( odd.draw_top, odd.draw_bottom ) ) <= 0.5f );

    // Empty bands have no centre.
    CHECK( aim_band_center( 10.0f, 10.0f ) < 0.0f );
    CHECK( aim_band_center( 20.0f, 10.0f ) < 0.0f );
}

TEST_CASE( "aim list layout follows scroll and the inline action strip",
           "[aim][snapshot][ui]" )
{
    const std::vector<aim_list_row_spec> rows = {
        { .height = 26.0f },
        { .height = 26.0f },
        { .height = 26.0f },
        { .height = 26.0f },
    };
    const std::vector<aim_list_row_place> plain = aim_list_layout( rows, 200.0f, 6.0f );
    REQUIRE( plain.size() == 4 );
    CHECK( plain[0].draw_top == 200.0f );
    CHECK( plain[1].draw_top == 232.0f );
    CHECK( plain[2].draw_top == 264.0f );
    // Centre clicks land on the row they are centred on, and the 6 px gap between
    // drawn bands belongs to one of the two rows because the bands tile. On the
    // exact boundary the later row owns the line, matching the draw order.
    CHECK( aim_hit_row( 213.0f, plain ) == 0 );
    CHECK( aim_hit_row( 232.0f, plain ) == 1 );
    CHECK( aim_hit_row( 229.0f, plain ) == 1 );
    CHECK( aim_hit_row( 196.0f, plain ) == -1 );
    CHECK( aim_hit_row( 320.0f, plain ) == 3 );
    CHECK( aim_hit_row( 400.0f, plain ) == -1 );

    // The selected row's strip is inserted after its own band: it must not move
    // that row, must not be reported as a row, and must push every later row down
    // by exactly the strip plus one spacing.
    std::vector<aim_list_row_spec> with_strip = rows;
    with_strip[1].strip_height = 26.0f;
    const std::vector<aim_list_row_place> stripped =
        aim_list_layout( with_strip, 200.0f, 6.0f );
    CHECK( stripped[1].draw_top == plain[1].draw_top );
    CHECK( stripped[1].strip_top == 264.0f );
    CHECK( stripped[1].strip_bottom == 290.0f );
    CHECK( stripped[2].draw_top == 296.0f );
    CHECK( stripped[2].draw_top - plain[2].draw_top == 32.0f );
    CHECK( aim_hit_row( 232.0f, stripped ) == 1 );
    CHECK( aim_hit_row( 270.0f, stripped ) == -1 );
    CHECK( aim_hit_row( 300.0f, stripped ) == 2 );

    // A scrolled list is the same layout with a shifted top; the hit test follows
    // the shift instead of the old pointer position.
    const std::vector<aim_list_row_place> scrolled =
        aim_list_layout( rows, 200.0f - 74.0f, 6.0f );
    CHECK( scrolled[1].draw_top == plain[1].draw_top - 74.0f );
    CHECK( aim_hit_row( 232.0f, plain ) == 1 );
    CHECK( aim_hit_row( 232.0f, scrolled ) == 3 );

    // A category header is extra cursor advance before its row and must move that
    // row and every later one by the header's measured height only.
    std::vector<aim_list_row_spec> with_header = rows;
    with_header[1].header_height = 24.0f;
    const std::vector<aim_list_row_place> headed =
        aim_list_layout( with_header, 200.0f, 6.0f );
    CHECK( headed[0].draw_top == plain[0].draw_top );
    CHECK( headed[1].draw_top == 256.0f );
    CHECK( headed[2].draw_top == 288.0f );
    CHECK( aim_hit_row( 200.0f + 13.0f, headed ) == 0 );
    CHECK( aim_hit_row( 256.0f + 13.0f, headed ) == 1 );

    // Empty list has no rows to hit.
    const std::vector<aim_list_row_place> empty =
        aim_list_layout( std::vector<aim_list_row_spec>{}, 200.0f, 6.0f );
    CHECK( aim_hit_row( 200.0f, empty ) == -1 );
}

TEST_CASE( "aim row band stays independent of the inline strip", "[aim][snapshot][ui]" )
{
    // Real project metrics: 18 px font, FramePadding.y 4, ItemSpacing.y 6, so a
    // row's Selectable frame is 26 px tall.
    const float spacing = 6.0f;
    const float row_height = 26.0f;

    // A row without a strip: the block is the row band only, and neither inline
    // band is invented. Every row above the selected one has this shape.
    const aim_row_block plain = aim_row_block_bands( 300.0f, row_height, spacing, 0.0f, 0.0f );
    CHECK( plain.row.draw_top == 300.0f );
    CHECK( plain.row.draw_bottom == 326.0f );
    CHECK( plain.row.hit_top == 297.0f );
    CHECK( plain.row.hit_bottom == 329.0f );
    CHECK( plain.strip_bottom <= plain.strip_top );
    CHECK( plain.reason_bottom <= plain.reason_top );

    // A row with a strip: the strip starts one spacing below the row and is
    // exactly the button group. The disabled-reason line is a separate band
    // below it and is never folded into the strip, which used to make a 26 px
    // button row look 56 px tall.
    const aim_row_block with_strip =
        aim_row_block_bands( 300.0f, row_height, spacing, 26.0f, 30.0f );
    CHECK( with_strip.row.draw_top == plain.row.draw_top );
    CHECK( with_strip.row.draw_bottom == plain.row.draw_bottom );
    CHECK( with_strip.strip_top == 332.0f );
    CHECK( with_strip.strip_bottom == 358.0f );
    CHECK( with_strip.strip_bottom - with_strip.strip_top == 26.0f );
    CHECK( with_strip.reason_top == 364.0f );
    CHECK( with_strip.reason_bottom == 394.0f );
    CHECK( with_strip.reason_top >= with_strip.strip_bottom );

    // Only the reason line, with no strip above it, still reports no strip.
    const aim_row_block reason_only =
        aim_row_block_bands( 300.0f, row_height, spacing, 0.0f, 30.0f );
    CHECK( reason_only.strip_bottom <= reason_only.strip_top );
    CHECK( reason_only.reason_bottom <= reason_only.reason_top );

    // A taller button group moves the strip and the reason line only; the row
    // band keeps its own height for every strip height.
    const aim_row_block tall = aim_row_block_bands( 300.0f, row_height, spacing, 56.0f, 30.0f );
    CHECK( tall.row.draw_bottom - tall.row.draw_top == row_height );
    CHECK( tall.strip_top == with_strip.strip_top );
    CHECK( tall.strip_bottom - tall.strip_top == 56.0f );
    CHECK( tall.reason_top - with_strip.reason_top == 30.0f );

    // No reason line: the button group is the last zone even when every button
    // is enabled.
    const aim_row_block no_reason =
        aim_row_block_bands( 300.0f, row_height, spacing, 26.0f, 0.0f );
    CHECK( no_reason.strip_bottom == 358.0f );
    CHECK( no_reason.reason_bottom <= no_reason.reason_top );

    // The draw-time assertion used by the `aimrect_check` trace: a split block is
    // accepted, the historical merged one is rejected. These numbers are the r11
    // frame: row 484..510, buttons 516..542, reason line 548..578. The Selectable
    // submitted 481..513, i.e. the row padded by 3 px of its 6 px item spacing.
    aim_row_check good;
    good.band.row_top = 484.0f;
    good.band.row_bottom = 510.0f;
    good.band.strip_top = 516.0f;
    good.band.strip_bottom = 542.0f;
    good.band.reason_top = 548.0f;
    good.band.reason_bottom = 578.0f;
    good.band.hit_top = 481.0f;
    good.band.hit_bottom = 513.0f;
    good.item_min_y = 481.0f;
    good.item_max_y = 513.0f;
    good.item_spacing_y = 6.0f;
    good.row_height = 26.0f;
    good.button_height = 26.0f;
    CHECK( aim_row_block_ok( good ) );

    aim_row_check merged = good;
    merged.band.strip_bottom = 572.0f; // the button row plus the "不可用：…" line
    CHECK_FALSE( aim_row_block_ok( merged ) );

    aim_row_check strip_inside_row = good;
    strip_inside_row.band.strip_top = 500.0f;
    CHECK_FALSE( aim_row_block_ok( strip_inside_row ) );

    // The table band drifts by one pixel: the check must fail. This is the
    // regression the old call site could not see, because it passed the
    // submitted rect as both the drawn band and the table band.
    aim_row_check drifted = good;
    drifted.band.row_top = 485.0f;
    drifted.band.row_bottom = 511.0f;
    CHECK_FALSE( aim_row_block_ok( drifted ) );

    // Same one-pixel drift, this time in the rect ImGui submitted.
    aim_row_check drawn_off = good;
    drawn_off.item_min_y = 482.0f;
    drawn_off.item_max_y = 514.0f;
    CHECK_FALSE( aim_row_block_ok( drawn_off ) );

    // A row missing from the table: a drawn rect with no band.
    aim_row_check missing_row = good;
    missing_row.band = aim_row_band{};
    CHECK_FALSE( aim_row_block_ok( missing_row ) );

    // A row missing from the drawing: a band with no submitted rect.
    aim_row_check extra_row = good;
    extra_row.item_min_y = 0.0f;
    extra_row.item_max_y = 0.0f;
    CHECK_FALSE( aim_row_block_ok( extra_row ) );

    // A row without a strip is valid as long as its band matches the drawn one.
    aim_row_check bare;
    bare.band.row_top = 300.0f;
    bare.band.row_bottom = 326.0f;
    bare.band.hit_top = 297.0f;
    bare.band.hit_bottom = 329.0f;
    bare.item_min_y = 297.0f;
    bare.item_max_y = 329.0f;
    bare.item_spacing_y = 6.0f;
    bare.row_height = 26.0f;
    bare.button_height = 26.0f;
    CHECK( aim_row_block_ok( bare ) );
}

TEST_CASE( "aimrect check reads a real Selectable and rejects a one pixel drift",
           "[aim][ui]" )
{
    // Draw one real Selectable in a throwaway ImGui context, using the same
    // cursor dance the aim list uses, and feed the submitted rect into the
    // assertion. This proves the padding arithmetic agrees with ImGui itself and
    // that the check reports a 1 px table drift instead of comparing a value
    // with itself.
    ImGuiContext *previous = ImGui::GetCurrentContext();
    ImGuiContext *ctx = ImGui::CreateContext();
    REQUIRE( ctx != nullptr );
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2( 800.0f, 600.0f );
    io.DeltaTime = 1.0f / 60.0f;
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    // No renderer backend here: build the default font atlas by hand, otherwise
    // NewFrame has no font and dereferences a null one.
    unsigned char *pixels = nullptr;
    int atlas_w = 0;
    int atlas_h = 0;
    io.Fonts->GetTexDataAsRGBA32( &pixels, &atlas_w, &atlas_h );
    io.Fonts->SetTexID( static_cast<ImTextureID>( 1 ) );
    REQUIRE( pixels != nullptr );

    float row_height = 0.0f;
    float row_base = 0.0f;
    float spacing = 0.0f;
    float band_top = 0.0f;
    float item_min_y = 0.0f;
    float item_max_y = 0.0f;
    ImGui::NewFrame();
    row_height = ImGui::GetFrameHeight();
    row_base = ImGui::GetStyle().FramePadding.y;
    spacing = ImGui::GetStyle().ItemSpacing.y;
    ImGui::SetNextWindowPos( ImVec2( 0.0f, 0.0f ) );
    ImGui::SetNextWindowSize( ImVec2( 400.0f, 300.0f ) );
    ImGui::Begin( "aimrect", nullptr, ImGuiWindowFlags_NoSavedSettings );
    const ImVec2 row_start = ImGui::GetCursorScreenPos();
    band_top = row_start.y;
    ImGui::AlignTextToFramePadding();
    ImGui::Dummy( ImVec2( 20.0f, row_height ) );
    ImGui::SameLine( 0.0f, 6.0f );
    const ImVec2 text_start = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos( ImVec2( text_start.x, band_top - row_base ) );
    ImGui::Selectable( "##row", false, 0, ImVec2( 200.0f, row_height ) );
    item_min_y = ImGui::GetItemRectMin().y;
    item_max_y = ImGui::GetItemRectMax().y;
    ImGui::End();
    ImGui::EndFrame();
    ImGui::DestroyContext( ctx );
    if( previous != nullptr ) {
        ImGui::SetCurrentContext( previous );
    }

    aim_row_check check;
    check.band.row = 0;
    check.band.row_top = band_top;
    check.band.row_bottom = band_top + row_height;
    const aim_row_hit model = aim_row_hit_band( band_top, row_height, spacing );
    check.band.hit_top = model.hit_top;
    check.band.hit_bottom = model.hit_bottom;
    check.item_min_y = item_min_y;
    check.item_max_y = item_max_y;
    check.item_spacing_y = spacing;
    check.row_height = row_height;
    check.button_height = row_height;
    CHECK( aim_row_block_ok( check ) );

    aim_row_check table_down = check;
    table_down.band.row_top += 1.0f;
    table_down.band.row_bottom += 1.0f;
    CHECK_FALSE( aim_row_block_ok( table_down ) );

    aim_row_check hit_down = check;
    hit_down.band.hit_top += 1.0f;
    hit_down.band.hit_bottom += 1.0f;
    CHECK_FALSE( aim_row_block_ok( hit_down ) );
}

TEST_CASE( "aim footer status stays inside a 560 px panel", "[aim][ui]" )
{
    // Draw the real panel once in a throwaway ImGui context. The window's
    // first-use size is 900x560, so this is the r14 frame: the two list children
    // used to consume the whole content region and the footer status line was
    // laid out below the clip rect, hiding conflict and selection-loss messages.
    ImGuiContext *previous = ImGui::GetCurrentContext();
    ImGuiContext *ctx = ImGui::CreateContext();
    REQUIRE( ctx != nullptr );
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2( 1280.0f, 800.0f );
    io.DeltaTime = 1.0f / 60.0f;
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    unsigned char *pixels = nullptr;
    int atlas_w = 0;
    int atlas_h = 0;
    io.Fonts->GetTexDataAsRGBA32( &pixels, &atlas_w, &atlas_h );
    io.Fonts->SetTexID( static_cast<ImTextureID>( 1 ) );
    REQUIRE( pixels != nullptr );

    clear_avatar();
    ui2::aim::reset_session();
    ui2::aim::set_open( true );

    ImGui::NewFrame();
    ui2::aim::draw();
    const ui2::aim::aim_status_geometry status = ui2::aim::status_geometry();
    ImGui::EndFrame();

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
    ImGui::DestroyContext( ctx );
    if( previous != nullptr ) {
        ImGui::SetCurrentContext( previous );
    }

    REQUIRE( status.valid );
    // SetNextWindowSize(FirstUseEver) makes the panel exactly 560 px tall.
    CHECK( status.panel.y1 - status.panel.y0 == Approx( 560.0f ).margin( 1.0f ) );
    // The status text must have a real line and intersect the panel, not sit
    // below its bottom edge. Being inside the content clip rect is what the
    // player actually sees; the item rect alone survives clipping.
    REQUIRE_FALSE( aim_rect_is_empty( status.text ) );
    CHECK( status.text.y0 < status.panel.y1 );
    CHECK( status.text.y1 > status.panel.y0 );
    CHECK( status.text.y0 >= status.clip.y0 );
    CHECK( status.text.y1 <= status.clip.y1 );
    CHECK( status.text.x0 >= status.clip.x0 );
    CHECK( status.text.x1 <= status.clip.x1 );
}

TEST_CASE( "aim click buffer is emptied in every frame", "[aim][ui]" )
{
    std::vector<aim_mouse_click> pending;
    aim_click_push( pending, true, 10.0f, 20.0f );
    aim_click_push( pending, false, 10.0f, 20.0f );
    REQUIRE( pending.size() == 2 );

    // A frame that did not draw the list (collapsed window, resume/protection
    // frame, hidden overlay) drops both events and leaves nothing behind, so the
    // first drawn frame starts with an empty buffer and the pair cannot replay.
    CHECK( aim_click_take_frame( pending, false ).empty() );
    CHECK( pending.empty() );
    CHECK( aim_click_take_frame( pending, true ).empty() );

    // A burst inside one drawn frame is still handed over in arrival order.
    aim_click_push( pending, true, 5.0f, 6.0f );
    aim_click_push( pending, false, 7.0f, 8.0f );
    const std::vector<aim_mouse_click> clicks = aim_click_take_frame( pending, true );
    REQUIRE( clicks.size() == 2 );
    CHECK( clicks[0].down );
    CHECK( clicks[0].x == 5.0f );
    CHECK_FALSE( clicks[1].down );
    CHECK( clicks[1].y == 8.0f );
    CHECK( pending.empty() );

    // The cap bounds one frame's burst and keeps the newest events.
    for( int i = 0; i < 40; ++i ) {
        aim_click_push( pending, true, static_cast<float>( i ), 0.0f );
    }
    CHECK( pending.size() == 32 );
    CHECK( pending.front().x == 8.0f );
    CHECK( pending.back().x == 39.0f );
}

TEST_CASE( "aim clicks do not survive empty frames between two clicks", "[aim][ui]" )
{
    std::vector<aim_mouse_click> pending;
    aim_click_push( pending, true, 100.0f, 200.0f );
    aim_click_push( pending, false, 100.0f, 200.0f );
    // The click arrives while the panel is not drawn: every empty frame takes and
    // discards the buffer, so nothing is left to replay.
    for( int frame = 0; frame < 8; ++frame ) {
        CHECK( aim_click_take_frame( pending, false ).empty() );
    }
    // The first drawn frame gets no events, so no row is selected and no action
    // button can fire from the old pair.
    CHECK( aim_click_take_frame( pending, true ).empty() );

    // A genuinely new press/release pair in a drawn frame still works.
    aim_click_push( pending, true, 30.0f, 40.0f );
    aim_click_push( pending, false, 30.0f, 40.0f );
    const std::vector<aim_mouse_click> clicks = aim_click_take_frame( pending, true );
    REQUIRE( clicks.size() == 2 );
    CHECK( clicks.front().down );
    CHECK( clicks.front().x == 30.0f );
    CHECK_FALSE( clicks.back().down );
}

TEST_CASE( "aim list rows keep their own y after a row with an action strip",
           "[aim][snapshot][ui]" )
{
    const std::vector<aim_list_row_spec> plain = {
        { .height = 26.0f },
        { .height = 26.0f },
        { .height = 26.0f },
        { .height = 26.0f },
        { .height = 26.0f },
        { .height = 26.0f },
    };
    // Three rows without a strip, then one with buttons *and* a reason line, then
    // plain rows again: the exact shape of a selected row in the middle of the
    // list.
    std::vector<aim_list_row_spec> mixed = plain;
    mixed[3].strip_height = 26.0f;
    mixed[3].reason_height = 30.0f;
    const std::vector<aim_list_row_place> flat = aim_list_layout( plain, 200.0f, 6.0f );
    const std::vector<aim_list_row_place> placed = aim_list_layout( mixed, 200.0f, 6.0f );
    REQUIRE( placed.size() == plain.size() );

    // Rows at or above the striped one are untouched, and the striped row's own
    // band is still one row tall, never row + strip.
    for( std::size_t i = 0; i < 4; ++i ) {
        CHECK( placed[i].draw_top == flat[i].draw_top );
        CHECK( placed[i].hit_top == flat[i].hit_top );
        CHECK( placed[i].draw_bottom - placed[i].draw_top == 26.0f );
    }
    // The strip is the button group and the reason line is its own band.
    CHECK( placed[3].strip_bottom - placed[3].strip_top == 26.0f );
    CHECK( placed[3].reason_bottom - placed[3].reason_top == 30.0f );
    CHECK( placed[3].reason_top >= placed[3].strip_bottom );

    // Rows below move by exactly the two inline bands plus their spacings, not by
    // a second row height and not by a merged row+strip band.
    const float expected_shift = 26.0f + 6.0f + 30.0f + 6.0f;
    for( std::size_t i = 4; i < placed.size(); ++i ) {
        CHECK( placed[i].draw_top - flat[i].draw_top == expected_shift );
        CHECK( placed[i].draw_bottom - placed[i].draw_top == 26.0f );
    }
    // A later row is still hit by its own centre after the shift.
    CHECK( aim_hit_row( placed[5].draw_top + 13.0f, placed ) == 5 );

    // Removing the reason line shrinks the pushed amount by the reason line and
    // its spacing only, so the button group is what the row below follows.
    std::vector<aim_list_row_spec> buttons_only = mixed;
    buttons_only[3].reason_height = 0.0f;
    const std::vector<aim_list_row_place> tight =
        aim_list_layout( buttons_only, 200.0f, 6.0f );
    CHECK( tight[4].draw_top - placed[4].draw_top == -( 30.0f + 6.0f ) );
}

TEST_CASE( "aim strip buttons are hit by their centre, never by a neighbour",
           "[aim][snapshot][ui]" )
{
    // Widths measured from the real strip: 使用 is two CJK glyphs wide, the
    // single-glyph buttons are narrower, 放入容器 is the widest.
    const std::vector<float> widths = { 52.0f, 34.0f, 34.0f, 34.0f, 52.0f, 70.0f };
    const std::vector<aim_rect> buttons = aim_strip_button_rects( 300.0f, 396.0f, 26.0f,
                                                                  widths, 4.0f );
    REQUIRE( buttons.size() == widths.size() );
    CHECK( buttons[0].x0 == 300.0f );
    CHECK( buttons[1].x0 == 356.0f );
    CHECK( buttons[5].x1 == 300.0f + 52.0f + 34.0f + 34.0f + 34.0f + 52.0f + 70.0f + 5.0f * 4.0f );

    // Every button is hit by its own centre.
    for( std::size_t i = 0; i < buttons.size(); ++i ) {
        const float cx = ( buttons[i].x0 + buttons[i].x1 ) * 0.5f;
        const float cy = ( buttons[i].y0 + buttons[i].y1 ) * 0.5f;
        CHECK( aim_hit_strip_button( cx, cy, buttons ) == static_cast<int>( i ) );
    }
    // Boundaries: the last pixel of one button and the first pixel of the next
    // belong to different buttons, and the gap between them belongs to neither.
    CHECK( aim_hit_strip_button( 351.0f, 400.0f, buttons ) == 0 );
    CHECK( aim_hit_strip_button( 352.0f, 400.0f, buttons ) == 0 );
    CHECK( aim_hit_strip_button( 353.0f, 400.0f, buttons ) == -1 );
    CHECK( aim_hit_strip_button( 356.0f, 400.0f, buttons ) == 1 );
    CHECK( aim_hit_strip_button( 400.0f, 395.0f, buttons ) == -1 );
    CHECK( aim_hit_strip_button( 400.0f, 423.0f, buttons ) == -1 );

    // Round 9 replay: the click (347,399) was inside 丢下's rect (300,396)-(352,422)
    // and the app hit 丢下, i.e. the hit test was right and the coordinates were
    // 74 px above the strip that the earlier row click had scrolled. The centre of
    // 放入容器 must hit 放入容器, which is what the next run clicks.
    const std::vector<aim_rect> r9 = {
        { .x0 = 160.0f, .y0 = 396.0f, .x1 = 212.0f, .y1 = 422.0f },
        { .x0 = 216.0f, .y0 = 396.0f, .x1 = 250.0f, .y1 = 422.0f },
        { .x0 = 254.0f, .y0 = 396.0f, .x1 = 288.0f, .y1 = 422.0f },
        { .x0 = 300.0f, .y0 = 396.0f, .x1 = 352.0f, .y1 = 422.0f },
        { .x0 = 356.0f, .y0 = 396.0f, .x1 = 426.0f, .y1 = 422.0f },
    };
    CHECK( aim_hit_strip_button( 347.0f, 399.0f, r9 ) == 3 );
    CHECK( aim_hit_strip_button( 391.0f, 409.0f, r9 ) == 4 );
    CHECK( aim_rect_contains( r9[3], 347.0f, 399.0f ) );
    CHECK( aim_rect_center_y( r9[3] ) == 409.0f );
    CHECK( aim_rect_center_y( aim_rect{ .y0 = 10.0f, .y1 = 10.0f } ) < 0.0f );
}

TEST_CASE( "aim hit table resolves the rectangle under the pointer", "[aim][snapshot][ui]" )
{
    aim_hit_table table;
    table.rows.push_back( aim_hit_row_rect{ .row_key = "r0",
                                            .rect = { .x0 = 100.0f, .y0 = 10.0f,
                                                      .x1 = 300.0f, .y1 = 30.0f } } );
    table.rows.push_back( aim_hit_row_rect{ .row_key = "r1",
                                            .rect = { .x0 = 100.0f, .y0 = 40.0f,
                                                      .x1 = 300.0f, .y1 = 60.0f } } );
    table.rows.push_back( aim_hit_row_rect{ .row_key = "hidden",
                                            .rect = { .x0 = 100.0f, .y0 = 70.0f,
                                                      .x1 = 300.0f, .y1 = 90.0f },
                                            .visible = false } );

    // A point inside the row resolves to that row and its centre offset is 0.
    const aim_hit_target row0 = aim_hit_test( table, 200.0f, 20.0f );
    CHECK( row0.kind == aim_hit_kind::row );
    CHECK( row0.row_key == "r0" );
    CHECK( row0.dy == 0.0f );
    CHECK( aim_hit_target_activatable( row0 ) );

    // Off-centre inside the same rect keeps the signed offset.
    const aim_hit_target off = aim_hit_test( table, 200.0f, 12.0f );
    CHECK( off.kind == aim_hit_kind::row );
    CHECK( off.dy == -8.0f );

    // The gap between rows, the area below the list and off-row columns miss.
    CHECK( aim_hit_test( table, 200.0f, 35.0f ).kind == aim_hit_kind::none );
    CHECK( aim_hit_test( table, 200.0f, 30.0f ).row_key == "r0" );
    CHECK( aim_hit_test( table, 200.0f, 40.0f ).row_key == "r1" );
    CHECK( aim_hit_test( table, 200.0f, 61.0f ).kind == aim_hit_kind::none );
    CHECK( aim_hit_test( table, 50.0f, 20.0f ).kind == aim_hit_kind::none );
    // A row the frame marked invisible never hits.
    CHECK( aim_hit_test( table, 200.0f, 80.0f ).kind == aim_hit_kind::none );

    // An empty table resolves to no target.
    CHECK( aim_hit_test( aim_hit_table{}, 200.0f, 20.0f ).kind == aim_hit_kind::none );

    // A disabled row is named for the trace but can never be pressed.
    table.rows.push_back( aim_hit_row_rect{ .row_key = "off",
                                            .rect = { .x0 = 100.0f, .y0 = 100.0f,
                                                      .x1 = 300.0f, .y1 = 120.0f },
                                            .disabled = true } );
    const aim_hit_target disabled = aim_hit_test( table, 200.0f, 110.0f );
    CHECK( disabled.kind == aim_hit_kind::row );
    CHECK( disabled.row_key == "off" );
    CHECK_FALSE( aim_hit_target_activatable( disabled ) );
    CHECK_FALSE( aim_hit_press_from( disabled ).valid );

    // A row clipped by the list body keeps only its visible part clickable.
    const aim_rect clipped = aim_rect_clip( aim_rect{ .x0 = 100.0f, .y0 = 10.0f,
                                                      .x1 = 300.0f, .y1 = 30.0f },
                                            aim_rect{ .x0 = 150.0f, .y0 = 15.0f,
                                                      .x1 = 250.0f, .y1 = 25.0f } );
    CHECK( clipped.x0 == 150.0f );
    CHECK( clipped.y1 == 25.0f );
    CHECK_FALSE( aim_rect_is_empty( clipped ) );
    aim_hit_table clipped_table;
    clipped_table.rows.push_back( aim_hit_row_rect{ .row_key = "c", .rect = clipped } );
    CHECK( aim_hit_test( clipped_table, 200.0f, 20.0f ).row_key == "c" );
    CHECK( aim_hit_test( clipped_table, 200.0f, 28.0f ).kind == aim_hit_kind::none );
    CHECK( aim_hit_test( clipped_table, 120.0f, 20.0f ).kind == aim_hit_kind::none );
    const aim_rect gone = aim_rect_clip( aim_rect{ .x0 = 0.0f, .y0 = 0.0f,
                                                   .x1 = 10.0f, .y1 = 10.0f },
                                         aim_rect{ .x0 = 20.0f, .y0 = 20.0f,
                                                   .x1 = 30.0f, .y1 = 30.0f } );
    CHECK( aim_rect_is_empty( gone ) );
}

TEST_CASE( "aim hit table pairs a press with the same row and action", "[aim][snapshot][ui]" )
{
    aim_hit_table table;
    table.actions.push_back( aim_hit_action_rect{ .row_key = "r0", .action_id = "use",
                                                 .rect = { .x0 = 100.0f, .y0 = 10.0f,
                                                           .x1 = 150.0f, .y1 = 30.0f } } );
    table.actions.push_back( aim_hit_action_rect{ .row_key = "r0", .action_id = "eat",
                                                 .rect = { .x0 = 154.0f, .y0 = 10.0f,
                                                           .x1 = 204.0f, .y1 = 30.0f } } );
    table.rows.push_back( aim_hit_row_rect{ .row_key = "r0",
                                            .rect = { .x0 = 100.0f, .y0 = 40.0f,
                                                      .x1 = 300.0f, .y1 = 60.0f } } );
    table.rows.push_back( aim_hit_row_rect{ .row_key = "r1",
                                            .rect = { .x0 = 100.0f, .y0 = 60.0f,
                                                      .x1 = 300.0f, .y1 = 80.0f } } );

    const aim_hit_target use = aim_hit_test( table, 125.0f, 20.0f );
    CHECK( use.kind == aim_hit_kind::action );
    CHECK( use.action_id == "use" );
    CHECK( use.dy == 0.0f );
    // Adjacent buttons: the shared edge belongs to the button that owns it, the
    // spacing between them belongs to neither.
    CHECK( aim_hit_test( table, 150.0f, 20.0f ).action_id == "use" );
    CHECK( aim_hit_test( table, 151.0f, 20.0f ).kind == aim_hit_kind::none );
    CHECK( aim_hit_test( table, 154.0f, 20.0f ).action_id == "eat" );

    const aim_hit_target eat = aim_hit_test( table, 180.0f, 20.0f );
    const aim_hit_target row0 = aim_hit_test( table, 200.0f, 50.0f );

    const aim_hit_press pressed = aim_hit_press_from( use );
    CHECK( pressed.valid );
    CHECK( pressed.kind == aim_hit_kind::action );
    CHECK( pressed.row_key == "r0" );
    CHECK( pressed.action_id == "use" );
    CHECK( aim_hit_release_matches( pressed, use ) );
    CHECK_FALSE( aim_hit_release_matches( pressed, eat ) );
    CHECK_FALSE( aim_hit_release_matches( pressed, row0 ) );
    CHECK_FALSE( aim_hit_release_matches( pressed, aim_hit_test( table, 200.0f, 35.0f ) ) );

    const aim_hit_press row_press = aim_hit_press_from( row0 );
    CHECK( row_press.valid );
    const aim_hit_target row1 = aim_hit_test( table, 200.0f, 70.0f );
    CHECK( aim_hit_release_matches( row_press, row0 ) );
    CHECK_FALSE( aim_hit_release_matches( row_press, row1 ) );

    // A disabled action is named but never arms a press or fires on release.
    aim_hit_table disabled_actions;
    disabled_actions.actions.push_back( aim_hit_action_rect{
        .row_key = "r0", .action_id = "drop",
        .rect = { .x0 = 100.0f, .y0 = 10.0f, .x1 = 150.0f, .y1 = 30.0f }, .enabled = false } );
    const aim_hit_target disabled = aim_hit_test( disabled_actions, 125.0f, 20.0f );
    CHECK( disabled.kind == aim_hit_kind::action );
    CHECK_FALSE( aim_hit_target_activatable( disabled ) );
    const aim_hit_press no_press = aim_hit_press_from( disabled );
    CHECK_FALSE( no_press.valid );
    CHECK_FALSE( aim_hit_release_matches( no_press, disabled ) );

    // A button drawn over its row wins the overlap.
    aim_hit_table overlap;
    overlap.rows.push_back( aim_hit_row_rect{ .row_key = "r0",
                                              .rect = { .x0 = 100.0f, .y0 = 40.0f,
                                                        .x1 = 300.0f, .y1 = 80.0f } } );
    overlap.actions.push_back( aim_hit_action_rect{ .row_key = "r0", .action_id = "use",
                                                   .rect = { .x0 = 100.0f, .y0 = 40.0f,
                                                             .x1 = 150.0f, .y1 = 60.0f } } );
    CHECK( aim_hit_test( overlap, 125.0f, 50.0f ).kind == aim_hit_kind::action );
    CHECK( aim_hit_test( overlap, 125.0f, 50.0f ).action_id == "use" );
}

TEST_CASE( "aim container picker cursor only walks destinations it can use",
           "[aim][snapshot][ui]" )
{
    // Empty picker: nothing to highlight.
    CHECK( aim_pick_cursor( -1, 1, false, false, 0 ) == -1 );

    // Opening preselects the first destination; the first Down must move off it
    // (the round-8 defect: Down left the highlight on jeans and Return put the
    // item into jeans).
    CHECK( aim_pick_cursor( -1, 0, false, false, 3 ) == 0 );
    CHECK( aim_pick_cursor( 0, 1, false, false, 3 ) == 1 );
    CHECK( aim_pick_cursor( 1, 1, false, false, 3 ) == 2 );
    CHECK( aim_pick_cursor( 2, 1, false, false, 3 ) == 2 );
    CHECK( aim_pick_cursor( 0, -1, false, false, 3 ) == 0 );
    CHECK( aim_pick_cursor( 2, -1, false, false, 3 ) == 1 );
    // PageUp/PageDown pass their own step and clamp at the ends.
    CHECK( aim_pick_cursor( 0, 10, false, false, 3 ) == 2 );
    CHECK( aim_pick_cursor( 2, -10, false, false, 3 ) == 0 );
    // Home/End.
    CHECK( aim_pick_cursor( 2, 0, true, false, 4 ) == 0 );
    CHECK( aim_pick_cursor( 0, 0, false, true, 4 ) == 3 );
    // The list can shrink while the picker is open (a container filled up); the
    // stale cursor clamps onto the last usable destination instead of vanishing.
    CHECK( aim_pick_cursor( 5, 0, false, false, 2 ) == 1 );
    // Disabled destinations are excluded from `count`, so a click/Down cannot
    // park the highlight on a row Return would refuse.
    CHECK( aim_pick_cursor( 1, 1, false, false, 2 ) == 1 );
}

TEST_CASE( "aim keyboard cursor clamps at the list edges", "[aim][ui]" )
{
    CHECK( aim_clamp_cursor( -1, 1, 3 ) == 0 );
    CHECK( aim_clamp_cursor( 0, 1, 3 ) == 1 );
    CHECK( aim_clamp_cursor( 2, 1, 3 ) == 2 );
    CHECK( aim_clamp_cursor( 0, -1, 3 ) == 0 );
    CHECK( aim_clamp_cursor( 1, 10, 3 ) == 2 );
    CHECK( aim_clamp_cursor( 2, -10, 3 ) == 0 );
    CHECK( aim_clamp_cursor( 0, 1, 0 ) == -1 );
    CHECK( aim_clamp_cursor( 0, 0, -1 ) == -1 );
}

TEST_CASE( "aim nav keys are queued only while the panel is open", "[aim][ui]" )
{
    ui2::aim::reset_session();
    // Closed panel: the key belongs to the game / other UI.
    CHECK_FALSE( ui2::aim::handle_key( SDLK_DOWN, false ) );
    CHECK( ui2::aim::take_nav_request().is_empty() );

    ui2::aim::set_open( true );
    CHECK( ui2::aim::handle_key( SDLK_DOWN, false ) );
    CHECK( ui2::aim::handle_key( SDLK_DOWN, false ) );
    CHECK( ui2::aim::handle_key( SDLK_PAGEDOWN, false ) );
    // A focused text field owns the key, so no movement is queued for it.
    CHECK_FALSE( ui2::aim::handle_key( SDLK_DOWN, true ) );
    const ui2::aim::aim_nav_request nav = ui2::aim::take_nav_request();
    CHECK( nav.delta == 12 );
    CHECK_FALSE( nav.to_home );
    CHECK( ui2::aim::take_nav_request().is_empty() );

    CHECK( ui2::aim::handle_key( SDLK_HOME, false ) );
    CHECK( ui2::aim::take_nav_request().to_home );
    CHECK( ui2::aim::handle_key( SDLK_END, false ) );
    CHECK( ui2::aim::take_nav_request().to_end );
    CHECK_FALSE( ui2::aim::handle_key( 'i', false ) );

    ui2::aim::reset_session();
}

TEST_CASE( "aim row Return yields to focused widgets", "[aim][ui]" )
{
    // A focused action-strip button owns Return: it must not also run the row's
    // default "use" (the round-7 regression).
    CHECK_FALSE( aim_row_key_fallback_allowed( true, false, true ) );
    CHECK_FALSE( aim_row_key_fallback_allowed( true, false, false ) );
    // Another widget with navigation focus (search box, toolbar) also owns it.
    CHECK_FALSE( aim_row_key_fallback_allowed( false, false, true ) );
    // A focused row still gets the documented Return=use default.
    CHECK( aim_row_key_fallback_allowed( false, true, true ) );
    // Plain mouse usage has no navigation focus at all and keeps the default.
    CHECK( aim_row_key_fallback_allowed( false, false, false ) );
}

TEST_CASE( "aim release of the panel returns arrow keys to the game", "[aim][ui]" )
{
    ui2::aim::reset_session();
    ui2::aim::set_open( true );
    CHECK( ui2::aim::handle_key( SDLK_DOWN, false ) );
    CHECK_FALSE( ui2::aim::take_nav_request().is_empty() );

    // Closing through the shell (Esc) or the panel flag must immediately stop
    // claiming arrows, so the next key drives the avatar again.
    ui2::aim::set_open( false );
    for( const int key : { SDLK_UP, SDLK_DOWN, SDLK_LEFT, SDLK_RIGHT, SDLK_KP_8, SDLK_KP_2 } ) {
        CHECK_FALSE( ui2::aim::handle_key( key, false ) );
    }
    CHECK( ui2::aim::take_nav_request().is_empty() );

    ui2::aim::set_open( true );
    ui2::aim::toggle();
    CHECK_FALSE( ui2::aim::is_open() );
    CHECK_FALSE( ui2::aim::handle_key( SDLK_DOWN, false ) );
    CHECK( ui2::aim::take_nav_request().is_empty() );

    ui2::aim::reset_session();
}

TEST_CASE( "aim nav maps arrow and numpad keys to the same movement", "[aim][ui]" )
{
    using ui2::aim::aim_nav_action;
    // Physical aliases: arrows and the game's numpad movement keys.
    CHECK( ui2::aim::aim_nav_action_for_key( SDLK_DOWN ) == aim_nav_action::down );
    CHECK( ui2::aim::aim_nav_action_for_key( SDLK_KP_2 ) == aim_nav_action::down );
    CHECK( ui2::aim::aim_nav_action_for_key( SDLK_UP ) == aim_nav_action::up );
    CHECK( ui2::aim::aim_nav_action_for_key( SDLK_KP_8 ) == aim_nav_action::up );
    CHECK( ui2::aim::aim_nav_action_for_key( SDLK_PAGEDOWN ) == aim_nav_action::page_down );
    CHECK( ui2::aim::aim_nav_action_for_key( SDLK_KP_3 ) == aim_nav_action::page_down );
    CHECK( ui2::aim::aim_nav_action_for_key( SDLK_PAGEUP ) == aim_nav_action::page_up );
    CHECK( ui2::aim::aim_nav_action_for_key( SDLK_KP_9 ) == aim_nav_action::page_up );

    ui2::aim::reset_session();
    ui2::aim::set_open( true );
    CHECK( ui2::aim::handle_key( SDLK_DOWN, false ) );
    CHECK( ui2::aim::take_nav_request().delta == 1 );
    CHECK( ui2::aim::handle_key( SDLK_KP_2, false ) );
    CHECK( ui2::aim::take_nav_request().delta == 1 );
    CHECK( ui2::aim::handle_key( SDLK_UP, false ) );
    CHECK( ui2::aim::take_nav_request().delta == -1 );
    CHECK( ui2::aim::handle_key( SDLK_KP_8, false ) );
    CHECK( ui2::aim::take_nav_request().delta == -1 );
    CHECK( ui2::aim::handle_key( SDLK_KP_3, false ) );
    CHECK( ui2::aim::take_nav_request().delta == 10 );
    CHECK( ui2::aim::handle_key( SDLK_KP_9, false ) );
    CHECK( ui2::aim::take_nav_request().delta == -10 );
    ui2::aim::reset_session();
}

TEST_CASE( "ui2 shell hotkey opens and toggles the item panel", "[aim][ui]" )
{
    using ui2::shell::hotkey_action;
    using ui2::shell::hotkey_event;

    // Pure decision: a focused text field or an open popup owns the key first.
    CHECK( ui2::shell::shell_hotkey_action( { .sdl_key = 'i', .text_input = true },
                                            false, false ) == hotkey_action::none );
    CHECK( ui2::shell::shell_hotkey_action( { .sdl_key = 'i' }, true, false ) ==
           hotkey_action::none );

    // Auto-repeat and Ctrl/Alt chords are not shell shortcuts. Shift stays
    // accepted because SDL reports the shifted keysym 'I' in that case.
    CHECK( ui2::shell::shell_hotkey_action( { .sdl_key = 'i', .repeat = true },
                                            false, false ) == hotkey_action::none );
    CHECK( ui2::shell::shell_hotkey_action( { .sdl_key = 'i', .ctrl = true },
                                            false, false ) == hotkey_action::none );
    CHECK( ui2::shell::shell_hotkey_action( { .sdl_key = 'i', .alt = true },
                                            false, false ) == hotkey_action::none );
    CHECK( ui2::shell::shell_hotkey_action( { .sdl_key = 'I' }, false, false ) ==
           hotkey_action::open_aim );
    CHECK( ui2::shell::shell_hotkey_action( { .sdl_key = 'i' }, false, true ) ==
           hotkey_action::close_aim );
    CHECK( ui2::shell::shell_hotkey_action( { .sdl_key = 'd' }, false, false ) ==
           hotkey_action::none );

    ui2::shell::close_all();
    ui2::aim::reset_session();
    REQUIRE_FALSE( ui2::aim::is_open() );

    // A focused text field keeps the letter for the search box.
    CHECK_FALSE( ui2::shell::handle_hotkey( { .sdl_key = 'i', .text_input = true } ) );
    CHECK_FALSE( ui2::aim::is_open() );

    // Otherwise `i` must reopen the panel even though the modal overlay
    // captured the key before game::handle_action saw it.
    CHECK( ui2::shell::handle_hotkey( { .sdl_key = 'i' } ) );
    CHECK( ui2::aim::is_open() );

    // A second press toggles it closed instead of silently re-focusing it.
    CHECK( ui2::shell::handle_hotkey( { .sdl_key = 'i' } ) );
    CHECK_FALSE( ui2::aim::is_open() );

    // SDL reports the shifted keysym when CapsLock/shift is active; it still
    // means the inventory panel.
    CHECK( ui2::shell::handle_hotkey( { .sdl_key = 'I' } ) );
    CHECK( ui2::aim::is_open() );

    // A held key must not reopen/close the panel on every repeat pulse, and a
    // modified chord belongs to another binding.
    CHECK_FALSE( ui2::shell::handle_hotkey( { .sdl_key = 'i', .repeat = true } ) );
    CHECK( ui2::aim::is_open() );
    CHECK_FALSE( ui2::shell::handle_hotkey( { .sdl_key = 'i', .ctrl = true } ) );
    CHECK( ui2::aim::is_open() );
    CHECK_FALSE( ui2::shell::handle_hotkey( { .sdl_key = 'i', .alt = true } ) );
    CHECK( ui2::aim::is_open() );

    ui2::aim::reset_session();
    ui2::shell::close_all();
}

TEST_CASE( "ui2 shell escape closes exactly one layer per press", "[aim][ui]" )
{
    using ui2::shell::escape_action;
    using ui2::shell::escape_state;

    // Pure layering: the key goes to whoever owns it first.
    CHECK( ui2::shell::shell_escape_action( { .text_input = true, .panel_open = true } ) ==
           escape_action::none );
    CHECK( ui2::shell::shell_escape_action( { .popup_open = true, .panel_open = true } ) ==
           escape_action::none );
    CHECK( ui2::shell::shell_escape_action( { .item_active = true, .panel_open = true } ) ==
           escape_action::none );
    // A visible panel loses one layer; the bare overlay leaves in one step.
    CHECK( ui2::shell::shell_escape_action( { .panel_open = true } ) ==
           escape_action::close_panel );
    CHECK( ui2::shell::shell_escape_action( { .panel_open = false } ) ==
           escape_action::leave_overlay );
    // Standalone mode has no shell bar to fall back to.
    CHECK( ui2::shell::shell_escape_action( { .standalone = true, .panel_open = true } ) ==
           escape_action::leave_overlay );

    ui2::shell::close_all();
    ui2::aim::reset_session();
    ui2::shell::reset_session();

    // With the overlay open on a panel, Escape closes that panel and is
    // consumed; it no longer depends on a draw-time key read.
    ui2::shell::open( ui2::shell::panel::aim );
    REQUIRE( ui2::aim::is_open() );
    CHECK( ui2::shell::handle_escape( false ) );
    CHECK_FALSE( ui2::aim::is_open() );

    // Standalone aim: one Escape hides both the panel and the shell bar.
    ui2::shell::open( ui2::shell::panel::aim );
    ui2::shell::set_shell_bar_visible( false );
    CHECK( ui2::shell::handle_escape( false ) );
    CHECK_FALSE( ui2::aim::is_open() );
    CHECK( ui2::shell::is_shell_bar_visible() );

    // A focused text field keeps Escape; the panel stays open.
    ui2::shell::open( ui2::shell::panel::aim );
    CHECK_FALSE( ui2::shell::handle_escape( true ) );
    CHECK( ui2::aim::is_open() );

    ui2::aim::reset_session();
    ui2::shell::close_all();
    ui2::shell::reset_session();
}

TEST_CASE( "overlay keyboard ownership follows the open panel", "[overlay_kb]" )
{
    // r16 regression: Esc closed the AIM panel but the shell bar stayed up. The
    // old ownership rule keyed off overlay visibility alone, so arrow keys kept
    // routing to overlay_capture and the character never moved even though the
    // map was visible. Ownership must follow the modal panel, not the HUD.
    const bool was_open = cata_imgui::is_open();
    ui2::aim::reset_session();
    ui2::shell::close_all();
    ui2::shell::reset_session();
    if( cata_imgui::is_open() ) {
        cata_imgui::toggle();
    }
    REQUIRE_FALSE( cata_imgui::is_open() );

    // Bare shell bar: visible, no panel. Movement keys belong to the world.
    cata_imgui::toggle();
    REQUIRE( cata_imgui::is_open() );
    REQUIRE_FALSE( ui2::shell::any_open() );
    CHECK_FALSE( cata_imgui::want_capture_keyboard() );
    // Letters need SDL text input while the bare shell bar shows.
    CHECK( cata_imgui::want_text_input() );

    // Opening a panel makes the same overlay modal for the keyboard.
    ui2::shell::open( ui2::shell::panel::aim );
    REQUIRE( ui2::aim::is_open() );
    CHECK( cata_imgui::want_capture_keyboard() );
    CHECK_FALSE( cata_imgui::want_text_input() );

    // One Esc closes the panel but leaves the shell bar resident. The keyboard
    // must go back to the world on this exact transition.
    REQUIRE( ui2::shell::handle_escape( false ) );
    CHECK_FALSE( ui2::shell::any_open() );
    CHECK( cata_imgui::is_open() );
    CHECK_FALSE( cata_imgui::want_capture_keyboard() );
    CHECK( cata_imgui::want_text_input() );

    ui2::aim::reset_session();
    ui2::shell::close_all();
    ui2::shell::reset_session();
    if( cata_imgui::is_open() != was_open ) {
        cata_imgui::toggle();
    }
}

TEST_CASE( "letters keep reaching the world behind the shell bar", "[overlay_kb]" )
{
    // r16 second symptom: after Esc closed the panel, arrows moved but f/g/o
    // did nothing. A letter reaches the world through two gates: SDL text
    // input has to be active (want_text_input) so sdltiles turns
    // SDL_EVENT_TEXT_INPUT into an input_event, and the delivery boundary must
    // not drop that event (want_capture_keyboard false). The old
    // sync_text_input( !g_open ... ) failed the first gate: with the bare shell
    // bar g_open is true, so SDL text input stayed off and no letter event was
    // ever produced. This mirrors both production gates without opening a
    // window, which headless tests cannot do.
    const bool was_open = cata_imgui::is_open();
    ui2::aim::reset_session();
    ui2::shell::close_all();
    ui2::shell::reset_session();
    if( cata_imgui::is_open() ) {
        cata_imgui::toggle();
    }
    REQUIRE_FALSE( cata_imgui::is_open() );

    const auto letter_reaches_world = []() {
        const input_event letter( 'f', input_event_t::keyboard );
        const bool survives_delivery =
            !( cata_imgui::want_capture_keyboard() &&
               letter.type == input_event_t::keyboard );
        return cata_imgui::want_text_input() && survives_delivery;
    };

    // Map: text input on and nothing drops the letter.
    CHECK( letter_reaches_world() );

    // Bare shell bar after Esc: the exact r16 state. The letter must still
    // reach the world instead of being swallowed by the shell.
    cata_imgui::toggle();
    REQUIRE( cata_imgui::is_open() );
    REQUIRE_FALSE( ui2::shell::any_open() );
    CHECK( cata_imgui::want_text_input() );
    CHECK( letter_reaches_world() );

    // A deliberate panel owns letters while it is open.
    ui2::shell::open( ui2::shell::panel::aim );
    CHECK_FALSE( cata_imgui::want_text_input() );
    CHECK_FALSE( letter_reaches_world() );

    // Closing it hands the letters back.
    REQUIRE( ui2::shell::handle_escape( false ) );
    CHECK_FALSE( ui2::shell::any_open() );
    CHECK( cata_imgui::want_text_input() );
    CHECK( letter_reaches_world() );

    ui2::aim::reset_session();
    ui2::shell::close_all();
    ui2::shell::reset_session();
    if( cata_imgui::is_open() != was_open ) {
        cata_imgui::toggle();
    }
}

TEST_CASE( "bare shell leaves the map clickable", "[overlay_kb]" )
{
    // Third symptom of the same ownership split: arrows and letters worked, but
    // with only the shell bar visible sdltiles still asked want_capture_mouse()
    // and got true, so a map press was latched as ImGui-owned, its release was
    // dropped, and motion/wheel were swallowed. The contract is per window:
    // inside a panel/shell bar/search box -> UI, on the map -> world. A panel is
    // a window, not a full-screen modal.
    const bool was_open = cata_imgui::is_open();
    ui2::aim::reset_session();
    ui2::shell::close_all();
    ui2::shell::reset_session();
    if( cata_imgui::is_open() ) {
        cata_imgui::toggle();
    }
    REQUIRE_FALSE( cata_imgui::is_open() );

    // Drive the production predicate directly: a hidden overlay owns nothing.
    CHECK_FALSE( cata_imgui::want_capture_mouse( true ) );
    CHECK_FALSE( cata_imgui::want_capture_mouse( false ) );

    // Bare shell bar: the pointer over the map belongs to the world, while a
    // pointer inside any interactive window belongs to the UI.
    cata_imgui::toggle();
    REQUIRE( cata_imgui::is_open() );
    REQUIRE_FALSE( ui2::shell::any_open() );
    CHECK_FALSE( cata_imgui::want_capture_mouse( false ) );
    CHECK( cata_imgui::want_capture_mouse( true ) );

    // An open panel is a window, not a mask: the same map pointer is still a
    // world mouse, and only the panel's own rectangle belongs to the UI.
    ui2::shell::open( ui2::shell::panel::aim );
    REQUIRE( ui2::aim::is_open() );
    CHECK_FALSE( cata_imgui::want_capture_mouse( false ) );
    CHECK( cata_imgui::want_capture_mouse( true ) );

    // Event-level mirror of sdltiles: process_event() makes this one decision,
    // so a world-owned press latches GAME (release emitted) and MOVE/wheel pass.
    const auto press_release_reach_world = []( bool pointer_over_interactive ) {
        return !cata_imgui::want_capture_mouse( pointer_over_interactive );
    };
    const auto motion_reaches_world = press_release_reach_world;
    const auto wheel_reaches_world = press_release_reach_world;
    CHECK( press_release_reach_world( false ) );
    CHECK( motion_reaches_world( false ) );
    CHECK( wheel_reaches_world( false ) );
    CHECK_FALSE( press_release_reach_world( true ) );
    CHECK_FALSE( motion_reaches_world( true ) );
    CHECK_FALSE( wheel_reaches_world( true ) );

    ui2::aim::reset_session();
    ui2::shell::close_all();
    ui2::shell::reset_session();
    if( cata_imgui::is_open() != was_open ) {
        cata_imgui::toggle();
    }
}

TEST_CASE( "overlay wake click never becomes a world action", "[aim][ui][input]" )
{
    // A focused AIM button activated with Space (or clicked) queues a deferred
    // action. The SDL layer then fabricates one mouse wake event so the blocking
    // input wait ends. That event is not a player click: it used to be parsed
    // as SELECT, which could auto-move the avatar to the tile under the button.
    int world_actions = 0;
    const auto deliver = [&]( const input_event & ev, bool overlay_open, bool owns_mouse ) {
        if( ev.type == input_event_t::mouse &&
            cata_imgui::world_mouse_allowed( { .synthetic = ev.synthetic,
                                               .overlay_open = overlay_open,
                                               .overlay_owns_mouse = owns_mouse } ) ) {
            ++world_actions;
        }
    };

    const auto wake_click = []() {
        auto ev = input_event( MOUSE_BUTTON_LEFT, input_event_t::mouse );
        ev.synthetic = true;
        return ev;
    }();
    CHECK( wake_click.synthetic );

    // Panel open and owning the pointer: the wake event must not count.
    deliver( wake_click, true, true );
    CHECK( world_actions == 0 );
    // Even a stale wake event (the panel closed between queue and delivery) is
    // still not a click.
    deliver( wake_click, false, false );
    CHECK( world_actions == 0 );

    // Control: a real click after the panel closes still reaches the world.
    const auto real_click = input_event( MOUSE_BUTTON_LEFT, input_event_t::mouse );
    CHECK_FALSE( real_click.synthetic );
    deliver( real_click, false, false );
    CHECK( world_actions == 1 );

    // A real click while the overlay owns the pointer belongs to the panel.
    deliver( real_click, true, true );
    CHECK( world_actions == 1 );

    // Production states: an open AIM panel is modal and owns the pointer.
    const bool was_open = cata_imgui::is_open();
    ui2::shell::close_all();
    if( cata_imgui::is_open() ) {
        cata_imgui::toggle();
    }
    ui2::shell::open_standalone( ui2::shell::panel::aim );
    REQUIRE( ui2::aim::is_open() );
    REQUIRE( cata_imgui::is_open() );
    deliver( wake_click, cata_imgui::is_open(), true );
    CHECK( world_actions == 1 );
    CHECK_FALSE( cata_imgui::world_mouse_allowed(
                     { .synthetic = true, .overlay_open = true, .overlay_owns_mouse = true } ) );

    ui2::aim::reset_session();
    ui2::shell::close_all();
    ui2::shell::reset_session();
    if( cata_imgui::is_open() != was_open ) {
        cata_imgui::toggle();
    }
}

TEST_CASE( "handle_action drops a queued overlay wake click", "[aim][ui][input]" )
{
    // Integration check for the real wiring: drive game::handle_action() with
    // the exact event the platform layer fabricates for a deferred UI action.
    // Deleting the ownership check in handle_action must make this fail.
    // Headless tests have no tile context, so skip the animation redraw path.
    const auto no_animations = override_option( "ANIMATIONS", "false" );
    clear_avatar();
    const avatar_reset_guard reset_avatar;
    avatar &you = get_avatar();
    you.clear_destination();
    ui2::aim::reset_session();

    const bool was_open = cata_imgui::is_open();
    ui2::shell::close_all();
    if( cata_imgui::is_open() ) {
        cata_imgui::toggle();
    }
    ui2::shell::open_standalone( ui2::shell::panel::aim );
    REQUIRE( ui2::aim::is_open() );
    REQUIRE( cata_imgui::is_open() );

    // Headless tests have no terrain window. A dead avatar makes the SELECT
    // branch bail out before mapping coordinates, but only after the world
    // action counter has already counted the action: a clean observable.
    you.set_all_parts_hp_cur( 0 );
    REQUIRE( you.is_dead_state() );

    auto wake = input_event( MOUSE_BUTTON_LEFT, input_event_t::mouse );
    wake.synthetic = true;
    const int before = g->get_user_action_counter();
    inp_mngr.queue_input_event( wake );
    game_action_input_probe::handle_action( *g );
    CHECK( g->get_user_action_counter() == before );

    // Control: the same mouse event after the panel closes is a real world
    // action and increments the counter.
    ui2::shell::close_all();
    if( cata_imgui::is_open() ) {
        cata_imgui::toggle();
    }
    const int before_real = g->get_user_action_counter();
    inp_mngr.queue_input_event(
        input_event( MOUSE_BUTTON_LEFT, input_event_t::mouse ) );
    game_action_input_probe::handle_action( *g );
    CHECK( g->get_user_action_counter() == before_real + 1 );

    ui2::aim::reset_session();
    ui2::shell::reset_session();
    if( cata_imgui::is_open() != was_open ) {
        cata_imgui::toggle();
    }
}

// ---------------------------------------------------------------------------
// 0.3.2 stage 1: the selected row is anchored by the stack's member
// fingerprints, so a partial move or a slot shift keeps the row, while a
// different same-type stack sliding into the slot is never adopted.
// ---------------------------------------------------------------------------

namespace
{

auto contains_fingerprint( const std::vector<std::string> &members,
                           const std::string &fingerprint ) -> bool
{
    return std::ranges::find( members, fingerprint ) != members.end();
}

/// Snapshot index of the row that resolves to `target`, -1 when it has no row.
auto row_index_for_pointer( avatar &who, const aim_snapshot &snap, item *target ) -> int
{
    for( std::size_t i = 0; i < snap.rows.size(); ++i ) {
        if( aim_row_item( who, snap.rows[i] ) == target ) {
            return static_cast<int>( i );
        }
    }
    return -1;
}

/// Diagnostic label for `target` that is safe even when the action already
/// destroyed the instance: the type id is read only while the pointer is still
/// one of the character's items, otherwise only the address is printed. Reading
/// a destroyed instance would be UB in exactly the "row is missing" case this
/// label exists to explain.
auto safe_item_label( avatar &who, item *target ) -> std::string
{
    if( target == nullptr ) {
        return "<null>";
    }
    const location_inventory &inv = who.get_inv();
    for( int i = 0; i < static_cast<int>( inv.size() ); ++i ) {
        const std::vector<item *> &stack = inv.const_stack( i );
        if( std::ranges::find( stack, target ) != stack.end() ) {
            return target->typeId().str();
        }
    }
    const std::vector<item *> &worn = who.worn.as_vector();
    const std::vector<item *> wielded = who.wielded_items();
    if( std::ranges::find( worn, target ) != worn.end() ||
        std::ranges::find( wielded, target ) != wielded.end() ) {
        return target->typeId().str();
    }
    char address[32];
    std::snprintf( address, sizeof( address ), "%p", static_cast<const void *>( target ) );
    return std::string( "<not carried: " ) + address + ">";
}

/// Row index of `target`, required to exist. An anchor row compared against a
/// missing row would make `-1 == -1` pass without proving the anchor names
/// anything, so every "anchor is on this row" check resolves its row here.
auto present_row_index( avatar &who, const aim_snapshot &snap, item *target ) -> int
{
    const int row = row_index_for_pointer( who, snap, target );
    // INFO must be live for the REQUIRE below, so build it first; the label
    // avoids dereferencing a destroyed instance while still naming the target.
    INFO( "target row must exist: " << safe_item_label( who, target ) );
    REQUIRE( row >= 0 );
    return row;
}

} // namespace

TEST_CASE( "aim partial move keeps the row anchored when the front leaves",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();

    // One backpack stack of two knives: the front has the older birthday, the
    // second one becomes the front once the first is moved out.
    item *first = &you.i_add( item::spawn( "pockknife" ) );
    auto newer = item::spawn( "pockknife" );
    newer->set_birthday( calendar::turn + 1_hours );
    item *second = &you.i_add( std::move( newer ) );
    REQUIRE( first != nullptr );
    REQUIRE( second != nullptr );

    const aim_snapshot snap = build_aim_snapshot( you );
    const aim_row *row = find_row( snap, "pockknife" );
    REQUIRE( row != nullptr );
    REQUIRE( row->count == 2 );
    const aim_carried_selection selection = aim_carried_selection_from( you, snap, *row );
    REQUIRE( selection.members.size() == 2 );

    REQUIRE( aim_move_items( you, row->stack_index, row->type_id, 1,
                             tripoint_rel_ms::zero() ) == aim_move_result::started );
    finish_activity( you );

    const aim_snapshot after = build_aim_snapshot( you );
    const aim_row *remaining = find_row( after, "pockknife" );
    REQUIRE( remaining != nullptr );
    CHECK( remaining->count == 1 );
    // The moved-out front left; the remaining row now starts at the second item.
    CHECK( remaining->identity.fingerprint == aim_item_fingerprint( *second ) );
    // r16: the slot key itself must not change on a partial move.
    CHECK( aim_row_key( *remaining ) == selection.key );

    const aim_anchor_result anchored = aim_anchor_selection( you, after, { .selection = selection } );
    // Count changed (2 -> 1), so the structure moved: the same row is adopted
    // through the unique-member migration and its record is re-captured.
    CHECK( anchored.status == aim_anchor_status::migrated );
    REQUIRE( anchored.row >= 0 );
    CHECK( &after.rows[static_cast<std::size_t>( anchored.row )] == remaining );
    CHECK( anchored.selection.members.size() == 1 );
    CHECK( contains_fingerprint( anchored.selection.members, remaining->selection_fingerprint ) );
    ui2::aim::reset_session();
}

TEST_CASE( "aim selection follows the stack when an earlier stack disappears",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();

    // Two independent stacks of the same type (different instance vars), so the
    // target really moves from slot 1 to slot 0 when the earlier stack is gone.
    item *earlier = add_tagged_item( you, "pockknife", "earlier" );
    item *target = add_tagged_item( you, "pockknife", "target" );
    REQUIRE( earlier != nullptr );
    REQUIRE( target != nullptr );

    const aim_snapshot snap = build_aim_snapshot( you );
    const std::optional<aim_row> target_row = row_for_pointer( you, snap, target );
    REQUIRE( target_row );
    CHECK( target_row->stack_index == 1 );
    const aim_carried_selection selection = aim_carried_selection_from( you, snap, *target_row );
    const auto target_birthday = target->birthday();

    CHECK( you.inv_remove_item( earlier ) );
    const aim_snapshot after = build_aim_snapshot( you );

    const aim_anchor_result anchored = aim_anchor_selection( you, after, { .selection = selection } );
    CHECK( anchored.status == aim_anchor_status::migrated );
    REQUIRE( anchored.row >= 0 );
    const aim_row &moved = after.rows[static_cast<std::size_t>( anchored.row )];
    // The slot key really changed: this is the migration case, not a key hit.
    CHECK( aim_row_key( moved ) != selection.key );
    CHECK( anchored.selection.key == aim_row_key( moved ) );
    // The selection followed the target stack, not whatever took the slot.
    item *live = aim_row_item( you, moved );
    REQUIRE( live == target );
    CHECK( live->birthday() == target_birthday );
    ui2::aim::reset_session();
}

TEST_CASE( "aim selection does not adopt a same-type stack sliding into the slot",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();

    item *selected = add_tagged_item( you, "pockknife", "selected" );
    item *slider = add_tagged_item( you, "pockknife", "slider" );
    REQUIRE( selected != nullptr );
    REQUIRE( slider != nullptr );

    const aim_snapshot snap = build_aim_snapshot( you );
    const std::optional<aim_row> selected_row = row_for_pointer( you, snap, selected );
    REQUIRE( selected_row );
    CHECK( selected_row->stack_index == 0 );
    const aim_carried_selection selection = aim_carried_selection_from( you, snap, *selected_row );

    CHECK( you.inv_remove_item( selected ) );
    const aim_snapshot after = build_aim_snapshot( you );
    const std::optional<aim_row> slider_row = row_for_pointer( you, after, slider );
    REQUIRE( slider_row );
    // The old implementation re-validated on the key alone, which matches here.
    CHECK( slider_row->stack_index == 0 );
    CHECK( aim_row_key( *slider_row ) == selection.key );

    // With members, the key hit is not enough: the front is not one of the
    // selected stack's members, so the selection must clear instead of moving
    // onto the other stack.
    const aim_anchor_result anchored = aim_anchor_selection( you, after, { .selection = selection } );
    CHECK( anchored.status == aim_anchor_status::gone );
    CHECK( anchored.row == -1 );
    CHECK( anchored.selection.key.empty() );
    ui2::aim::reset_session();
}

TEST_CASE( "aim charge consumption keeps the row anchored", "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    you.stomach.empty();
    you.set_stored_kcal( 0 );
    you.set_thirst( 0 );
    // One bread stack only: a second same-type stack may be re-ordered by
    // restack after the charge is consumed, which is a slot move (migration),
    // not what this case is about.
    item *target = add_tagged_item( you, "bread", "target" );
    REQUIRE( target != nullptr );
    const int target_charges = target->charges;
    REQUIRE( target_charges > 0 );

    const aim_snapshot snap = build_aim_snapshot( you );
    const std::optional<aim_row> target_row = row_for_pointer( you, snap, target );
    REQUIRE( target_row );
    const aim_carried_selection selection = aim_carried_selection_from( you, snap, *target_row );

    REQUIRE( ui2::aim::queue_row_action( *target_row, ui2::aim::row_action::eat ) );
    REQUIRE( ui2::aim::take_deferred_action() );
    finish_activity( you );
    REQUIRE( target->charges == target_charges - 1 );

    const aim_snapshot after = build_aim_snapshot( you );
    const std::optional<aim_row> remaining = row_for_pointer( you, after, target );
    REQUIRE( remaining );
    // Charge count changed, so the structure drifted; the key still names the
    // row and its unique member migrates the selection back onto it.
    CHECK( aim_row_key( *remaining ) == selection.key );
    const aim_anchor_result anchored = aim_anchor_selection( you, after, { .selection = selection } );
    CHECK( anchored.status == aim_anchor_status::migrated );
    CHECK( contains_fingerprint( selection.members, remaining->selection_fingerprint ) );
    CHECK( remaining->count == target_charges - 1 );
    ui2::aim::reset_session();
}

TEST_CASE( "aim container fill/empty keeps the row anchored", "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    item *bottle = add_tagged_item( you, "bottle_plastic", "bottle" );
    REQUIRE( bottle != nullptr );
    REQUIRE( bottle->contents.empty() );

    const aim_snapshot snap = build_aim_snapshot( you );
    const std::optional<aim_row> empty_row = row_for_pointer( you, snap, bottle );
    REQUIRE( empty_row );
    const aim_carried_selection selection = aim_carried_selection_from( you, snap, *empty_row );

    // Fill it: the contents count changes, the stack identity must not.
    bottle->put_in( item::spawn( "water", calendar::start_of_cataclysm, 2 ) );
    REQUIRE_FALSE( bottle->contents.empty() );
    const aim_snapshot filled = build_aim_snapshot( you );
    const std::optional<aim_row> filled_row = row_for_pointer( you, filled, bottle );
    REQUIRE( filled_row );
    CHECK( aim_row_key( *filled_row ) == selection.key );
    CHECK( filled_row->selection_fingerprint == empty_row->selection_fingerprint );
    // Filling changed the full identity, so the structure drifted and the
    // unique member migrates the selection onto the same row.
    const aim_anchor_result filled_anchor = aim_anchor_selection( you, filled, { .selection = selection } );
    CHECK( filled_anchor.status == aim_anchor_status::migrated );

    // Empty it again: still the same row.
    bottle->contents.clear_items();
    REQUIRE( bottle->contents.empty() );
    const aim_snapshot emptied = build_aim_snapshot( you );
    const std::optional<aim_row> emptied_row = row_for_pointer( you, emptied, bottle );
    REQUIRE( emptied_row );
    CHECK( aim_row_key( *emptied_row ) == selection.key );
    // The panel carries the record forward from the filled step; emptying it is
    // another structural drift on the same unique row.
    const aim_anchor_result emptied_anchor =
        aim_anchor_selection( you, emptied, { .selection = filled_anchor.selection } );
    CHECK( emptied_anchor.status == aim_anchor_status::migrated );
    ui2::aim::reset_session();
}

TEST_CASE( "aim identical members keep the row without ambiguity", "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();

    // Two state-identical knives share one stack; the member list de-duplicates
    // them instead of reporting a fingerprint collision.
    item *first = &you.i_add( item::spawn( "pockknife" ) );
    item *second = &you.i_add( item::spawn( "pockknife" ) );
    REQUIRE( first != nullptr );
    REQUIRE( second != nullptr );
    REQUIRE( aim_item_fingerprint( *first ) == aim_item_fingerprint( *second ) );

    const aim_snapshot snap = build_aim_snapshot( you );
    const aim_row *row = find_row( snap, "pockknife" );
    REQUIRE( row != nullptr );
    REQUIRE( row->count == 2 );
    const aim_carried_selection selection = aim_carried_selection_from( you, snap, *row );
    CHECK( selection.members.size() == 2 );

    REQUIRE( aim_move_items( you, row->stack_index, row->type_id, 1,
                             tripoint_rel_ms::zero() ) == aim_move_result::started );
    finish_activity( you );

    const aim_snapshot after = build_aim_snapshot( you );
    const aim_row *remaining = find_row( after, "pockknife" );
    REQUIRE( remaining != nullptr );
    CHECK( remaining->count == 1 );
    const aim_anchor_result anchored = aim_anchor_selection( you, after, { .selection = selection } );
    CHECK( anchored.status == aim_anchor_status::migrated );
    CHECK( anchored.status != aim_anchor_status::ambiguous );
    CHECK( anchored.selection.members.size() == 1 );
    CHECK( contains_fingerprint( anchored.selection.members, remaining->selection_fingerprint ) );
    ui2::aim::reset_session();
}

TEST_CASE( "aim worn row keys stay instance based", "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();

    auto first_piece = item::spawn( "jeans" );
    first_piece->set_var( "aim_test_tag", "first" );
    item *first = first_piece.get();
    REQUIRE( first != nullptr );
    REQUIRE_FALSE( you.wear_item( std::move( first_piece ), false ) );
    auto second_piece = item::spawn( "jeans" );
    second_piece->set_var( "aim_test_tag", "second" );
    item *second = second_piece.get();
    REQUIRE( second != nullptr );
    REQUIRE_FALSE( you.wear_item( std::move( second_piece ), false ) );

    const aim_snapshot snap = build_aim_snapshot( you );
    const std::optional<aim_row> first_row = row_for_pointer( you, snap, first );
    const std::optional<aim_row> second_row = row_for_pointer( you, snap, second );
    REQUIRE( first_row );
    REQUIRE( second_row );
    REQUIRE( first_row->source == aim_row_source::worn );

    // Worn rows are one instance per slot, so the key keeps the fingerprint and
    // two same-type pieces never share it.
    CHECK( first_row->identity.fingerprint != second_row->identity.fingerprint );
    CHECK( aim_row_key( *first_row ).ends_with( first_row->identity.fingerprint ) );
    CHECK( aim_row_key( *second_row ).ends_with( second_row->identity.fingerprint ) );
    CHECK( aim_row_key( *first_row ) != aim_row_key( *second_row ) );

    // Backpack rows stay slot based: the key must not end with a fingerprint.
    item *carried = add_tagged_item( you, "jeans", "carried" );
    REQUIRE( carried != nullptr );
    const aim_snapshot with_backpack = build_aim_snapshot( you );
    const std::optional<aim_row> carried_row = row_for_pointer( you, with_backpack, carried );
    REQUIRE( carried_row );
    CHECK( carried_row->source == aim_row_source::backpack );
    CHECK( aim_row_key( *carried_row ).back() == '|' );
    CHECK_FALSE( aim_row_key( *carried_row ).ends_with( carried_row->identity.fingerprint ) );
    ui2::aim::reset_session();
}

TEST_CASE( "aim colliding anchor fingerprints clear instead of keeping the row",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();

    // Same type and birthday: an empty bottle and a bottle holding water. Their
    // anchor fingerprints drop contents, so both rows are legal but the two
    // member lists are identical; only the full identity tells them apart.
    auto empty_item = item::spawn( "bottle_plastic" );
    empty_item->set_birthday( calendar::turn );
    item *empty = &you.i_add( std::move( empty_item ) );
    auto filled_item = item::spawn( "bottle_plastic" );
    filled_item->set_birthday( calendar::turn );
    filled_item->put_in( item::spawn( "water", calendar::start_of_cataclysm, 2 ) );
    item *filled = &you.i_add( std::move( filled_item ) );
    REQUIRE( empty != nullptr );
    REQUIRE( filled != nullptr );

    const aim_snapshot snap = build_aim_snapshot( you );
    REQUIRE( snap.rows.size() == 2 );
    int empty_index = -1;
    int filled_index = -1;
    for( std::size_t i = 0; i < snap.rows.size(); ++i ) {
        if( aim_row_item( you, snap.rows[i] ) == empty ) {
            empty_index = static_cast<int>( i );
        } else if( aim_row_item( you, snap.rows[i] ) == filled ) {
            filled_index = static_cast<int>( i );
        }
    }
    REQUIRE( empty_index >= 0 );
    REQUIRE( filled_index >= 0 );
    // Select the earlier slot so removing it makes the other row slide into it.
    const int selected_index = snap.rows[static_cast<std::size_t>( empty_index )].stack_index <
                               snap.rows[static_cast<std::size_t>( filled_index )].stack_index ?
                               empty_index : filled_index;
    const int slider_index = selected_index == empty_index ? filled_index : empty_index;
    item *selected_item = selected_index == empty_index ? empty : filled;
    item *slider_item = selected_index == empty_index ? filled : empty;

    const aim_carried_selection selection =
        aim_carried_selection_from(
            you, snap, snap.rows[static_cast<std::size_t>( selected_index )] );
    const int selected_slot = snap.rows[static_cast<std::size_t>( selected_index )].stack_index;
    CHECK( snap.rows[static_cast<std::size_t>( empty_index )].selection_fingerprint ==
           snap.rows[static_cast<std::size_t>( filled_index )].selection_fingerprint );
    CHECK( snap.rows[static_cast<std::size_t>( empty_index )].identity.fingerprint !=
           snap.rows[static_cast<std::size_t>( filled_index )].identity.fingerprint );
    // Both rows are candidates: the anchor fingerprint cannot tell them apart.
    CHECK( selection.member_rows == 2 );

    ui2::aim::select_row( snap, selected_index );
    CHECK( ui2::aim::selected_index() == selected_index );

    CHECK( you.inv_remove_item( selected_item ) );
    const aim_snapshot after = build_aim_snapshot( you );
    REQUIRE( after.rows.size() == 1 );
    // The slider took the freed slot and carries the same key and anchor
    // fingerprint. Keeping the selection would silently retarget it, so the
    // anchor must clear instead.
    CHECK( after.rows.front().stack_index == selected_slot );
    CHECK( aim_row_key( after.rows.front() ) == selection.key );
    CHECK( after.rows.front().selection_fingerprint == selection.members.front() );
    CHECK( aim_row_item( you, after.rows.front() ) == slider_item );

    const aim_anchor_result anchored = aim_anchor_selection( you, after, { .selection = selection } );
    CHECK( anchored.status == aim_anchor_status::ambiguous );
    CHECK( anchored.row == -1 );
    CHECK( anchored.selection.key.empty() );

    // The panel clears the selection through the same path draw() uses.
    ui2::aim::revalidate_selection( after );
    CHECK( ui2::aim::selected_index() == -1 );
    CHECK( ui2::aim::selected_key().empty() );
    CHECK( ui2::aim::status_text().find( "指纹冲突" ) != std::string::npos );
    ui2::aim::reset_session();
}

TEST_CASE( "aim container action refuses a colliding row sliding into the slot",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();

    // Same type and birthday, different contents: the reduced anchor
    // fingerprints are identical, so only the full identity tells them apart.
    auto empty_item = item::spawn( "bottle_plastic" );
    empty_item->set_birthday( calendar::turn );
    item *empty = &you.i_add( std::move( empty_item ) );
    auto filled_item = item::spawn( "bottle_plastic" );
    filled_item->set_birthday( calendar::turn );
    filled_item->put_in( item::spawn( "water", calendar::start_of_cataclysm, 2 ) );
    item *collider = &you.i_add( std::move( filled_item ) );
    item *dest = add_tagged_item( you, "backpack", "dest" );
    REQUIRE( empty != nullptr );
    REQUIRE( collider != nullptr );
    REQUIRE( dest != nullptr );

    const aim_snapshot snap = build_aim_snapshot( you );
    int selected = -1;
    int collider_index = -1;
    for( std::size_t i = 0; i < snap.rows.size(); ++i ) {
        if( aim_row_item( you, snap.rows[i] ) == empty ) {
            selected = static_cast<int>( i );
        } else if( aim_row_item( you, snap.rows[i] ) == collider ) {
            collider_index = static_cast<int>( i );
        }
    }
    REQUIRE( selected >= 0 );
    REQUIRE( collider_index >= 0 );
    // The empty bottle is in the earlier slot, so moving it out makes the other
    // bottle slide into the freed slot with the same key and member fingerprint.
    REQUIRE( snap.rows[static_cast<std::size_t>( selected )].stack_index <
             snap.rows[static_cast<std::size_t>( collider_index )].stack_index );
    const std::string slot_key = aim_row_key( snap.rows[static_cast<std::size_t>( selected )] );
    REQUIRE( aim_carried_selection_from(
                 you, snap, snap.rows[static_cast<std::size_t>( selected )] ).member_rows == 2 );

    const std::optional<ui2::gear::container_target> target =
        find_container_target_for( you, dest );
    REQUIRE( target );

    ui2::aim::select_row( snap, selected );
    CHECK( ui2::aim::selected_index() == selected );
    // The real path: queue the row's "move into container" action and let the
    // panel apply it, which runs keep_selection_after_action.
    REQUIRE( ui2::aim::queue_container_action( snap.rows[static_cast<std::size_t>( selected )],
            target->key ) );
    REQUIRE( ui2::aim::take_deferred_action() );

    // The action did move the empty bottle out, and the collider really took its
    // slot: same key, same reduced fingerprint, a different instance.
    const aim_snapshot after = build_aim_snapshot( you );
    const std::optional<aim_row> slid = row_for_pointer( you, after, collider );
    REQUIRE( slid );
    CHECK( slid->stack_index == snap.rows[static_cast<std::size_t>( selected )].stack_index );
    CHECK( aim_row_key( *slid ) == slot_key );
    CHECK( slid->selection_fingerprint ==
           snap.rows[static_cast<std::size_t>( selected )].selection_fingerprint );

    // The panel must not adopt the row that slid in.
    CHECK( ui2::aim::selected_index() == -1 );
    CHECK( ui2::aim::selected_key().empty() );
    CHECK( ui2::aim::status_text().find( "已清除" ) != std::string::npos );
    ui2::aim::reset_session();
}

TEST_CASE( "aim drinking a bottle keeps the row after restack moves it under a colliding row",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    you.stomach.empty();
    you.set_stored_kcal( 0 );
    you.set_thirst( 200 );

    // Two plastic bottles with the same birthday: the reduced selection
    // fingerprint drops contents, so they collide. Their contents differ (one
    // clean-water charge vs two), so they are two stacks and the full
    // fingerprints still tell them apart.
    auto less_item = item::spawn( "bottle_plastic" );
    less_item->set_birthday( calendar::turn );
    less_item->put_in( item::spawn( "water_clean", calendar::start_of_cataclysm, 1 ) );
    item *less = &you.i_add( std::move( less_item ) );
    auto more_item = item::spawn( "bottle_plastic" );
    more_item->set_birthday( calendar::turn );
    more_item->put_in( item::spawn( "water_clean", calendar::start_of_cataclysm, 2 ) );
    item *more = &you.i_add( std::move( more_item ) );
    REQUIRE( less != nullptr );
    REQUIRE( more != nullptr );

    const aim_snapshot snap = build_aim_snapshot( you );
    REQUIRE( snap.rows.size() == 2 );
    const std::optional<aim_row> less_row = row_for_pointer( you, snap, less );
    const std::optional<aim_row> more_row = row_for_pointer( you, snap, more );
    REQUIRE( less_row );
    REQUIRE( more_row );
    REQUIRE( less_row->selection_fingerprint == more_row->selection_fingerprint );
    REQUIRE( less_row->identity.fingerprint != more_row->identity.fingerprint );

    const aim_carried_selection selection = aim_carried_selection_from( you, snap, *less_row );
    CHECK( selection.member_rows == 2 );
    int less_index = -1;
    for( std::size_t i = 0; i < snap.rows.size(); ++i ) {
        if( aim_row_item( you, snap.rows[i] ) == less ) {
            less_index = static_cast<int>( i );
        }
    }
    REQUIRE( less_index >= 0 );
    ui2::aim::select_row( snap, less_index );
    const std::string key_before = ui2::aim::selected_key();
    REQUIRE( key_before == aim_row_key( *less_row ) );

    // Drink the one-charge bottle empty. Every restack re-sorts the whole
    // inventory, and an empty bottle is a container-category row: it sorts
    // behind the food-category drink row, so the other bottle slides into the
    // freed slot and the selected row's key changes.
    REQUIRE( ui2::aim::queue_row_action( *less_row, ui2::aim::row_action::use ) );
    REQUIRE( ui2::aim::take_deferred_action() );
    finish_activity( you );
    REQUIRE( less->contents.empty() );
    REQUIRE_FALSE( more->contents.empty() );

    const aim_snapshot after = build_aim_snapshot( you );
    REQUIRE( after.rows.size() == 2 );
    const std::optional<aim_row> after_less = row_for_pointer( you, after, less );
    const std::optional<aim_row> after_more = row_for_pointer( you, after, more );
    REQUIRE( after_less );
    REQUIRE( after_more );
    // The slot really moved: the old key now names the other bottle, which is
    // exactly why a slot-only anchor lost the selected row.
    CHECK( key_before != aim_row_key( *after_less ) );
    CHECK( key_before == aim_row_key( *after_more ) );

    // Without the post-action fingerprint the same snapshot cannot name the row:
    // the key now points at the collider and both rows share the reduced shape.
    // The anchor reads a `changed` mutation with no result identity as "the
    // instance left the list", so it clears instead of adopting the collider.
    const std::string acted_identity = selection.member_identities.front();
    const aim_anchor_result per_frame =
        aim_anchor_selection( you, after, { .selection = selection } );
    CHECK( per_frame.status == aim_anchor_status::ambiguous );
    CHECK( per_frame.row == -1 );
    const aim_anchor_result without_result = aim_anchor_selection(
                                                you, after,
                                                { .selection = selection,
                                                  .mutations = { { .identity = acted_identity,
                                                                   .change = aim_member_change::changed } } } );
    CHECK( without_result.status == aim_anchor_status::gone );
    CHECK( without_result.row == -1 );

    // The post-action fingerprint names the emptied bottle, so the anchor keeps
    // it even though the collider took the freed slot and both rows still share
    // the reduced shape.
    const aim_anchor_result anchored = aim_anchor_selection(
                                           you, after,
                                           { .selection = selection,
                                             .mutations = { { .identity = acted_identity,
                                                              .result_identity = aim_item_fingerprint( *less ),
                                                              .change = aim_member_change::changed } } } );
    CHECK( anchored.status == aim_anchor_status::migrated );
    CHECK( anchored.row >= 0 );

    // The panel ran the same anchor while applying the action.
    CHECK( ui2::aim::selected_index() >= 0 );
    CHECK( ui2::aim::selected_key() == aim_row_key( *after_less ) );
    CHECK( ui2::aim::selected_key() != aim_row_key( *after_more ) );
    CHECK( ui2::aim::status_text().find( "已清除" ) == std::string::npos );
    ui2::aim::reset_session();
}

TEST_CASE( "aim whole-item consumption with a colliding row clears instead of reselecting",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    you.stomach.empty();
    you.set_stored_kcal( 0 );
    you.set_thirst( 0 );

    // Two bread stacks that the anchor cannot tell apart: the reduced fingerprint
    // drops the charge counts (1 vs 2), and `burnt` keeps the game from merging
    // them even though the fingerprint does not carry it.
    auto eaten_item = item::spawn( "bread" );
    eaten_item->charges = 1;
    item *eaten = &you.i_add( std::move( eaten_item ) );
    auto collider_item = item::spawn( "bread" );
    collider_item->charges = 2;
    collider_item->burnt = 1;
    item *collider = &you.i_add( std::move( collider_item ) );
    REQUIRE( eaten != nullptr );
    REQUIRE( collider != nullptr );

    const aim_snapshot snap = build_aim_snapshot( you );
    REQUIRE( snap.rows.size() == 2 );
    const std::optional<aim_row> eaten_row = row_for_pointer( you, snap, eaten );
    const std::optional<aim_row> collider_row = row_for_pointer( you, snap, collider );
    REQUIRE( eaten_row );
    REQUIRE( collider_row );
    CHECK( eaten_row->selection_fingerprint == collider_row->selection_fingerprint );
    CHECK( eaten_row->identity.fingerprint != collider_row->identity.fingerprint );
    const aim_carried_selection selection = aim_carried_selection_from( you, snap, *eaten_row );
    CHECK( selection.member_rows == 2 );
    const std::string collider_identity = collider_row->identity.fingerprint;

    int eaten_index = -1;
    for( std::size_t i = 0; i < snap.rows.size(); ++i ) {
        if( aim_row_item( you, snap.rows[i] ) == eaten ) {
            eaten_index = static_cast<int>( i );
        }
    }
    REQUIRE( eaten_index >= 0 );
    ui2::aim::select_row( snap, eaten_index );
    CHECK( ui2::aim::selected_index() == eaten_index );

    // Eat the one-charge stack away: consuming the last charge drops the whole
    // instance, so the row really disappears.
    REQUIRE( ui2::aim::queue_row_action( snap.rows[static_cast<std::size_t>( eaten_index )],
                                        ui2::aim::row_action::eat ) );
    REQUIRE( ui2::aim::take_deferred_action() );
    finish_activity( you );

    const aim_snapshot after = build_aim_snapshot( you );
    REQUIRE( after.rows.size() == 1 );
    CHECK( after.rows.front().identity.fingerprint == collider_identity );

    // The panel reports `use`/`eat` as an in-place change and, because the
    // instance is no longer carried, sends no post-action fingerprint. That
    // proves the whole instance left the list, so the row is gone: the remaining
    // collider shares the reduced shape but not the leftovers' full identities,
    // and a gone decision can never adopt it.
    const aim_anchor_result anchored =
        aim_anchor_selection( you, after,
                              { .selection = selection,
                                .mutations = { { .identity = selection.member_identities.front(),
                                                 .change = aim_member_change::changed } } } );
    CHECK( anchored.status == aim_anchor_status::gone );
    CHECK( anchored.row == -1 );

    // The panel ran the same anchor while applying the action.
    CHECK( ui2::aim::selected_index() == -1 );
    CHECK( ui2::aim::selected_key().empty() );
    CHECK( ui2::aim::status_text().find( "已清除" ) != std::string::npos );
    ui2::aim::reset_session();
}

TEST_CASE( "aim dropping the colliding row keeps the unchanged selection",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();

    auto empty_item = item::spawn( "bottle_plastic" );
    empty_item->set_birthday( calendar::turn );
    item *empty = &you.i_add( std::move( empty_item ) );
    auto filled_item = item::spawn( "bottle_plastic" );
    filled_item->set_birthday( calendar::turn );
    filled_item->put_in( item::spawn( "water", calendar::start_of_cataclysm, 2 ) );
    item *collider = &you.i_add( std::move( filled_item ) );
    REQUIRE( empty != nullptr );
    REQUIRE( collider != nullptr );

    const aim_snapshot snap = build_aim_snapshot( you );
    int selected = -1;
    for( std::size_t i = 0; i < snap.rows.size(); ++i ) {
        if( aim_row_item( you, snap.rows[i] ) == empty ) {
            selected = static_cast<int>( i );
        }
    }
    REQUIRE( selected >= 0 );
    REQUIRE( aim_carried_selection_from(
                 you, snap, snap.rows[static_cast<std::size_t>( selected )] ).member_rows == 2 );

    ui2::aim::select_row( snap, selected );
    const std::string key_before = ui2::aim::selected_key();
    REQUIRE_FALSE( key_before.empty() );

    // Remove the *other* collision row. The selected row's own front identity and
    // count did not change, so the dropped candidate count must not clear it.
    CHECK( you.inv_remove_item( collider ) );
    const aim_snapshot after = build_aim_snapshot( you );
    REQUIRE( after.rows.size() == 1 );
    CHECK( aim_row_key( after.rows.front() ) == key_before );

    ui2::aim::revalidate_selection( after );
    CHECK( ui2::aim::selected_index() == 0 );
    CHECK( ui2::aim::selected_key() == key_before );
    ui2::aim::reset_session();
}

TEST_CASE( "aim anchor refuses ambiguous candidates without guessing", "[aim][snapshot]" )
{
    clear_avatar();
    avatar &you = get_avatar();
    add_tagged_item( you, "pockknife", "one" );
    add_tagged_item( you, "pockknife", "two" );
    const aim_snapshot snap = build_aim_snapshot( you );
    REQUIRE( snap.rows.size() == 2 );

    // A stale key with two live rows whose fronts are recorded members: the
    // anchor cannot tell which stack was selected, so it must not pick one.
    aim_carried_selection selection;
    selection.key = "b|pockknife|99|";
    selection.source = aim_row_source::backpack;
    selection.type = itype_id( "pockknife" );
    selection.members = { snap.rows[0].selection_fingerprint,
                          snap.rows[1].selection_fingerprint };
    selection.member_rows = 2;

    const aim_anchor_result many = aim_anchor_selection( you, snap, { .selection = selection } );
    CHECK( many.status == aim_anchor_status::ambiguous );
    CHECK( many.row == -1 );
    CHECK( many.selection.key.empty() );

    // Zero live candidates is "gone", still without a guess.
    selection.members = { "no-such-member-fingerprint" };
    selection.member_rows = 0;
    const aim_anchor_result none = aim_anchor_selection( you, snap, { .selection = selection } );
    CHECK( none.status == aim_anchor_status::gone );
    CHECK( none.row == -1 );
    CHECK( none.selection.key.empty() );
}

TEST_CASE( "aim worn row anchoring follows contents changes", "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();

    auto bag_item = item::spawn( "backpack" );
    bag_item->set_var( "aim_test_tag", "worn_bag" );
    item *bag = bag_item.get();
    REQUIRE( bag != nullptr );
    REQUIRE_FALSE( you.wear_item( std::move( bag_item ), false ) );

    const aim_snapshot snap = build_aim_snapshot( you );
    const std::optional<aim_row> bag_row = row_for_pointer( you, snap, bag );
    REQUIRE( bag_row );
    REQUIRE( bag_row->source == aim_row_source::worn );
    const aim_carried_selection selection = aim_carried_selection_from( you, snap, *bag_row );

    // Filling a worn container changes the full identity (and so the worn key),
    // while the anchor fingerprint stays put: only the unique-member migration
    // can keep the row selected.
    bag->put_in( item::spawn( "water", calendar::start_of_cataclysm, 2 ) );
    const aim_snapshot after = build_aim_snapshot( you );
    const std::optional<aim_row> after_row = row_for_pointer( you, after, bag );
    REQUIRE( after_row );
    CHECK( aim_row_key( *after_row ) != selection.key );
    const aim_anchor_result anchored = aim_anchor_selection( you, after, { .selection = selection } );
    CHECK( anchored.status == aim_anchor_status::migrated );
    REQUIRE( anchored.row >= 0 );
    CHECK( aim_row_item( you, after.rows[static_cast<std::size_t>( anchored.row )] ) == bag );
    ui2::aim::reset_session();
}

namespace
{

auto aim_row_index_of( const aim_snapshot &snap, const std::string &type_id ) -> int
{
    for( std::size_t i = 0; i < snap.rows.size(); ++i ) {
        if( snap.rows[i].type_id.str() == type_id ) {
            return static_cast<int>( i );
        }
    }
    return -1;
}

/// True when every byte belongs to a complete UTF-8 sequence. A cut through a
/// multi-byte code point leaves a lone continuation byte or a truncated lead
/// behind, which this returns false for.
auto utf8_is_complete( const std::string &text ) -> bool
{
    std::size_t at = 0;
    while( at < text.size() ) {
        const auto lead = static_cast<unsigned char>( text[at] );
        const std::size_t length = lead < 0x80          ? 1
                                   : ( lead >> 5 ) == 0x6 ? 2
                                   : ( lead >> 4 ) == 0xe ? 3
                                   : ( lead >> 3 ) == 0x1e ? 4
                                                           : 0;
        if( length == 0 || at + length > text.size() ) {
            return false;
        }
        for( std::size_t offset = 1; offset < length; ++offset ) {
            if( ( static_cast<unsigned char>( text[at + offset] ) >> 6 ) != 0x2 ) {
                return false;
            }
        }
        at += length;
    }
    return true;
}

/// Throwaway ImGui context for tests that must run the real panel. There is no
/// renderer backend here, so the font atlas is built by hand: NewFrame would
/// otherwise dereference a null font. The context is destroyed and the caller's
/// context restored in the destructor, so a failing REQUIRE or a fatal signal
/// cannot leave the run pointed at a half-built context.
struct aim_imgui_test_context {
    ImGuiContext *previous = ImGui::GetCurrentContext();
    ImGuiContext *context = ImGui::CreateContext();
    unsigned char *font_pixels = nullptr;

    aim_imgui_test_context() {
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

    ~aim_imgui_test_context() {
        if( context != nullptr ) {
            ImGui::DestroyContext( context );
        }
        if( previous != nullptr ) {
            ImGui::SetCurrentContext( previous );
        }
    }

    aim_imgui_test_context( const aim_imgui_test_context & ) = delete;
    auto operator=( const aim_imgui_test_context & ) -> aim_imgui_test_context & = delete;

    auto valid() const -> bool {
        return context != nullptr && font_pixels != nullptr;
    }
};

} // namespace

// ---------------------------------------------------------------------------
// 0.3.2 stage 2: the checked batch is anchored by the stack's member
// fingerprints, exactly like the selected row, so a restack shift keeps the
// check while a colliding stack sliding into the freed slot is never adopted.
// ---------------------------------------------------------------------------

TEST_CASE( "aim batch checks survive a restack shift", "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();

    item *removed = add_tagged_item( you, "pockknife", "removed" );
    item *kept = add_tagged_item( you, "pockknife", "kept" );
    REQUIRE( removed != nullptr );
    REQUIRE( kept != nullptr );

    const aim_snapshot snap = build_aim_snapshot( you );
    const int kept_idx = row_index_for_pointer( you, snap, kept );
    REQUIRE( kept_idx >= 0 );
    // The checked stack is behind the one that will disappear, so restack really
    // shifts its slot: this is a migration, not a key hit.
    REQUIRE( snap.rows[static_cast<std::size_t>( kept_idx )].stack_index == 1 );
    REQUIRE( ui2::aim::toggle_checked_row( snap, kept_idx ) );
    REQUIRE( ui2::aim::checked_count() == 1 );
    const std::string key_before = ui2::aim::checked_keys().front();

    CHECK( you.inv_remove_item( removed ) );
    const aim_snapshot after = build_aim_snapshot( you );
    const int kept_after = row_index_for_pointer( you, after, kept );
    REQUIRE( kept_after >= 0 );
    CHECK( after.rows[static_cast<std::size_t>( kept_after )].stack_index == 0 );
    const std::string key_after = aim_row_key( after.rows[static_cast<std::size_t>( kept_after )] );
    CHECK( key_after != key_before );

    ui2::aim::revalidate_checks( after );
    // The check followed the stack to its new slot instead of being dropped.
    CHECK( ui2::aim::checked_count() == 1 );
    REQUIRE( ui2::aim::checked_keys().size() == 1 );
    CHECK( ui2::aim::checked_keys().front() == key_after );
    ui2::aim::reset_session();
}

TEST_CASE( "aim batch does not adopt a colliding stack", "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();

    // An empty and a filled bottle share the reduced selection fingerprint
    // (contents are dropped), so the second row is a real collision candidate
    // for the checked one, not just another stack of the same type.
    auto empty_item = item::spawn( "bottle_plastic" );
    empty_item->set_birthday( calendar::turn );
    item *empty = &you.i_add( std::move( empty_item ) );
    auto filled_item = item::spawn( "bottle_plastic" );
    filled_item->set_birthday( calendar::turn );
    filled_item->put_in( item::spawn( "water", calendar::start_of_cataclysm, 2 ) );
    item *collider = &you.i_add( std::move( filled_item ) );
    REQUIRE( empty != nullptr );
    REQUIRE( collider != nullptr );

    const aim_snapshot snap = build_aim_snapshot( you );
    const int checked_idx = row_index_for_pointer( you, snap, empty );
    REQUIRE( checked_idx >= 0 );
    CHECK( snap.rows[static_cast<std::size_t>( checked_idx )].stack_index == 0 );
    REQUIRE( ui2::aim::toggle_checked_row( snap, checked_idx ) );
    REQUIRE( ui2::aim::checked_count() == 1 );
    const std::string checked_key = ui2::aim::checked_keys().front();

    CHECK( you.inv_remove_item( empty ) );
    const aim_snapshot after = build_aim_snapshot( you );
    const int collider_idx = row_index_for_pointer( you, after, collider );
    REQUIRE( collider_idx >= 0 );
    // The collider slid into the freed slot and its reduced fingerprint matches
    // the checked member, so a key-only batch would keep it checked.
    CHECK( after.rows[static_cast<std::size_t>( collider_idx )].stack_index == 0 );
    CHECK( aim_row_key( after.rows[static_cast<std::size_t>( collider_idx )] ) == checked_key );

    ui2::aim::revalidate_checks( after );
    // Policy: the check is never cancelled because its identity stopped being
    // unique - that would silently shrink a batch the player already composed.
    // It stays; the batch planner is what skips it, out loud.
    CHECK( ui2::aim::checked_count() == 1 );
    CHECK( ui2::aim::status_text().find( "已取消" ) == std::string::npos );
    CHECK( ui2::aim::status_text().find( "指纹冲突" ) == std::string::npos );
    ui2::aim::reset_session();
}

TEST_CASE( "aim batch keeps checks across a filter change", "[aim][ui]" )
{
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    add_items( you, "bandages", 1 );
    add_items( you, "hammer", 1 );
    ui2::aim::set_open( true );

    const aim_snapshot snap = build_aim_snapshot( you );
    const int bandage_idx = aim_row_index_of( snap, "bandages" );
    const int hammer_idx = aim_row_index_of( snap, "hammer" );
    REQUIRE( bandage_idx >= 0 );
    REQUIRE( hammer_idx >= 0 );
    REQUIRE( ui2::aim::toggle_checked_row( snap, bandage_idx ) );
    REQUIRE( ui2::aim::toggle_checked_row( snap, hammer_idx ) );
    REQUIRE( ui2::aim::checked_count() == 2 );
    const std::vector<std::string> keys_before = ui2::aim::checked_keys();

    // Type into the real search box so the filter change runs through draw().
    ImGui::NewFrame();
    ui2::aim::draw();
    ImGui::EndFrame();
    ui2::aim::focus_search_for_test();
    for( int settle = 0; settle < 3; ++settle ) {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    }
    REQUIRE( io.WantTextInput );
    io.AddInputCharactersUTF8( "bandage" );
    ImGui::NewFrame();
    ui2::aim::draw();
    ImGui::EndFrame();

    REQUIRE( ui2::aim::search_keyword() == "bandage" );
    const aim_snapshot filtered = build_aim_snapshot( you );
    CHECK( aim_filter_rows( filtered, "", ui2::aim::search_keyword() ).rows.size() == 1 );
    // The hidden hammer row stays checked: a filter change never clears the batch.
    CHECK( ui2::aim::checked_count() == 2 );
    CHECK( ui2::aim::checked_keys() == keys_before );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

// ---------------------------------------------------------------------------
// 0.3.7: the checked batch gets the same post-action mutation evidence the
// selected row gets, and an action's success line survives the next frame's
// derived batch notice.
// ---------------------------------------------------------------------------

TEST_CASE( "aim batch keeps the check when an action consumes part of a colliding stack",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    you.stomach.empty();
    you.set_stored_kcal( 0 );
    you.set_thirst( 0 );

    // Two bread stacks whose reduced selection fingerprints collide (charges
    // dropped). `burnt` keeps the game from merging them and is not part of the
    // fingerprint, so only the charge counts tell the full identities apart.
    auto consumed_item = item::spawn( "bread" );
    consumed_item->charges = 3;
    item *consumed = &you.i_add( std::move( consumed_item ) );
    auto collider_item = item::spawn( "bread" );
    collider_item->charges = 1;
    collider_item->burnt = 1;
    item *collider = &you.i_add( std::move( collider_item ) );
    REQUIRE( consumed != nullptr );
    REQUIRE( collider != nullptr );

    const aim_snapshot snap = build_aim_snapshot( you );
    REQUIRE( snap.rows.size() == 2 );
    const std::optional<aim_row> consumed_row = row_for_pointer( you, snap, consumed );
    const std::optional<aim_row> collider_row = row_for_pointer( you, snap, collider );
    REQUIRE( consumed_row );
    REQUIRE( collider_row );
    CHECK( consumed_row->selection_fingerprint == collider_row->selection_fingerprint );
    CHECK( consumed_row->identity.fingerprint != collider_row->identity.fingerprint );

    const int consumed_index = row_index_for_pointer( you, snap, consumed );
    REQUIRE( consumed_index >= 0 );
    REQUIRE( ui2::aim::toggle_checked_row( snap, consumed_index ) );
    REQUIRE( ui2::aim::checked_count() == 1 );

    // Eat one charge out of the checked three-charge stack. The instance stays
    // in place with a new full identity, but the reduced shape still collides
    // with the neighbour and the collision count is unchanged.
    REQUIRE( ui2::aim::queue_row_action( *consumed_row, ui2::aim::row_action::eat ) );
    REQUIRE( ui2::aim::take_deferred_action() );
    finish_activity( you );
    REQUIRE( consumed->charges == 2 );
    CHECK( collider->charges == 1 );

    const aim_snapshot after = build_aim_snapshot( you );
    REQUIRE( after.rows.size() == 2 );
    const std::optional<aim_row> after_consumed = row_for_pointer( you, after, consumed );
    REQUIRE( after_consumed );
    // The old batch ran the per-frame rule alone: both rows still carry the
    // recorded reduced shape, so that rule cannot tell them apart and drops the
    // check. This is the behaviour this case pins.
    const aim_carried_selection per_frame_anchor =
        aim_carried_selection_from( you, snap, *consumed_row );
    const aim_anchor_result per_frame =
        aim_anchor_selection( you, after, { .selection = per_frame_anchor } );
    CHECK( per_frame.status == aim_anchor_status::ambiguous );
    CHECK( per_frame.row == -1 );

    // The panel answered the action with the member evidence, so the check
    // followed the consumed stack to its new identity instead of being dropped.
    ui2::aim::revalidate_checks( after );
    CHECK( ui2::aim::checked_count() == 1 );
    REQUIRE( ui2::aim::checked_keys().size() == 1 );
    CHECK( ui2::aim::checked_keys().front() == aim_row_key( *after_consumed ) );
    CHECK( ui2::aim::status_text().find( "冲突" ) == std::string::npos );
    ui2::aim::reset_session();
}

TEST_CASE( "aim batch keeps the check when a use rewrites the item's type",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();

    // n15 item 1: using a tool rewrites the instance's itype in place
    // (`smart_phone` -> `smart_phone_flashlight`, `flashlight` -> `flashlight_on`),
    // so the row's type and displayed name change while it is the same instance.
    // The reduced selection fingerprint drops charges, so the lone tool and the
    // three-tool stack are real collision candidates; their charge counts keep
    // the full fingerprints apart.
    auto lone_item = item::spawn( "flashlight" );
    lone_item->ammo_set( itype_id( "battery" ), 10 );
    item *lone = &you.i_add( std::move( lone_item ) );
    std::vector<item *> stack;
    for( int i = 0; i < 3; ++i ) {
        auto member = item::spawn( "flashlight" );
        member->ammo_set( itype_id( "battery" ), 9 );
        stack.push_back( &you.i_add( std::move( member ) ) );
    }
    REQUIRE( lone != nullptr );
    REQUIRE( std::ranges::all_of( stack, []( const item *member ) {
        return member != nullptr;
    } ) );

    const aim_snapshot snap = build_aim_snapshot( you );
    REQUIRE( snap.rows.size() == 2 );
    const std::optional<aim_row> lone_row = row_for_pointer( you, snap, lone );
    const std::optional<aim_row> stack_row = row_for_pointer( you, snap, stack.front() );
    REQUIRE( lone_row );
    REQUIRE( stack_row );
    REQUIRE( stack_row->count == 3 );
    CHECK( lone_row->selection_fingerprint == stack_row->selection_fingerprint );
    CHECK( lone_row->identity.fingerprint != stack_row->identity.fingerprint );

    const int lone_index = row_index_for_pointer( you, snap, lone );
    const int stack_index = row_index_for_pointer( you, snap, stack.front() );
    REQUIRE( lone_index >= 0 );
    REQUIRE( stack_index >= 0 );
    REQUIRE( ui2::aim::toggle_checked_row( snap, lone_index ) );
    REQUIRE( ui2::aim::toggle_checked_row( snap, stack_index ) );
    REQUIRE( ui2::aim::checked_count() == 2 );

    // The evidence the panel records before acting on the checked row.
    const aim_carried_selection acted = aim_carried_selection_from( you, snap, *stack_row );
    const std::string acted_identity = stack_row->identity.fingerprint;
    const std::string lone_key = aim_row_key( *lone_row );
    const std::string stack_key = aim_row_key( *stack_row );

    REQUIRE( ui2::aim::queue_row_action( *stack_row, ui2::aim::row_action::use ) );
    REQUIRE( ui2::aim::take_deferred_action() );

    // `use` really rewrote the same instance: new itype, new name, same object.
    REQUIRE( stack.front()->typeId().str() == "flashlight_on" );
    CHECK( stack.front()->tname() != lone->tname() );

    const aim_snapshot after = build_aim_snapshot( you );
    const std::optional<aim_row> after_stack = row_for_pointer( you, after, stack.front() );
    REQUIRE( after_stack );
    const std::string after_stack_key = aim_row_key( *after_stack );
    CHECK( after_stack_key != stack_key );

    // The rule the action path runs: the acted instance names its row through its
    // own post-action fingerprint. That fingerprint carries the new itype, so
    // filtering the search by the type recorded before the action cannot find it.
    const std::string new_identity = aim_item_fingerprint( *stack.front() );
    const std::vector<aim_member_mutation> mutations{
        { .identity = acted_identity, .result_identity = new_identity,
          .change = aim_member_change::changed } };
    const aim_anchor_result anchored =
        aim_anchor_selection( you, after, { .selection = acted, .mutations = mutations } );

    // The panel already ran that refresh: the transformed row keeps its check
    // under its new key, and the untouched check is still there.
    CHECK( ui2::aim::checked_count() == 2 );
    const std::vector<std::string> keys = ui2::aim::checked_keys();
    CHECK( std::ranges::find( keys, lone_key ) != keys.end() );
    CHECK( std::ranges::find( keys, after_stack_key ) != keys.end() );
    CHECK( ui2::aim::status_text().find( "冲突" ) == std::string::npos );

    CHECK( anchored.status == aim_anchor_status::migrated );
    REQUIRE( anchored.row >= 0 );
    CHECK( aim_row_key( after.rows[static_cast<std::size_t>( anchored.row )] ) == after_stack_key );

    // A later per-frame pass must keep the migrated check: the released type is
    // no longer part of its record.
    ui2::aim::revalidate_checks( after );
    CHECK( ui2::aim::checked_count() == 2 );

    // The batch summary still counts both rows and the submission carries both,
    // so the "检查 2 行 → 移动 2 行" invariant holds after the toggle.
    const aim_batch_plan plan = ui2::aim::plan_checked_batch( after, 1 );
    CHECK( static_cast<int>( plan.requests.size() ) == 2 );
    CHECK( plan.total == 2 );
    CHECK( plan.skipped() == 0 );
    ui2::aim::reset_session();
}

TEST_CASE( "aim batch keeps both checks when eating one charge shrinks the stack",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    you.stomach.empty();
    you.set_stored_kcal( 0 );
    you.set_thirst( 0 );

    // Same in-place rewrite as a drink: eating one charge rewrites the stack
    // (3 -> 2) and restack may move it, but it is still the same checked row.
    auto bread_item = item::spawn( "bread" );
    bread_item->charges = 3;
    item *bread = &you.i_add( std::move( bread_item ) );
    item *knife = add_tagged_item( you, "pockknife", "stable" );
    REQUIRE( bread != nullptr );
    REQUIRE( knife != nullptr );

    const aim_snapshot snap = build_aim_snapshot( you );
    const int bread_index = present_row_index( you, snap, bread );
    const int knife_index = present_row_index( you, snap, knife );
    REQUIRE( ui2::aim::toggle_checked_row( snap, bread_index ) );
    REQUIRE( ui2::aim::toggle_checked_row( snap, knife_index ) );
    REQUIRE( ui2::aim::checked_count() == 2 );

    const std::optional<aim_row> bread_row = row_for_pointer( you, snap, bread );
    REQUIRE( bread_row );
    REQUIRE( ui2::aim::queue_row_action( *bread_row, ui2::aim::row_action::eat ) );
    REQUIRE( ui2::aim::take_deferred_action() );
    finish_activity( you );
    REQUIRE( bread->charges == 2 );

    const aim_snapshot after = build_aim_snapshot( you );
    const std::optional<aim_row> after_bread = row_for_pointer( you, after, bread );
    REQUIRE( after_bread );
    CHECK( after_bread->count == 2 );

    // Both checks survive: the acted stack followed its new charge count, and a
    // shrinking stack is not an identity change of the row.
    CHECK( ui2::aim::checked_count() == 2 );
    CHECK( ui2::aim::status_text().find( "已取消" ) == std::string::npos );
    ui2::aim::reset_session();
}

TEST_CASE( "aim batch keeps a check whose identity is not unique", "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();

    // Two rows the fingerprint cannot tell apart: same type, birthday, damage and
    // charge count. Only `burnt` keeps the game from merging them, and it is not
    // in the fingerprint, so no action may guess which instance a row means.
    auto first_item = item::spawn( "bread" );
    first_item->charges = 1;
    item *first = &you.i_add( std::move( first_item ) );
    auto second_item = item::spawn( "bread" );
    second_item->charges = 1;
    second_item->burnt = 1;
    item *second = &you.i_add( std::move( second_item ) );
    REQUIRE( first != nullptr );
    REQUIRE( second != nullptr );

    const aim_snapshot snap = build_aim_snapshot( you );
    REQUIRE( snap.rows.size() == 2 );
    // The rows cannot be found through the pointer (`aim_row_item` refuses the
    // ambiguity on purpose), so name them by their inventory slot instead.
    const auto stack_slot = [&you]( const item *target ) {
        const location_inventory &inv = you.get_inv();
        for( int i = 0; i < static_cast<int>( inv.size() ); ++i ) {
            const std::vector<item *> &stack = inv.const_stack( i );
            if( std::ranges::find( stack, target ) != stack.end() ) {
                return i;
            }
        }
        return -1;
    };
    const auto row_for_slot = [&snap]( int slot ) -> const aim_row * {
        const auto found = std::ranges::find_if( snap.rows, [slot]( const aim_row &row ) {
            return row.source == aim_row_source::backpack && row.stack_index == slot;
        } );
        return found == snap.rows.end() ? nullptr : &*found;
    };
    const int first_slot = stack_slot( first );
    const int second_slot = stack_slot( second );
    REQUIRE( first_slot >= 0 );
    REQUIRE( second_slot >= 0 );
    REQUIRE( first_slot != second_slot );
    const aim_row *first_row = row_for_slot( first_slot );
    const aim_row *second_row = row_for_slot( second_slot );
    REQUIRE( first_row != nullptr );
    REQUIRE( second_row != nullptr );
    REQUIRE( first_row->identity.fingerprint == second_row->identity.fingerprint );
    REQUIRE( first_row->selection_fingerprint == second_row->selection_fingerprint );
    const int first_index = static_cast<int>( first_row - snap.rows.data() );
    const int second_index = static_cast<int>( second_row - snap.rows.data() );
    REQUIRE( ui2::aim::toggle_checked_row( snap, first_index ) );
    REQUIRE( ui2::aim::toggle_checked_row( snap, second_index ) );
    REQUIRE( ui2::aim::checked_count() == 2 );

    // The per-frame pass keeps both records: not being able to tell the rows
    // apart is not a reason to cancel what the player checked.
    ui2::aim::revalidate_checks( snap );
    CHECK( ui2::aim::checked_count() == 2 );
    CHECK( ui2::aim::status_text().find( "已取消" ) == std::string::npos );

    // Neither row can be pinned to one instance, so the batch has no request to
    // build - and must say so instead of moving something anyway.
    const aim_move_target &ground = aim_move_targets().front();
    aim_batch_plan plan = ui2::aim::plan_checked_batch( snap, 1 );
    CHECK( plan.requests.empty() );
    CHECK( plan.total == 0 );
    CHECK( plan.skipped_ambiguous == 2 );
    ui2::aim::queue_checked_batch( snap, 1, ground );
    CHECK( ui2::aim::checked_count() == 2 );
    CHECK( ui2::aim::status_text().find( "2 行因对象不唯一已跳过" ) != std::string::npos );
    CHECK( ui2::aim::status_text().find( "勾选保留" ) != std::string::npos );
    CHECK_FALSE( you.activity );

    // Mixed batch: the unique row still moves, the two ambiguous checks stay put
    // and the message carries both the submitted and the skipped counts.
    item *knife = add_tagged_item( you, "pockknife", "unique" );
    REQUIRE( knife != nullptr );
    const aim_snapshot mixed = build_aim_snapshot( you );
    REQUIRE( ui2::aim::toggle_checked_row(
                 mixed, present_row_index( you, mixed, knife ) ) );
    REQUIRE( ui2::aim::checked_count() == 3 );
    plan = ui2::aim::plan_checked_batch( mixed, 1 );
    CHECK( static_cast<int>( plan.requests.size() ) == 1 );
    CHECK( plan.total == 1 );
    CHECK( plan.skipped_ambiguous == 2 );
    ui2::aim::queue_checked_batch( mixed, 1, ground );
    const std::string submitted = ui2::aim::status_text();
    CHECK( submitted.find( "已提交：1 行 / 共 1 件" ) != std::string::npos );
    CHECK( submitted.find( "2 行因对象不唯一已跳过" ) != std::string::npos );
    REQUIRE( ui2::aim::take_deferred_action() );
    finish_activity( you );
    CHECK( count_avatar_items( you, "pockknife" ) == 0 );
    CHECK( count_avatar_items( you, "bread" ) == 2 );
    ui2::aim::reset_session();
}

TEST_CASE( "aim batch submit failure keeps the checks and the reason", "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();

    item *knife = add_tagged_item( you, "pockknife", "checked" );
    REQUIRE( knife != nullptr );
    const aim_snapshot snap = build_aim_snapshot( you );
    REQUIRE( ui2::aim::toggle_checked_row( snap, present_row_index( you, snap, knife ) ) );
    REQUIRE( ui2::aim::checked_count() == 1 );

    const aim_move_target &ground = aim_move_targets().front();
    const aim_batch_plan plan = ui2::aim::queue_checked_batch( snap, 1, ground );
    REQUIRE_FALSE( plan.empty() );
    REQUIRE( ui2::aim::has_deferred_action() );

    // The row disappears between submit and execution, so the action layer
    // rejects the whole batch. The check must survive (only a row that left the
    // list drops its own check) and the panel must say nothing moved and why.
    const auto removed = you.inv_remove_item( knife );
    REQUIRE( removed );
    REQUIRE( ui2::aim::take_deferred_action() );
    CHECK_FALSE( you.activity );
    CHECK( ui2::aim::checked_count() == 1 );
    const std::string status = ui2::aim::status_text();
    CHECK( status.find( "未移动" ) != std::string::npos );
    CHECK( status.find( "勾选保留" ) != std::string::npos );
    ui2::aim::reset_session();
}

TEST_CASE( "aim batch submit failure counts only the checks that stay",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();

    item *kept = add_tagged_item( you, "pockknife", "kept" );
    item *gone = add_tagged_item( you, "hammer", "gone" );
    REQUIRE( kept != nullptr );
    REQUIRE( gone != nullptr );
    const aim_snapshot snap = build_aim_snapshot( you );
    REQUIRE( ui2::aim::toggle_checked_row( snap, present_row_index( you, snap, kept ) ) );
    REQUIRE( ui2::aim::toggle_checked_row( snap, present_row_index( you, snap, gone ) ) );
    REQUIRE( ui2::aim::checked_count() == 2 );

    const aim_move_target &ground = aim_move_targets().front();
    const aim_batch_plan plan = ui2::aim::queue_checked_batch( snap, 1, ground );
    REQUIRE( static_cast<int>( plan.requests.size() ) == 2 );
    REQUIRE( ui2::aim::has_deferred_action() );

    // One checked row leaves the list between submit and execution, so the
    // action layer rejects the whole batch. The failure must count the checks
    // that really stay: the vanished record is about to be dropped, and saying
    // "2 行勾选保留" would promise a check the next frame removes.
    const auto removed = you.inv_remove_item( gone );
    REQUIRE( removed );
    REQUIRE( ui2::aim::take_deferred_action() );
    const std::string failed = ui2::aim::status_text();
    CHECK( failed.find( "未移动" ) != std::string::npos );
    CHECK( failed.find( "1 行勾选保留" ) != std::string::npos );

    // The next drawn frame re-validates the checks and posts the "left the list"
    // summary. That summary may queue behind the failure, never replace it in
    // the frame the player first reads it.
    ui2::aim::revalidate_checks( build_aim_snapshot( you ) );
    CHECK( ui2::aim::status_text().find( "未移动" ) != std::string::npos );
    CHECK( ui2::aim::checked_count() == 1 );
    ui2::aim::reset_session();
}

TEST_CASE( "aim batch counts a checked row that is not in the backpack",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();

    auto jeans_item = item::spawn( "jeans" );
    jeans_item->set_var( "aim_test_tag", "worn" );
    item *worn = jeans_item.get();
    REQUIRE( worn != nullptr );
    REQUIRE_FALSE( you.wear_item( std::move( jeans_item ), false ) );

    const aim_snapshot snap = build_aim_snapshot( you );
    const int worn_index = present_row_index( you, snap, worn );
    REQUIRE( snap.rows[static_cast<std::size_t>( worn_index )].source == aim_row_source::worn );
    REQUIRE( ui2::aim::toggle_checked_row( snap, worn_index ) );
    REQUIRE( ui2::aim::checked_count() == 1 );

    // A worn row cannot be moved to the map, but it is still a checked row: it
    // has to show up in the skipped count instead of disappearing silently.
    const aim_batch_plan plan = ui2::aim::plan_checked_batch( snap, 1 );
    CHECK( plan.requests.empty() );
    CHECK( plan.skipped() == 1 );
    CHECK( plan.skipped_unmovable == 1 );
    CHECK( item_move_skip_reason( you, *worn ) == item_move_skip::none );

    const aim_move_target &ground = aim_move_targets().front();
    ui2::aim::queue_checked_batch( snap, 1, ground );
    CHECK( ui2::aim::checked_count() == 1 );
    CHECK_FALSE( ui2::aim::has_deferred_action() );
    const std::string status = ui2::aim::status_text();
    CHECK( status.find( "1 行不在背包" ) != std::string::npos );
    CHECK( status.find( "已跳过" ) != std::string::npos );
    ui2::aim::reset_session();
}

TEST_CASE( "aim batch counts a checked liquid row instead of letting the activity drop it",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();

    item *water = &you.i_add( item::spawn( "water_clean", calendar::start_of_cataclysm, 2 ) );
    REQUIRE( water != nullptr );
    REQUIRE( water->made_of( LIQUID ) );
    // Keep the auto-needs pass out of the way: a thirsty avatar would drink the
    // water during do_turn, which is not the move path under test.
    you.set_thirst( 0 );
    const aim_snapshot snap = build_aim_snapshot( you );
    REQUIRE( ui2::aim::toggle_checked_row( snap, present_row_index( you, snap, water ) ) );
    REQUIRE( ui2::aim::checked_count() == 1 );

    // The move activity silently skips liquids. The batch must not hand it such
    // a row and then report a submission that moved nothing: count it as skipped.
    const aim_batch_plan plan = ui2::aim::plan_checked_batch( snap, 1 );
    CHECK( plan.requests.empty() );
    CHECK( plan.skipped() == 1 );
    CHECK( plan.skipped_liquid == 1 );
    CHECK( item_move_skip_reason( you, *water ) == item_move_skip::liquid );

    const aim_move_target &ground = aim_move_targets().front();
    ui2::aim::queue_checked_batch( snap, 1, ground );
    CHECK_FALSE( ui2::aim::has_deferred_action() );
    CHECK( count_avatar_items( you, "water_clean" ) == 1 );
    CHECK( ui2::aim::checked_count() == 1 );
    const std::string status = ui2::aim::status_text();
    CHECK( status.find( "1 行" ) != std::string::npos );
    CHECK( status.find( "液体" ) != std::string::npos );
    CHECK( status.find( "已跳过" ) != std::string::npos );

    // The execution-time skip this count stands for: the same row handed straight
    // to the move activity never arrives at the target tile. Finishing any
    // activity also leaks carried liquids at the player's own tile, so the check
    // is that the target tile - one step north - stays dry.
    const aim_move_target &north = aim_move_targets()[1];
    const std::optional<aim_row> water_row = row_for_pointer( you, snap, water );
    REQUIRE( water_row );
    REQUIRE( aim_move_items( you, water_row->stack_index, water_row->type_id, 1,
                             north.offset ) == aim_move_result::started );
    finish_activity( you );
    int target_water = 0;
    for( item *landed : get_map().i_at( you.bub_pos() + north.offset ) ) {
        if( landed != nullptr && landed->typeId().str() == "water_clean" ) {
            ++target_water;
        }
    }
    CHECK( target_water == 0 );
    ui2::aim::reset_session();
}

TEST_CASE( "aim batch counts a checked row owned by someone else",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    you.set_fac_id( "your_followers" );

    item *knife = add_tagged_item( you, "pockknife", "owned" );
    REQUIRE( knife != nullptr );
    knife->set_owner( faction_id( "old_guard" ) );
    REQUIRE( knife->get_owner() == faction_id( "old_guard" ) );

    const aim_snapshot snap = build_aim_snapshot( you );
    REQUIRE( ui2::aim::toggle_checked_row( snap, present_row_index( you, snap, knife ) ) );
    REQUIRE( ui2::aim::checked_count() == 1 );

    // The move activity also silently skips items it may not take. Same rule:
    // the batch skips the row up front and says how many it dropped.
    const aim_batch_plan plan = ui2::aim::plan_checked_batch( snap, 1 );
    CHECK( plan.requests.empty() );
    CHECK( plan.skipped() == 1 );
    CHECK( plan.skipped_owned == 1 );
    CHECK( item_move_skip_reason( you, *knife ) == item_move_skip::not_owned );

    const aim_move_target &ground = aim_move_targets().front();
    ui2::aim::queue_checked_batch( snap, 1, ground );
    CHECK_FALSE( ui2::aim::has_deferred_action() );
    CHECK( count_avatar_items( you, "pockknife" ) == 1 );
    CHECK( ui2::aim::checked_count() == 1 );
    const std::string status = ui2::aim::status_text();
    CHECK( status.find( "1 行" ) != std::string::npos );
    CHECK( status.find( "不属于你" ) != std::string::npos );
    CHECK( status.find( "已跳过" ) != std::string::npos );
    ui2::aim::reset_session();
}

TEST_CASE( "aim batch status keeps the action message", "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    you.stomach.empty();
    you.set_stored_kcal( 0 );
    you.set_thirst( 0 );

    // The checked stack is eaten whole, so the batch necessarily drops its check
    // and wants to report that. The report must not hide what just happened.
    auto eaten_item = item::spawn( "bread" );
    eaten_item->charges = 1;
    item *eaten = &you.i_add( std::move( eaten_item ) );
    auto collider_item = item::spawn( "bread" );
    collider_item->charges = 2;
    collider_item->burnt = 1;
    item *collider = &you.i_add( std::move( collider_item ) );
    REQUIRE( eaten != nullptr );
    REQUIRE( collider != nullptr );

    const aim_snapshot snap = build_aim_snapshot( you );
    REQUIRE( snap.rows.size() == 2 );
    const int eaten_index = row_index_for_pointer( you, snap, eaten );
    REQUIRE( eaten_index >= 0 );
    REQUIRE( ui2::aim::toggle_checked_row( snap, eaten_index ) );
    REQUIRE( ui2::aim::checked_count() == 1 );

    REQUIRE( ui2::aim::queue_row_action( snap.rows[static_cast<std::size_t>( eaten_index )],
                                        ui2::aim::row_action::eat ) );
    REQUIRE( ui2::aim::take_deferred_action() );
    // Bread is consumed in place: the immediate path has no activity to hold the
    // overlay, so the deferred notice is flushed by the drawn hold alone.
    CHECK_FALSE( you.activity );
    finish_activity( you );
    // The success line is the eat result (the immediate consume path, so the
    // panel says so) and stays the footer text for the first frame after the
    // action.
    const std::string success = ui2::aim::status_text();
    REQUIRE( ( success.find( "已食用" ) != std::string::npos ||
               success.find( "进食已开始" ) != std::string::npos ) );
    CHECK( ui2::aim::checked_count() == 0 );

    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ui2::aim::set_open( true );
    ImGui::NewFrame();
    ui2::aim::draw();
    ImGui::EndFrame();
    CHECK( ui2::aim::status_text() == success );

    // The hold is short: once it runs out the deferred batch notice is shown,
    // so the success line is protected, not permanently silencing the footer.
    // Draw until the footer changes instead of assuming the hold's frame count.
    int frames = 0;
    while( ui2::aim::status_text() == success && frames < status_flush_frame_budget ) {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
        ++frames;
    }
    CHECK( frames < status_flush_frame_budget );
    CHECK( ui2::aim::status_text().find( "勾选" ) != std::string::npos );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim batch notice survives the activity hold", "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();

    // A use that starts a real activity: the hand-crank charger is a TOOL whose
    // HAND_CRANK actor assigns ACT_HAND_CRANK while its rechargeable magazine is
    // not full.
    auto crank_item = item::spawn( "hand_crank_charger" );
    // Rechargeable magazine not full so HAND_CRANK assigns the activity; the
    // charge level itself does not matter because the test zeroes its moves.
    crank_item->ammo_set( itype_id( "battery" ), 99 );
    item *crank = &you.i_add( std::move( crank_item ) );
    item *checked = add_tagged_item( you, "rag", "checked" );
    REQUIRE( crank != nullptr );
    REQUIRE( checked != nullptr );

    const aim_snapshot snap = build_aim_snapshot( you );
    const int crank_index = row_index_for_pointer( you, snap, crank );
    const int checked_index = row_index_for_pointer( you, snap, checked );
    REQUIRE( crank_index >= 0 );
    REQUIRE( checked_index >= 0 );
    REQUIRE( ui2::aim::toggle_checked_row( snap, checked_index ) );
    REQUIRE( ui2::aim::checked_count() == 1 );

    // The checked stack leaves before the use runs, so the action's post-action
    // refresh has to report it. That notice lands behind the use success line,
    // which is exactly the state the activity completion path used to discard.
    auto removed = you.inv_remove_item( checked );
    REQUIRE( removed );

    REQUIRE( ui2::aim::queue_row_action( snap.rows[static_cast<std::size_t>( crank_index )],
                                        ui2::aim::row_action::use ) );
    REQUIRE( ui2::aim::take_deferred_action() );
    REQUIRE( you.activity );
    CHECK( ui2::aim::checked_count() == 0 );
    CHECK( ui2::aim::status_text().find( "使用已开始" ) != std::string::npos );

    // Skip the charge interval: a zero-move activity finishes on the next turn,
    // which is the same completion path poll_activity_hold waits for.
    you.activity->moves_left = 0;
    finish_activity( you );
    REQUIRE_FALSE( you.activity );
    REQUIRE( ui2::aim::poll_activity_hold() );
    const std::string completed = ui2::aim::status_text();
    REQUIRE( completed.find( "活动已完成" ) != std::string::npos );

    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ui2::aim::set_open( true );
    // Draw until the completion line changes: the batch summary it replaced must
    // still reach the player after the activity finished.
    int frames = 0;
    while( ui2::aim::status_text() == completed && frames < status_flush_frame_budget ) {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
        ++frames;
    }
    CHECK( frames < status_flush_frame_budget );
    CHECK( ui2::aim::status_text().find( "勾选" ) != std::string::npos );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim batch action on one checked row leaves the other check alone",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    you.stomach.empty();
    you.set_stored_kcal( 0 );
    you.set_thirst( 0 );

    auto consumed_item = item::spawn( "bread" );
    consumed_item->charges = 3;
    item *consumed = &you.i_add( std::move( consumed_item ) );
    auto collider_item = item::spawn( "bread" );
    collider_item->charges = 1;
    collider_item->burnt = 1;
    item *collider = &you.i_add( std::move( collider_item ) );
    item *knife = add_tagged_item( you, "pockknife", "other" );
    REQUIRE( consumed != nullptr );
    REQUIRE( collider != nullptr );
    REQUIRE( knife != nullptr );

    const aim_snapshot snap = build_aim_snapshot( you );
    REQUIRE( snap.rows.size() == 3 );
    const std::optional<aim_row> consumed_row = row_for_pointer( you, snap, consumed );
    const std::optional<aim_row> knife_row = row_for_pointer( you, snap, knife );
    REQUIRE( consumed_row );
    REQUIRE( knife_row );
    const int consumed_index = row_index_for_pointer( you, snap, consumed );
    const int knife_index = row_index_for_pointer( you, snap, knife );
    REQUIRE( consumed_index >= 0 );
    REQUIRE( knife_index >= 0 );

    // The acted check is deliberately the second one, so an implementation that
    // sends the action evidence to the wrong entry (or to slot 0) cannot pass.
    REQUIRE( ui2::aim::toggle_checked_row( snap, knife_index ) );
    REQUIRE( ui2::aim::toggle_checked_row( snap, consumed_index ) );
    REQUIRE( ui2::aim::checked_count() == 2 );
    const std::string knife_key = aim_row_key( *knife_row );
    const std::string consumed_key_before = aim_row_key( *consumed_row );
    REQUIRE( ui2::aim::checked_keys().size() == 2 );
    CHECK( ui2::aim::checked_keys()[0] == knife_key );
    CHECK( ui2::aim::checked_keys()[1] == consumed_key_before );

    REQUIRE( ui2::aim::queue_row_action( *consumed_row, ui2::aim::row_action::eat ) );
    REQUIRE( ui2::aim::take_deferred_action() );
    finish_activity( you );
    REQUIRE( consumed->charges == 2 );

    const aim_snapshot after = build_aim_snapshot( you );
    REQUIRE( after.rows.size() == 3 );
    const std::optional<aim_row> after_consumed = row_for_pointer( you, after, consumed );
    const std::optional<aim_row> after_knife = row_for_pointer( you, after, knife );
    REQUIRE( after_consumed );
    REQUIRE( after_knife );

    ui2::aim::revalidate_checks( after );
    CHECK( ui2::aim::checked_count() == 2 );
    const std::vector<aim_carried_selection> checks = ui2::aim::checked_anchors();
    REQUIRE( checks.size() == 2 );
    // Identity, not key strings: the acted check follows the bread instance that
    // lost a charge, and the unrelated check still names the knife. Resolve the
    // pointer rows first so two misses (-1 == -1) cannot pass.
    const int consumed_after = present_row_index( you, after, consumed );
    const int knife_after = present_row_index( you, after, knife );
    CHECK( anchored_row( you, after, checks[1] ) == consumed_after );
    CHECK( anchored_row( you, after, checks[0] ) == knife_after );
    CHECK( knife_after != consumed_after );
    ui2::aim::reset_session();
}

TEST_CASE( "aim batch evidence reaches the middle check of three", "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    you.stomach.empty();
    you.set_stored_kcal( 0 );
    you.set_thirst( 0 );

    // Three checked rows with the acted one in the middle: a dispatcher that
    // sends the action evidence to the first or last entry, or to a fixed slot,
    // cannot pass this case.
    item *first = add_tagged_item( you, "pockknife", "first" );
    auto consumed_item = item::spawn( "bread" );
    consumed_item->charges = 3;
    item *consumed = &you.i_add( std::move( consumed_item ) );
    item *last = add_tagged_item( you, "rag", "last" );
    // A colliding bread forces the per-frame rule to be ambiguous, so the middle
    // check can only survive through the action's member evidence.
    auto collider_item = item::spawn( "bread" );
    collider_item->charges = 1;
    collider_item->burnt = 1;
    item *collider = &you.i_add( std::move( collider_item ) );
    REQUIRE( first != nullptr );
    REQUIRE( consumed != nullptr );
    REQUIRE( last != nullptr );
    REQUIRE( collider != nullptr );

    const aim_snapshot snap = build_aim_snapshot( you );
    REQUIRE( snap.rows.size() == 4 );
    const std::optional<aim_row> consumed_row = row_for_pointer( you, snap, consumed );
    REQUIRE( consumed_row );
    const int consumed_index = row_index_for_pointer( you, snap, consumed );
    REQUIRE( consumed_index >= 0 );
    // The collision is the premise of this case: without it the per-frame rule
    // would keep the middle check on its own and the action evidence would go
    // untested. Charges/rot differ so the full identity still tells the two
    // stacks apart, while the reduced selection fingerprint deliberately matches.
    const std::optional<aim_row> collider_row = row_for_pointer( you, snap, collider );
    REQUIRE( collider_row );
    INFO( "collision premise: two bread stacks must share the selection fingerprint" );
    REQUIRE( collider_row->selection_fingerprint == consumed_row->selection_fingerprint );
    REQUIRE( collider_row->identity.fingerprint != consumed_row->identity.fingerprint );
    REQUIRE( row_index_for_pointer( you, snap, collider ) != consumed_index );

    REQUIRE( ui2::aim::toggle_checked_row(
                 snap, row_index_for_pointer( you, snap, first ) ) );
    REQUIRE( ui2::aim::toggle_checked_row( snap, consumed_index ) );
    REQUIRE( ui2::aim::toggle_checked_row(
                 snap, row_index_for_pointer( you, snap, last ) ) );
    REQUIRE( ui2::aim::checked_count() == 3 );

    REQUIRE( ui2::aim::queue_row_action( *consumed_row, ui2::aim::row_action::eat ) );
    REQUIRE( ui2::aim::take_deferred_action() );
    finish_activity( you );
    REQUIRE( consumed->charges == 2 );

    const aim_snapshot after = build_aim_snapshot( you );
    REQUIRE( after.rows.size() == 4 );
    ui2::aim::revalidate_checks( after );
    CHECK( ui2::aim::checked_count() == 3 );
    const std::vector<aim_carried_selection> checks = ui2::aim::checked_anchors();
    REQUIRE( checks.size() == 3 );
    const int first_after = present_row_index( you, after, first );
    const int consumed_after = present_row_index( you, after, consumed );
    const int last_after = present_row_index( you, after, last );
    CHECK( anchored_row( you, after, checks[0] ) == first_after );
    CHECK( anchored_row( you, after, checks[1] ) == consumed_after );
    CHECK( anchored_row( you, after, checks[2] ) == last_after );
    ui2::aim::reset_session();
}

TEST_CASE( "aim action on an unchecked row keeps the selection and every check",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    you.stomach.empty();
    you.set_stored_kcal( 0 );
    you.set_thirst( 0 );

    // Checked: a bread stack and a knife. Selected: a hammer. Acted on: the
    // unchecked one-charge bread that collides with the checked stack.
    auto checked_bread_item = item::spawn( "bread" );
    checked_bread_item->charges = 3;
    item *checked_bread = &you.i_add( std::move( checked_bread_item ) );
    auto acted_item = item::spawn( "bread" );
    acted_item->charges = 1;
    acted_item->burnt = 1;
    item *acted = &you.i_add( std::move( acted_item ) );
    item *knife = add_tagged_item( you, "pockknife", "other" );
    item *hammer = add_tagged_item( you, "hammer", "selected" );
    REQUIRE( checked_bread != nullptr );
    REQUIRE( acted != nullptr );
    REQUIRE( knife != nullptr );
    REQUIRE( hammer != nullptr );

    const aim_snapshot snap = build_aim_snapshot( you );
    REQUIRE( snap.rows.size() == 4 );
    const std::optional<aim_row> acted_row = row_for_pointer( you, snap, acted );
    const std::optional<aim_row> checked_row = row_for_pointer( you, snap, checked_bread );
    const std::optional<aim_row> hammer_row = row_for_pointer( you, snap, hammer );
    REQUIRE( acted_row );
    REQUIRE( checked_row );
    REQUIRE( hammer_row );
    const int acted_index = row_index_for_pointer( you, snap, acted );
    const int hammer_index = row_index_for_pointer( you, snap, hammer );
    REQUIRE( acted_index >= 0 );
    REQUIRE( hammer_index >= 0 );

    REQUIRE( ui2::aim::toggle_checked_row(
                 snap, row_index_for_pointer( you, snap, checked_bread ) ) );
    REQUIRE( ui2::aim::toggle_checked_row( snap, row_index_for_pointer( you, snap, knife ) ) );
    REQUIRE( ui2::aim::checked_count() == 2 );
    ui2::aim::select_row( snap, hammer_index );
    const std::string selected_before = ui2::aim::selected_key();
    REQUIRE( selected_before == aim_row_key( *hammer_row ) );

    // The acted row is neither selected nor checked, and eating it away drops a
    // colliding candidate for the checked bread. Neither may disturb the
    // unrelated selection or the two checks.
    REQUIRE( ui2::aim::queue_row_action( *acted_row, ui2::aim::row_action::eat ) );
    REQUIRE( ui2::aim::take_deferred_action() );
    finish_activity( you );

    const aim_snapshot after = build_aim_snapshot( you );
    REQUIRE( after.rows.size() == 3 );
    const std::optional<aim_row> after_hammer = row_for_pointer( you, after, hammer );
    const std::optional<aim_row> after_bread = row_for_pointer( you, after, checked_bread );
    const std::optional<aim_row> after_knife = row_for_pointer( you, after, knife );
    REQUIRE( after_hammer );
    REQUIRE( after_bread );
    REQUIRE( after_knife );

    // The action on another row left the selection record completely alone: it
    // still names the hammer with its pre-action key (a restack may move the
    // slot; the frame path then migrates it, below).
    CHECK( ui2::aim::selected_key() == selected_before );
    ui2::aim::revalidate_selection( after );
    ui2::aim::revalidate_checks( after );
    CHECK( ui2::aim::checked_count() == 2 );
    const std::vector<aim_carried_selection> checks = ui2::aim::checked_anchors();
    REQUIRE( checks.size() == 2 );
    // Both checks still name their own instance, resolved through the anchor
    // identity rule; neither moved onto the acted or selected row. The pointer
    // row is required first so a pair of misses cannot compare equal.
    const int bread_after = present_row_index( you, after, checked_bread );
    const int knife_after = present_row_index( you, after, knife );
    const int hammer_after = present_row_index( you, after, hammer );
    CHECK( anchored_row( you, after, checks[0] ) == bread_after );
    CHECK( anchored_row( you, after, checks[1] ) == knife_after );
    CHECK( anchored_row( you, after, checks[0] ) != hammer_after );
    CHECK( ui2::aim::selected_key() == aim_row_key( *after_hammer ) );
    CHECK( ui2::aim::status_text().find( "已清除" ) == std::string::npos );
    CHECK( ui2::aim::status_text().find( "冲突" ) == std::string::npos );
    ui2::aim::reset_session();
}

TEST_CASE( "aim selected and checked row consumed whole: refusal beats the same-frame batch notice",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    you.stomach.empty();
    you.set_stored_kcal( 0 );
    you.set_thirst( 0 );

    auto eaten_item = item::spawn( "bread" );
    eaten_item->charges = 1;
    item *eaten = &you.i_add( std::move( eaten_item ) );
    auto collider_item = item::spawn( "bread" );
    collider_item->charges = 2;
    collider_item->burnt = 1;
    item *collider = &you.i_add( std::move( collider_item ) );
    REQUIRE( eaten != nullptr );
    REQUIRE( collider != nullptr );

    const aim_snapshot snap = build_aim_snapshot( you );
    REQUIRE( snap.rows.size() == 2 );
    const int eaten_index = row_index_for_pointer( you, snap, eaten );
    REQUIRE( eaten_index >= 0 );
    const std::optional<aim_row> eaten_row = row_for_pointer( you, snap, eaten );
    REQUIRE( eaten_row );
    REQUIRE( ui2::aim::toggle_checked_row( snap, eaten_index ) );
    ui2::aim::select_row( snap, eaten_index );
    REQUIRE( ui2::aim::selected_key() == aim_row_key( *eaten_row ) );

    REQUIRE( ui2::aim::queue_row_action( *eaten_row, ui2::aim::row_action::eat ) );
    REQUIRE( ui2::aim::take_deferred_action() );
    finish_activity( you );

    const aim_snapshot after = build_aim_snapshot( you );
    REQUIRE( after.rows.size() == 1 );
    CHECK( ui2::aim::checked_count() == 0 );
    CHECK( ui2::aim::selected_key().empty() );

    // Documented priority: the identity refusal explains why the selected row is
    // gone, so it outranks both the eat success line and the same-frame batch
    // summary (that summary only reports a dropped check). The batch notice must
    // still follow once the refusal's hold runs out.
    const std::string refusal = ui2::aim::status_text();
    // The wording of the reason depends on the identity rule's branch (an
    // ambiguous collision or a vanished instance); assert the meaning both
    // share instead of pinning this case to one branch.
    CHECK( refusal.find( "已清除" ) != std::string::npos );
    CHECK( refusal.find( "勾选" ) == std::string::npos );
    CHECK( refusal.find( "已食用" ) == std::string::npos );
    CHECK( refusal.find( "进食已开始" ) == std::string::npos );

    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ui2::aim::set_open( true );
    // The refusal is held first; draw until the queued batch summary replaces
    // it, bounded by the flush budget instead of a magic frame count.
    int frames = 0;
    while( ui2::aim::status_text() == refusal && frames < status_flush_frame_budget ) {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
        ++frames;
    }
    CHECK( frames < status_flush_frame_budget );
    const std::string notice = ui2::aim::status_text();
    CHECK( notice.find( "勾选" ) != std::string::npos );
    CHECK( notice.find( "已清除选择" ) == std::string::npos );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim second action inside one hold window keeps both batch notices",
           "[aim][ui][gear]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    you.stomach.empty();
    you.set_stored_kcal( 0 );
    you.set_thirst( 0 );

    // First action eats this checked stack whole and drops its check.
    auto eaten_item = item::spawn( "bread" );
    eaten_item->charges = 1;
    item *eaten = &you.i_add( std::move( eaten_item ) );
    // Two more checks the test removes by hand after the first action, so the
    // second action drops two checks. Its summary therefore differs from the
    // first one's (conflict line vs batch line) and both must reach the footer.
    item *knife = add_tagged_item( you, "pockknife", "gone-later" );
    item *rag = add_tagged_item( you, "rag", "gone-later" );
    REQUIRE( eaten != nullptr );
    REQUIRE( knife != nullptr );
    REQUIRE( rag != nullptr );

    const aim_snapshot snap = build_aim_snapshot( you );
    REQUIRE( ui2::aim::toggle_checked_row( snap, present_row_index( you, snap, eaten ) ) );
    REQUIRE( ui2::aim::toggle_checked_row( snap, present_row_index( you, snap, knife ) ) );
    REQUIRE( ui2::aim::toggle_checked_row( snap, present_row_index( you, snap, rag ) ) );
    REQUIRE( ui2::aim::checked_count() == 3 );
    const std::optional<aim_row> eaten_row = row_for_pointer( you, snap, eaten );
    REQUIRE( eaten_row );

    REQUIRE( ui2::aim::queue_row_action( *eaten_row, ui2::aim::row_action::eat ) );
    REQUIRE( ui2::aim::take_deferred_action() );
    finish_activity( you );
    CHECK( ui2::aim::checked_count() == 2 );

    // No frame is drawn between the two actions: the second one runs inside the
    // first line's hold window, which is where the single notice slot used to
    // overwrite the first summary without a trace. The second action eats an
    // unchecked stack whole, so only the batch summary reports anything.
    const auto detached_knife = you.inv_remove_item( knife );
    const auto detached_rag = you.inv_remove_item( rag );
    REQUIRE( detached_knife );
    REQUIRE( detached_rag );
    auto snack_item = item::spawn( "bread" );
    snack_item->charges = 1;
    item *snack = &you.i_add( std::move( snack_item ) );
    REQUIRE( snack != nullptr );
    const aim_snapshot after = build_aim_snapshot( you );
    const std::optional<aim_row> snack_row = row_for_pointer( you, after, snack );
    REQUIRE( snack_row );
    REQUIRE( ui2::aim::queue_row_action( *snack_row, ui2::aim::row_action::eat ) );
    REQUIRE( ui2::aim::take_deferred_action() );
    finish_activity( you );
    CHECK( ui2::aim::checked_count() == 0 );

    // Policy: the summaries queue and each gets its own hold window, oldest
    // first, so the second action cannot silently swallow the first one's
    // report. The first action ate a checked stack whole, so that one check is
    // gone (it left the list); the second action drops the two checks the test
    // removed by hand. Both summaries must reach the footer.
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ui2::aim::set_open( true );
    std::vector<std::string> seen;
    for( int frame = 0; frame < status_flush_frame_budget; ++frame ) {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
        if( seen.empty() || seen.back() != ui2::aim::status_text() ) {
            seen.push_back( ui2::aim::status_text() );
        }
    }
    const auto first_notice = std::ranges::find_if( seen, []( const std::string &text ) {
        return text.find( "1 行物品已离开列表" ) != std::string::npos;
    } );
    const auto second_notice = std::ranges::find_if( seen, []( const std::string &text ) {
        return text.find( "批量勾选：2 行" ) != std::string::npos;
    } );
    REQUIRE( first_notice != seen.end() );
    REQUIRE( second_notice != seen.end() );
    CHECK( second_notice > first_notice );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim notice queue keeps the newest four and reports the dropped count",
           "[aim][ui]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ui2::aim::set_open( true );
    ui2::aim::hold_status_for_test( "held", { "notice-1", "notice-2", "notice-3",
                                              "notice-4", "notice-5" } );

    std::vector<std::string> seen;
    // Four queued notices each own one hold window, so pump for a bound derived
    // from the advertised hold length instead of assuming 30 frames per line.
    for( int frame = 0; frame < ui2::aim::status_hold_frames_for_test() * 8; ++frame ) {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
        if( seen.empty() || seen.back() != ui2::aim::status_text() ) {
            seen.push_back( ui2::aim::status_text() );
        }
    }

    // Five notices offered behind one line: the queue keeps the newest four and
    // counts the dropped oldest one instead of silently losing track of it.
    const auto notice_count = std::ranges::count_if( seen, []( const std::string &text ) {
        return text.starts_with( "notice-" );
    } );
    CHECK( notice_count == 4 );
    CHECK( std::ranges::find( seen, "notice-1" ) == seen.end() );
    for( int i = 2; i <= 4; ++i ) {
        CHECK( std::ranges::find( seen, "notice-" + std::to_string( i ) ) != seen.end() );
    }
    REQUIRE_FALSE( seen.empty() );
    // The omitted count rides on the last line shown, text included.
    CHECK( seen.back() == "notice-5（另有 1 条已省略）" );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim omitted count is reported once and not repeated on a later notice",
           "[aim][ui]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ui2::aim::set_open( true );
    ui2::aim::hold_status_for_test( "held", { "notice-1", "notice-2", "notice-3",
                                              "notice-4", "notice-5" } );

    std::vector<std::string> seen;
    const auto draw_frame = [&seen]() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
        if( seen.empty() || seen.back() != ui2::aim::status_text() ) {
            seen.push_back( ui2::aim::status_text() );
        }
    };
    const int hold_frames = ui2::aim::status_hold_frames_for_test();
    const auto pump_until = [&draw_frame, hold_frames]( const std::string &wanted, int windows ) {
        for( int frame = 0; frame < hold_frames * windows &&
             ui2::aim::status_text() != wanted; ++frame ) {
            draw_frame();
        }
    };

    // The dropped count is folded into the last queued line, which owns the
    // final window. Four notices behind one held line means four windows.
    const std::string last = "notice-5（另有 1 条已省略）";
    pump_until( last, 8 );
    REQUIRE( ui2::aim::status_text() == last );

    // A notice arriving inside that final window was not dropped; it must show
    // its own text without repeating the count already reported once.
    ui2::aim::post_status_notice_for_test( "late-notice" );
    draw_frame();
    CHECK( ui2::aim::status_text() == last );
    pump_until( "late-notice", 2 );
    CHECK( ui2::aim::status_text() == "late-notice" );
    CHECK( ui2::aim::status_text().find( "已省略" ) == std::string::npos );
    const auto suffixed = std::ranges::count_if( seen, []( const std::string &text ) {
        return text.find( "已省略" ) != std::string::npos;
    } );
    CHECK( suffixed == 1 );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim last queued notice keeps its window before a later notice",
           "[aim][ui]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ui2::aim::set_open( true );
    ui2::aim::hold_status_for_test( "held", { "only-notice" } );

    const std::string notice = "only-notice";
    int frames = 0;
    while( ui2::aim::status_text() != notice && frames < status_flush_frame_budget ) {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
        ++frames;
    }
    REQUIRE( ui2::aim::status_text() == notice );

    // A notice arriving right after the last queue entry became visible must
    // wait for that entry's window instead of replacing it on the next frame.
    ui2::aim::post_status_notice_for_test( "later-notice" );
    ImGui::NewFrame();
    ui2::aim::draw();
    ImGui::EndFrame();
    CHECK( ui2::aim::status_text() == notice );

    int waited = 0;
    while( ui2::aim::status_text() != "later-notice" && waited < status_flush_frame_budget ) {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
        ++waited;
    }
    CHECK( waited < status_flush_frame_budget );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim close and reset clear queued notices", "[aim][ui]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );

    const auto observe = []( int count ) {
        bool saw_queued = false;
        for( int frame = 0; frame < count; ++frame ) {
            ImGui::NewFrame();
            ui2::aim::draw();
            ImGui::EndFrame();
            saw_queued = saw_queued || ui2::aim::status_text().starts_with( "queued-" );
        }
        return saw_queued;
    };

    // Closing the panel drops the hold and every notice waiting behind it; a
    // reopened panel must not replay an action that happened before it closed.
    ui2::aim::set_open( true );
    ui2::aim::hold_status_for_test( "held", { "queued-a", "queued-b" } );
    ui2::aim::set_open( false );
    observe( 1 );
    ui2::aim::set_open( true );
    CHECK_FALSE( observe( status_flush_frame_budget ) );

    // reset_session() is the save/new-game path and gives the same guarantee.
    ui2::aim::hold_status_for_test( "held-again", { "queued-c", "queued-d" } );
    ui2::aim::reset_session();
    ui2::aim::set_open( true );
    CHECK_FALSE( observe( status_flush_frame_budget ) );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim omitted-count suffix stays inside the 900 px status line",
           "[aim][ui]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ui2::aim::set_open( true );
    // A long final notice plus the omitted-count suffix is the widest line the
    // footer can be asked to show; it must be truncated inside the panel, not
    // clipped mid-glyph at the 900 px edge.
    const std::string long_notice =
        "同型物品指纹冲突：大量行勾选无法唯一确定，已取消这些行的勾选；"
        "批量勾选：大量行物品已变化，已取消勾选；请重新选择后再试。"
        "选中行已被消耗或移动，背包顺序也已重新排列，请重新查看后再决定。"
        "物品已变化：选择已清除；请重新选择目标行后再执行动作。"
        "活动已完成，面板已恢复；背包列表也已按照新的顺序重新排列。";
    ui2::aim::hold_status_for_test( "held", { "notice-a", "notice-b", "notice-c",
                                              "notice-d", long_notice } );

    for( int frame = 0; frame < ui2::aim::status_hold_frames_for_test() * 8; ++frame ) {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    }
    // The final line must carry the omitted-count suffix. The suffix is
    // information, so the fitter keeps it whole and truncates only the notice
    // in front of it: the body still ends in the ellipsis, and the cut keeps
    // only whole leading code points.
    const std::string suffix = "（另有 1 条已省略）";
    const std::string full = long_notice + suffix;
    REQUIRE( ui2::aim::status_text() == full );
    const std::string shown = ui2::aim::status_shown_text();
    const std::string ellipsis = "…";
    REQUIRE( !shown.empty() );
    CHECK( shown.ends_with( suffix ) );
    CHECK( shown.size() < full.size() );
    const std::string body = shown.substr( 0, shown.size() - suffix.size() );
    REQUIRE( body.ends_with( ellipsis ) );
    const std::string kept = body.substr( 0, body.size() - ellipsis.size() );
    CHECK( full.starts_with( kept ) );

    const ui2::aim::aim_status_geometry status = ui2::aim::status_geometry();
    REQUIRE( status.valid );
    CHECK( status.panel.x1 - status.panel.x0 == Approx( 900.0f ).margin( 1.0f ) );
    REQUIRE_FALSE( aim_rect_is_empty( status.text ) );
    CHECK( status.text.x0 >= status.clip.x0 );
    CHECK( status.text.x1 <= status.clip.x1 );
    // The cut lands at the boundary: the whole fitted line, suffix included, is
    // no wider than the panel clip it is drawn inside.
    CHECK( ImGui::CalcTextSize( shown.c_str() ).x <= status.clip.x1 - status.clip.x0 );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim status line cut falls on a UTF-8 code point boundary",
           "[aim][ui]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ui2::aim::set_open( true );
    // Only three-byte code points here, so a byte-wise cut would leave a lone
    // continuation byte behind and the kept prefix would not be a multiple of
    // three bytes. The line is far wider than the 900 px panel.
    std::string long_notice;
    for( int i = 0; i < 100; ++i ) {
        long_notice += "物品";
    }
    ui2::aim::hold_status_for_test( long_notice, {} );

    // The panel settles its 900 px width on the first frames, so fit against the
    // same drawn frame the footer records its text from.
    for( int frame = 0; frame < 3; ++frame ) {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    }

    const std::string shown = ui2::aim::status_shown_text();
    const std::string ellipsis = "…";
    REQUIRE( !shown.empty() );
    CHECK( shown.size() < long_notice.size() );
    REQUIRE( shown.ends_with( ellipsis ) );
    // No half character: every byte is part of a whole UTF-8 sequence and the
    // kept body is a source prefix that ends between code points.
    CHECK( utf8_is_complete( shown ) );
    const std::string kept = shown.substr( 0, shown.size() - ellipsis.size() );
    CHECK( long_notice.starts_with( kept ) );
    CHECK( kept.size() % 3 == 0 );
    CHECK( kept.size() >= 3 );

    // The fitted line also stays inside the panel it is drawn in.
    const ui2::aim::aim_status_geometry status = ui2::aim::status_geometry();
    REQUIRE( status.valid );
    CHECK( status.text.x1 - status.text.x0 <= status.panel.x1 - status.panel.x0 );
    CHECK( status.text.x0 >= status.clip.x0 );
    CHECK( status.text.x1 <= status.clip.x1 );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim row hotkeys map E W T C D and Enter to one action each", "[aim][ui]" )
{
    using ui2::aim::row_hotkey;
    CHECK( ui2::aim::aim_row_hotkey_for_imgui_key( ImGuiKey_E ) == row_hotkey::eat );
    CHECK( ui2::aim::aim_row_hotkey_for_imgui_key( ImGuiKey_W ) == row_hotkey::wear );
    CHECK( ui2::aim::aim_row_hotkey_for_imgui_key( ImGuiKey_T ) == row_hotkey::takeoff );
    CHECK( ui2::aim::aim_row_hotkey_for_imgui_key( ImGuiKey_C ) == row_hotkey::container );
    CHECK( ui2::aim::aim_row_hotkey_for_imgui_key( ImGuiKey_D ) == row_hotkey::drop );
    CHECK( ui2::aim::aim_row_hotkey_for_imgui_key( ImGuiKey_Enter ) == row_hotkey::use );
    CHECK( ui2::aim::aim_row_hotkey_for_imgui_key( ImGuiKey_KeypadEnter ) == row_hotkey::use );
    CHECK( ui2::aim::aim_row_hotkey_for_imgui_key( ImGuiKey_Q ) == row_hotkey::none );

    // E/W/T/D are the player's DEFAULTMODE bindings, converted to the key this
    // panel polls; C and Enter are panel-local. An unbound action falls back to
    // the built-in default instead of becoming unreachable.
    CHECK( ui2::aim::aim_row_hotkey_key( row_hotkey::eat ) ==
           ui2::aim::aim_game_key_to_imgui_key(
               inp_mngr.get_first_char_for_action( "eat", "DEFAULTMODE" ) ) );
    CHECK( ui2::aim::aim_row_hotkey_key( row_hotkey::drop ) ==
           ui2::aim::aim_game_key_to_imgui_key(
               inp_mngr.get_first_char_for_action( "drop", "DEFAULTMODE" ) ) );
    CHECK( ui2::aim::aim_row_hotkey_key( row_hotkey::wear ) == ImGuiKey_W );
    CHECK( ui2::aim::aim_row_hotkey_key( row_hotkey::takeoff ) == ImGuiKey_T );
    CHECK( ui2::aim::aim_row_hotkey_key( row_hotkey::container ) == ImGuiKey_C );
    CHECK( ui2::aim::aim_row_hotkey_key( row_hotkey::use ) == ImGuiKey_Enter );
    CHECK( ui2::aim::aim_game_key_to_imgui_key( 'q' ) == ImGuiKey_Q );
    CHECK( ui2::aim::aim_game_key_to_imgui_key( '7' ) == ImGuiKey_7 );
    CHECK( ui2::aim::aim_game_key_to_imgui_key( 0x7f ) == ImGuiKey_None );

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    // clear_avatar() eats one debug ration; empty the stomach so the eat hotkey
    // is offered instead of refused as too full.
    you.stomach.empty();
    you.set_stored_kcal( 0 );
    you.set_thirst( 0 );
    REQUIRE_FALSE( you.wear_item( item::spawn( "backpack" ), false ) );
    REQUIRE( add_tagged_item( you, "bread", "food" ) != nullptr );
    REQUIRE( add_tagged_item( you, "flashlight", "tool" ) != nullptr );
    REQUIRE( add_tagged_item( you, "jeans", "wear" ) != nullptr );

    // One key, one row action: every hotkey runs through the same availability
    // record the strip buttons use, so a refusal would fail the CHECK here.
    const auto fire = [&]( const std::string &type_id, row_hotkey hotkey ) -> bool {
        ui2::aim::reset_session();
        ui2::aim::set_open( true );
        const aim_snapshot snap = build_aim_snapshot( you );
        const int idx = aim_row_index_of( snap, type_id );
        REQUIRE( idx >= 0 );
        ui2::aim::select_row( snap, idx );
        const bool accepted = ui2::aim::apply_row_hotkey( hotkey );
        CHECK( ui2::aim::last_hotkey_event().hotkey == hotkey );
        CHECK( ui2::aim::last_hotkey_event().accepted == accepted );
        return accepted;
    };

    CHECK( fire( "bread", row_hotkey::eat ) );
    CHECK( ui2::aim::has_deferred_action() );
    CHECK( fire( "jeans", row_hotkey::wear ) );
    CHECK( ui2::aim::has_deferred_action() );
    CHECK( fire( "backpack", row_hotkey::takeoff ) );
    CHECK( ui2::aim::has_deferred_action() );
    CHECK( fire( "bread", row_hotkey::container ) );
    // The picker needs a destination, so nothing is queued yet.
    CHECK_FALSE( ui2::aim::has_deferred_action() );
    CHECK( fire( "bread", row_hotkey::drop ) );
    // Drop only opens the confirmation; the drop itself waits for it.
    CHECK_FALSE( ui2::aim::has_deferred_action() );
    CHECK( fire( "flashlight", row_hotkey::use ) );
    CHECK( ui2::aim::has_deferred_action() );

    // The hint lists only actions the selected row can use. Bread is food: eat,
    // drop, container and use, but it is not armour and is not worn.
    ui2::aim::reset_session();
    ui2::aim::set_open( true );
    const aim_snapshot snap = build_aim_snapshot( you );
    ui2::aim::select_row( snap, aim_row_index_of( snap, "bread" ) );
    const std::string hint = ui2::aim::hotkey_hint( snap );
    CHECK( hint.find( "E 吃" ) != std::string::npos );
    CHECK( hint.find( "D 丢下" ) != std::string::npos );
    CHECK( hint.find( "C 放入容器" ) != std::string::npos );
    CHECK( hint.find( "Enter 使用" ) != std::string::npos );
    CHECK( hint.find( "W 穿" ) == std::string::npos );
    CHECK( hint.find( "T 脱" ) == std::string::npos );

    ui2::aim::reset_session();
}

TEST_CASE( "aim hotkey letters stay in the focused search box and do not fire", "[aim][ui]" )
{
    ImGuiContext *previous = ImGui::GetCurrentContext();
    ImGuiContext *ctx = ImGui::CreateContext();
    REQUIRE( ctx != nullptr );
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2( 1280.0f, 800.0f );
    io.DeltaTime = 1.0f / 60.0f;
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    unsigned char *pixels = nullptr;
    int atlas_w = 0;
    int atlas_h = 0;
    io.Fonts->GetTexDataAsRGBA32( &pixels, &atlas_w, &atlas_h );
    io.Fonts->SetTexID( static_cast<ImTextureID>( 1 ) );
    REQUIRE( pixels != nullptr );

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    you.stomach.empty();
    you.set_stored_kcal( 0 );
    you.set_thirst( 0 );
    REQUIRE( add_tagged_item( you, "bread", "food" ) != nullptr );
    REQUIRE( add_tagged_item( you, "flashlight", "tool" ) != nullptr );
    ui2::aim::set_open( true );
    const aim_snapshot snap = build_aim_snapshot( you );
    const int bread_index = aim_row_index_of( snap, "bread" );
    REQUIRE( bread_index >= 0 );
    ui2::aim::select_row( snap, bread_index );

    // Frame 1 gives the panel keyboard focus; the search request lands on the
    // next navigation pass, and WantTextInput follows one frame later.
    ImGui::NewFrame();
    ui2::aim::draw();
    ImGui::EndFrame();
    ui2::aim::focus_search_for_test();
    for( int settle = 0; settle < 3; ++settle ) {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    }
    REQUIRE( io.WantTextInput );

    // 'e' while the search box is focused: the character enters the filter,
    // nothing is queued and no hotkey is recorded.
    io.AddKeyEvent( ImGuiKey_E, true );
    io.AddInputCharactersUTF8( "e" );
    ImGui::NewFrame();
    ui2::aim::draw();
    ImGui::EndFrame();
    io.AddKeyEvent( ImGuiKey_E, false );

    CHECK( ui2::aim::search_keyword() == "e" );
    const aim_snapshot after = build_aim_snapshot( you );
    const aim_filter_view filtered = aim_filter_rows( after, "", ui2::aim::search_keyword() );
    CHECK( filtered.filtering );
    CHECK( filtered.rows.size() == 1 );
    CHECK( ui2::aim::last_hotkey_event().hotkey == ui2::aim::row_hotkey::none );
    CHECK_FALSE( ui2::aim::has_deferred_action() );
    // The documented guard is false while the box is active.
    CHECK_FALSE( ui2::aim::aim_hotkey_allowed( {
        .panel_open = true,
        .window_focused = true,
        .popup_open = false,
        .row_selected = true,
        .any_item_active = true,
        .text_input_wanted = true,
        .control_down = false,
    } ) );

    // Control: drop the text focus, put the ring on the row, and the same key
    // reaches that row (letters act on the ring row, not the selection).
    ui2::aim::clear_search_focus_for_test();
    ImGui::NewFrame();
    ui2::aim::draw();
    ImGui::EndFrame();

    ImGuiWindow *list = nullptr;
    for( ImGuiWindow *window : ImGui::GetCurrentContext()->Windows ) {
        if( window->ParentWindow != nullptr &&
            std::string( window->Name ).find( "aim_list" ) != std::string::npos ) {
            list = window;
            break;
        }
    }
    REQUIRE( list != nullptr );
    char row_label[32];
    std::snprintf( row_label, sizeof( row_label ), "##aim_row%d", bread_index );
    const ImGuiID row_id = ImHashStr( row_label, 0, list->ID );
    REQUIRE( row_id != 0 );
    ImGui::SetFocusID( row_id, list );
    ImGui::SetNavCursorVisible( true );
    ImGui::NewFrame();
    ui2::aim::draw();
    ImGui::EndFrame();
    REQUIRE( ImGui::GetCurrentContext()->NavId == row_id );

    io.AddKeyEvent( ImGuiKey_E, true );
    ImGui::NewFrame();
    ui2::aim::draw();
    ImGui::EndFrame();
    io.AddKeyEvent( ImGuiKey_E, false );

    CHECK( ui2::aim::last_hotkey_event().hotkey == ui2::aim::row_hotkey::eat );
    CHECK( ui2::aim::last_hotkey_event().accepted );
    CHECK( ui2::aim::has_deferred_action() );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
    ImGui::DestroyContext( ctx );
    if( previous != nullptr ) {
        ImGui::SetCurrentContext( previous );
    }
}

TEST_CASE( "aim hotkey refusal reports the button reason and keeps the item",
           "[aim][ui]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    ui2::aim::set_open( true );
    avatar &you = get_avatar();
    item *bottle = add_tagged_item( you, "bottle_plastic", "empty_bottle" );
    REQUIRE( bottle != nullptr );
    const aim_snapshot snap = build_aim_snapshot( you );
    const int idx = aim_row_index_of( snap, "bottle_plastic" );
    REQUIRE( idx >= 0 );
    ui2::aim::select_row( snap, idx );

    // An empty bottle is not food: E must say why instead of doing nothing.
    CHECK_FALSE( ui2::aim::apply_row_hotkey( ui2::aim::row_hotkey::eat ) );
    CHECK( ui2::aim::last_hotkey_event().hotkey == ui2::aim::row_hotkey::eat );
    CHECK_FALSE( ui2::aim::last_hotkey_event().accepted );
    CHECK( ui2::aim::status_text().find( "不可食用" ) != std::string::npos );
    CHECK_FALSE( ui2::aim::has_deferred_action() );

    // The hint never advertises the refused key, but drop still works.
    const std::string hint = ui2::aim::hotkey_hint( snap );
    CHECK( hint.find( "E 吃" ) == std::string::npos );
    CHECK( hint.find( "D 丢下" ) != std::string::npos );
    CHECK( count_avatar_items( you, "bottle_plastic" ) == 1 );

    ui2::aim::reset_session();
}

TEST_CASE( "aim five identical refusals fold into one line with an omitted count",
           "[aim][ui]" )
{
    // n15: five row-level E refusals on a non-food row collapsed into one line
    // with no trace of the other four. The footer has room for one notice, so
    // the copies must be named in an omitted count instead of silently lost.
    clear_avatar();
    ui2::aim::reset_session();
    ui2::aim::set_open( true );
    avatar &you = get_avatar();
    REQUIRE( add_tagged_item( you, "bottle_plastic", "empty_bottle" ) != nullptr );
    const aim_snapshot snap = build_aim_snapshot( you );
    const int idx = aim_row_index_of( snap, "bottle_plastic" );
    REQUIRE( idx >= 0 );
    ui2::aim::select_row( snap, idx );

    for( int press = 0; press < 5; ++press ) {
        CHECK_FALSE( ui2::aim::apply_row_hotkey( ui2::aim::row_hotkey::eat ) );
    }
    CHECK( ui2::aim::status_text() == "不可食用或现在不能吃（另有 4 条已省略）" );
    CHECK( count_avatar_items( you, "bottle_plastic" ) == 1 );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim a different refusal ends the omitted-count run", "[aim][ui]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    ui2::aim::set_open( true );
    avatar &you = get_avatar();
    REQUIRE( add_tagged_item( you, "bottle_plastic", "empty_bottle" ) != nullptr );
    const aim_snapshot snap = build_aim_snapshot( you );
    const int idx = aim_row_index_of( snap, "bottle_plastic" );
    REQUIRE( idx >= 0 );
    ui2::aim::select_row( snap, idx );

    for( int press = 0; press < 5; ++press ) {
        REQUIRE_FALSE( ui2::aim::apply_row_hotkey( ui2::aim::row_hotkey::eat ) );
    }
    REQUIRE( ui2::aim::status_text().find( "另有 4 条已省略" ) != std::string::npos );

    // A different refusal replaces the line, and the count goes with the text it
    // counted instead of riding on the new notice.
    CHECK_FALSE( ui2::aim::apply_row_hotkey( ui2::aim::row_hotkey::takeoff ) );
    CHECK( ui2::aim::status_text() == "未穿戴" );
    CHECK( ui2::aim::status_text().find( "已省略" ) == std::string::npos );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim one refusal carries no omitted-count suffix", "[aim][ui]" )
{
    // "另有 0 条" is noise: the first notice of a run is shown bare.
    clear_avatar();
    ui2::aim::reset_session();
    ui2::aim::set_open( true );
    avatar &you = get_avatar();
    REQUIRE( add_tagged_item( you, "bottle_plastic", "empty_bottle" ) != nullptr );
    const aim_snapshot snap = build_aim_snapshot( you );
    const int idx = aim_row_index_of( snap, "bottle_plastic" );
    REQUIRE( idx >= 0 );
    ui2::aim::select_row( snap, idx );

    CHECK_FALSE( ui2::aim::apply_row_hotkey( ui2::aim::row_hotkey::eat ) );
    CHECK( ui2::aim::status_text() == "不可食用或现在不能吃" );
    CHECK( ui2::aim::status_text().find( "另有" ) == std::string::npos );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim drop confirmation cancel restores the selected row status", "[aim][ui]" )
{
    // r15: select a row, press D, then Escape. The modal closed but the footer
    // kept "请确认丢下 …", so the status line described a decision the player
    // had already dismissed instead of the selected row's hint.
    // ImGui::IsPopupOpen( "确认丢弃##aim" ) seeds the popup id from the current
    // window and dereferences GImGui->CurrentWindow, which is null outside a
    // frame. The test therefore asks whether any popup is open: only this modal
    // is ever submitted here, and the status text below names the drop prompt.
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    REQUIRE( add_tagged_item( you, "bottle_plastic", "empty_bottle" ) != nullptr );
    const aim_snapshot snap = build_aim_snapshot( you );
    const int idx = aim_row_index_of( snap, "bottle_plastic" );
    REQUIRE( idx >= 0 );
    ui2::aim::set_open( true );
    ui2::aim::select_row( snap, idx );

    REQUIRE( ui2::aim::apply_row_hotkey( ui2::aim::row_hotkey::drop ) );
    CHECK( ui2::aim::status_text().find( "请确认丢下" ) != std::string::npos );

    // Frame 1 opens the confirmation; the prompt owns the status line.
    ImGui::NewFrame();
    ui2::aim::draw();
    const bool opened = ImGui::IsPopupOpen( "", ImGuiPopupFlags_AnyPopupId |
                                            ImGuiPopupFlags_AnyPopupLevel );
    ImGui::EndFrame();
    REQUIRE( opened );
    CHECK( ui2::aim::status_text().find( "请确认丢下" ) != std::string::npos );

    // Escape cancels through the same branch as the cancel button.
    io.AddKeyEvent( ImGuiKey_Escape, true );
    ImGui::NewFrame();
    ui2::aim::draw();
    const bool still_open = ImGui::IsPopupOpen( "", ImGuiPopupFlags_AnyPopupId |
                                                ImGuiPopupFlags_AnyPopupLevel );
    ImGui::EndFrame();
    io.AddKeyEvent( ImGuiKey_Escape, false );

    CHECK_FALSE( still_open );
    CHECK( ui2::aim::selected_index() == idx );
    CHECK( ui2::aim::status_text() == "已选中" );
    CHECK( ui2::aim::status_text().find( "请确认丢下" ) == std::string::npos );
    // Nothing was dropped: the row still offers the same direct keys.
    const std::string hint = ui2::aim::hotkey_hint( build_aim_snapshot( you ) );
    CHECK( hint.find( "D 丢下" ) != std::string::npos );
    CHECK( count_avatar_items( you, "bottle_plastic" ) == 1 );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim move block follows the selected row after a cancelled drop prompt",
           "[aim][ui]" )
{
    // r15b: D opened the drop confirmation, Escape cancelled it and the footer
    // came back — but the right pane still showed "移动 1–N 件到地图", because
    // that block was drawn for every selection (and every empty one) instead of
    // being derived from the selected row. It is the row's own control panel, so
    // a worn row, which cannot be moved to the map, must not draw it at all.
    // ImGui::IsPopupOpen( name ) needs a current window, so the frame checks ask
    // for any popup: only the drop modal is submitted here.
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    REQUIRE_FALSE( you.wear_item( item::spawn( "jeans" ), false ) );
    REQUIRE( add_tagged_item( you, "bottle_plastic", "empty_bottle" ) != nullptr );
    ui2::aim::set_open( true );

    // --- worn row: D is offered (the drop performs the take-off), moving is not.
    {
        const aim_snapshot snap = build_aim_snapshot( you );
        const int idx = aim_row_index_of( snap, "jeans" );
        REQUIRE( idx >= 0 );
        ui2::aim::select_row( snap, idx );
        REQUIRE( ui2::aim::apply_row_hotkey( ui2::aim::row_hotkey::drop ) );
        REQUIRE( ui2::aim::status_text().find( "请确认丢下" ) != std::string::npos );

        ImGui::NewFrame();
        ui2::aim::draw();
        const bool opened = ImGui::IsPopupOpen( "", ImGuiPopupFlags_AnyPopupId |
                                                ImGuiPopupFlags_AnyPopupLevel );
        ImGui::EndFrame();
        REQUIRE( opened );

        io.AddKeyEvent( ImGuiKey_Escape, true );
        ImGui::NewFrame();
        ui2::aim::draw();
        const bool still_open = ImGui::IsPopupOpen( "", ImGuiPopupFlags_AnyPopupId |
                                                    ImGuiPopupFlags_AnyPopupLevel );
        ImGui::EndFrame();
        io.AddKeyEvent( ImGuiKey_Escape, false );

        REQUIRE_FALSE( still_open );
        CHECK( ui2::aim::status_text() == "已选中" );
        CHECK( ui2::aim::selected_index() == idx );
        CHECK( count_avatar_items( you, "jeans" ) == 1 );

        const ui2::aim::aim_move_panel_state worn = ui2::aim::move_panel_state();
        CHECK( worn.valid );
        CHECK_FALSE( worn.visible );
        CHECK_FALSE( worn.batch );
        CHECK( worn.amount_max == 0 );
        CHECK( worn.row_key == ui2::aim::selected_key() );
    }

    // --- backpack row: the block is back and describes this row, not the prompt.
    {
        const aim_snapshot snap = build_aim_snapshot( you );
        const int idx = aim_row_index_of( snap, "bottle_plastic" );
        REQUIRE( idx >= 0 );
        ui2::aim::select_row( snap, idx );
        REQUIRE( ui2::aim::apply_row_hotkey( ui2::aim::row_hotkey::drop ) );
        REQUIRE( ui2::aim::status_text().find( "请确认丢下" ) != std::string::npos );

        ImGui::NewFrame();
        ui2::aim::draw();
        const bool opened = ImGui::IsPopupOpen( "", ImGuiPopupFlags_AnyPopupId |
                                                ImGuiPopupFlags_AnyPopupLevel );
        ImGui::EndFrame();
        REQUIRE( opened );

        io.AddKeyEvent( ImGuiKey_Escape, true );
        ImGui::NewFrame();
        ui2::aim::draw();
        const bool still_open = ImGui::IsPopupOpen( "", ImGuiPopupFlags_AnyPopupId |
                                                    ImGuiPopupFlags_AnyPopupLevel );
        ImGui::EndFrame();
        io.AddKeyEvent( ImGuiKey_Escape, false );

        REQUIRE_FALSE( still_open );
        CHECK( ui2::aim::status_text() == "已选中" );
        CHECK( count_avatar_items( you, "bottle_plastic" ) == 1 );

        const ui2::aim::aim_move_panel_state moved = ui2::aim::move_panel_state();
        CHECK( moved.valid );
        CHECK( moved.visible );
        CHECK_FALSE( moved.batch );
        CHECK( moved.row_key == ui2::aim::selected_key() );
        // The cap is the row's own count, never the prompt's leftovers.
        CHECK( moved.amount_max == snap.rows[static_cast<std::size_t>( idx )].count );
        CHECK( moved.amount >= 1 );
        CHECK( moved.amount <= moved.amount_max );
        // The block prints the plain name the list shows, not tname()'s tags.
        CHECK( moved.row_name.find( '<' ) == std::string::npos );
        CHECK( moved.row_name.find( "bottle" ) != std::string::npos );
    }

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim move block hidden with no selection", "[aim][ui]" )
{
    // With nothing selected and nothing batch checked the right pane must not
    // draw the move block at all (it is the selected row's own control).
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );

    clear_avatar();
    ui2::aim::reset_session();
    ui2::aim::set_open( true );

    ImGui::NewFrame();
    ui2::aim::draw();
    ImGui::EndFrame();

    const auto empty = ui2::aim::move_panel_state();
    CHECK( empty.valid );
    CHECK_FALSE( empty.visible );
    CHECK_FALSE( empty.batch );
    CHECK_FALSE( empty.active_item_line );
    CHECK( empty.amount_max == 0 );
    CHECK( empty.row_key.empty() );
    CHECK( empty.row_name.empty() );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim move block with worn row and batch selection", "[aim][ui]" )
{
    // A worn row cannot move to the map, but a batch check still makes the
    // block visible. The block belongs to the batch then: it must not print the
    // worn row as "当前物品", only the batch line and the per-row caps remain.
    // The checked stack uses charges > 1 so amount_max proves the batch cap is
    // the stack count, not a hard-coded 1.
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    REQUIRE_FALSE( you.wear_item( item::spawn( "jeans" ), false ) );
    add_items( you, "bandages", 2 );
    ui2::aim::set_open( true );

    const aim_snapshot snap = build_aim_snapshot( you );
    const int worn_idx = aim_row_index_of( snap, "jeans" );
    REQUIRE( worn_idx >= 0 );
    REQUIRE( aim_row_index_of( snap, "bandages" ) >= 0 );
    int expected_batch_max = 0;
    for( const aim_row &row : snap.rows ) {
        if( row.source == aim_row_source::backpack ) {
            expected_batch_max = std::max( expected_batch_max, row.count );
        }
    }
    REQUIRE( expected_batch_max > 1 );
    ui2::aim::select_row( snap, worn_idx );
    REQUIRE( ui2::aim::selected_index() == worn_idx );

    // Frame 1 takes focus; frame 2 runs the panel's own Ctrl+A select-all.
    ImGui::NewFrame();
    ui2::aim::draw();
    ImGui::EndFrame();
    io.AddKeyEvent( ImGuiMod_Ctrl, true );
    io.AddKeyEvent( ImGuiKey_A, true );
    ImGui::NewFrame();
    ui2::aim::draw();
    ImGui::EndFrame();
    io.AddKeyEvent( ImGuiKey_A, false );
    io.AddKeyEvent( ImGuiMod_Ctrl, false );
    REQUIRE( ui2::aim::status_text().find( "已全选" ) != std::string::npos );

    // Frame 3 rebuilds the block from the new batch and the unchanged worn row.
    ImGui::NewFrame();
    ui2::aim::draw();
    ImGui::EndFrame();

    const auto state = ui2::aim::move_panel_state();
    CHECK( state.valid );
    CHECK( state.visible );
    CHECK( state.batch );
    CHECK_FALSE( state.active_item_line );
    CHECK( state.amount_max == expected_batch_max );
    CHECK( state.row_key == ui2::aim::selected_key() );
    CHECK( state.amount >= 1 );
    CHECK( state.amount <= state.amount_max );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim focus matrix: row Space uses the selected row", "[aim][ui]" )
{
    // The row's own Selectable owns Enter/Space while the row has keyboard
    // focus. Space used to be a dead key: the Selectable returned true and the
    // return value was dropped, so the selected row was never used. Keep the
    // mouse-ring state irrelevant here: a mouse click hides ImGui's nav cursor,
    // and the row must still take the key.
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    REQUIRE( add_tagged_item( you, "flashlight", "use_me" ) != nullptr );
    const aim_snapshot snap = build_aim_snapshot( you );
    const int idx = aim_row_index_of( snap, "flashlight" );
    REQUIRE( idx >= 0 );
    ui2::aim::set_open( true );
    ui2::aim::select_row( snap, idx );
    REQUIRE( ui2::aim::selected_index() == idx );

    const auto draw_frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    draw_frame();
    draw_frame();
    ImGui::SetNavCursorVisible( false );

    ImGuiWindow *list = nullptr;
    for( ImGuiWindow *window : ImGui::GetCurrentContext()->Windows ) {
        if( window->ParentWindow != nullptr &&
            std::string( window->Name ).find( "aim_list" ) != std::string::npos ) {
            list = window;
            break;
        }
    }
    REQUIRE( list != nullptr );
    char row_label[32];
    std::snprintf( row_label, sizeof( row_label ), "##aim_row%d", idx );
    const ImGuiID row_id = ImHashStr( row_label, 0, list->ID );
    REQUIRE( row_id != 0 );

    const auto tab_to = [&io, &draw_frame]( ImGuiID target ) {
        for( int step = 0; step < 48; ++step ) {
            if( ImGui::GetCurrentContext()->NavId == target ) {
                return true;
            }
            io.AddKeyEvent( ImGuiKey_Tab, true );
            draw_frame();
            io.AddKeyEvent( ImGuiKey_Tab, false );
            draw_frame();
        }
        return ImGui::GetCurrentContext()->NavId == target;
    };
    REQUIRE( tab_to( row_id ) );
    CHECK( ui2::aim::last_hotkey_event().hotkey == ui2::aim::row_hotkey::none );
    CHECK_FALSE( ui2::aim::has_deferred_action() );

    // A mouse click hid the cursor; the focused row still owns Space.
    ImGui::SetNavCursorVisible( false );
    io.AddKeyEvent( ImGuiKey_Space, true );
    draw_frame();
    io.AddKeyEvent( ImGuiKey_Space, false );
    draw_frame();

    CHECK( ui2::aim::last_hotkey_event().hotkey == ui2::aim::row_hotkey::use );
    CHECK( ui2::aim::last_hotkey_event().accepted );
    CHECK( ui2::aim::has_deferred_action() );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim focus matrix: checkbox Enter only toggles the check", "[aim][ui]" )
{
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    REQUIRE( add_tagged_item( you, "flashlight", "check_me" ) != nullptr );
    const aim_snapshot snap = build_aim_snapshot( you );
    const int idx = aim_row_index_of( snap, "flashlight" );
    REQUIRE( idx >= 0 );
    ui2::aim::set_open( true );

    const auto draw_frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    draw_frame();
    draw_frame();

    ImGuiWindow *list = nullptr;
    for( ImGuiWindow *window : ImGui::GetCurrentContext()->Windows ) {
        if( window->ParentWindow != nullptr &&
            std::string( window->Name ).find( "aim_list" ) != std::string::npos ) {
            list = window;
            break;
        }
    }
    REQUIRE( list != nullptr );
    char chk_label[32];
    std::snprintf( chk_label, sizeof( chk_label ), "##aim_chk%d", idx );
    const ImGuiID chk_id = ImHashStr( chk_label, 0, list->ID );
    REQUIRE( chk_id != 0 );

    const auto tab_to = [&io, &draw_frame]( ImGuiID target ) {
        for( int step = 0; step < 48; ++step ) {
            if( ImGui::GetCurrentContext()->NavId == target ) {
                return true;
            }
            io.AddKeyEvent( ImGuiKey_Tab, true );
            draw_frame();
            io.AddKeyEvent( ImGuiKey_Tab, false );
            draw_frame();
        }
        return ImGui::GetCurrentContext()->NavId == target;
    };
    REQUIRE( tab_to( chk_id ) );

    // The checkbox really reached the tab sequence, and the ring it shows is the
    // actual focused item. A mouse click may hide that ring while the item keeps
    // focus; Enter must still toggle it and never run the row's use.
    ImGui::SetNavCursorVisible( false );
    io.AddKeyEvent( ImGuiKey_Enter, true );
    draw_frame();
    io.AddKeyEvent( ImGuiKey_Enter, false );
    draw_frame();

    CHECK( ui2::aim::checked_count() == 1 );
    CHECK( ui2::aim::last_hotkey_event().hotkey == ui2::aim::row_hotkey::none );
    CHECK_FALSE( ui2::aim::has_deferred_action() );

    io.AddKeyEvent( ImGuiKey_Enter, true );
    draw_frame();
    io.AddKeyEvent( ImGuiKey_Enter, false );
    draw_frame();
    CHECK( ui2::aim::checked_count() == 0 );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim focus matrix: checkbox Space only toggles the check", "[aim][ui]" )
{
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    REQUIRE( add_tagged_item( you, "flashlight", "check_me" ) != nullptr );
    const aim_snapshot snap = build_aim_snapshot( you );
    const int idx = aim_row_index_of( snap, "flashlight" );
    REQUIRE( idx >= 0 );
    ui2::aim::set_open( true );

    const auto draw_frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    draw_frame();
    draw_frame();

    ImGuiWindow *list = nullptr;
    for( ImGuiWindow *window : ImGui::GetCurrentContext()->Windows ) {
        if( window->ParentWindow != nullptr &&
            std::string( window->Name ).find( "aim_list" ) != std::string::npos ) {
            list = window;
            break;
        }
    }
    REQUIRE( list != nullptr );
    char chk_label[32];
    std::snprintf( chk_label, sizeof( chk_label ), "##aim_chk%d", idx );
    const ImGuiID chk_id = ImHashStr( chk_label, 0, list->ID );
    REQUIRE( chk_id != 0 );

    const auto tab_to = [&io, &draw_frame]( ImGuiID target ) {
        for( int step = 0; step < 48; ++step ) {
            if( ImGui::GetCurrentContext()->NavId == target ) {
                return true;
            }
            io.AddKeyEvent( ImGuiKey_Tab, true );
            draw_frame();
            io.AddKeyEvent( ImGuiKey_Tab, false );
            draw_frame();
        }
        return ImGui::GetCurrentContext()->NavId == target;
    };
    REQUIRE( tab_to( chk_id ) );

    // The matrix's second Space cell: a focused checkbox toggles its check and
    // never falls through to the row's use.
    ImGui::SetNavCursorVisible( false );
    io.AddKeyEvent( ImGuiKey_Space, true );
    draw_frame();
    io.AddKeyEvent( ImGuiKey_Space, false );
    draw_frame();

    CHECK( ui2::aim::checked_count() == 1 );
    CHECK( ui2::aim::last_hotkey_event().hotkey == ui2::aim::row_hotkey::none );
    CHECK_FALSE( ui2::aim::has_deferred_action() );

    io.AddKeyEvent( ImGuiKey_Space, true );
    draw_frame();
    io.AddKeyEvent( ImGuiKey_Space, false );
    draw_frame();
    CHECK( ui2::aim::checked_count() == 0 );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim focus matrix: strip button Enter runs that button", "[aim][ui]" )
{
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    REQUIRE( add_tagged_item( you, "jeans", "wear_me" ) != nullptr );
    const aim_snapshot snap = build_aim_snapshot( you );
    const int idx = aim_row_index_of( snap, "jeans" );
    REQUIRE( idx >= 0 );
    ui2::aim::set_open( true );
    ui2::aim::select_row( snap, idx );

    const auto draw_frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    draw_frame();
    draw_frame();

    ImGuiWindow *list = nullptr;
    for( ImGuiWindow *window : ImGui::GetCurrentContext()->Windows ) {
        if( window->ParentWindow != nullptr &&
            std::string( window->Name ).find( "aim_list" ) != std::string::npos ) {
            list = window;
            break;
        }
    }
    REQUIRE( list != nullptr );
    char wear_label[64];
    std::snprintf( wear_label, sizeof( wear_label ), "穿##aimact%d", idx );
    const ImGuiID wear_id = ImHashStr( wear_label, 0, list->ID );
    REQUIRE( wear_id != 0 );

    const auto tab_to = [&io, &draw_frame]( ImGuiID target ) {
        for( int step = 0; step < 48; ++step ) {
            if( ImGui::GetCurrentContext()->NavId == target ) {
                return true;
            }
            io.AddKeyEvent( ImGuiKey_Tab, true );
            draw_frame();
            io.AddKeyEvent( ImGuiKey_Tab, false );
            draw_frame();
        }
        return ImGui::GetCurrentContext()->NavId == target;
    };
    REQUIRE( tab_to( wear_id ) );

    io.AddKeyEvent( ImGuiKey_Enter, true );
    draw_frame();
    io.AddKeyEvent( ImGuiKey_Enter, false );
    draw_frame();

    // The focused strip button executes itself (wear), not the row-level use:
    // no row hotkey event was recorded and the queued action is not a use.
    CHECK( ui2::aim::has_deferred_action() );
    CHECK( ui2::aim::last_hotkey_event().hotkey == ui2::aim::row_hotkey::none );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

namespace
{

/// The list child holds the checkbox/row/button ids the focus tests target.
auto aim_test_list_window() -> ImGuiWindow *
{
    ImGuiContext *ctx = ImGui::GetCurrentContext();
    if( ctx == nullptr ) {
        return nullptr;
    }
    for( ImGuiWindow *window : ctx->Windows ) {
        if( window->ParentWindow != nullptr &&
            std::string( window->Name ).find( "aim_list" ) != std::string::npos ) {
            return window;
        }
    }
    return nullptr;
}

auto aim_test_item_id( const char *label ) -> ImGuiID
{
    ImGuiWindow *list = aim_test_list_window();
    return list == nullptr ? 0 : ImHashStr( label, 0, list->ID );
}

auto aim_test_nav_id() -> ImGuiID
{
    ImGuiContext *ctx = ImGui::GetCurrentContext();
    return ctx == nullptr ? 0 : ctx->NavId;
}

/// What ImGui's own navigation state says about the focused item. Tests read
/// this instead of trusting the drawn rectangle: the nav rect is the control
/// ImGui draws its focus ring around, so a real checkbox is one frame-height
/// square while a row Selectable is hundreds of pixels wide.
struct aim_nav_focus {
    ImGuiID id = 0;
    bool cursor_visible = false;
    bool in_list = false;
    ImVec2 rect_size{};
};

auto aim_test_nav_focus() -> aim_nav_focus
{
    ImGuiContext *ctx = ImGui::GetCurrentContext();
    if( ctx == nullptr || ctx->NavWindow == nullptr ) {
        return {};
    }
    const ImRect &rect = ctx->NavWindow->NavRectRel[ctx->NavLayer];
    return aim_nav_focus{
        .id = ctx->NavId,
        .cursor_visible = ctx->NavCursorVisible,
        .in_list = std::string( ctx->NavWindow->Name ).find( "aim_list" ) != std::string::npos,
        .rect_size = rect.GetSize(),
    };
}

} // namespace

TEST_CASE( "aim focus matrix: Tab order visits both rows in drawn order", "[aim][ui]" )
{
    // Product card 2: a keyboard-only player must reach the checkbox. The row
    // submits the checkbox before its Selectable and inline strip, so the
    // natural Tab order is checkbox -> row text -> strip -> next row. Pin that
    // order for two rows instead of only proving one checkbox is reachable: a
    // regression that drops a checkbox from the chain leaves a -1 below, and one
    // that skips a row breaks a `<` assertion instead of silently passing.
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    REQUIRE( add_tagged_item( you, "flashlight", "tab_first" ) != nullptr );
    REQUIRE( add_tagged_item( you, "lighter", "tab_second" ) != nullptr );
    const aim_snapshot snap = build_aim_snapshot( you );
    const aim_filter_view view = aim_filter_rows( snap, "", "" );
    REQUIRE( view.rows.size() >= 2 );
    const auto first_idx = static_cast<int>( view.rows[0] );
    const auto second_idx = static_cast<int>( view.rows[1] );
    REQUIRE( snap.rows[static_cast<std::size_t>( first_idx )].source ==
             aim_row_source::backpack );
    REQUIRE( snap.rows[static_cast<std::size_t>( second_idx )].source ==
             aim_row_source::backpack );
    ui2::aim::set_open( true );

    const auto draw_frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    draw_frame();
    draw_frame();

    char chk_first_label[32];
    std::snprintf( chk_first_label, sizeof( chk_first_label ), "##aim_chk%d", first_idx );
    char chk_second_label[32];
    std::snprintf( chk_second_label, sizeof( chk_second_label ), "##aim_chk%d", second_idx );
    char row_first_label[32];
    std::snprintf( row_first_label, sizeof( row_first_label ), "##aim_row%d", first_idx );
    char row_second_label[32];
    std::snprintf( row_second_label, sizeof( row_second_label ), "##aim_row%d", second_idx );
    const ImGuiID chk_first = aim_test_item_id( chk_first_label );
    const ImGuiID chk_second = aim_test_item_id( chk_second_label );
    const ImGuiID row_first = aim_test_item_id( row_first_label );
    const ImGuiID row_second = aim_test_item_id( row_second_label );
    REQUIRE( chk_first != 0 );
    REQUIRE( chk_second != 0 );
    REQUIRE( row_first != 0 );
    REQUIRE( row_second != 0 );

    std::vector<ImGuiID> focus_order;
    std::vector<aim_nav_focus> focus_samples;
    const auto position_of = [&focus_order]( ImGuiID id ) -> int {
        const auto found = std::ranges::find( focus_order, id );
        return found == focus_order.end() ? -1
               : static_cast<int>( found - focus_order.begin() );
    };
    // Walk forward until all four targets have been seen. One pass covers the
    // list, so a target that never appears would run past the bound.
    for( int step = 0; step < 128; ++step ) {
        io.AddKeyEvent( ImGuiKey_Tab, true );
        draw_frame();
        io.AddKeyEvent( ImGuiKey_Tab, false );
        draw_frame();
        focus_order.push_back( aim_test_nav_id() );
        focus_samples.push_back( aim_test_nav_focus() );
        if( position_of( chk_first ) >= 0 && position_of( row_first ) >= 0 &&
            position_of( chk_second ) >= 0 && position_of( row_second ) >= 0 ) {
            break;
        }
    }

    REQUIRE( position_of( chk_first ) >= 0 );
    REQUIRE( position_of( row_first ) >= 0 );
    REQUIRE( position_of( chk_second ) >= 0 );
    REQUIRE( position_of( row_second ) >= 0 );
    // The row Selectable is submitted before its own checkbox, so forward Tab
    // from the row text lands on that row's checkbox (row -> checkbox -> strip)
    // and the whole first row comes before the second row: no row and no
    // checkbox is skipped, and the checkbox is not only reachable backwards.
    CHECK( position_of( row_first ) < position_of( chk_first ) );
    CHECK( position_of( chk_first ) < position_of( row_second ) );
    CHECK( position_of( row_second ) < position_of( chk_second ) );

    // The checkbox is a real navigation control, not a painted square with a
    // manual hit test: ImGui focused it (NavId) and its focus ring is visible on
    // an item one frame-height wide inside the aim_list child, while the row's
    // nav rect spans the whole row. A drawn square would have no nav rect at
    // all; a row-only focus would report the row's width here.
    const auto sample_for = [&focus_samples]( ImGuiID id ) {
        const auto found = std::ranges::find( focus_samples, id, &aim_nav_focus::id );
        return found == focus_samples.end() ? aim_nav_focus{} : *found;
    };
    const aim_nav_focus chk_focus = sample_for( chk_first );
    const aim_nav_focus row_focus = sample_for( row_first );
    REQUIRE( chk_focus.id == chk_first );
    REQUIRE( row_focus.id == row_first );
    CHECK( chk_focus.cursor_visible );
    CHECK( chk_focus.in_list );
    CHECK( row_focus.in_list );
    const float frame_height = ImGui::GetFrameHeight();
    CHECK( chk_focus.rect_size.x <= frame_height * 2.0f );
    CHECK( row_focus.rect_size.x > frame_height * 4.0f );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim focus matrix: Space checks two Tab-focused rows and the summary counts two",
           "[aim][ui]" )
{
    // Space on a focused checkbox toggles the check. The batch summary is drawn
    // from the same count (the line reads checked_count(), the key bar formats
    // the same value), so checking two rows by keyboard alone must leave both
    // the state and the visible "移动 N 件" count at two.
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    REQUIRE( add_tagged_item( you, "flashlight", "space_first" ) != nullptr );
    REQUIRE( add_tagged_item( you, "lighter", "space_second" ) != nullptr );
    const aim_snapshot snap = build_aim_snapshot( you );
    const aim_filter_view view = aim_filter_rows( snap, "", "" );
    REQUIRE( view.rows.size() >= 2 );
    const auto first_idx = static_cast<int>( view.rows[0] );
    const auto second_idx = static_cast<int>( view.rows[1] );
    ui2::aim::set_open( true );

    const auto draw_frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    draw_frame();
    draw_frame();
    REQUIRE_FALSE( ui2::aim::aim_keybar_shown_text().empty() );

    char chk_first_label[32];
    std::snprintf( chk_first_label, sizeof( chk_first_label ), "##aim_chk%d", first_idx );
    char chk_second_label[32];
    std::snprintf( chk_second_label, sizeof( chk_second_label ), "##aim_chk%d", second_idx );
    const ImGuiID chk_first = aim_test_item_id( chk_first_label );
    const ImGuiID chk_second = aim_test_item_id( chk_second_label );
    REQUIRE( chk_first != 0 );
    REQUIRE( chk_second != 0 );

    const auto tab_to = [&io, &draw_frame]( ImGuiID target ) {
        for( int step = 0; step < 48; ++step ) {
            if( aim_test_nav_id() == target ) {
                return true;
            }
            io.AddKeyEvent( ImGuiKey_Tab, true );
            draw_frame();
            io.AddKeyEvent( ImGuiKey_Tab, false );
            draw_frame();
        }
        return aim_test_nav_id() == target;
    };
    const auto press = [&io, &draw_frame]( ImGuiKey key ) {
        io.AddKeyEvent( key, true );
        draw_frame();
        io.AddKeyEvent( key, false );
        draw_frame();
    };

    REQUIRE( tab_to( chk_first ) );
    press( ImGuiKey_Space );
    CHECK( ui2::aim::checked_count() == 1 );
    CHECK( ui2::aim::last_hotkey_event().hotkey == ui2::aim::row_hotkey::none );
    CHECK_FALSE( ui2::aim::has_deferred_action() );
    CHECK( ui2::aim::aim_keybar_shown_text().find( "移动 1 件" ) != std::string::npos );

    REQUIRE( tab_to( chk_second ) );
    press( ImGuiKey_Space );
    CHECK( ui2::aim::checked_count() == 2 );
    CHECK( ui2::aim::checked_keys().size() == 2 );
    CHECK( ui2::aim::last_hotkey_event().hotkey == ui2::aim::row_hotkey::none );
    CHECK_FALSE( ui2::aim::has_deferred_action() );
    CHECK( ui2::aim::aim_keybar_shown_text().find( "移动 2 件" ) != std::string::npos );

    // Enter keeps the pre-change checkbox semantics: it toggles this check and
    // never falls through to the row's default use.
    press( ImGuiKey_Enter );
    CHECK( ui2::aim::checked_count() == 1 );
    CHECK( ui2::aim::last_hotkey_event().hotkey == ui2::aim::row_hotkey::none );
    CHECK_FALSE( ui2::aim::has_deferred_action() );
    CHECK( ui2::aim::aim_keybar_shown_text().find( "移动 1 件" ) != std::string::npos );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim focus matrix: Ctrl+Enter on a focused row never uses it", "[aim][ui]" )
{
    // Ctrl+Enter is the move shortcut. The row's manual Enter/Space polling used
    // to run first and queue a "use", so the player asked to move and the item
    // got used instead.
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    REQUIRE( add_tagged_item( you, "flashlight", "move_me" ) != nullptr );
    const aim_snapshot snap = build_aim_snapshot( you );
    const int idx = aim_row_index_of( snap, "flashlight" );
    REQUIRE( idx >= 0 );
    ui2::aim::set_open( true );
    ui2::aim::select_row( snap, idx );
    REQUIRE( ui2::aim::selected_index() == idx );

    const auto draw_frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    draw_frame();
    draw_frame();

    char row_label[32];
    std::snprintf( row_label, sizeof( row_label ), "##aim_row%d", idx );
    const ImGuiID row_id = aim_test_item_id( row_label );
    REQUIRE( row_id != 0 );
    const auto tab_to = [&io, &draw_frame]( ImGuiID target ) {
        for( int step = 0; step < 48; ++step ) {
            if( aim_test_nav_id() == target ) {
                return true;
            }
            io.AddKeyEvent( ImGuiKey_Tab, true );
            draw_frame();
            io.AddKeyEvent( ImGuiKey_Tab, false );
            draw_frame();
        }
        return aim_test_nav_id() == target;
    };
    REQUIRE( tab_to( row_id ) );

    io.AddKeyEvent( ImGuiMod_Ctrl, true );
    io.AddKeyEvent( ImGuiKey_Enter, true );
    draw_frame();
    io.AddKeyEvent( ImGuiKey_Enter, false );
    io.AddKeyEvent( ImGuiMod_Ctrl, false );
    draw_frame();

    // No use was dispatched; the move shortcut still ran on the selected row.
    CHECK( ui2::aim::last_hotkey_event().hotkey == ui2::aim::row_hotkey::none );
    CHECK( ui2::aim::status_text().find( "已提交" ) != std::string::npos );
    CHECK( ui2::aim::status_text().find( "使用" ) == std::string::npos );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim focus matrix: Ctrl+Enter on a focused checkbox never toggles it", "[aim][ui]" )
{
    // Same chord with the checkbox focused: ImGui's own activation ignores Ctrl,
    // so the checkbox had to drop that press explicitly instead of toggling the
    // batch before the move ran.
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    REQUIRE( add_tagged_item( you, "flashlight", "move_me" ) != nullptr );
    const aim_snapshot snap = build_aim_snapshot( you );
    const int idx = aim_row_index_of( snap, "flashlight" );
    REQUIRE( idx >= 0 );
    ui2::aim::set_open( true );
    ui2::aim::select_row( snap, idx );

    const auto draw_frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    draw_frame();
    draw_frame();

    char chk_label[32];
    std::snprintf( chk_label, sizeof( chk_label ), "##aim_chk%d", idx );
    const ImGuiID chk_id = aim_test_item_id( chk_label );
    REQUIRE( chk_id != 0 );
    const auto tab_to = [&io, &draw_frame]( ImGuiID target ) {
        for( int step = 0; step < 48; ++step ) {
            if( aim_test_nav_id() == target ) {
                return true;
            }
            io.AddKeyEvent( ImGuiKey_Tab, true );
            draw_frame();
            io.AddKeyEvent( ImGuiKey_Tab, false );
            draw_frame();
        }
        return aim_test_nav_id() == target;
    };
    REQUIRE( tab_to( chk_id ) );

    io.AddKeyEvent( ImGuiMod_Ctrl, true );
    io.AddKeyEvent( ImGuiKey_Enter, true );
    draw_frame();
    io.AddKeyEvent( ImGuiKey_Enter, false );
    io.AddKeyEvent( ImGuiMod_Ctrl, false );
    draw_frame();

    CHECK( ui2::aim::checked_count() == 0 );
    CHECK( ui2::aim::last_hotkey_event().hotkey == ui2::aim::row_hotkey::none );
    // The move still ran for the selected row.
    CHECK( ui2::aim::status_text().find( "已提交" ) != std::string::npos );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim focus matrix: a refused move leaves no queued use", "[aim][ui]" )
{
    // A wielded row cannot be moved. Ctrl+Enter must reach that refusal without
    // having queued a use first: the old order left the use pending and the next
    // frame executed it.
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    you.wield( item::spawn( "flashlight" ) );
    const aim_snapshot snap = build_aim_snapshot( you );
    const int idx = aim_row_index_of( snap, "flashlight" );
    REQUIRE( idx >= 0 );
    REQUIRE( snap.rows[static_cast<std::size_t>( idx )].source != aim_row_source::backpack );
    ui2::aim::set_open( true );
    ui2::aim::select_row( snap, idx );

    const auto draw_frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    draw_frame();
    draw_frame();

    char row_label[32];
    std::snprintf( row_label, sizeof( row_label ), "##aim_row%d", idx );
    const ImGuiID row_id = aim_test_item_id( row_label );
    REQUIRE( row_id != 0 );
    const auto tab_to = [&io, &draw_frame]( ImGuiID target ) {
        for( int step = 0; step < 48; ++step ) {
            if( aim_test_nav_id() == target ) {
                return true;
            }
            io.AddKeyEvent( ImGuiKey_Tab, true );
            draw_frame();
            io.AddKeyEvent( ImGuiKey_Tab, false );
            draw_frame();
        }
        return aim_test_nav_id() == target;
    };
    REQUIRE( tab_to( row_id ) );

    io.AddKeyEvent( ImGuiMod_Ctrl, true );
    io.AddKeyEvent( ImGuiKey_Enter, true );
    draw_frame();
    io.AddKeyEvent( ImGuiKey_Enter, false );
    io.AddKeyEvent( ImGuiMod_Ctrl, false );
    draw_frame();

    CHECK( ui2::aim::status_text().find( "不能直接移动" ) != std::string::npos );
    CHECK_FALSE( ui2::aim::has_deferred_action() );
    // Nothing survives into the next frame to be executed later.
    draw_frame();
    CHECK_FALSE( ui2::aim::has_deferred_action() );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim focus matrix: Enter on a Tab-focused row acts on the ring row", "[aim][ui]" )
{
    // The action identity is the ImGui navigation focus (the ring). Tab to a
    // different row: Enter must use that row even though the selection stays on
    // the previously selected one.
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    REQUIRE( add_tagged_item( you, "flashlight", "first" ) != nullptr );
    REQUIRE( add_tagged_item( you, "lighter", "second" ) != nullptr );
    const aim_snapshot snap = build_aim_snapshot( you );
    const int selected_idx = aim_row_index_of( snap, "flashlight" );
    const int ring_idx = aim_row_index_of( snap, "lighter" );
    REQUIRE( selected_idx >= 0 );
    REQUIRE( ring_idx >= 0 );
    REQUIRE( selected_idx != ring_idx );
    ui2::aim::set_open( true );
    ui2::aim::select_row( snap, selected_idx );

    const auto draw_frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    draw_frame();
    draw_frame();

    char row_label[32];
    std::snprintf( row_label, sizeof( row_label ), "##aim_row%d", ring_idx );
    const ImGuiID ring_id = aim_test_item_id( row_label );
    REQUIRE( ring_id != 0 );
    const auto tab_to = [&io, &draw_frame]( ImGuiID target ) {
        for( int step = 0; step < 48; ++step ) {
            if( aim_test_nav_id() == target ) {
                return true;
            }
            io.AddKeyEvent( ImGuiKey_Tab, true );
            draw_frame();
            io.AddKeyEvent( ImGuiKey_Tab, false );
            draw_frame();
        }
        return aim_test_nav_id() == target;
    };
    REQUIRE( tab_to( ring_id ) );
    // The ring moved; the selection is independent and stays on the old row.
    REQUIRE( ui2::aim::selected_index() == selected_idx );

    io.AddKeyEvent( ImGuiKey_Enter, true );
    draw_frame();
    io.AddKeyEvent( ImGuiKey_Enter, false );
    draw_frame();

    const std::string ring_key = aim_row_key( snap.rows[static_cast<std::size_t>( ring_idx )] );
    const std::string selected_key_before =
        aim_row_key( snap.rows[static_cast<std::size_t>( selected_idx )] );
    CHECK( ui2::aim::last_hotkey_event().hotkey == ui2::aim::row_hotkey::use );
    CHECK( ui2::aim::last_hotkey_event().row_key == ring_key );
    // The selection is a separate state and did not move with the ring.
    CHECK( ui2::aim::selected_key() == selected_key_before );
    CHECK( ui2::aim::has_deferred_action() );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim focus matrix: letter hotkey after Tab follows the ring row", "[aim][ui]" )
{
    // Tab moves the ring. The letter hotkeys act on the row under the ring; the
    // selection is a separate batch/move state and must not decide the target,
    // so E eats the ring row even with g_selected on another row.
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    you.stomach.empty();
    you.set_stored_kcal( 0 );
    you.set_thirst( 0 );
    REQUIRE( add_tagged_item( you, "bread", "food" ) != nullptr );
    REQUIRE( add_tagged_item( you, "flashlight", "tool" ) != nullptr );
    const aim_snapshot snap = build_aim_snapshot( you );
    const int bread_idx = aim_row_index_of( snap, "bread" );
    const int tool_idx = aim_row_index_of( snap, "flashlight" );
    REQUIRE( bread_idx >= 0 );
    REQUIRE( tool_idx >= 0 );
    REQUIRE( bread_idx != tool_idx );
    ui2::aim::set_open( true );
    ui2::aim::select_row( snap, tool_idx );

    const auto draw_frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    draw_frame();
    draw_frame();

    char row_label[32];
    std::snprintf( row_label, sizeof( row_label ), "##aim_row%d", bread_idx );
    const ImGuiID row_id = aim_test_item_id( row_label );
    REQUIRE( row_id != 0 );
    const auto tab_to = [&io, &draw_frame]( ImGuiID target ) {
        for( int step = 0; step < 48; ++step ) {
            if( aim_test_nav_id() == target ) {
                return true;
            }
            io.AddKeyEvent( ImGuiKey_Tab, true );
            draw_frame();
            io.AddKeyEvent( ImGuiKey_Tab, false );
            draw_frame();
        }
        return aim_test_nav_id() == target;
    };
    REQUIRE( tab_to( row_id ) );

    io.AddKeyEvent( ImGuiKey_E, true );
    draw_frame();
    io.AddKeyEvent( ImGuiKey_E, false );
    draw_frame();

    const std::string ring_key = aim_row_key( snap.rows[static_cast<std::size_t>( bread_idx )] );
    CHECK( ui2::aim::last_hotkey_event().hotkey == ui2::aim::row_hotkey::eat );
    CHECK( ui2::aim::last_hotkey_event().row_key == ring_key );
    CHECK( ui2::aim::last_hotkey_event().accepted );
    CHECK( ui2::aim::has_deferred_action() );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim focus matrix: a filtered-out ring row does not transfer its letter", "[aim][ui]" )
{
    // The ring is on flashlight (A); bread (B) is the selection. Filtering hides
    // A. Pressing A's action letter must be silent instead of eating B, and the
    // selection must not move just because the ring did.
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    you.stomach.empty();
    you.set_stored_kcal( 0 );
    you.set_thirst( 0 );
    REQUIRE( add_tagged_item( you, "bread", "food" ) != nullptr );
    REQUIRE( add_tagged_item( you, "flashlight", "tool" ) != nullptr );
    const aim_snapshot snap = build_aim_snapshot( you );
    const int bread_idx = aim_row_index_of( snap, "bread" );
    const int tool_idx = aim_row_index_of( snap, "flashlight" );
    REQUIRE( bread_idx >= 0 );
    REQUIRE( tool_idx >= 0 );
    REQUIRE( bread_idx != tool_idx );
    ui2::aim::set_open( true );
    ui2::aim::select_row( snap, bread_idx );

    const auto draw_frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    draw_frame();
    draw_frame();

    char row_label[32];
    std::snprintf( row_label, sizeof( row_label ), "##aim_row%d", tool_idx );
    const ImGuiID row_id = aim_test_item_id( row_label );
    REQUIRE( row_id != 0 );
    const auto tab_to = [&io, &draw_frame]( ImGuiID target ) {
        for( int step = 0; step < 48; ++step ) {
            if( aim_test_nav_id() == target ) {
                return true;
            }
            io.AddKeyEvent( ImGuiKey_Tab, true );
            draw_frame();
            io.AddKeyEvent( ImGuiKey_Tab, false );
            draw_frame();
        }
        return aim_test_nav_id() == target;
    };
    REQUIRE( tab_to( row_id ) );

    // The ring moved without moving the selection.
    CHECK( ui2::aim::selected_index() == bread_idx );

    // Hide the ring row with the real search box. The ring lives in the list
    // child, so hand the window focus back to the panel before asking it to
    // focus the search field (a mouse click does the same).
    ImGuiWindow *panel = nullptr;
    for( ImGuiWindow *window : ImGui::GetCurrentContext()->Windows ) {
        if( window->ParentWindow == nullptr &&
            std::string( window->Name ).find( "AIM" ) != std::string::npos ) {
            panel = window;
            break;
        }
    }
    REQUIRE( panel != nullptr );
    ImGui::FocusWindow( panel );
    ui2::aim::focus_search_for_test();
    for( int settle = 0; settle < 6; ++settle ) {
        draw_frame();
    }
    REQUIRE( io.WantTextInput );
    io.AddInputCharactersUTF8( "bread" );
    draw_frame();
    REQUIRE( ui2::aim::search_keyword() == "bread" );

    // Drop the text field so the letter is not just typed into the box.
    ui2::aim::clear_search_focus_for_test();
    draw_frame();
    io.AddKeyEvent( ImGuiKey_E, true );
    draw_frame();
    io.AddKeyEvent( ImGuiKey_E, false );
    draw_frame();

    CHECK( ui2::aim::last_hotkey_event().hotkey == ui2::aim::row_hotkey::none );
    CHECK_FALSE( ui2::aim::has_deferred_action() );
    CHECK( ui2::aim::checked_count() == 0 );
    CHECK( ui2::aim::selected_index() == bread_idx );

    // A closed panel is also silent.
    ui2::aim::set_open( false );
    io.AddKeyEvent( ImGuiKey_E, true );
    draw_frame();
    io.AddKeyEvent( ImGuiKey_E, false );
    draw_frame();
    CHECK( ui2::aim::last_hotkey_event().hotkey == ui2::aim::row_hotkey::none );
    CHECK_FALSE( ui2::aim::has_deferred_action() );

    ui2::aim::reset_session();
}

TEST_CASE( "aim focus matrix: Down then Enter acts on the highlighted row", "[aim][ui]" )
{
    // The SDL layer queues the row move while ImGui also sees the arrow. The
    // ring is decided for the queued row before the rows are submitted, so the
    // following Enter cannot fall on the row the ring left (a strip button of
    // the old row, in the reported case).
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    you.stomach.empty();
    you.set_stored_kcal( 0 );
    you.set_thirst( 0 );
    REQUIRE( add_tagged_item( you, "bread", "food" ) != nullptr );
    REQUIRE( add_tagged_item( you, "lighter", "tool" ) != nullptr );
    const aim_snapshot snap = build_aim_snapshot( you );
    const aim_filter_view view = aim_filter_rows( snap, "", "" );
    REQUIRE( view.rows.size() >= 2 );
    // The last visible row is where Down clamps: the highlight stays on it while
    // ImGui's own arrow would leave the row for its strip buttons below.
    const int focus_idx = static_cast<int>( view.rows.back() );
    const int highlighted_idx = focus_idx;
    ui2::aim::set_open( true );
    ui2::aim::select_row( snap, focus_idx );

    const auto draw_frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    draw_frame();
    draw_frame();

    char row_label[32];
    std::snprintf( row_label, sizeof( row_label ), "##aim_row%d", focus_idx );
    const ImGuiID row_id = aim_test_item_id( row_label );
    REQUIRE( row_id != 0 );
    const auto tab_to = [&io, &draw_frame]( ImGuiID target ) {
        for( int step = 0; step < 48; ++step ) {
            if( aim_test_nav_id() == target ) {
                return true;
            }
            io.AddKeyEvent( ImGuiKey_Tab, true );
            draw_frame();
            io.AddKeyEvent( ImGuiKey_Tab, false );
            draw_frame();
        }
        return aim_test_nav_id() == target;
    };
    REQUIRE( tab_to( row_id ) );

    // Both paths the real event layer uses: queue the row move and feed ImGui.
    REQUIRE( ui2::aim::handle_key( SDLK_DOWN, false ) );
    io.AddKeyEvent( ImGuiKey_DownArrow, true );
    draw_frame();
    io.AddKeyEvent( ImGuiKey_DownArrow, false );
    draw_frame();

    CHECK( ui2::aim::selected_index() == highlighted_idx );
    char highlighted_label[32];
    std::snprintf( highlighted_label, sizeof( highlighted_label ), "##aim_row%d",
                   highlighted_idx );
    const ImGuiID highlighted_id = aim_test_item_id( highlighted_label );
    CHECK( aim_test_nav_id() == highlighted_id );
    io.AddKeyEvent( ImGuiKey_Enter, true );
    draw_frame();
    io.AddKeyEvent( ImGuiKey_Enter, false );
    draw_frame();

    const std::string highlighted_key =
        aim_row_key( snap.rows[static_cast<std::size_t>( highlighted_idx )] );
    CHECK( ui2::aim::last_hotkey_event().hotkey == ui2::aim::row_hotkey::use );
    CHECK( ui2::aim::last_hotkey_event().row_key == highlighted_key );
    CHECK( ui2::aim::selected_key() == highlighted_key );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim focus matrix: Alt+E does not run a row letter hotkey", "[aim][ui]" )
{
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    you.stomach.empty();
    you.set_stored_kcal( 0 );
    you.set_thirst( 0 );
    REQUIRE( add_tagged_item( you, "bread", "food" ) != nullptr );
    const aim_snapshot snap = build_aim_snapshot( you );
    const int idx = aim_row_index_of( snap, "bread" );
    REQUIRE( idx >= 0 );
    ui2::aim::set_open( true );
    ui2::aim::select_row( snap, idx );

    const auto draw_frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    draw_frame();
    draw_frame();

    char row_label[32];
    std::snprintf( row_label, sizeof( row_label ), "##aim_row%d", idx );
    const ImGuiID row_id = aim_test_item_id( row_label );
    REQUIRE( row_id != 0 );
    const auto tab_to = [&io, &draw_frame]( ImGuiID target ) {
        for( int step = 0; step < 48; ++step ) {
            if( aim_test_nav_id() == target ) {
                return true;
            }
            io.AddKeyEvent( ImGuiKey_Tab, true );
            draw_frame();
            io.AddKeyEvent( ImGuiKey_Tab, false );
            draw_frame();
        }
        return aim_test_nav_id() == target;
    };
    REQUIRE( tab_to( row_id ) );

    io.AddKeyEvent( ImGuiMod_Alt, true );
    io.AddKeyEvent( ImGuiKey_E, true );
    draw_frame();
    io.AddKeyEvent( ImGuiKey_E, false );
    io.AddKeyEvent( ImGuiMod_Alt, false );
    draw_frame();

    CHECK( ui2::aim::last_hotkey_event().hotkey == ui2::aim::row_hotkey::none );
    CHECK_FALSE( ui2::aim::has_deferred_action() );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim focus matrix: Ctrl+Space on a focused checkbox still toggles", "[aim][ui]" )
{
    // Ctrl+Space is not a panel chord. Only Ctrl/Alt+Enter is the move/command
    // chord, so Space keeps toggling the focused checkbox instead of going dead.
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    REQUIRE( add_tagged_item( you, "flashlight", "check_me" ) != nullptr );
    const aim_snapshot snap = build_aim_snapshot( you );
    const int idx = aim_row_index_of( snap, "flashlight" );
    REQUIRE( idx >= 0 );
    ui2::aim::set_open( true );

    const auto draw_frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    draw_frame();
    draw_frame();

    char chk_label[32];
    std::snprintf( chk_label, sizeof( chk_label ), "##aim_chk%d", idx );
    const ImGuiID chk_id = aim_test_item_id( chk_label );
    REQUIRE( chk_id != 0 );
    const auto tab_to = [&io, &draw_frame]( ImGuiID target ) {
        for( int step = 0; step < 48; ++step ) {
            if( aim_test_nav_id() == target ) {
                return true;
            }
            io.AddKeyEvent( ImGuiKey_Tab, true );
            draw_frame();
            io.AddKeyEvent( ImGuiKey_Tab, false );
            draw_frame();
        }
        return aim_test_nav_id() == target;
    };
    REQUIRE( tab_to( chk_id ) );

    io.AddKeyEvent( ImGuiMod_Ctrl, true );
    io.AddKeyEvent( ImGuiKey_Space, true );
    draw_frame();
    io.AddKeyEvent( ImGuiKey_Space, false );
    io.AddKeyEvent( ImGuiMod_Ctrl, false );
    draw_frame();

    CHECK( ui2::aim::checked_count() == 1 );
    CHECK( ui2::aim::last_hotkey_event().hotkey == ui2::aim::row_hotkey::none );
    CHECK_FALSE( ui2::aim::has_deferred_action() );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim focus matrix: letters typed into the search box stay text", "[aim][ui]" )
{
    // The search box is the first place a player hits: every letter must reach
    // the filter and none may run a row action, including the action letters.
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    you.stomach.empty();
    you.set_stored_kcal( 0 );
    you.set_thirst( 0 );
    REQUIRE( add_tagged_item( you, "bread", "food" ) != nullptr );
    REQUIRE( add_tagged_item( you, "flashlight", "tool" ) != nullptr );
    const aim_snapshot snap = build_aim_snapshot( you );
    const int idx = aim_row_index_of( snap, "bread" );
    REQUIRE( idx >= 0 );
    ui2::aim::set_open( true );
    ui2::aim::select_row( snap, idx );

    const auto draw_frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    draw_frame();
    draw_frame();
    ui2::aim::focus_search_for_test();
    for( int settle = 0; settle < 3; ++settle ) {
        draw_frame();
    }
    REQUIRE( io.WantTextInput );

    const char typed[] = "smart";
    const ImGuiKey keys[] = { ImGuiKey_S, ImGuiKey_M, ImGuiKey_A, ImGuiKey_R, ImGuiKey_T };
    for( std::size_t i = 0; i < 5; ++i ) {
        char ch[2] = { typed[i], '\0' };
        io.AddKeyEvent( keys[i], true );
        io.AddInputCharactersUTF8( ch );
        draw_frame();
        io.AddKeyEvent( keys[i], false );
        draw_frame();
    }

    CHECK( ui2::aim::search_keyword() == "smart" );
    CHECK( ui2::aim::last_hotkey_event().hotkey == ui2::aim::row_hotkey::none );
    CHECK_FALSE( ui2::aim::has_deferred_action() );
    CHECK( ui2::aim::checked_count() == 0 );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim focus matrix: C opens the container picker for the ring row", "[aim][ui]" )
{
    // Ring on B (lighter), selection on A (rag). C must open the picker for B
    // and move B into the container; the old picker read g_selected (A).
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    REQUIRE_FALSE( you.wear_item( item::spawn( "backpack" ), false ) );
    item *container = you.worn.as_vector().front();
    REQUIRE( container != nullptr );
    item *selected = add_tagged_item( you, "rag", "selected" );
    item *ring = add_tagged_item( you, "lighter", "ring" );
    REQUIRE( selected != nullptr );
    REQUIRE( ring != nullptr );

    const aim_snapshot snap = build_aim_snapshot( you );
    const int selected_idx = aim_row_index_of( snap, "rag" );
    const int ring_idx = aim_row_index_of( snap, "lighter" );
    REQUIRE( selected_idx >= 0 );
    REQUIRE( ring_idx >= 0 );
    REQUIRE( selected_idx != ring_idx );
    ui2::aim::set_open( true );
    ui2::aim::select_row( snap, selected_idx );

    const auto draw_frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    draw_frame();
    draw_frame();

    char row_label[32];
    std::snprintf( row_label, sizeof( row_label ), "##aim_row%d", ring_idx );
    const ImGuiID row_id = aim_test_item_id( row_label );
    REQUIRE( row_id != 0 );
    const auto tab_to = [&io, &draw_frame]( ImGuiID target ) {
        for( int step = 0; step < 48; ++step ) {
            if( aim_test_nav_id() == target ) {
                return true;
            }
            io.AddKeyEvent( ImGuiKey_Tab, true );
            draw_frame();
            io.AddKeyEvent( ImGuiKey_Tab, false );
            draw_frame();
        }
        return aim_test_nav_id() == target;
    };
    REQUIRE( tab_to( row_id ) );

    // Force the selection back to A, then let the layout settle: the ring stays
    // on B, so this is the reported ring != selection state.
    ui2::aim::select_row( snap, selected_idx );
    draw_frame();
    REQUIRE( aim_test_nav_id() == row_id );
    REQUIRE( ui2::aim::selected_index() == selected_idx );

    const auto container_key = static_cast<ImGuiKey>(
                                   ui2::aim::aim_row_hotkey_key( ui2::aim::row_hotkey::container ) );
    io.AddKeyEvent( container_key, true );
    draw_frame();
    io.AddKeyEvent( container_key, false );
    draw_frame();
    CHECK( ui2::aim::last_hotkey_event().row_key ==
           aim_row_key( snap.rows[static_cast<std::size_t>( ring_idx )] ) );

    ImGui::NewFrame();
    ui2::aim::draw();
    const bool picker_open = ImGui::IsPopupOpen( "", ImGuiPopupFlags_AnyPopupId |
                                                 ImGuiPopupFlags_AnyPopupLevel );
    ImGui::EndFrame();
    REQUIRE( picker_open );

    io.AddKeyEvent( ImGuiKey_Enter, true );
    draw_frame();
    io.AddKeyEvent( ImGuiKey_Enter, false );
    draw_frame();
    REQUIRE( ui2::aim::has_deferred_action() );
    REQUIRE( ui2::aim::take_deferred_action() );

    const std::vector<item *> contents = container->contents.all_items_top();
    const auto has_lighter = std::ranges::any_of( contents, []( const item *it ) {
        return it != nullptr && it->typeId() == itype_id( "lighter" );
    } );
    const auto has_rag = std::ranges::any_of( contents, []( const item *it ) {
        return it != nullptr && it->typeId() == itype_id( "rag" );
    } );
    CHECK( has_lighter );
    CHECK_FALSE( has_rag );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim focus matrix: D keeps the drop confirmation on the ring row", "[aim][ui]" )
{
    // Ring on B (lighter), selection on A (rag). D must confirm and drop B; the
    // old validation compared the recorded key with g_selected A and cleared it,
    // so the modal fell to the stale branch and the drop never happened.
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    REQUIRE( add_tagged_item( you, "rag", "selected" ) != nullptr );
    REQUIRE( add_tagged_item( you, "lighter", "ring" ) != nullptr );
    const aim_snapshot snap = build_aim_snapshot( you );
    const int selected_idx = aim_row_index_of( snap, "rag" );
    const int ring_idx = aim_row_index_of( snap, "lighter" );
    REQUIRE( selected_idx >= 0 );
    REQUIRE( ring_idx >= 0 );
    REQUIRE( selected_idx != ring_idx );
    ui2::aim::set_open( true );
    ui2::aim::select_row( snap, selected_idx );

    const auto draw_frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    draw_frame();
    draw_frame();

    char row_label[32];
    std::snprintf( row_label, sizeof( row_label ), "##aim_row%d", ring_idx );
    const ImGuiID row_id = aim_test_item_id( row_label );
    REQUIRE( row_id != 0 );
    const auto tab_to = [&io, &draw_frame]( ImGuiID target ) {
        for( int step = 0; step < 48; ++step ) {
            if( aim_test_nav_id() == target ) {
                return true;
            }
            io.AddKeyEvent( ImGuiKey_Tab, true );
            draw_frame();
            io.AddKeyEvent( ImGuiKey_Tab, false );
            draw_frame();
        }
        return aim_test_nav_id() == target;
    };
    REQUIRE( tab_to( row_id ) );

    ui2::aim::select_row( snap, selected_idx );
    draw_frame();
    REQUIRE( aim_test_nav_id() == row_id );
    REQUIRE( ui2::aim::selected_index() == selected_idx );

    const auto drop_key = static_cast<ImGuiKey>(
                              ui2::aim::aim_row_hotkey_key( ui2::aim::row_hotkey::drop ) );
    io.AddKeyEvent( drop_key, true );
    draw_frame();
    io.AddKeyEvent( drop_key, false );
    draw_frame();
    CHECK( ui2::aim::last_hotkey_event().row_key ==
           aim_row_key( snap.rows[static_cast<std::size_t>( ring_idx )] ) );

    ImGui::NewFrame();
    ui2::aim::draw();
    const bool modal_open = ImGui::IsPopupOpen( "", ImGuiPopupFlags_AnyPopupId |
                                                ImGuiPopupFlags_AnyPopupLevel );
    ImGui::EndFrame();
    REQUIRE( modal_open );
    CHECK( ui2::aim::status_text().find( "请确认丢下" ) != std::string::npos );

    // The modal's confirm button owns Enter; Tab first when it is not focused.
    io.AddKeyEvent( ImGuiKey_Enter, true );
    draw_frame();
    io.AddKeyEvent( ImGuiKey_Enter, false );
    draw_frame();
    if( !ui2::aim::has_deferred_action() ) {
        io.AddKeyEvent( ImGuiKey_Tab, true );
        draw_frame();
        io.AddKeyEvent( ImGuiKey_Tab, false );
        draw_frame();
        io.AddKeyEvent( ImGuiKey_Enter, true );
        draw_frame();
        io.AddKeyEvent( ImGuiKey_Enter, false );
        draw_frame();
    }
    REQUIRE( ui2::aim::has_deferred_action() );
    REQUIRE( ui2::aim::take_deferred_action() );
    finish_activity( you );

    INFO( "status after drop: " << ui2::aim::status_text() );
    CHECK( count_avatar_items( you, "lighter" ) == 0 );
    CHECK( count_avatar_items( you, "rag" ) == 1 );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

// ---------------------------------------------------------------------------
// Key discoverability: the persistent key bar and the F1 key table.
// ---------------------------------------------------------------------------

TEST_CASE( "aim key bar follows selection checks and search focus", "[aim][ui]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    ui2::aim::set_open( true );
    avatar &you = get_avatar();
    REQUIRE( add_tagged_item( you, "jeans", "wear" ) != nullptr );
    REQUIRE( add_tagged_item( you, "bread", "food" ) != nullptr );
    const aim_snapshot snap = build_aim_snapshot( you );

    // Nothing selected: navigation and the F1 entry, no action keys that would
    // do nothing without a row.
    const std::string idle = ui2::aim::aim_keybar_text( {} );
    CHECK( idle.find( "↑ 上移" ) != std::string::npos );
    CHECK( idle.find( "PgUp 翻页" ) != std::string::npos );
    CHECK( idle.find( "F1 键位表" ) != std::string::npos );
    CHECK( idle.find( "W 穿" ) == std::string::npos );
    // Ctrl+A works with zero checks and is part of the batch group.
    CHECK( idle.find( "Ctrl+A 全选" ) != std::string::npos );

    // A selected row lists the documented action keys in the documented order.
    const int jeans_index = aim_row_index_of( snap, "jeans" );
    REQUIRE( jeans_index >= 0 );
    ui2::aim::select_row( snap, jeans_index );
    const ui2::aim::aim_keybar_context selected{
        .row_selected = true,
        .focused_row = true,
        .row_activation = true,
    };
    REQUIRE( selected.row_selected );
    CHECK_FALSE( selected.search_focused );
    const std::string row_text = ui2::aim::aim_keybar_text( selected );
    const auto in_order = [&row_text]( std::initializer_list<const char *> parts ) {
        std::size_t at = 0;
        for( const char *part : parts ) {
            const std::size_t found = row_text.find( part, at );
            if( found == std::string::npos ) {
                return false;
            }
            at = found + std::strlen( part );
        }
        return true;
    };
    CHECK( in_order( { "↑ 上移", "↓ 下移", "W 穿", "T 脱", "C 放入容器", "D 丢下", "E 吃/喝",
                       "Enter 使用", "Ctrl+A 全选", "F1 键位表" } ) );
    CHECK( row_text.find( "字母" ) == std::string::npos );

    // One checked row adds the batch keys and the count of rows they move.
    REQUIRE( ui2::aim::toggle_checked_row( snap, aim_row_index_of( snap, "bread" ) ) );
    const ui2::aim::aim_keybar_context checked{
        .row_selected = true,
        .checked = 1,
        .focused_row = true,
        .row_activation = true,
    };
    REQUIRE( checked.checked == 1 );
    const std::string batch_text = ui2::aim::aim_keybar_text( checked );
    CHECK( batch_text.find( "Ctrl+A 全选" ) != std::string::npos );
    CHECK( batch_text.find( "Ctrl+Enter 移动 1 件" ) != std::string::npos );

    // Search focus replaces the action keys with the input hint; no row action
    // is advertised while the box owns the letters.
    const std::string search_text = ui2::aim::aim_keybar_text(
    { .row_selected = true, .checked = 1, .search_focused = true } );
    CHECK( search_text.find( "输入筛选" ) != std::string::npos );
    CHECK( search_text.find( "Esc 退出输入" ) != std::string::npos );
    CHECK( search_text.find( "F1 键位表" ) != std::string::npos );
    CHECK( search_text.find( "W 穿" ) == std::string::npos );
    CHECK( search_text.find( "Ctrl+A" ) == std::string::npos );
    for( const ui2::aim::aim_key_entry &entry :
         ui2::aim::aim_keybar_entries( { .row_selected = true, .checked = 1,
                                         .search_focused = true } ) ) {
        CHECK( entry.group == ui2::aim::aim_key_group::search_panel );
    }

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim F1 key table keeps selection checks and scroll", "[aim][ui]" )
{
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    const char *types[] = { "lighter", "flashlight", "rag", "2x4", "hammer", "pockknife",
                            "wristwatch", "bottle_plastic", "water_clean", "bread",
                            "bologna", "glock_17", "hand_crank_charger", "backpack_hiking" };
    for( const char *type : types ) {
        REQUIRE( add_tagged_item( you, type, "kbd" ) != nullptr );
    }
    ui2::aim::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    frame();

    const aim_snapshot snap = build_aim_snapshot( you );
    REQUIRE( snap.rows.size() >= 10 );
    ui2::aim::select_row( snap, 2 );
    REQUIRE( ui2::aim::toggle_checked_row( snap, 4 ) );
    // Scroll the list away from the top so "unchanged" is a real assertion.
    REQUIRE( ui2::aim::handle_key( SDLK_PAGEDOWN, false ) );
    frame();
    frame();
    const float scroll_before = ui2::aim::aim_list_scroll_y();
    const std::string selected_before = ui2::aim::selected_key();
    const int checked_before = ui2::aim::checked_count();
    REQUIRE( checked_before == 1 );
    REQUIRE_FALSE( selected_before.empty() );
    // PageDown really scrolled the list: otherwise "unchanged" would pass even
    // if navigation had stopped working.
    REQUIRE( scroll_before > 0.0f );

    // The bar is fully inside the 1280 px panel and is not truncated.
    const ui2::aim::aim_keybar_geometry bar = ui2::aim::keybar_geometry();
    REQUIRE( bar.valid );
    CHECK( bar.text.x0 >= bar.clip.x0 );
    CHECK( bar.text.x1 <= bar.clip.x1 );
    CHECK( bar.text.y0 >= bar.clip.y0 );
    CHECK( bar.text.y1 <= bar.clip.y1 );
    const std::string bar_text = ui2::aim::aim_keybar_text(
    { .row_selected = true, .checked = 1, .focused_row = true, .row_activation = true } );
    CHECK( ui2::aim::aim_keybar_shown_text() == bar_text );

    // F1 opens the table; the panel stays, the row and the check stay.
    io.AddKeyEvent( ImGuiKey_F1, true );
    frame();
    io.AddKeyEvent( ImGuiKey_F1, false );
    frame();
    CHECK( ui2::aim::aim_keys_help_open() );
    CHECK( ui2::aim::last_handled_key() == ui2::aim::aim_key_id::help_keys );
    CHECK( ui2::aim::selected_key() == selected_before );
    CHECK( ui2::aim::checked_count() == checked_before );
    CHECK( ui2::aim::aim_list_scroll_y() == scroll_before );

    // Esc closes only the table. Selection, checks and scroll survive.
    io.AddKeyEvent( ImGuiKey_Escape, true );
    frame();
    io.AddKeyEvent( ImGuiKey_Escape, false );
    frame();
    CHECK_FALSE( ui2::aim::aim_keys_help_open() );
    CHECK( ui2::aim::last_handled_key() == ui2::aim::aim_key_id::dismiss );
    CHECK( ui2::aim::selected_key() == selected_before );
    CHECK( ui2::aim::checked_count() == checked_before );
    CHECK( ui2::aim::aim_list_scroll_y() == scroll_before );

    // The batch keys the bar adds for a checked row run through the real draw
    // path too: Ctrl+A selects the visible rows and Ctrl+Enter is dispatched as
    // the batch move command.
    io.AddKeyEvent( ImGuiMod_Ctrl, true );
    io.AddKeyEvent( ImGuiKey_A, true );
    frame();
    io.AddKeyEvent( ImGuiKey_A, false );
    frame();
    CHECK( ui2::aim::last_handled_key() == ui2::aim::aim_key_id::batch_select_all );
    CHECK( ui2::aim::checked_count() >= checked_before );
    io.AddKeyEvent( ImGuiKey_Enter, true );
    frame();
    io.AddKeyEvent( ImGuiKey_Enter, false );
    io.AddKeyEvent( ImGuiMod_Ctrl, false );
    frame();
    CHECK( ui2::aim::last_handled_key() == ui2::aim::aim_key_id::batch_move );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim F1 table ends with all bindings and unwinds one layer", "[aim][ui]" )
{
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    // Production sets this in cata_imgui::init; a bare test context does not, so
    // Tab/Enter keyboard navigation is exercised here deliberately.
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    const char *types[] = { "lighter", "flashlight", "rag", "2x4", "hammer", "pockknife",
                            "wristwatch", "bottle_plastic", "water_clean", "bread",
                            "bologna", "glock_17", "hand_crank_charger", "backpack_hiking" };
    for( const char *type : types ) {
        REQUIRE( add_tagged_item( you, type, "kbd" ) != nullptr );
    }
    ui2::aim::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    frame();

    const aim_snapshot snap = build_aim_snapshot( you );
    REQUIRE( snap.rows.size() >= 10 );
    ui2::aim::select_row( snap, 2 );
    REQUIRE( ui2::aim::toggle_checked_row( snap, 4 ) );
    REQUIRE( ui2::aim::handle_key( SDLK_PAGEDOWN, false ) );
    frame();
    frame();
    const float scroll_before = ui2::aim::aim_list_scroll_y();
    const std::string selected_before = ui2::aim::selected_key();
    const int checked_before = ui2::aim::checked_count();
    REQUIRE( checked_before == 1 );
    REQUIRE( scroll_before > 0.0f );

    // The table ends with the all-bindings row, and that row is not a key.
    const ui2::aim::aim_key_entry footer = ui2::aim::aim_key_table_all_bindings();
    CHECK( footer.id == ui2::aim::aim_key_id::all_bindings );
    CHECK( footer.action == "全部键位…" );
    CHECK( ui2::aim::aim_key_catalog().back().id == ui2::aim::aim_key_id::all_bindings );
    CHECK_FALSE( ui2::aim::aim_key_handles( ui2::aim::aim_key_id::all_bindings, {} ) );
    CHECK( ui2::aim::aim_keybar_text( {} ).find( "全部键位" ) == std::string::npos );

    io.AddKeyEvent( ImGuiKey_F1, true );
    frame();
    io.AddKeyEvent( ImGuiKey_F1, false );
    frame();
    REQUIRE( ui2::aim::aim_keys_help_open() );

    ImGuiWindow *table = nullptr;
    for( ImGuiWindow *window : ImGui::GetCurrentContext()->Windows ) {
        if( std::string( window->Name ).find( "键位表" ) != std::string::npos ) {
            table = window;
            break;
        }
    }
    REQUIRE( table != nullptr );
    // The last row is not only reachable with Tab, it is inside the popup: the
    // body used to reserve two lines for a footer that needs four, so the
    // all-bindings button was clipped below the popup's bottom edge and the
    // player saw the settings row as the last entry.
    const ui2::aim::aim_key_table_geometry table_geometry =
        ui2::aim::key_table_geometry();
    REQUIRE( table_geometry.valid );
    CHECK( table_geometry.footer.y1 <= table_geometry.window.y1 );
    CHECK( table_geometry.footer.y0 >= table_geometry.window.y0 );
    const std::string footer_label =
        std::string( footer.action ) + "##aimhelp_all_bindings";
    const ImGuiID footer_id = table->GetID( footer_label.c_str() );
    REQUIRE( footer_id != 0 );
    const auto nav_on_footer = [&]() {
        return ImGui::GetCurrentContext()->NavId == footer_id;
    };
    for( int press = 0; press < 4 && !nav_on_footer(); press++ ) {
        io.AddKeyEvent( ImGuiKey_Tab, true );
        frame();
        io.AddKeyEvent( ImGuiKey_Tab, false );
        frame();
    }
    CHECK( nav_on_footer() );
    // Tab also shows the highlight the player follows.
    CHECK( ImGui::GetCurrentContext()->NavCursorVisible );
    io.AddKeyEvent( ImGuiKey_Enter, true );
    frame();
    io.AddKeyEvent( ImGuiKey_Enter, false );
    frame();
    CHECK( ui2::aim::all_bindings_pending() );
    CHECK_FALSE( ui2::aim::aim_keys_help_open() );

    // The legacy screen returned: the table comes back and the panel never
    // moved, so Escape can unwind one layer at a time.
    ui2::aim::reopen_key_table_after_all_bindings();
    frame();
    frame();
    CHECK( ui2::aim::aim_keys_help_open() );
    CHECK_FALSE( ui2::aim::all_bindings_pending() );
    CHECK( ui2::aim::selected_key() == selected_before );
    CHECK( ui2::aim::checked_count() == checked_before );
    CHECK( ui2::aim::aim_list_scroll_y() == scroll_before );

    // Esc closes only the table; the panel stays with all three states intact.
    io.AddKeyEvent( ImGuiKey_Escape, true );
    frame();
    io.AddKeyEvent( ImGuiKey_Escape, false );
    frame();
    CHECK_FALSE( ui2::aim::aim_keys_help_open() );
    CHECK( ui2::aim::last_handled_key() == ui2::aim::aim_key_id::dismiss );
    CHECK( ui2::aim::selected_key() == selected_before );
    CHECK( ui2::aim::checked_count() == checked_before );
    CHECK( ui2::aim::aim_list_scroll_y() == scroll_before );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim all bindings row adds no global keybinding", "[aim][ui]" )
{
    const ui2::aim::aim_key_entry footer = ui2::aim::aim_key_table_all_bindings();
    CHECK( footer.action == "全部键位…" );
    CHECK( footer.imgui_key == 0 );
    CHECK( footer.sdl_key == 0 );
    CHECK( ui2::aim::aim_key_catalog().back().id == ui2::aim::aim_key_id::all_bindings );

    const ui2::aim::aim_keybar_context contexts[] = {
        {},
        { .row_selected = true, .focused_row = true, .row_activation = true },
        { .row_selected = true, .checked = 2, .focused_row = true, .row_activation = true },
        { .row_selected = true, .checked = 2, .search_focused = true },
        { .popup_open = true, .help_open = true },
    };
    for( const ui2::aim::aim_keybar_context &context : contexts ) {
        CHECK_FALSE( ui2::aim::aim_key_handles( ui2::aim::aim_key_id::all_bindings, context ) );
        const std::vector<ui2::aim::aim_key_entry> bar =
            ui2::aim::aim_keybar_entries( context );
        CHECK( std::ranges::find( bar, ui2::aim::aim_key_id::all_bindings,
                                  &ui2::aim::aim_key_entry::id ) == bar.end() );
    }

    // F1 still toggles this panel's table; the global "?" binding is unchanged
    // and activating the footer row only queues the legacy screen.
    const ui2::aim::aim_key_entry help = ui2::aim::aim_key_by_id( ui2::aim::aim_key_id::help_keys );
    CHECK( help.imgui_key == ImGuiKey_F1 );
    CHECK( action_ident( ACTION_KEYBINDINGS ) == "HELP_KEYBINDINGS" );
    const input_context default_mode( "DEFAULTMODE" );
    const std::string help_desc_before = default_mode.get_desc( "HELP_KEYBINDINGS", 1 );
    CHECK( help_desc_before == "?" );
    ui2::aim::activate_key_table_all_bindings();
    CHECK( ui2::aim::all_bindings_pending() );
    ui2::aim::reopen_key_table_after_all_bindings();
    CHECK_FALSE( ui2::aim::all_bindings_pending() );
    CHECK( input_context( "DEFAULTMODE" ).get_desc( "HELP_KEYBINDINGS", 1 ) ==
           help_desc_before );
    ui2::aim::reset_session();
}

TEST_CASE( "both F1 tables end with the same all bindings row", "[aim][pickup][ui]" )
{
    // One string, one activation path: the item (AIM) panel's table and the
    // pickup panel's table must not drift into two copies of the same row.
    const ui2::aim::aim_key_entry aim_footer = ui2::aim::aim_key_table_all_bindings();
    const ui2::pickup_panel::key_entry pickup_footer =
        ui2::pickup_panel::key_table_all_bindings();

    CHECK( aim_footer.id == ui2::aim::aim_key_id::all_bindings );
    CHECK( pickup_footer.id == ui2::pickup_panel::key_id::all_bindings );
    CHECK( ui2::aim::aim_key_catalog().back().id == ui2::aim::aim_key_id::all_bindings );
    CHECK( ui2::pickup_panel::key_catalog().back().id ==
           ui2::pickup_panel::key_id::all_bindings );
    CHECK( aim_footer.action == pickup_footer.action );
    CHECK( aim_footer.action == ui2::all_bindings::action_text() );
    CHECK( aim_footer.hint == ui2::all_bindings::hint_text() );
    CHECK( pickup_footer.hint == ui2::all_bindings::hint_text() );

    // Both rows queue the one shared request, and both panels report that same
    // request as pending: there is one legacy-screen path, not one per panel.
    ui2::aim::activate_key_table_all_bindings();
    CHECK( ui2::all_bindings::is_pending() );
    CHECK( ui2::pickup_panel::all_bindings_pending() );
    ui2::aim::reopen_key_table_after_all_bindings();
    CHECK_FALSE( ui2::all_bindings::is_pending() );

    ui2::pickup_panel::activate_key_table_all_bindings();
    CHECK( ui2::all_bindings::is_pending() );
    CHECK( ui2::aim::all_bindings_pending() );
    ui2::pickup_panel::reopen_key_table_after_all_bindings();
    CHECK_FALSE( ui2::all_bindings::is_pending() );

    ui2::aim::reset_session();
    ui2::pickup_panel::reset_session();
}

TEST_CASE( "aim notice history keeps merged repeated refusals raw", "[aim][ui]" )
{
    clear_avatar();
    ui2::aim::reset_session();
    ui2::aim::set_open( true );
    avatar &you = get_avatar();
    REQUIRE( add_tagged_item( you, "bottle_plastic", "notice_bottle" ) != nullptr );
    const aim_snapshot snap = build_aim_snapshot( you );
    const int idx = aim_row_index_of( snap, "bottle_plastic" );
    REQUIRE( idx >= 0 );
    ui2::aim::select_row( snap, idx );

    // B1: five identical row refusals fold into one footer line with an omitted
    // count, while the history keeps each original text as its own entry.
    for( int press = 0; press < 5; ++press ) {
        CHECK_FALSE( ui2::aim::apply_row_hotkey( ui2::aim::row_hotkey::eat ) );
    }
    CHECK( ui2::aim::status_text() == "不可食用或现在不能吃（另有 4 条已省略）" );
    const std::vector<std::string> history = ui2::aim::notice_history_entries();
    REQUIRE( history.size() == 5 );
    for( const std::string &line : history ) {
        CHECK( line == "不可食用或现在不能吃" );
    }
    CHECK_FALSE( ui2::aim::notice_history_truncated() );

    // B2: a single refusal carries no suffix; a different refusal resets the
    // run, and repeating the first text again starts counting from one.
    ui2::aim::reset_session();
    ui2::aim::set_open( true );
    ui2::aim::select_row( snap, idx );
    CHECK_FALSE( ui2::aim::apply_row_hotkey( ui2::aim::row_hotkey::eat ) );
    CHECK( ui2::aim::status_text() == "不可食用或现在不能吃" );
    CHECK( ui2::aim::status_text().find( "另有" ) == std::string::npos );
    CHECK_FALSE( ui2::aim::apply_row_hotkey( ui2::aim::row_hotkey::takeoff ) );
    CHECK( ui2::aim::status_text() == "未穿戴" );
    CHECK( ui2::aim::status_text().find( "另有" ) == std::string::npos );
    CHECK_FALSE( ui2::aim::apply_row_hotkey( ui2::aim::row_hotkey::eat ) );
    CHECK( ui2::aim::status_text() == "不可食用或现在不能吃" );
    CHECK_FALSE( ui2::aim::apply_row_hotkey( ui2::aim::row_hotkey::eat ) );
    CHECK( ui2::aim::status_text() == "不可食用或现在不能吃（另有 1 条已省略）" );
    const std::vector<std::string> after_reset = ui2::aim::notice_history_entries();
    REQUIRE( after_reset.size() == 4 );
    CHECK( after_reset[0] == "不可食用或现在不能吃" );
    CHECK( after_reset[1] == "不可食用或现在不能吃" );
    CHECK( after_reset[2] == "未穿戴" );
    CHECK( after_reset[3] == "不可食用或现在不能吃" );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim notice history keeps overflow dropped notices", "[aim][ui]" )
{
    // B3: while a held line owns the footer, five notices queue behind it. The
    // 4-slot FIFO drops notice-1 and counts it, yet the history must still show
    // every emitted raw text, including the dropped one.
    clear_avatar();
    ui2::aim::reset_session();
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ui2::aim::set_open( true );
    ui2::aim::hold_status_for_test( "held", { "notice-1", "notice-2", "notice-3",
                                              "notice-4", "notice-5" } );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    const int hold_frames = ui2::aim::status_hold_frames_for_test();
    for( int i = 0; i < hold_frames * 8; ++i ) {
        frame();
    }
    CHECK( ui2::aim::status_text() == "notice-5（另有 1 条已省略）" );

    const std::vector<std::string> history = ui2::aim::notice_history_entries();
    // The held success line plus the five notices emitted behind it.
    REQUIRE( history.size() == 6 );
    CHECK( history[0] == "notice-5" );
    CHECK( history[1] == "notice-4" );
    CHECK( history[2] == "notice-3" );
    CHECK( history[3] == "notice-2" );
    CHECK( history[4] == "notice-1" );
    CHECK( history[5] == "held" );

    ui2::aim::activate_key_table_notice_history();
    frame();
    frame();
    REQUIRE( ui2::aim::notice_history_open() );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim F1 table notice history entry sits before all bindings and activates",
           "[aim][ui]" )
{
    // B4: catalog order, drawn order and every activation path (Enter, Space,
    // mouse) must agree on the one row immediately before all-bindings.
    const ui2::aim::aim_key_entry notice = ui2::aim::aim_key_table_notice_history();
    const ui2::aim::aim_key_entry all = ui2::aim::aim_key_table_all_bindings();
    CHECK( notice.id == ui2::aim::aim_key_id::notice_history );
    CHECK( notice.action == "通知历史…" );
    CHECK( all.id == ui2::aim::aim_key_id::all_bindings );
    CHECK( all.action == "全部键位…" );
    const std::vector<ui2::aim::aim_key_entry> catalog = ui2::aim::aim_key_catalog();
    REQUIRE( catalog.size() >= 2 );
    CHECK( catalog[catalog.size() - 1].id == ui2::aim::aim_key_id::all_bindings );
    CHECK( catalog[catalog.size() - 2].id == ui2::aim::aim_key_id::notice_history );
    CHECK_FALSE( ui2::aim::aim_key_handles( ui2::aim::aim_key_id::notice_history, {} ) );
    CHECK( ui2::aim::aim_keybar_text( {} ).find( "通知历史" ) == std::string::npos );

    ui2::shell::reset_session();
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    REQUIRE( add_tagged_item( you, "flashlight", "history_entry" ) != nullptr );
    ui2::aim::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();
    const aim_snapshot snap = build_aim_snapshot( you );
    const int row = aim_row_index_of( snap, "flashlight" );
    REQUIRE( row >= 0 );
    ui2::aim::select_row( snap, row );
    frame();

    io.AddKeyEvent( ImGuiKey_F1, true );
    frame();
    io.AddKeyEvent( ImGuiKey_F1, false );
    frame();
    REQUIRE( ui2::aim::aim_keys_help_open() );

    ImGuiWindow *table = nullptr;
    for( ImGuiWindow *window : ImGui::GetCurrentContext()->Windows ) {
        if( std::string( window->Name ).find( "键位表" ) != std::string::npos ) {
            table = window;
            break;
        }
    }
    REQUIRE( table != nullptr );
    const ui2::aim::aim_key_table_geometry geometry = ui2::aim::key_table_geometry();
    REQUIRE( geometry.valid );
    CHECK( geometry.notice_history.y1 <= geometry.footer.y0 );
    CHECK( geometry.notice_history.x0 >= geometry.window.x0 );
    CHECK( geometry.notice_history.x1 <= geometry.window.x1 );
    CHECK( geometry.notice_history.y0 >= geometry.window.y0 );
    CHECK( geometry.notice_history.y1 <= geometry.window.y1 );

    const std::string notice_label = std::string( notice.action ) + "##aimhelp_notice_history";
    const ImGuiID notice_id = table->GetID( notice_label.c_str() );
    REQUIRE( notice_id != 0 );
    const auto tab_to_notice = [&io, &frame, notice_id]() {
        for( int step = 0; step < 32; ++step ) {
            if( ImGui::GetCurrentContext()->NavId == notice_id ) {
                return true;
            }
            io.AddKeyEvent( ImGuiKey_Tab, true );
            frame();
            io.AddKeyEvent( ImGuiKey_Tab, false );
            frame();
        }
        return ImGui::GetCurrentContext()->NavId == notice_id;
    };
    REQUIRE( tab_to_notice() );
    CHECK( ImGui::GetCurrentContext()->NavCursorVisible );
    io.AddKeyEvent( ImGuiKey_Enter, true );
    frame();
    io.AddKeyEvent( ImGuiKey_Enter, false );
    frame();
    frame();
    CHECK( ui2::aim::notice_history_open() );
    CHECK_FALSE( ui2::aim::aim_keys_help_open() );
    CHECK( ui2::aim::is_open() );

    // Escape closes only the history overlay and returns to the same panel.
    io.AddKeyEvent( ImGuiKey_Escape, true );
    frame();
    io.AddKeyEvent( ImGuiKey_Escape, false );
    frame();
    CHECK_FALSE( ui2::aim::notice_history_open() );
    CHECK( ui2::aim::is_open() );

    // Space on the Tab-focused row opens the same overlay.
    io.AddKeyEvent( ImGuiKey_F1, true );
    frame();
    io.AddKeyEvent( ImGuiKey_F1, false );
    frame();
    REQUIRE( ui2::aim::aim_keys_help_open() );
    REQUIRE( tab_to_notice() );
    io.AddKeyEvent( ImGuiKey_Space, true );
    frame();
    io.AddKeyEvent( ImGuiKey_Space, false );
    frame();
    frame();
    CHECK( ui2::aim::notice_history_open() );
    CHECK_FALSE( ui2::aim::aim_keys_help_open() );

    io.AddKeyEvent( ImGuiKey_Escape, true );
    frame();
    io.AddKeyEvent( ImGuiKey_Escape, false );
    frame();
    CHECK_FALSE( ui2::aim::notice_history_open() );

    // A real mouse click on the drawn row opens it too.
    io.AddKeyEvent( ImGuiKey_F1, true );
    frame();
    io.AddKeyEvent( ImGuiKey_F1, false );
    frame();
    REQUIRE( ui2::aim::aim_keys_help_open() );
    const ui2::aim::aim_key_table_geometry mouse_geometry = ui2::aim::key_table_geometry();
    REQUIRE_FALSE( aim_rect_is_empty( mouse_geometry.notice_history ) );
    const float click_x = ( mouse_geometry.notice_history.x0 + mouse_geometry.notice_history.x1 ) *
                          0.5f;
    const float click_y = ( mouse_geometry.notice_history.y0 + mouse_geometry.notice_history.y1 ) *
                          0.5f;
    io.AddMousePosEvent( click_x, click_y );
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, true );
    frame();
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, false );
    frame();
    frame();
    CHECK( ui2::aim::notice_history_open() );
    CHECK_FALSE( ui2::aim::aim_keys_help_open() );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
    ui2::shell::reset_session();
}

TEST_CASE( "aim notice history leaves global bindings at the baseline", "[aim][ui]" )
{
    // B5: expected keys are copied once from baseline commit ae2e3098f0
    // (data/raw/keybindings/keybindings.json), never read back from the table
    // under test as its own expected value. One entry per sampled key.
    struct baseline_binding {
        const char *action;
        const char *key;
    };
    const baseline_binding baseline[] = {
        { "HELP_KEYBINDINGS", "?" },
        { "pause", "." },
        { "open", "o" },
        { "close", "c" },
        { "smash", "s" },
        { "examine", "e" },
        { "pickup", "g" },
        { "pickup_all", "," },
        { "grab", "G" },
        { "loot", "O" },
        { "butcher", "B" },
        { "inventory", "i" },
        { "compare", "I" },
        { "apply", "a" },
        { "wear", "W" },
        { "take_off", "T" },
        { "eat", "E" },
        { "fire", "f" },
        { "drop", "d" },
        { "map", "m" },
        { "messages", "P" },
        { "craft", "&" },
        { "wait", "|" },
        { "imgui_aim", "" },
    };
    const input_context default_mode( "DEFAULTMODE" );
    for( const baseline_binding &entry : baseline ) {
        INFO( "action " << entry.action );
        CHECK( default_mode.key_bound_to( entry.action, 0, false ) == entry.key );
    }
    CHECK( inp_mngr.get_first_char_for_action( "imgui_aim", "DEFAULTMODE" ) == 0 );

    // Opening notification history adds no global binding either.
    const std::string help_before = default_mode.get_desc( "HELP_KEYBINDINGS", 1 );
    ui2::aim::activate_key_table_notice_history();
    CHECK( default_mode.get_desc( "HELP_KEYBINDINGS", 1 ) == help_before );
    CHECK( inp_mngr.get_first_char_for_action( "imgui_aim", "DEFAULTMODE" ) == 0 );
    CHECK( action_ident( ACTION_KEYBINDINGS ) == "HELP_KEYBINDINGS" );
    ui2::aim::reset_session();
}

TEST_CASE( "aim notice history escape unwinds and closing the panel clears it",
           "[aim][ui]" )
{
    // B6 and B9: one Escape unwinds history -> panel; selection, checks and
    // scroll survive. Closing the panel to the map ends the session, so the
    // reopened panel starts with "暂无通知".
    ui2::shell::reset_session();
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    const char *types[] = { "lighter", "flashlight", "rag", "2x4", "hammer", "pockknife",
                            "wristwatch", "bottle_plastic", "water_clean", "bread",
                            "bologna", "glock_17", "hand_crank_charger", "backpack_hiking" };
    for( const char *type : types ) {
        REQUIRE( add_tagged_item( you, type, "history_session" ) != nullptr );
    }
    ui2::aim::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    frame();

    const aim_snapshot snap = build_aim_snapshot( you );
    REQUIRE( snap.rows.size() >= 10 );
    ui2::aim::select_row( snap, 2 );
    REQUIRE( ui2::aim::toggle_checked_row( snap, 4 ) );
    REQUIRE( ui2::aim::handle_key( SDLK_PAGEDOWN, false ) );
    frame();
    frame();
    const float scroll_before = ui2::aim::aim_list_scroll_y();
    const std::string selected_before = ui2::aim::selected_key();
    const int checked_before = ui2::aim::checked_count();
    REQUIRE( checked_before == 1 );
    REQUIRE_FALSE( selected_before.empty() );
    REQUIRE( scroll_before > 0.0f );

    // A real notification exists before the overlay opens.
    ui2::aim::post_status_notice_for_test( "history-entry" );
    io.AddKeyEvent( ImGuiKey_F1, true );
    frame();
    io.AddKeyEvent( ImGuiKey_F1, false );
    frame();
    REQUIRE( ui2::aim::aim_keys_help_open() );
    ui2::aim::activate_key_table_notice_history();
    frame();
    frame();
    REQUIRE( ui2::aim::notice_history_open() );
    CHECK_FALSE( ui2::aim::aim_keys_help_open() );
    CHECK( ui2::aim::is_open() );
    CHECK( ui2::aim::selected_key() == selected_before );
    CHECK( ui2::aim::checked_count() == checked_before );
    CHECK( ui2::aim::aim_list_scroll_y() == scroll_before );

    io.AddKeyEvent( ImGuiKey_Escape, true );
    frame();
    io.AddKeyEvent( ImGuiKey_Escape, false );
    frame();
    CHECK_FALSE( ui2::aim::notice_history_open() );
    CHECK_FALSE( ui2::aim::aim_keys_help_open() );
    CHECK( ui2::aim::is_open() );
    CHECK( ui2::aim::selected_key() == selected_before );
    CHECK( ui2::aim::checked_count() == checked_before );
    CHECK( ui2::aim::aim_list_scroll_y() == scroll_before );

    // B9: Escape from the panel returns to the map and clears the session log.
    REQUIRE( ui2::shell::handle_escape( false ) );
    CHECK_FALSE( ui2::aim::is_open() );
    CHECK( ui2::aim::notice_history_entries().empty() );
    CHECK_FALSE( ui2::aim::notice_history_truncated() );

    // Reopen the item panel: the history overlay must be empty.
    ui2::aim::set_open( true );
    frame();
    frame();
    ui2::aim::activate_key_table_notice_history();
    frame();
    frame();
    REQUIRE( ui2::aim::notice_history_open() );
    CHECK( ui2::aim::notice_history_entries().empty() );
    CHECK( ui2::aim::notice_history_shown_empty_text() == "暂无通知" );
    CHECK( ui2::aim::notice_history_shown_note().empty() );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
    ui2::shell::reset_session();
}

TEST_CASE( "aim notice history overlay silences row hotkeys", "[aim][ui]" )
{
    // B7: with the history overlay up, the letters that act on the focused row
    // (E eat, D drop, C container) and Enter use must not run any row action.
    ui2::shell::reset_session();
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    you.stomach.empty();
    you.set_stored_kcal( 0 );
    you.set_thirst( 0 );
    REQUIRE( add_tagged_item( you, "bread", "history_eat" ) != nullptr );
    REQUIRE( add_tagged_item( you, "backpack", "history_container" ) != nullptr );
    ui2::aim::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();
    const aim_snapshot snap = build_aim_snapshot( you );
    const int bread_row = aim_row_index_of( snap, "bread" );
    REQUIRE( bread_row >= 0 );
    ui2::aim::select_row( snap, bread_row );

    ImGuiWindow *list = aim_test_list_window();
    REQUIRE( list != nullptr );
    char row_label[32];
    std::snprintf( row_label, sizeof( row_label ), "##aim_row%d", bread_row );
    const ImGuiID row_id = ImHashStr( row_label, 0, list->ID );
    REQUIRE( row_id != 0 );
    ImGui::SetFocusID( row_id, list );
    ImGui::SetNavCursorVisible( true );
    frame();
    REQUIRE( aim_test_nav_id() == row_id );

    ui2::aim::post_status_notice_for_test( "history-entry" );
    ui2::aim::activate_key_table_notice_history();
    frame();
    frame();
    REQUIRE( ui2::aim::notice_history_open() );
    const std::string status_before = ui2::aim::status_text();
    CHECK_FALSE( ui2::aim::has_deferred_action() );
    CHECK( ui2::aim::last_hotkey_event().hotkey == ui2::aim::row_hotkey::none );

    for( const ImGuiKey key : { ImGuiKey_E, ImGuiKey_D, ImGuiKey_C, ImGuiKey_Enter } ) {
        io.AddKeyEvent( key, true );
        frame();
        io.AddKeyEvent( key, false );
        frame();
        CHECK_FALSE( ui2::aim::has_deferred_action() );
        CHECK( ui2::aim::last_hotkey_event().hotkey == ui2::aim::row_hotkey::none );
        CHECK( ui2::aim::status_text() == status_before );
        CHECK( count_avatar_items( you, "bread" ) == 1 );
        CHECK( ui2::aim::notice_history_open() );
    }

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
    ui2::shell::reset_session();
}

TEST_CASE( "aim notice history caps at 50 and shows its top note", "[aim][ui]" )
{
    // B8: empty state first, then 60 emitted notifications: only the newest 50
    // remain, newest first, and the overlay notes that older ones were dropped.
    ui2::shell::reset_session();
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    clear_avatar();
    ui2::aim::reset_session();
    ui2::aim::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();

    ui2::aim::activate_key_table_notice_history();
    frame();
    frame();
    REQUIRE( ui2::aim::notice_history_open() );
    CHECK( ui2::aim::notice_history_entries().empty() );
    CHECK( ui2::aim::notice_history_shown_empty_text() == "暂无通知" );
    CHECK( ui2::aim::notice_history_shown_note().empty() );
    CHECK_FALSE( ui2::aim::notice_history_truncated() );

    io.AddKeyEvent( ImGuiKey_Escape, true );
    frame();
    io.AddKeyEvent( ImGuiKey_Escape, false );
    frame();
    REQUIRE_FALSE( ui2::aim::notice_history_open() );

    const std::string long_notice =
        "超长通知原文完整保留不截断并自动换行：" + std::string( 240, 'x' );
    for( int i = 1; i <= 60; ++i ) {
        ui2::aim::post_status_notice_for_test(
            i == 60 ? long_notice : "notice-" + std::to_string( i ) );
    }
    const std::vector<std::string> entries = ui2::aim::notice_history_entries();
    REQUIRE( entries.size() == 50 );
    CHECK( entries.front() == long_notice );
    CHECK( entries[1] == "notice-59" );
    CHECK( entries.back() == "notice-11" );
    CHECK( std::ranges::find( entries, "notice-10" ) == entries.end() );
    CHECK( std::ranges::find( entries, "notice-1" ) == entries.end() );
    CHECK( ui2::aim::notice_history_truncated() );

    ui2::aim::activate_key_table_notice_history();
    frame();
    frame();
    REQUIRE( ui2::aim::notice_history_open() );
    CHECK( ui2::aim::notice_history_shown_note() == "仅保留最近 50 条" );
    CHECK( ui2::aim::notice_history_shown_empty_text().empty() );
    const aim_rect window = ui2::aim::notice_history_window();
    CHECK_FALSE( aim_rect_is_empty( window ) );
    const ImVec2 display = io.DisplaySize;
    CHECK( window.x0 >= 0.0f );
    CHECK( window.y0 >= 0.0f );
    CHECK( window.x1 <= display.x );
    CHECK( window.y1 <= display.y );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
    ui2::shell::reset_session();
}

TEST_CASE( "ui2 option defaults keep the current look", "[aim][ui]" )
{
    // Both settings ship with the values that reproduce today's behavior:
    // 100% text and a visible key bar.
    CHECK( get_option<std::string>( "UI2_FONT_SCALE" ) == "100" );
    CHECK( get_option<bool>( "UI2_KEYBAR" ) );
}

TEST_CASE( "ui2 font scale applies to FontScaleMain", "[aim][ui]" )
{
    CHECK( ui2::style::font_scale_percent( "100" ) == 100 );
    CHECK( ui2::style::font_scale_percent( "110" ) == 110 );
    CHECK( ui2::style::font_scale_percent( "125" ) == 125 );
    // Hand-edited or future values fall back to the current size.
    CHECK( ui2::style::font_scale_percent( "bogus" ) == 100 );

    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    CHECK( ui2::style::apply_font_scale( 100 ) == Approx( 1.0f ) );
    CHECK( ImGui::GetStyle().FontScaleMain == Approx( 1.0f ) );
    CHECK( ui2::style::apply_font_scale( 110 ) == Approx( 1.10f ) );
    CHECK( ImGui::GetStyle().FontScaleMain == Approx( 1.10f ) );
    CHECK( ui2::style::apply_font_scale( 125 ) == Approx( 1.25f ) );
    CHECK( ImGui::GetStyle().FontScaleMain == Approx( 1.25f ) );
    // Reapplying the same step must not multiply the live value.
    CHECK( ui2::style::apply_font_scale( 125 ) == Approx( 1.25f ) );
    CHECK( ImGui::GetStyle().FontScaleMain == Approx( 1.25f ) );
}

TEST_CASE( "ui2 key bar option hides the footer bar", "[aim][ui]" )
{
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    clear_avatar();
    ui2::aim::reset_session();
    ui2::aim::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    frame();
    // Default true draws the bar and records its rectangles.
    REQUIRE_FALSE( ui2::aim::aim_keybar_shown_text().empty() );
    REQUIRE( ui2::aim::keybar_geometry().valid );

    {
        override_option keybar( "UI2_KEYBAR", "false" );
        frame();
        CHECK( ui2::aim::aim_keybar_shown_text().empty() );
        CHECK_FALSE( ui2::aim::keybar_geometry().valid );
    }

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

namespace
{

/// The settings setters persist on purpose (a player change must reach
/// options.json), so a regression turns the write off while it runs.
struct settings_no_persist_guard {
    settings_no_persist_guard() {
        ui2::settings::set_persist_for_test( false );
    }
    ~settings_no_persist_guard() {
        ui2::settings::set_persist_for_test( true );
    }
    settings_no_persist_guard( const settings_no_persist_guard & ) = delete;
    auto operator=( const settings_no_persist_guard & ) -> settings_no_persist_guard & = delete;
};

} // namespace

TEST_CASE( "ui2 settings shell and key table entries share one state",
           "[aim][ui][settings]" )
{
    ui2::reset_session();
    const settings_no_persist_guard no_persist;
    override_option ui2( "IMGUI_PROTOTYPE", "true" );
    override_option keybar( "UI2_KEYBAR", "true" );

    REQUIRE_FALSE( ui2::settings::is_open() );
    // Entry A: the F10 shell bar.
    ui2::settings::open( ui2::settings::entry::shell );
    REQUIRE( ui2::settings::is_open() );
    ui2::settings::set_keybar_visible( false );
    CHECK_FALSE( ui2::settings::keybar_visible() );

    // Re-open through the item panel's F1 table: it shows the value entry A
    // wrote, because both read UI2_KEYBAR and nothing else.
    ui2::settings::close();
    CHECK_FALSE( ui2::settings::is_open() );
    ui2::aim::open_settings_from_key_table();
    REQUIRE( ui2::settings::is_open() );
    CHECK_FALSE( ui2::settings::keybar_visible() );
    CHECK_FALSE( get_option<bool>( "UI2_KEYBAR" ) );

    // And the reverse: a value written through the key-table entry is what the
    // shell entry reads after the overlay is closed and opened again.
    ui2::settings::set_ui2_enabled( false );
    ui2::settings::close();
    ui2::settings::open( ui2::settings::entry::shell );
    CHECK_FALSE( ui2::settings::ui2_enabled() );
    CHECK_FALSE( get_option<bool>( "IMGUI_PROTOTYPE" ) );
    // The disabled hint names the native re-entry path and the restart.
    const std::string hint = ui2::settings::ui2_disabled_hint();
    CHECK( hint.find( "IMGUI_PROTOTYPE" ) != std::string::npos );
    CHECK( hint.find( "graphics" ) != std::string::npos );
    CHECK( hint.find( "重启后生效" ) != std::string::npos );

    ui2::settings::close();
    ui2::reset_session();
}

namespace
{

/// The "player changed IMGUI_PROTOTYPE" marker is one bit in
/// config/ui2_prefs.json. Each marker test starts and ends with no marker, in
/// the throwaway user dir the test runner creates.
struct prototype_marker_guard {
    prototype_marker_guard() {
        std::error_code ignored;
        std::filesystem::remove( PATH_INFO::ui2_prefs(), ignored );
        cata_imgui::reset_prototype_explicit_for_test();
    }
    ~prototype_marker_guard() {
        std::error_code ignored;
        std::filesystem::remove( PATH_INFO::ui2_prefs(), ignored );
        cata_imgui::reset_prototype_explicit_for_test();
    }
    prototype_marker_guard( const prototype_marker_guard & ) = delete;
    auto operator=( const prototype_marker_guard & ) -> prototype_marker_guard & = delete;
};

} // namespace

TEST_CASE( "ui2 starts when the player never changed the option", "[ui][settings]" )
{
    const prototype_marker_guard clean;
    // Judgement A: CBN_IMGUI still forces the overlay on when the player never
    // touched IMGUI_PROTOTYPE, even if an older build left `false` in
    // options.json (that value was a serialized default, not a choice).
    CHECK( cata_imgui::prototype_enabled( /*env_hook=*/true, /*option_value=*/true,
                                          /*option_explicit=*/false ) );
    CHECK( cata_imgui::prototype_enabled( true, false, false ) );
    // Judgement C: no environment hook and no explicit choice keeps the shipped
    // default, which is on.
    CHECK( get_option<bool>( "IMGUI_PROTOTYPE" ) );
    CHECK( cata_imgui::prototype_enabled( false, true, false ) );
}

TEST_CASE( "ui2 explicit choice outranks CBN_IMGUI", "[ui][settings]" )
{
    // Judgement B: after an explicit off the stored value decides, so the
    // environment hook no longer turns the overlay back on.
    CHECK_FALSE( cata_imgui::prototype_enabled( /*env_hook=*/true, /*option_value=*/false,
                 /*option_explicit=*/true ) );
    CHECK_FALSE( cata_imgui::prototype_enabled( false, false, true ) );
    // An explicit choice that happens to match the default stays authoritative
    // in both directions.
    CHECK( cata_imgui::prototype_enabled( true, true, true ) );
    CHECK( cata_imgui::prototype_enabled( false, true, true ) );
}

TEST_CASE( "ui2 settings switch records an explicit player choice", "[ui][settings]" )
{
    ui2::reset_session();
    const prototype_marker_guard clean;
    const settings_no_persist_guard no_persist;
    override_option ui2( "IMGUI_PROTOTYPE", "true" );

    REQUIRE_FALSE( cata_imgui::prototype_explicitly_set() );
    // Exactly the setter the overlay's on/off radio calls.
    ui2::settings::set_ui2_enabled( false );
    CHECK_FALSE( get_option<bool>( "IMGUI_PROTOTYPE" ) );
    CHECK( cata_imgui::prototype_explicitly_set() );
    // Judgement B judged on the value the option store now holds: the overlay
    // itself records the choice, and the startup decision honours it.
    CHECK_FALSE( cata_imgui::prototype_enabled(
                     /*env_hook=*/true, get_option<bool>( "IMGUI_PROTOTYPE" ),
                     cata_imgui::prototype_explicitly_set() ) );

    ui2::settings::set_ui2_enabled( true );
    CHECK( cata_imgui::prototype_enabled( true, get_option<bool>( "IMGUI_PROTOTYPE" ),
                                          cata_imgui::prototype_explicitly_set() ) );
}

TEST_CASE( "ui2 explicit choice survives a restart", "[ui][settings]" )
{
    const prototype_marker_guard clean;
    REQUIRE_FALSE( cata_imgui::prototype_explicitly_set() );

    cata_imgui::mark_prototype_explicit( /*persist=*/true );
    // Forget the in-memory cache: that is the state a new process is in before
    // init() runs, so the marker has to come back from the file.
    cata_imgui::reset_prototype_explicit_for_test();
    CHECK( cata_imgui::prototype_explicitly_set() );
    // And the decision after that restart still ignores CBN_IMGUI.
    CHECK_FALSE( cata_imgui::prototype_enabled( true, false,
                 cata_imgui::prototype_explicitly_set() ) );
}

namespace
{

/// Temporary disk state for tests that exercise the real options save path:
/// restores config/options.json byte-for-byte (or removes it if it did not
/// exist) so the throwaway test user dir is left as it was found.
struct options_file_guard {
    std::string path = PATH_INFO::options();
    bool existed = false;
    std::string content;

    options_file_guard() {
        std::ifstream in( path, std::ios::binary );
        existed = in.good();
        if( existed ) {
            std::ostringstream buffer;
            buffer << in.rdbuf();
            content = buffer.str();
        }
    }
    ~options_file_guard() {
        if( existed ) {
            std::ofstream out( path, std::ios::binary | std::ios::trunc );
            out << content;
        } else {
            std::error_code ignored;
            std::filesystem::remove( path, ignored );
        }
    }
    options_file_guard( const options_file_guard & ) = delete;
    auto operator=( const options_file_guard & ) -> options_file_guard & = delete;
};

auto options_file_has_value( const std::string &option_name, const std::string &value ) -> bool
{
    std::ifstream in( PATH_INFO::options(), std::ios::binary );
    std::string line;
    while( std::getline( in, line ) ) {
        if( line.find( "\"name\": \"" + option_name + "\"" ) != std::string::npos ) {
            return line.find( "\"value\": \"" + value + "\"" ) != std::string::npos;
        }
    }
    return false;
}

} // namespace

TEST_CASE( "native graphics IMGUI_PROTOTYPE toggle persists and stays explicit",
           "[options][ui][settings]" )
{
    const prototype_marker_guard clean_marker;
    const options_file_guard clean_options;
    override_option ui2( "IMGUI_PROTOTYPE", "false" );

    REQUIRE_FALSE( get_option<bool>( "IMGUI_PROTOTYPE" ) );
    REQUIRE_FALSE( cata_imgui::prototype_explicitly_set() );

    // Same activation path the native Options -> Graphics page uses for
    // Enter/click (CONFIRM), LEFT and RIGHT.
    CHECK( get_options().apply_option_action( "IMGUI_PROTOTYPE", "CONFIRM" ) );
    CHECK( get_option<bool>( "IMGUI_PROTOTYPE" ) );
    CHECK( get_options().apply_option_action( "IMGUI_PROTOTYPE", "LEFT" ) );
    CHECK_FALSE( get_option<bool>( "IMGUI_PROTOTYPE" ) );
    CHECK( get_options().apply_option_action( "IMGUI_PROTOTYPE", "RIGHT" ) );
    CHECK( get_option<bool>( "IMGUI_PROTOTYPE" ) );
    CHECK( get_options().apply_option_action( "IMGUI_PROTOTYPE", "CONFIRM" ) );
    CHECK_FALSE( get_option<bool>( "IMGUI_PROTOTYPE" ) );
    CHECK( get_options().apply_option_action( "IMGUI_PROTOTYPE", "CONFIRM" ) );
    REQUIRE( get_option<bool>( "IMGUI_PROTOTYPE" ) );

    // Same save + marker write as confirming "Save changes?" on the page.
    REQUIRE( get_options().commit_option_changes( /*ui2_toggle_changed=*/true ) );
    CHECK( options_file_has_value( "IMGUI_PROTOTYPE", "true" ) );

    // A restart reads the explicit marker and the stored true value; the
    // marker records the choice without pinning the option to its old value.
    cata_imgui::reset_prototype_explicit_for_test();
    CHECK( cata_imgui::prototype_explicitly_set() );
    CHECK( cata_imgui::prototype_enabled( false, get_option<bool>( "IMGUI_PROTOTYPE" ),
                                          cata_imgui::prototype_explicitly_set() ) );

    // Changing it back through the same native path must persist false, not
    // leave the explicit marker stuck at the previous true choice.
    REQUIRE( get_options().apply_option_action( "IMGUI_PROTOTYPE", "CONFIRM" ) );
    REQUIRE_FALSE( get_option<bool>( "IMGUI_PROTOTYPE" ) );
    REQUIRE( get_options().commit_option_changes( /*ui2_toggle_changed=*/true ) );
    CHECK( options_file_has_value( "IMGUI_PROTOTYPE", "false" ) );
    CHECK_FALSE( cata_imgui::prototype_enabled( false, get_option<bool>( "IMGUI_PROTOTYPE" ),
                 cata_imgui::prototype_explicitly_set() ) );
}

TEST_CASE( "ui2 settings font scale reaches FontScaleMain immediately",
           "[aim][ui][settings]" )
{
    ui2::reset_session();
    const settings_no_persist_guard no_persist;
    override_option scale( "UI2_FONT_SCALE", "100" );
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );

    CHECK( ui2::settings::font_scale_percent() == 100 );
    ui2::settings::set_font_scale_percent( 110 );
    CHECK( ui2::settings::font_scale_percent() == 110 );
    CHECK( get_option<std::string>( "UI2_FONT_SCALE" ) == "110" );
    CHECK( ImGui::GetStyle().FontScaleMain == Approx( 1.10f ) );
    ui2::settings::set_font_scale_percent( 125 );
    CHECK( ui2::settings::font_scale_percent() == 125 );
    CHECK( ImGui::GetStyle().FontScaleMain == Approx( 1.25f ) );
    // A value outside the option's own three steps is rejected by the option,
    // not clamped by a second table in the overlay.
    ui2::settings::set_font_scale_percent( 140 );
    CHECK( ui2::settings::font_scale_percent() == 125 );
    ui2::settings::set_font_scale_percent( 100 );
    CHECK( ImGui::GetStyle().FontScaleMain == Approx( 1.0f ) );
}

TEST_CASE( "ui2 settings key bar switch hides the drawn footer bar",
           "[aim][ui][settings]" )
{
    ui2::reset_session();
    const settings_no_persist_guard no_persist;
    override_option keybar( "UI2_KEYBAR", "true" );
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    clear_avatar();
    ui2::aim::reset_session();
    ui2::aim::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    frame();
    REQUIRE_FALSE( ui2::aim::aim_keybar_shown_text().empty() );
    REQUIRE( ui2::aim::keybar_geometry().valid );

    ui2::settings::set_keybar_visible( false );
    frame();
    CHECK( ui2::aim::aim_keybar_shown_text().empty() );
    CHECK_FALSE( ui2::aim::keybar_geometry().valid );

    ui2::settings::set_keybar_visible( true );
    frame();
    CHECK_FALSE( ui2::aim::aim_keybar_shown_text().empty() );
    CHECK( ui2::aim::keybar_geometry().valid );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "ui2 settings escape closes only the overlay and keeps panel state",
           "[aim][ui][settings]" )
{
    ui2::reset_session();
    const settings_no_persist_guard no_persist;
    override_option keybar( "UI2_KEYBAR", "true" );
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    clear_avatar();
    avatar &you = get_avatar();
    const char *types[] = { "lighter", "flashlight", "rag", "2x4", "hammer", "pockknife",
                            "wristwatch", "bottle_plastic", "water_clean", "bread",
                            "bologna", "glock_17", "hand_crank_charger", "backpack_hiking" };
    for( const char *type : types ) {
        REQUIRE( add_tagged_item( you, type, "ui2set" ) != nullptr );
    }
    ui2::aim::reset_session();
    ui2::aim::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ui2::settings::draw();
        ImGui::EndFrame();
    };
    frame();

    const aim_snapshot snap = build_aim_snapshot( you );
    REQUIRE( snap.rows.size() >= 10 );
    ui2::aim::select_row( snap, 2 );
    REQUIRE( ui2::aim::toggle_checked_row( snap, 4 ) );
    // Scroll away from the top so "unchanged" is a real assertion.
    REQUIRE( ui2::aim::handle_key( SDLK_PAGEDOWN, false ) );
    frame();
    frame();
    const float scroll_before = ui2::aim::aim_list_scroll_y();
    const std::string selected_before = ui2::aim::selected_key();
    const int checked_before = ui2::aim::checked_count();
    REQUIRE( checked_before == 1 );
    REQUIRE_FALSE( selected_before.empty() );
    REQUIRE( scroll_before > 0.0f );

    // The F1 table entry and the F10 shell entry open the same overlay.
    ui2::aim::open_settings_from_key_table();
    REQUIRE( ui2::settings::is_open() );
    frame();
    REQUIRE( ui2::settings::overlay_geometry().valid );

    // Esc closes the settings layer only: no panel switch, no selection, check
    // or scroll move.
    CHECK( ui2::settings::handle_escape( false ) );
    CHECK_FALSE( ui2::settings::is_open() );
    frame();
    CHECK( ui2::aim::selected_key() == selected_before );
    CHECK( ui2::aim::checked_count() == checked_before );
    CHECK( ui2::aim::aim_list_scroll_y() == scroll_before );
    CHECK( ui2::shell::active() == ui2::shell::panel::aim );
    CHECK( ui2::aim::is_open() );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "ui2 settings overlay stays inside both reference displays",
           "[aim][ui][settings]" )
{
    ui2::reset_session();
    const settings_no_persist_guard no_persist;
    override_option scale( "UI2_FONT_SCALE", "125" );
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    ui2::style::apply_font_scale( 125 );

    // 1366 -> 1920 -> 1366: the overlay stays open across the change, so this is
    // the runtime resize case, not two first launches. A size latched on open
    // would keep the 1920 geometry and hang off the smaller screen.
    const ImVec2 displays[] = { ImVec2( 1366.0f, 768.0f ), ImVec2( 1920.0f, 1080.0f ),
                                ImVec2( 1366.0f, 768.0f ) };
    ui2::settings::set_open( true );
    for( const ImVec2 &display : displays ) {
        io.DisplaySize = display;
        // Two frames: the first measures the content, the second applies the
        // height it needs. That is the real draw order, not a test-only resize.
        for( int i = 0; i < 2; ++i ) {
            ImGui::NewFrame();
            ui2::settings::draw();
            ImGui::EndFrame();
        }
        const ui2::settings::overlay_rect rect = ui2::settings::overlay_geometry();
        REQUIRE( rect.valid );
        INFO( "display " << display.x << "x" << display.y );
        // Fully on screen on both sides: no clipped title, no cut-off radio row.
        CHECK( rect.x0 >= 0.0f );
        CHECK( rect.y0 >= 0.0f );
        CHECK( rect.x1 <= display.x );
        CHECK( rect.y1 <= display.y );
        // Every line is drawn, not left behind a scrollbar.
        CHECK_FALSE( rect.clipped );
        // And the item list keeps a usable share of the screen.
        CHECK( rect.x0 > display.x * 0.50f );
        CHECK( rect.y0 > display.y * 0.25f );
    }
    ui2::settings::reset_session();
}

TEST_CASE( "ui2 overlay requests never exceed the 1366x768 draw space",
           "[ui][layout]" )
{
    const auto margin = ui2::layout::panel_margin;
    const ImVec2 displays[] = { ImVec2( 1366.0f, 768.0f ), ImVec2( 1920.0f, 1080.0f ) };
    const float scales[] = { 1.0f, 1.25f };
    for( const ImVec2 &display : displays ) {
        for( const float scale : scales ) {
            INFO( "display " << display.x << "x" << display.y << " scale " << scale );
            const ImVec2 overlay =
                ui2::layout::settings_overlay_size( display, scale );
            CHECK( overlay.x <= display.x - 2.0f * margin );
            CHECK( overlay.y <= display.y - 2.0f * margin );
            CHECK( overlay.x > 0.0f );
            CHECK( overlay.y > 0.0f );

            const ImVec2 table = ui2::layout::key_table_size( display, scale );
            CHECK( table.x <= display.x - 2.0f * margin );
            CHECK( table.y <= display.y - 2.0f * margin );
            CHECK( table.x > 0.0f );
            CHECK( table.y > 0.0f );

            // A taller content request is clamped by the display, not by the
            // design constant: 1366x768 with a two-line hint cannot ask for more
            // than the screen it is pinned into.
            const ImVec2 grown = ui2::layout::settings_overlay_size( display, scale, 5000.0f );
            CHECK( grown.y <= display.y - 2.0f * margin );
        }
    }
    // 1920x1080 keeps the design sizes: the fix for 1366 must not shrink the
    // screen the panels were designed on.
    const ImVec2 large = ImVec2( 1920.0f, 1080.0f );
    CHECK( ui2::layout::key_table_size( large, 1.0f ).x == 600.0f );
    CHECK( ui2::layout::key_table_size( large, 1.0f ).y == 620.0f );
    CHECK( ui2::layout::settings_overlay_size( large, 1.0f ).x == 520.0f );
    CHECK( ui2::layout::settings_overlay_size( large, 1.0f ).y == 340.0f );
    // 125% text on the same screen grows the request instead of keeping 600 px.
    CHECK( ui2::layout::key_table_size( large, 1.25f ).x == 750.0f );
    CHECK( ui2::layout::key_table_size( large, 1.25f ).y == 775.0f );
}

TEST_CASE( "F1 key table fits 1366x768 and re-centres after a runtime resize",
           "[aim][ui][layout]" )
{
    ui2::reset_session();
    const settings_no_persist_guard no_persist;
    override_option scale( "UI2_FONT_SCALE", "125" );
    override_option keybar( "UI2_KEYBAR", "true" );
    clear_avatar();
    avatar &you = get_avatar();
    const char *types[] = { "lighter", "flashlight", "rag", "2x4", "hammer", "pockknife",
                            "wristwatch", "bottle_plastic", "water_clean", "bread" };
    for( const char *type : types ) {
        REQUIRE( add_tagged_item( you, type, "ui2layout" ) != nullptr );
    }
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    const auto check_table = []( const ImVec2 &display ) {
        const ui2::aim::aim_key_table_geometry table = ui2::aim::key_table_geometry();
        REQUIRE( table.valid );
        INFO( "display " << display.x << "x" << display.y
              << " table " << table.window.x0 << "," << table.window.y0 << "-"
              << table.window.x1 << "," << table.window.y1
              << " widest row " << table.widest_row << " of " << table.row_width );
        // The whole table is on screen: the settings button and the close hint
        // at the bottom are reachable, not cut by the bottom edge.
        CHECK( table.window.x0 >= 0.0f );
        CHECK( table.window.y0 >= 0.0f );
        CHECK( table.window.x1 <= display.x );
        CHECK( table.window.y1 <= display.y );
        // The scrolling body stays inside the table.
        CHECK( table.body.x0 >= table.window.x0 );
        CHECK( table.body.y0 >= table.window.y0 );
        CHECK( table.body.x1 <= table.window.x1 );
        CHECK( table.body.y1 <= table.window.y1 );
        // Taller rows scroll (by design); a row wider than the body is clipped
        // text the player cannot scroll to, so that must never happen.
        CHECK( table.widest_row <= table.row_width );
    };

    // Case (a): a pure 1366x768 start, 125% then 100% text.
    {
        aim_imgui_test_context imgui;
        REQUIRE( imgui.valid() );
        ImGuiIO &io = ImGui::GetIO();
        ui2::style::apply_font_scale( 125 );
        ui2::aim::reset_session();
        ui2::aim::set_open( true );
        io.DisplaySize = ImVec2( 1366.0f, 768.0f );
        frame();
        frame();
        io.AddKeyEvent( ImGuiKey_F1, true );
        frame();
        io.AddKeyEvent( ImGuiKey_F1, false );
        frame();
        REQUIRE( ui2::aim::aim_keys_help_open() );
        check_table( io.DisplaySize );

        // 100% text on 1366x768 keeps the design 600x620 and still fits.
        ui2::style::apply_font_scale( 100 );
        frame();
        check_table( io.DisplaySize );
        const ui2::aim::aim_key_table_geometry at_100 = ui2::aim::key_table_geometry();
        CHECK( at_100.window.x1 - at_100.window.x0 == 600.0f );
        CHECK( at_100.window.y1 - at_100.window.y0 == 620.0f );

        // Closing the table drops its rectangles instead of leaving stale ones.
        io.AddKeyEvent( ImGuiKey_Escape, true );
        frame();
        io.AddKeyEvent( ImGuiKey_Escape, false );
        frame();
        CHECK_FALSE( ui2::aim::aim_keys_help_open() );
        CHECK_FALSE( ui2::aim::key_table_geometry().valid );
        ui2::aim::set_open( false );
        ui2::aim::reset_session();
    }

    // Case (b): a session that starts at 1920x1080, opens the table there, and
    // is then shrunk to 1366x768 with the table still open. ImGui only positions
    // a popup on the frame it appears and clamps position, not size, so the
    // remembered 1920 anchor put the bottom edge (and the settings button) past
    // the 768 px screen. A fresh context makes this the real first appearance.
    {
        aim_imgui_test_context imgui;
        REQUIRE( imgui.valid() );
        ImGuiIO &io = ImGui::GetIO();
        ui2::style::apply_font_scale( 125 );
        ui2::aim::reset_session();
        ui2::aim::set_open( true );
        io.DisplaySize = ImVec2( 1920.0f, 1080.0f );
        frame();
        frame();
        io.AddKeyEvent( ImGuiKey_F1, true );
        frame();
        io.AddKeyEvent( ImGuiKey_F1, false );
        frame();
        REQUIRE( ui2::aim::aim_keys_help_open() );
        check_table( io.DisplaySize );

        // Shrink while the table is open, then grow and shrink again: its size
        // and centre follow the draw space every frame.
        io.DisplaySize = ImVec2( 1366.0f, 768.0f );
        frame();
        check_table( io.DisplaySize );
        io.DisplaySize = ImVec2( 1920.0f, 1080.0f );
        frame();
        check_table( io.DisplaySize );
        io.DisplaySize = ImVec2( 1366.0f, 768.0f );
        frame();
        check_table( io.DisplaySize );

        ui2::aim::set_open( false );
        ui2::aim::reset_session();
    }
}

TEST_CASE( "aim key bar and key table show only handled keys", "[aim][ui]" )
{
    // The catalog is the only key list: every group is present and the table
    // has the required >=15 keys.
    const std::vector<ui2::aim::aim_key_entry> catalog = ui2::aim::aim_key_catalog();
    CHECK( catalog.size() >= 15 );
    for( const ui2::aim::aim_key_group group :
         { ui2::aim::aim_key_group::nav, ui2::aim::aim_key_group::row_action,
           ui2::aim::aim_key_group::batch, ui2::aim::aim_key_group::search_panel } ) {
        CHECK( std::ranges::any_of( catalog, [group]( const ui2::aim::aim_key_entry &entry ) {
            return entry.group == group;
        } ) );
    }

    const ui2::aim::aim_keybar_context contexts[] = {
        {},
        { .row_selected = true, .focused_row = true, .row_activation = true },
        { .row_selected = true, .checked = 2, .focused_row = true, .row_activation = true },
        { .row_selected = true, .checked = 2, .search_focused = true },
    };
    for( const ui2::aim::aim_keybar_context &context : contexts ) {
        const std::vector<ui2::aim::aim_key_entry> shown =
            ui2::aim::aim_keybar_entries( context );
        CHECK( !shown.empty() );
        // Fixed group order: a context change only adds/removes entries inside
        // its own group; the line never re-shuffles between groups.
        const auto group_rank = []( ui2::aim::aim_key_group group ) {
            switch( group ) {
                case ui2::aim::aim_key_group::nav:
                    return 0;
                case ui2::aim::aim_key_group::row_action:
                    return 1;
                case ui2::aim::aim_key_group::batch:
                    return 2;
                case ui2::aim::aim_key_group::search_panel:
                    return 3;
            }
            return 3;
        };
        int last_rank = -1;
        for( const ui2::aim::aim_key_entry &entry : shown ) {
            const int rank = group_rank( entry.group );
            CHECK( rank >= last_rank );
            last_rank = rank;
        }
        for( const ui2::aim::aim_key_entry &entry : shown ) {
            // Every displayed row is the catalog's own record, not a second
            // constant written next to the renderer.
            const ui2::aim::aim_key_entry canonical = ui2::aim::aim_key_by_id( entry.id );
            CHECK( canonical.label == entry.label );
            CHECK( canonical.action == entry.action );
            CHECK( canonical.group == entry.group );
            CHECK( ui2::aim::aim_key_handles( entry.id, context ) );
            switch( entry.group ) {
                case ui2::aim::aim_key_group::nav:
                    // Same resolver handle_key() consumes the event with.
                    CHECK( ui2::aim::aim_nav_action_for_key( entry.sdl_key ) == entry.nav );
                    break;
                case ui2::aim::aim_key_group::row_action:
                    // Every row entry is a real letter with a resolver mapping;
                    // "letters act on the row" is a table note, not a fake key.
                    CHECK( entry.hotkey != ui2::aim::row_hotkey::none );
                    CHECK( ui2::aim::aim_row_hotkey_for_imgui_key( entry.imgui_key ) ==
                           entry.hotkey );
                    break;
                case ui2::aim::aim_key_group::batch: {
                    CHECK( entry.ctrl );
                    const bool is_all = entry.imgui_key == ImGuiKey_A;
                    const bool is_move = entry.imgui_key == ImGuiKey_Enter;
                    const bool all_or_move = is_all || is_move;
                    CHECK( all_or_move );
                    break;
                }
                case ui2::aim::aim_key_group::search_panel: {
                    const bool is_help =
                        entry.id == ui2::aim::aim_key_id::help_keys &&
                        entry.imgui_key == ImGuiKey_F1;
                    const bool is_dismiss =
                        entry.id == ui2::aim::aim_key_id::dismiss &&
                        entry.imgui_key == ImGuiKey_Escape;
                    const bool help_or_dismiss = is_help || is_dismiss;
                    CHECK( help_or_dismiss );
                    break;
                }
            }
        }
        // And the other direction: a catalog key the context says is handled is
        // shown, so the bar cannot quietly hide a key that still works.
        for( const ui2::aim::aim_key_entry &entry : catalog ) {
            if( !ui2::aim::aim_key_handles( entry.id, context ) ) {
                continue;
            }
            CHECK( std::ranges::any_of( shown,
                                        [&entry]( const ui2::aim::aim_key_entry &row ) {
                return row.id == entry.id;
            } ) );
        }
    }

    // Drive the navigation keys through the real event-layer handler: each key
    // the bar lists must be recorded as handled.
    ui2::aim::reset_session();
    ui2::aim::set_open( true );
    for( const ui2::aim::aim_key_entry &entry :
         ui2::aim::aim_keybar_entries( {} ) ) {
        if( entry.group != ui2::aim::aim_key_group::nav ) {
            continue;
        }
        REQUIRE( ui2::aim::handle_key( entry.sdl_key, false ) );
        CHECK( ui2::aim::last_handled_key() == entry.id );
        ui2::aim::take_nav_request();
    }

    // Drive every row letter and Enter through a real drawn panel with the ring
    // on a row, each in a fresh ImGui context so a popup cannot leak forward.
    const auto drive_row_key = []( const ui2::aim::aim_key_entry &entry ) {
        // Cleanup runs even when a REQUIRE below fails, so a missing item or a
        // focus mismatch cannot leak an open panel into the next iteration.
        struct panel_cleanup {
            ~panel_cleanup() {
                ui2::aim::set_open( false );
                ui2::aim::reset_session();
            }
        } cleanup;
        clear_avatar();
        ui2::aim::reset_session();
        avatar &you = get_avatar();
        REQUIRE( add_tagged_item( you, "flashlight", "kbd" ) != nullptr );
        REQUIRE( add_tagged_item( you, "bread", "kbd" ) != nullptr );
        REQUIRE( add_tagged_item( you, "backpack", "kbd" ) != nullptr );
        REQUIRE( add_tagged_item( you, "jeans", "kbd" ) != nullptr );
        ui2::aim::set_open( true );

        aim_imgui_test_context imgui;
        REQUIRE( imgui.valid() );
        ImGuiIO &io = ImGui::GetIO();
        const auto frame = []() {
            ImGui::NewFrame();
            ui2::aim::draw();
            ImGui::EndFrame();
        };
        frame();
        const aim_snapshot snap = build_aim_snapshot( you );
        const int row = aim_row_index_of( snap, "flashlight" );
        REQUIRE( row >= 0 );
        ui2::aim::select_row( snap, row );
        frame();

        ImGuiWindow *list = nullptr;
        for( ImGuiWindow *window : ImGui::GetCurrentContext()->Windows ) {
            if( window->ParentWindow != nullptr &&
                std::string( window->Name ).find( "aim_list" ) != std::string::npos ) {
                list = window;
                break;
            }
        }
        REQUIRE( list != nullptr );
        char row_label[32];
        std::snprintf( row_label, sizeof( row_label ), "##aim_row%d", row );
        const ImGuiID row_id = ImHashStr( row_label, 0, list->ID );
        REQUIRE( row_id != 0 );
        ImGui::SetFocusID( row_id, list );
        ImGui::SetNavCursorVisible( true );
        frame();
        REQUIRE( ImGui::GetCurrentContext()->NavId == row_id );

        io.AddKeyEvent( static_cast<ImGuiKey>( entry.imgui_key ), true );
        frame();
        io.AddKeyEvent( static_cast<ImGuiKey>( entry.imgui_key ), false );
        frame();
        CHECK( ui2::aim::last_handled_key() == entry.id );
        if( entry.hotkey != ui2::aim::row_hotkey::none ) {
            CHECK( ui2::aim::last_hotkey_event().hotkey == entry.hotkey );
        }
        ui2::aim::set_open( false );
        ui2::aim::reset_session();
    };

    for( const ui2::aim::aim_key_entry &entry : catalog ) {
        if( entry.group != ui2::aim::aim_key_group::row_action ||
            entry.imgui_key == 0 ) {
            continue;
        }
        drive_row_key( entry );
    }

    ui2::aim::reset_session();
}

TEST_CASE( "aim key bar hides keys the dispatch cannot run", "[aim][ui]" )
{
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    REQUIRE( add_tagged_item( you, "flashlight", "kbd" ) != nullptr );
    REQUIRE( add_tagged_item( you, "bread", "kbd" ) != nullptr );
    REQUIRE( add_tagged_item( you, "jeans", "kbd" ) != nullptr );
    ui2::aim::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    const auto find_window = []( const char *part ) -> ImGuiWindow * {
        for( ImGuiWindow *window : ImGui::GetCurrentContext()->Windows ) {
            if( std::string( window->Name ).find( part ) != std::string::npos ) {
                return window;
            }
        }
        return nullptr;
    };

    frame();
    const aim_snapshot snap = build_aim_snapshot( you );
    const int row = aim_row_index_of( snap, "flashlight" );
    REQUIRE( row >= 0 );
    ui2::aim::select_row( snap, row );
    frame();

    // Positive control: ring on the row, so the bar advertises and dispatches
    // the action keys.
    ImGuiWindow *list_window = find_window( "aim_list" );
    REQUIRE( list_window != nullptr );
    char row_label[32];
    std::snprintf( row_label, sizeof( row_label ), "##aim_row%d", row );
    const ImGuiID row_id = ImHashStr( row_label, 0, list_window->ID );
    ImGui::SetFocusID( row_id, list_window );
    ImGui::SetNavCursorVisible( true );
    frame();
    CHECK( ui2::aim::aim_keybar_shown_text().find( "W 穿" ) != std::string::npos );

    // Toolbar button owns the ring: no row is focused, so no row letter is
    // dispatched and the bar must stop advertising them. Navigation and Ctrl+A
    // still work and stay listed.
    ImGuiWindow *toolbar_window = find_window( "新版 AIM" );
    REQUIRE( toolbar_window != nullptr );
    const ImGuiID toolbar_button_id = ImHashStr( "装备/容器", 0, toolbar_window->ID );
    ImGui::SetFocusID( toolbar_button_id, toolbar_window );
    ImGui::SetNavCursorVisible( true );
    frame();
    CHECK( ImGui::GetCurrentContext()->NavId == toolbar_button_id );
    const std::string toolbar_bar = ui2::aim::aim_keybar_shown_text();
    CHECK( toolbar_bar.find( "W 穿" ) == std::string::npos );
    for( const ui2::aim::aim_key_entry &entry : ui2::aim::aim_key_catalog() ) {
        if( entry.group == ui2::aim::aim_key_group::row_action &&
            entry.hotkey != ui2::aim::row_hotkey::use ) {
            CHECK( toolbar_bar.find( entry.label + " " ) == std::string::npos );
        }
    }
    CHECK( toolbar_bar.find( "↑ 上移" ) != std::string::npos );
    CHECK( toolbar_bar.find( "Ctrl+A 全选" ) != std::string::npos );

    const ui2::aim::aim_key_id before_w = ui2::aim::last_handled_key();
    io.AddKeyEvent( ImGuiKey_W, true );
    frame();
    io.AddKeyEvent( ImGuiKey_W, false );
    frame();
    CHECK( ui2::aim::last_handled_key() == before_w );

    // Ctrl+A is still advertised here and really fires.
    io.AddKeyEvent( ImGuiMod_Ctrl, true );
    io.AddKeyEvent( ImGuiKey_A, true );
    frame();
    io.AddKeyEvent( ImGuiKey_A, false );
    io.AddKeyEvent( ImGuiMod_Ctrl, false );
    frame();
    CHECK( ui2::aim::last_handled_key() == ui2::aim::aim_key_id::batch_select_all );

    // The ground window takes focus: the aim panel no longer owns the keyboard,
    // so its row actions and Ctrl+A disappear from the bar and do not fire.
    ui2::aim::set_ground_open_for_test( true );
    frame();
    ImGuiWindow *ground = find_window( "aim_ground" );
    REQUIRE( ground != nullptr );
    ImGui::NewFrame();
    ImGui::SetWindowFocus( ground->Name );
    ui2::aim::draw();
    ImGui::EndFrame();
    const std::string ground_bar = ui2::aim::aim_keybar_shown_text();
    CHECK( ground_bar.find( "W 穿" ) == std::string::npos );
    CHECK( ground_bar.find( "Ctrl+A" ) == std::string::npos );
    CHECK( ground_bar.find( "↑ 上移" ) != std::string::npos );

    const ui2::aim::aim_key_id before_ground_w = ui2::aim::last_handled_key();
    io.AddKeyEvent( ImGuiKey_W, true );
    frame();
    io.AddKeyEvent( ImGuiKey_W, false );
    frame();
    CHECK( ui2::aim::last_handled_key() == before_ground_w );
    ui2::aim::set_ground_open_for_test( false );

    // No selection at all: the row group is empty and a bare letter cannot run.
    ui2::aim::reset_session();
    ui2::aim::set_open( true );
    frame();
    CHECK( ui2::aim::aim_keybar_shown_text().find( "W 穿" ) == std::string::npos );
    CHECK_FALSE( ui2::aim::has_last_handled_key() );
    io.AddKeyEvent( ImGuiKey_W, true );
    frame();
    io.AddKeyEvent( ImGuiKey_W, false );
    frame();
    CHECK_FALSE( ui2::aim::has_last_handled_key() );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim different long names keep separate rows", "[aim][snapshot][ui]" )
{
    // Two different long-named items must stay two rows. Row identity is the
    // item stack, never the display name, so a name that both truncate to the
    // same prefix can never merge them into one line.
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    add_items( you, "AID_bio_climate", 1 );
    add_items( you, "AID_bio_geiger", 1 );

    const aim_snapshot snap = build_aim_snapshot( you );
    REQUIRE( snap.rows.size() == 2 );
    CHECK( snap.rows[0].type_id.str() != snap.rows[1].type_id.str() );
    CHECK( snap.rows[0].name != snap.rows[1].name );
    CHECK( snap.rows[0].stack_index != snap.rows[1].stack_index );

    ui2::aim::set_open( true );
    ImGui::NewFrame();
    ui2::aim::draw();
    const int drawn_rows = ui2::aim::drawn_row_count_for_test();
    ImGui::EndFrame();
    CHECK( drawn_rows == 2 );

    // The keyboard path must show the full, untruncated name. The drawn move
    // block is the selected row's own panel, so selecting through the list's
    // path is enough; no pointer is involved.
    const int climate_idx = aim_row_index_of( snap, "AID_bio_climate" );
    REQUIRE( climate_idx >= 0 );
    ImGui::NewFrame();
    ui2::aim::select_row( snap, climate_idx );
    ui2::aim::draw();
    ImGui::EndFrame();
    const ui2::aim::aim_move_panel_state moved = ui2::aim::move_panel_state();
    CHECK( moved.valid );
    CHECK( moved.visible );
    CHECK( moved.row_name.find( "Internal Climate Control CBM installation data" ) !=
           std::string::npos );
    CHECK( moved.row_name.find( "…" ) == std::string::npos );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim row name fitter truncates inside the column width", "[aim][ui]" )
{
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGui::NewFrame();

    const std::string long_name =
        "Internal Climate Control CBM installation data with a deliberately long tail";
    const float column_width = 310.0f;
    const std::string shown =
        ui2::aim::fit_row_name_for_width( long_name, column_width );
    REQUIRE( shown.size() < long_name.size() );
    REQUIRE( shown.ends_with( "…" ) );
    CHECK( ImGui::CalcTextSize( shown.c_str() ).x <= column_width );

    // A name that already fits is returned untouched: the ellipsis is only for
    // the rows the column would clip.
    CHECK( ui2::aim::fit_row_name_for_width( "rag", column_width ) == "rag" );
    ImGui::EndFrame();
}

TEST_CASE( "aim truncated-name tooltip waits for the 0.3 s rest", "[aim][ui]" )
{
    ui2::aim::aim_row_hover_timer timer;
    const std::string climate_key = "B|AID_bio_climate|0|";
    const std::string geiger_key = "B|AID_bio_geiger|1|";

    // The first frame only starts the clock.
    CHECK_FALSE( ui2::aim::aim_row_tooltip_ready( timer, climate_key, true, 10.0 ) );
    // Just short of the threshold stays silent.
    CHECK_FALSE( ui2::aim::aim_row_tooltip_ready( timer, climate_key, true, 10.29 ) );
    // Reaching 0.3 s is enough (the criterion is ">=").
    CHECK( ui2::aim::aim_row_tooltip_ready( timer, climate_key, true, 10.30 ) );
    CHECK( ui2::aim::aim_row_tooltip_ready( timer, climate_key, true, 10.31 ) );

    // Moving to another truncated row restarts the wait.
    CHECK_FALSE( ui2::aim::aim_row_tooltip_ready( timer, geiger_key, true, 10.5 ) );
    CHECK_FALSE( ui2::aim::aim_row_tooltip_ready( timer, geiger_key, true, 10.75 ) );
    CHECK( ui2::aim::aim_row_tooltip_ready( timer, geiger_key, true, 10.80 ) );

    // Leaving clears the timer, and an untruncated row never arms it.
    CHECK_FALSE( ui2::aim::aim_row_tooltip_ready( timer, {}, true, 11.0 ) );
    CHECK( timer.key.empty() );
    CHECK_FALSE( ui2::aim::aim_row_tooltip_ready( timer, climate_key, false, 11.0 ) );
    CHECK( timer.key.empty() );
}

TEST_CASE( "aim truncated-name tooltip follows the real hover path", "[aim][ui]" )
{
    // The timer unit test above proves the threshold maths in isolation. This
    // test drives the drawn panel with a real ImGui pointer position so the
    // hover gate (`IsItemHovered` on the row Selectable) is exercised too: a
    // tooltip that never appears because the hover condition was wrong fails
    // here, while one that never appears on the real machine only because the
    // injected pointer never reached ImGui still passes.
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    add_items( you, "AID_bio_climate", 1 );
    const aim_snapshot snap = build_aim_snapshot( you );
    const int idx = aim_row_index_of( snap, "AID_bio_climate" );
    REQUIRE( idx >= 0 );
    ui2::aim::set_open( true );

    bool tooltip_drawn = false;
    const auto draw_frame = [&]( bool have_pointer, float x, float y ) {
        if( have_pointer ) {
            io.AddMousePosEvent( x, y );
        }
        ImGui::NewFrame();
        ui2::aim::draw();
        tooltip_drawn = false;
        for( ImGuiWindow *window : ImGui::GetCurrentContext()->Windows ) {
            if( ( window->Flags & ImGuiWindowFlags_Tooltip ) != 0 && window->Active ) {
                tooltip_drawn = true;
                break;
            }
        }
        ImGui::EndFrame();
    };

    draw_frame( false, 0.0f, 0.0f );
    draw_frame( false, 0.0f, 0.0f );

    const aim_row_band band = ui2::aim::drawn_row_band_for_test( idx );
    REQUIRE( band.row == idx );
    const float pointer_x = 300.0f;
    const float pointer_y = ( band.hit_top + band.hit_bottom ) * 0.5f;

    // Pointer enters the row: the first frame starts the rest, nothing is shown
    // yet, and the row must be the item ImGui really hovers.
    draw_frame( true, pointer_x, pointer_y );
    CHECK_FALSE( tooltip_drawn );
    for( int frame = 0; frame < 10; ++frame ) {
        draw_frame( true, pointer_x, pointer_y );
    }
    // 10 frames at 1/60 s is 0.167 s: still short of the 0.3 s rest.
    CHECK_FALSE( tooltip_drawn );
    for( int frame = 0; frame < 10; ++frame ) {
        draw_frame( true, pointer_x, pointer_y );
    }
    // 20 frames at 1/60 s is 0.333 s: the tooltip must be up.
    CHECK( tooltip_drawn );

    // Leaving the row clears it on the next frame.
    draw_frame( true, pointer_x, 60.0f );
    CHECK_FALSE( tooltip_drawn );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim checkbox mouse focus keeps Space on the check", "[aim][ui]" )
{
    // Real-machine workflow: click the checkbox, then press Space. ImGui gives
    // a clicked item keyboard focus, so the check must toggle and Space must
    // never fall through to the row's use action. The existing focus-matrix
    // test reaches the checkbox by Tab; this one reaches it the way a player
    // does.
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    REQUIRE( add_tagged_item( you, "flashlight", "space_click" ) != nullptr );
    const aim_snapshot snap = build_aim_snapshot( you );
    const int idx = aim_row_index_of( snap, "flashlight" );
    REQUIRE( idx >= 0 );
    ui2::aim::set_open( true );

    const auto draw_frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    draw_frame();
    draw_frame();

    ImGuiWindow *list = nullptr;
    for( ImGuiWindow *window : ImGui::GetCurrentContext()->Windows ) {
        if( window->ParentWindow != nullptr &&
            std::string( window->Name ).find( "aim_list" ) != std::string::npos ) {
            list = window;
            break;
        }
    }
    REQUIRE( list != nullptr );

    const aim_row_band band = ui2::aim::drawn_row_band_for_test( idx );
    REQUIRE( band.row == idx );
    const float checkbox_x = list->Pos.x + list->WindowPadding.x +
                             ImGui::GetFrameHeight() * 0.5f;
    const float checkbox_y = ( band.row_top + band.row_bottom ) * 0.5f;

    // Click the checkbox: press focuses it, release toggles it.
    io.AddMousePosEvent( checkbox_x, checkbox_y );
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, true );
    draw_frame();
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, false );
    draw_frame();
    REQUIRE( ui2::aim::checked_count() == 1 );

    char chk_label[32];
    std::snprintf( chk_label, sizeof( chk_label ), "##aim_chk%d", idx );
    const ImGuiID chk_id = ImHashStr( chk_label, 0, list->ID );
    CHECK( ImGui::GetCurrentContext()->NavId == chk_id );

    // Space on the focused checkbox toggles only the check.
    io.AddKeyEvent( ImGuiKey_Space, true );
    draw_frame();
    io.AddKeyEvent( ImGuiKey_Space, false );
    draw_frame();

    CHECK( ui2::aim::checked_count() == 0 );
    CHECK( ui2::aim::last_hotkey_event().hotkey == ui2::aim::row_hotkey::none );
    CHECK_FALSE( ui2::aim::has_deferred_action() );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

TEST_CASE( "aim checkbox stays navigable and clickable under worn rows", "[aim][ui]" )
{
    // r19c looked like "the checkbox has no Tab stop and the mouse cannot check
    // it" while the unit tests were green. The live list starts with worn rows,
    // which submit a placeholder instead of a checkbox; the old fixture only had
    // backpack rows, so the two never met. This test reproduces the real list
    // shape (a worn row above a backpack row, the order build_aim_snapshot
    // produces) and proves the backpack checkbox is still reached by Tab, still
    // focused as a one-square control, and still checked by a real mouse click
    // that the panel's manual row hit table does not own.
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    REQUIRE_FALSE( you.wear_item( item::spawn( "jeans" ), false ) );
    REQUIRE( add_tagged_item( you, "flashlight", "under_worn" ) != nullptr );

    const aim_snapshot snap = build_aim_snapshot( you );
    const aim_filter_view view = aim_filter_rows( snap, "", "" );
    REQUIRE( view.rows.size() >= 2 );
    const auto worn_at = std::ranges::find_if( view.rows, [&snap]( std::size_t i ) {
        return snap.rows[i].source == aim_row_source::worn;
    } );
    const auto backpack_at = std::ranges::find_if( view.rows, [&snap]( std::size_t i ) {
        return snap.rows[i].source == aim_row_source::backpack;
    } );
    REQUIRE( worn_at != view.rows.end() );
    REQUIRE( backpack_at != view.rows.end() );
    // The live bug reproduces only while the worn row is drawn above the
    // backpack row; pin that shape so the test cannot silently drift back to an
    // all-backpack fixture.
    REQUIRE( std::distance( view.rows.begin(), worn_at ) <
             std::distance( view.rows.begin(), backpack_at ) );
    const int worn_idx = static_cast<int>( *worn_at );
    const int backpack_idx = static_cast<int>( *backpack_at );
    ui2::aim::set_open( true );

    const auto draw_frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    draw_frame();
    draw_frame();

    ImGuiWindow *list = aim_test_list_window();
    REQUIRE( list != nullptr );
    char worn_row_label[32];
    std::snprintf( worn_row_label, sizeof( worn_row_label ), "##aim_row%d", worn_idx );
    char chk_label[32];
    std::snprintf( chk_label, sizeof( chk_label ), "##aim_chk%d", backpack_idx );
    const ImGuiID worn_row_id = aim_test_item_id( worn_row_label );
    const ImGuiID chk_id = aim_test_item_id( chk_label );
    REQUIRE( worn_row_id != 0 );
    REQUIRE( chk_id != 0 );

    // Forward Tab from the top of the list, through the worn row (which has no
    // checkbox), must reach the backpack checkbox. The row's nav rect and the
    // checkbox's one-square nav rect are both real ImGui items.
    std::vector<ImGuiID> focus_order;
    const auto position_of = [&focus_order]( ImGuiID id ) -> int {
        const auto found = std::ranges::find( focus_order, id );
        return found == focus_order.end() ? -1
               : static_cast<int>( found - focus_order.begin() );
    };
    for( int step = 0; step < 96 && position_of( chk_id ) < 0; ++step ) {
        io.AddKeyEvent( ImGuiKey_Tab, true );
        draw_frame();
        io.AddKeyEvent( ImGuiKey_Tab, false );
        draw_frame();
        focus_order.push_back( aim_test_nav_id() );
    }
    REQUIRE( position_of( chk_id ) >= 0 );
    CHECK( position_of( worn_row_id ) >= 0 );
    CHECK( position_of( worn_row_id ) < position_of( chk_id ) );

    const aim_nav_focus focus = aim_test_nav_focus();
    REQUIRE( focus.id == chk_id );
    CHECK( focus.cursor_visible );
    CHECK( focus.in_list );
    CHECK( focus.rect_size.x <= ImGui::GetFrameHeight() * 2.0f );

    // Space on the focused checkbox toggles only the check.
    io.AddKeyEvent( ImGuiKey_Space, true );
    draw_frame();
    io.AddKeyEvent( ImGuiKey_Space, false );
    draw_frame();
    REQUIRE( ui2::aim::checked_count() == 1 );
    CHECK( ui2::aim::last_hotkey_event().hotkey == ui2::aim::row_hotkey::none );
    CHECK_FALSE( ui2::aim::has_deferred_action() );

    // A real click on the drawn checkbox toggles it back. The panel's manual row
    // hit table must not own that point, so the toggle can only come from the
    // ImGui checkbox itself; this is what separates a control from a painted
    // square with a hand-written hit test.
    const aim_row_band band = ui2::aim::drawn_row_band_for_test( backpack_idx );
    REQUIRE( band.row == backpack_idx );
    const float checkbox_x = list->Pos.x + list->WindowPadding.x +
                             ImGui::GetFrameHeight() * 0.5f;
    const float checkbox_y = ( band.row_top + band.row_bottom ) * 0.5f;
    CHECK( aim_hit_test( ui2::aim::hit_table_for_test(), checkbox_x, checkbox_y ).kind ==
           aim_hit_kind::none );

    io.AddMousePosEvent( checkbox_x, checkbox_y );
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, true );
    draw_frame();
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, false );
    draw_frame();
    CHECK( ui2::aim::checked_count() == 0 );
    CHECK( aim_test_nav_id() == chk_id );

    ui2::aim::set_open( false );
    ui2::aim::reset_session();
}

// ---------------------------------------------------------------------------
// Gear panel key discovery: the bar, the F1 table and the dispatch read one
// catalog and one gate, exactly like the item and pickup panels.
// ---------------------------------------------------------------------------

TEST_CASE( "gear key bar follows selection and slot", "[ui][gear]" )
{
    const auto contains = []( const std::string & text, const char *needle ) {
        return text.find( needle ) != std::string::npos;
    };
    const auto in_order = []( const std::string & text,
                              std::initializer_list<const char *> parts ) {
        std::size_t at = 0;
        for( const char *part : parts ) {
            const std::size_t found = text.find( part, at );
            if( found == std::string::npos ) {
                return false;
            }
            at = found + std::strlen( part );
        }
        return true;
    };

    // No rows: navigation and row actions are hidden, the panel keys stay.
    const std::string idle = ui2::gear::keybar_text( {} );
    CHECK( contains( idle, "F1 键位表" ) );
    CHECK( contains( idle, "F10 隐藏界面" ) );
    CHECK_FALSE( contains( idle, "↑ 上移" ) );
    CHECK_FALSE( contains( idle, "W 持握" ) );

    // A top-level backpack armor: wield, wear, use and drop are advertised.
    const ui2::gear::keybar_context backpack{
        .has_rows = true, .has_selection = true, .selected_armor = true,
        .selected_backpack = true,
    };
    const std::string backpack_text = ui2::gear::keybar_text( backpack );
    CHECK( in_order( backpack_text, { "↑ 上移", "↓ 下移", "W 持握", "E 穿上", "Enter 使用",
                                      "D 丢下", "F1 键位表", "F10 隐藏界面" } ) );
    CHECK( backpack_text.find( "W 持握" ) != std::string::npos );
    CHECK_FALSE( contains( backpack_text, "U 收起" ) );
    CHECK_FALSE( contains( backpack_text, "T 卸下" ) );
    CHECK_FALSE( contains( backpack_text, "G 取出" ) );

    // A worn slot keeps wield (the button exists for worn rows too) and swaps
    // wear for take-off.
    const std::string worn_text = ui2::gear::keybar_text(
    { .has_rows = true, .has_selection = true, .selected_worn = true } );
    CHECK( contains( worn_text, "W 持握" ) );
    CHECK( contains( worn_text, "T 卸下" ) );
    CHECK( contains( worn_text, "Enter 使用" ) );
    CHECK_FALSE( contains( worn_text, "E 穿上" ) );
    CHECK_FALSE( contains( worn_text, "D 丢下" ) );

    // A wielded slot offers put-away, not wield.
    const std::string held_text = ui2::gear::keybar_text(
    { .has_rows = true, .has_selection = true, .selected_wielded = true } );
    CHECK( contains( held_text, "U 收起" ) );
    CHECK_FALSE( contains( held_text, "W 持握" ) );

    // A nested child only offers taking it out; a liquid child cannot be taken.
    const std::string child_text = ui2::gear::keybar_text(
    { .has_rows = true, .has_selection = true, .selected_parented = true } );
    CHECK( contains( child_text, "G 取出" ) );
    CHECK_FALSE( contains( child_text, "W 持握" ) );
    CHECK_FALSE( contains( child_text, "Enter 使用" ) );
    const std::string liquid_text = ui2::gear::keybar_text(
    { .has_rows = true, .has_selection = true, .selected_parented = true,
      .selected_liquid = true } );
    CHECK_FALSE( contains( liquid_text, "G 取出" ) );

    // The open F1 table owns the keyboard: only its own keys remain.
    const std::string help_text = ui2::gear::keybar_text(
    { .has_rows = true, .has_selection = true, .selected_backpack = true,
      .help_open = true } );
    CHECK( contains( help_text, "F1 键位表" ) );
    CHECK( contains( help_text, "Esc 关闭键位表" ) );
    CHECK_FALSE( contains( help_text, "↑ 上移" ) );
    CHECK_FALSE( contains( help_text, "W 持握" ) );

    // Group order is fixed: every shown entry keeps its catalog position, so a
    // context change can only add or remove rows, never re-shuffle them.
    const std::vector<ui2::gear::key_entry> catalog = ui2::gear::key_catalog();
    std::size_t previous = 0;
    for( const ui2::gear::key_entry &shown : ui2::gear::keybar_entries( backpack ) ) {
        const auto found = std::ranges::find( catalog, shown.id,
                                              &ui2::gear::key_entry::id );
        REQUIRE( found != catalog.end() );
        const auto position = static_cast<std::size_t>(
                                  std::distance( catalog.begin(), found ) );
        CHECK( position >= previous );
        previous = position;
    }
}

TEST_CASE( "gear F1 key table keeps selection and scroll", "[ui][gear]" )
{
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );

    clear_avatar();
    ui2::gear::reset_session();
    avatar &you = get_avatar();
    for( int i = 0; i < 40; ++i ) {
        REQUIRE( add_tagged_item( you, "rag", "gear_kbd_" + std::to_string( i ) ) != nullptr );
    }
    ui2::gear::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::gear::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();
    REQUIRE( ui2::gear::selected_index() == 0 );

    // Navigate far enough that the list really scrolls, otherwise "unchanged"
    // would pass even if the table had reset the view to the top.
    for( int i = 0; i < 25; ++i ) {
        REQUIRE( ui2::gear::handle_key( SDLK_DOWN, false, false ) );
    }
    frame();
    frame();
    frame();
    const int selected_before = ui2::gear::selected_index();
    const float scroll_before = ui2::gear::list_scroll_y();
    REQUIRE( selected_before == 25 );
    REQUIRE( scroll_before > 0.0f );
    REQUIRE_FALSE( ui2::gear::keybar_shown_text().empty() );

    // F1 opens the table without touching the selected slot or the scroll.
    REQUIRE( ui2::gear::handle_key( SDLK_F1, false, false ) );
    frame();
    frame();
    CHECK( ui2::gear::keys_help_open() );
    CHECK( ui2::gear::selected_index() == selected_before );
    CHECK( ui2::gear::list_scroll_y() == scroll_before );

    // Esc closes only the table; the panel state survives.
    REQUIRE( ui2::gear::handle_key( SDLK_ESCAPE, false, false ) );
    frame();
    frame();
    CHECK_FALSE( ui2::gear::keys_help_open() );
    CHECK( ui2::gear::selected_index() == selected_before );
    CHECK( ui2::gear::list_scroll_y() == scroll_before );

    ui2::gear::set_open( false );
    ui2::gear::reset_session();
}

TEST_CASE( "gear key bar and dispatch share one predicate", "[ui][gear]" )
{
    const std::vector<ui2::gear::key_entry> catalog = ui2::gear::key_catalog();
    // 12 real keys plus the table-only all-bindings row.
    CHECK( catalog.size() == 13 );
    CHECK( catalog.back().id == ui2::gear::key_id::all_bindings );
    const auto real_keys = static_cast<std::size_t>( std::ranges::count_if(
                               catalog, []( const ui2::gear::key_entry & entry ) {
        return entry.id != ui2::gear::key_id::all_bindings;
    } ) );
    CHECK( real_keys == 12 );

    // The catalog is also the event-layer key map: every real key has one
    // distinct SDL key, and the table-only row has none.
    std::vector<int> sdl_keys;
    for( const ui2::gear::key_entry &entry : catalog ) {
        if( entry.id == ui2::gear::key_id::all_bindings ) {
            CHECK( entry.sdl_key == 0 );
            continue;
        }
        CHECK( entry.sdl_key != 0 );
        CHECK( std::ranges::find( sdl_keys, entry.sdl_key ) == sdl_keys.end() );
        sdl_keys.push_back( entry.sdl_key );
    }
    CHECK( sdl_keys.size() == real_keys );

    const ui2::gear::key_entry footer = ui2::gear::key_table_all_bindings();
    CHECK( footer.id == ui2::gear::key_id::all_bindings );
    CHECK( footer.action == ui2::all_bindings::action_text() );
    CHECK( footer.hint == ui2::all_bindings::hint_text() );

    const ui2::gear::keybar_context contexts[] = {
        {},
        { .has_rows = true },
        { .has_rows = true, .has_selection = true, .selected_backpack = true },
        { .has_rows = true, .has_selection = true, .selected_armor = true,
          .selected_backpack = true },
        { .has_rows = true, .has_selection = true, .selected_worn = true },
        { .has_rows = true, .has_selection = true, .selected_wielded = true },
        { .has_rows = true, .has_selection = true, .selected_parented = true },
        { .has_rows = true, .has_selection = true, .selected_parented = true,
          .selected_liquid = true },
        { .has_rows = true, .has_selection = true, .selected_backpack = true,
          .help_open = true },
    };
    for( const ui2::gear::keybar_context &context : contexts ) {
        const std::vector<ui2::gear::key_entry> bar =
            ui2::gear::keybar_entries( context );
        for( const ui2::gear::key_entry &entry : catalog ) {
            const bool listed = std::ranges::any_of( bar,
            [&entry]( const ui2::gear::key_entry & shown ) {
                return shown.id == entry.id;
            } );
            // The bar, the gate and the dispatch agree for every catalog row in
            // every context: no second key list can drift from the dispatch.
            CHECK( listed == ui2::gear::key_handles( entry.id, context ) );
            CHECK( listed == ( ui2::gear::key_dispatch_effect( entry.id, context ) !=
                               ui2::gear::key_effect::none ) );
        }
        // The all-bindings row is table-only in every context.
        CHECK( std::ranges::find( bar, ui2::gear::key_id::all_bindings,
                                  &ui2::gear::key_entry::id ) == bar.end() );
    }

    // The footer goes through the shared request; reopening ends the pending
    // state and raises the gear table again, one layer back.
    ui2::gear::reset_session();
    ui2::gear::activate_key_table_all_bindings();
    CHECK( ui2::gear::all_bindings_pending() );
    ui2::gear::reopen_key_table_after_all_bindings();
    CHECK_FALSE( ui2::gear::all_bindings_pending() );
}

// ---------------------------------------------------------------------------
// Item panel (i) right-click context menu, item 226 R1-R9.
// ---------------------------------------------------------------------------

namespace
{

struct aim_context_menu_cleanup {
    ~aim_context_menu_cleanup() {
        ui2::aim::set_open( false );
        ui2::aim::reset_session();
    }
};

template<typename Frame>
auto aim_context_right_click( ImGuiIO &io, float x, float y, Frame &&frame ) -> void
{
    io.AddMousePosEvent( x, y );
    io.AddMouseButtonEvent( ImGuiMouseButton_Right, true );
    frame();
    io.AddMouseButtonEvent( ImGuiMouseButton_Right, false );
    frame();
}

template<typename Frame>
auto aim_context_left_click( ImGuiIO &io, float x, float y, Frame &&frame ) -> void
{
    io.AddMousePosEvent( x, y );
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, true );
    frame();
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, false );
    frame();
}

auto aim_context_row_rect( const aim_snapshot &snap, int row ) -> aim_rect
{
    if( row < 0 || row >= static_cast<int>( snap.rows.size() ) ) {
        return {};
    }
    const std::string key = aim_row_key( snap.rows[static_cast<std::size_t>( row )] );
    for( const aim_hit_row_rect &entry : ui2::aim::hit_table_for_test().rows ) {
        if( entry.row_key == key ) {
            return entry.rect;
        }
    }
    return {};
}

auto aim_context_item_named( const ui2::aim::aim_context_menu_state &menu,
                             const char *action_id ) -> const ui2::aim::aim_row_action_state *
{
    for( const ui2::aim::aim_row_action_state &item : menu.items ) {
        if( item.action_id == action_id ) {
            return &item;
        }
    }
    return nullptr;
}

auto aim_context_key( ImGuiIO &io, ImGuiKey key, auto &&frame ) -> void
{
    io.AddKeyEvent( key, true );
    frame();
    io.AddKeyEvent( key, false );
    frame();
}

} // namespace

TEST_CASE( "aim context menu shares the inline strip action list", "[aim][ui]" )
{
    aim_context_menu_cleanup cleanup;
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    REQUIRE_FALSE( you.wear_item( item::spawn( "jeans" ), false ) );
    REQUIRE_FALSE( you.wear_item( item::spawn( "backpack" ), false ) );
    REQUIRE( add_tagged_item( you, "rag", "context_target" ) != nullptr );
    ui2::aim::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();

    const aim_snapshot snap = build_aim_snapshot( you );
    const int rag_idx = aim_row_index_of( snap, "rag" );
    REQUIRE( rag_idx >= 0 );
    const aim_rect rag_rect = aim_context_row_rect( snap, rag_idx );
    REQUIRE_FALSE( aim_rect_is_empty( rag_rect ) );
    const float click_x = ( rag_rect.x0 + rag_rect.x1 ) * 0.5f;
    const float click_y = ( rag_rect.y0 + rag_rect.y1 ) * 0.5f;
    aim_context_right_click( io, click_x, click_y, frame );

    CHECK( ui2::aim::selected_index() == rag_idx );
    const ui2::aim::aim_context_menu_state &menu =
        ui2::aim::context_menu_state_for_test();
    REQUIRE( menu.open );
    REQUIRE( menu.valid );
    const std::string rag_key = aim_row_key( snap.rows[static_cast<std::size_t>( rag_idx )] );
    CHECK( menu.row_key == rag_key );
    CHECK( menu.pointer.x0 == Approx( click_x ).margin( 1.0f ) );
    CHECK( menu.pointer.y0 == Approx( click_y ).margin( 1.0f ) );

    const std::vector<ui2::aim::aim_row_action_state> strip =
        ui2::aim::inline_row_actions_for_test( rag_key );
    const char *expected_ids[] = { "use", "eat", "wear", "takeoff", "drop", "container" };
    REQUIRE( strip.size() == std::size( expected_ids ) );
    REQUIRE( menu.items.size() == strip.size() );
    for( std::size_t i = 0; i < strip.size(); ++i ) {
        INFO( "action index " << i );
        CHECK( strip[i].action_id == expected_ids[i] );
        CHECK( menu.items[i].action_id == strip[i].action_id );
        CHECK( menu.items[i].label == strip[i].label );
        CHECK( menu.items[i].enabled == strip[i].enabled );
        CHECK( menu.items[i].reason == strip[i].reason );
    }
    CHECK( menu.cancel_visible );
    const ui2::aim::aim_row_action_state *rag_container =
        aim_context_item_named( menu, "container" );
    REQUIRE( rag_container != nullptr );
    CHECK( rag_container->enabled );

    // Close the menu and repeat on a worn row: the disabled container item must
    // stay present with the exact reason the inline strip reports.
    aim_context_key( io, ImGuiKey_Escape, frame );
    REQUIRE_FALSE( ui2::aim::context_menu_state_for_test().open );
    const int jeans_idx = aim_row_index_of( snap, "jeans" );
    REQUIRE( jeans_idx >= 0 );
    const aim_rect jeans_rect = aim_context_row_rect( snap, jeans_idx );
    REQUIRE_FALSE( aim_rect_is_empty( jeans_rect ) );
    aim_context_right_click( io, ( jeans_rect.x0 + jeans_rect.x1 ) * 0.5f,
                             ( jeans_rect.y0 + jeans_rect.y1 ) * 0.5f, frame );
    CHECK( ui2::aim::selected_index() == jeans_idx );
    const ui2::aim::aim_context_menu_state &worn_menu =
        ui2::aim::context_menu_state_for_test();
    REQUIRE( worn_menu.open );
    const std::string jeans_key =
        aim_row_key( snap.rows[static_cast<std::size_t>( jeans_idx )] );
    const std::vector<ui2::aim::aim_row_action_state> worn_strip =
        ui2::aim::inline_row_actions_for_test( jeans_key );
    REQUIRE( worn_strip.size() == std::size( expected_ids ) );
    REQUIRE( worn_menu.items.size() == worn_strip.size() );
    for( std::size_t i = 0; i < worn_strip.size(); ++i ) {
        INFO( "worn action index " << i );
        CHECK( worn_menu.items[i].action_id == worn_strip[i].action_id );
        CHECK( worn_menu.items[i].enabled == worn_strip[i].enabled );
        CHECK( worn_menu.items[i].reason == worn_strip[i].reason );
    }
    const ui2::aim::aim_row_action_state *worn_container =
        aim_context_item_named( worn_menu, "container" );
    REQUIRE( worn_container != nullptr );
    CHECK_FALSE( worn_container->enabled );
    CHECK_FALSE( worn_container->reason.empty() );
    const std::vector<ui2::aim::aim_row_action_state> disabled_strip_items =
        ui2::aim::inline_row_actions_for_test( jeans_key );
    const auto strip_container = std::ranges::find(
                                     disabled_strip_items, std::string( "container" ),
                                     &ui2::aim::aim_row_action_state::action_id );
    REQUIRE( strip_container != disabled_strip_items.end() );
    CHECK_FALSE( strip_container->enabled );
    CHECK( worn_container->reason == strip_container->reason );
}

TEST_CASE( "aim context menu container item opens the container picker", "[aim][ui]" )
{
    aim_context_menu_cleanup cleanup;
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    REQUIRE_FALSE( you.wear_item( item::spawn( "backpack" ), false ) );
    item *container = nullptr;
    for( item *worn : you.worn.as_vector() ) {
        if( worn != nullptr && worn->typeId() == itype_id( "backpack" ) ) {
            container = worn;
            break;
        }
    }
    REQUIRE( container != nullptr );
    REQUIRE( add_tagged_item( you, "rag", "move_to_bag" ) != nullptr );
    ui2::aim::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();

    const aim_snapshot snap = build_aim_snapshot( you );
    const int rag_idx = aim_row_index_of( snap, "rag" );
    REQUIRE( rag_idx >= 0 );
    const aim_rect rag_rect = aim_context_row_rect( snap, rag_idx );
    REQUIRE_FALSE( aim_rect_is_empty( rag_rect ) );
    aim_context_right_click( io, ( rag_rect.x0 + rag_rect.x1 ) * 0.5f,
                             ( rag_rect.y0 + rag_rect.y1 ) * 0.5f, frame );
    REQUIRE( ui2::aim::context_menu_state_for_test().open );
    const ui2::aim::aim_row_action_state *container_item =
        aim_context_item_named( ui2::aim::context_menu_state_for_test(), "container" );
    REQUIRE( container_item != nullptr );
    REQUIRE( container_item->enabled );
    REQUIRE_FALSE( aim_rect_is_empty( container_item->rect ) );
    aim_context_left_click( io, ( container_item->rect.x0 + container_item->rect.x1 ) * 0.5f,
                            ( container_item->rect.y0 + container_item->rect.y1 ) * 0.5f, frame );
    // The menu closes and the picker opens on the following frame.
    frame();
    CHECK_FALSE( ui2::aim::context_menu_state_for_test().open );
    bool picker_open = false;
    ImGui::NewFrame();
    ui2::aim::draw();
    picker_open = ImGui::IsPopupOpen( "", ImGuiPopupFlags_AnyPopupId |
                                      ImGuiPopupFlags_AnyPopupLevel );
    ImGui::EndFrame();
    REQUIRE( picker_open );

    io.AddKeyEvent( ImGuiKey_Enter, true );
    frame();
    io.AddKeyEvent( ImGuiKey_Enter, false );
    frame();
    REQUIRE( ui2::aim::has_deferred_action() );
    REQUIRE( ui2::aim::take_deferred_action() );
    finish_activity( you );
    const std::vector<item *> contents = container->contents.all_items_top();
    const bool moved = std::ranges::any_of( contents, []( const item *it ) {
        return it != nullptr && it->typeId() == itype_id( "rag" );
    } );
    CHECK( moved );
}

TEST_CASE( "aim context menu drop item still asks for confirmation", "[aim][ui]" )
{
    aim_context_menu_cleanup cleanup;
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    REQUIRE( add_tagged_item( you, "rag", "context_drop" ) != nullptr );
    ui2::aim::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();

    const aim_snapshot snap = build_aim_snapshot( you );
    const int rag_idx = aim_row_index_of( snap, "rag" );
    REQUIRE( rag_idx >= 0 );
    const aim_rect rag_rect = aim_context_row_rect( snap, rag_idx );
    REQUIRE_FALSE( aim_rect_is_empty( rag_rect ) );
    aim_context_right_click( io, ( rag_rect.x0 + rag_rect.x1 ) * 0.5f,
                             ( rag_rect.y0 + rag_rect.y1 ) * 0.5f, frame );
    REQUIRE( ui2::aim::context_menu_state_for_test().open );
    const ui2::aim::aim_row_action_state *drop_item =
        aim_context_item_named( ui2::aim::context_menu_state_for_test(), "drop" );
    REQUIRE( drop_item != nullptr );
    REQUIRE( drop_item->enabled );
    aim_context_left_click( io, ( drop_item->rect.x0 + drop_item->rect.x1 ) * 0.5f,
                            ( drop_item->rect.y0 + drop_item->rect.y1 ) * 0.5f, frame );
    frame();
    CHECK_FALSE( ui2::aim::context_menu_state_for_test().open );
    CHECK( ui2::aim::status_text().find( "请确认丢下" ) != std::string::npos );
    CHECK_FALSE( ui2::aim::has_deferred_action() );
    CHECK( count_avatar_items( you, "rag" ) == 1 );
    bool confirm_open = false;
    ImGui::NewFrame();
    ui2::aim::draw();
    confirm_open = ImGui::IsPopupOpen( "", ImGuiPopupFlags_AnyPopupId |
                                       ImGuiPopupFlags_AnyPopupLevel );
    ImGui::EndFrame();
    REQUIRE( confirm_open );
    CHECK( count_avatar_items( you, "rag" ) == 1 );
    CHECK( ui2::aim::selected_index() == rag_idx );
}

TEST_CASE( "aim context menu escape closes it without an action", "[aim][ui]" )
{
    aim_context_menu_cleanup cleanup;
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    REQUIRE( add_tagged_item( you, "rag", "esc_a" ) != nullptr );
    REQUIRE( add_tagged_item( you, "lighter", "esc_b" ) != nullptr );
    ui2::aim::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();

    const aim_snapshot snap = build_aim_snapshot( you );
    const int lighter_idx = aim_row_index_of( snap, "lighter" );
    REQUIRE( lighter_idx >= 0 );
    const aim_rect row_rect = aim_context_row_rect( snap, lighter_idx );
    REQUIRE_FALSE( aim_rect_is_empty( row_rect ) );
    aim_context_right_click( io, ( row_rect.x0 + row_rect.x1 ) * 0.5f,
                             ( row_rect.y0 + row_rect.y1 ) * 0.5f, frame );
    REQUIRE( ui2::aim::context_menu_state_for_test().open );
    REQUIRE( ui2::aim::selected_index() == lighter_idx );
    const std::string selected_before = ui2::aim::selected_key();
    const std::string status_before = ui2::aim::status_text();

    aim_context_key( io, ImGuiKey_Escape, frame );
    CHECK_FALSE( ui2::aim::context_menu_state_for_test().open );
    CHECK( ui2::aim::selected_index() == lighter_idx );
    CHECK( ui2::aim::selected_key() == selected_before );
    CHECK( ui2::aim::status_text() == status_before );
    CHECK( ui2::aim::last_hotkey_event().hotkey == ui2::aim::row_hotkey::none );
    CHECK_FALSE( ui2::aim::has_deferred_action() );
    CHECK( count_avatar_items( you, "rag" ) == 1 );
    CHECK( count_avatar_items( you, "lighter" ) == 1 );
    bool any_popup = false;
    ImGui::NewFrame();
    ui2::aim::draw();
    any_popup = ImGui::IsPopupOpen( "", ImGuiPopupFlags_AnyPopupId |
                                    ImGuiPopupFlags_AnyPopupLevel );
    ImGui::EndFrame();
    CHECK_FALSE( any_popup );

    // Clicking outside the menu closes it without selecting or acting on the
    // row under the pointer, even when the click goes through the panel's own
    // SDL click queue too. (6, 6) is outside both the popup and the AIM window.
    const aim_rect lighter_rect = aim_context_row_rect( snap, lighter_idx );
    REQUIRE_FALSE( aim_rect_is_empty( lighter_rect ) );
    aim_context_right_click( io, ( lighter_rect.x0 + lighter_rect.x1 ) * 0.5f,
                             ( lighter_rect.y0 + lighter_rect.y1 ) * 0.5f, frame );
    REQUIRE( ui2::aim::context_menu_state_for_test().open );
    const float outside_x = 6.0f;
    const float outside_y = 6.0f;
    ui2::aim::queue_mouse_button( true, outside_x, outside_y );
    io.AddMousePosEvent( outside_x, outside_y );
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, true );
    frame();
    ui2::aim::queue_mouse_button( false, outside_x, outside_y );
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, false );
    frame();
    frame();
    CHECK_FALSE( ui2::aim::context_menu_state_for_test().open );
    CHECK( ui2::aim::selected_index() == lighter_idx );
    CHECK( ui2::aim::selected_key() == selected_before );
    CHECK_FALSE( ui2::aim::has_deferred_action() );
    CHECK_FALSE( ui2::aim::status_text().empty() );
    CHECK( count_avatar_items( you, "rag" ) == 1 );
    CHECK( count_avatar_items( you, "lighter" ) == 1 );
}

TEST_CASE( "aim context menu blocks row hotkeys while open", "[aim][ui]" )
{
    aim_context_menu_cleanup cleanup;
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    you.stomach.empty();
    you.set_stored_kcal( 0 );
    you.set_thirst( 0 );
    REQUIRE_FALSE( you.wear_item( item::spawn( "backpack" ), false ) );
    REQUIRE( add_tagged_item( you, "bread", "hotkey_row" ) != nullptr );
    ui2::aim::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();

    const aim_snapshot snap = build_aim_snapshot( you );
    const int bread_idx = aim_row_index_of( snap, "bread" );
    REQUIRE( bread_idx >= 0 );
    ImGuiWindow *list = aim_test_list_window();
    REQUIRE( list != nullptr );
    char row_label[32];
    std::snprintf( row_label, sizeof( row_label ), "##aim_row%d", bread_idx );
    const ImGuiID row_id = aim_test_item_id( row_label );
    REQUIRE( row_id != 0 );
    ImGui::SetFocusID( row_id, list );
    ImGui::SetNavCursorVisible( true );
    frame();
    REQUIRE( aim_test_nav_id() == row_id );

    // Control: W on the focused row reaches the dispatch path (disabled wear
    // still records a hotkey event), proving the row really owns the letter.
    aim_context_key( io, ImGuiKey_W, frame );
    REQUIRE( ui2::aim::last_hotkey_event().hotkey == ui2::aim::row_hotkey::wear );
    const ui2::aim::aim_hotkey_event hotkey_before = ui2::aim::last_hotkey_event();

    const aim_rect row_rect = aim_context_row_rect( snap, bread_idx );
    REQUIRE_FALSE( aim_rect_is_empty( row_rect ) );
    aim_context_right_click( io, ( row_rect.x0 + row_rect.x1 ) * 0.5f,
                             ( row_rect.y0 + row_rect.y1 ) * 0.5f, frame );
    REQUIRE( ui2::aim::context_menu_state_for_test().open );
    REQUIRE( ui2::aim::selected_index() == bread_idx );
    const std::string menu_status = ui2::aim::status_text();

    for( const ImGuiKey key : { ImGuiKey_E, ImGuiKey_D, ImGuiKey_C, ImGuiKey_W,
                                ImGuiKey_T } ) {
        INFO( "key " << static_cast<int>( key ) );
        aim_context_key( io, key, frame );
        CHECK( ui2::aim::context_menu_state_for_test().open );
        CHECK( ui2::aim::last_hotkey_event().hotkey == hotkey_before.hotkey );
        CHECK( ui2::aim::last_hotkey_event().row_key == hotkey_before.row_key );
        CHECK( ui2::aim::last_hotkey_event().accepted == hotkey_before.accepted );
        CHECK( ui2::aim::status_text() == menu_status );
        CHECK_FALSE( ui2::aim::has_deferred_action() );
        CHECK( count_avatar_items( you, "bread" ) == 1 );
    }
}

TEST_CASE( "aim context menu keeps checks and left-click selection", "[aim][ui]" )
{
    aim_context_menu_cleanup cleanup;
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    REQUIRE( add_tagged_item( you, "bandages", "check_a" ) != nullptr );
    REQUIRE( add_tagged_item( you, "hammer", "check_b" ) != nullptr );
    REQUIRE( add_tagged_item( you, "rag", "unchecked" ) != nullptr );
    REQUIRE( add_tagged_item( you, "flashlight", "flash" ) != nullptr );
    ui2::aim::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();

    const aim_snapshot snap = build_aim_snapshot( you );
    const int bandages_idx = aim_row_index_of( snap, "bandages" );
    const int hammer_idx = aim_row_index_of( snap, "hammer" );
    const int rag_idx = aim_row_index_of( snap, "rag" );
    const int flash_idx = aim_row_index_of( snap, "flashlight" );
    REQUIRE( bandages_idx >= 0 );
    REQUIRE( hammer_idx >= 0 );
    REQUIRE( rag_idx >= 0 );
    REQUIRE( flash_idx >= 0 );
    REQUIRE( ui2::aim::toggle_checked_row( snap, bandages_idx ) );
    REQUIRE( ui2::aim::toggle_checked_row( snap, hammer_idx ) );
    REQUIRE( ui2::aim::checked_count() == 2 );
    const std::vector<std::string> checks_before = ui2::aim::checked_keys();

    const aim_rect rag_rect = aim_context_row_rect( snap, rag_idx );
    REQUIRE_FALSE( aim_rect_is_empty( rag_rect ) );
    aim_context_right_click( io, ( rag_rect.x0 + rag_rect.x1 ) * 0.5f,
                             ( rag_rect.y0 + rag_rect.y1 ) * 0.5f, frame );
    REQUIRE( ui2::aim::context_menu_state_for_test().open );
    CHECK( ui2::aim::selected_index() == rag_idx );
    CHECK( ui2::aim::checked_count() == 2 );
    CHECK( ui2::aim::checked_keys() == checks_before );
    const std::string rag_key = aim_row_key( snap.rows[static_cast<std::size_t>( rag_idx )] );
    CHECK( std::ranges::find( checks_before, rag_key ) == checks_before.end() );

    aim_context_key( io, ImGuiKey_Escape, frame );
    const aim_snapshot after = build_aim_snapshot( you );
    const int flash_after = aim_row_index_of( after, "flashlight" );
    REQUIRE( flash_after >= 0 );
    const aim_rect flash_rect = aim_context_row_rect( after, flash_after );
    REQUIRE_FALSE( aim_rect_is_empty( flash_rect ) );
    const float click_x = ( flash_rect.x0 + flash_rect.x1 ) * 0.5f;
    const float click_y = ( flash_rect.y0 + flash_rect.y1 ) * 0.5f;
    // Left click goes through the panel's own click path (the SDL queue).
    ui2::aim::queue_mouse_button( true, click_x, click_y );
    frame();
    ui2::aim::queue_mouse_button( false, click_x, click_y );
    frame();
    const aim_snapshot after_click = build_aim_snapshot( you );
    CHECK( ui2::aim::selected_index() == flash_after );
    CHECK( ui2::aim::checked_count() == 2 );
    CHECK( ui2::aim::checked_keys() == checks_before );

    // Double click still runs the row default action (use) via the real ImGui
    // double-click path; it does not touch the checks either. Re-read the row
    // rect after the selection change re-laid the action strip.
    const aim_rect flash_rect_after = aim_context_row_rect( after_click, flash_after );
    REQUIRE_FALSE( aim_rect_is_empty( flash_rect_after ) );
    const float double_x = ( flash_rect_after.x0 + flash_rect_after.x1 ) * 0.5f;
    const float double_y = ( flash_rect_after.y0 + flash_rect_after.y1 ) * 0.5f;
    io.AddMousePosEvent( double_x, double_y );
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, true );
    frame();
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, false );
    frame();
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, true );
    frame();
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, false );
    frame();
    CHECK( ui2::aim::checked_count() == 2 );
    CHECK( ui2::aim::checked_keys() == checks_before );
    CHECK( ui2::aim::has_deferred_action() );
}

TEST_CASE( "aim context menu stays inside the display at both resolutions", "[aim][ui]" )
{
    const ImVec2 displays[] = { ImVec2( 1920.0f, 1080.0f ), ImVec2( 1366.0f, 768.0f ) };
    for( const ImVec2 display : displays ) {
        aim_context_menu_cleanup cleanup;
        aim_imgui_test_context imgui;
        REQUIRE( imgui.valid() );
        ImGuiIO &io = ImGui::GetIO();
        io.DisplaySize = display;

        clear_avatar();
        ui2::aim::reset_session();
        avatar &you = get_avatar();
        for( int i = 0; i < 18; ++i ) {
            REQUIRE( add_tagged_item( you, "rag", "bounds_" + std::to_string( i ) ) != nullptr );
        }
        ui2::aim::set_open( true );
        const auto frame = []() {
            ImGui::NewFrame();
            ui2::aim::draw();
            ImGui::EndFrame();
        };
        frame();
        frame();

        const auto check_menu_inside = [&display]( const char *where ) {
            INFO( where << " display " << display.x << "x" << display.y );
            const ui2::aim::aim_context_menu_state &menu =
                ui2::aim::context_menu_state_for_test();
            REQUIRE( menu.open );
            CHECK( menu.window.x0 >= 0.0f );
            CHECK( menu.window.y0 >= 0.0f );
            CHECK( menu.window.x1 <= display.x + 0.5f );
            CHECK( menu.window.y1 <= display.y + 0.5f );
        };

        aim_snapshot snap = build_aim_snapshot( you );
        const int first_idx = 0;
        const aim_rect first_rect = aim_context_row_rect( snap, first_idx );
        REQUIRE_FALSE( aim_rect_is_empty( first_rect ) );
        // Rightmost point of the row: the menu must flip/clamp horizontally too.
        aim_context_right_click( io, first_rect.x1 - 2.0f,
                                 ( first_rect.y0 + first_rect.y1 ) * 0.5f, frame );
        frame();
        check_menu_inside( "first row" );
        aim_context_key( io, ImGuiKey_Escape, frame );

        REQUIRE( ui2::aim::handle_key( SDLK_END, false ) );
        frame();
        frame();
        snap = build_aim_snapshot( you );
        const int last_idx = static_cast<int>( snap.rows.size() ) - 1;
        REQUIRE( last_idx > 0 );
        REQUIRE( ui2::aim::selected_index() == last_idx );
        const aim_rect last_rect = aim_context_row_rect( snap, last_idx );
        REQUIRE_FALSE( aim_rect_is_empty( last_rect ) );
        aim_context_right_click( io, last_rect.x1 - 2.0f,
                                 ( last_rect.y0 + last_rect.y1 ) * 0.5f, frame );
        frame();
        check_menu_inside( "last row" );
    }
}

TEST_CASE( "aim context menu leaves global bindings at the baseline", "[aim][ui]" )
{
    // Fixed expectations exported from the baseline keybinding data, never read
    // back from the live table under test.
    struct baseline_binding {
        const char *action;
        const char *key;
    };
    const baseline_binding baseline[] = {
        { "HELP_KEYBINDINGS", "?" },
        { "pause", "." },
        { "open", "o" },
        { "close", "c" },
        { "smash", "s" },
        { "examine", "e" },
        { "pickup", "g" },
        { "pickup_all", "," },
        { "grab", "G" },
        { "loot", "O" },
        { "butcher", "B" },
        { "inventory", "i" },
        { "compare", "I" },
        { "apply", "a" },
        { "wear", "W" },
        { "take_off", "T" },
        { "eat", "E" },
        { "fire", "f" },
        { "drop", "d" },
        { "map", "m" },
        { "messages", "P" },
        { "craft", "&" },
        { "wait", "|" },
        { "imgui_aim", "" },
    };
    const auto check_baseline = [&baseline]() {
        const input_context default_mode( "DEFAULTMODE" );
        for( const baseline_binding &entry : baseline ) {
            INFO( "action " << entry.action );
            CHECK( default_mode.key_bound_to( entry.action, 0, false ) == entry.key );
        }
        CHECK( inp_mngr.get_first_char_for_action( "imgui_aim", "DEFAULTMODE" ) == 0 );
        CHECK( action_ident( ACTION_KEYBINDINGS ) == "HELP_KEYBINDINGS" );
    };
    check_baseline();

    aim_context_menu_cleanup cleanup;
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    ImGuiIO &io = ImGui::GetIO();

    clear_avatar();
    ui2::aim::reset_session();
    avatar &you = get_avatar();
    REQUIRE( add_tagged_item( you, "rag", "binding_row" ) != nullptr );
    ui2::aim::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::aim::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();
    const aim_snapshot snap = build_aim_snapshot( you );
    const int rag_idx = aim_row_index_of( snap, "rag" );
    REQUIRE( rag_idx >= 0 );
    const aim_rect rag_rect = aim_context_row_rect( snap, rag_idx );
    REQUIRE_FALSE( aim_rect_is_empty( rag_rect ) );
    aim_context_right_click( io, ( rag_rect.x0 + rag_rect.x1 ) * 0.5f,
                             ( rag_rect.y0 + rag_rect.y1 ) * 0.5f, frame );
    REQUIRE( ui2::aim::context_menu_state_for_test().open );
    check_baseline();
}

TEST_CASE( "gear row action catalog is shared by inline buttons and context menu",
           "[ui][gear]" )
{
    struct gear_row_action_cleanup {
        ~gear_row_action_cleanup() {
            ui2::gear::set_open( false );
            ui2::gear::reset_session();
            clear_avatar();
        }
    } cleanup;
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );

    clear_avatar();
    ui2::gear::reset_session();
    avatar &you = get_avatar();
    REQUIRE( add_tagged_item( you, "jeans", "gear_action_target" ) != nullptr );
    ui2::gear::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::gear::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();
    REQUIRE( ui2::gear::selected_index() == 0 );

    const ui2::gear::row_action_query query =
        ui2::gear::inline_row_action_query_for_test();
    REQUIRE( query.subject != nullptr );
    REQUIRE( query.parent == nullptr );
    REQUIRE( query.source == aim_row_source::backpack );
    const std::vector<ui2::gear::row_action_item> inline_items =
        ui2::gear::inline_row_actions_for_test();
    const std::vector<ui2::gear::row_action_item> menu_items =
        ui2::gear::context_menu_row_actions( query );
    REQUIRE( inline_items.size() == menu_items.size() );
    for( std::size_t i = 0; i < inline_items.size(); ++i ) {
        INFO( "gear row action index " << i );
        CHECK( inline_items[i].id == menu_items[i].id );
        CHECK( inline_items[i].action_id == menu_items[i].action_id );
        CHECK( inline_items[i].label == menu_items[i].label );
        CHECK( inline_items[i].enabled == menu_items[i].enabled );
        CHECK( inline_items[i].reason == menu_items[i].reason );
    }

    const ui2::gear::row_action_id expected_ids[] = {
        ui2::gear::row_action_id::wield,
        ui2::gear::row_action_id::unwield,
        ui2::gear::row_action_id::takeoff,
        ui2::gear::row_action_id::wear,
        ui2::gear::row_action_id::use,
        ui2::gear::row_action_id::drop,
        ui2::gear::row_action_id::take_child,
        ui2::gear::row_action_id::change_side,
    };
    REQUIRE( inline_items.size() == std::size( expected_ids ) );
    for( std::size_t i = 0; i < inline_items.size(); ++i ) {
        CHECK( inline_items[i].id == expected_ids[i] );
    }
    CHECK( inline_items[0].enabled );
    CHECK_FALSE( inline_items[1].enabled );
    CHECK_FALSE( inline_items[1].reason.empty() );
    CHECK_FALSE( inline_items[2].enabled );
    CHECK_FALSE( inline_items[2].reason.empty() );
    CHECK( inline_items[3].enabled );
    CHECK( inline_items[4].enabled );
    CHECK( inline_items[5].enabled );
    CHECK_FALSE( inline_items[6].enabled );
    CHECK_FALSE( inline_items[6].reason.empty() );

    // A worn slot offers take-off instead of wear and refuses drop, with the
    // same record through both the inline source and the menu query.
    ui2::gear::row_action_query worn_query = query;
    worn_query.source = aim_row_source::worn;
    const std::vector<ui2::gear::row_action_item> worn_inline =
        ui2::gear::row_action_items( ui2::gear::row_action_offers( worn_query ) );
    const std::vector<ui2::gear::row_action_item> worn_menu =
        ui2::gear::context_menu_row_actions( worn_query );
    REQUIRE( worn_inline.size() == worn_menu.size() );
    for( std::size_t i = 0; i < worn_inline.size(); ++i ) {
        CHECK( worn_inline[i].id == worn_menu[i].id );
        CHECK( worn_inline[i].action_id == worn_menu[i].action_id );
        CHECK( worn_inline[i].label == worn_menu[i].label );
        CHECK( worn_inline[i].enabled == worn_menu[i].enabled );
        CHECK( worn_inline[i].reason == worn_menu[i].reason );
    }
    CHECK( worn_inline[2].enabled );
    CHECK_FALSE( worn_inline[3].enabled );
    CHECK( worn_inline[4].enabled );
    CHECK_FALSE( worn_inline[5].enabled );
}

TEST_CASE( "gear row right-click menu shares inline actions and queues pending work",
           "[ui][gear]" )
{
    struct gear_context_menu_cleanup {
        ~gear_context_menu_cleanup() {
            ui2::gear::set_open( false );
            ui2::gear::reset_session();
            clear_avatar();
        }
    } cleanup;
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );

    clear_avatar();
    ui2::gear::reset_session();
    avatar &you = get_avatar();
    REQUIRE( add_tagged_item( you, "rag", "target_menu_row" ) != nullptr );
    REQUIRE( add_tagged_item( you, "jeans", "other_menu_row" ) != nullptr );
    ui2::gear::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::gear::draw();
        ImGui::EndFrame();
    };
    const auto row_rect = []( int row_index ) -> ui2::gear::context_menu_rect {
        const std::vector<ui2::gear::gear_row_rect> &rects =
            ui2::gear::row_rects_for_test();
        const auto found = std::ranges::find( rects, row_index,
                                              &ui2::gear::gear_row_rect::row_index );
        REQUIRE( found != rects.end() );
        return found->rect;
    };
    ImGuiIO &io = ImGui::GetIO();
    const auto click_button = [&]( ImGuiMouseButton button, float x, float y ) {
        io.AddMousePosEvent( x, y );
        io.AddMouseButtonEvent( button, true );
        frame();
        io.AddMouseButtonEvent( button, false );
        frame();
    };
    frame();
    frame();
    REQUIRE( ui2::gear::selected_index() == 0 );

    // Right click selects the target row without running an action and opens
    // the menu at the pointer.
    const ui2::gear::context_menu_rect target_row = row_rect( 1 );
    const float click_x = ( target_row.x0 + target_row.x1 ) * 0.5f;
    const float click_y = ( target_row.y0 + target_row.y1 ) * 0.5f;
    click_button( ImGuiMouseButton_Right, click_x, click_y );
    REQUIRE( ui2::gear::selected_index() == 1 );
    CHECK_FALSE( ui2::gear::has_deferred_action() );
    REQUIRE( ui2::gear::context_menu_open() );
    const ui2::gear::gear_context_menu_state menu =
        ui2::gear::context_menu_state_for_test();
    REQUIRE( menu.open );
    REQUIRE( menu.valid );
    CHECK( menu.pointer.x0 == Approx( click_x ).margin( 1.0f ) );
    CHECK( menu.pointer.y0 == Approx( click_y ).margin( 1.0f ) );

    // The menu entries are the exact records the inline detail buttons read
    // from the same source, followed by the trailing cancel entry.
    const ui2::gear::row_action_query inline_query =
        ui2::gear::inline_row_action_query_for_test();
    REQUIRE( inline_query.subject != nullptr );
    const std::vector<ui2::gear::row_action_item> inline_items =
        ui2::gear::inline_row_actions_for_test();
    const std::vector<ui2::gear::row_action_item> shared_items =
        ui2::gear::context_menu_row_actions( inline_query );
    REQUIRE( menu.items.size() == inline_items.size() );
    REQUIRE( inline_items.size() == shared_items.size() );
    for( std::size_t i = 0; i < inline_items.size(); ++i ) {
        INFO( "gear row action index " << i );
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
    const ui2::gear::row_action_id expected_ids[] = {
        ui2::gear::row_action_id::wield,
        ui2::gear::row_action_id::unwield,
        ui2::gear::row_action_id::takeoff,
        ui2::gear::row_action_id::wear,
        ui2::gear::row_action_id::use,
        ui2::gear::row_action_id::drop,
        ui2::gear::row_action_id::take_child,
        ui2::gear::row_action_id::change_side,
    };
    REQUIRE( menu.items.size() == std::size( expected_ids ) );
    for( std::size_t i = 0; i < menu.items.size(); ++i ) {
        CHECK( menu.items[i].id == expected_ids[i] );
    }
    CHECK( menu.cancel_visible );
    CHECK( menu.cancel_rect.x1 > menu.cancel_rect.x0 );
    CHECK( menu.cancel_rect.y1 > menu.cancel_rect.y0 );
    CHECK( menu.cursor == 0 );

    // Choosing Cancel closes only the menu, leaving the panel and selection.
    click_button( ImGuiMouseButton_Left,
                  ( menu.cancel_rect.x0 + menu.cancel_rect.x1 ) * 0.5f,
                  ( menu.cancel_rect.y0 + menu.cancel_rect.y1 ) * 0.5f );
    CHECK_FALSE( ui2::gear::context_menu_state_for_test().open );
    CHECK( ui2::gear::is_open() );
    CHECK( ui2::gear::selected_index() == 1 );
    CHECK_FALSE( ui2::gear::has_deferred_action() );

    // A click outside the menu closes it without running or toggling a row.
    click_button( ImGuiMouseButton_Right, click_x, click_y );
    REQUIRE( ui2::gear::context_menu_state_for_test().open );
    click_button( ImGuiMouseButton_Left, 5.0f, 5.0f );
    frame();
    CHECK_FALSE( ui2::gear::context_menu_state_for_test().open );
    CHECK( ui2::gear::is_open() );
    CHECK( ui2::gear::selected_index() == 1 );
    CHECK_FALSE( ui2::gear::has_deferred_action() );

    // Choosing a destructive action through the menu queues the panel's
    // existing deferred request; the item is untouched inside the frame.
    click_button( ImGuiMouseButton_Right, click_x, click_y );
    REQUIRE( ui2::gear::context_menu_state_for_test().open );
    const ui2::gear::gear_context_menu_state reopened =
        ui2::gear::context_menu_state_for_test();
    const auto drop_entry = std::ranges::find( reopened.items,
                             ui2::gear::row_action_id::drop,
                             &ui2::gear::context_menu_item_state::id );
    REQUIRE( drop_entry != reopened.items.end() );
    REQUIRE( drop_entry->enabled );
    click_button( ImGuiMouseButton_Left,
                  ( drop_entry->rect.x0 + drop_entry->rect.x1 ) * 0.5f,
                  ( drop_entry->rect.y0 + drop_entry->rect.y1 ) * 0.5f );
    CHECK_FALSE( ui2::gear::context_menu_state_for_test().open );
    CHECK( ui2::gear::has_deferred_action() );
    CHECK( find_tagged_avatar_item( you, "jeans", "other_menu_row" ) != nullptr );
}

TEST_CASE( "gear context menu blocks keys and layers Escape over selection and scroll",
           "[ui][gear]" )
{
    struct gear_context_menu_cleanup {
        ~gear_context_menu_cleanup() {
            ui2::gear::set_open( false );
            ui2::gear::reset_session();
            clear_avatar();
        }
    } cleanup;
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );

    clear_avatar();
    ui2::gear::reset_session();
    avatar &you = get_avatar();
    for( int i = 0; i < 40; ++i ) {
        REQUIRE( add_tagged_item( you, "rag", "gear_menu_" + std::to_string( i ) ) != nullptr );
    }
    ui2::gear::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::gear::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();
    for( int i = 0; i < 25; ++i ) {
        REQUIRE( ui2::gear::handle_key( SDLK_DOWN, false, false ) );
    }
    frame();
    frame();
    frame();
    const int selected_before = ui2::gear::selected_index();
    const float scroll_before = ui2::gear::list_scroll_y();
    REQUIRE( selected_before == 25 );
    REQUIRE( scroll_before > 0.0f );
    const int count_before = count_avatar_items( you, "rag" );

    const std::vector<ui2::gear::gear_row_rect> &rects =
        ui2::gear::row_rects_for_test();
    const auto selected_rect = std::ranges::find( rects, selected_before,
                                &ui2::gear::gear_row_rect::row_index );
    REQUIRE( selected_rect != rects.end() );
    ImGuiIO &io = ImGui::GetIO();
    const float click_x = ( selected_rect->rect.x0 + selected_rect->rect.x1 ) * 0.5f;
    const float click_y = ( selected_rect->rect.y0 + selected_rect->rect.y1 ) * 0.5f;
    io.AddMousePosEvent( click_x, click_y );
    io.AddMouseButtonEvent( ImGuiMouseButton_Right, true );
    frame();
    io.AddMouseButtonEvent( ImGuiMouseButton_Right, false );
    frame();
    REQUIRE( ui2::gear::context_menu_open() );
    REQUIRE( ui2::gear::context_menu_state_for_test().open );
    REQUIRE( ui2::gear::context_menu_state_for_test().cursor == 0 );

    // Every panel action letter, typed character and wheel is swallowed while
    // the popup owns input: no deferred action, no key table, no list motion.
    const int blocked_named_keys[] = {
        SDLK_E, SDLK_W, SDLK_T, SDLK_C, SDLK_D, SDLK_G, SDLK_U, SDLK_F1,
    };
    for( const int key : blocked_named_keys ) {
        INFO( "blocked gear menu key " << key );
        CHECK( ui2::gear::handle_key( key, false, false ) );
        CHECK( ui2::gear::context_menu_state_for_test().open );
        CHECK( ui2::gear::selected_index() == selected_before );
        CHECK( ui2::gear::list_scroll_y() == scroll_before );
        CHECK_FALSE( ui2::gear::has_deferred_action() );
        CHECK_FALSE( ui2::gear::keys_help_open() );
        CHECK( count_avatar_items( you, "rag" ) == count_before );
    }
    const char *blocked_texts[] = { "E", "e", "W", "T", "C", "D", "a", "1" };
    for( const char *typed : blocked_texts ) {
        INFO( "blocked gear menu text " << typed );
        CHECK( ui2::gear::handle_text( typed ) );
        CHECK( ui2::gear::context_menu_state_for_test().open );
        CHECK( ui2::gear::selected_index() == selected_before );
        CHECK( ui2::gear::list_scroll_y() == scroll_before );
        CHECK_FALSE( ui2::gear::has_deferred_action() );
        CHECK( count_avatar_items( you, "rag" ) == count_before );
    }
    CHECK( ui2::gear::handle_wheel( -1.0f ) );
    CHECK( ui2::gear::context_menu_state_for_test().open );
    CHECK( ui2::gear::selected_index() == selected_before );
    CHECK( ui2::gear::list_scroll_y() == scroll_before );
    CHECK_FALSE( ui2::gear::has_deferred_action() );
    frame();

    // Up/Down move only the menu cursor and never the list selection/scroll.
    REQUIRE( ui2::gear::context_menu_state_for_test().cursor == 0 );
    REQUIRE( ui2::gear::handle_key( SDLK_DOWN, false, false ) );
    frame();
    CHECK( ui2::gear::context_menu_state_for_test().cursor == 4 );
    CHECK( ui2::gear::selected_index() == selected_before );
    CHECK( ui2::gear::list_scroll_y() == scroll_before );
    REQUIRE( ui2::gear::handle_key( SDLK_UP, false, false ) );
    frame();
    CHECK( ui2::gear::context_menu_state_for_test().cursor == 0 );

    // Escape closes only the popup: panel, selection and scroll stay put.
    REQUIRE( ui2::gear::handle_key( SDLK_ESCAPE, false, false ) );
    frame();
    frame();
    CHECK_FALSE( ui2::gear::context_menu_state_for_test().open );
    CHECK_FALSE( ui2::gear::context_menu_open() );
    CHECK( ui2::gear::is_open() );
    CHECK( ui2::gear::selected_index() == selected_before );
    CHECK( ui2::gear::list_scroll_y() == scroll_before );
    CHECK( count_avatar_items( you, "rag" ) == count_before );
    CHECK_FALSE( ui2::gear::has_deferred_action() );

    // Once closed, the panel's own navigation keys work again.
    REQUIRE( ui2::gear::handle_key( SDLK_DOWN, false, false ) );
    frame();
    frame();
    CHECK( ui2::gear::selected_index() == selected_before + 1 );
}

TEST_CASE( "gear context menu stays inside 1920x1080 and 1366x768 displays",
           "[ui][gear]" )
{
    struct gear_context_menu_cleanup {
        ~gear_context_menu_cleanup() {
            ui2::gear::set_open( false );
            ui2::gear::reset_session();
            clear_avatar();
        }
    } cleanup;
    const ImVec2 displays[] = { ImVec2( 1920.0f, 1080.0f ), ImVec2( 1366.0f, 768.0f ) };
    for( const ImVec2 display : displays ) {
        aim_imgui_test_context imgui;
        REQUIRE( imgui.valid() );
        ImGuiIO &io = ImGui::GetIO();
        io.DisplaySize = display;

        clear_avatar();
        ui2::gear::reset_session();
        avatar &you = get_avatar();
        for( int i = 0; i < 30; ++i ) {
            REQUIRE( add_tagged_item( you, "rag",
                                      "gear_bounds_" + std::to_string( i ) ) != nullptr );
        }
        ui2::gear::set_open( true );
        const auto frame = []() {
            ImGui::NewFrame();
            ui2::gear::draw();
            ImGui::EndFrame();
        };
        frame();
        frame();
        // Pin the movable panel near the right/bottom edge so the row menu has
        // to flip or clamp at both edges on the tighter display too.
        ImGui::SetWindowPos( "装备与容器",
                             ImVec2( display.x - 120.0f, display.y - 610.0f ),
                             ImGuiCond_Always );
        frame();
        frame();
        REQUIRE_FALSE( ui2::gear::row_rects_for_test().empty() );
        const ui2::gear::context_menu_rect last_row =
            ui2::gear::row_rects_for_test().back().rect;
        const float click_x = last_row.x1 - 2.0f;
        const float click_y = last_row.y1 - 2.0f;
        io.AddMousePosEvent( click_x, click_y );
        io.AddMouseButtonEvent( ImGuiMouseButton_Right, true );
        frame();
        io.AddMouseButtonEvent( ImGuiMouseButton_Right, false );
        frame();

        const ui2::gear::gear_context_menu_state menu =
            ui2::gear::context_menu_state_for_test();
        INFO( "display " << display.x << "x" << display.y );
        REQUIRE( menu.open );
        REQUIRE( menu.valid );
        CHECK( menu.window.x0 >= 0.0f );
        CHECK( menu.window.y0 >= 0.0f );
        CHECK( menu.window.x1 <= display.x + 0.5f );
        CHECK( menu.window.y1 <= display.y + 0.5f );
        CHECK( menu.pointer.x0 == Approx( click_x ).margin( 1.0f ) );
        CHECK( menu.pointer.y0 == Approx( click_y ).margin( 1.0f ) );
        REQUIRE( menu.items.size() == 8 );
        for( std::size_t i = 0; i < menu.items.size(); ++i ) {
            const ui2::gear::context_menu_item_state &item = menu.items[i];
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
        REQUIRE( ui2::gear::handle_key( SDLK_ESCAPE, false, false ) );
        frame();
        frame();
        CHECK_FALSE( ui2::gear::context_menu_state_for_test().open );
    }
}

TEST_CASE( "gear right-click menu leaves left and double click selection intact",
           "[ui][gear]" )
{
    struct gear_context_menu_cleanup {
        ~gear_context_menu_cleanup() {
            ui2::gear::set_open( false );
            ui2::gear::reset_session();
            clear_avatar();
        }
    } cleanup;
    aim_imgui_test_context imgui;
    REQUIRE( imgui.valid() );

    clear_avatar();
    ui2::gear::reset_session();
    avatar &you = get_avatar();
    REQUIRE( add_tagged_item( you, "rag", "left_row_a" ) != nullptr );
    REQUIRE( add_tagged_item( you, "rag", "left_row_b" ) != nullptr );
    REQUIRE( add_tagged_item( you, "rag", "left_row_c" ) != nullptr );
    ui2::gear::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::gear::draw();
        ImGui::EndFrame();
    };
    const auto row_rect = []( int row_index ) -> ui2::gear::context_menu_rect {
        const std::vector<ui2::gear::gear_row_rect> &rects =
            ui2::gear::row_rects_for_test();
        const auto found = std::ranges::find( rects, row_index,
                                              &ui2::gear::gear_row_rect::row_index );
        REQUIRE( found != rects.end() );
        return found->rect;
    };
    ImGuiIO &io = ImGui::GetIO();
    const auto click_button = [&]( ImGuiMouseButton button, float x, float y ) {
        io.AddMousePosEvent( x, y );
        io.AddMouseButtonEvent( button, true );
        frame();
        io.AddMouseButtonEvent( button, false );
        frame();
    };
    frame();
    frame();
    REQUIRE( ui2::gear::selected_index() == 0 );
    const int count_before = count_avatar_items( you, "rag" );

    // Plain left click still selects a row and never opens the menu.
    const ui2::gear::context_menu_rect row_two = row_rect( 2 );
    click_button( ImGuiMouseButton_Left,
                  ( row_two.x0 + row_two.x1 ) * 0.5f,
                  ( row_two.y0 + row_two.y1 ) * 0.5f );
    CHECK( ui2::gear::selected_index() == 2 );
    CHECK_FALSE( ui2::gear::context_menu_open() );
    CHECK_FALSE( ui2::gear::has_deferred_action() );

    // Double click still follows the ordinary row-select path, not the menu.
    const ui2::gear::context_menu_rect row_one = row_rect( 1 );
    const float row_one_x = ( row_one.x0 + row_one.x1 ) * 0.5f;
    const float row_one_y = ( row_one.y0 + row_one.y1 ) * 0.5f;
    io.AddMousePosEvent( row_one_x, row_one_y );
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, true );
    frame();
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, false );
    frame();
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, true );
    frame();
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, false );
    frame();
    CHECK( ui2::gear::selected_index() == 1 );
    CHECK_FALSE( ui2::gear::context_menu_state_for_test().open );
    CHECK_FALSE( ui2::gear::has_deferred_action() );

    // Right click only selects and opens the menu; Escape returns to the
    // ordinary left-click panel with the same rows untouched.
    const ui2::gear::context_menu_rect row_zero = row_rect( 0 );
    click_button( ImGuiMouseButton_Right,
                  ( row_zero.x0 + row_zero.x1 ) * 0.5f,
                  ( row_zero.y0 + row_zero.y1 ) * 0.5f );
    REQUIRE( ui2::gear::context_menu_state_for_test().open );
    CHECK( ui2::gear::selected_index() == 0 );
    CHECK( count_avatar_items( you, "rag" ) == count_before );
    CHECK_FALSE( ui2::gear::has_deferred_action() );
    REQUIRE( ui2::gear::handle_key( SDLK_ESCAPE, false, false ) );
    frame();
    frame();
    CHECK_FALSE( ui2::gear::context_menu_state_for_test().open );
    CHECK( ui2::gear::is_open() );
    CHECK( ui2::gear::selected_index() == 0 );
    click_button( ImGuiMouseButton_Left,
                  ( row_two.x0 + row_two.x1 ) * 0.5f,
                  ( row_two.y0 + row_two.y1 ) * 0.5f );
    CHECK( ui2::gear::selected_index() == 2 );
    CHECK_FALSE( ui2::gear::context_menu_open() );
    CHECK_FALSE( ui2::gear::has_deferred_action() );
}

#endif // TILES
