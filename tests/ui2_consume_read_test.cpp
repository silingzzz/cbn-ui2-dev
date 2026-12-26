#if defined( TILES )

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <string>
#include <vector>

#include "avatar.h"
#include "calendar.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_consume.h"
#include "cata_imgui_ui2_shell.h"
#include "catch/catch.hpp"
#include "character.h"
#include "flag.h"
#include "item.h"
#include "map/map.h"
#include "map_helpers.h"
#include "options_helpers.h"
#include "player_activity.h"
#include "state_helpers.h"
#include "type_id.h"
#include "ui2_runtime_fixture.h"

namespace
{

struct consume_read_test_scope {
    consume_read_test_scope() {
        clear_all_state();
        ui2::all_bindings::abandon_request();
        ui2::all_bindings::take_reopen_request();
        ui2::shell::close_all();
        ui2::shell::reset_session();
        ui2::consume::reset_session();
        ui2::read::reset_session();
    }

    ~consume_read_test_scope() {
        ui2::all_bindings::abandon_request();
        ui2::all_bindings::take_reopen_request();
        ui2::consume::set_open( false );
        ui2::read::set_open( false );
        ui2::consume::reset_session();
        ui2::read::reset_session();
        ui2::shell::close_all();
        ui2::shell::reset_session();
        clear_all_state();
    }

    consume_read_test_scope( const consume_read_test_scope & ) = delete;
    auto operator=( const consume_read_test_scope & ) -> consume_read_test_scope & = delete;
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
                        const ui2::consume_common::context_menu_rect &rect,
                        Uint8 button ) -> void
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

auto has_entry_ptr( const std::vector<ui2::consume::entry_info> &rows, const item *ptr ) -> bool
{
    return std::ranges::any_of( rows, [ptr]( const auto & e ) {
        return e.ptr == ptr;
    } );
}

auto find_entry_ptr( const std::vector<ui2::consume::entry_info> &rows, const item *ptr )
-> const ui2::consume::entry_info * // *NOPAD*
{
    const auto it = std::ranges::find_if( rows, [ptr]( const auto & e ) {
        return e.ptr == ptr;
    } );
    return it != rows.end() ? &*it : nullptr;
}

} // namespace

TEST_CASE( "ui2 consume collects consumables, filters by tabs/search and shows nutrition details",
           "[ui2_consume][ui]" )
{
    consume_read_test_scope scope;
    override_option ui2_opt( "IMGUI_PROTOTYPE", "true" );
    avatar &you = get_avatar();

    item *apple = add_backpack_item( you, "apple", 'a' );
    REQUIRE( apple != nullptr );
    item *water = add_backpack_item( you, "water_clean", 'w' );
    REQUIRE( water != nullptr );
    item *bandages = add_backpack_item( you, "bandages", 'b' );
    REQUIRE( bandages != nullptr );
    item *rock = add_backpack_item( you, "rock", 'r' );
    REQUIRE( rock != nullptr );

    REQUIRE( ui2::consume::open( you ) );
    const auto &all = ui2::consume::entries();
    CHECK( has_entry_ptr( all, apple ) );
    CHECK( has_entry_ptr( all, water ) );
    CHECK( has_entry_ptr( all, bandages ) );
    CHECK_FALSE( has_entry_ptr( all, rock ) );

    const auto *apple_entry = find_entry_ptr( all, apple );
    REQUIRE( apple_entry != nullptr );
    CHECK( apple_entry->usable );
    CHECK( apple_entry->denial.empty() );
    CHECK( apple_entry->in_food );
    CHECK( apple_entry->kcal > 0 );
    CHECK( apple_entry->quench == 3 );
    CHECK( apple_entry->healthy == 1 );
    CHECK_FALSE( apple_entry->shelf_life_text.empty() );
    CHECK_FALSE( apple_entry->poison_risk_text.empty() );
    CHECK( apple_entry->detail_text.find( "热量" ) != std::string::npos );
    CHECK( apple_entry->detail_text.find( "水分" ) != std::string::npos );
    CHECK( apple_entry->detail_text.find( "保质期" ) != std::string::npos );
    CHECK( apple_entry->detail_text.find( "兴奋度" ) != std::string::npos );
    CHECK( apple_entry->detail_text.find( "健康" ) != std::string::npos );
    CHECK( apple_entry->detail_text.find( "中毒风险" ) != std::string::npos );

    ui2::consume::set_tab( ui2::consume::category_tab::food );
    const auto food = ui2::consume::visible_entries();
    CHECK( has_entry_ptr( food, apple ) );
    CHECK_FALSE( has_entry_ptr( food, water ) );
    CHECK_FALSE( has_entry_ptr( food, bandages ) );

    ui2::consume::set_tab( ui2::consume::category_tab::drink );
    const auto drink = ui2::consume::visible_entries();
    CHECK( has_entry_ptr( drink, water ) );
    CHECK_FALSE( has_entry_ptr( drink, apple ) );

    ui2::consume::set_tab( ui2::consume::category_tab::meds );
    const auto meds = ui2::consume::visible_entries();
    CHECK( has_entry_ptr( meds, bandages ) );
    CHECK_FALSE( has_entry_ptr( meds, apple ) );

    ui2::consume::set_tab( ui2::consume::category_tab::all );
    const auto total_before = ui2::consume::visible_entries().size();
    REQUIRE( total_before >= 3 );
    ui2::consume::set_filter( apple_entry->name );
    const auto filtered = ui2::consume::visible_entries();
    REQUIRE( filtered.size() == 1 );
    CHECK( filtered.front().ptr == apple );
    ui2::consume::set_filter( {} );
    CHECK( ui2::consume::visible_entries().size() == total_before );
}

TEST_CASE( "ui2 consume marks denied items with a reason and reports poison risk",
           "[ui2_consume][ui]" )
{
    consume_read_test_scope scope;
    override_option ui2_opt( "IMGUI_PROTOTYPE", "true" );
    avatar &you = get_avatar();

    item *banana = add_backpack_item( you, "banana", 'b' );
    REQUIRE( banana != nullptr );
    banana->set_flag( flag_DIRTY );

    REQUIRE( ui2::consume::open( you ) );
    const auto *entry = find_entry_ptr( ui2::consume::entries(), banana );
    REQUIRE( entry != nullptr );
    CHECK_FALSE( entry->usable );
    CHECK_FALSE( entry->denial.empty() );
    CHECK( ui2::consume::row_action_query_now().has_selection );
    const auto actions = ui2::consume::row_action_items( ui2::consume::row_action_query_now() );
    REQUIRE( actions.size() == 2 );
    CHECK( actions[0].id == ui2::consume::row_action_id::primary );
    CHECK_FALSE( actions[0].enabled );
    CHECK_FALSE( actions[0].reason.empty() );
    CHECK( actions[1].id == ui2::consume::row_action_id::details );
    CHECK( actions[1].enabled );

    // A denied invlet selects the row and reports the denial without queuing.
    CHECK( ui2::consume::apply_invlet( 'b' ) );
    CHECK( ui2::consume::is_open() );
    CHECK_FALSE( ui2::consume::has_deferred_action() );
    CHECK_FALSE( ui2::consume::status_message_for_test().empty() );
}

