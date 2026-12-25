#if defined( TILES )

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>

#include "avatar.h"
#include "bionics.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2.h"
#include "cata_imgui_ui2_activate.h"
#include "cata_imgui_ui2_aim.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_character.h"
#include "cata_imgui_ui2_vehicle.h"
#include "cata_imgui_ui2_craft.h"
#include "cata_imgui_ui2_gear.h"
#include "cata_imgui_ui2_messages.h"
#include "cata_imgui_ui2_missions.h"
#include "cata_imgui_ui2_pickup.h"
#include "cata_imgui_ui2_settings.h"
#include "cata_imgui_ui2_shell.h"
#include "cata_imgui_ui2_slash.h"
#include "cata_imgui_ui2_trade.h"
#include "cata_imgui_ui2_world.h"
#include "cata_imgui_ui2_zone.h"
#include "catch/catch.hpp"
#include "cata_utility.h"
#include "character_id.h"
#include "game.h"
#include "gamemode.h"
#include "input.h"
#include "item.h"
#include "item_stack.h"
#include "locations.h"
#include "map/map.h"
#include "mission.h"
#include "npc.h"
#include "options_helpers.h"
#include "player_helpers.h"
#include "recipe.h"
#include "recipe_dictionary.h"
#include "state_helpers.h"
#include "type_id.h"
#include "ui2_runtime_fixture.h"
#include "vehicle/veh_type.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"
#include "vehicle/vpart_range.h"

#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <list>
#include <limits>
#include <optional>
#include <string>
#include <vector>

/// Friend of game (see src/game.h): drives one real game::handle_action() so
/// queued input goes through the production action dispatcher.
struct game_action_input_probe {
    static auto handle_action( game &g ) -> bool {
        // Headless tests create game without start_game(), which normally
        // installs the default gamemode; handle_action() calls pre_action().
        if( !g.gamemode ) {
            g.gamemode = get_special_game( special_game_type::NONE );
        }
        return g.handle_action();
    }
};

namespace
{

namespace msg = ui2::messages;
namespace msn = ui2::missions;
namespace chr = ui2::character;

auto find_window_named( const char *needle ) -> ImGuiWindow *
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

auto has_window_named( const char *needle ) -> bool
{
    return find_window_named( needle ) != nullptr;
}

auto message_rows() -> std::vector<msg::message_row>
{
    return {
        { "08:00", "旧的消息" },
        { "08:01", "最新的一条消息" },
    };
}

std::array<ui2::shell::panel_button_rect, 32> g_observed_buttons{};

void observe_shell_button( const ui2::shell::panel_button_rect &rect )
{
    const size_t index = static_cast<size_t>( rect.target );
    if( index < g_observed_buttons.size() ) {
        g_observed_buttons[index] = rect;
    }
}

auto observed_button( ui2::shell::panel target ) -> std::optional<ui2::shell::panel_button_rect>
{
    const size_t index = static_cast<size_t>( target );
    if( index >= g_observed_buttons.size() ) {
        return std::nullopt;
    }
    const ui2::shell::panel_button_rect &rect = g_observed_buttons[index];
    if( rect.target != target || rect.width <= 0.0f || rect.height <= 0.0f ) {
        return std::nullopt;
    }
    return rect;
}

struct real_event_scope {
    real_event_scope() {
        clear_all_state();
        ui2::all_bindings::abandon_request();
        ui2::all_bindings::take_reopen_request();
        ui2::shell::set_panel_button_observer_for_test( nullptr );
        if( cata_imgui::initialized() ) {
            ui2::shell::close_all();
        }
        ui2::shell::reset_session();
        ui2::aim::reset_session();
        ui2::messages::reset_session();
        ui2::missions::reset_session();
        ui2::trade::reset_session();
        ui2::gear::reset_session();
        ui2::character::reset_session();
        ui2::pickup_panel::reset_session();
        ui2::settings::reset_session();
        ui2::craft::reset_session();
        ui2::slash::reset_session();
        ui2::activate::reset_session();
        ui2::world::reset_session();
        g_observed_buttons = {};
    }

    ~real_event_scope() {
        ui2::shell::set_panel_button_observer_for_test( nullptr );
        ui2::all_bindings::abandon_request();
        ui2::all_bindings::take_reopen_request();
        ui2::aim::reset_session();
        ui2::messages::set_open( false );
        ui2::messages::reset_session();
        ui2::missions::set_open( false );
        ui2::missions::reset_session();
        ui2::trade::reset_session();
        ui2::gear::reset_session();
        ui2::character::set_open( false );
        ui2::character::reset_session();
        ui2::pickup_panel::reset_session();
        ui2::settings::reset_session();
        ui2::craft::reset_session();
        ui2::slash::reset_session();
        ui2::activate::reset_session();
        ui2::world::reset_session();
        if( cata_imgui::initialized() ) {
            ui2::shell::close_all();
        }
        ui2::shell::reset_session();
        get_avatar().reset_all_missions();
        mission::clear_all();
        clear_all_state();
    }

