#if defined( TILES )

#include <SDL3/SDL.h>
#include <imgui.h>

#include <algorithm>
#include <string>
#include <vector>

#include "avatar.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2.h"
#include "cata_imgui_ui2_activate.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_shell.h"
#include "cata_imgui_ui2_world.h"
#include "catch/catch.hpp"
#include "item.h"
#include "map/map.h"
#include "options_helpers.h"
#include "state_helpers.h"
#include "ui2_runtime_fixture.h"

namespace
{

namespace act = ui2::activate;

struct activate_test_scope {
    activate_test_scope() {
        clear_all_state();
        ui2::all_bindings::abandon_request();
        ui2::all_bindings::take_reopen_request();
        ui2::shell::close_all();
        ui2::shell::reset_session();
        act::reset_session();
    }

    ~activate_test_scope() {
        ui2::all_bindings::abandon_request();
        ui2::all_bindings::take_reopen_request();
        act::set_open( false );
        act::reset_session();
        ui2::shell::close_all();
        ui2::shell::reset_session();
        clear_all_state();
    }

    activate_test_scope( const activate_test_scope & ) = delete;
    auto operator=( const activate_test_scope & ) -> activate_test_scope & = delete;
};

auto add_backpack_item( avatar &you, const std::string &type_id, char invlet = '\0' )
-> item * // *NOPAD*
{
    detached_ptr<item> spawned = item::spawn( type_id );
    item &added = you.i_add( std::move( spawned ), false );
    if( invlet != '\0' ) {
        added.invlet = invlet;
    }
    return &added;
}

auto send_text_input( SDL_Window *window, const char *text ) -> SDL_Event
{
    SDL_Event event{};
    event.type = SDL_EVENT_TEXT_INPUT;
    event.text.windowID = SDL_GetWindowID( window );
    event.text.text = text;
    return event;
}

auto click_rect_center( ui2_test::cata_imgui_runtime_fixture &fx,
                        const act::context_menu_rect &rect, Uint8 button ) -> void
{
    const float cx = ( rect.x0 + rect.x1 ) * 0.5f;
    const float cy = ( rect.y0 + rect.y1 ) * 0.5f;
    const auto move = ui2_test::make_mouse_motion( fx.window, cx, cy );
    cata_imgui::process_event( move );
    fx.render();
    const auto down = ui2_test::make_mouse_button( fx.window, true, cx, cy, button );
    cata_imgui::process_event( down );
    fx.render();
    const auto up = ui2_test::make_mouse_button( fx.window, false, cx, cy, button );
    cata_imgui::process_event( up );
    fx.render();
}

} // namespace