TEST_CASE( "ui2 read collects books, filters by tabs/search and shows skill and condition details",
           "[ui2_read][ui]" )
{
    consume_read_test_scope scope;
    override_option ui2_opt( "IMGUI_PROTOTYPE", "true" );
    set_time( calendar::turn_zero + 12_hours );
    avatar &you = get_avatar();

    item *textbook = add_backpack_item( you, "textbook_survival", 't' );
    REQUIRE( textbook != nullptr );
    item *novel = add_backpack_item( you, "novel_romance", 'n' );
    REQUIRE( novel != nullptr );
    item *cookbook = add_backpack_item( you, "cookbook", 'c' );
    REQUIRE( cookbook != nullptr );
    item *rock = add_backpack_item( you, "rock", 'r' );
    REQUIRE( rock != nullptr );

    you.set_skill_level( skill_id( "survival" ), 3 );
    REQUIRE( ui2::read::open( you ) );
    const auto &all = ui2::read::entries();
    CHECK( has_entry_ptr( all, textbook ) );
    CHECK( has_entry_ptr( all, novel ) );
    CHECK( has_entry_ptr( all, cookbook ) );
    CHECK_FALSE( has_entry_ptr( all, rock ) );

    const auto *textbook_entry = find_entry_ptr( all, textbook );
    REQUIRE( textbook_entry != nullptr );
    CHECK( textbook_entry->usable );
    CHECK( textbook_entry->in_skill );
    CHECK( textbook_entry->has_skill );
    CHECK( textbook_entry->skill_train_level == 6 );
    CHECK( textbook_entry->skill_current_level == 3 );
    CHECK_FALSE( textbook_entry->skill_name.empty() );
    CHECK( textbook_entry->progress_text.find( "阅读进度" ) != std::string::npos );
    CHECK( textbook_entry->progress_text.find( "可提升至 6 级" ) != std::string::npos );
    CHECK( textbook_entry->comprehension_text.find( "理解度" ) != std::string::npos );
    CHECK_FALSE( textbook_entry->time_text.empty() );
    CHECK( textbook_entry->light_text.find( "光照条件" ) != std::string::npos );
    CHECK( textbook_entry->detail_text.find( "对应技能" ) != std::string::npos );
    CHECK( textbook_entry->detail_text.find( "阅读进度" ) != std::string::npos );
    CHECK( textbook_entry->detail_text.find( "理解度" ) != std::string::npos );
    CHECK( textbook_entry->detail_text.find( "耗时" ) != std::string::npos );
    CHECK( textbook_entry->detail_text.find( "光照条件" ) != std::string::npos );

    ui2::read::set_tab( ui2::read::category_tab::skill );
    const auto skill = ui2::read::visible_entries();
    CHECK( has_entry_ptr( skill, textbook ) );
    CHECK_FALSE( has_entry_ptr( skill, novel ) );

    ui2::read::set_tab( ui2::read::category_tab::entertainment );
    const auto fun = ui2::read::visible_entries();
    CHECK( has_entry_ptr( fun, novel ) );
    CHECK_FALSE( has_entry_ptr( fun, textbook ) );

    ui2::read::set_tab( ui2::read::category_tab::recipes_ref );
    const auto recipes = ui2::read::visible_entries();
    CHECK( has_entry_ptr( recipes, cookbook ) );
    CHECK_FALSE( has_entry_ptr( recipes, novel ) );

    ui2::read::set_tab( ui2::read::category_tab::all );
    const auto total_before = ui2::read::visible_entries().size();
    REQUIRE( total_before >= 3 );
    ui2::read::set_filter( textbook_entry->name );
    const auto filtered = ui2::read::visible_entries();
    REQUIRE( filtered.size() == 1 );
    CHECK( filtered.front().ptr == textbook );
    ui2::read::set_filter( {} );
    CHECK( ui2::read::visible_entries().size() == total_before );
}

TEST_CASE( "ui2 read denies insufficient skill, full skill and darkness with clear reasons",
           "[ui2_read][ui]" )
{
    consume_read_test_scope scope;
    override_option ui2_opt( "IMGUI_PROTOTYPE", "true" );
    set_time( calendar::turn_zero + 12_hours );
    avatar &you = get_avatar();

    item *textbook = add_backpack_item( you, "textbook_survival", 't' );
    REQUIRE( textbook != nullptr );

    REQUIRE( ui2::read::open( you ) );
    const auto *entry = find_entry_ptr( ui2::read::entries(), textbook );
    REQUIRE( entry != nullptr );
    CHECK_FALSE( entry->usable );
    CHECK_FALSE( entry->denial.empty() );
    CHECK_FALSE( entry->time_text.empty() );

    you.set_skill_level( skill_id( "survival" ), 3 );
    ui2::read::refresh( you );
    entry = find_entry_ptr( ui2::read::entries(), textbook );
    REQUIRE( entry != nullptr );
    CHECK( entry->usable );

    you.set_skill_level( skill_id( "survival" ), 6 );
    ui2::read::refresh( you );
    entry = find_entry_ptr( ui2::read::entries(), textbook );
    REQUIRE( entry != nullptr );
    CHECK_FALSE( entry->usable );
    CHECK( entry->denial.find( "技能已满" ) != std::string::npos );

    you.set_skill_level( skill_id( "survival" ), 3 );
    you.add_effect( efftype_id( "blind" ), 1_hours );
    ui2::read::refresh( you );
    entry = find_entry_ptr( ui2::read::entries(), textbook );
    REQUIRE( entry != nullptr );
    CHECK_FALSE( entry->usable );
    CHECK_FALSE( entry->denial.empty() );
    CHECK( entry->light_text.find( "不足" ) != std::string::npos );
}

