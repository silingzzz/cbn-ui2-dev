#if defined( TILES )

#include <SDL3/SDL.h>
#include <imgui.h>

#include <algorithm>
#include <optional>
#include <ranges>
#include <string>
#include <vector>

#include "avatar.h"
#include "cached_options.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_overmap.h"
#include "cata_imgui_ui2_shell.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "game.h"
#include "gamemode.h"
#include "input.h"
#include "messages.h"
#include "options_helpers.h"
#include "overmap/overmapbuffer.h"
#include "state_helpers.h"
#include "ui2_runtime_fixture.h"

struct game_action_input_probe {
    static auto handle_action( game &g ) -> bool {
        if( !g.gamemode ) {
            g.gamemode = get_special_game( special_game_type::NONE );
        }
        return g.handle_action();
    }
};

namespace
{

namespace om = ui2::omap;

struct overmap_ui2_test_scope {
    overmap_ui2_test_scope() {
        om::reset_for_test();
        ui2::shell::reset_session();
        ui2::all_bindings::abandon_request();
        ui2::all_bindings::take_reopen_request();
        Messages::clear_messages();
        clear_all_state();
    }

    ~overmap_ui2_test_scope() {
        om::reset_for_test();
        ui2::shell::reset_session();
        ui2::all_bindings::abandon_request();
        ui2::all_bindings::take_reopen_request();
        Messages::clear_messages();
        clear_all_state();
    }

    overmap_ui2_test_scope( const overmap_ui2_test_scope & ) = delete;
    auto operator=( const overmap_ui2_test_scope & ) -> overmap_ui2_test_scope & = delete;
};

auto rect_inside_display( const om::layout_rect &rect, float width, float height ) -> bool
{
    constexpr auto tol = 1.0f;
    return rect.valid() &&
           rect.x >= -tol &&
           rect.y >= -tol &&
           rect.x + rect.width <= width + tol &&
           rect.y + rect.height <= height + tol;
}

auto find_item( const std::vector<om::context_menu_item> &items,
                om::context_action action ) -> const om::context_menu_item * // *NOPAD*
{
    namespace ranges = std::ranges;
    const auto it = ranges::find( items, action, &om::context_menu_item::action );
    return it == items.end() ? nullptr : &*it;
}

auto make_wheel_event( SDL_Window *window, float delta_y, float x, float y ) -> SDL_Event
{
    auto event = SDL_Event{};
    event.type = SDL_EVENT_MOUSE_WHEEL;
    event.wheel.windowID = SDL_GetWindowID( window );
    event.wheel.y = delta_y;
    event.wheel.mouse_x = x;
    event.wheel.mouse_y = y;
    return event;
}

} // namespace

TEST_CASE( "ui2 overmap left click moves cursor and deterministic double click triggers travel",
           "[ui][ui2_overmap]" )
{
    overmap_ui2_test_scope scope;
    auto tracker = om::click_tracker{};
    const auto start = tripoint_abs_omt( 10, 20, 0 );

    // First click on an off-center tile selects and centers on that tile.
    const auto first = tracker.record_click( {
        .cursor = start,
        .rel_offset = point( 4, -3 ),
        .timestamp_ms = 1000,
    } );
    CHECK( first.outcome == om::click_outcome::select_tile );
    CHECK( first.target == tripoint_abs_omt( 14, 17, 0 ) );

    // Fast second click at the same screen offset (cursor now centered on first.target)
    // triggers auto-travel to the selected tile without overshooting.
    const auto second = tracker.record_click( {
        .cursor = first.target,
        .rel_offset = point( 4, -3 ),
        .timestamp_ms = 1250,
    } );
    CHECK( second.outcome == om::click_outcome::double_click_travel );
    CHECK( second.target == tripoint_abs_omt( 14, 17, 0 ) );

    // After a double-click, the tracker resets so a subsequent click selects normally.
    const auto third = tracker.record_click( {
        .cursor = first.target,
        .rel_offset = point( 2, 0 ),
        .timestamp_ms = 1300,
    } );
    CHECK( third.outcome == om::click_outcome::select_tile );
    CHECK( third.target == tripoint_abs_omt( 16, 17, 0 ) );

    // Slow second click beyond the double-click threshold moves the cursor instead.
    const auto slow = tracker.record_click( {
        .cursor = third.target,
        .rel_offset = point( 2, 0 ),
        .timestamp_ms = 2000,
    } );
    CHECK( slow.outcome == om::click_outcome::select_tile );
    CHECK( slow.target == tripoint_abs_omt( 18, 17, 0 ) );

    // Clicking the already-centered tile twice within threshold also triggers travel.
    tracker.reset();
    const auto center_one = tracker.record_click( {
        .cursor = start,
        .rel_offset = point_zero,
        .timestamp_ms = 3000,
    } );
    CHECK( center_one.outcome == om::click_outcome::select_tile );
    CHECK( center_one.target == start );
    const auto center_two = tracker.record_click( {
        .cursor = start,
        .rel_offset = point_zero,
        .timestamp_ms = 3150,
    } );
    CHECK( center_two.outcome == om::click_outcome::double_click_travel );
    CHECK( center_two.target == start );
}

