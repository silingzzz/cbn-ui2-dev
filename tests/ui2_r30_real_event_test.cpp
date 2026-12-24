#if defined( TILES )

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>

#include "avatar.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2_character.h"
#include "cata_imgui_ui2_messages.h"
#include "cata_imgui_ui2_missions.h"
#include "cata_imgui_ui2_shell.h"
#include "catch/catch.hpp"
#include "cata_utility.h"
#include "character_id.h"
#include "mission.h"
#include "options_helpers.h"
#include "state_helpers.h"
#include "type_id.h"
#include "ui2_runtime_fixture.h"

#include <array>
#include <optional>
#include <string>
#include <vector>

namespace
{

namespace msg = ui2::messages;
namespace msn = ui2::missions;
namespace chr = ui2::character;

auto has_window_named( const char *needle ) -> bool
{
    if( ImGui::GetCurrentContext() == nullptr ) {
        return false;
    }
    for( ImGuiWindow *window : ImGui::GetCurrentContext()->Windows ) {
        if( window != nullptr && window->Active &&
            std::string( window->Name ).find( needle ) != std::string::npos ) {
            return true;
        }
    }
    return false;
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
        ui2::shell::set_panel_button_observer_for_test( nullptr );
        if( cata_imgui::initialized() ) {
            ui2::shell::close_all();
        }
        ui2::shell::reset_session();
        g_observed_buttons = {};
    }

    ~real_event_scope() {
        ui2::shell::set_panel_button_observer_for_test( nullptr );
        ui2::messages::set_open( false );
        ui2::messages::reset_session();
        ui2::missions::set_open( false );
        ui2::missions::reset_session();
        ui2::character::set_open( false );
        ui2::character::reset_session();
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

TEST_CASE( "ui2 character bracket action opens the traits tab in a real frame",
           "[ui][ui2_character][overlay_kb]" )
{
    real_event_scope scope;
    const override_option keybar( "UI2_KEYBAR", "true" );
    ui2_test::cata_imgui_runtime_fixture runtime;
    REQUIRE( runtime.valid() );

    // Same production path as game::handle_action ACTION_MUTATIONS.
    chr::set_tab( chr::tab_kind::traits );
    ui2::shell::open_standalone( ui2::shell::panel::character );
    REQUIRE( chr::is_open() );
    CHECK_FALSE( ui2::shell::is_shell_bar_visible() );
    runtime.render();
    runtime.render();
    CHECK( chr::current_tab() == chr::tab_kind::traits );
    CHECK( has_window_named( "人物总览" ) );
    CHECK( chr::focused_slot() == chr::focus_slot::list );

    // F1 still opens the key table through the real event chain.
    REQUIRE( make_key_press( runtime, SDLK_F1, SDL_SCANCODE_F1 ) );
    CHECK( chr::keys_help_open() );
    runtime.render();
    CHECK( has_window_named( "键位表" ) );
}

#endif // TILES