TEST_CASE( "ui2 consume runtime: row actions, context menu and real eat action",
           "[ui2_consume][ui]" )
{
    consume_read_test_scope scope;
    override_option ui2_opt( "IMGUI_PROTOTYPE", "true" );
    override_option keybar_opt( "UI2_KEYBAR", "true" );
    ui2_test::cata_imgui_runtime_fixture fx( 1366, 768 );
    REQUIRE( fx.valid() );
    avatar &you = get_avatar();

    item *apple = add_backpack_item( you, "apple", 'a' );
    REQUIRE( apple != nullptr );
    item *banana = add_backpack_item( you, "banana", 'b' );
    REQUIRE( banana != nullptr );
    banana->set_flag( flag_DIRTY );

    REQUIRE( ui2::consume::try_open_for_avatar( you ) );
    REQUIRE( ui2::consume::is_open() );
    fx.render();
    fx.render();
    REQUIRE( ui2::consume::row_rects_for_test().size() == 2 );
    CHECK( ui2::consume::focus_ring_visible() );

    const auto row_for = [&]( const item * ptr ) -> ui2::consume::row_rect {
        for( const auto &r : ui2::consume::row_rects_for_test() ) {
            if( r.source_index >= 0 &&
                static_cast<std::size_t>( r.source_index ) < ui2::consume::entries().size() &&
                ui2::consume::entries()[static_cast<std::size_t>( r.source_index )].ptr == ptr ) {
                return r;
            }
        }
        return {};
    };

    const ui2::consume::row_rect dirty_row = row_for( banana );
    REQUIRE( dirty_row.source_index >= 0 );
    click_rect_center( fx, dirty_row.rect, SDL_BUTTON_RIGHT );
    fx.render();
    const auto &menu = ui2::consume::context_menu_state_for_test();
    REQUIRE( menu.open );
    REQUIRE( menu.items.size() == 2 );
    CHECK( menu.cancel_visible );
    CHECK( menu.items[0].id == ui2::consume::row_action_id::primary );
    CHECK_FALSE( menu.items[0].enabled );
    CHECK_FALSE( menu.items[0].reason.empty() );
    CHECK( menu.items[0].label.find( "食用/服用" ) != std::string::npos );
    CHECK( menu.items[0].label.find( menu.items[0].reason ) != std::string::npos );
    CHECK( menu.items[1].id == ui2::consume::row_action_id::details );
    CHECK( menu.items[1].enabled );

    const auto inline_actions = ui2::consume::inline_row_actions_for_test();
    REQUIRE( inline_actions.size() == menu.items.size() );
    CHECK( inline_actions[0].enabled == menu.items[0].enabled );
    CHECK( inline_actions[0].reason == menu.items[0].reason );

    click_rect_center( fx, menu.items[1].rect, SDL_BUTTON_LEFT );
    fx.render();
    CHECK_FALSE( ui2::consume::context_menu_open() );
    CHECK( ui2::consume::details_viewed_key_for_test() == dirty_row.key );
    CHECK( ui2::consume::focused_slot() == ui2::consume::focus_slot::detail );
    CHECK( ui2::consume::is_open() );

    // Inline action button on the clean apple closes the panel and eats it.
    you.set_stored_kcal( you.max_stored_kcal() / 2 );
    you.set_thirst( 1000 );
    const auto before = ui2::consume::entries().size();
    const ui2::consume::row_rect apple_row = row_for( apple );
    REQUIRE( apple_row.source_index >= 0 );
    click_rect_center( fx, apple_row.action_button_rect, SDL_BUTTON_LEFT );
    CHECK_FALSE( ui2::consume::is_open() );
    REQUIRE( ui2::consume::has_deferred_action() );
    CHECK( ui2::consume::take_deferred_action() );
    const auto after_rows = ui2::consume::collect_entries( you );
    CHECK_FALSE( has_entry_ptr( after_rows, apple ) );
    CHECK( has_entry_ptr( after_rows, banana ) );
    CHECK( after_rows.size() + 1 == before );
}

TEST_CASE( "ui2 read runtime: row actions, context menu and real read action",
           "[ui2_read][ui]" )
{
    consume_read_test_scope scope;
    override_option ui2_opt( "IMGUI_PROTOTYPE", "true" );
    override_option keybar_opt( "UI2_KEYBAR", "true" );
    set_time( calendar::turn_zero + 12_hours );
    ui2_test::cata_imgui_runtime_fixture fx( 1366, 768 );
    REQUIRE( fx.valid() );
    avatar &you = get_avatar();

    item *textbook = add_backpack_item( you, "textbook_survival", 't' );
    REQUIRE( textbook != nullptr );
    item *novel = add_backpack_item( you, "novel_romance", 'n' );
    REQUIRE( novel != nullptr );

    REQUIRE( ui2::read::try_open_for_avatar( you ) );
    REQUIRE( ui2::read::is_open() );
    fx.render();
    fx.render();
    REQUIRE( ui2::read::row_rects_for_test().size() == 2 );
    CHECK( ui2::read::focus_ring_visible() );

    const auto row_for = [&]( const item * ptr ) -> ui2::read::row_rect {
        for( const auto &r : ui2::read::row_rects_for_test() ) {
            if( r.source_index >= 0 &&
                static_cast<std::size_t>( r.source_index ) < ui2::read::entries().size() &&
                ui2::read::entries()[static_cast<std::size_t>( r.source_index )].ptr == ptr ) {
                return r;
            }
        }
        return {};
    };

    const ui2::read::row_rect denied_row = row_for( textbook );
    REQUIRE( denied_row.source_index >= 0 );
    click_rect_center( fx, denied_row.rect, SDL_BUTTON_RIGHT );
    fx.render();
    const auto &menu = ui2::read::context_menu_state_for_test();
    REQUIRE( menu.open );
    REQUIRE( menu.items.size() == 2 );
    CHECK( menu.items[0].id == ui2::read::row_action_id::primary );
    CHECK_FALSE( menu.items[0].enabled );
    CHECK_FALSE( menu.items[0].reason.empty() );
    CHECK( menu.items[0].label.find( "阅读" ) != std::string::npos );
    CHECK( menu.items[0].label.find( menu.items[0].reason ) != std::string::npos );
    CHECK( menu.items[1].enabled );

    click_rect_center( fx, menu.items[0].rect, SDL_BUTTON_LEFT );
    fx.render();
    CHECK( ui2::read::is_open() );
    CHECK_FALSE( ui2::read::has_deferred_action() );

    // Cancel the menu through its cancel row.
    const auto &cancel_menu = ui2::read::context_menu_state_for_test();
    REQUIRE( cancel_menu.open );
    REQUIRE( cancel_menu.cancel_visible );
    click_rect_center( fx, cancel_menu.cancel_rect, SDL_BUTTON_LEFT );
    fx.render();
    CHECK_FALSE( ui2::read::context_menu_open() );
    CHECK( ui2::read::is_open() );

    // Use the inline read action on the usable novel.
    const ui2::read::row_rect novel_row = row_for( novel );
    REQUIRE( novel_row.source_index >= 0 );
    click_rect_center( fx, novel_row.action_button_rect, SDL_BUTTON_LEFT );
    CHECK_FALSE( ui2::read::is_open() );
    REQUIRE( ui2::read::has_deferred_action() );
    CHECK( ui2::read::take_deferred_action() );
    CHECK( you.activity.get() != nullptr );
}