TEST_CASE( "ui2 activate collects wielded/inventory/ground radius-1 items and filters by tab and text",
           "[ui2_activate][ui]" )
{
    activate_test_scope scope;
    avatar &you = get_avatar();
    map &here = get_map();

    // Backpack: charged flashlight (usable tool), uncharged carver_off (denied tool,
    // charges_per_use == 1), bandages (consumable), and rock (not activatable -> excluded).
    item *charged_light = add_backpack_item( you, "flashlight", 'f' );
    REQUIRE( charged_light != nullptr );
    charged_light->ammo_set( itype_id( "battery" ), 10 );

    item *dead_tool = add_backpack_item( you, "carver_off", 'd' );
    REQUIRE( dead_tool != nullptr );

    item *meds = add_backpack_item( you, "bandages", 'b' );
    REQUIRE( meds != nullptr );

    item *stone = add_backpack_item( you, "rock", 'r' );
    REQUIRE( stone != nullptr );

    // Wielded lighter -> gear_weapons & tools.
    detached_ptr<item> lighter = item::spawn( "lighter" );
    if( !lighter->ammo_default().is_null() ) {
        lighter->ammo_set( lighter->ammo_default(), 10 );
    }
    item *wielded_ptr = lighter.get();
    REQUIRE_FALSE( you.wield( std::move( lighter ) ) );

    // Ground within radius 1 (included) vs radius 3 (excluded).
    detached_ptr<item> near_light = item::spawn( "flashlight" );
    near_light->ammo_set( itype_id( "battery" ), 5 );
    item *near_ptr = near_light.get();
    here.add_item( you.bub_pos() + tripoint_rel_ms::east(), std::move( near_light ) );

    detached_ptr<item> far_light = item::spawn( "flashlight" );
    far_light->ammo_set( itype_id( "battery" ), 5 );
    item *far_ptr = far_light.get();
    here.add_item( you.bub_pos() + tripoint_rel_ms( 3, 0, 0 ), std::move( far_light ) );

    REQUIRE( act::open( you ) );
    const auto &all = act::entries();

    const auto has_ptr = [&]( const item * ptr ) {
        return std::ranges::any_of( all, [ptr]( const act::entry_info & e ) {
            return e.ptr == ptr;
        } );
    };
    const auto find_ptr = [&]( const item * ptr ) -> const act::entry_info * {
        const auto it = std::ranges::find_if( all, [ptr]( const act::entry_info & e ) {
            return e.ptr == ptr;
        } );
        return it != all.end() ? &*it : nullptr;
    };

    CHECK( has_ptr( charged_light ) );
    CHECK( has_ptr( dead_tool ) );
    CHECK( has_ptr( meds ) );
    CHECK( has_ptr( wielded_ptr ) );
    CHECK( has_ptr( near_ptr ) );
    CHECK_FALSE( has_ptr( stone ) );
    CHECK_FALSE( has_ptr( far_ptr ) );

    const auto *charged_entry = find_ptr( charged_light );
    const auto *dead_entry = find_ptr( dead_tool );
    const auto *wielded_entry = find_ptr( wielded_ptr );
    const auto *near_entry = find_ptr( near_ptr );
    REQUIRE( charged_entry != nullptr );
    REQUIRE( dead_entry != nullptr );
    REQUIRE( wielded_entry != nullptr );
    REQUIRE( near_entry != nullptr );

    CHECK( charged_entry->usable );
    CHECK( charged_entry->denial.empty() );
    CHECK_FALSE( dead_entry->usable );
    CHECK_FALSE( dead_entry->denial.empty() );
    CHECK( wielded_entry->source == act::source_kind::wielded );
    CHECK( near_entry->source == act::source_kind::ground );

    // Category tabs filter accurately.
    act::set_tab( act::category_tab::consumables );
    const auto cons = act::visible_entries();
    CHECK( std::ranges::any_of( cons, [meds]( const act::entry_info & e ) {
        return e.ptr == meds;
    } ) );
    CHECK_FALSE( std::ranges::any_of( cons, [charged_light]( const act::entry_info & e ) {
        return e.ptr == charged_light;
    } ) );

    act::set_tab( act::category_tab::gear_weapons );
    const auto gear = act::visible_entries();
    CHECK( std::ranges::any_of( gear, [wielded_ptr]( const act::entry_info & e ) {
        return e.ptr == wielded_ptr;
    } ) );

    act::set_tab( act::category_tab::tools );
    const auto tools = act::visible_entries();
    CHECK( std::ranges::any_of( tools, [charged_light]( const act::entry_info & e ) {
        return e.ptr == charged_light;
    } ) );

    // Text filter narrows and clearing restores all entries.
    act::set_tab( act::category_tab::all );
    const auto total_before = act::visible_entries().size();
    REQUIRE( total_before >= 5 );
    act::set_filter( meds->display_name() );
    const auto filtered = act::visible_entries();
    REQUIRE( filtered.size() == 1 );
    CHECK( filtered.front().ptr == meds );

    act::set_filter( "" );
    CHECK( act::visible_entries().size() == total_before );
}

