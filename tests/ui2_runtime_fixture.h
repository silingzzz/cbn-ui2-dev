#pragma once
#ifndef CATA_SRC_TESTS_UI2_RUNTIME_FIXTURE_H
#define CATA_SRC_TESTS_UI2_RUNTIME_FIXTURE_H

#if defined( TILES )

#include <SDL3/SDL.h>
#include <imgui.h>

#include <string>

#include "cata_imgui.h"
#include "cata_imgui_ui2_shell.h"

namespace ui2_test
{

/// Real SDL window + software renderer + cata_imgui backend for tests that
/// drive cata_imgui::process_event() and real ImGui frames end to end. The
/// destructor tears the backend down and restores CBN_IMGUI before the SDL
/// objects disappear, so a failed assertion cannot leak state into later tests.
struct cata_imgui_runtime_fixture {
    SDL_Window *window = nullptr;
    SDL_Renderer *renderer = nullptr;
    std::string saved_env;
    bool had_env = false;
    bool init_attempted = false;
    bool valid_ = false;

    cata_imgui_runtime_fixture( int width = 800, int height = 600 ) {
        const char *old_env = SDL_getenv( "CBN_IMGUI" );
        had_env = old_env != nullptr;
        saved_env = had_env ? old_env : "";
        SDL_setenv_unsafe( "CBN_IMGUI", "1", 1 );
        cata_imgui::reset_prototype_explicit_for_test();
        window = SDL_CreateWindow( "cata_imgui_runtime_test", width, height, SDL_WINDOW_HIDDEN );
        if( window != nullptr ) {
            renderer = SDL_CreateRenderer( window, "software" );
        }
        if( renderer != nullptr ) {
            init_attempted = true;
            cata_imgui::init( window, renderer );
            valid_ = cata_imgui::initialized();
        }
    }

    ~cata_imgui_runtime_fixture() {
        if( init_attempted && cata_imgui::initialized() ) {
            ui2::shell::close_all();
            ui2::shell::reset_session();
            cata_imgui::shutdown();
        }
        cata_imgui::reset_prototype_explicit_for_test();
        if( had_env ) {
            SDL_setenv_unsafe( "CBN_IMGUI", saved_env.c_str(), 1 );
        } else {
            SDL_unsetenv_unsafe( "CBN_IMGUI" );
        }
        if( renderer != nullptr ) {
            SDL_DestroyRenderer( renderer );
        }
        if( window != nullptr ) {
            SDL_DestroyWindow( window );
        }
    }

    cata_imgui_runtime_fixture( const cata_imgui_runtime_fixture & ) = delete;
    auto operator=( const cata_imgui_runtime_fixture & ) -> cata_imgui_runtime_fixture & = delete;

    auto valid() const -> bool {
        return valid_ && window != nullptr && renderer != nullptr;
    }

    auto render() const -> void {
        if( renderer != nullptr ) {
            cata_imgui::render( renderer );
        }
    }
};

inline auto make_key_event( SDL_Window *window, Uint32 type, SDL_Keycode key,
                            SDL_Scancode scancode, bool repeat = false,
                            SDL_Keymod mod = SDL_KMOD_NONE ) -> SDL_Event
{
    SDL_Event event{};
    event.type = type;
    event.key.windowID = SDL_GetWindowID( window );
    event.key.key = key;
    event.key.scancode = scancode;
    event.key.repeat = repeat;
    event.key.mod = mod;
    return event;
}

inline auto make_mouse_motion( SDL_Window *window, float x, float y ) -> SDL_Event
{
    SDL_Event event{};
    event.type = SDL_EVENT_MOUSE_MOTION;
    event.motion.windowID = SDL_GetWindowID( window );
    event.motion.x = x;
    event.motion.y = y;
    return event;
}

inline auto make_mouse_button( SDL_Window *window, bool down, float x, float y,
                               Uint8 button = SDL_BUTTON_LEFT ) -> SDL_Event
{
    SDL_Event event{};
    event.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    event.button.windowID = SDL_GetWindowID( window );
    event.button.button = button;
    event.button.down = down;
    event.button.clicks = 1;
    event.button.x = x;
    event.button.y = y;
    return event;
}

} // namespace ui2_test

#endif // TILES
#endif // CATA_SRC_TESTS_UI2_RUNTIME_FIXTURE_H