TEST_CASE( "ui2 consume/read key bar, F1 table, focus ring, layered Esc and input isolation",
           "[ui2_consume][ui2_read][ui]" )
{
    consume_read_test_scope scope;
    override_option ui2_opt( "IMGUI_PROTOTYPE", "true" );
    override_option keybar_opt( "UI2_KEYBAR", "true" );
    set_time( calendar::turn_zero + 12_hours );
    ui2_test::cata_imgui_runtime_fixture fx( 1366, 768 );
    REQUIRE( fx.valid() );
    avatar &you = get_avatar();

    item *apple = add_backpack_item( you, "apple", 'a' );
    REQUIRE( apple != nullptr );
    item *novel = add_backpack_item( you, "novel_romance", 'n' );
    REQUIRE( novel != nullptr );

    const auto press_key = [&]( SDL_Keycode key, SDL_Scancode scan,
                                SDL_Keymod mod = SDL_KMOD_NONE ) -> bool {
        const auto down = ui2_test::make_key_event( fx.window, SDL_EVENT_KEY_DOWN,
                          key, scan, false, mod );
        const auto up = ui2_test::make_key_event( fx.window, SDL_EVENT_KEY_UP,
                        key, scan, false, mod );
        const bool handled = cata_imgui::process_event( down );
        cata_imgui::process_event( up );
        fx.render();
        return handled;
    };

#define EXERCISE_PANEL( NS, OPEN_EXPR ) do { \
        REQUIRE( OPEN_EXPR ); \
        fx.render(); \
        const auto table = NS::key_table_entries(); \
        REQUIRE_FALSE( table.empty() ); \
        CHECK( table.back().id == NS::key_id::all_bindings ); \
        CHECK( table.back().action == ui2::all_bindings::action_text() ); \
        CHECK_FALSE( NS::key_handles( NS::key_id::all_bindings, NS::keybar_context_now() ) ); \
        const auto keybar = NS::keybar_shown_text(); \
        CHECK_FALSE( keybar.empty() ); \
        CHECK( keybar.find( "F1" ) != std::string::npos ); \
        CHECK( NS::focus_ring_visible() ); \
        CHECK( press_key( SDLK_TAB, SDL_SCANCODE_TAB ) ); \
        const auto after_tab = NS::focused_slot(); \
        CHECK( after_tab != NS::focus_slot::list ); \
        CHECK( NS::focus_ring_visible() ); \
        CHECK( press_key( SDLK_TAB, SDL_SCANCODE_TAB, SDL_KMOD_LSHIFT ) ); \
        CHECK( NS::focused_slot() == NS::focus_slot::list ); \
        CHECK( press_key( SDLK_TAB, SDL_SCANCODE_TAB, SDL_KMOD_LSHIFT ) ); \
        REQUIRE( NS::focused_slot() == NS::focus_slot::filter ); \
        REQUIRE( NS::filter_focused() ); \
        const auto typed = send_text_input( fx.window, "a" ); \
        CHECK( cata_imgui::process_event( typed ) ); \
        fx.render(); \
        CHECK( NS::is_open() ); \
        CHECK_FALSE( NS::has_deferred_action() ); \
        CHECK( press_key( SDLK_ESCAPE, SDL_SCANCODE_ESCAPE ) ); \
        CHECK( NS::is_open() ); \
        CHECK_FALSE( NS::filter_focused() ); \
        CHECK( NS::focused_slot() == NS::focus_slot::list ); \
        CHECK( press_key( SDLK_F1, SDL_SCANCODE_F1 ) ); \
        REQUIRE( NS::keys_help_open() ); \
        const auto leak_text = send_text_input( fx.window, "a" ); \
        CHECK( cata_imgui::process_event( leak_text ) ); \
        fx.render(); \
        CHECK( NS::is_open() ); \
        CHECK_FALSE( NS::has_deferred_action() ); \
        NS::open_key_table_all_bindings(); \
        CHECK( NS::all_bindings_pending() ); \
        CHECK( NS::has_deferred_action() ); \
        ui2::all_bindings::abandon_request(); \
        NS::reopen_key_table_after_all_bindings(); \
        fx.render(); \
        REQUIRE( NS::keys_help_open() ); \
        CHECK( press_key( SDLK_ESCAPE, SDL_SCANCODE_ESCAPE ) ); \
        CHECK_FALSE( NS::keys_help_open() ); \
        CHECK( NS::is_open() ); \
        REQUIRE_FALSE( NS::row_rects_for_test().empty() ); \
        click_rect_center( fx, NS::row_rects_for_test().front().rect, SDL_BUTTON_RIGHT ); \
        fx.render(); \
        REQUIRE( NS::context_menu_open() ); \
        const auto menu_text = send_text_input( fx.window, "a" ); \
        CHECK( cata_imgui::process_event( menu_text ) ); \
        fx.render(); \
        CHECK( NS::is_open() ); \
        CHECK_FALSE( NS::has_deferred_action() ); \
        CHECK( press_key( SDLK_ESCAPE, SDL_SCANCODE_ESCAPE ) ); \
        CHECK_FALSE( NS::context_menu_open() ); \
        CHECK( NS::is_open() ); \
        CHECK( press_key( SDLK_ESCAPE, SDL_SCANCODE_ESCAPE ) ); \
        CHECK_FALSE( NS::is_open() ); \
        CHECK( NS::has_deferred_action() ); \
        CHECK( NS::take_deferred_action() ); \
    } while( false )

    EXERCISE_PANEL( ui2::consume, ui2::consume::try_open_for_avatar( you ) );
    EXERCISE_PANEL( ui2::read, ui2::read::try_open_for_avatar( you ) );
#undef EXERCISE_PANEL
}