TEST_CASE( "ui2 activate keyboard navigation, invlet hotkey and real item activation",
           "[ui2_activate][ui]" )
{
    activate_test_scope scope;
    avatar &you = get_avatar();

    item *charged_light = add_backpack_item( you, "flashlight", 'f' );
    REQUIRE( charged_light != nullptr );
    charged_light->ammo_set( itype_id( "battery" ), 10 );

    item *dead_tool = add_backpack_item( you, "carver_off", 'd' );
    REQUIRE( dead_tool != nullptr );

    item *meds = add_backpack_item( you, "bandages", 'b' );
    REQUIRE( meds != nullptr );

    REQUIRE( act::open( you ) );
    REQUIRE( act::visible_entries().size() == 3 );
    CHECK( act::selected_display_index() == 0 );

    CHECK( act::handle_key( SDLK_DOWN, false, false ) );
    CHECK( act::selected_display_index() == 1 );
    CHECK( act::handle_key( SDLK_END, false, false ) );
    CHECK( act::selected_display_index() == 2 );
    CHECK( act::handle_key( SDLK_HOME, false, false ) );
    CHECK( act::selected_display_index() == 0 );
    CHECK( act::handle_key( SDLK_PAGEDOWN, false, false ) );
    CHECK( act::handle_key( SDLK_PAGEUP, false, false ) );

    // Disabled item invlet selects the row and reports denial without closing.
    CHECK( act::apply_invlet( 'd' ) );
    CHECK( act::is_open() );
    CHECK_FALSE( act::has_deferred_action() );
    CHECK_FALSE( act::status_message_for_test().empty() );
    REQUIRE( act::selected_entry().has_value() );
    CHECK( act::selected_entry()->ptr == dead_tool );

    // Usable item invlet queues real activation and closes the panel.
    CHECK( act::apply_invlet( 'f' ) );
    CHECK_FALSE( act::is_open() );
    REQUIRE( act::has_deferred_action() );
    CHECK( act::take_deferred_action() );
    CHECK( charged_light->typeId().str() == "flashlight_on" );
}