TEST_CASE( "ui2 overmap wheel resolves zoom and z-level changes deterministically",
           "[ui][ui2_overmap]" )
{
    CHECK( om::resolve_wheel_action( { .delta_y = 0.0f, .shift = false, .can_zoom = true } ) ==
           om::wheel_action::none );
    CHECK( om::resolve_wheel_action( { .delta_y = 1.0f, .shift = false, .can_zoom = true } ) ==
           om::wheel_action::zoom_in );
    CHECK( om::resolve_wheel_action( { .delta_y = -1.0f, .shift = false, .can_zoom = true } ) ==
           om::wheel_action::zoom_out );
    CHECK( om::resolve_wheel_action( { .delta_y = 1.0f, .shift = true, .can_zoom = true } ) ==
           om::wheel_action::level_up );
    CHECK( om::resolve_wheel_action( { .delta_y = -1.0f, .shift = true, .can_zoom = true } ) ==
           om::wheel_action::level_down );
    CHECK( om::resolve_wheel_action( { .delta_y = 1.0f, .shift = false, .can_zoom = false } ) ==
           om::wheel_action::level_up );
    CHECK( om::resolve_wheel_action( { .delta_y = -1.0f, .shift = false, .can_zoom = false } ) ==
           om::wheel_action::level_down );
}

TEST_CASE( "ui2 overmap context menu reports enabled items and disabled reasons accurately",
           "[ui][ui2_overmap]" )
{
    overmap_ui2_test_scope scope;

    // Unseen distant tile without notes.
    const auto unseen_items = om::build_context_menu_items( {
        .target = tripoint_abs_omt( 25, 25, 0 ),
        .origin = tripoint_abs_omt( 10, 10, 0 ),
        .seen = false,
        .at_player = false,
        .has_travel_path = false,
        .has_note = false,
        .is_explored = false,
    } );
    const auto *travel_unseen = find_item( unseen_items, om::context_action::auto_travel );
    REQUIRE( travel_unseen != nullptr );
    CHECK_FALSE( travel_unseen->enabled );
    CHECK( travel_unseen->reason == "该区域尚未探索" );

    const auto *edit_unseen = find_item( unseen_items, om::context_action::edit_note );
    REQUIRE( edit_unseen != nullptr );
    CHECK( edit_unseen->enabled );
    CHECK( edit_unseen->label == "添加笔记" );

    const auto *delete_unseen = find_item( unseen_items, om::context_action::delete_note );
    REQUIRE( delete_unseen != nullptr );
    CHECK_FALSE( delete_unseen->enabled );
    CHECK( delete_unseen->reason == "当前格没有笔记" );

    const auto *center_distant = find_item( unseen_items, om::context_action::center_player );
    REQUIRE( center_distant != nullptr );
    CHECK( center_distant->enabled );
    CHECK( center_distant->reason.empty() );

    // Tile at player origin with an existing note.
    const auto origin = tripoint_abs_omt( 10, 10, 0 );
    const auto player_items = om::build_context_menu_items( {
        .target = origin,
        .origin = origin,
        .seen = true,
        .at_player = true,
        .has_travel_path = false,
        .has_note = true,
        .is_explored = true,
        .has_custom_waypoint = true,
        .waypoint_at_target = true,
    } );
    const auto *travel_here = find_item( player_items, om::context_action::auto_travel );
    REQUIRE( travel_here != nullptr );
    CHECK_FALSE( travel_here->enabled );
    CHECK( travel_here->reason == "当前已在目标位置" );

    const auto *edit_existing = find_item( player_items, om::context_action::edit_note );
    REQUIRE( edit_existing != nullptr );
    CHECK( edit_existing->enabled );
    CHECK( edit_existing->label == "编辑笔记" );

    const auto *delete_existing = find_item( player_items, om::context_action::delete_note );
    REQUIRE( delete_existing != nullptr );
    CHECK( delete_existing->enabled );

    const auto *center_here = find_item( player_items, om::context_action::center_player );
    REQUIRE( center_here != nullptr );
    CHECK_FALSE( center_here->enabled );
    CHECK( center_here->reason == "光标已在玩家位置" );

    const auto *waypoint_here = find_item( player_items, om::context_action::toggle_waypoint );
    REQUIRE( waypoint_here != nullptr );
    CHECK( waypoint_here->label == "取消路径点" );

    // Live buffer fact collection on real overmap state.
    const auto player_omt = get_avatar().abs_omt_pos();
    const auto live_facts = om::collect_tile_context_facts( player_omt, player_omt );
    CHECK( live_facts.at_player );
    CHECK( live_facts.target == player_omt );
    CHECK( live_facts.origin == player_omt );
}

