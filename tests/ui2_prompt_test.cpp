#if defined( TILES )

#include <SDL3/SDL.h>
#include <imgui.h>

#include "cached_options.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2_prompt.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "options_helpers.h"
#include "ui.h"
#include "ui2_runtime_fixture.h"

#include <algorithm>
#include <string>
#include <vector>

namespace
{

struct modal_test_guard {
    modal_test_guard() {
        SDL_FlushEvents( SDL_EVENT_FIRST, SDL_EVENT_LAST );
        ui2::prompt::set_confirm_geometry_observer_for_test( nullptr );
        ui2::menu::set_menu_geometry_observer_for_test( nullptr );
    }

    ~modal_test_guard() {
        SDL_FlushEvents( SDL_EVENT_FIRST, SDL_EVENT_LAST );
        ui2::prompt::set_confirm_geometry_observer_for_test( nullptr );
        ui2::menu::set_menu_geometry_observer_for_test( nullptr );
    }

    modal_test_guard( const modal_test_guard & ) = delete;
    auto operator=( const modal_test_guard & ) -> modal_test_guard & = delete;
};

/// uilist refuses to construct in test_mode; the menu modal tests need a real
/// uilist instance, so disable test_mode for their scope and restore it.
struct uilist_test_scope {
    bool saved_test_mode = test_mode;

    uilist_test_scope() {
        test_mode = false;
    }

    ~uilist_test_scope() {
        test_mode = saved_test_mode;
    }

    uilist_test_scope( const uilist_test_scope & ) = delete;
    auto operator=( const uilist_test_scope & ) -> uilist_test_scope & = delete;
};

auto push_key( SDL_Window *window, SDL_Keycode key, SDL_Scancode scancode ) -> void
{
    SDL_Event down = ui2_test::make_key_event( window, SDL_EVENT_KEY_DOWN, key, scancode );
    SDL_PushEvent( &down );
    SDL_Event up = ui2_test::make_key_event( window, SDL_EVENT_KEY_UP, key, scancode );
    SDL_PushEvent( &up );
}

auto push_text( SDL_Window *window, const char *text ) -> void
{
    SDL_Event input{};
    input.type = SDL_EVENT_TEXT_INPUT;
    input.text.windowID = SDL_GetWindowID( window );
    input.text.text = text;
    SDL_PushEvent( &input );
}

auto push_click( SDL_Window *window, float x, float y ) -> void
{
    SDL_Event motion = ui2_test::make_mouse_motion( window, x, y );
    SDL_PushEvent( &motion );
    SDL_Event down = ui2_test::make_mouse_button( window, true, x, y );
    SDL_PushEvent( &down );
    SDL_Event up = ui2_test::make_mouse_button( window, false, x, y );
    SDL_PushEvent( &up );
}

SDL_Window *g_modal_window = nullptr;
bool g_confirm_click_yes = true;
bool g_confirm_click_pushed = false;

auto confirm_mouse_observer( const ui2::prompt::confirm_geometry &geometry ) -> void
{
    if( g_confirm_click_pushed ) {
        return;
    }
    g_confirm_click_pushed = true;
    const ui2::prompt::modal_rect &target =
        g_confirm_click_yes ? geometry.yes_button : geometry.no_button;
    push_click( g_modal_window, target.x + target.width * 0.5f,
                target.y + target.height * 0.5f );
}

struct menu_observer_state {
    int stage = 0;
    int initial_rows = -1;
    int filtered_rows = -1;
    std::string filtered_text;
    std::vector<std::string> row_texts;
    ui2::prompt::modal_rect window;
    bool click_flow = false;
    bool filter_flow = false;
    int click_display = 1;
    SDL_Keycode hotkey_key = SDLK_ESCAPE;
    SDL_Scancode hotkey_scancode = SDL_SCANCODE_ESCAPE;
};

menu_observer_state *g_menu_observer_state = nullptr;

auto observed_row_count( const ui2::menu::menu_geometry &geometry ) -> int
{
    return static_cast<int>( geometry.rows.size() );
}

auto click_row( const ui2::menu::row_geometry &row ) -> void
{
    push_click( g_modal_window, row.bounds.x + row.bounds.width * 0.5f,
                row.bounds.y + row.bounds.height * 0.5f );
}

auto menu_test_observer( const ui2::menu::menu_geometry &geometry ) -> void
{
    menu_observer_state *const state = g_menu_observer_state;
    if( state == nullptr ) {
        return;
    }
    if( state->click_flow ) {
        if( state->stage == 0 ) {
            state->initial_rows = observed_row_count( geometry );
            state->window = geometry.window;
            if( state->click_display < observed_row_count( geometry ) ) {
                click_row( geometry.rows[static_cast<std::size_t>( state->click_display )] );
            }
            state->stage = 1;
        } else if( state->stage == 1 ) {
            if( state->click_display < observed_row_count( geometry ) ) {
                click_row( geometry.rows[static_cast<std::size_t>( state->click_display )] );
            }
            state->stage = 2;
        } else if( state->stage == 2 ) {
            // Safety net so a broken click path terminates with cancel instead
            // of blocking the test binary.
            push_key( g_modal_window, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE );
            state->stage = 3;
        }
        return;
    }
    if( state->filter_flow ) {
        switch( state->stage ) {
            case 0:
                state->initial_rows = observed_row_count( geometry );
                push_key( g_modal_window, SDLK_SLASH, SDL_SCANCODE_SLASH );
                state->stage = 1;
                break;
            case 1:
                push_text( g_modal_window, "bet" );
                state->stage = 2;
                break;
            case 2:
                state->filtered_rows = observed_row_count( geometry );
                state->filtered_text = geometry.rows.empty() ? "" : geometry.rows[0].text;
                push_key( g_modal_window, SDLK_RETURN, SDL_SCANCODE_RETURN );
                state->stage = 3;
                break;
            case 3:
                push_key( g_modal_window, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE );
                state->stage = 4;
                break;
            default:
                break;
        }
        return;
    }
    if( state->stage == 0 ) {
        state->initial_rows = observed_row_count( geometry );
        state->window = geometry.window;
        state->row_texts.clear();
        for( const ui2::menu::row_geometry &row : geometry.rows ) {
            state->row_texts.push_back( row.text );
        }
        push_key( g_modal_window, state->hotkey_key, state->hotkey_scancode );
        state->stage = 1;
    }
}

} // namespace