TEST_CASE( "ui2 activate right-click context menu and inline use button trigger real actions",
           "[ui2_activate][ui]" )
{
    activate_test_scope scope;
    override_option ui2_opt( "IMGUI_PROTOTYPE", "true" );
    ui2_test::cata_imgui_runtime_fixture fx( 1366, 768 );
    REQUIRE( fx.valid() );

    avatar &you = get_avatar();
    item *charged_light = add_backpack_item( you, "flashlight", 'f' );
    REQUIRE( charged_light != nullptr );
    charged_light->ammo_set( itype_id( "battery" ), 10 );

    item *dead_tool = add_backpack_item( you, "carver_off", 'd' );
    REQUIRE( dead_tool != nullptr );

    REQUIRE( act::try_open_for_avatar( you ) );
    REQUIRE( act::is_open() );
    fx.render();

    const auto &rects = act::row_rects_for_test();
    REQUIRE( rects.size() == 2 );
    CHECK( act::focus_ring_visible() );

    // Locate the disabled carver_off row and right-click it.
    const auto dead_it = std::ranges::find_if( rects, [&]( const act::row_rect & r ) {
        return r.source_index >= 0 &&
               static_cast<std::size_t>( r.source_index ) < act::entries().size() &&
               act::entries()[static_cast<std::size_t>( r.source_index )].ptr == dead_tool;
    } );
    REQUIRE( dead_it != rects.end() );
    const act::row_rect dead_rect = *dead_it;

    click_rect_center( fx, dead_rect.rect, SDL_BUTTON_RIGHT );
    fx.render();

    const auto &menu = act::context_menu_state_for_test();
    REQUIRE( menu.open );
    REQUIRE( menu.valid );
    REQUIRE( menu.items.size() == 2 );
    CHECK( menu.cancel_visible );
    CHECK( menu.items[0].id == act::row_action_id::activate );
    CHECK_FALSE( menu.items[0].enabled );
    CHECK_FALSE( menu.items[0].reason.empty() );
    CHECK( menu.items[1].id == act::row_action_id::details );
    CHECK( menu.items[1].enabled );

    // Inline row actions share the exact same single source as the context menu.
    const auto inline_actions = act::inline_row_actions_for_test();
    REQUIRE( inline_actions.size() == menu.items.size() );
    CHECK( inline_actions[0].action_id == menu.items[0].action_id );
    CHECK( inline_actions[0].enabled == menu.items[0].enabled );
    CHECK( inline_actions[0].reason == menu.items[0].reason );

    // Click "查看详情" inside the right-click menu.
    const act::context_menu_rect details_rect = menu.items[1].rect;
    click_rect_center( fx, details_rect, SDL_BUTTON_LEFT );
    fx.render();
    CHECK_FALSE( act::context_menu_open() );
    CHECK( act::details_viewed_key_for_test() == dead_rect.key );
    CHECK( act::focused_slot() == act::focus_slot::detail );

    // Now click the inline "使用" button on the charged flashlight row (even with
    // sibling rows remaining in the loop) and verify clean post-close state.
    const auto charged_it = std::ranges::find_if(
    act::row_rects_for_test(), [&]( const act::row_rect & r ) {
        return r.source_index >= 0 &&
               static_cast<std::size_t>( r.source_index ) < act::entries().size() &&
               act::entries()[static_cast<std::size_t>( r.source_index )].ptr == charged_light;
    } );
    REQUIRE( charged_it != act::row_rects_for_test().end() );
    const act::context_menu_rect use_btn = charged_it->use_button_rect;
    click_rect_center( fx, use_btn, SDL_BUTTON_LEFT );

    CHECK_FALSE( act::is_open() );
    CHECK( act::entries().empty() );
    CHECK( act::visible_indices().empty() );
    CHECK( act::row_rects_for_test().empty() );
    CHECK_FALSE( act::context_menu_open() );
    REQUIRE( act::has_deferred_action() );
    CHECK( act::take_deferred_action() );
    CHECK( charged_light->typeId().str() == "flashlight_on" );

    // Reopen with multiple usable items and trigger the first row's inline
    // "使用" button so the row loop continues through later rows on the same frame.
    item *second_light = add_backpack_item( you, "flashlight", 'g' );
    REQUIRE( second_light != nullptr );
    second_light->ammo_set( itype_id( "battery" ), 10 );

    REQUIRE( act::try_open_for_avatar( you ) );
    fx.render();
    const auto &multi_rects = act::row_rects_for_test();
    REQUIRE( multi_rects.size() >= 3 );
    const auto first_usable = std::ranges::find_if( multi_rects, [&]( const act::row_rect & r ) {
        return r.source_index >= 0 &&
               static_cast<std::size_t>( r.source_index ) < act::entries().size() &&
               act::entries()[static_cast<std::size_t>( r.source_index )].usable &&
               r.display_row < static_cast<int>( multi_rects.size() ) - 1;
    } );
    REQUIRE( first_usable != multi_rects.end() );
    const act::context_menu_rect first_use_btn = first_usable->use_button_rect;
    click_rect_center( fx, first_use_btn, SDL_BUTTON_LEFT );

    CHECK_FALSE( act::is_open() );
    CHECK( act::entries().empty() );
    CHECK( act::visible_indices().empty() );
    CHECK( act::row_rects_for_test().empty() );
    CHECK_FALSE( act::context_menu_open() );
    REQUIRE( act::has_deferred_action() );
    CHECK( act::take_deferred_action() );
}