TEST_CASE( "ui2 consume and read real mouse single-click on inline and detail buttons executes actions",
           "[ui2_consume][ui2_read][ui]" )
{
    consume_read_test_scope scope;
    override_option ui2_opt( "IMGUI_PROTOTYPE", "true" );
    override_option keybar_opt( "UI2_KEYBAR", "true" );
    set_time( calendar::turn_zero + 12_hours );
    ui2_test::cata_imgui_runtime_fixture fx( 1366, 768 );
    REQUIRE( fx.valid() );
    avatar &you = get_avatar();
    you.set_stored_kcal( you.max_stored_kcal() / 2 );
    you.set_thirst( 1000 );

    const auto fast_click_rect = [&]( const ui2::consume_common::context_menu_rect & rect ) {
        const float cx = ( rect.x0 + rect.x1 ) * 0.5f;
        const float cy = ( rect.y0 + rect.y1 ) * 0.5f;
        // Fast down+up without an intervening render frame mirrors real-machine
        // clicks that land between overlay pumps.
        const auto down = ui2_test::make_mouse_button( fx.window, true, cx, cy, SDL_BUTTON_LEFT );
        const auto up = ui2_test::make_mouse_button( fx.window, false, cx, cy, SDL_BUTTON_LEFT );
        CHECK( cata_imgui::process_event( down ) );
        CHECK( cata_imgui::process_event( up ) );
        fx.render();
    };

    // 1. Consume inline button (fast single-click) consumes the apple cleanly,
    //    and row Selectable does not overlap the inline action button.
    item *apple_inline = add_backpack_item( you, "apple", 'a' );
    REQUIRE( apple_inline != nullptr );
    item *apple_detail = add_backpack_item( you, "apple", 'b' );
    REQUIRE( apple_detail != nullptr );
    // Keep two distinct entries by giving the second one a different type.
    item *orange_detail = add_backpack_item( you, "orange", 'o' );
    REQUIRE( orange_detail != nullptr );

    REQUIRE( ui2::consume::try_open_for_avatar( you ) );
    fx.render();
    fx.render();

    const auto find_consume_row = [&]( const item * ptr ) -> ui2::consume::row_rect {
        for( const auto &r : ui2::consume::row_rects_for_test() ) {
            if( r.source_index >= 0 &&
                static_cast<std::size_t>( r.source_index ) < ui2::consume::entries().size() &&
                ui2::consume::entries()[static_cast<std::size_t>( r.source_index )].ptr == ptr ) {
                return r;
            }
        }
        return {};
    };
    const auto find_detail_btn =
    []( const std::vector<ui2::consume_common::detail_action_rect> &rects,
        ui2::consume_common::row_action_id id ) -> ui2::consume_common::detail_action_rect {
        for( const auto &r : rects ) {
            if( r.id == id ) {
                return r;
            }
        }
        return {};
    };

    const auto orange_row = find_consume_row( orange_detail );
    REQUIRE( orange_row.source_index >= 0 );
    CHECK( orange_row.rect.x1 <= orange_row.action_button_rect.x0 );
    CHECK( orange_row.action_button_rect.x1 > orange_row.action_button_rect.x0 );

    const auto before_inline = ui2::consume::collect_entries( you ).size();
    fast_click_rect( orange_row.action_button_rect );
    CHECK_FALSE( ui2::consume::is_open() );
    REQUIRE( ui2::consume::has_deferred_action() );
    CHECK( ui2::consume::take_deferred_action() );
    const auto after_inline = ui2::consume::collect_entries( you );
    CHECK_FALSE( has_entry_ptr( after_inline, orange_detail ) );
    CHECK( after_inline.size() + 1 == before_inline );

    // 2. Consume right-pane primary button (standard click) also consumes cleanly.
    you.set_stored_kcal( you.max_stored_kcal() / 2 );
    you.set_thirst( 1000 );
    REQUIRE( ui2::consume::try_open_for_avatar( you ) );
    fx.render();
    fx.render();
    const auto count_apples = [&]() -> int {
        int total = 0;
        for( const auto &e : ui2::consume::collect_entries( you ) ) {
            if( e.ptr != nullptr && e.ptr->typeId() == itype_id( "apple" ) ) {
                total += e.counted_by_charges ? e.charges : e.count;
            }
        }
        return total;
    };
    const int apples_before = count_apples();
    REQUIRE( apples_before == 2 );
    const auto consume_detail_primary = find_detail_btn(
                                            ui2::consume::detail_action_rects_for_test(),
                                            ui2::consume::row_action_id::primary );
    REQUIRE( consume_detail_primary.enabled );
    REQUIRE( consume_detail_primary.rect.x1 > consume_detail_primary.rect.x0 );
    click_rect_center( fx, consume_detail_primary.rect, SDL_BUTTON_LEFT );
    CHECK_FALSE( ui2::consume::is_open() );
    REQUIRE( ui2::consume::has_deferred_action() );
    CHECK( ui2::consume::take_deferred_action() );
    CHECK( count_apples() == apples_before - 1 );

    // 2b. Disabled inline button and drag-off cancel must not consume or close.
    item *dirty_banana = add_backpack_item( you, "banana", 'd' );
    REQUIRE( dirty_banana != nullptr );
    dirty_banana->set_flag( flag_DIRTY );
    REQUIRE( ui2::consume::try_open_for_avatar( you ) );
    fx.render();
    fx.render();
    const auto dirty_row = find_consume_row( dirty_banana );
    REQUIRE( dirty_row.source_index >= 0 );
    fast_click_rect( dirty_row.action_button_rect );
    CHECK( ui2::consume::is_open() );
    CHECK_FALSE( ui2::consume::has_deferred_action() );
    const auto remaining_apple_row = [&]() -> ui2::consume::row_rect {
        for( const auto &r : ui2::consume::row_rects_for_test() ) {
            if( r.source_index >= 0 &&
                static_cast<std::size_t>( r.source_index ) < ui2::consume::entries().size() ) {
                const auto &e = ui2::consume::entries()[static_cast<std::size_t>( r.source_index )];
                if( e.ptr != nullptr && e.ptr->typeId() == itype_id( "apple" ) ) {
                    return r;
                }
            }
        }
        return {};
    }();
    REQUIRE( remaining_apple_row.source_index >= 0 );
    const float cx = ( remaining_apple_row.action_button_rect.x0 +
                       remaining_apple_row.action_button_rect.x1 ) * 0.5f;
    const float cy = ( remaining_apple_row.action_button_rect.y0 +
                       remaining_apple_row.action_button_rect.y1 ) * 0.5f;
    const auto down = ui2_test::make_mouse_button( fx.window, true, cx, cy, SDL_BUTTON_LEFT );
    const auto up_outside = ui2_test::make_mouse_button( fx.window, false, 10.0f, 10.0f,
                            SDL_BUTTON_LEFT );
    CHECK( cata_imgui::process_event( down ) );
    CHECK( cata_imgui::process_event( up_outside ) );
    fx.render();
    CHECK( ui2::consume::is_open() );
    CHECK_FALSE( ui2::consume::has_deferred_action() );
    ui2::consume::close();

    // 3. Read inline button (fast single-click) starts reading activity.
    item *novel = add_backpack_item( you, "novel_romance", 'n' );
    REQUIRE( novel != nullptr );
    REQUIRE( ui2::read::try_open_for_avatar( you ) );
    fx.render();
    fx.render();
    ui2::read::row_rect novel_row;
    for( const auto &r : ui2::read::row_rects_for_test() ) {
        if( r.source_index >= 0 &&
            static_cast<std::size_t>( r.source_index ) < ui2::read::entries().size() &&
            ui2::read::entries()[static_cast<std::size_t>( r.source_index )].ptr == novel ) {
            novel_row = r;
            break;
        }
    }
    REQUIRE( novel_row.source_index >= 0 );
    CHECK( novel_row.rect.x1 <= novel_row.action_button_rect.x0 );
    fast_click_rect( novel_row.action_button_rect );
    CHECK_FALSE( ui2::read::is_open() );
    REQUIRE( ui2::read::has_deferred_action() );
    CHECK( ui2::read::take_deferred_action() );
    CHECK( you.activity.get() != nullptr );

    // 4. Read right-pane primary button also starts reading activity.
    you.cancel_activity();
    REQUIRE( ui2::read::try_open_for_avatar( you ) );
    fx.render();
    fx.render();
    const auto read_detail_primary = find_detail_btn(
                                         ui2::read::detail_action_rects_for_test(),
                                         ui2::read::row_action_id::primary );
    REQUIRE( read_detail_primary.enabled );
    REQUIRE( read_detail_primary.rect.x1 > read_detail_primary.rect.x0 );
    fast_click_rect( read_detail_primary.rect );
    CHECK_FALSE( ui2::read::is_open() );
    REQUIRE( ui2::read::has_deferred_action() );
    CHECK( ui2::read::take_deferred_action() );
    CHECK( you.activity.get() != nullptr );
}