TEST_CASE( "ui2 prompt confirm handles keyboard y n Escape Enter and toggle",
           "[ui2_prompt][ui]" )
{
    modal_test_guard guard;
    uilist_test_scope mode_scope;
    ui2_test::cata_imgui_runtime_fixture runtime;
    REQUIRE( runtime.valid() );
    const override_option ui2_enabled( "IMGUI_PROTOTYPE", "true" );
    REQUIRE( ui2::prompt::should_use_ui2_confirm() );

    push_key( runtime.window, SDLK_Y, SDL_SCANCODE_Y );
    CHECK( ui2::prompt::confirm_yn( {
        .title = "确认",
        .message = "<color_c_red>继续？</color>\n第二行",
        .default_yes = false,
    } ) );

    push_key( runtime.window, SDLK_N, SDL_SCANCODE_N );
    CHECK_FALSE( ui2::prompt::confirm_yn( {
        .title = "确认",
        .message = "继续？",
        .default_yes = true,
    } ) );

    push_key( runtime.window, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE );
    CHECK_FALSE( ui2::prompt::confirm_yn( {
        .title = "确认",
        .message = "取消测试",
        .default_yes = true,
    } ) );

    push_key( runtime.window, SDLK_RETURN, SDL_SCANCODE_RETURN );
    CHECK( ui2::prompt::confirm_yn( {
        .title = "确认",
        .message = "默认是",
        .default_yes = true,
    } ) );

    // Tab moves focus from the default No to Yes, so Enter confirms.
    push_key( runtime.window, SDLK_TAB, SDL_SCANCODE_TAB );
    push_key( runtime.window, SDLK_RETURN, SDL_SCANCODE_RETURN );
    CHECK( ui2::prompt::confirm_yn( {
        .title = "确认",
        .message = "切换焦点",
        .default_yes = false,
    } ) );

    // Right also cycles focus, moving from Yes to No.
    push_key( runtime.window, SDLK_RIGHT, SDL_SCANCODE_RIGHT );
    push_key( runtime.window, SDLK_RETURN, SDL_SCANCODE_RETURN );
    CHECK_FALSE( ui2::prompt::confirm_yn( {
        .title = "确认",
        .message = "切换焦点",
        .default_yes = true,
    } ) );
}

TEST_CASE( "ui2 prompt confirm handles mouse clicks on yes and no buttons",
           "[ui2_prompt][ui]" )
{
    modal_test_guard guard;
    uilist_test_scope mode_scope;
    ui2_test::cata_imgui_runtime_fixture runtime;
    REQUIRE( runtime.valid() );
    const override_option ui2_enabled( "IMGUI_PROTOTYPE", "true" );
    g_modal_window = runtime.window;

    g_confirm_click_yes = true;
    g_confirm_click_pushed = false;
    ui2::prompt::set_confirm_geometry_observer_for_test( &confirm_mouse_observer );
    CHECK( ui2::prompt::confirm_yn( {
        .title = "确认",
        .message = "点击是",
        .default_yes = false,
    } ) );

    g_confirm_click_yes = false;
    g_confirm_click_pushed = false;
    CHECK_FALSE( ui2::prompt::confirm_yn( {
        .title = "确认",
        .message = "点击否",
        .default_yes = true,
    } ) );
}