TEST_CASE( "ui2 activate layered Escape, F1 key table, focus ring and text isolation",
           "[ui2_activate][ui]" )
{
    activate_test_scope scope;
    override_option ui2_opt( "IMGUI_PROTOTYPE", "true" );
    override_option keybar_opt( "UI2_KEYBAR", "true" );
    ui2_test::cata_imgui_runtime_fixture fx( 1366, 768 );
    REQUIRE( fx.valid() );

    avatar &you = get_avatar();
    item *charged_light = add_backpack_item( you, "flashlight", 'f' );
    REQUIRE( charged_light != nullptr );
    charged_light->ammo_set( itype_id( "battery" ), 10 );

    item *dead_tool = add_backpack_item( you, "carver_off", 'd' );
    REQUIRE( dead_tool != nullptr );

    REQUIRE( act::try_open_for_avatar( you ) );
    fx.render();

    // F1 catalog ends with the shared all_bindings footer row.
    const auto table = act::key_table_entries();
    REQUIRE_FALSE( table.empty() );
    CHECK( table.back().id == act::key_id::all_bindings );
    CHECK( table.back().action == ui2::all_bindings::action_text() );
    CHECK_FALSE( act::key_handles( act::key_id::all_bindings, act::keybar_context_now() ) );
    CHECK_FALSE( act::keybar_shown_text().empty() );

    // Tab cycles through visible focus slots; Shift+Tab cycles backward.
    CHECK( act::focused_slot() == act::focus_slot::list );
    const auto tab_down = ui2_test::make_key_event( fx.window, SDL_EVENT_KEY_DOWN,
                          SDLK_TAB, SDL_SCANCODE_TAB );
    const auto tab_up = ui2_test::make_key_event( fx.window, SDL_EVENT_KEY_UP,
                        SDLK_TAB, SDL_SCANCODE_TAB );
    CHECK( cata_imgui::process_event( tab_down ) );
    cata_imgui::process_event( tab_up );
    fx.render();
    CHECK( act::focus_ring_visible() );
    const auto after_tab = act::focused_slot();
    CHECK( after_tab != act::focus_slot::list );
    const auto shift_tab_down = ui2_test::make_key_event( fx.window, SDL_EVENT_KEY_DOWN,
                                SDLK_TAB, SDL_SCANCODE_TAB, false, SDL_KMOD_LSHIFT );
    const auto shift_tab_up = ui2_test::make_key_event( fx.window, SDL_EVENT_KEY_UP,
                              SDLK_TAB, SDL_SCANCODE_TAB, false, SDL_KMOD_LSHIFT );
    CHECK( cata_imgui::process_event( shift_tab_down ) );
    cata_imgui::process_event( shift_tab_up );
    fx.render();
    CHECK( act::focused_slot() == act::focus_slot::list );

    // Focus filter box via Shift+Tab -> text input 'f' must NOT trigger invlet.
    CHECK( cata_imgui::process_event( shift_tab_down ) );
    cata_imgui::process_event( shift_tab_up );
    fx.render();
    REQUIRE( act::focused_slot() == act::focus_slot::filter );
    REQUIRE( act::filter_focused() );
    const auto text_f = send_text_input( fx.window, "f" );
    CHECK( cata_imgui::process_event( text_f ) );
    CHECK( act::is_open() );
    CHECK_FALSE( act::has_deferred_action() );

    // Escape layer 1: exits filter focus without closing panel.
    const auto esc_down = ui2_test::make_key_event( fx.window, SDL_EVENT_KEY_DOWN,
                          SDLK_ESCAPE, SDL_SCANCODE_ESCAPE );
    const auto esc_up = ui2_test::make_key_event( fx.window, SDL_EVENT_KEY_UP,
                        SDLK_ESCAPE, SDL_SCANCODE_ESCAPE );
    CHECK( cata_imgui::process_event( esc_down ) );
    cata_imgui::process_event( esc_up );
    fx.render();
    CHECK( act::is_open() );
    CHECK_FALSE( act::filter_focused() );
    CHECK( act::focused_slot() == act::focus_slot::list );

    // Open F1 key table -> text 'f' must NOT leak to list; Escape closes only F1.
    const auto f1_down = ui2_test::make_key_event( fx.window, SDL_EVENT_KEY_DOWN,
                         SDLK_F1, SDL_SCANCODE_F1 );
    const auto f1_up = ui2_test::make_key_event( fx.window, SDL_EVENT_KEY_UP,
                       SDLK_F1, SDL_SCANCODE_F1 );
    CHECK( cata_imgui::process_event( f1_down ) );
    cata_imgui::process_event( f1_up );
    fx.render();
    REQUIRE( act::keys_help_open() );
    CHECK( cata_imgui::process_event( text_f ) );
    CHECK( act::is_open() );
    CHECK_FALSE( act::has_deferred_action() );

    // Activate all_bindings footer row and verify reopen layering.
    act::activate_key_table_all_bindings();
    CHECK( act::all_bindings_pending() );
    CHECK( act::has_deferred_action() );
    ui2::all_bindings::abandon_request();
    act::reopen_key_table_after_all_bindings();
    fx.render();
    REQUIRE( act::keys_help_open() );

    CHECK( cata_imgui::process_event( esc_down ) );
    cata_imgui::process_event( esc_up );
    fx.render();
    CHECK_FALSE( act::keys_help_open() );
    CHECK( act::is_open() );

    // Open right-click menu -> text 'f' must NOT leak; Escape closes only menu.
    REQUIRE_FALSE( act::row_rects_for_test().empty() );
    click_rect_center( fx, act::row_rects_for_test().front().rect, SDL_BUTTON_RIGHT );
    fx.render();
    REQUIRE( act::context_menu_open() );
    CHECK( cata_imgui::process_event( text_f ) );
    CHECK( act::is_open() );
    CHECK_FALSE( act::has_deferred_action() );

    CHECK( cata_imgui::process_event( esc_down ) );
    cata_imgui::process_event( esc_up );
    fx.render();
    CHECK_FALSE( act::context_menu_open() );
    CHECK( act::is_open() );

    // Final Escape closes the panel and returns to game.
    CHECK( cata_imgui::process_event( esc_down ) );
    cata_imgui::process_event( esc_up );
    fx.render();
    CHECK_FALSE( act::is_open() );
    CHECK( act::has_deferred_action() );
    CHECK( act::take_deferred_action() );
}