TEST_CASE( "ui2 consume and read fall back to legacy ASCII path when disabled or headless",
           "[ui2_consume][ui2_read][ui]" )
{
    consume_read_test_scope scope;
    avatar &you = get_avatar();

    // Headless / non-runtime: even with the option on, no ImGui runtime means
    // the legacy path must stay in charge.
    {
        override_option ui2_on( "IMGUI_PROTOTYPE", "true" );
        if( !cata_imgui::initialized() ) {
            CHECK_FALSE( ui2::consume::available() );
            CHECK_FALSE( ui2::consume::try_open_for_avatar( you ) );
            CHECK_FALSE( ui2::read::available() );
            CHECK_FALSE( ui2::read::try_open_for_avatar( you ) );
        }
    }

    ui2_test::cata_imgui_runtime_fixture fx( 1024, 768 );
    REQUIRE( fx.valid() );
    {
        override_option ui2_off( "IMGUI_PROTOTYPE", "false" );
        CHECK_FALSE( ui2::is_enabled() );
        CHECK_FALSE( ui2::consume::available() );
        CHECK_FALSE( ui2::consume::try_open_for_avatar( you ) );
        CHECK_FALSE( ui2::consume::is_open() );
        CHECK_FALSE( ui2::read::available() );
        CHECK_FALSE( ui2::read::try_open_for_avatar( you ) );
        CHECK_FALSE( ui2::read::is_open() );
    }
    {
        override_option ui2_on( "IMGUI_PROTOTYPE", "true" );
        CHECK( ui2::is_enabled() );
        CHECK( ui2::consume::available() );
        CHECK( ui2::consume::try_open_for_avatar( you ) );
        CHECK( ui2::consume::is_open() );
        CHECK( ui2::read::available() );
        CHECK( ui2::read::try_open_for_avatar( you ) );
        CHECK( ui2::read::is_open() );
    }
}