TEST_CASE( "ui2 menu renders rows and returns the selected hotkey value",
           "[ui2_prompt][ui]" )
{
    modal_test_guard guard;
    uilist_test_scope mode_scope;
    ui2_test::cata_imgui_runtime_fixture runtime;
    REQUIRE( runtime.valid() );
    const override_option ui2_enabled( "IMGUI_PROTOTYPE", "true" );

    uilist menu;
    menu.title = "测试菜单";
    menu.text = "选择一个选项";
    menu.desc_enabled = true;
    menu.addentry_desc( 11, true, 'a', "Alpha", "第一项说明" );
    menu.addentry_desc( 22, true, 'b', "Beta", "第二项说明" );
    menu.addentry_desc( 33, false, 'c', "Crippled", "禁用项" );
    REQUIRE( ui2::menu::should_use_ui2_menu( menu ) );

    g_modal_window = runtime.window;
    menu_observer_state observer;
    observer.hotkey_key = SDLK_B;
    observer.hotkey_scancode = SDL_SCANCODE_B;
    g_menu_observer_state = &observer;
    ui2::menu::set_menu_geometry_observer_for_test( &menu_test_observer );
    const int result = ui2::menu::run_uilist( menu );
    g_menu_observer_state = nullptr;

    CHECK( result == 22 );
    CHECK( menu.ret == 22 );
    CHECK( menu.selected == 1 );
    CHECK( observer.initial_rows == 3 );
    CHECK( observer.row_texts == std::vector<std::string>{ "Alpha", "Beta", "Crippled" } );
    CHECK( observer.window.width > 0.0f );
    CHECK( observer.window.height > 0.0f );
}

TEST_CASE( "ui2 menu ignores disabled hotkey entries and cancels with Escape",
           "[ui2_prompt][ui]" )
{
    modal_test_guard guard;
    uilist_test_scope mode_scope;
    ui2_test::cata_imgui_runtime_fixture runtime;
    REQUIRE( runtime.valid() );
    const override_option ui2_enabled( "IMGUI_PROTOTYPE", "true" );

    uilist menu;
    menu.title = "禁用测试";
    menu.addentry( 11, true, 'a', "Alpha" );
    menu.addentry( 22, false, 'b', "Beta" );
    REQUIRE( ui2::menu::should_use_ui2_menu( menu ) );

    push_key( runtime.window, SDLK_B, SDL_SCANCODE_B );
    push_key( runtime.window, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE );
    const int result = ui2::menu::run_uilist( menu );
    CHECK( result == UILIST_CANCEL );
    CHECK( menu.ret == UILIST_CANCEL );
    CHECK( menu.selected == 0 );
}

TEST_CASE( "ui2 menu selects and confirms a row with mouse clicks",
           "[ui2_prompt][ui]" )
{
    modal_test_guard guard;
    uilist_test_scope mode_scope;
    ui2_test::cata_imgui_runtime_fixture runtime;
    REQUIRE( runtime.valid() );
    const override_option ui2_enabled( "IMGUI_PROTOTYPE", "true" );

    uilist menu;
    menu.title = "鼠标测试";
    menu.addentry( 11, true, 'a', "Alpha" );
    menu.addentry( 22, true, 'b', "Beta" );
    menu.addentry( 33, true, 'g', "Gamma" );
    REQUIRE( ui2::menu::should_use_ui2_menu( menu ) );

    g_modal_window = runtime.window;
    menu_observer_state observer;
    observer.click_flow = true;
    observer.click_display = 1;
    g_menu_observer_state = &observer;
    ui2::menu::set_menu_geometry_observer_for_test( &menu_test_observer );
    const int result = ui2::menu::run_uilist( menu );
    g_menu_observer_state = nullptr;

    CHECK( result == 22 );
    CHECK( menu.ret == 22 );
    CHECK( menu.selected == 1 );
    CHECK( observer.initial_rows == 3 );
}