TEST_CASE( "ui2 overmap single-source key catalog drives 0-step keybar and F1 table",
           "[ui][ui2_overmap]" )
{
    overmap_ui2_test_scope scope;
    const auto catalog = om::key_catalog();
    const auto table = om::key_table_entries();
    CHECK( table == catalog );
    REQUIRE_FALSE( catalog.empty() );

    // Last row of the single-source F1 key table must be the shared all-bindings footer.
    const auto &footer = catalog.back();
    CHECK( footer.id == om::key_id::all_bindings );
    CHECK( footer.action == ui2::all_bindings::action_text() );
    CHECK( footer.hint == ui2::all_bindings::hint_text() );
    CHECK( om::key_table_all_bindings() == footer );

    // 0-step keybar reflects live state context.
    const auto browse_text = om::keybar_text( {
        .context_menu_open = false,
        .help_open = false,
        .can_zoom = true,
    } );
    CHECK( browse_text.find( "左键" ) != std::string::npos );
    CHECK( browse_text.find( "双击" ) != std::string::npos );
    CHECK( browse_text.find( "右键" ) != std::string::npos );
    CHECK( browse_text.find( "F1" ) != std::string::npos );
    CHECK( browse_text.find( "关闭大地图" ) != std::string::npos );

    const auto menu_text = om::keybar_text( {
        .context_menu_open = true,
        .help_open = false,
        .can_zoom = true,
    } );
    CHECK( menu_text.find( "Enter" ) != std::string::npos );
    CHECK( menu_text.find( "关闭菜单" ) != std::string::npos );
    CHECK( menu_text.find( "关闭大地图" ) == std::string::npos );

    const auto help_text = om::keybar_text( {
        .context_menu_open = false,
        .help_open = true,
        .can_zoom = true,
    } );
    CHECK( help_text.find( "F1" ) != std::string::npos );
    CHECK( help_text.find( "关闭键位表" ) != std::string::npos );
    CHECK( help_text.find( "Enter" ) == std::string::npos );
}