TEST_CASE( "ui2 activate world a opens the UI2 panel with the shell bar visible",
           "[ui2_activate][ui][overlay_kb]" )
{
    activate_test_scope scope;
    const override_option ui2_on( "IMGUI_PROTOTYPE", "true" );
    const override_option keybar_opt( "UI2_KEYBAR", "true" );
    ui2_test::cata_imgui_runtime_fixture fx( 1366, 768 );
    REQUIRE( fx.valid() );

    avatar &you = get_avatar();
    item *charged_light = add_backpack_item( you, "flashlight", 'f' );
    REQUIRE( charged_light != nullptr );
    charged_light->ammo_set( itype_id( "battery" ), 10 );

    const auto open_bare_shell = [&]() {
        if( ui2::shell::active() != ui2::shell::panel::none ) {
            ui2::shell::close_all();
        }
        if( !cata_imgui::is_open() ) {
            cata_imgui::toggle();
        }
        ui2::shell::reset_session();
        fx.render();
        fx.render();
    };
    struct key_press_result {
        bool down_consumed = false;
        bool text_consumed = false;
    };
    const auto press_a = [&]() -> key_press_result {
        const SDL_Event a_down = ui2_test::make_key_event(
                                     fx.window, SDL_EVENT_KEY_DOWN, SDLK_A,
                                     SDL_SCANCODE_A );
        const bool down_consumed = cata_imgui::process_event( a_down );
        SDL_Event a_text{};
        a_text.type = SDL_EVENT_TEXT_INPUT;
        a_text.text.windowID = SDL_GetWindowID( fx.window );
        a_text.text.text = "a";
        const bool text_consumed = cata_imgui::process_event( a_text );
        const SDL_Event a_up = ui2_test::make_key_event(
                                   fx.window, SDL_EVENT_KEY_UP, SDLK_A,
                                   SDL_SCANCODE_A );
        cata_imgui::process_event( a_up );
        fx.render();
        return { .down_consumed = down_consumed, .text_consumed = text_consumed };
    };

    // Pure decision: open state mirrors the hidden-overlay `a` hotkey, but
    // shift chords and the disabled IMGUI_PROTOTYPE gate fall through.
    CHECK( ui2::shell::shell_hotkey_action( { .sdl_key = 'a' }, false, false, true ) ==
           ui2::shell::hotkey_action::open_activate );
    CHECK( ui2::shell::shell_hotkey_action( { .sdl_key = 'A' }, false, false, true ) ==
           ui2::shell::hotkey_action::open_activate );
    CHECK( ui2::shell::shell_hotkey_action( { .sdl_key = 'a', .shift = true }, false, false,
                                            true ) == ui2::shell::hotkey_action::none );
    CHECK( ui2::shell::shell_hotkey_action( { .sdl_key = 'a' }, false, false, false ) ==
           ui2::shell::hotkey_action::none );

    // Shell bar visible, no panel open (world state): real KEY_DOWN `a` opens
    // the UI2 activate panel, and its paired TEXT_INPUT is swallowed instead of
    // reaching the freshly opened list as an invlet.
    open_bare_shell();
    REQUIRE( cata_imgui::is_open() );
    REQUIRE( ui2::shell::active() == ui2::shell::panel::none );
    const auto first_press = press_a();
    CHECK( first_press.down_consumed );
    CHECK( first_press.text_consumed );
    CHECK( cata_imgui::is_open() );
    CHECK( act::is_open() );
    CHECK( ui2::shell::active() == ui2::shell::panel::activate );
    CHECK_FALSE( act::entries().empty() );
    CHECK_FALSE( act::has_deferred_action() );

    // The non-modal world inspector is still world state: `a` opens activate.
    ui2::shell::return_to_game();
    fx.render();
    open_bare_shell();
    ui2::shell::open( ui2::shell::panel::world );
    fx.render();
    REQUIRE( ui2::shell::active() == ui2::shell::panel::world );
    const auto world_press = press_a();
    CHECK( world_press.down_consumed );
    CHECK( world_press.text_consumed );
    CHECK( act::is_open() );
    CHECK( ui2::shell::active() == ui2::shell::panel::activate );

    // A modal business panel keeps its own keyboard ownership: `a` must not
    // close the gear panel and jump to activate.
    ui2::shell::return_to_game();
    fx.render();
    open_bare_shell();
    ui2::shell::open( ui2::shell::panel::gear );
    fx.render();
    REQUIRE( ui2::shell::active() == ui2::shell::panel::gear );
    press_a();
    CHECK_FALSE( act::is_open() );
    CHECK( ui2::shell::active() == ui2::shell::panel::gear );

    // IMGUI_PROTOTYPE=false restores the native fallback: the shell hotkey
    // declines `a` and the SDL event continues to the game action loop.
    ui2::shell::return_to_game();
    fx.render();
    open_bare_shell();
    {
        const override_option ui2_off( "IMGUI_PROTOTYPE", "false" );
        CHECK_FALSE( ui2::is_enabled() );
        CHECK_FALSE( ui2::shell::handle_hotkey( { .sdl_key = 'a' } ) );
        const SDL_Event a_down = ui2_test::make_key_event(
                                     fx.window, SDL_EVENT_KEY_DOWN, SDLK_A,
                                     SDL_SCANCODE_A );
        CHECK_FALSE( cata_imgui::process_event( a_down ) );
        const SDL_Event a_up = ui2_test::make_key_event(
                                   fx.window, SDL_EVENT_KEY_UP, SDLK_A,
                                   SDL_SCANCODE_A );
        cata_imgui::process_event( a_up );
        CHECK_FALSE( act::is_open() );
        CHECK( ui2::shell::active() == ui2::shell::panel::none );
    }
}

TEST_CASE( "ui2 activate falls back to legacy ASCII path when IMGUI_PROTOTYPE is false",
           "[ui2_activate][ui]" )
{
    activate_test_scope scope;
    ui2_test::cata_imgui_runtime_fixture fx( 1024, 768 );
    REQUIRE( fx.valid() );

    avatar &you = get_avatar();
    item *charged_light = add_backpack_item( you, "flashlight", 'f' );
    REQUIRE( charged_light != nullptr );
    charged_light->ammo_set( itype_id( "battery" ), 10 );

    {
        override_option ui2_off( "IMGUI_PROTOTYPE", "false" );
        CHECK_FALSE( ui2::is_enabled() );
        CHECK_FALSE( act::available() );
        CHECK_FALSE( act::try_open_for_avatar( you ) );
        CHECK_FALSE( act::is_open() );
    }

    {
        override_option ui2_on( "IMGUI_PROTOTYPE", "true" );
        CHECK( ui2::is_enabled() );
        CHECK( act::available() );
        CHECK( act::try_open_for_avatar( you ) );
        CHECK( act::is_open() );
    }
}

#endif // TILES