TEST_CASE( "ui2 menu filters rows with slash text input and cancels with Escape",
           "[ui2_prompt][ui]" )
{
    modal_test_guard guard;
    uilist_test_scope mode_scope;
    ui2_test::cata_imgui_runtime_fixture runtime;
    REQUIRE( runtime.valid() );
    const override_option ui2_enabled( "IMGUI_PROTOTYPE", "true" );

    uilist menu;
    menu.title = "过滤测试";
    menu.addentry( 11, true, 'a', "Alpha" );
    menu.addentry( 22, true, 'b', "Beta" );
    menu.addentry( 33, true, 'g', "Gamma" );
    REQUIRE( ui2::menu::should_use_ui2_menu( menu ) );

    g_modal_window = runtime.window;
    menu_observer_state observer;
    observer.filter_flow = true;
    g_menu_observer_state = &observer;
    ui2::menu::set_menu_geometry_observer_for_test( &menu_test_observer );
    const int result = ui2::menu::run_uilist( menu );
    g_menu_observer_state = nullptr;

    CHECK( result == UILIST_CANCEL );
    CHECK( observer.initial_rows == 3 );
    CHECK( observer.filtered_rows == 1 );
    CHECK( observer.filtered_text == "Beta" );
    CHECK( menu.get_filter() == "bet" );
}

TEST_CASE( "ui2 menu cancels when clicking outside the modal window",
           "[ui2_prompt][ui]" )
{
    modal_test_guard guard;
    uilist_test_scope mode_scope;
    ui2_test::cata_imgui_runtime_fixture runtime;
    REQUIRE( runtime.valid() );
    const override_option ui2_enabled( "IMGUI_PROTOTYPE", "true" );

    uilist menu;
    menu.title = "外部点击测试";
    menu.addentry( 11, true, 'a', "Alpha" );
    REQUIRE( ui2::menu::should_use_ui2_menu( menu ) );

    g_modal_window = runtime.window;
    menu_observer_state observer;
    g_menu_observer_state = &observer;
    // The generic observer at stage 0 records geometry and presses Esc; for
    // this test push an outside click instead by reusing the click flow with a
    // target that resolves outside the recorded window.
    struct outside_scope {
        ~outside_scope() {
            g_menu_observer_state = nullptr;
        }
    } cleanup;
    ui2::menu::set_menu_geometry_observer_for_test( []( const ui2::menu::menu_geometry
    & geometry ) {
        if( g_menu_observer_state == nullptr || g_menu_observer_state->stage != 0 ) {
            return;
        }
        g_menu_observer_state->stage = 1;
        const ui2::prompt::modal_rect &window = geometry.window;
        push_click( g_modal_window, std::max( 1.0f, window.x - 12.0f ),
                    std::max( 1.0f, window.y - 12.0f ) );
    } );
    const int result = ui2::menu::run_uilist( menu );
    CHECK( result == UILIST_CANCEL );
    CHECK( menu.ret == UILIST_CANCEL );
}

TEST_CASE( "ui2 prompt and menu fall back when not eligible",
           "[ui2_prompt][ui]" )
{
    modal_test_guard guard;
    uilist_test_scope mode_scope;
    uilist menu;
    menu.addentry( 11, true, 'a', "Alpha" );

    // No ImGui runtime at all (Curses or tests without an ImGui context).
    CHECK_FALSE( cata_imgui::initialized() );
    CHECK_FALSE( ui2::prompt::should_use_ui2_confirm() );
    CHECK_FALSE( ui2::menu::should_use_ui2_menu( menu ) );

    {
        ui2_test::cata_imgui_runtime_fixture runtime;
        REQUIRE( runtime.valid() );
        const override_option ui2_enabled( "IMGUI_PROTOTYPE", "true" );
        CHECK( ui2::prompt::should_use_ui2_confirm() );
        CHECK( ui2::menu::should_use_ui2_menu( menu ) );

        // A custom callback needs the legacy loop and possibly main-canvas
        // painting, so the generic modal must refuse it.
        struct dummy_cb : uilist_callback {
        } callback;
        menu.callback = &callback;
        CHECK_FALSE( ui2::menu::should_use_ui2_menu( menu ) );
        menu.callback = nullptr;
        CHECK( ui2::menu::should_use_ui2_menu( menu ) );

        // While a legacy popup owns the overlay, UI2 modals stay out.
        {
            cata_imgui::legacy_popup_scope legacy_scope;
            CHECK_FALSE( ui2::prompt::should_use_ui2_confirm() );
            CHECK_FALSE( ui2::menu::should_use_ui2_menu( menu ) );
        }
        CHECK( ui2::prompt::should_use_ui2_confirm() );
        CHECK( ui2::menu::should_use_ui2_menu( menu ) );
    }

    {
        ui2_test::cata_imgui_runtime_fixture runtime;
        REQUIRE( runtime.valid() );
        const override_option ui2_disabled( "IMGUI_PROTOTYPE", "false" );
        CHECK_FALSE( ui2::prompt::should_use_ui2_confirm() );
        CHECK_FALSE( ui2::menu::should_use_ui2_menu( menu ) );
    }
}

#endif // TILES