TEST_CASE( "ui2 overmap runtime renders keybar, context menu, F1 table and enforces layered Esc",
           "[ui][ui2_overmap][overlay_kb]" )
{
    overmap_ui2_test_scope scope;
    override_option opt_proto( "IMGUI_PROTOTYPE", "true" );
    override_option opt_keybar( "UI2_KEYBAR", "true" );

    for( const auto &[win_w, win_h] : std::vector<std::pair<int, int>> {
    { 1920, 1080 }, { 1366, 768 }
} ) {
        ui2_test::cata_imgui_runtime_fixture runtime( win_w, win_h );
        if( !runtime.valid() ) {
            WARN( "Skipping SDL runtime test because software renderer is unavailable" );
            return;
        }

        // Mirror overmap_ui::display(): legacy_popup_scope hides the main shell
        // while session_scope activates the overmap UI2 experience layer.
        cata_imgui::legacy_popup_scope legacy_gate;
        om::session_scope overmap_session( true );
        REQUIRE( overmap_session.active() );
        REQUIRE( om::is_active() );
        CHECK( cata_imgui::should_pump_frames() );

        runtime.render();
        const auto browse_layout = om::last_layout();
        CHECK( rect_inside_display( browse_layout.keybar,
                                    static_cast<float>( win_w ),
                                    static_cast<float>( win_h ) ) );
        CHECK( rect_inside_display( browse_layout.help_button,
                                    static_cast<float>( win_w ),
                                    static_cast<float>( win_h ) ) );
        CHECK_FALSE( om::keybar_shown_text().empty() );

        // Open right-click context menu on a reachable distant tile.
        const auto target = tripoint_abs_omt( 22, 33, 0 );
        const auto origin = tripoint_abs_omt( 10, 10, 0 );
        om::open_context_menu( {
            .facts = {
                .target = target,
                .origin = origin,
                .seen = true,
                .at_player = false,
                .has_travel_path = true,
                .has_note = false,
                .is_explored = false,
            },
            .screen_x = static_cast<float>( win_w ) - 20.0f,
            .screen_y = static_cast<float>( win_h ) - 20.0f,
            .use_live_mouse = false,
        } );
        runtime.render();
        REQUIRE( om::context_menu_open() );
        const auto &menu_state = om::context_menu_state_for_test();
        CHECK( menu_state.valid );
        CHECK( menu_state.open );
        CHECK( menu_state.cancel_visible );
        CHECK( rect_inside_display( menu_state.window,
                                    static_cast<float>( win_w ),
                                    static_cast<float>( win_h ) ) );

        // Press F1 while context menu is open: opens F1 table and closes menu.
        const auto f1_down = ui2_test::make_key_event(
                                 runtime.window, SDL_EVENT_KEY_DOWN, SDLK_F1, SDL_SCANCODE_F1 );
        const auto f1_up = ui2_test::make_key_event(
                               runtime.window, SDL_EVENT_KEY_UP, SDLK_F1, SDL_SCANCODE_F1 );
        CHECK( cata_imgui::process_event( f1_down ) );
        CHECK( cata_imgui::process_event( f1_up ) );
        runtime.render();
        CHECK( om::keys_help_open() );
        CHECK_FALSE( om::context_menu_open() );
        CHECK( rect_inside_display( om::last_layout().help_modal,
                                    static_cast<float>( win_w ),
                                    static_cast<float>( win_h ) ) );

        // While F1 is open, ordinary letter keys are swallowed (do not leak to overmap).
        const auto q_down = ui2_test::make_key_event(
                                runtime.window, SDL_EVENT_KEY_DOWN, SDLK_Q, SDL_SCANCODE_Q );
        const auto q_up = ui2_test::make_key_event(
                              runtime.window, SDL_EVENT_KEY_UP, SDLK_Q, SDL_SCANCODE_Q );
        CHECK( cata_imgui::process_event( q_down ) );
        CHECK( cata_imgui::process_event( q_up ) );

        // Layered Esc #1: closes F1 key table and is consumed.
        const auto esc_down = ui2_test::make_key_event(
                                  runtime.window, SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE );
        const auto esc_up = ui2_test::make_key_event(
                                runtime.window, SDL_EVENT_KEY_UP, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE );
        CHECK( cata_imgui::process_event( esc_down ) );
        CHECK( cata_imgui::process_event( esc_up ) );
        runtime.render();
        CHECK_FALSE( om::keys_help_open() );

        // Reopen context menu, test keyboard activation -> auto_travel request.
        om::open_context_menu( {
            .facts = {
                .target = target,
                .origin = origin,
                .seen = true,
                .at_player = false,
                .has_travel_path = true,
                .has_note = false,
                .is_explored = false,
            },
            .screen_x = 300.0f,
            .screen_y = 300.0f,
            .use_live_mouse = false,
        } );
        runtime.render();
        REQUIRE( om::context_menu_open() );

        // Layered Esc #2: closes context menu and is consumed.
        CHECK( cata_imgui::process_event( esc_down ) );
        CHECK( cata_imgui::process_event( esc_up ) );
        runtime.render();
        CHECK_FALSE( om::context_menu_open() );

        // Layered Esc #3: with no inner overlay open, Esc passes through to close overmap.
        CHECK_FALSE( cata_imgui::process_event( esc_down ) );
        CHECK_FALSE( cata_imgui::process_event( esc_up ) );

        // Wheel over the canvas queues zoom_in when can_zoom is enabled.
        const auto wheel_up = make_wheel_event( runtime.window, 1.0f, 300.0f, 300.0f );
        CHECK( cata_imgui::process_event( wheel_up ) );
        auto pending = om::pending_request{};
        REQUIRE( om::take_pending_request( pending ) );
        CHECK( pending.action == om::context_action::zoom_in );

        // Activating the all-bindings footer queues open_all_bindings and reopens F1 on return.
        om::set_help_open( true );
        runtime.render();
        om::activate_key_table_all_bindings();
        CHECK_FALSE( om::keys_help_open() );
        REQUIRE( om::take_pending_request( pending ) );
        CHECK( pending.action == om::context_action::open_all_bindings );
        om::reopen_key_table_after_all_bindings();
        CHECK( om::keys_help_open() );
    }
}

