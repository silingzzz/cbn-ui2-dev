#if defined( TILES )

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>

#include "avatar.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2_aim.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_character.h"
#include "cata_imgui_ui2_gear.h"
#include "cata_imgui_ui2_messages.h"
#include "cata_imgui_ui2_missions.h"
#include "cata_imgui_ui2_pickup.h"
#include "cata_imgui_ui2_settings.h"
#include "cata_imgui_ui2_shell.h"
#include "cata_imgui_ui2_trade.h"
#include "catch/catch.hpp"
#include "cata_utility.h"
#include "character_id.h"
#include "game.h"
#include "gamemode.h"
#include "input.h"
#include "item.h"
#include "mission.h"
#include "options_helpers.h"
#include "state_helpers.h"
#include "type_id.h"
#include "ui2_runtime_fixture.h"

#include <array>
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

    // The overlay must not swallow the raw [ key or its text-input event while
    // the world is active, matching the SDL event layer's real route.
    const SDL_Event key_down = ui2_test::make_key_event( runtime.window,
                              SDL_EVENT_KEY_DOWN, '[', SDL_SCANCODE_LEFTBRACKET );
    CHECK_FALSE( cata_imgui::process_event( key_down ) );
    const SDL_Event key_up = ui2_test::make_key_event( runtime.window,
                            SDL_EVENT_KEY_UP, '[', SDL_SCANCODE_LEFTBRACKET );
    CHECK_FALSE( cata_imgui::process_event( key_up ) );
    SDL_Event text_input{};
    text_input.type = SDL_EVENT_TEXT_INPUT;
    text_input.text.windowID = SDL_GetWindowID( runtime.window );
    text_input.text.text = "[";
    CHECK_FALSE( cata_imgui::process_event( text_input ) );

    // Real keybinding lookup + game::handle_action dispatch for the "[" text
    // input event production receives for the [ key.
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

#endif // TILES