    real_event_scope( const real_event_scope & ) = delete;
    auto operator=( const real_event_scope & ) -> real_event_scope & = delete;
};

auto make_key_press( ui2_test::cata_imgui_runtime_fixture &runtime, SDL_Keycode key,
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

auto press_tab_until( ui2_test::cata_imgui_runtime_fixture &runtime, ImGuiID target,
                      int max_tries = 8 ) -> bool
{
    const auto on_target = [target]() {
        return ImGui::GetCurrentContext() != nullptr &&
               ImGui::GetCurrentContext()->NavId == target;
    };
    for( int step = 0; step < max_tries && !on_target(); ++step ) {
        make_key_press( runtime, SDLK_TAB, SDL_SCANCODE_TAB );
    }
    return on_target();
}

auto activate_help_table_footer( ui2_test::cata_imgui_runtime_fixture &runtime,
                                 const std::string &footer_label ) -> bool
{
    runtime.render();
    ImGuiWindow *table = find_window_named( "键位表" );
    if( table == nullptr ) {
        return false;
    }
    const ImGuiID footer_id = table->GetID( footer_label.c_str() );
    if( footer_id == 0 ) {
        return false;
    }
    // A freshly opened modal focuses its first item with the highlight hidden;
    // one Tab reveals the nav cursor, which keyboard activation requires.
    if( ImGui::GetCurrentContext() != nullptr &&
        !ImGui::GetCurrentContext()->NavCursorVisible ) {
        make_key_press( runtime, SDLK_TAB, SDL_SCANCODE_TAB );
    }
    if( !press_tab_until( runtime, footer_id ) ) {
        return false;
    }
    make_key_press( runtime, SDLK_RETURN, SDL_SCANCODE_RETURN );
    return true;
}

auto mouse_click( ui2_test::cata_imgui_runtime_fixture &runtime, float x, float y ) -> bool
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

auto make_mission_fixture() -> void
{
    avatar &you = get_avatar();
    mission *active = mission::reserve_new( mission_type_id( "MISSION_GET_BLACK_BOX" ),
                                            character_id() );
    REQUIRE( active != nullptr );
    mission *completed = mission::reserve_new( mission_type_id( "MISSION_GET_FLAG" ),
                             character_id() );
    REQUIRE( completed != nullptr );
    mission *failed = mission::reserve_new( mission_type_id( "MISSION_PROVE_YOUR_WORTH" ),
                                            character_id() );
    REQUIRE( failed != nullptr );
    you.on_mission_assignment( *active );
    you.on_mission_assignment( *completed );
    you.on_mission_finished( *completed );
    you.on_mission_assignment( *failed );
    failed->fail();
    you.set_active_mission( *active );
}

} // namespace

TEST_CASE( "ui2 messages real event chain handles Tab Space and Escape",
           "[ui][ui2_messages][overlay_kb]" )
{
    real_event_scope scope;
    ui2_test::cata_imgui_runtime_fixture runtime;
    REQUIRE( runtime.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    msg::set_rows_for_test( message_rows() );
    ui2::shell::open( ui2::shell::panel::messages );
    REQUIRE( msg::is_open() );
    runtime.render();
    runtime.render();
    REQUIRE( msg::focused_slot() == msg::focus_slot::list );

    // Shift+Tab lands on the search field; the bar becomes the input hint.
    REQUIRE( make_key_press( runtime, SDLK_TAB, SDL_SCANCODE_TAB, SDL_KMOD_SHIFT ) );
    runtime.render();
    REQUIRE( msg::focused_slot() == msg::focus_slot::search );
    CHECK( msg::keybar_shown_text().find( "输入搜索关键词…" ) != std::string::npos );
    CHECK( ImGui::GetIO().WantTextInput );

    // Escape leaves the search field without closing the panel.
    REQUIRE( make_key_press( runtime, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE ) );
    runtime.render();
    CHECK( msg::focused_slot() == msg::focus_slot::list );
    CHECK_FALSE( ImGui::GetIO().WantTextInput );
    CHECK( msg::is_open() );
    CHECK( msg::keybar_shown_text().find( "输入搜索关键词…" ) == std::string::npos );
    CHECK( msg::keybar_shown_text().find( "↑ 上移" ) != std::string::npos );

    // Tab twice from the list reaches the clear button.
    REQUIRE( make_key_press( runtime, SDLK_TAB, SDL_SCANCODE_TAB ) );
    CHECK( msg::focused_slot() == msg::focus_slot::legacy );
    REQUIRE( make_key_press( runtime, SDLK_TAB, SDL_SCANCODE_TAB ) );
    CHECK( msg::focused_slot() == msg::focus_slot::clear );
    CHECK( msg::keybar_shown_text().find( "Enter / Space 激活" ) != std::string::npos );

    // Space activates the focused clear button through the real event chain.
    REQUIRE( make_key_press( runtime, SDLK_SPACE, SDL_SCANCODE_SPACE ) );
    CHECK( msg::confirm_clear_open() );
    runtime.render();
    CHECK( has_window_named( "确认清空" ) );

    // Escape closes only the confirmation layer.
    REQUIRE( make_key_press( runtime, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE ) );
    CHECK_FALSE( msg::confirm_clear_open() );
    runtime.render();
    runtime.render();
    CHECK_FALSE( has_window_named( "确认清空" ) );
    CHECK( msg::is_open() );
}

TEST_CASE( "ui2 messages real mouse click reaches the clear button",
           "[ui][ui2_messages]" )
{
    real_event_scope scope;
    ui2_test::cata_imgui_runtime_fixture runtime;
    REQUIRE( runtime.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    msg::set_rows_for_test( message_rows() );
    ui2::shell::open( ui2::shell::panel::messages );
    REQUIRE( msg::is_open() );
    runtime.render();
    runtime.render();

    ImGuiWindow *panel = ImGui::FindWindowByName( "消息记录" );
    REQUIRE( panel != nullptr );
    const ImGuiStyle &style = ImGui::GetStyle();
    const float click_x = panel->DC.CursorStartPos.x + 24.0f;
    const float click_y = panel->DC.CursorStartPos.y + ImGui::GetFrameHeight() +
                          style.ItemSpacing.y + ImGui::GetFrameHeight() * 0.5f;

    REQUIRE( mouse_click( runtime, click_x, click_y ) );
    CHECK( msg::focused_slot() == msg::focus_slot::clear );
    CHECK( msg::confirm_clear_open() );
    CHECK( has_window_named( "确认清空" ) );

    // Native keyboard navigation still works in the modal opened by the mouse.
    ImGuiWindow *modal = find_window_named( "确认清空" );
    REQUIRE( modal != nullptr );
    const std::string cancel_label = std::string( "取消" ) + "##messages_confirm_no";
    REQUIRE( press_tab_until( runtime, modal->GetID( cancel_label.c_str() ) ) );
    REQUIRE( make_key_press( runtime, SDLK_RETURN, SDL_SCANCODE_RETURN ) );
    runtime.render();
    CHECK_FALSE( msg::confirm_clear_open() );
}

TEST_CASE( "ui2 messages real F1 key opens the key table from list and search",
           "[ui][ui2_messages][overlay_kb]" )
{
    real_event_scope scope;
    ui2_test::cata_imgui_runtime_fixture runtime;
    REQUIRE( runtime.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    msg::set_rows_for_test( message_rows() );
    ui2::shell::open( ui2::shell::panel::messages );
    REQUIRE( msg::is_open() );
    runtime.render();
    runtime.render();

    REQUIRE( make_key_press( runtime, SDLK_F1, SDL_SCANCODE_F1 ) );
    CHECK( msg::keys_help_open() );
    runtime.render();
    CHECK( has_window_named( "键位表" ) );

    // F1 closes its own table and a fresh F1 press opens it again even while
    // the search field owns the keyboard.
    REQUIRE( make_key_press( runtime, SDLK_F1, SDL_SCANCODE_F1 ) );
    CHECK_FALSE( msg::keys_help_open() );
    runtime.render();
    REQUIRE( make_key_press( runtime, SDLK_TAB, SDL_SCANCODE_TAB, SDL_KMOD_SHIFT ) );
    runtime.render();
    REQUIRE( msg::focused_slot() == msg::focus_slot::search );
    REQUIRE( make_key_press( runtime, SDLK_F1, SDL_SCANCODE_F1 ) );
    CHECK( msg::keys_help_open() );
    runtime.render();
    CHECK( has_window_named( "键位表" ) );
}

TEST_CASE( "ui2 missions real Left Right keys switch tabs and show the bar hint",
           "[ui][ui2_missions][overlay_kb]" )
{
    real_event_scope scope;
    make_mission_fixture();
    ui2_test::cata_imgui_runtime_fixture runtime;
    REQUIRE( runtime.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    ui2::shell::open( ui2::shell::panel::missions );
    REQUIRE( msn::is_open() );
    runtime.render();
    runtime.render();
    REQUIRE( msn::current_tab() == msn::tab_kind::active );

    CHECK( msn::keybar_shown_text().find( "← 上页签" ) != std::string::npos );
    CHECK( msn::keybar_shown_text().find( "→ 下页签" ) != std::string::npos );

    // Right cycles active -> completed -> failed -> active, from the list focus.
    REQUIRE( make_key_press( runtime, SDLK_RIGHT, SDL_SCANCODE_RIGHT ) );
    CHECK( msn::current_tab() == msn::tab_kind::completed );
    runtime.render();
    CHECK( msn::keybar_shown_text().find( "→ 下页签" ) != std::string::npos );
    REQUIRE( make_key_press( runtime, SDLK_RIGHT, SDL_SCANCODE_RIGHT ) );
    CHECK( msn::current_tab() == msn::tab_kind::failed );
    REQUIRE( make_key_press( runtime, SDLK_RIGHT, SDL_SCANCODE_RIGHT ) );
    CHECK( msn::current_tab() == msn::tab_kind::active );

    // Left wraps the other way.
    REQUIRE( make_key_press( runtime, SDLK_LEFT, SDL_SCANCODE_LEFT ) );
    CHECK( msn::current_tab() == msn::tab_kind::failed );
    REQUIRE( make_key_press( runtime, SDLK_LEFT, SDL_SCANCODE_LEFT ) );
    CHECK( msn::current_tab() == msn::tab_kind::completed );
    REQUIRE( make_key_press( runtime, SDLK_LEFT, SDL_SCANCODE_LEFT ) );
    CHECK( msn::current_tab() == msn::tab_kind::active );

    // F1 works in the task panel through the same real event chain.
    REQUIRE( make_key_press( runtime, SDLK_F1, SDL_SCANCODE_F1 ) );
    CHECK( msn::keys_help_open() );
    runtime.render();
    CHECK( has_window_named( "键位表" ) );
}

TEST_CASE( "ui2 shell real mouse click on the top bar opens the task panel",
           "[ui][overlay_kb]" )
{
    real_event_scope scope;
    ui2_test::cata_imgui_runtime_fixture runtime;
    REQUIRE( runtime.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    ui2::shell::set_panel_button_observer_for_test( &observe_shell_button );
    runtime.render();
    runtime.render();
    const std::optional<ui2::shell::panel_button_rect> tab =
        observed_button( ui2::shell::panel::missions );
    REQUIRE( tab.has_value() );
    const float click_x = tab->x + tab->width * 0.5f;
    const float click_y = tab->y + tab->height * 0.5f;
    REQUIRE( mouse_click( runtime, click_x, click_y ) );
    CHECK( ui2::shell::active() == ui2::shell::panel::missions );
    CHECK( msn::is_open() );
}

TEST_CASE( "ui2 character bracket key dispatches ACTION_MUTATIONS to traits tab",
           "[ui][ui2_character][overlay_kb]" )
{
    real_event_scope scope;
    const override_option animations( "ANIMATIONS", "false" );
    const override_option keybar( "UI2_KEYBAR", "true" );
    ui2_test::cata_imgui_runtime_fixture runtime;
    REQUIRE( runtime.valid() );
    // Start from the live world with the overlay closed, as when `[` is pressed.
    if( cata_imgui::is_open() ) {
        cata_imgui::toggle();
    }
    REQUIRE_FALSE( cata_imgui::is_open() );
    REQUIRE( g != nullptr );

    // From the hidden state (`F10`, open=0) the raw `[` key itself wakes the
    // overlay and opens the character traits tab, without waiting for a text
    // input event; the paired text event is swallowed.
    const SDL_Event key_down = ui2_test::make_key_event( runtime.window,
                              SDL_EVENT_KEY_DOWN, '[', SDL_SCANCODE_LEFTBRACKET );
    CHECK( cata_imgui::process_event( key_down ) );
    REQUIRE( chr::is_open() );
    CHECK( chr::current_tab() == chr::tab_kind::traits );
    CHECK( cata_imgui::is_open() );
    CHECK_FALSE( ui2::shell::is_shell_bar_visible() );
    SDL_Event text_input{};
    text_input.type = SDL_EVENT_TEXT_INPUT;
    text_input.text.windowID = SDL_GetWindowID( runtime.window );
    text_input.text.text = "[";
    CHECK( cata_imgui::process_event( text_input ) );
    const SDL_Event key_up = ui2_test::make_key_event( runtime.window,
                            SDL_EVENT_KEY_UP, '[', SDL_SCANCODE_LEFTBRACKET );
    CHECK( cata_imgui::process_event( key_up ) );

    // Real keybinding lookup + game::handle_action dispatch for the "[" text
    // input event production receives for the [ key still opens traits too.
    ui2::shell::return_to_game();
    runtime.render();
    REQUIRE_FALSE( cata_imgui::is_open() );
    input_event bracket( '[', input_event_t::keyboard );
    bracket.text = "[";
    inp_mngr.queue_input_event( bracket );
    game_action_input_probe::handle_action( *g );
    REQUIRE( chr::is_open() );
    CHECK( chr::current_tab() == chr::tab_kind::traits );
    CHECK( cata_imgui::is_open() );
    CHECK_FALSE( ui2::shell::is_shell_bar_visible() );
    runtime.render();
    runtime.render();
    runtime.render();
    CHECK( has_window_named( "人物总览" ) );
    CHECK( chr::focused_slot() == chr::focus_slot::list );

    // F1 still opens the key table through the real event chain.
    REQUIRE( make_key_press( runtime, SDLK_F1, SDL_SCANCODE_F1 ) );
    CHECK( chr::keys_help_open() );
    runtime.render();
    CHECK( has_window_named( "键位表" ) );
}

TEST_CASE( "ui2 messages confirm modal keeps native ImGui keyboard navigation",
           "[ui][ui2_messages][overlay_kb]" )
{
    real_event_scope scope;
    ui2_test::cata_imgui_runtime_fixture runtime;
    REQUIRE( runtime.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    msg::set_rows_for_test( message_rows() );
    ui2::shell::open( ui2::shell::panel::messages );
    REQUIRE( msg::is_open() );
    runtime.render();
    runtime.render();

    // Enter the clear confirmation through the panel's own focus ring.
    REQUIRE( make_key_press( runtime, SDLK_TAB, SDL_SCANCODE_TAB ) );
    REQUIRE( make_key_press( runtime, SDLK_TAB, SDL_SCANCODE_TAB ) );
    REQUIRE( msg::focused_slot() == msg::focus_slot::clear );
    REQUIRE( make_key_press( runtime, SDLK_SPACE, SDL_SCANCODE_SPACE ) );
    REQUIRE( msg::confirm_clear_open() );
    runtime.render();
    ImGuiWindow *modal = find_window_named( "确认清空" );
    REQUIRE( modal != nullptr );
    const std::string cancel_label = std::string( "取消" ) + "##messages_confirm_no";
    const ImGuiID cancel_id = modal->GetID( cancel_label.c_str() );
    REQUIRE( cancel_id != 0 );

    // Native Tab focus + Space activates the modal's cancel button.
    REQUIRE( press_tab_until( runtime, cancel_id ) );
    CHECK( ImGui::GetCurrentContext()->NavCursorVisible );
    REQUIRE( make_key_press( runtime, SDLK_SPACE, SDL_SCANCODE_SPACE ) );
    runtime.render();
    CHECK_FALSE( msg::confirm_clear_open() );
    CHECK( msg::is_open() );

    // Reopen; native Tab + Enter also cancels without touching the log.
    REQUIRE( make_key_press( runtime, SDLK_SPACE, SDL_SCANCODE_SPACE ) );
    REQUIRE( msg::confirm_clear_open() );
    runtime.render();
    modal = find_window_named( "确认清空" );
    REQUIRE( modal != nullptr );
    REQUIRE( press_tab_until( runtime, modal->GetID( cancel_label.c_str() ) ) );
    REQUIRE( make_key_press( runtime, SDLK_RETURN, SDL_SCANCODE_RETURN ) );
    runtime.render();
    CHECK_FALSE( msg::confirm_clear_open() );
    CHECK( msg::counts_text() == "显示 2 / 2 条" );
}

TEST_CASE( "ui2 aim F1 table keeps native ImGui keyboard navigation",
           "[ui][aim][overlay_kb]" )
{
    real_event_scope scope;
    ui2_test::cata_imgui_runtime_fixture runtime;
    REQUIRE( runtime.valid() );
    REQUIRE( ( ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_NavEnableKeyboard ) != 0 );
    get_avatar().i_add( item::spawn( "flashlight" ) );
    ui2::shell::open( ui2::shell::panel::aim );
    REQUIRE( ui2::aim::is_open() );
    runtime.render();
    runtime.render();
    REQUIRE( ( ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_NavEnableKeyboard ) != 0 );
    REQUIRE( make_key_press( runtime, SDLK_F1, SDL_SCANCODE_F1 ) );
    runtime.render();
    REQUIRE( ui2::aim::aim_keys_help_open() );
    const ui2::aim::aim_key_entry footer = ui2::aim::aim_key_table_all_bindings();
    const std::string footer_label =
        std::string( footer.action ) + "##aimhelp_all_bindings";
    REQUIRE( activate_help_table_footer( runtime, footer_label ) );
    CHECK( ui2::aim::all_bindings_pending() );
}

TEST_CASE( "ui2 trade F1 table keeps native ImGui keyboard navigation",
           "[ui][overlay_kb]" )
{
    real_event_scope scope;
    ui2_test::cata_imgui_runtime_fixture runtime;
    REQUIRE( runtime.valid() );
    REQUIRE( ( ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_NavEnableKeyboard ) != 0 );
    ui2::shell::open( ui2::shell::panel::trade );
    REQUIRE( ui2::trade::is_open() );
    runtime.render();
    runtime.render();
    REQUIRE( make_key_press( runtime, SDLK_F1, SDL_SCANCODE_F1 ) );
    runtime.render();
    REQUIRE( ui2::trade::keys_help_open() );
    const ui2::trade::key_entry footer = ui2::trade::key_table_all_bindings();
    const std::string footer_label =
        std::string( footer.action ) + "##trade_all_bindings";
    REQUIRE( activate_help_table_footer( runtime, footer_label ) );
    CHECK( ui2::trade::all_bindings_pending() );
}

TEST_CASE( "ui2 gear F1 table keeps native ImGui keyboard navigation",
           "[ui][overlay_kb]" )
{
    real_event_scope scope;
    ui2_test::cata_imgui_runtime_fixture runtime;
    REQUIRE( runtime.valid() );
    REQUIRE( ( ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_NavEnableKeyboard ) != 0 );
    ui2::shell::open( ui2::shell::panel::gear );
    REQUIRE( ui2::gear::is_open() );
    runtime.render();
    runtime.render();
    REQUIRE( make_key_press( runtime, SDLK_F1, SDL_SCANCODE_F1 ) );
    runtime.render();
    REQUIRE( ui2::gear::keys_help_open() );
    const ui2::gear::key_entry footer = ui2::gear::key_table_all_bindings();
    const std::string footer_label =
        std::string( footer.action ) + "##gear_all_bindings";
    REQUIRE( activate_help_table_footer( runtime, footer_label ) );
    CHECK( ui2::gear::all_bindings_pending() );
}

TEST_CASE( "ui2 settings overlay keeps native ImGui keyboard navigation",
           "[ui][overlay_kb]" )
{
    real_event_scope scope;
    ui2::settings::set_persist_for_test( false );
    const auto restore_persist = on_out_of_scope( []() {
        ui2::settings::set_persist_for_test( true );
    } );
    const override_option keybar( "UI2_KEYBAR", "true" );
    ui2_test::cata_imgui_runtime_fixture runtime;
    REQUIRE( runtime.valid() );
    REQUIRE( ( ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_NavEnableKeyboard ) != 0 );
    ui2::settings::open( ui2::settings::entry::shell );
    REQUIRE( ui2::settings::is_open() );
    runtime.render();
    runtime.render();

    ImGuiWindow *window = find_window_named( "设置" );
    REQUIRE( window != nullptr );
    const std::string hide_label = "隐藏";
    const ImGuiID hide_id = window->GetID( hide_label.c_str() );
    REQUIRE( hide_id != 0 );
    REQUIRE( press_tab_until( runtime, hide_id, 12 ) );
    CHECK( ImGui::GetCurrentContext()->NavCursorVisible );
    REQUIRE( make_key_press( runtime, SDLK_SPACE, SDL_SCANCODE_SPACE ) );
    runtime.render();
    CHECK_FALSE( ui2::settings::keybar_visible() );
}

namespace
{

void make_craft_panel_fixture()
{
    avatar &you = get_avatar();
    you.setpos( tripoint_bub_ms( 60, 60, 0 ) );
    you.wear_item( item::spawn( "backpack" ), false );
    std::vector<detached_ptr<item>> tools;
    tools.push_back( item::spawn( "rock" ) );
    tools.push_back( item::spawn( "rock" ) );
    tools.push_back( item::spawn( "2x4" ) );
    tools.push_back( item::spawn( "thread", calendar::turn, 100 ) );
    for( detached_ptr<item> &gear : tools ) {
        you.i_add( std::move( gear ) );
    }
    const recipe &rec = recipe_id( "primitive_hammer" ).obj();
    for( const std::pair<const skill_id, int> &skl : rec.required_skills ) {
        you.set_skill_level( skl.first, skl.second );
    }
    you.set_skill_level( rec.skill_used,
                         std::max( rec.difficulty, you.get_skill_level( rec.skill_used ) ) );
    you.learn_recipe( &rec );
}

auto mouse_button_event( ui2_test::cata_imgui_runtime_fixture &runtime, bool down,
                         float x, float y, Uint8 button ) -> SDL_Event
{
    return ui2_test::make_mouse_button( runtime.window, down, x, y, button );
}

/// Minimal item stack for the pickup panel: rows point into this stack, so it
/// must outlive the panel session in the test.
class ui2_test_pickup_stack: public item_stack
{
    public:
        ui2_test_pickup_stack()
            : item_stack( new location_vector<item>( new temp_item_location() ) ) {}
        ~ui2_test_pickup_stack() override {
            delete items;
        }
        auto insert_with_return( detached_ptr<item> &&newitem ) -> item_stack::iterator {
            return items->insert( items->end(), std::move( newitem ) );
        }
        void insert( detached_ptr<item> &&newitem ) override {
            insert_with_return( std::move( newitem ) );
        }
        auto remove( item * /*to_remove*/ ) -> detached_ptr<item> override {
            return detached_ptr<item>();
        }
        auto erase( const_iterator it, detached_ptr<item> *out = nullptr ) -> iterator override {
            return items->erase( it, out );
        }
        auto count_limit() const -> int override {
            return INT_MAX;
        }
        auto max_volume() const -> units::volume override {
            return units::from_milliliter(
                       std::numeric_limits<units::volume::value_type>::max() );
        }
};

auto pickup_one_row_each( const std::vector<item_stack::iterator> &iters )
-> std::vector<std::list<item_stack::iterator>>
{
    std::vector<std::list<item_stack::iterator>> rows;
    rows.reserve( iters.size() );
    for( const item_stack::iterator &iter : iters ) {
        rows.emplace_back( std::list<item_stack::iterator>{ iter } );
    }
    return rows;
}

auto pickup_all_rows( item_stack &stack ) -> std::vector<std::list<item_stack::iterator>>
{
    std::vector<item_stack::iterator> iters;
    for( auto it = stack.begin(); it != stack.end(); ++it ) {
        iters.push_back( it );
    }
    return pickup_one_row_each( iters );
}

/// Right-click at draw-space (x,y) through the real SDL event router and the
/// real ImGui frame. Returns whether both press and release stayed in the UI.
auto real_right_click( ui2_test::cata_imgui_runtime_fixture &runtime, float x, float y )
-> bool
{
    const SDL_Event move = ui2_test::make_mouse_motion( runtime.window, x, y );
    cata_imgui::process_event( move );
    runtime.render();
    const SDL_Event down = mouse_button_event( runtime, true, x, y, SDL_BUTTON_RIGHT );
    const bool down_owned = cata_imgui::process_event( down );
    runtime.render();
    const SDL_Event up = mouse_button_event( runtime, false, x, y, SDL_BUTTON_RIGHT );
    const bool up_owned = cata_imgui::process_event( up );
    runtime.render();
    runtime.render();
    return down_owned && up_owned;
}

int g_legacy_trade_calls = 0;
bool g_legacy_trade_hidden = false;
bool g_legacy_escape_owned = false;
SDL_Window *g_legacy_trade_window = nullptr;

void test_legacy_trade_opener()
{
    ++g_legacy_trade_calls;
    g_legacy_trade_hidden = !cata_imgui::is_open();
    const SDL_Event down = ui2_test::make_key_event( g_legacy_trade_window,
                            SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE );
    g_legacy_escape_owned = cata_imgui::process_event( down );
}

auto make_trade_fixture() -> npc*
{
    avatar &you = get_avatar();
    you.setpos( tripoint_bub_ms( 60, 60, 0 ) );
    npc &target = spawn_npc( tripoint_bub_ms( 62, 60, 0 ), "test_talker" );
    target.op_of_u.owed = 100000;
    for( int row = 0; row < 3; ++row ) {
        for( int copy = 0; copy < 2; ++copy ) {
            auto fresh = item::spawn( "paper" );
            fresh->set_var( "trade_real_row", std::to_string( row ) );
            fresh->set_owner( target );
            target.i_add( std::move( fresh ) );
        }
    }
    for( int copy = 0; copy < 2; ++copy ) {
        auto ours = item::spawn( "rag" );
        ours->set_var( "trade_real_ours", "pair" );
        ours->set_owner( you );
        you.i_add( std::move( ours ) );
    }
    return &target;
}

} // namespace

TEST_CASE( "ui2 messages real Tab leaves a focused search box and reaches clear",
           "[ui][ui2_messages][overlay_kb]" )
{
    real_event_scope scope;
    ui2_test::cata_imgui_runtime_fixture runtime;
    REQUIRE( runtime.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    msg::set_rows_for_test( message_rows() );
    ui2::shell::open( ui2::shell::panel::messages );
    REQUIRE( msg::is_open() );
    runtime.render();
    runtime.render();
    REQUIRE( msg::focused_slot() == msg::focus_slot::list );

    // Put the real ImGui search box into focus through Shift+Tab.
    REQUIRE( make_key_press( runtime, SDLK_TAB, SDL_SCANCODE_TAB, SDL_KMOD_SHIFT ) );
    runtime.render();
    REQUIRE( msg::focused_slot() == msg::focus_slot::search );
    REQUIRE( ImGui::GetIO().WantTextInput );

    // Tab must leave the InputText immediately for the next slot (list), not
    // stay trapped in the search box.
    REQUIRE( make_key_press( runtime, SDLK_TAB, SDL_SCANCODE_TAB ) );
    runtime.render();
    CHECK( msg::focused_slot() == msg::focus_slot::list );
    CHECK_FALSE( ImGui::GetIO().WantTextInput );
    CHECK( msg::keybar_shown_text().find( "↑ 上移" ) != std::string::npos );

    // The forward cycle continues through legacy to the clear button.
    REQUIRE( make_key_press( runtime, SDLK_TAB, SDL_SCANCODE_TAB ) );
    CHECK( msg::focused_slot() == msg::focus_slot::legacy );
    REQUIRE( make_key_press( runtime, SDLK_TAB, SDL_SCANCODE_TAB ) );
    runtime.render();
    CHECK( msg::focused_slot() == msg::focus_slot::clear );
    CHECK( msg::keybar_shown_text().find( "Enter / Space 激活" ) != std::string::npos );

    // Wrap back to search with Tab, then Shift+Tab returns to clear.
    REQUIRE( make_key_press( runtime, SDLK_TAB, SDL_SCANCODE_TAB ) );
    runtime.render();
    REQUIRE( msg::focused_slot() == msg::focus_slot::search );
    REQUIRE( make_key_press( runtime, SDLK_TAB, SDL_SCANCODE_TAB, SDL_KMOD_SHIFT ) );
    runtime.render();
    CHECK( msg::focused_slot() == msg::focus_slot::clear );
    CHECK_FALSE( ImGui::GetIO().WantTextInput );
}

TEST_CASE( "ui2 craft real right click selects row and opens menu without leaking",
           "[ui][craft][overlay_kb]" )
{
    real_event_scope scope;
    ui2_test::cata_imgui_runtime_fixture runtime( 1920, 1080 );
    REQUIRE( runtime.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    make_craft_panel_fixture();
    ui2::shell::open( ui2::shell::panel::craft );
    REQUIRE( ui2::craft::is_open() );
    runtime.render();
    runtime.render();
    runtime.render();
    REQUIRE( ui2::craft::visible_row_count() > 1 );
    const std::vector<ui2::craft::craft_row_rect> row_rects =
        ui2::craft::row_rects_for_test();
    REQUIRE( row_rects.size() > 1 );
    const ui2::craft::craft_row_rect target = row_rects[1];
    const float x = ( target.rect.x0 + target.rect.x1 ) * 0.5f;
    const float y = ( target.rect.y0 + target.rect.y1 ) * 0.5f;
    const SDL_Event move = ui2_test::make_mouse_motion( runtime.window, x, y );
    cata_imgui::process_event( move );
    runtime.render();
    // Even before the click, the world-side gate must see the pointer over a
    // live UI window so a leaked SEC_SELECT could not run a world action.
    CHECK( cata_imgui::want_capture_mouse() );
    CHECK_FALSE( cata_imgui::world_mouse_allowed( {
        .synthetic = false,
        .overlay_open = cata_imgui::is_open(),
        .overlay_owns_mouse = cata_imgui::want_capture_mouse(),
    } ) );
    const SDL_Event down = mouse_button_event( runtime, true, x, y, SDL_BUTTON_RIGHT );
    const bool down_owned = cata_imgui::process_event( down );
    runtime.render();
    const SDL_Event up = mouse_button_event( runtime, false, x, y, SDL_BUTTON_RIGHT );
    const bool up_owned = cata_imgui::process_event( up );
    runtime.render();
    runtime.render();
    INFO( "x=" << x << " y=" << y );
    CHECK( down_owned );
    CHECK( up_owned );
    CHECK( ui2::craft::context_menu_open() );
    CHECK( ui2::craft::selected_row() == target.display_row );
}

TEST_CASE( "ui2 row-menu panels own right clicks instead of leaking to the world",
           "[ui][overlay_kb]" )
{
    SECTION( "gear" ) {
        real_event_scope scope;
        ui2_test::cata_imgui_runtime_fixture runtime( 1920, 1080 );
        REQUIRE( runtime.valid() );
        clear_all_state();
        avatar &you = get_avatar();
        you.wear_item( item::spawn( "backpack" ), false );
        you.i_add( item::spawn( "rag" ) );
        you.i_add( item::spawn( "jeans" ) );
        ui2::shell::open( ui2::shell::panel::gear );
        REQUIRE( ui2::gear::is_open() );
        runtime.render();
        runtime.render();
        runtime.render();
        const std::vector<ui2::gear::gear_row_rect> &rects = ui2::gear::row_rects_for_test();
        REQUIRE_FALSE( rects.empty() );
        const ui2::gear::gear_row_rect target = rects.back();
        const float x = ( target.rect.x0 + target.rect.x1 ) * 0.5f;
        const float y = ( target.rect.y0 + target.rect.y1 ) * 0.5f;
        CHECK( real_right_click( runtime, x, y ) );
        CHECK( ui2::gear::selected_index() == target.row_index );
        CHECK( ui2::gear::context_menu_open() );
        CHECK( ui2::gear::context_menu_state_for_test().open );
    }

    SECTION( "pickup" ) {
        real_event_scope scope;
        ui2_test_pickup_stack stack;
        stack.insert_with_return( item::spawn( "jeans" ) );
        stack.insert_with_return( item::spawn( "longshirt" ) );
        ui2_test::cata_imgui_runtime_fixture runtime( 1920, 1080 );
        REQUIRE( runtime.valid() );
        REQUIRE( ui2::pickup_panel::open( {
            .rows = pickup_all_rows( stack ),
            .rows_per_page = 10,
        } ) );
        REQUIRE( ui2::pickup_panel::is_open() );
        runtime.render();
        runtime.render();
        runtime.render();
        const std::vector<ui2::pickup_panel::pickup_row_rect> &rects =
            ui2::pickup_panel::row_rects_for_test();
        const auto target = std::ranges::find_if( rects, []( const auto &r ) {
            return r.display_row == 1;
        } );
        REQUIRE( target != rects.end() );
        const float x = ( target->rect.x0 + target->rect.x1 ) * 0.5f;
        const float y = ( target->rect.y0 + target->rect.y1 ) * 0.5f;
        CHECK( real_right_click( runtime, x, y ) );
        const ui2::pickup_panel::panel_state *state = ui2::pickup_panel::active_state();
        REQUIRE( state != nullptr );
        CHECK( ui2::pickup_panel::selected_true_index( *state ) == target->true_row );
        CHECK( ui2::pickup_panel::context_menu_open() );
        CHECK( ui2::pickup_panel::context_menu_state_for_test().open );
    }

    SECTION( "slash" ) {
        real_event_scope scope;
        ui2_test::cata_imgui_runtime_fixture runtime( 1920, 1080 );
        REQUIRE( runtime.valid() );
        clear_all_state();
        avatar &you = get_avatar();
        you.i_add( item::spawn( "bandages" ) );
        you.i_add( item::spawn( "hammer" ) );
        you.i_add( item::spawn( "rock" ) );
        ui2::shell::open( ui2::shell::panel::slash );
        REQUIRE( ui2::slash::is_open() );
        runtime.render();
        runtime.render();
        runtime.render();
        const std::vector<ui2::slash::slash_row_rect> &rects = ui2::slash::row_rects_for_test();
        const auto target = std::ranges::find_if( rects, []( const auto &r ) {
            return r.pane == 0 && r.display_row > 0;
        } );
        REQUIRE( target != rects.end() );
        const float x = ( target->rect.x0 + target->rect.x1 ) * 0.5f;
        const float y = ( target->rect.y0 + target->rect.y1 ) * 0.5f;
        CHECK( real_right_click( runtime, x, y ) );
        CHECK( ui2::slash::context_menu_open() );
        CHECK( ui2::slash::context_menu_state_for_test().open );
    }

    SECTION( "trade" ) {
        real_event_scope scope;
        ui2_test::cata_imgui_runtime_fixture runtime( 1920, 1080 );
        REQUIRE( runtime.valid() );
        ui2::shell::open( ui2::shell::panel::trade );
        REQUIRE( ui2::trade::is_open() );
        runtime.render();
        runtime.render();
        runtime.render();
        ImGuiWindow *panel = find_window_named( "交易" );
        REQUIRE( panel != nullptr );
        const float x = panel->Pos.x + 24.0f;
        const float y = panel->Pos.y + 12.0f;
        CHECK( real_right_click( runtime, x, y ) );
    }
}

TEST_CASE( "ui2 vehicle real mouse clicks toggle both searchlight and dome light",
           "[ui][ui2_vehicle][overlay_kb]" )
{
    real_event_scope scope;
    struct vehicle_ui_guard {
        ~vehicle_ui_guard() {
            ui2::veh::clear_deferred_action_for_test();
            ui2::veh::set_open( false );
            ui2::veh::reset_session();
        }
    } clean_vehicle;
    ui2_test::cata_imgui_runtime_fixture runtime( 1920, 1080 );
    REQUIRE( runtime.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );

    avatar &you = get_avatar();
    you.setpos( tripoint_bub_ms( 60, 60, 0 ) );
    map &here = get_map();
    vehicle *boat = here.add_vehicle( vproto_id( "CG_patrol_boat" ),
                                      you.bub_pos() + point( 2, 0 ), 0_degrees, 0, 0 );
    REQUIRE( boat != nullptr );
    REQUIRE( ui2::veh::has_feature( *boat, "CIRCLE_LIGHT" ) );
    REQUIRE( ui2::veh::has_feature( *boat, "DOME_LIGHT" ) );
    for( const vpart_reference &vpr : boat->get_all_parts() ) {
        vehicle_part &pt = boat->part( vpr.part_index() );
        if( vpr.info().has_flag( "CIRCLE_LIGHT" ) || vpr.info().has_flag( "DOME_LIGHT" ) ) {
            pt.enabled = false;
        }
    }
    boat->refresh();

    ui2::shell::open( ui2::shell::panel::vehicle );
    REQUIRE( ui2::veh::is_open() );
    for( int i = 0; i < 3; ++i ) {
        runtime.render();
    }
    REQUIRE( ui2::veh::available_features().size() >= 2 );

    const auto find_rect = []( const std::string &flag )
    -> std::optional<ui2::veh::feature_button_rect> {
        for( const auto &rect : ui2::veh::feature_button_rects_for_test() ) {
            if( rect.flag == flag ) {
                return rect;
            }
        }
        return std::nullopt;
    };
    const auto click_rect = [&]( const ui2::veh::feature_button_rect &rect ) -> bool {
        return mouse_click( runtime,
                            rect.rect.x + rect.rect.width * 0.5f,
                            rect.rect.y + rect.rect.height * 0.5f );
    };

    const std::optional<ui2::veh::feature_button_rect> circle = find_rect( "CIRCLE_LIGHT" );
    REQUIRE( circle.has_value() );
    REQUIRE( click_rect( *circle ) );
    runtime.render();
    runtime.render();
    REQUIRE( ui2::veh::has_deferred_action() );
    CHECK( ui2::veh::pending_deferred_kind() == ui2::veh::deferred_kind::toggle_feature );
    REQUIRE( ui2::veh::take_deferred_action() );
    CHECK( ui2::veh::is_feature_enabled( *boat, "CIRCLE_LIGHT" ) );
    CHECK_FALSE( ui2::veh::is_feature_enabled( *boat, "DOME_LIGHT" ) );

    // Click the adjacent dome-light switch on the same row. Both switches are
    // present in the summary pane, so this also guards their ImGui IDs from
    // colliding with the searchlight button.
    for( int i = 0; i < 3; ++i ) {
        runtime.render();
    }
    const std::optional<ui2::veh::feature_button_rect> dome = find_rect( "DOME_LIGHT" );
    REQUIRE( dome.has_value() );
    REQUIRE( click_rect( *dome ) );
    runtime.render();
    runtime.render();
    REQUIRE( ui2::veh::has_deferred_action() );
    CHECK( ui2::veh::pending_deferred_kind() == ui2::veh::deferred_kind::toggle_feature );
    REQUIRE( ui2::veh::take_deferred_action() );
    CHECK( ui2::veh::is_feature_enabled( *boat, "DOME_LIGHT" ) );
    CHECK( ui2::veh::is_feature_enabled( *boat, "CIRCLE_LIGHT" ) );
    bool dome_feature_on = false;
    for( const ui2::veh::feature_entry &feat : ui2::veh::available_features() ) {
        if( feat.flag == "DOME_LIGHT" ) {
            dome_feature_on = feat.enabled;
        }
    }
    CHECK( dome_feature_on );

    // A second click toggles only the dome light back off.
    for( int i = 0; i < 3; ++i ) {
        runtime.render();
    }
    const std::optional<ui2::veh::feature_button_rect> dome_again = find_rect( "DOME_LIGHT" );
    REQUIRE( dome_again.has_value() );
    REQUIRE( click_rect( *dome_again ) );
    runtime.render();
    runtime.render();
    REQUIRE( ui2::veh::has_deferred_action() );
    REQUIRE( ui2::veh::take_deferred_action() );
    CHECK_FALSE( ui2::veh::is_feature_enabled( *boat, "DOME_LIGHT" ) );
    CHECK( ui2::veh::is_feature_enabled( *boat, "CIRCLE_LIGHT" ) );
}

TEST_CASE( "ui2 character real events reach inline switches and mouse clicks queue toggles",
           "[ui][ui2_character][overlay_kb]" )
{
    real_event_scope scope;
    ui2_test::cata_imgui_runtime_fixture runtime( 1920, 1080 );
    REQUIRE( runtime.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );

    avatar &you = get_avatar();
    you.my_bionics->clear();
    you.set_power_level( 0_kJ );
    you.set_max_power_level( 0_kJ );
    const std::vector<bionic_id> installed = {
        bionic_id( "bio_power_storage" ),
        bionic_id( "bio_flashlight" ),
        bionic_id( "bio_tools" ),
        bionic_id( "bio_night_vision" ),
    };
    for( const bionic_id &id : installed ) {
        REQUIRE( id.is_valid() );
        you.add_bionic( id );
    }
    you.set_power_level( you.get_max_power_level() );

    chr::set_tab( chr::tab_kind::bionics );
    ui2::shell::open_standalone( ui2::shell::panel::character );
    REQUIRE( chr::is_open() );
    for( int i = 0; i < 3; ++i ) {
        runtime.render();
    }

    // The real panel's first bionic row is the passive power storage; opening
    // on a switchable row is what lets one Tab land on the inline switch.
    REQUIRE( chr::selected_row().has_value() );
    CHECK( chr::selected_row()->switchable );
    CHECK( chr::selected_row_key() == "bio_flashlight" );

    REQUIRE( make_key_press( runtime, SDLK_TAB, SDL_SCANCODE_TAB ) );
    runtime.render();
    REQUIRE( chr::focused_slot() == chr::focus_slot::row_switch );

    const std::string key_before = chr::selected_row_key();
    const bionic_id selected_bio( key_before );
    const bool enabled_before = chr::bionic_enabled( selected_bio );
    REQUIRE( make_key_press( runtime, SDLK_SPACE, SDL_SCANCODE_SPACE ) );
    runtime.render();
    REQUIRE( chr::focused_slot() == chr::focus_slot::row_switch );
    CHECK( chr::selected_row_key() == key_before );
    REQUIRE( chr::has_deferred_action() );
    REQUIRE( chr::take_deferred_action() );
    CHECK( chr::bionic_enabled( selected_bio ) == !enabled_before );
    CHECK( chr::selected_row_key() == key_before );

    // Now click an inline switch with real mouse events. The panel must own
    // the press/release instead of dropping them behind a modal/window layer.
    for( int i = 0; i < 3; ++i ) {
        runtime.render();
    }
    REQUIRE_FALSE( chr::switch_rects_for_test().empty() );
    chr::switch_rect target{};
    const auto selected_before_click = chr::selected_row_key();
    for( const auto &rect : chr::switch_rects_for_test() ) {
        if( rect.key != selected_before_click ) {
            target = rect;
            break;
        }
    }
    if( target.display_row < 0 ) {
        target = chr::switch_rects_for_test().front();
    }
    REQUIRE( target.display_row >= 0 );
    const bionic_id click_bio( target.key );
    const bool click_before = chr::bionic_enabled( click_bio );
    std::vector<bool> states_before;
    states_before.reserve( installed.size() );
    for( const bionic_id &id : installed ) {
        states_before.push_back( chr::bionic_enabled( id ) );
    }
    REQUIRE( mouse_click( runtime, target.x + target.width * 0.5f,
                          target.y + target.height * 0.5f ) );
    runtime.render();
    runtime.render();
    CHECK( chr::focused_slot() == chr::focus_slot::row_switch );
    CHECK( chr::selected_row_key() == target.key );
    REQUIRE( chr::has_deferred_action() );
    REQUIRE( chr::take_deferred_action() );
    CHECK( chr::bionic_enabled( click_bio ) == !click_before );
    for( size_t i = 0; i < installed.size(); ++i ) {
        INFO( "bionic " << installed[i].str() );
        const bool expected = installed[i] == click_bio ? !click_before : states_before[i];
        CHECK( chr::bionic_enabled( installed[i] ) == expected );
    }
    CHECK( chr::selected_row_key() == target.key );
}

TEST_CASE( "ui2 trade real right click row opens the rendered context menu",
           "[ui][trade][overlay_kb]" )
{
    real_event_scope scope;
    ui2_test::cata_imgui_runtime_fixture runtime( 1920, 1080 );
    REQUIRE( runtime.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    clear_all_state();
    make_trade_fixture();
    ui2::shell::open( ui2::shell::panel::trade );
    REQUIRE( ui2::trade::is_open() );
    for( int i = 0; i < 3; ++i ) {
        runtime.render();
    }
    REQUIRE( find_window_named( "trade_npc_list" ) != nullptr );
    REQUIRE( find_window_named( "trade_detail" ) != nullptr );
    const std::vector<ui2::trade::trade_row_rect> &rects =
        ui2::trade::row_rects_for_test();
    REQUIRE( rects.size() >= 2 );
    const ui2::trade::trade_row_rect target = rects[1];
    REQUIRE( target.visible_row == 1 );
    REQUIRE( ui2::trade::selected_row() == 0 );

    const float x = ( target.text_rect.x0 + target.text_rect.x1 ) * 0.5f;
    const float y = ( target.text_rect.y0 + target.text_rect.y1 ) * 0.5f;
    CHECK( real_right_click( runtime, x, y ) );
    runtime.render();
    CHECK( ui2::trade::selected_row() == target.visible_row );
    REQUIRE( ui2::trade::context_menu_open() );
    const ui2::trade::trade_context_menu_state &menu =
        ui2::trade::context_menu_state_for_test();
    REQUIRE( menu.open );
    REQUIRE( menu.valid );
    REQUIRE( menu.items.size() == 3 );
    CHECK( menu.cancel_visible );
    CHECK( menu.window.x1 > menu.window.x0 );
    CHECK( menu.window.y1 > menu.window.y0 );
    CHECK( menu.cancel_rect.x1 > menu.cancel_rect.x0 );
    CHECK( menu.cancel_rect.y1 > menu.cancel_rect.y0 );
    for( const ui2::trade::context_menu_item_state &item : menu.items ) {
        CHECK_FALSE( item.label.empty() );
        CHECK( item.rect.x1 > item.rect.x0 );
        CHECK( item.rect.y1 > item.rect.y0 );
    }

    // Close the first menu cleanly, then switch to the avatar's tab and
    // confirm the same right-click path after the child panes redraw.
    REQUIRE( make_key_press( runtime, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE ) );
    runtime.render();
    runtime.render();
    REQUIRE_FALSE( ui2::trade::context_menu_open() );
    ui2::trade::set_tab( ui2::trade::list_tab::yours );
    for( int i = 0; i < 3; ++i ) {
        runtime.render();
    }
    REQUIRE_FALSE( ui2::trade::row_rects_for_test().empty() );
    const ui2::trade::trade_row_rect yours = ui2::trade::row_rects_for_test().front();
    const float yours_x = ( yours.text_rect.x0 + yours.text_rect.x1 ) * 0.5f;
    const float yours_y = ( yours.text_rect.y0 + yours.text_rect.y1 ) * 0.5f;
    CHECK( real_right_click( runtime, yours_x, yours_y ) );
    runtime.render();
    REQUIRE( ui2::trade::context_menu_open() );
    const ui2::trade::trade_context_menu_state &yours_menu =
        ui2::trade::context_menu_state_for_test();
    REQUIRE( yours_menu.open );
    REQUIRE( yours_menu.items.size() == 3 );
    CHECK( yours_menu.cancel_rect.x1 > yours_menu.cancel_rect.x0 );

    REQUIRE( make_key_press( runtime, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE ) );
    runtime.render();
    runtime.render();
    CHECK_FALSE( ui2::trade::context_menu_open() );
    CHECK( ui2::trade::is_open() );
}

TEST_CASE( "ui2 trade real button queues legacy and legacy_popup_scope restores events",
           "[ui][trade][overlay_kb]" )
{
    real_event_scope scope;
    g_legacy_trade_calls = 0;
    g_legacy_trade_hidden = false;
    g_legacy_escape_owned = false;
    g_legacy_trade_window = nullptr;
    ui2_test::cata_imgui_runtime_fixture runtime( 1920, 1080 );
    REQUIRE( runtime.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    clear_all_state();
    make_trade_fixture();
    g_observed_buttons = {};
    ui2::shell::set_panel_button_observer_for_test( &observe_shell_button );
    ui2::shell::open( ui2::shell::panel::trade );
    REQUIRE( ui2::trade::is_open() );
    for( int i = 0; i < 3; ++i ) {
        runtime.render();
    }
    const std::optional<ui2::shell::panel_button_rect> zone =
        observed_button( ui2::shell::panel::zone );
    REQUIRE( zone.has_value() );
    const float zone_x = zone->x + zone->width * 0.5f;
    const float zone_y = zone->y + zone->height * 0.5f;

    const ui2::trade::context_menu_rect button =
        ui2::trade::open_legacy_button_rect_for_test();
    REQUIRE( button.x1 > button.x0 );
    REQUIRE( button.y1 > button.y0 );
    const float button_x = ( button.x0 + button.x1 ) * 0.5f;
    const float button_y = ( button.y0 + button.y1 ) * 0.5f;
    CHECK( mouse_click( runtime, button_x, button_y ) );
    runtime.render();
    REQUIRE( ui2::trade::has_deferred_action() );
    CHECK( ui2::has_pending_deferred_action() );
    CHECK( ui2::trade::is_open() );

    g_legacy_trade_window = runtime.window;
    ui2::trade::set_legacy_trade_opener_for_test( &test_legacy_trade_opener );
    REQUIRE( ui2::trade::take_deferred_action() );
    CHECK( g_legacy_trade_calls == 1 );
    CHECK( g_legacy_trade_hidden );
    CHECK_FALSE( g_legacy_escape_owned );
    CHECK( cata_imgui::is_open() );
    CHECK( ui2::trade::is_open() );
    CHECK( ui2::shell::active() == ui2::shell::panel::trade );
    CHECK_FALSE( ui2::trade::has_deferred_action() );

    // The dismissing Escape release still in the queue is guarded, the guard
    // frame passes, and the panel remains open.
    const SDL_Event escape_up = ui2_test::make_key_event( runtime.window,
                                SDL_EVENT_KEY_UP, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE );
    CHECK( cata_imgui::process_event( escape_up ) );
    runtime.render();
    runtime.render();
    runtime.render();
    CHECK( ui2::trade::is_open() );
    CHECK( ui2::shell::active() == ui2::shell::panel::trade );

    // Keyboard dispatch recovers: F1 opens the panel table and Esc closes only
    // that table.
    REQUIRE( make_key_press( runtime, SDLK_F1, SDL_SCANCODE_F1 ) );
    runtime.render();
    REQUIRE( ui2::trade::keys_help_open() );
    REQUIRE( make_key_press( runtime, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE ) );
    runtime.render();
    runtime.render();
    CHECK_FALSE( ui2::trade::keys_help_open() );
    CHECK( ui2::trade::is_open() );

    // Hover recovers at the real top-bar zone button.
    const SDL_Event motion = ui2_test::make_mouse_motion( runtime.window,
                             zone_x, zone_y );
    CHECK( cata_imgui::process_event( motion ) );
    runtime.render();
    ImGuiWindow *shell_window = find_window_named( "ui2_shell" );
    REQUIRE( shell_window != nullptr );
    const ImGuiID zone_id = shell_window->GetID( "区域" );
    REQUIRE( zone_id != 0 );
    CHECK( ImGui::GetCurrentContext()->HoveredId == zone_id );
    CHECK( cata_imgui::want_capture_mouse() );

    // Top-bar click recovers and opens the zone panel.
    CHECK( mouse_click( runtime, zone_x, zone_y ) );
    runtime.render();
    runtime.render();
    CHECK( ui2::zone::is_open() );
    CHECK( ui2::shell::active() == ui2::shell::panel::zone );
    CHECK_FALSE( ui2::trade::is_open() );

    // Keyboard still reaches the shell/zone layer after the recovered click.
    REQUIRE( make_key_press( runtime, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE ) );
    runtime.render();
    runtime.render();
    CHECK_FALSE( ui2::zone::is_open() );
    CHECK( cata_imgui::is_open() );
}

TEST_CASE( "hidden overlay restores SDL text input and routes slash and activate hotkeys",
           "[ui][overlay_kb][slash][ui2_activate]" )
{
    real_event_scope scope;
    const override_option animations( "ANIMATIONS", "false" );
    const override_option ui2_opt( "IMGUI_PROTOTYPE", "true" );
    const override_option keybar_opt( "UI2_KEYBAR", "true" );
    ui2_test::cata_imgui_runtime_fixture runtime( 1366, 768 );
    REQUIRE( runtime.valid() );

    // Start with the overlay visible and a world right-click menu open so text
    // input is turned off, then hide the overlay with F10.
    if( !cata_imgui::is_open() ) {
        cata_imgui::toggle();
    }
    const tripoint_bub_ms origin = get_avatar().bub_pos();
    ui2::world::on_right_click( origin );
    runtime.render();
    REQUIRE( ui2::world::context_menu_open() );
    CHECK_FALSE( cata_imgui::want_text_input() );
    CHECK_FALSE( SDL_TextInputActive( runtime.window ) );

    REQUIRE( make_key_press( runtime, SDLK_F10, SDL_SCANCODE_F10 ) );
    REQUIRE_FALSE( cata_imgui::is_open() );
    CHECK_FALSE( ui2::world::context_menu_open() );
    CHECK( cata_imgui::want_text_input() );
    CHECK( SDL_TextInputActive( runtime.window ) );

    // Even if SDL text input is stopped externally (e.g. ImGui SDL3 backend's
    // Platform_SetImeDataFn closing a focused InputText during Render/EndFrame),
    // render() re-asserts text input for the map when open=0.
    SDL_StopTextInput( runtime.window );
    REQUIRE_FALSE( SDL_TextInputActive( runtime.window ) );
    runtime.render();
    CHECK( SDL_TextInputActive( runtime.window ) );

    // Real '/' key path while open=0: the raw KEY_DOWN wakes the overlay and
    // opens the UI2 slash panel directly; its paired TEXT_INPUT is swallowed.
    {
        const SDL_Event slash_down = ui2_test::make_key_event( runtime.window,
                                     SDL_EVENT_KEY_DOWN, SDLK_SLASH, SDL_SCANCODE_SLASH );
        CHECK( cata_imgui::process_event( slash_down ) );
        SDL_Event slash_text{};
        slash_text.type = SDL_EVENT_TEXT_INPUT;
        slash_text.text.windowID = SDL_GetWindowID( runtime.window );
        slash_text.text.text = "/";
        CHECK( cata_imgui::process_event( slash_text ) );
        const SDL_Event slash_up = ui2_test::make_key_event( runtime.window,
                                   SDL_EVENT_KEY_UP, SDLK_SLASH, SDL_SCANCODE_SLASH );
        CHECK( cata_imgui::process_event( slash_up ) );
        runtime.render();
        CHECK( cata_imgui::is_open() );
        CHECK( ui2::slash::is_open() );
        CHECK( ui2::shell::active() == ui2::shell::panel::slash );

        ui2::shell::return_to_game();
        runtime.render();
        REQUIRE_FALSE( cata_imgui::is_open() );
        CHECK( SDL_TextInputActive( runtime.window ) );

        input_event slash_ev( '/', input_event_t::keyboard );
        slash_ev.text = "/";
        inp_mngr.queue_input_event( slash_ev );
        game_action_input_probe::handle_action( *g );
        runtime.render();
        CHECK( cata_imgui::is_open() );
        CHECK( ui2::slash::is_open() );
        CHECK( ui2::shell::active() == ui2::shell::panel::slash );

        ui2::shell::return_to_game();
        runtime.render();
        REQUIRE_FALSE( cata_imgui::is_open() );
        CHECK( SDL_TextInputActive( runtime.window ) );
    }

    // Real 'a' key path while open=0: opens the UI2 activate panel both with an
    // empty inventory and with an activatable item present.
    for( const bool with_item : { false, true } ) {
        INFO( "with_item=" << with_item );
        if( with_item ) {
            detached_ptr<item> light = item::spawn( "flashlight" );
            light->ammo_set( itype_id( "battery" ), 10 );
            get_avatar().i_add( std::move( light ), false );
        }
        const SDL_Event a_down = ui2_test::make_key_event( runtime.window,
                                 SDL_EVENT_KEY_DOWN, SDLK_A, SDL_SCANCODE_A );
        CHECK( cata_imgui::process_event( a_down ) );
        SDL_Event a_text{};
        a_text.type = SDL_EVENT_TEXT_INPUT;
        a_text.text.windowID = SDL_GetWindowID( runtime.window );
        a_text.text.text = "a";
        CHECK( cata_imgui::process_event( a_text ) );
        const SDL_Event a_up = ui2_test::make_key_event( runtime.window,
                               SDL_EVENT_KEY_UP, SDLK_A, SDL_SCANCODE_A );
        CHECK( cata_imgui::process_event( a_up ) );
        runtime.render();
        CHECK( cata_imgui::is_open() );
        CHECK( ui2::activate::is_open() );
        CHECK( ui2::shell::active() == ui2::shell::panel::activate );
        if( with_item ) {
            CHECK_FALSE( ui2::activate::entries().empty() );
        }

        ui2::shell::return_to_game();
        runtime.render();
        REQUIRE_FALSE( cata_imgui::is_open() );
        CHECK( SDL_TextInputActive( runtime.window ) );

        input_event a_ev( 'a', input_event_t::keyboard );
        a_ev.text = "a";
        inp_mngr.queue_input_event( a_ev );
        game_action_input_probe::handle_action( *g );
        runtime.render();
        CHECK( cata_imgui::is_open() );
        CHECK( ui2::activate::is_open() );
        CHECK( ui2::shell::active() == ui2::shell::panel::activate );
        if( with_item ) {
            CHECK_FALSE( ui2::activate::entries().empty() );
        }

        ui2::shell::return_to_game();
        runtime.render();
        REQUIRE_FALSE( cata_imgui::is_open() );
        CHECK( SDL_TextInputActive( runtime.window ) );
    }
}

TEST_CASE( "hidden overlay key-down hotkeys wake UI2 panels without text input",
           "[ui][overlay_kb][slash][ui2_activate][ui2_construction][ui2_list]" )
{
    real_event_scope scope;
    const override_option animations( "ANIMATIONS", "false" );
    const override_option ui2_opt( "IMGUI_PROTOTYPE", "true" );
    const override_option keybar_opt( "UI2_KEYBAR", "true" );
    ui2_test::cata_imgui_runtime_fixture runtime( 1366, 768 );
    REQUIRE( runtime.valid() );

    // Fixture starts with the overlay visible; F10 hides it to open=0, the
    // state r37 measured. Below, keys arrive as raw KEY_DOWN events without a
    // following SDL_EVENT_TEXT_INPUT (printable keys are not translated when
    // SDL text input is stopped or only KEY_DOWN reaches the window).
    if( !cata_imgui::is_open() ) {
        cata_imgui::toggle();
    }
    REQUIRE( make_key_press( runtime, SDLK_F10, SDL_SCANCODE_F10 ) );
    REQUIRE_FALSE( cata_imgui::is_open() );

    const auto key_down = [&]( SDL_Keycode key, SDL_Scancode scancode,
                               SDL_Keymod mod = SDL_KMOD_NONE ) -> bool {
        const SDL_Event event = ui2_test::make_key_event( runtime.window,
                                 SDL_EVENT_KEY_DOWN, key, scancode, false, mod );
        const bool consumed = cata_imgui::process_event( event );
        runtime.render();
        return consumed;
    };
    const auto key_up = [&]( SDL_Keycode key, SDL_Scancode scancode,
                             SDL_Keymod mod = SDL_KMOD_NONE ) -> void {
        const SDL_Event event = ui2_test::make_key_event( runtime.window,
                               SDL_EVENT_KEY_UP, key, scancode, false, mod );
        cata_imgui::process_event( event );
        runtime.render();
    };

    // Negative guards: unshifted 8 is a movement key, never the construction
    // panel; Shift turns `/`, `I` and `[` into help/compare/ammo bindings.
    CHECK_FALSE( key_down( SDLK_8, SDL_SCANCODE_8 ) );
    key_up( SDLK_8, SDL_SCANCODE_8 );
    CHECK_FALSE( cata_imgui::is_open() );
    CHECK( ui2::shell::active() == ui2::shell::panel::none );

    // Construction respects the same in-vehicle guard as ACTION_CONSTRUCT.
    {
        const bool saved_in_vehicle = get_avatar().in_vehicle;
        get_avatar().in_vehicle = true;
        CHECK_FALSE( key_down( SDLK_8, SDL_SCANCODE_8, SDL_KMOD_SHIFT ) );
        key_up( SDLK_8, SDL_SCANCODE_8, SDL_KMOD_SHIFT );
        CHECK_FALSE( cata_imgui::is_open() );
        CHECK( ui2::shell::active() == ui2::shell::panel::none );
        get_avatar().in_vehicle = saved_in_vehicle;
    }

    struct blocked_hotkey_case {
        SDL_Keycode key;
        SDL_Scancode scancode;
        SDL_Keymod mod;
    };
    const std::array<blocked_hotkey_case, 4> blocked = { {
            { SDLK_SLASH, SDL_SCANCODE_SLASH, SDL_KMOD_SHIFT },
            { SDLK_QUESTION, SDL_SCANCODE_SLASH, SDL_KMOD_SHIFT },
            { SDLK_I, SDL_SCANCODE_I, SDL_KMOD_SHIFT },
            { SDLK_LEFTBRACKET, SDL_SCANCODE_LEFTBRACKET, SDL_KMOD_SHIFT },
        } };
    for( const blocked_hotkey_case &test : blocked ) {
        INFO( "blocked key=" << static_cast<int>( test.key ) );
        CHECK_FALSE( key_down( test.key, test.scancode, test.mod ) );
        key_up( test.key, test.scancode, test.mod );
        CHECK_FALSE( cata_imgui::is_open() );
        CHECK( ui2::shell::active() == ui2::shell::panel::none );
    }

    // `/` opens the UI2 advanced inventory from open=0.
    CHECK( key_down( SDLK_SLASH, SDL_SCANCODE_SLASH ) );
    CHECK( cata_imgui::is_open() );
    CHECK( ui2::slash::is_open() );
    CHECK( ui2::shell::active() == ui2::shell::panel::slash );

    // The paired text event a physical keyboard emits for the same press is
    // swallowed before the ImGui backend and never reaches the panel search.
    {
        SDL_Event slash_text{};
        slash_text.type = SDL_EVENT_TEXT_INPUT;
        slash_text.text.windowID = SDL_GetWindowID( runtime.window );
        slash_text.text.text = "/";
        CHECK( cata_imgui::process_event( slash_text ) );
        CHECK( ImGui::GetIO().InputQueueCharacters.Size == 0 );
        runtime.render();
        CHECK( ui2::slash::is_open() );
        CHECK( ui2::slash::filter_text_for_test( 0 ).empty() );
        CHECK( ui2::slash::filter_text_for_test( 1 ).empty() );
    }
    key_up( SDLK_SLASH, SDL_SCANCODE_SLASH );

    // Esc closes the standalone panel and returns to the hidden world state.
    REQUIRE( make_key_press( runtime, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE ) );
    runtime.render();
    CHECK_FALSE( ui2::slash::is_open() );
    CHECK_FALSE( cata_imgui::is_open() );

    // Existing handle_action route still opens the same panel.
    {
        input_event slash_ev( '/', input_event_t::keyboard );
        slash_ev.text = "/";
        inp_mngr.queue_input_event( slash_ev );
        game_action_input_probe::handle_action( *g );
        runtime.render();
        CHECK( cata_imgui::is_open() );
        CHECK( ui2::slash::is_open() );
        CHECK( ui2::shell::active() == ui2::shell::panel::slash );
        ui2::shell::return_to_game();
        runtime.render();
        REQUIRE_FALSE( cata_imgui::is_open() );
    }

    // Plain `a` opens the UI2 activate panel from the same hidden state.
    CHECK( key_down( SDLK_A, SDL_SCANCODE_A ) );
    CHECK( cata_imgui::is_open() );
    CHECK( ui2::activate::is_open() );
    CHECK( ui2::shell::active() == ui2::shell::panel::activate );
    key_up( SDLK_A, SDL_SCANCODE_A );
    ui2::shell::return_to_game();
    runtime.render();
    REQUIRE_FALSE( cata_imgui::is_open() );

    // Existing handle_action route still opens the activate panel.
    {
        input_event a_ev( 'a', input_event_t::keyboard );
        a_ev.text = "a";
        inp_mngr.queue_input_event( a_ev );
        game_action_input_probe::handle_action( *g );
        runtime.render();
        CHECK( cata_imgui::is_open() );
        CHECK( ui2::activate::is_open() );
        CHECK( ui2::shell::active() == ui2::shell::panel::activate );
        ui2::shell::return_to_game();
        runtime.render();
        REQUIRE_FALSE( cata_imgui::is_open() );
    }

    // Other default direct-panel hotkeys take the same hidden->open path.
    struct hidden_hotkey_case {
        SDL_Keycode key;
        SDL_Scancode scancode;
        SDL_Keymod mod;
        ui2::shell::panel target;
    };
    const std::array<hidden_hotkey_case, 8> cases = { {
            { SDLK_I, SDL_SCANCODE_I, SDL_KMOD_NONE, ui2::shell::panel::aim },
            { SDLK_P, SDL_SCANCODE_P, SDL_KMOD_NONE, ui2::shell::panel::character },
            { SDLK_LEFTBRACKET, SDL_SCANCODE_LEFTBRACKET, SDL_KMOD_NONE, ui2::shell::panel::character },
            { SDLK_7, SDL_SCANCODE_7, SDL_KMOD_SHIFT, ui2::shell::panel::craft },
            { SDLK_2, SDL_SCANCODE_2, SDL_KMOD_SHIFT, ui2::shell::panel::character },
            { SDLK_8, SDL_SCANCODE_8, SDL_KMOD_SHIFT, ui2::shell::panel::construction },
            { SDLK_M, SDL_SCANCODE_M, SDL_KMOD_SHIFT, ui2::shell::panel::missions },
            { SDLK_P, SDL_SCANCODE_P, SDL_KMOD_SHIFT, ui2::shell::panel::messages },
        } };
    for( const hidden_hotkey_case &test : cases ) {
        INFO( "target=" << static_cast<int>( test.target ) );
        REQUIRE_FALSE( cata_imgui::is_open() );
        CHECK( key_down( test.key, test.scancode, test.mod ) );
        key_up( test.key, test.scancode, test.mod );
        CHECK( cata_imgui::is_open() );
        CHECK( ui2::shell::active() == test.target );
        REQUIRE( make_key_press( runtime, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE ) );
        runtime.render();
        CHECK_FALSE( cata_imgui::is_open() );
    }
}

TEST_CASE( "hidden overlay hotkeys do not intercept when IMGUI_PROTOTYPE is false",
           "[ui][overlay_kb][slash][ui2_activate]" )
{
    real_event_scope scope;
    const override_option animations( "ANIMATIONS", "false" );
    const override_option ui2_off( "IMGUI_PROTOTYPE", "false" );
    const override_option keybar_opt( "UI2_KEYBAR", "true" );
    ui2_test::cata_imgui_runtime_fixture runtime( 1366, 768 );
    REQUIRE( runtime.valid() );
    CHECK_FALSE( ui2::is_enabled() );

    if( !cata_imgui::is_open() ) {
        cata_imgui::toggle();
    }
    REQUIRE( make_key_press( runtime, SDLK_F10, SDL_SCANCODE_F10 ) );
    REQUIRE_FALSE( cata_imgui::is_open() );

    const auto key_down = [&]( SDL_Keycode key, SDL_Scancode scancode ) -> bool {
        const SDL_Event event = ui2_test::make_key_event( runtime.window,
                                 SDL_EVENT_KEY_DOWN, key, scancode );
        const bool consumed = cata_imgui::process_event( event );
        runtime.render();
        return consumed;
    };
    const auto key_up = [&]( SDL_Keycode key, SDL_Scancode scancode ) -> void {
        const SDL_Event event = ui2_test::make_key_event( runtime.window,
                               SDL_EVENT_KEY_UP, key, scancode );
        cata_imgui::process_event( event );
    };

    CHECK_FALSE( key_down( SDLK_SLASH, SDL_SCANCODE_SLASH ) );
    key_up( SDLK_SLASH, SDL_SCANCODE_SLASH );
    CHECK_FALSE( cata_imgui::is_open() );
    CHECK_FALSE( ui2::slash::is_open() );
    CHECK( ui2::shell::active() == ui2::shell::panel::none );

    CHECK_FALSE( key_down( SDLK_A, SDL_SCANCODE_A ) );
    key_up( SDLK_A, SDL_SCANCODE_A );
    CHECK_FALSE( cata_imgui::is_open() );
    CHECK_FALSE( ui2::activate::is_open() );
    CHECK( ui2::shell::active() == ui2::shell::panel::none );
}

#endif // TILES