TEST_CASE( "ui2 overmap menu keyboard Enter queues selected action and skips disabled rows",
           "[ui][ui2_overmap][overlay_kb]" )
{
    overmap_ui2_test_scope scope;
    override_option opt_proto( "IMGUI_PROTOTYPE", "true" );
    override_option opt_keybar( "UI2_KEYBAR", "true" );

    ui2_test::cata_imgui_runtime_fixture runtime( 1280, 720 );
    if( !runtime.valid() ) {
        WARN( "Skipping SDL runtime test because software renderer is unavailable" );
        return;
    }

    cata_imgui::legacy_popup_scope legacy_gate;
    om::session_scope overmap_session( true );
    REQUIRE( overmap_session.active() );

    // Unseen tile: index 0 (auto_travel) is disabled, so initial cursor lands on
    // index 1 (edit_note). Pressing Enter must queue edit_note.
    const auto target = tripoint_abs_omt( 40, 50, 0 );
    om::open_context_menu( {
        .facts = {
            .target = target,
            .origin = tripoint_abs_omt( 10, 10, 0 ),
            .seen = false,
            .at_player = false,
            .has_travel_path = false,
            .has_note = false,
            .is_explored = false,
        },
        .screen_x = 400.0f,
        .screen_y = 300.0f,
        .use_live_mouse = false,
    } );
    runtime.render();
    REQUIRE( om::context_menu_open() );
    CHECK( om::context_menu_state_for_test().cursor == 1 );

    const auto enter_down = ui2_test::make_key_event(
                                runtime.window, SDL_EVENT_KEY_DOWN, SDLK_RETURN, SDL_SCANCODE_RETURN );
    const auto enter_up = ui2_test::make_key_event(
                              runtime.window, SDL_EVENT_KEY_UP, SDLK_RETURN, SDL_SCANCODE_RETURN );
    CHECK( cata_imgui::process_event( enter_down ) );
    CHECK( cata_imgui::process_event( enter_up ) );
    runtime.render();
    CHECK_FALSE( om::context_menu_open() );

    auto pending = om::pending_request{};
    REQUIRE( om::take_pending_request( pending ) );
    CHECK( pending.action == om::context_action::edit_note );
    CHECK( pending.target == target );
}