TEST_CASE( "ui2 consume and read context menu first item hovers and executes on real mouse click",
           "[ui2_consume][ui2_read][ui]" )
{
    consume_read_test_scope scope;
    override_option ui2_opt( "IMGUI_PROTOTYPE", "true" );
    override_option keybar_opt( "UI2_KEYBAR", "true" );
    set_time( calendar::turn_zero + 12_hours );
    ui2_test::cata_imgui_runtime_fixture fx( 1366, 768 );
    REQUIRE( fx.valid() );
    avatar &you = get_avatar();
    you.set_stored_kcal( you.max_stored_kcal() / 2 );
    you.set_thirst( 1000 );

    const auto hover_point = [&]( float x, float y ) -> ImGuiID {
        const auto move = ui2_test::make_mouse_motion( fx.window, x, y );
        cata_imgui::process_event( move );
        fx.render();
        return GImGui != nullptr ? GImGui->HoveredId : 0;
    };
    const auto assert_rect_hoverable = [&]( const ui2::consume_common::context_menu_rect & rect ) {
        REQUIRE( rect.x1 > rect.x0 );
        REQUIRE( rect.y1 > rect.y0 );
        const float cy = ( rect.y0 + rect.y1 ) * 0.5f;
        const float w = rect.x1 - rect.x0;
        CHECK( hover_point( rect.x0 + w * 0.2f, cy ) != 0 );
        CHECK( hover_point( rect.x0 + w * 0.5f, cy ) != 0 );
        CHECK( hover_point( rect.x0 + w * 0.8f, cy ) != 0 );
    };
    const auto fast_click_rect = [&]( const ui2::consume_common::context_menu_rect & rect ) {
        const float cx = ( rect.x0 + rect.x1 ) * 0.5f;
        const float cy = ( rect.y0 + rect.y1 ) * 0.5f;
        const auto down = ui2_test::make_mouse_button( fx.window, true, cx, cy, SDL_BUTTON_LEFT );
        const auto up = ui2_test::make_mouse_button( fx.window, false, cx, cy, SDL_BUTTON_LEFT );
        CHECK( cata_imgui::process_event( down ) );
        CHECK( cata_imgui::process_event( up ) );
        fx.render();
    };

    // 1. E panel: right-click usable apple -> hover 3 points on first item,
    //    details item, and cancel item; verify hoverid != 0, cancel/details,
    //    then click first item ("食用/服用") to execute real eat.
    item *apple = add_backpack_item( you, "apple", 'a' );
    REQUIRE( apple != nullptr );
    item *orange = add_backpack_item( you, "orange", 'o' );
    REQUIRE( orange != nullptr );

    REQUIRE( ui2::consume::try_open_for_avatar( you ) );
    fx.render();
    fx.render();

    const auto find_consume_row = [&]( const item * ptr ) -> ui2::consume::row_rect {
        for( const auto &r : ui2::consume::row_rects_for_test() ) {
            if( r.source_index >= 0 &&
                static_cast<std::size_t>( r.source_index ) < ui2::consume::entries().size() &&
                ui2::consume::entries()[static_cast<std::size_t>( r.source_index )].ptr == ptr ) {
                return r;
            }
        }
        return {};
    };

    const auto apple_row = find_consume_row( apple );
    REQUIRE( apple_row.source_index >= 0 );
    click_rect_center( fx, apple_row.rect, SDL_BUTTON_RIGHT );
    fx.render();
    const auto consume_menu = ui2::consume::context_menu_state_for_test();
    REQUIRE( consume_menu.open );
    REQUIRE( consume_menu.items.size() == 2 );
    REQUIRE( consume_menu.items[0].enabled );
    REQUIRE( consume_menu.items[1].enabled );
    REQUIRE( consume_menu.cancel_visible );

    assert_rect_hoverable( consume_menu.items[0].rect );
    assert_rect_hoverable( consume_menu.items[1].rect );
    assert_rect_hoverable( consume_menu.cancel_rect );

    // Standard click on first item ("食用/服用") eats the apple.
    const auto before_eat = ui2::consume::collect_entries( you ).size();
    click_rect_center( fx, consume_menu.items[0].rect, SDL_BUTTON_LEFT );
    CHECK_FALSE( ui2::consume::context_menu_open() );
    CHECK_FALSE( ui2::consume::is_open() );
    REQUIRE( ui2::consume::has_deferred_action() );
    CHECK( ui2::consume::take_deferred_action() );
    const auto after_eat = ui2::consume::collect_entries( you );
    CHECK_FALSE( has_entry_ptr( after_eat, apple ) );
    CHECK( after_eat.size() + 1 == before_eat );

    // Fast click (down+up without intervening render) on E context menu first
    // item also executes cleanly.
    you.set_stored_kcal( you.max_stored_kcal() / 2 );
    you.set_thirst( 1000 );
    REQUIRE( ui2::consume::try_open_for_avatar( you ) );
    fx.render();
    fx.render();
    const auto orange_row = find_consume_row( orange );
    REQUIRE( orange_row.source_index >= 0 );
    click_rect_center( fx, orange_row.rect, SDL_BUTTON_RIGHT );
    fx.render();
    const auto orange_menu = ui2::consume::context_menu_state_for_test();
    REQUIRE( orange_menu.open );
    REQUIRE( orange_menu.items.size() == 2 );
    REQUIRE( orange_menu.items[0].enabled );
    fast_click_rect( orange_menu.items[0].rect );
    CHECK_FALSE( ui2::consume::is_open() );
    REQUIRE( ui2::consume::has_deferred_action() );
    CHECK( ui2::consume::take_deferred_action() );
    CHECK_FALSE( has_entry_ptr( ui2::consume::collect_entries( you ), orange ) );

    // 2. R panel: right-click usable novel -> hover 3 points on first item
    //    ("阅读"), then click first item to start reading activity.
    item *novel = add_backpack_item( you, "novel_romance", 'n' );
    REQUIRE( novel != nullptr );
    REQUIRE( ui2::read::try_open_for_avatar( you ) );
    fx.render();
    fx.render();
    REQUIRE_FALSE( ui2::read::row_rects_for_test().empty() );
    const auto novel_row = ui2::read::row_rects_for_test().front();
    click_rect_center( fx, novel_row.rect, SDL_BUTTON_RIGHT );
    fx.render();
    const auto read_menu = ui2::read::context_menu_state_for_test();
    REQUIRE( read_menu.open );
    REQUIRE( read_menu.items.size() == 2 );
    REQUIRE( read_menu.items[0].enabled );
    REQUIRE( read_menu.items[1].enabled );
    REQUIRE( read_menu.cancel_visible );

    assert_rect_hoverable( read_menu.items[0].rect );
    assert_rect_hoverable( read_menu.items[1].rect );
    assert_rect_hoverable( read_menu.cancel_rect );

    click_rect_center( fx, read_menu.items[0].rect, SDL_BUTTON_LEFT );
    CHECK_FALSE( ui2::read::context_menu_open() );
    CHECK_FALSE( ui2::read::is_open() );
    REQUIRE( ui2::read::has_deferred_action() );
    CHECK( ui2::read::take_deferred_action() );
    CHECK( you.activity.get() != nullptr );

    // Fast click on R context menu first item also starts reading activity.
    you.cancel_activity();
    REQUIRE( ui2::read::try_open_for_avatar( you ) );
    fx.render();
    fx.render();
    REQUIRE_FALSE( ui2::read::row_rects_for_test().empty() );
    click_rect_center( fx, ui2::read::row_rects_for_test().front().rect, SDL_BUTTON_RIGHT );
    fx.render();
    const auto read_menu_fast = ui2::read::context_menu_state_for_test();
    REQUIRE( read_menu_fast.open );
    REQUIRE( read_menu_fast.items.size() == 2 );
    REQUIRE( read_menu_fast.items[0].enabled );
    fast_click_rect( read_menu_fast.items[0].rect );
    CHECK_FALSE( ui2::read::is_open() );
    REQUIRE( ui2::read::has_deferred_action() );
    CHECK( ui2::read::take_deferred_action() );
    CHECK( you.activity.get() != nullptr );
}