TEST_CASE( "ui2 overmap context menu Down and Up skip disabled rows with mouse moved away and Enter runs highlighted item",
           "[ui][ui2_overmap][overlay_kb]" )
{
    overmap_ui2_test_scope scope;
    override_option opt_proto( "IMGUI_PROTOTYPE", "true" );
    override_option opt_keybar( "UI2_KEYBAR", "true" );

    ui2_test::cata_imgui_runtime_fixture runtime( 1280, 720 );
    if( !runtime.valid() ) {
        WARN( "Skipping SDL runtime test because software renderer is unavailable" );
        return;
    }

    cata_imgui::legacy_popup_scope legacy_gate;
    om::session_scope overmap_session( true );
    REQUIRE( overmap_session.active() );

    const auto press_key = [&]( SDL_Keycode key, SDL_Scancode scancode ) {
        const auto down = ui2_test::make_key_event(
                              runtime.window, SDL_EVENT_KEY_DOWN, key, scancode );
        const auto up = ui2_test::make_key_event(
                            runtime.window, SDL_EVENT_KEY_UP, key, scancode );
        CHECK( cata_imgui::process_event( down ) );
        CHECK( cata_imgui::process_event( up ) );
        runtime.render();
    };

    // Reachable seen tile without a note:
    // 0: auto_travel (enabled)
    // 1: edit_note (enabled)
    // 2: delete_note (DISABLED - no note)
    // 3: toggle_waypoint (enabled)
    // 4: toggle_explored (enabled)
    // 5: center_player (enabled)
    // 6: cancel (enabled)
    const auto target = tripoint_abs_omt( 25, 35, 0 );
    om::open_context_menu( {
        .facts = {
            .target = target,
            .origin = tripoint_abs_omt( 10, 10, 0 ),
            .seen = true,
            .at_player = false,
            .has_travel_path = true,
            .has_note = false,
            .is_explored = false,
        },
        .screen_x = 400.0f,
        .screen_y = 300.0f,
        .use_live_mouse = false,
    } );
    runtime.render();
    REQUIRE( om::context_menu_open() );
    REQUIRE( om::context_menu_state_for_test().items.size() == 6 );
    CHECK_FALSE( om::context_menu_state_for_test().items[2].enabled );
    CHECK( om::context_menu_state_for_test().cursor == 0 );

    // Move mouse far away from the popup menu to mirror r43 M4.
    const auto move_away = ui2_test::make_mouse_motion( runtime.window, 20.0f, 20.0f );
    CHECK( cata_imgui::process_event( move_away ) );
    runtime.render();
    CHECK( om::context_menu_state_for_test().cursor == 0 );

    // Down x2 must advance 0 -> 1 -> 3 (skipping disabled index 2) and remain
    // stable across subsequent frames without trickled double-stepping.
    press_key( SDLK_DOWN, SDL_SCANCODE_DOWN );
    CHECK( om::context_menu_state_for_test().cursor == 1 );
    press_key( SDLK_DOWN, SDL_SCANCODE_DOWN );
    CHECK( om::context_menu_state_for_test().cursor == 3 );
    runtime.render();
    runtime.render();
    CHECK( om::context_menu_state_for_test().cursor == 3 );

    // Up from 3 must skip disabled index 2 back to index 1.
    press_key( SDLK_UP, SDL_SCANCODE_UP );
    CHECK( om::context_menu_state_for_test().cursor == 1 );

    // Numpad Down / Up (also emitted by non-extended Win32 VK_DOWN/VK_UP) must
    // drive the same menu navigation and skip disabled index 2.
    press_key( SDLK_KP_2, SDL_SCANCODE_KP_2 );
    CHECK( om::context_menu_state_for_test().cursor == 3 );
    press_key( SDLK_KP_8, SDL_SCANCODE_KP_8 );
    CHECK( om::context_menu_state_for_test().cursor == 1 );
    press_key( SDLK_KP_2, SDL_SCANCODE_KP_2 );
    CHECK( om::context_menu_state_for_test().cursor == 3 );

    // Enter executes the highlighted item (index 3 = toggle_waypoint).
    press_key( SDLK_RETURN, SDL_SCANCODE_RETURN );
    CHECK_FALSE( om::context_menu_open() );
    auto pending = om::pending_request{};
    REQUIRE( om::take_pending_request( pending ) );
    CHECK( pending.action == om::context_action::toggle_waypoint );
    CHECK( pending.target == target );

    // Pressing Down immediately after open_context_menu() (before the first
    // draw frame) must also advance from the first enabled item rather than
    // stalling on it.
    om::open_context_menu( {
        .facts = {
            .target = target,
            .origin = tripoint_abs_omt( 10, 10, 0 ),
            .seen = false,
            .at_player = false,
            .has_travel_path = false,
            .has_note = false,
            .is_explored = false,
        },
        .screen_x = 400.0f,
        .screen_y = 300.0f,
        .use_live_mouse = false,
    } );
    // Unseen tile: index 0 (auto_travel) disabled, initial cursor = 1 (edit_note);
    // Down skips index 2 (delete_note) directly to index 3 (toggle_waypoint).
    press_key( SDLK_DOWN, SDL_SCANCODE_DOWN );
    REQUIRE( om::context_menu_open() );
    CHECK( om::context_menu_state_for_test().cursor == 3 );
}

TEST_CASE( "ui2 overmap falls back cleanly when IMGUI_PROTOTYPE is false",
           "[ui][ui2_overmap][overlay_kb]" )
{
    overmap_ui2_test_scope scope;
    override_option opt_proto( "IMGUI_PROTOTYPE", "false" );

    ui2_test::cata_imgui_runtime_fixture runtime( 1280, 720 );
    if( !runtime.valid() ) {
        WARN( "Skipping SDL runtime test because software renderer is unavailable" );
        return;
    }

    CHECK_FALSE( om::should_enable() );
    cata_imgui::legacy_popup_scope legacy_gate;
    om::session_scope overmap_session( true );
    CHECK_FALSE( overmap_session.active() );
    CHECK_FALSE( om::is_active() );
    CHECK_FALSE( cata_imgui::should_pump_frames() );

    // F1, Esc, and mouse wheel must all pass straight through to legacy overmap input.
    const auto f1_down = ui2_test::make_key_event(
                             runtime.window, SDL_EVENT_KEY_DOWN, SDLK_F1, SDL_SCANCODE_F1 );
    const auto esc_down = ui2_test::make_key_event(
                              runtime.window, SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE );
    const auto wheel_up = make_wheel_event( runtime.window, 1.0f, 300.0f, 300.0f );
    CHECK_FALSE( cata_imgui::process_event( f1_down ) );
    CHECK_FALSE( cata_imgui::process_event( esc_down ) );
    CHECK_FALSE( cata_imgui::process_event( wheel_up ) );
    CHECK_FALSE( om::keys_help_open() );
    CHECK_FALSE( om::context_menu_open() );
    CHECK_FALSE( om::has_pending_request() );
}

TEST_CASE( "ui2 overmap double click triggers auto-travel at fixed screen pos with pixel tolerance",
           "[ui][ui2_overmap]" )
{
    overmap_ui2_test_scope scope;
    auto tracker = om::click_tracker{};
    const auto start = tripoint_abs_omt( 10, 20, 0 );

    // First click at fixed screen position (1000, 800) selects and recenters on the tile.
    const auto first = tracker.record_click( {
        .cursor = start,
        .rel_offset = point( 5, 4 ),
        .screen_pos = point( 1000, 800 ),
        .timestamp_ms = 1000,
    } );
    CHECK( first.outcome == om::click_outcome::select_tile );
    CHECK( first.target == tripoint_abs_omt( 15, 24, 0 ) );
    CHECK( tracker.is_within_window( 1130 ) );
    CHECK_FALSE( tracker.is_within_window( 1400 ) );

    // Second click 130ms later at the same screen position (even with small pixel jitter
    // crossing a tile cell boundary after recentering) triggers auto-travel to first.target.
    const auto second = tracker.record_click( {
        .cursor = first.target,
        .rel_offset = point( 6, 4 ),
        .screen_pos = point( 1004, 796 ),
        .timestamp_ms = 1130,
    } );
    CHECK( second.outcome == om::click_outcome::double_click_travel );
    CHECK( second.target == first.target );
    CHECK_FALSE( tracker.is_within_window( 1130 ) );

    // Fast second click far away on screen (> pixel tolerance) selects the new tile instead.
    const auto click_a = tracker.record_click( {
        .cursor = start,
        .rel_offset = point( 5, 4 ),
        .screen_pos = point( 1000, 800 ),
        .timestamp_ms = 2000,
    } );
    CHECK( click_a.outcome == om::click_outcome::select_tile );
    const auto click_far = tracker.record_click( {
        .cursor = click_a.target,
        .rel_offset = point( -4, -3 ),
        .screen_pos = point( 400, 300 ),
        .timestamp_ms = 2130,
    } );
    CHECK( click_far.outcome == om::click_outcome::select_tile );
    CHECK( click_far.target == click_a.target + point( -4, -3 ) );

    // Second click at same screen position after >350ms selects normally instead of travelling.
    const auto click_slow = tracker.record_click( {
        .cursor = click_far.target,
        .rel_offset = point( 2, 1 ),
        .screen_pos = point( 400, 300 ),
        .timestamp_ms = 2500,
    } );
    CHECK( click_slow.outcome == om::click_outcome::select_tile );
    CHECK( click_slow.target == click_far.target + point( 2, 1 ) );
}

TEST_CASE( "world state mouse wheel and unbound F1 do not emit unknown command messages",
           "[ui][ui2_overmap][overlay_kb]" )
{
    overmap_ui2_test_scope scope;
    override_option opt_anim( "ANIMATIONS", "false" );
    override_option opt_no_unknown( "NO_UNKNOWN_COMMAND_MSG", "false" );
    override_option opt_proto( "IMGUI_PROTOTYPE", "true" );
    restore_on_out_of_scope<bool> restore_tiles( use_tiles );
    use_tiles = false;

    const auto has_unknown_msg = []() -> bool {
        for( const auto &[time_str, msg] : Messages::recent_messages( 20 ) ) {
            ( void )time_str;
            if( msg.find( "Unknown command" ) != std::string::npos ||
                msg.find( "未知指令" ) != std::string::npos ||
                msg.find( "SCROLL_UP" ) != std::string::npos ||
                msg.find( "SCROLL_DOWN" ) != std::string::npos ) {
                return true;
            }
        }
        return false;
    };

    // Wheel up/down in world state (DEFAULTMODE) must be consumed cleanly without
    // printing Unknown command: "SCROLL_UP" (3) / "SCROLL_DOWN" (4).
    Messages::clear_messages();
    inp_mngr.queue_input_event( input_event( SCROLLWHEEL_UP, input_event_t::mouse ) );
    game_action_input_probe::handle_action( *g );
    inp_mngr.queue_input_event( input_event( SCROLLWHEEL_DOWN, input_event_t::mouse ) );
    game_action_input_probe::handle_action( *g );
    CHECK_FALSE( has_unknown_msg() );

    // Fallback KEY_F(1) reaching DEFAULTMODE handle_action must not emit Unknown command.
    Messages::clear_messages();
    inp_mngr.queue_input_event( input_event( KEY_F( 1 ), input_event_t::keyboard ) );
    game_action_input_probe::handle_action( *g );
    CHECK_FALSE( has_unknown_msg() );
}