TEST_CASE( "ui2 read and consume 4 category tabs switch and filter on real mouse click",
           "[ui2_read][ui2_consume][ui]" )
{
    consume_read_test_scope scope;
    override_option ui2_opt( "IMGUI_PROTOTYPE", "true" );
    override_option keybar_opt( "UI2_KEYBAR", "true" );
    set_time( calendar::turn_zero + 12_hours );
    ui2_test::cata_imgui_runtime_fixture fx( 1366, 768 );
    REQUIRE( fx.valid() );
    avatar &you = get_avatar();

    // Books spanning all three R categories: skill, entertainment, recipes/ref.
    item *textbook = add_backpack_item( you, "textbook_survival", 't' );
    REQUIRE( textbook != nullptr );
    item *novel = add_backpack_item( you, "novel_romance", 'n' );
    REQUIRE( novel != nullptr );
    item *cookbook = add_backpack_item( you, "cookbook", 'c' );
    REQUIRE( cookbook != nullptr );
    you.set_skill_level( skill_id( "survival" ), 3 );

    const auto click_without_prior_hover =
    [&]( const ui2::consume_common::context_menu_rect & rect ) {
        const float cx = ( rect.x0 + rect.x1 ) * 0.5f;
        const float cy = ( rect.y0 + rect.y1 ) * 0.5f;
        // Mirrors clicking a tab before a 30 Hz hover frame has landed on it.
        const auto down = ui2_test::make_mouse_button( fx.window, true, cx, cy, SDL_BUTTON_LEFT );
        CHECK( cata_imgui::process_event( down ) );
        fx.render();
        const auto up = ui2_test::make_mouse_button( fx.window, false, cx, cy, SDL_BUTTON_LEFT );
        CHECK( cata_imgui::process_event( up ) );
        fx.render();
    };
    const auto fast_click_rect = [&]( const ui2::consume_common::context_menu_rect & rect ) {
        const float cx = ( rect.x0 + rect.x1 ) * 0.5f;
        const float cy = ( rect.y0 + rect.y1 ) * 0.5f;
        const auto down = ui2_test::make_mouse_button( fx.window, true, cx, cy, SDL_BUTTON_LEFT );
        const auto up = ui2_test::make_mouse_button( fx.window, false, cx, cy, SDL_BUTTON_LEFT );
        CHECK( cata_imgui::process_event( down ) );
        CHECK( cata_imgui::process_event( up ) );
        fx.render();
    };

    REQUIRE( ui2::read::try_open_for_avatar( you ) );
    fx.render();
    fx.render();
    REQUIRE( ui2::read::current_tab() == ui2::read::category_tab::all );
    REQUIRE( ui2::read::visible_entries().size() == 3 );
    const auto read_tabs = ui2::read::tab_rects_for_test();
    REQUIRE( read_tabs.size() == 4 );
    CHECK( read_tabs[0].selected );

    // Tab 1: 技能书 (click without prior hover frame)
    click_without_prior_hover( read_tabs[1].rect );
    CHECK( ui2::read::current_tab() == ui2::read::category_tab::skill );
    const auto skill_rows = ui2::read::visible_entries();
    CHECK( skill_rows.size() < 3 );
    CHECK( has_entry_ptr( skill_rows, textbook ) );
    CHECK_FALSE( has_entry_ptr( skill_rows, novel ) );
    fx.render();
    REQUIRE( ui2::read::tab_rects_for_test().size() == 4 );
    CHECK( ui2::read::tab_rects_for_test()[1].selected );

    // Tab 2: 娱乐读物 (fast down+up click)
    fast_click_rect( ui2::read::tab_rects_for_test()[2].rect );
    CHECK( ui2::read::current_tab() == ui2::read::category_tab::entertainment );
    const auto fun_rows = ui2::read::visible_entries();
    CHECK( fun_rows.size() == 1 );
    CHECK( has_entry_ptr( fun_rows, novel ) );
    CHECK_FALSE( has_entry_ptr( fun_rows, textbook ) );
    fx.render();
    CHECK( ui2::read::tab_rects_for_test()[2].selected );

    // Tab 3: 配方与参考 (standard hover + click)
    click_rect_center( fx, ui2::read::tab_rects_for_test()[3].rect, SDL_BUTTON_LEFT );
    CHECK( ui2::read::current_tab() == ui2::read::category_tab::recipes_ref );
    const auto recipe_rows = ui2::read::visible_entries();
    CHECK( recipe_rows.size() < 3 );
    CHECK( has_entry_ptr( recipe_rows, cookbook ) );
    CHECK_FALSE( has_entry_ptr( recipe_rows, novel ) );
    fx.render();
    CHECK( ui2::read::tab_rects_for_test()[3].selected );

    // Tab 0: 全部 (back to all 3 books)
    click_without_prior_hover( ui2::read::tab_rects_for_test()[0].rect );
    CHECK( ui2::read::current_tab() == ui2::read::category_tab::all );
    CHECK( ui2::read::visible_entries().size() == 3 );
    fx.render();
    CHECK( ui2::read::tab_rects_for_test()[0].selected );

    // Topbar/F10 mutual exclusion: toggle() and shell::close_all() close R.
    cata_imgui::toggle();
    CHECK_FALSE( ui2::read::is_open() );
    REQUIRE( ui2::read::try_open_for_avatar( you ) );
    REQUIRE( ui2::read::is_open() );
    ui2::shell::close_all();
    CHECK_FALSE( ui2::read::is_open() );

    // E panel 4 category tabs also switch reliably without prior hover.
    item *apple = add_backpack_item( you, "apple", 'a' );
    REQUIRE( apple != nullptr );
    item *water = add_backpack_item( you, "water_clean", 'w' );
    REQUIRE( water != nullptr );
    item *bandages = add_backpack_item( you, "bandages", 'b' );
    REQUIRE( bandages != nullptr );
    REQUIRE( ui2::consume::try_open_for_avatar( you ) );
    fx.render();
    fx.render();
    REQUIRE( ui2::consume::tab_rects_for_test().size() == 4 );
    click_without_prior_hover( ui2::consume::tab_rects_for_test()[1].rect );
    CHECK( ui2::consume::current_tab() == ui2::consume::category_tab::food );
    CHECK( ui2::consume::visible_entries().size() == 1 );
    CHECK( has_entry_ptr( ui2::consume::visible_entries(), apple ) );
    fast_click_rect( ui2::consume::tab_rects_for_test()[2].rect );
    CHECK( ui2::consume::current_tab() == ui2::consume::category_tab::drink );
    CHECK( ui2::consume::visible_entries().size() == 1 );
    CHECK( has_entry_ptr( ui2::consume::visible_entries(), water ) );
    click_without_prior_hover( ui2::consume::tab_rects_for_test()[3].rect );
    CHECK( ui2::consume::current_tab() == ui2::consume::category_tab::meds );
    CHECK( ui2::consume::visible_entries().size() == 1 );
    CHECK( has_entry_ptr( ui2::consume::visible_entries(), bandages ) );
    click_without_prior_hover( ui2::consume::tab_rects_for_test()[0].rect );
    CHECK( ui2::consume::current_tab() == ui2::consume::category_tab::all );
    CHECK( ui2::consume::visible_entries().size() == 3 );
}

#endif // TILES