TEST_CASE( "world state after exiting overmap routes F1 to shell key table without leaking",
           "[ui][ui2_overmap][overlay_kb]" )
{
    overmap_ui2_test_scope scope;
    override_option opt_proto( "IMGUI_PROTOTYPE", "true" );
    override_option opt_keybar( "UI2_KEYBAR", "true" );

    ui2_test::cata_imgui_runtime_fixture runtime( 1280, 720 );
    if( !runtime.valid() ) {
        WARN( "Skipping SDL runtime test because software renderer is unavailable" );
        return;
    }

    // Enter and exit overmap to mirror returning to world state with bare shell bar.
    {
        cata_imgui::legacy_popup_scope legacy_gate;
        om::session_scope overmap_session( true );
        REQUIRE( om::is_active() );
        runtime.render();
    }
    REQUIRE_FALSE( om::is_active() );
    REQUIRE( cata_imgui::is_open() );
    REQUIRE_FALSE( ui2::shell::any_open() );
    runtime.render();

    const auto f1_down = ui2_test::make_key_event(
                             runtime.window, SDL_EVENT_KEY_DOWN, SDLK_F1, SDL_SCANCODE_F1 );
    const auto f1_up = ui2_test::make_key_event(
                           runtime.window, SDL_EVENT_KEY_UP, SDLK_F1, SDL_SCANCODE_F1 );
    const auto esc_down = ui2_test::make_key_event(
                              runtime.window, SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE );
    const auto esc_up = ui2_test::make_key_event(
                            runtime.window, SDL_EVENT_KEY_UP, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE );
    const auto q_down = ui2_test::make_key_event(
                            runtime.window, SDL_EVENT_KEY_DOWN, SDLK_Q, SDL_SCANCODE_Q );
    const auto q_up = ui2_test::make_key_event(
                          runtime.window, SDL_EVENT_KEY_UP, SDLK_Q, SDL_SCANCODE_Q );

    // Press F1 on bare shell bar: consumed and opens shell F1 key table modal.
    CHECK( cata_imgui::process_event( f1_down ) );
    CHECK( cata_imgui::process_event( f1_up ) );
    runtime.render();
    CHECK( ui2::shell::keys_help_open() );
    CHECK( cata_imgui::want_capture_keyboard() );

    // Ordinary keys are captured while shell F1 key table is open.
    CHECK( cata_imgui::process_event( q_down ) );
    CHECK( cata_imgui::process_event( q_up ) );

    // Esc closes shell F1 key table without hiding the shell bar.
    CHECK( cata_imgui::process_event( esc_down ) );
    CHECK( cata_imgui::process_event( esc_up ) );
    runtime.render();
    CHECK_FALSE( ui2::shell::keys_help_open() );
    CHECK( cata_imgui::is_open() );

    // Press F1 again to open, then F1 again to toggle closed.
    CHECK( cata_imgui::process_event( f1_down ) );
    CHECK( cata_imgui::process_event( f1_up ) );
    runtime.render();
    CHECK( ui2::shell::keys_help_open() );
    CHECK( cata_imgui::process_event( f1_down ) );
    CHECK( cata_imgui::process_event( f1_up ) );
    runtime.render();
    CHECK_FALSE( ui2::shell::keys_help_open() );

    // Hidden UI2 state (F10 hidden): F1 still routes cleanly to shell key table and
    // Esc restores hidden world state.
    cata_imgui::toggle();
    REQUIRE_FALSE( cata_imgui::is_open() );
    CHECK( cata_imgui::process_event( f1_down ) );
    CHECK( cata_imgui::process_event( f1_up ) );
    runtime.render();
    CHECK( ui2::shell::keys_help_open() );
    CHECK( cata_imgui::is_open() );
    CHECK_FALSE( ui2::shell::is_shell_bar_visible() );
    CHECK( cata_imgui::process_event( esc_down ) );
    CHECK( cata_imgui::process_event( esc_up ) );
    runtime.render();
    CHECK_FALSE( ui2::shell::keys_help_open() );
    CHECK_FALSE( cata_imgui::is_open() );
}

#endif // TILES
