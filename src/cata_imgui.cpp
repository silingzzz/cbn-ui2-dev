#include "cata_imgui.h"
#include "cata_imgui_ui2.h"

#if defined( TILES )

#include <string>
#include <vector>
#include <cstdio>
#include <cstring>
#include <iterator>

#include <SDL3/SDL.h>
#include <imgui.h>
// ClearActiveID() is an internal-API call; there is no public equivalent for
// dropping widget focus, and losing focus is exactly what a closing overlay
// needs (see g_clear_text_focus).
#include <imgui_internal.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>

#include "cata_imgui_ui2_activate.h"
#include "cata_imgui_ui2_aim.h"
#include "cata_imgui_ui2_consume.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_character.h"
#include "cata_imgui_ui2_construction.h"
#include "cata_imgui_ui2_craft.h"
#include "cata_imgui_ui2_gear.h"
#include "cata_imgui_ui2_interaction.h"
#include "cata_imgui_ui2_messages.h"
#include "cata_imgui_ui2_missions.h"
#include "cata_imgui_ui2_overmap.h"
#include "cata_imgui_ui2_pickup.h"
#include "cata_imgui_ui2_prompt.h"
#include "cata_imgui_ui2_settings.h"
#include "cata_imgui_ui2_shell.h"
#include "cata_imgui_ui2_style.h"
#include "cata_imgui_ui2_trade.h"
#include "cata_imgui_ui2_vehicle.h"
#include "cata_imgui_ui2_world.h"
#include "cata_imgui_ui2_zone.h"
#include "avatar.h"
#include "calendar.h"
#include "debug.h"
#include "filesystem.h"
#include "fstream_utils.h"
#include "game.h"
#include "json.h"
#include "options.h"
#include "output.h"
#include "path_info.h"
#include "sdltiles.h"
#include "translations.h"

namespace
{

bool g_initialized = false;
bool g_open = false;
// World inspect is the only non-modal surface: the map remains clickable while
// the platform shell is visible. Every other panel keeps the old full-modal
// mouse gate.
bool g_mouse_passthrough = false;
// Set when the overlay stops showing so the host does one last repaint --
// otherwise the last presented frame keeps the window on screen forever.
bool g_redraw_pending = false;
// Which side owned each mouse button at press time. The release must follow the
// press: ImGui hit-tests the release against the item under the pointer, but a
// press the overlay took and a release it dropped (or the other way round) is
// what makes a click disappear. Indexed like SDL_BUTTON_*.
bool g_mouse_press_owned[8] = {};
// Set when the overlay closes while an ImGui widget still owns the keyboard.
// Cleared at the next frame, because ClearActiveID() must run inside a frame.
bool g_clear_text_focus = false;
// Scancode of a hidden-shell hotkey press already consumed at KEY_DOWN: its
// paired SDL text event (physical keyboards emit both) is swallowed too so
// `/` or `a` cannot leak into the panel that just opened. Cleared on KEY_UP.
int g_swallow_text_scancode = -1;
// Last pointer position already converted into the draw space (see
// pointer_to_draw_space()). Kept so the frame can re-assert it: the SDL3 backend
// appends a *raw window-space* position of its own when it believes no window is
// hovered (a DPI-virtualised or injected pointer), and that event is queued
// after the converted one, so it would win for the frame and hit-test a click at
// a position the frame was never drawn at.
ImVec2 g_draw_mouse = ImVec2( 0.0f, 0.0f );
bool g_has_draw_mouse = false;
// Same pointer in SDL window coordinates. render() re-converts this through the
// current window/draw size pair every frame, so shrinking the window cannot
// leave a previously converted position pointing at the old draw space.
ImVec2 g_window_mouse = ImVec2( 0.0f, 0.0f );
SDL_Window *g_window = nullptr;
SDL_Renderer *g_renderer = nullptr;
// Text input is enabled only while the game (or an ImGui text widget) actually
// wants text. SDL's global text-input mode activates the OS IME on Windows;
// keeping it on while a button-only ImGui overlay is focused makes the IME
// swallow letters. The reverse matters just as much: the game translates
// ordinary letters through SDL_EVENT_TEXT_INPUT (its KEY_DOWN path only knows
// named keys), so leaving text input stopped after the overlay closes kills
// every letter key on the map. Query SDL's live state directly because the
// ImGui SDL3 backend also calls SDL_StartTextInput/SDL_StopTextInput via its
// IME handler; a private cached bool drifts as soon as ImGui toggles it.
static void sync_text_input( bool want_text )
{
    if( g_window == nullptr ) {
        return;
    }
    const auto active = SDL_TextInputActive( g_window );
    if( want_text && !active ) {
        SDL_StartTextInput( g_window );
    } else if( !want_text && active ) {
        SDL_StopTextInput( g_window );
    }
}

// Legacy ncurses popups (query_popup) need the mouse and keyboard while they
// are running. The overlay yields for their lifetime and is restored after.
int g_legacy_popup_depth = 0;
bool g_legacy_restore_overlay = false;
// Blocking UI 2.0 modals (confirm/menu) own input and drawing at the event
// layer. The overlay is forced visible for their lifetime and restored after.
int g_modal_overlay_depth = 0;
bool g_modal_saved_open = false;
// Mouse buttons pressed while a blocking modal owns input. If the modal closes
// on the press, the paired release must be swallowed instead of reaching the
// lower UI2 panel or the world.
bool g_modal_mouse_down[8] = {};
bool g_modal_swallow_mouse_up[8] = {};
// After a legacy modal loop returns, the same key/mouse event that dismissed it
// is still in the queue. Skip one overlay input frame so Esc/Enter cannot fall
// through and close the shell that just came back.
int g_resume_guard_frames = 0;

// Diagnostic counters, enabled with CBN_IMGUI_TRACE (value = output file path,
// or "1" for ./imgui_trace.log). Purpose: separate "the event never arrived"
// from "toggle ran but no frame was ever drawn" without guessing.
struct trace_counters {
    unsigned long long events = 0;
    unsigned long long motion = 0;
    unsigned long long mouse_down = 0;
    unsigned long long mouse_up = 0;
    unsigned long long wheel = 0;
    unsigned long long f10_keydown = 0;
    unsigned long long toggles = 0;
    unsigned long long process_calls = 0;
    unsigned long long frames = 0;
    unsigned long long renders = 0;
    unsigned long long presents = 0;
    unsigned long long btn_clicks = 0;
    unsigned long long btn_hover = 0;
    // ImGui-side input transitions seen this window: a press that a widget took
    // (ActiveId changed while the left button clicked), the click/release
    // frames, and the hovered/active ids of the last drawn frame. Together they
    // tell "no widget received the press" from "a widget was active but the
    // release never completed it".
    unsigned long long mouse_clicks = 0;
    unsigned long long mouse_releases = 0;
    unsigned int hovered_id = 0;
    unsigned int active_id = 0;
    // Mouse inputs actually delivered to the game, by kind: 0 move, 1 click, 2 wheel, 3 key down.
    unsigned long long game_mouse[4] = {};
    // KEYDOWN events captured by the overlay in this window.
    unsigned long long key_ui = 0;
    // World-side facts, sampled only while tracing. `world_actions` counts calls
    // that reached the action-resolution point of game::handle_action();
    // `synth_clicks` counts the wake click injected at the delivery boundary
    // (also folded into game_mouse[1], so gclick tells the whole story).
    unsigned long long world_actions = 0;
    unsigned long long synth_clicks = 0;
    char last_action[64] = {};
    // Frames to snapshot right after the overlay closes, so the "1st/2nd frame
    // after close" key frames land in the log without guessing timestamps.
    int post_close_frames = 0;
    Uint64 last_frame_tick = 0;
    Uint64 frame_gap_max_ms = 0;
    unsigned long long frame_gap_n = 0;
    Uint64 lag_sum_ms = 0;
    unsigned long long lag_n = 0;
    Uint64 pending_event_tick = 0;
    bool has_pending_event = false;
    Uint64 last_log = 0;
};

trace_counters g_trace;
// Last observed window pixel size, for DPI diagnostics.
static int g_dpi_win_w = 0;
static int g_dpi_win_h = 0;

auto trace_on() -> bool
{
    static const bool enabled = SDL_getenv( "CBN_IMGUI_TRACE" ) != nullptr;
    return enabled;
}

// World state as seen by the game loop, not by ImGui. Reading it only under the
// trace switch keeps the default path free of extra game-state queries.
struct world_sample {
    bool valid = false;
    int x = 0;
    int y = 0;
    int z = 0;
    long long turn = 0;
    int moves = 0;
};

auto sample_world() -> world_sample
{
    world_sample s;
    if( g == nullptr ) {
        return s;
    }
    const avatar &you = get_avatar();
    const auto pos = you.bub_pos();
    s.valid = true;
    s.x = pos.x();
    s.y = pos.y();
    s.z = pos.z();
    s.turn = to_turn<long long>( calendar::turn );
    s.moves = you.get_moves();
    return s;
}

auto trace_file_path() -> const char *
{
    const char *const trace_path = SDL_getenv( "CBN_IMGUI_TRACE" );
    return ( trace_path != nullptr && trace_path[0] != '\0' &&
             std::string( trace_path ) != "1" ) ? trace_path : "imgui_trace.log";
}

void trace_event( const SDL_Event &ev )
{
    if( !trace_on() ) {
        return;
    }
    ++g_trace.events;
    switch( ev.type ) {
        case SDL_EVENT_MOUSE_MOTION:
            ++g_trace.motion;
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            ++g_trace.mouse_down;
            break;
        case SDL_EVENT_MOUSE_BUTTON_UP:
            ++g_trace.mouse_up;
            break;
        case SDL_EVENT_MOUSE_WHEEL:
            ++g_trace.wheel;
            break;
        case SDL_EVENT_KEY_DOWN:
            if( ev.key.key == SDLK_F10 && !ev.key.repeat ) {
                ++g_trace.f10_keydown;
            }
            break;
        default:
            break;
    }
    g_trace.pending_event_tick = SDL_GetTicks();
    g_trace.has_pending_event = true;
}

void trace_frame()
{
    if( !trace_on() ) {
        return;
    }
    ++g_trace.frames;
    const Uint64 now = SDL_GetTicks();
    if( g_trace.last_frame_tick != 0 ) {
        const Uint64 gap = now - g_trace.last_frame_tick;
        if( gap > g_trace.frame_gap_max_ms ) {
            g_trace.frame_gap_max_ms = gap;
        }
        ++g_trace.frame_gap_n;
    }
    g_trace.last_frame_tick = now;
    if( g_trace.post_close_frames > 0 ) {
        // Key frames requested by the acceptance script: the first and second
        // frame after the overlay closes, before any later input can move the
        // avatar again.
        const char *const tag = g_trace.post_close_frames == 1 ? "after_close_2" : "after_close_1";
        --g_trace.post_close_frames;
        cata_imgui::trace_world_state( tag );
    }
}

void trace_maybe_log()
{
    if( !trace_on() ) {
        return;
    }
    const Uint64 now = SDL_GetTicks();
    if( g_trace.has_pending_event ) {
        g_trace.lag_sum_ms += now - g_trace.pending_event_tick;
        ++g_trace.lag_n;
        g_trace.has_pending_event = false;
    }
    if( g_trace.last_log == 0 ) {
        g_trace.last_log = now;
        return;
    }
    if( now - g_trace.last_log < 1000 ) {
        return;
    }
    g_trace.last_log = now;
    const double lag = g_trace.lag_n > 0 ?
                       static_cast<double>( g_trace.lag_sum_ms ) / static_cast<double>( g_trace.lag_n ) : 0.0;
    float mx = -1.0f;
    float my = -1.0f;
    int want_mouse = -1;
    int want_kb = -1;
    if( ImGui::GetCurrentContext() != nullptr ) {
        const ImGuiIO &io = ImGui::GetIO();
        mx = io.MousePos.x;
        my = io.MousePos.y;
        want_mouse = io.WantCaptureMouse ? 1 : 0;
        want_kb = io.WantCaptureKeyboard ? 1 : 0;
    }
    // DebugLog() is buffered until shutdown, so trace goes to its own flushed file.
    const char *const path = trace_file_path();
    const world_sample world = sample_world();
    if( FILE *const f = std::fopen( path, "a" ) ) {
        std::fprintf( f,
                      "IMGUI_TRACE t=%llu ev=%llu mot=%llu down=%llu up=%llu wheel=%llu f10=%llu tog=%llu proc=%llu "
                      "frames=%llu rend=%llu pres=%llu btn=%llu hover=%llu clk=%llu rel=%llu active=%08X hoverid=%08X "
                      "gapMax=%llu gapN=%llu lagMs=%.1f "
                      "open=%d mouse=(%.0f,%.0f) wantMouse=%d wantKb=%d pxW=%d pxH=%d gmove=%llu gclick=%llu gwheel=%llu gkey=%llu kui=%llu "
                      "bub=(%d,%d,%d) turn=%lld moves=%d wact=%llu lastact=%s synth=%llu\n",
                      static_cast<unsigned long long>( now ), g_trace.events, g_trace.motion, g_trace.mouse_down,
                      g_trace.mouse_up, g_trace.wheel, g_trace.f10_keydown, g_trace.toggles, g_trace.process_calls,
                      g_trace.frames, g_trace.renders, g_trace.presents, g_trace.btn_clicks, g_trace.btn_hover,
                      g_trace.mouse_clicks, g_trace.mouse_releases, g_trace.active_id, g_trace.hovered_id,
                      static_cast<unsigned long long>( g_trace.frame_gap_max_ms ), g_trace.frame_gap_n, lag,
                      g_open ? 1 : 0, mx, my, want_mouse, want_kb, g_dpi_win_w, g_dpi_win_h,
                      g_trace.game_mouse[0], g_trace.game_mouse[1], g_trace.game_mouse[2],
                      g_trace.game_mouse[3], g_trace.key_ui,
                      world.valid ? world.x : -1, world.valid ? world.y : -1, world.valid ? world.z : -1,
                      world.valid ? world.turn : -1, world.valid ? world.moves : -1,
                      g_trace.world_actions,
                      g_trace.last_action[0] != '\0' ? g_trace.last_action : "-", g_trace.synth_clicks );
        std::fclose( f );
    }
    g_trace.game_mouse[0] = g_trace.game_mouse[1] = g_trace.game_mouse[2] = 0;
    g_trace.game_mouse[3] = 0;
    g_trace.key_ui = 0;
    g_trace.events = g_trace.motion = g_trace.mouse_down = g_trace.mouse_up = 0;
    g_trace.wheel = g_trace.f10_keydown = g_trace.toggles = g_trace.process_calls = 0;
    g_trace.frames = g_trace.renders = g_trace.presents = 0;
    g_trace.btn_clicks = g_trace.btn_hover = 0;
    g_trace.mouse_clicks = g_trace.mouse_releases = 0;
    g_trace.frame_gap_max_ms = 0;
    g_trace.frame_gap_n = 0;
    g_trace.lag_sum_ms = 0;
    g_trace.lag_n = 0;
}

// Per-key line, written immediately. The aggregate IMGUI_TRACE snapshot only
// proves that *some* key reached the overlay; this one names the key and the
// route it took, which is what separates "never arrived" from "arrived but was
// swallowed by the wrong layer".
void trace_key( const SDL_Event &ev, const char *route )
{
    if( !trace_on() ) {
        return;
    }
    const char *const path = trace_file_path();
    const char *const name = SDL_GetKeyName( ev.key.key );
    const world_sample world = sample_world();
    if( FILE *const f = std::fopen( path, "a" ) ) {
        std::fprintf( f,
                      "IMGUI_KEY t=%llu key=%s sym=%d sc=%d rep=%d mod=%d open=%d aim=%d text=%d popup=%d route=%s "
                      "bub=(%d,%d,%d) turn=%lld moves=%d wact=%llu lastact=%s synth=%llu\n",
                      static_cast<unsigned long long>( SDL_GetTicks() ), name != nullptr ? name : "?",
                      static_cast<int>( ev.key.key ), static_cast<int>( ev.key.scancode ),
                      ev.key.repeat ? 1 : 0, static_cast<int>( ev.key.mod ), g_open ? 1 : 0,
                      ui2::aim::is_open() ? 1 : 0, ImGui::GetIO().WantTextInput ? 1 : 0,
                      ImGui::IsPopupOpen( "", ImGuiPopupFlags_AnyPopupId |
                                          ImGuiPopupFlags_AnyPopupLevel ) ? 1 : 0, route,
                      world.valid ? world.x : -1, world.valid ? world.y : -1, world.valid ? world.z : -1,
                      world.valid ? world.turn : -1, world.valid ? world.moves : -1,
                      g_trace.world_actions,
                      g_trace.last_action[0] != '\0' ? g_trace.last_action : "-", g_trace.synth_clicks );
        std::fclose( f );
    }
}

// Keyboard ownership, indexed by SDL scancode. Latching the owner at KEYDOWN is
// what keeps DOWN/UP consistent: re-querying WantCaptureKeyboard on release
// would misroute a key when focus or the overlay state changed while it was
// held.
enum key_owner : int8_t {
    KEY_OWNER_NONE = 0,
    KEY_OWNER_IMGUI = 1,
    KEY_OWNER_GAME = 2,
};
static int8_t key_owner_table[SDL_SCANCODE_COUNT] = {};

// Physical state is tracked for every SDL key event, including while the
// overlay is hidden behind a legacy popup. That lets a key that dismisses a
// layer be held until its KEY_UP: its repeats must not reach a panel, the
// shell, or the world after the layer it closed has gone.
cata_imgui::key_repeat_guard g_key_repeat_guard;

auto key_slot( int sc ) -> size_t
{
    return ( sc >= 0 && sc < SDL_SCANCODE_COUNT ) ? static_cast<size_t>( sc ) : 0;
}

auto key_needs_repeat_guard( int sdl_key ) -> bool
{
    // Boundary keys can close a layer or submit a deferred action. Their
    // repeats after that close used to leak to the next layer (Esc) or the
    // world (Enter). Other keys (arrows, text, Backspace) keep normal repeat.
    return sdl_key == SDLK_ESCAPE || sdl_key == SDLK_RETURN ||
           sdl_key == SDLK_KP_ENTER || sdl_key == SDLK_F1;
}

void arm_repeat_guard_for_scancode( int sc )
{
    g_key_repeat_guard.arm( sc );
}

void arm_repeat_guard_for_held_keys()
{
    g_key_repeat_guard.arm_held();
}

void clear_key_owners_preserving_presses()
{
    for( int8_t &owner : key_owner_table ) {
        owner = KEY_OWNER_NONE;
    }
    // A press whose release never arrives (focus loss) must not keep the next
    // click latched to the old owner.
    for( bool &owned : g_mouse_press_owned ) {
        owned = false;
    }
}

auto load_cjk_font() -> void
{
    // Prototype font source order: explicit override, game fonts, CJK fallback
    // shipped in data/font (unifont covers CJK).
    std::vector<std::string> candidates;
    if( const char *override_font = SDL_getenv( "CBN_IMGUI_FONT" ) ) {
        candidates.emplace_back( override_font );
    }
    candidates.emplace_back( PATH_INFO::user_fontdir() + "ZhenKai_GBK-Regular.ttf" );
    candidates.emplace_back( PATH_INFO::fontdir() + "ZhenKai_GBK-Regular.ttf" );
    candidates.emplace_back( PATH_INFO::fontdir() + "unifont.ttf" );
    candidates.emplace_back( PATH_INFO::fontdir() + "Terminus.ttf" );

    ImGuiIO &io = ImGui::GetIO();
    for( const std::string &path : candidates ) {
        if( !file_exist( path ) ) {
            continue;
        }
        ImFontConfig cfg;
        cfg.MergeMode = false;
        if( io.Fonts->AddFontFromFileTTF( path.c_str(), 18.0f, &cfg,
                                          io.Fonts->GetGlyphRangesChineseSimplifiedCommon() ) != nullptr ) {
            DebugLog( DL::Info, DC::Main ) << "ImGui prototype: font loaded from " << path;
            return;
        }
    }
    DebugLog( DL::Warn, DC::Main ) << "ImGui prototype: no CJK font found, using built-in font";
}

/// Size the ImGui frame is drawn in: the renderer's logical presentation size
/// when one is set (SCALING_FACTOR > 1 stretches the terminal into it), else the
/// render output size. render() writes this into io.DisplaySize and the pointer
/// conversion scales by this same size, so drawing and hit-testing share one
/// space instead of two independently queried ones.
struct draw_size {
    float w = 0.0f;
    float h = 0.0f;
};

auto current_draw_size( SDL_Renderer *renderer ) -> draw_size
{
    if( renderer == nullptr ) {
        return {};
    }
    int w = 0;
    int h = 0;
    SDL_RendererLogicalPresentation mode = SDL_LOGICAL_PRESENTATION_DISABLED;
    if( SDL_GetRenderLogicalPresentation( renderer, &w, &h, &mode ) && w > 0 && h > 0 ) {
        return { static_cast<float>( w ), static_cast<float>( h ) };
    }
    if( SDL_GetRenderOutputSize( renderer, &w, &h ) && w > 0 && h > 0 ) {
        return { static_cast<float>( w ), static_cast<float>( h ) };
    }
    return {};
}

/// Self-managed focus-ring panels (Messages, Missions, Character) dispatch
/// Tab/Shift+Tab, Enter/Space and Escape through their own key catalogs. While
/// one of them is showing only its main window, ImGui's built-in nav must not
/// steal Tab onto its InputText or swallow the panel's Space/Escape. As soon as
/// the panel opens a confirmation or F1 key-table modal, or any native-nav
/// panel/overlay (AIM/Trade/Gear/Pickup/Settings) owns the screen, native nav
/// comes back on.
auto native_keyboard_nav_allowed() -> bool
{
    if( ui2::prompt::is_modal_active() ) {
        return false;
    }
    if( ui2::omap::is_active() ) {
        return ui2::omap::native_nav_allowed();
    }
    if( ui2::settings::is_open() ) {
        return true;
    }
    const bool self_managed_open = ui2::messages::is_open() ||
                                   ui2::missions::is_open() ||
                                   ui2::character::is_open() ||
                                   ui2::construction::is_open() ||
                                   ui2::activate::is_open() ||
                                   ui2::consume::is_open() ||
                                   ui2::read::is_open();
    if( !self_managed_open ) {
        return true;
    }
    if( ui2::consume::is_open() && !ui2::consume::native_nav_allowed() ) {
        return false;
    }
    if( ui2::read::is_open() && !ui2::read::native_nav_allowed() ) {
        return false;
    }
    if( ui2::messages::is_open() && !ui2::messages::native_nav_allowed() ) {
        return false;
    }
    if( ui2::missions::is_open() && !ui2::missions::native_nav_allowed() ) {
        return false;
    }
    if( ui2::character::is_open() && !ui2::character::native_nav_allowed() ) {
        return false;
    }
    if( ui2::construction::is_open() && !ui2::construction::native_nav_allowed() ) {
        return false;
    }
    if( ui2::activate::is_open() && !ui2::activate::native_nav_allowed() ) {
        return false;
    }
    return true;
}

// Geometry-based hit test used only in the non-modal world-inspect mode. It
// deliberately does not use io.WantCaptureMouse: that flag describes the last
// frame, and a one-frame lag is exactly what leaked mouse motion into the
// legacy Mouse View before. Window rectangles are stable enough for routing an
// SDL event before the next NewFrame.
auto pointer_over_interactive_window( const ImVec2 &mouse ) -> bool;

auto pointer_over_interactive_window() -> bool
{
    return pointer_over_interactive_window( ImGui::GetIO().MousePos );
}

auto pointer_over_interactive_window( const ImVec2 &mouse ) -> bool
{
    if( GImGui == nullptr ) {
        return true;
    }
    if( ui2::consume::is_open() || ui2::read::is_open() ) {
        // The E/R panels are modal while open: every click and wheel belongs
        // to the panel, never to the world under it.
        return true;
    }
    ImGuiContext &g = *GImGui;
    if( ui2::world::is_open() && ui2::world::mouse_over_panel( mouse.x, mouse.y ) ) {
        // The world panel is a normal ImGui window, but it is intentionally not
        // the active window while the map is being inspected. Use the stable
        // panel rectangle instead of relying on ImGui's active-window stack.
        return true;
    }
    if( g.MovingWindow != nullptr && g.MovingWindow->Active && !g.MovingWindow->Hidden ) {
        return true;
    }
    if( g.ActiveId != 0 ) {
        return true;
    }
    if( ImGui::IsPopupOpen( "", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel ) ) {
        return true;
    }
    for( ImGuiWindow *window : g.Windows ) {
        if( window == nullptr || !window->WasActive || window->Hidden ) {
            continue;
        }
        // Hover cards and tooltips are intentionally pass-through. Check the
        // single mouse-input disable bit, not the combined ImGuiWindowFlags_NoInputs
        // mask: that mask also includes NoNavInputs, which every self-managed UI2
        // panel sets to keep ImGui's native Tab/arrow nav out of its own focus
        // ring. Testing the combined mask silently skipped those panels here, so
        // clicks on them were reported as map clicks and leaked to the world.
        if( ( window->Flags & ImGuiWindowFlags_NoMouseInputs ) != 0 ) {
            continue;
        }
        if( window->Rect().Contains( mouse ) ) {
            return true;
        }
    }
    return false;
}

} // namespace

namespace cata_imgui
{

auto key_repeat_guard::on_down( int scancode ) -> bool
{
    const size_t slot = static_cast<size_t>( scancode ) < slot_count ?
                        static_cast<size_t>( scancode ) : 0;
    held[slot] = true;
    return armed[slot];
}

auto key_repeat_guard::on_up( int scancode ) -> bool
{
    const size_t slot = static_cast<size_t>( scancode ) < slot_count ?
                        static_cast<size_t>( scancode ) : 0;
    held[slot] = false;
    if( armed[slot] ) {
        armed[slot] = false;
        return true;
    }
    return false;
}

void key_repeat_guard::arm( int scancode )
{
    if( scancode >= 0 && static_cast<size_t>( scancode ) < slot_count ) {
        armed[static_cast<size_t>( scancode )] = true;
    }
}

void key_repeat_guard::arm_held()
{
    for( size_t slot = 0; slot < slot_count; ++slot ) {
        if( held[slot] ) {
            armed[slot] = true;
        }
    }
}

void key_repeat_guard::clear()
{
    held.fill( false );
    armed.fill( false );
}

namespace
{

// "The player changed IMGUI_PROTOTYPE" is a separate fact from the stored
// value: catacurses::init_interface() saves options.json with every default on
// each start, so a stored `false` cannot be told apart from the default it was
// written with. The marker below is the only place a player's choice survives,
// and it is never shown as an option of its own (the UI stays binary).
constexpr const char *explicit_marker_key = "imgui_prototype_explicit";
bool g_explicit_loaded = false;
bool g_explicit = false;

auto load_explicit_marker() -> void
{
    if( g_explicit_loaded ) {
        return;
    }
    g_explicit_loaded = true;
    read_from_file_json( PATH_INFO::ui2_prefs(), []( JsonIn & jsin ) {
        const auto jsobj = jsin.get_object();
        g_explicit = jsobj.get_bool( explicit_marker_key, false );
    }, true );
}

} // namespace

auto prototype_enabled( bool env_hook, bool option_value, bool option_explicit ) -> bool
{
    // An explicit choice outranks the environment hook; otherwise the hook is
    // the developer/CI override it always was, and the shipped default applies
    // when the variable is absent.
    return option_explicit ? option_value : env_hook || option_value;
}

auto prototype_explicitly_set() -> bool
{
    load_explicit_marker();
    return g_explicit;
}

void mark_prototype_explicit( bool persist )
{
    load_explicit_marker();
    g_explicit = true;
    if( !persist ) {
        return;
    }
    write_to_file( PATH_INFO::ui2_prefs(), []( std::ostream & fout ) {
        JsonOut jout( fout, true );
        jout.start_object();
        jout.member( explicit_marker_key, true );
        jout.end_object();
    }, "UI 2.0 settings" );
}

void reset_prototype_explicit_for_test()
{
    g_explicit_loaded = false;
    g_explicit = false;
}

auto pointer_to_draw_space( float window_x, float window_y, float window_w, float window_h,
                            float draw_w, float draw_h ) -> pointer_pos
{
    if( window_w <= 0.0f || window_h <= 0.0f || draw_w <= 0.0f || draw_h <= 0.0f ) {
        return { window_x, window_y };
    }
    return { window_x * ( draw_w / window_w ), window_y * ( draw_h / window_h ) };
}

auto draw_mouse_must_override_backend( bool has_draw_mouse ) -> bool
{
    return has_draw_mouse;
}

auto pointer_to_window_space( float draw_x, float draw_y, float window_w, float window_h,
                              float draw_w, float draw_h ) -> pointer_pos
{
    if( window_w <= 0.0f || window_h <= 0.0f || draw_w <= 0.0f || draw_h <= 0.0f ) {
        return { draw_x, draw_y };
    }
    return { draw_x * ( window_w / draw_w ), draw_y * ( window_h / draw_h ) };
}

auto initialized() -> bool
{
    return g_initialized;
}

auto is_open() -> bool
{
    return g_open;
}

void toggle()
{
    g_open = !g_open;
    if( trace_on() ) {
        ++g_trace.toggles;
        if( g_open ) {
            g_trace.post_close_frames = 0;
            trace_world_state( "panel_open" );
        } else {
            // Snapshot the next two frames so the log has the exact world state
            // right after the panel closes, before the next key can move it.
            g_trace.post_close_frames = 2;
            trace_world_state( "panel_close" );
        }
    }
    if( g_open ) {
        // A bare shell bar does not own the keyboard, so ordinary letters must
        // keep flowing to the world through SDL text input; only an open panel
        // (or a focused text widget / pickup rows) turns it off. Use the same
        // predicate as render() instead of re-deriving it from g_open here.
        sync_text_input( want_text_input() );
        ui2::shell::set_shell_bar_visible( true );
        g_mouse_passthrough = ui2::world::is_open();
    } else {
        // Clear world/shell popups and E/R modal panels before recomputing text-input
        // ownership, so both the F10 key and the topbar "隐藏 (F10)" button leave a
        // clean state.
        ui2::consume::on_overlay_hidden();
        ui2::read::on_overlay_hidden();
        ui2::world::on_overlay_hidden();
        ui2::shell::on_overlay_hidden();
        // The map is visible again and its game loop needs SDL text input for
        // ordinary letters; the overlay had switched it off on the way in.
        sync_text_input( want_text_input() );
        g_redraw_pending = true;
        g_mouse_passthrough = false;
        for( bool &owned : g_mouse_press_owned ) {
            owned = false;
        }
        // A focused text widget would otherwise keep eating keystrokes after the
        // overlay is gone; the input manager has no other way to drop that focus.
        g_clear_text_focus = true;
        // Keys pressed while the overlay was open must not keep it as their owner.
        // The same physical keys stay guarded until KEY_UP so their repeats cannot
        // fall through to the world or reopen another layer.
        arm_repeat_guard_for_held_keys();
        clear_key_owners_preserving_presses();
    }
}

void init( SDL_Window *window, SDL_Renderer *renderer )
{
    if( g_initialized || window == nullptr || renderer == nullptr ) {
        return;
    }
    // CBN_IMGUI is the developer/CI hook: it forces the overlay on machines
    // that never made a choice, which is what tools/run-world-trace.ps1 relies
    // on. A player who changed IMGUI_PROTOTYPE (settings overlay or native
    // Options -> graphics) owns the decision from then on, so the hook no
    // longer overrides the stored value.
    const bool enabled_by_env = SDL_getenv( "CBN_IMGUI" ) != nullptr;
    if( !prototype_enabled( enabled_by_env, get_option<bool>( "IMGUI_PROTOTYPE" ),
                            prototype_explicitly_set() ) ) {
        return;
    }
    // Turning the option off mid-session never reaches this function: init() is
    // only called from sdl_setup(), before the game loop. The settings overlay
    // therefore promises "next start" rather than pretending to switch the live
    // context off (see ui2::settings::set_ui2_enabled).

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    // Native ImGui keyboard navigation stays on by default: AIM, Trade, Gear,
    // Settings, Pickup and every F1 key table rely on Tab/Enter/Space over real
    // ImGui widgets. Only the self-managed focus-ring panels suppress it for
    // their main window in render(), and re-enable it as soon as their modal /
    // key-table layer opens.
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    // The project palette must win over the framework default, so apply it last.
    ImGui::StyleColorsDark();
    ::ui2::style::apply();
    ::ui2::style::apply_font_scale_from_options();

    // Font atlas must exist before the renderer backend builds its texture.
    load_cjk_font();

    if( !ImGui_ImplSDL3_InitForSDLRenderer( window, renderer ) ) {
        DebugLog( DL::Error, DC::Main ) << "ImGui prototype: SDL3 backend init failed";
        ImGui::DestroyContext();
        return;
    }
    if( !ImGui_ImplSDLRenderer3_Init( renderer ) ) {
        DebugLog( DL::Error, DC::Main ) << "ImGui prototype: SDLRenderer3 backend init failed";
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
        return;
    }

    g_window = window;
    g_renderer = renderer;
    g_initialized = true;
    // init() only runs after prototype_enabled() accepted IMGUI_PROTOTYPE or
    // CBN_IMGUI, so whichever switch enabled the overlay starts it visible.
    g_open = true;
    sync_text_input( want_text_input() );
    DebugLog( DL::Info, DC::Main ) << "ImGui prototype: initialized";
}

void refresh_ui2_font_scale()
{
    if( !g_initialized ) {
        return;
    }
    ::ui2::style::apply_font_scale_from_options();
}

void shutdown()
{
    if( !g_initialized ) {
        return;
    }
    if( trace_on() ) {
        // Proof that the teardown actually ran on the normal quit path; written
        // and flushed immediately because the process is about to exit.
        const char *const trace_path = SDL_getenv( "CBN_IMGUI_TRACE" );
        const char *const path = ( trace_path != nullptr && trace_path[0] != '\0' &&
                                   std::string( trace_path ) != "1" ) ? trace_path : "imgui_trace.log";
        if( FILE *const f = std::fopen( path, "a" ) ) {
            std::fprintf( f, "IMGUI_SHUTDOWN renderer_backend=%d platform_backend=%d\n", 1, 1 );
            std::fclose( f );
        }
    }
    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    g_initialized = false;
    g_open = false;
    g_swallow_text_scancode = -1;
    g_mouse_passthrough = false;
    g_has_draw_mouse = false;
    g_window_mouse = ImVec2( 0.0f, 0.0f );
    g_legacy_popup_depth = 0;
    g_legacy_restore_overlay = false;
    g_modal_overlay_depth = 0;
    g_modal_saved_open = false;
    for( bool &owned : g_mouse_press_owned ) {
        owned = false;
    }
    for( bool &down : g_modal_mouse_down ) {
        down = false;
    }
    for( bool &swallow : g_modal_swallow_mouse_up ) {
        swallow = false;
    }
    g_key_repeat_guard.clear();
}

auto process_event( const SDL_Event &event ) -> bool
{
    if( !g_initialized ) {
        return false;
    }

    trace_event( event );
    if( trace_on() ) {
        ++g_trace.process_calls;
    }

    const bool key_down = event.type == SDL_EVENT_KEY_DOWN;
    const bool key_up = event.type == SDL_EVENT_KEY_UP;
    bool guarded_key_down = false;
    bool guarded_key_up = false;
    if( key_down || key_up ) {
        if( key_down ) {
            // A guarded repeat/duplicate press is consumed below *after* the
            // backend has still seen the event; the backend key state must not
            // be skipped or a later independent press would look stuck down.
            guarded_key_down = g_key_repeat_guard.on_down( event.key.scancode );
        } else {
            // Feeds ImGui below too: swallowing the release only protects the
            // game world, it must never leave ImGui's internal key latched.
            guarded_key_up = g_key_repeat_guard.on_up( event.key.scancode );
        }
    }
    if( event.type == SDL_EVENT_WINDOW_FOCUS_LOST ) {
        // Focus loss has no matching KEY_UP; drop both the held/repeat state
        // and the routed ownership so the next independent press is fresh.
        g_key_repeat_guard.clear();
        g_swallow_text_scancode = -1;
        clear_key_owners_preserving_presses();
    }

    const bool modal_active = ui2::prompt::is_modal_active();
    if( modal_active ) {
        const auto pass_to_modal = [&]() {
            if( guarded_key_down ) {
                trace_key( event, event.key.repeat ? "repeat_guard" : "key_guard" );
                return true;
            }
            if( guarded_key_up ) {
                key_owner_table[key_slot( event.key.scancode )] = KEY_OWNER_NONE;
                trace_key( event, "repeat_guard_release" );
                return true;
            }
            ui2::prompt::handle_sdl_event( event );
            return true;
        };
        switch( event.type ) {
            case SDL_EVENT_KEY_DOWN:
            case SDL_EVENT_KEY_UP:
            case SDL_EVENT_TEXT_INPUT:
            case SDL_EVENT_TEXT_EDITING:
                // Keys and text never reach the ImGui backend or the lower
                // UI2 panels while a blocking modal owns input.
                return pass_to_modal();
            default:
                break;
        }
    }

    // A release paired with a press the modal consumed must not become an
    // orphan release/click on the lower panel or the world once the modal is
    // gone. A fresh press clears any stale pending swallow.
    if( !modal_active && ( event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
                           event.type == SDL_EVENT_MOUSE_BUTTON_UP ) ) {
        const size_t btn = event.button.button < 8 ? event.button.button : 0;
        if( event.type == SDL_EVENT_MOUSE_BUTTON_UP && g_modal_swallow_mouse_up[btn] ) {
            g_modal_swallow_mouse_up[btn] = false;
            return true;
        }
        if( event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ) {
            g_modal_swallow_mouse_up[btn] = false;
        }
    }

    // Mouse coordinates arrive in *window* space, while ImGui draws in the
    // renderer's draw space (io.DisplaySize, see render()). They differ under
    // SCALING_FACTOR logical presentation and under a non-100% display scale,
    // so convert through the one size pair both sides use.
    //
    // Do NOT go back to SDL_RenderCoordinatesFromWindow here: it reads the
    // renderer's *current* viewport, render scale and logical rect at event
    // time, i.e. outside the frame, when the game may still have a terminal
    // window's viewport/scale set. Any leftover state there adds a constant
    // term to every Y, which is exactly the "clicked row is a dozen pixels away
    // from the drawn row" failure this conversion has to make impossible.
    SDL_Event converted{};
    const SDL_Event *to_feed = &event;
    ImVec2 event_mouse = ImGui::GetIO().MousePos;
    const bool is_mouse = event.type == SDL_EVENT_MOUSE_MOTION ||
                          event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
                          event.type == SDL_EVENT_MOUSE_BUTTON_UP ||
                          event.type == SDL_EVENT_MOUSE_WHEEL;
    int window_w = 0;
    int window_h = 0;
    const draw_size draw = is_mouse ? current_draw_size( g_renderer ) : draw_size{};
    if( is_mouse ) {
        SDL_GetWindowSize( g_window, &window_w, &window_h );
    }
    if( is_mouse && window_w > 0 && window_h > 0 && draw.w > 0.0f && draw.h > 0.0f ) {
        float wx = 0.0f;
        float wy = 0.0f;
        if( event.type == SDL_EVENT_MOUSE_WHEEL ) {
            wx = event.wheel.mouse_x;
            wy = event.wheel.mouse_y;
        } else if( event.type == SDL_EVENT_MOUSE_MOTION ) {
            wx = event.motion.x;
            wy = event.motion.y;
        } else {
            wx = event.button.x;
            wy = event.button.y;
        }
        const pointer_pos hit = pointer_to_draw_space(
                                    wx, wy, static_cast<float>( window_w ),
                                    static_cast<float>( window_h ), draw.w, draw.h );
        // Record the draw size for diagnostics: a frame drawn at a different
        // size than the window it is hit-tested in is the only way this
        // conversion can move a pointer at all.
        g_dpi_win_w = static_cast<int>( draw.w );
        g_dpi_win_h = static_cast<int>( draw.h );
        g_window_mouse = ImVec2( wx, wy );
        converted = event;
        if( event.type == SDL_EVENT_MOUSE_WHEEL ) {
            converted.wheel.mouse_x = hit.x;
            converted.wheel.mouse_y = hit.y;
        } else if( event.type == SDL_EVENT_MOUSE_MOTION ) {
            converted.motion.x = hit.x;
            converted.motion.y = hit.y;
        } else {
            converted.button.x = hit.x;
            converted.button.y = hit.y;
        }
        to_feed = &converted;
        event_mouse = ImVec2( hit.x, hit.y );
        g_draw_mouse = event_mouse;
        g_has_draw_mouse = true;
    }

    if( is_mouse ) {
        if( to_feed->type == SDL_EVENT_MOUSE_MOTION ) {
            event_mouse = ImVec2( to_feed->motion.x, to_feed->motion.y );
        } else if( to_feed->type == SDL_EVENT_MOUSE_WHEEL ) {
            event_mouse = ImVec2( to_feed->wheel.mouse_x, to_feed->wheel.mouse_y );
        } else {
            event_mouse = ImVec2( to_feed->button.x, to_feed->button.y );
        }
    }
    if( modal_active && is_mouse ) {
        if( event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
            event.type == SDL_EVENT_MOUSE_BUTTON_UP ) {
            const size_t btn = event.button.button < 8 ? event.button.button : 0;
            if( event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ) {
                g_modal_mouse_down[btn] = true;
            } else {
                g_modal_mouse_down[btn] = false;
            }
        }
        // Pass the converted draw-space event straight to the modal. ImGui
        // never sees this press/motion, so no lower widget can react to it.
        ui2::prompt::handle_sdl_event( *to_feed );
        return true;
    }
    if( is_mouse && ( event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
                      event.type == SDL_EVENT_MOUSE_BUTTON_UP ) ) {
        // Some injection paths (and fast synthetic clicks) deliver the button
        // without a preceding motion event. ImGui hit-tests with io.MousePos,
        // which would otherwise still point at the previous frame's location.
        // Queue the position before the button so the backend sees both in order.
        ImGui::GetIO().AddMousePosEvent( event_mouse.x, event_mouse.y );
        ImGui::GetIO().MousePos = event_mouse;
        // Hand the left button to the AIM list as raw draw-space events. The
        // list resolves them against its per-frame hit table, so a down+up that
        // both land between two overlay frames still produces a press and a
        // release even though ImGui's MouseClicked/Released would both be false.
        if( event.button.button == SDL_BUTTON_LEFT && !ui2::prompt::is_modal_active() ) {
            const bool down = event.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
            if( ui2::aim::is_open() ) {
                ui2::aim::queue_mouse_button( down, event_mouse.x, event_mouse.y );
            }
            if( ui2::consume::is_open() ) {
                ui2::consume::queue_mouse_button( down, event_mouse.x, event_mouse.y );
            }
            if( ui2::read::is_open() ) {
                ui2::read::queue_mouse_button( down, event_mouse.x, event_mouse.y );
            }
        }
    }
    // Hidden shell (`F10`, open=0): printable panel hotkeys never reach game
    // actions when SDL text input is stopped or the event came from a path
    // that only delivers KEY_DOWN. Consume them here, wake the overlay and open
    // the same panel the game binding would.
    if( !g_open && !guarded_key_down && event.type == SDL_EVENT_KEY_DOWN &&
        g_legacy_popup_depth == 0 && g != nullptr && ui2::is_enabled() ) {
        const ui2::shell::hotkey_event hidden_event{
            .sdl_key = static_cast<int>( event.key.key ),
            .text_input = false,
            .repeat = event.key.repeat,
            .ctrl = ( event.key.mod & SDL_KMOD_CTRL ) != 0,
            .alt = ( event.key.mod & SDL_KMOD_ALT ) != 0,
            .shift = ( event.key.mod & SDL_KMOD_SHIFT ) != 0,
        };
        if( ui2::shell::handle_hidden_hotkey( hidden_event ) ) {
            const size_t slot = key_slot( event.key.scancode );
            key_owner_table[slot] = KEY_OWNER_IMGUI;
            if( key_needs_repeat_guard( static_cast<int>( event.key.key ) ) ) {
                arm_repeat_guard_for_scancode( event.key.scancode );
            }
            if( event.key.key != SDLK_F1 ) {
                g_swallow_text_scancode = static_cast<int>( event.key.scancode );
            }
            if( trace_on() ) {
                ++g_trace.key_ui;
            }
            trace_key( event, "shell_hidden_hotkey" );
            return true;
        }
    }
    if( g_swallow_text_scancode >= 0 &&
        ( event.type == SDL_EVENT_TEXT_INPUT || event.type == SDL_EVENT_TEXT_EDITING ) ) {
        // The paired text event of a hidden-shell hotkey already consumed at
        // KEY_DOWN must be dropped before the ImGui backend queues it, or the
        // character would leak into the panel opened by that key.
        g_swallow_text_scancode = -1;
        if( trace_on() ) {
            ++g_trace.key_ui;
            trace_note( "swallow_hidden_hotkey_text" );
        }
        return true;
    }
    ImGui_ImplSDL3_ProcessEvent( to_feed );
    if( trace_on() ) {
        trace_maybe_log();
    }

    if( guarded_key_down ) {
        // The repeat/release tail of a press that already closed a layer is
        // still fed to ImGui above so its key state stays coherent; only the
        // game/overlay route is stopped here.
        trace_key( event, event.key.repeat ? "repeat_guard" : "key_guard" );
        return true;
    }
    if( guarded_key_up ) {
        key_owner_table[key_slot( event.key.scancode )] = KEY_OWNER_NONE;
        trace_key( event, "repeat_guard_release" );
        return true;
    }

    if( event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F10 ) {
        // While a legacy popup owns input, F10 must not pull the overlay back
        // over it.
        if( g_legacy_popup_depth > 0 ) {
            trace_key( event, "f10_legacy_blocked" );
            return true;
        }
        // F10 toggles the overlay and belongs to it for this press (including
        // auto-repeat), so the game never sees the key up or the repeats.
        if( !event.key.repeat ) {
            // (a) Hiding the overlay fully closes the pickup panel. Its rows are
            // map item_stack iterators; keeping them while the world is playable
            // would leave dangling handles, so the next `g` recaptures them.
            ui2::pickup_panel::on_overlay_hidden();
            ui2::activate::on_overlay_hidden();
            ui2::consume::on_overlay_hidden();
            ui2::read::on_overlay_hidden();
            toggle();
        }
        key_owner_table[key_slot( event.key.scancode )] = KEY_OWNER_IMGUI;
        trace_key( event, "f10_toggle" );
        return true;
    }

    // F10 above is the only key handled unconditionally. Everything else is
    // routed by ownership latched at KEYDOWN, so a key never changes owner while
    // it is held.
    if( ui2::omap::is_active() ) {
        switch( event.type ) {
            case SDL_EVENT_KEY_DOWN: {
                const size_t slot = key_slot( event.key.scancode );
                if( ui2::omap::handle_key( {
                    .sdl_key = static_cast<int>( event.key.key ),
                    .shift = ( event.key.mod & SDL_KMOD_SHIFT ) != 0,
                } ) ) {
                    key_owner_table[slot] = KEY_OWNER_IMGUI;
                    if( key_needs_repeat_guard( static_cast<int>( event.key.key ) ) ) {
                        arm_repeat_guard_for_scancode( event.key.scancode );
                    }
                    if( trace_on() ) {
                        ++g_trace.key_ui;
                    }
                    trace_key( event, "overmap_ui2_key" );
                    return true;
                }
                key_owner_table[slot] = KEY_OWNER_GAME;
                trace_key( event, "overmap_game_passthrough" );
                return false;
            }
            case SDL_EVENT_KEY_UP: {
                const size_t slot = key_slot( event.key.scancode );
                const int8_t owner = key_owner_table[slot];
                key_owner_table[slot] = KEY_OWNER_NONE;
                return owner == KEY_OWNER_IMGUI;
            }
            case SDL_EVENT_TEXT_INPUT:
            case SDL_EVENT_TEXT_EDITING:
                return ui2::omap::blocks_world_input();
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
            case SDL_EVENT_MOUSE_BUTTON_UP:
                return ui2::omap::handle_mouse_button( {
                    .down = event.type == SDL_EVENT_MOUSE_BUTTON_DOWN,
                    .button = static_cast<int>( event.button.button ),
                    .x = event_mouse.x,
                    .y = event_mouse.y,
                } );
            case SDL_EVENT_MOUSE_MOTION:
                return ui2::omap::wants_mouse( event_mouse.x, event_mouse.y );
            case SDL_EVENT_MOUSE_WHEEL:
                return ui2::omap::handle_mouse_wheel( {
                    .delta_y = event.wheel.y,
                    .shift = ( SDL_GetModState() & SDL_KMOD_SHIFT ) != 0,
                    .x = event_mouse.x,
                    .y = event_mouse.y,
                } );
            default:
                break;
        }
    }
    const ImGuiIO &io = ImGui::GetIO();
    switch( event.type ) {
        case SDL_EVENT_KEY_DOWN: {
            const size_t slot = key_slot( event.key.scancode );
            const auto consume_key = [&]( const char *route ) -> bool {
                key_owner_table[slot] = KEY_OWNER_IMGUI;
                if( key_needs_repeat_guard( static_cast<int>( event.key.key ) ) ) {
                    arm_repeat_guard_for_scancode( event.key.scancode );
                }
                if( trace_on() ) {
                    ++g_trace.key_ui;
                }
                trace_key( event, route );
                return true;
            };
            // The world tile context menu is a top-most event layer: while it
            // is open its keys (Esc/arrows/Enter/F1) must win over every shell
            // business panel, even if that panel stays logically open behind
            // the map menu.
            if( g_open && ui2::world::context_menu_open() &&
                ui2::world::handle_key( static_cast<int>( event.key.key ),
                                        ( event.key.mod & SDL_KMOD_SHIFT ) != 0 ) ) {
                return consume_key( "world_menu_key" );
            }
            // The pickup panel is a modal re-skin of a legacy screen: every key
            // belongs to it, including letters that arrive as TEXT_INPUT later.
            if( g_open && ui2::pickup_panel::is_open() &&
                ui2::pickup_panel::handle_key( static_cast<int>( event.key.key ),
                                               ( event.key.mod & SDL_KMOD_SHIFT ) != 0,
                                               ( event.key.mod & SDL_KMOD_NUM ) != 0 ) ) {
                return consume_key( "pickup_key" );
            }
            // The gear panel is a shell panel: its F1 table and row keys are
            // consumed here so a tap released between two frames still counts.
            // Escape only reaches it while the table is open; otherwise the
            // shell below closes the panel.
            if( g_open && ui2::gear::is_open() && !io.WantTextInput &&
                ui2::gear::handle_key( static_cast<int>( event.key.key ),
                                       ( event.key.mod & SDL_KMOD_SHIFT ) != 0,
                                       ( event.key.mod & SDL_KMOD_NUM ) != 0 ) ) {
                return consume_key( "gear_key" );
            }
            // The trade panel is a shell panel too: its F1 table and row/trade
            // keys are consumed here so a tap released between two frames still
            // counts. It owns the text-input gate itself: while the filter box
            // is focused it still dispatches F1/Esc, and lets every other key
            // reach the text field and the shell below.
            if( g_open && ui2::trade::is_open() &&
                ui2::trade::handle_key( static_cast<int>( event.key.key ),
                                        ( event.key.mod & SDL_KMOD_SHIFT ) != 0,
                                        ( event.key.mod & SDL_KMOD_NUM ) != 0 ) ) {
                return consume_key( "trade_key" );
            }
            // Escape is layered at the event layer, in arrival order with the
            // shell hotkeys below. Drawing-time handling made `Esc` then `i`
            // inside one 30 Hz frame a race: `i` opened the panel immediately
            // and the queued Escape then closed it (or closed the overlay when
            // no panel had existed). A popup or text field still keeps the key.
            // The settings overlay sits above every panel, so it takes the first
            // Escape and closes only itself; the panel below is untouched.
            if( g_open && event.key.key == SDLK_ESCAPE &&
                ui2::settings::handle_escape( io.WantTextInput ) ) {
                return consume_key( "settings_escape" );
            }
            // The activate panel owns its right-click menu, F1 table, filter
            // focus and list navigation here; Escape unwinds inner layers
            // before leaving the panel.
            if( g_open && ui2::consume::is_open() &&
                ui2::consume::handle_key( static_cast<int>( event.key.key ),
                                          ( event.key.mod & SDL_KMOD_SHIFT ) != 0,
                                          ( event.key.mod & SDL_KMOD_NUM ) != 0 ) ) {
                return consume_key( "consume_key" );
            }
            if( g_open && ui2::read::is_open() &&
                ui2::read::handle_key( static_cast<int>( event.key.key ),
                                       ( event.key.mod & SDL_KMOD_SHIFT ) != 0,
                                       ( event.key.mod & SDL_KMOD_NUM ) != 0 ) ) {
                return consume_key( "read_key" );
            }
            if( g_open && ui2::activate::is_open() &&
                ui2::activate::handle_key( static_cast<int>( event.key.key ),
                                           ( event.key.mod & SDL_KMOD_SHIFT ) != 0,
                                           ( event.key.mod & SDL_KMOD_NUM ) != 0 ) ) {
                return consume_key( "activate_key" );
            }
            // The craft panel is a standalone-capable panel: its F1 table,
            // confirmation layer, list navigation and Tab focus cycle are
            // consumed here so a tap released between two overlay frames still
            // counts. Escape unwinds its own layers first and otherwise closes
            // the panel through the shell inside handle_key().
            if( g_open && ui2::craft::is_open() &&
                ui2::craft::handle_key( static_cast<int>( event.key.key ),
                                        ( event.key.mod & SDL_KMOD_SHIFT ) != 0,
                                        ( event.key.mod & SDL_KMOD_NUM ) != 0 ) ) {
                return consume_key( "craft_key" );
            }
            if( g_open && ui2::construction::is_open() &&
                ui2::construction::handle_key( static_cast<int>( event.key.key ),
                                               ( event.key.mod & SDL_KMOD_SHIFT ) != 0,
                                               ( event.key.mod & SDL_KMOD_NUM ) != 0 ) ) {
                return consume_key( "construction_key" );
            }
            // The messages panel layers its confirmation, F1 table, search
            // field and list navigation here so a tap released between two
            // overlay frames still counts. Letters reach the focused search
            // field through the text-input path because handle_key() declines
            // keys the catalog does not map.
            if( g_open && ui2::messages::is_open() &&
                ui2::messages::handle_key( static_cast<int>( event.key.key ),
                                           ( event.key.mod & SDL_KMOD_SHIFT ) != 0,
                                           ( event.key.mod & SDL_KMOD_NUM ) != 0 ) ) {
                return consume_key( "messages_key" );
            }
            // The missions panel layers its F1 table, search field and list
            // navigation here so a tap released between two overlay frames still
            // counts. Letters reach the focused search field through the
            // text-input path because handle_key() declines keys the catalog
            // does not map.
            if( g_open && ui2::missions::is_open() &&
                ui2::missions::handle_key( static_cast<int>( event.key.key ),
                                           ( event.key.mod & SDL_KMOD_SHIFT ) != 0,
                                           ( event.key.mod & SDL_KMOD_NUM ) != 0 ) ) {
                return consume_key( "missions_key" );
            }
            // The character panel dispatches its own key catalog (navigation,
            // focus cycle, row switch activation, F1 table and layered Escape)
            // here. While the filter box owns the keyboard it still consumes
            // F1/Tab/Escape and declines letters so ImGui text input receives
            // them without touching any bionic or mutation switch.
            if( g_open && ui2::character::is_open() &&
                ui2::character::handle_key( static_cast<int>( event.key.key ),
                                            ( event.key.mod & SDL_KMOD_SHIFT ) != 0,
                                            ( event.key.mod & SDL_KMOD_NUM ) != 0 ) ) {
                return consume_key( "character_key" );
            }
            // The zone panel layers its F1 table, confirmation, text inputs and
            // list navigation here. While a map rectangle is being selected the
            // panel declines every key except Escape-cancel, and the early
            // passthrough below hands the rest of the keyboard to the map.
            if( g_open && ui2::zone::is_open() &&
                ui2::zone::handle_key( static_cast<int>( event.key.key ),
                                       ( event.key.mod & SDL_KMOD_SHIFT ) != 0,
                                       ( event.key.mod & SDL_KMOD_NUM ) != 0 ) ) {
                return consume_key( "zone_key" );
            }
            if( ui2::zone::is_selecting() ) {
                key_owner_table[slot] = KEY_OWNER_GAME;
                trace_key( event, "zone_map_select_passthrough" );
                return false;
            }
            // The vehicle panel layers its F1 table, filter input, focus cycle,
            // nearby vehicle list, electrical switches and part list navigation
            // here. Letters reach the focused filter box through the text-input
            // path because handle_key() declines keys the catalog does not map.
            if( g_open && ui2::veh::is_open() &&
                ui2::veh::handle_key( static_cast<int>( event.key.key ),
                                      ( event.key.mod & SDL_KMOD_SHIFT ) != 0,
                                      ( event.key.mod & SDL_KMOD_NUM ) != 0 ) ) {
                return consume_key( "vehicle_key" );
            }
            // The world inspector layers its F1 key table, right-click tile
            // menu, tile selection and map-navigation / tile-action shortcuts
            // here so Escape unwinds one layer at a time without dropping tile
            // selection while F1 or the menu closes, and E/G/O/C/W never leak
            // to legacy bindings. A shell-only catalog menu also owns Esc.
            if( g_open && ( ui2::world::is_open() || ui2::world::context_menu_open() ) &&
                ui2::world::handle_key( static_cast<int>( event.key.key ),
                                        ( event.key.mod & SDL_KMOD_SHIFT ) != 0 ) ) {
                return consume_key( "world_hotkey" );
            }
            if( g_open && event.key.key == SDLK_ESCAPE &&
                ui2::shell::handle_escape( io.WantTextInput ) ) {
                return consume_key( "shell_escape" );
            }
            // The shell bar is part of the modal overlay, so the game's direct
            // panel hotkeys never reach game::handle_action while it is visible.
            // Offer the same key to the shell so `i` can return to the item
            // panel instead of being swallowed. Text fields keep their letters
            // because handle_hotkey() refuses while WantTextInput is set.
            if( g_open && ui2::shell::handle_hotkey( {
                .sdl_key = static_cast<int>( event.key.key ),
                .text_input = io.WantTextInput,
                .repeat = event.key.repeat,
                .ctrl = ( event.key.mod & SDL_KMOD_CTRL ) != 0,
                .alt = ( event.key.mod & SDL_KMOD_ALT ) != 0,
                .shift = ( event.key.mod & SDL_KMOD_SHIFT ) != 0,
            } ) ) {
                // A shell hotkey like `a` opens a panel that would otherwise
                // receive the paired TEXT_INPUT as an item invlet. Swallow it
                // just like the hidden-overlay hotkey path does.
                if( event.key.key != SDLK_F1 ) {
                    g_swallow_text_scancode = static_cast<int>( event.key.scancode );
                }
                return consume_key( "shell_hotkey" );
            }
            // Arrow/Page keys drive the AIM list from the event layer, not from
            // a poll inside draw(): a synthetic press that is released before
            // the next 30 Hz overlay frame would otherwise never register. They
            // are consumed here so the paused game can never read them as
            // movement.
            if( g_open && ui2::aim::handle_key( static_cast<int>( event.key.key ),
                                                io.WantTextInput ) ) {
                return consume_key( "aim_nav" );
            }
            // While a business panel is open the UI 2.0 overlay is modal: the
            // game must not act on keys that ImGui did not route to a text
            // field. This also keeps Space/Enter from leaking to the paused game
            // when a checkbox or button inside the panel has focus. A bare shell
            // bar (every panel closed) does not own the keyboard: Esc there is
            // the "return to map" state, so movement keys must reach the world.
            const bool captured = want_capture_keyboard();
            if( captured ) {
                return consume_key( "overlay_capture" );
            }
            key_owner_table[slot] = KEY_OWNER_GAME;
            trace_key( event, "game_passthrough" );
            return false;
        }
        case SDL_EVENT_KEY_UP: {
            const size_t slot = key_slot( event.key.scancode );
            const int8_t owner = key_owner_table[slot];
            key_owner_table[slot] = KEY_OWNER_NONE;
            if( g_swallow_text_scancode == static_cast<int>( event.key.scancode ) ) {
                g_swallow_text_scancode = -1;
            }
            // A release whose press was lost (focus change, overlay toggled
            // while held) falls through to the game: that is the pre-overlay
            // behaviour and avoids both stuck keys and orphan releases.
            return owner == KEY_OWNER_IMGUI;
        }
        case SDL_EVENT_TEXT_INPUT:
        case SDL_EVENT_TEXT_EDITING:
            // Text entry is governed by WantTextInput, which is narrower than
            // WantCaptureKeyboard (a focused button wants keys, not characters).
            // Ordinary letters reach the game through this path, so trace it
            // too: an `i` that shows no KEY_DOWN must still be identifiable.
            if( trace_on() && event.type == SDL_EVENT_TEXT_INPUT ) {
                char note[128];
                std::snprintf( note, sizeof( note ), "text_input text=%s open=%d aim=%d text_wanted=%d",
                               event.text.text, g_open ? 1 : 0, ui2::aim::is_open() ? 1 : 0,
                               io.WantTextInput ? 1 : 0 );
                trace_note( note );
            }
            // The world tile context menu owns keyboard input even when another
            // shell panel is open behind it; never let printable text leak to
            // that panel or the map.
            if( g_open && ui2::world::context_menu_open() ) {
                return true;
            }
            if( g_open && ui2::pickup_panel::is_open() && !io.WantTextInput ) {
                ui2::pickup_panel::handle_text( event.text.text );
                if( trace_on() ) {
                    ++g_trace.key_ui;
                }
                return true;
            }
            if( g_open && ui2::construction::is_open() &&
                ui2::construction::handle_text( event.text.text ) ) {
                if( trace_on() ) {
                    ++g_trace.key_ui;
                }
                return true;
            }
            if( g_open && ui2::consume::is_open() ) {
                if( io.WantTextInput || ui2::consume::filter_focused() ) {
                    return true;
                }
                ui2::consume::handle_text( event.text.text );
                if( trace_on() ) {
                    ++g_trace.key_ui;
                }
                return true;
            }
            if( g_open && ui2::read::is_open() ) {
                if( io.WantTextInput || ui2::read::filter_focused() ) {
                    return true;
                }
                ui2::read::handle_text( event.text.text );
                if( trace_on() ) {
                    ++g_trace.key_ui;
                }
                return true;
            }
            if( g_open && ui2::activate::is_open() ) {
                if( io.WantTextInput || ui2::activate::filter_focused() ) {
                    return true;
                }
                ui2::activate::handle_text( event.text.text );
                if( trace_on() ) {
                    ++g_trace.key_ui;
                }
                return true;
            }
            return g_open && io.WantTextInput;
        default:
            break;
    }

    if( !g_open ) {
        return false;
    }

    switch( event.type ) {
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP: {
            if( ui2::zone::is_selecting() ) {
                return false;
            }
            if( g_mouse_passthrough ) {
                return pointer_over_interactive_window( event_mouse );
            }
            // Ownership is per window, not a full-screen modal: a button that
            // lands inside an interactive window (panel/shell bar/search box)
            // belongs to the UI, while one on the map outside those windows
            // belongs to the world. Do not answer this from io.WantCaptureMouse:
            // that flag describes the previous ImGui frame, so a synthetic click
            // with no fresh motion event leaves it stale-false. Ownership is
            // decided here, synchronously, from the event position, and the
            // release inherits the decision made for its press: a press on the
            // panel and a release that drifted off it must stay on the same
            // side, or the game would see a lone release.
            //
            // Only an owned press gets the immediate overlay frame in sdltiles;
            // a press over the map is left to the 30 Hz pump so it cannot force
            // an overlay repaint on every click outside the panel.
            const size_t btn = event.button.button < 8 ? event.button.button : 0;
            if( event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ) {
                const bool owned = pointer_over_interactive_window( event_mouse );
                g_mouse_press_owned[btn] = owned;
                return owned;
            }
            const bool press_owned = g_mouse_press_owned[btn];
            g_mouse_press_owned[btn] = false;
            return press_owned || pointer_over_interactive_window( event_mouse );
        }
        case SDL_EVENT_MOUSE_MOTION:
        case SDL_EVENT_MOUSE_WHEEL:
            if( ui2::zone::is_selecting() ) {
                return false;
            }
            if( event.type == SDL_EVENT_MOUSE_WHEEL && ui2::pickup_panel::is_open() ) {
                ui2::pickup_panel::handle_wheel( event.wheel.y );
                return true;
            }
            if( event.type == SDL_EVENT_MOUSE_WHEEL && ui2::construction::is_open() &&
                ui2::construction::handle_wheel( event.wheel.y ) ) {
                return true;
            }
            if( event.type == SDL_EVENT_MOUSE_WHEEL && ui2::consume::is_open() &&
                ui2::consume::handle_wheel( event.wheel.y ) ) {
                return true;
            }
            if( event.type == SDL_EVENT_MOUSE_WHEEL && ui2::read::is_open() &&
                ui2::read::handle_wheel( event.wheel.y ) ) {
                return true;
            }
            // Same per-window geometry as the button path: motion and wheel
            // over the shell bar or a panel stay with ImGui, while the map
            // underneath a bare shell bar receives them. Do not answer this
            // from io.WantCaptureMouse, which describes the previous frame.
            return pointer_over_interactive_window( event_mouse );
        default:
            return false;
    }
}

void clear_widget_focus()
{
    if( g_initialized && ImGui::GetCurrentContext() != nullptr ) {
        ImGui::ClearActiveID();
    }
}

void forget_key_ownership()
{
    g_swallow_text_scancode = -1;
    clear_key_owners_preserving_presses();
    // Focus loss can swallow the KEY_UP, so drop both the physical-held state
    // and the repeat guard instead of swallowing the next fresh press.
    g_key_repeat_guard.clear();
}

void begin_legacy_popup()
{
    ++g_legacy_popup_depth;
    if( g_legacy_popup_depth != 1 ) {
        return;
    }
    g_legacy_restore_overlay = g_open;
    if( g_open ) {
        // A legacy query popup is about to read input. Hide the overlay so its
        // mouse clicks and keys reach the popup, not the ImGui shell.
        g_open = false;
        g_redraw_pending = true;
        g_clear_text_focus = true;
        // The legacy popup is the game's own input loop: it needs letters.
        // Route through the one text-input predicate instead of hard-coding
        // true, so this cannot drift from the rest of the ownership logic.
        sync_text_input( want_text_input() );
        clear_key_owners_preserving_presses();
    }
}

void end_legacy_popup()
{
    if( g_legacy_popup_depth == 0 ) {
        return;
    }
    --g_legacy_popup_depth;
    if( g_legacy_popup_depth != 0 ) {
        return;
    }
    if( g_legacy_restore_overlay ) {
        g_legacy_restore_overlay = false;
        g_open = true;
        g_mouse_passthrough = ui2::world::is_open();
        g_redraw_pending = true;
        g_resume_guard_frames = 1;
        // The key that dismissed the legacy screen may still be held; consume
        // its repeats/release before the restored panel can see them.
        arm_repeat_guard_for_held_keys();
    }
}

legacy_popup_scope::legacy_popup_scope()
{
    begin_legacy_popup();
}

legacy_popup_scope::~legacy_popup_scope()
{
    end_legacy_popup();
}

auto in_frame() -> bool
{
    return g_initialized && ImGui::GetCurrentContext() != nullptr &&
           GImGui != nullptr && GImGui->WithinFrameScope;
}

auto legacy_popup_active() -> bool
{
    return g_legacy_popup_depth > 0;
}

void begin_modal_overlay()
{
    if( g_modal_overlay_depth++ != 0 ) {
        return;
    }
    g_modal_saved_open = g_open;
    if( !g_open ) {
        g_open = true;
        g_mouse_passthrough = false;
    }
    for( bool &down : g_modal_mouse_down ) {
        down = false;
    }
    g_redraw_pending = true;
    clear_key_owners_preserving_presses();
    if( g_initialized && ImGui::GetCurrentContext() != nullptr ) {
        ImGui::ClearActiveID();
    }
    sync_text_input( want_text_input() );
}

void end_modal_overlay()
{
    if( g_modal_overlay_depth == 0 ) {
        return;
    }
    if( --g_modal_overlay_depth != 0 ) {
        return;
    }
    const bool restore_open = g_modal_saved_open;
    g_modal_saved_open = false;
    if( !restore_open ) {
        g_open = false;
        g_mouse_passthrough = false;
        g_clear_text_focus = true;
    } else {
        g_mouse_passthrough = ui2::world::is_open();
    }
    for( size_t btn = 0; btn < std::size( g_modal_mouse_down ); ++btn ) {
        if( g_modal_mouse_down[btn] ) {
            g_modal_swallow_mouse_up[btn] = true;
            g_modal_mouse_down[btn] = false;
        }
    }
    g_redraw_pending = true;
    arm_repeat_guard_for_held_keys();
    clear_key_owners_preserving_presses();
    if( g_initialized && ImGui::GetCurrentContext() != nullptr ) {
        ImGui::ClearActiveID();
    }
    sync_text_input( want_text_input() );
}

void pump_modal_frame()
{
    if( !g_initialized || g_renderer == nullptr ||
        ImGui::GetCurrentContext() == nullptr ) {
        return;
    }
    const SDL_Renderer *const sdltiles_renderer = get_sdl_renderer().get();
    if( sdltiles_renderer != nullptr && sdltiles_renderer == g_renderer ) {
        refresh_display();
    } else {
        render( g_renderer );
    }
}

auto render( SDL_Renderer *renderer ) -> void
{
    if( !g_initialized || renderer != g_renderer ) {
        return;
    }

    ImGui_ImplSDLRenderer3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGuiIO &io = ImGui::GetIO();
    // ImGui draws into the renderer's *logical* coordinate space, which differs
    // from the window's pixel size whenever SCALING_FACTOR > 1 sets up logical
    // presentation (see SDL_SetRenderLogicalPresentation in sdltiles.cpp).
    // Never trust the backend default here: it reports output (pixel) size.
    // current_draw_size() is also what process_event() scales the pointer with,
    // so this assignment is the single definition of the hit-test space.
    const draw_size draw = current_draw_size( renderer );
    if( draw.w > 0.0f && draw.h > 0.0f ) {
        io.DisplaySize = ImVec2( draw.w, draw.h );
        g_dpi_win_w = static_cast<int>( draw.w );
        g_dpi_win_h = static_cast<int>( draw.h );
    }
    io.DisplayFramebufferScale = ImVec2( 1.0f, 1.0f );
    // Keep exactly one writer of the pointer position. The SDL3 backend queues
    // an un-converted fallback position from ImGui_ImplSDL3_NewFrame() whenever
    // the OS window is not hovered, and that event arrives after every event we
    // converted in process_event(). Comparing only against the previous frame's
    // io.MousePos missed the frame where it already equalled g_draw_mouse: the
    // backend's raw position was then processed last, so the release frame of a
    // click (e.g. at 1366x768) was hit-tested at the real cursor instead of the
    // button. Always append the converted position last while we have one.
    // Convert from the last window-space position through *this* frame's size
    // pair, so a window resize without a fresh motion event re-maps the cached
    // pointer into the same draw space as the frame.
    if( draw_mouse_must_override_backend( g_has_draw_mouse ) ) {
        ImVec2 draw_mouse = g_draw_mouse;
        int window_w = 0;
        int window_h = 0;
        if( g_window != nullptr && draw.w > 0.0f && draw.h > 0.0f &&
            SDL_GetWindowSize( g_window, &window_w, &window_h ) &&
            window_w > 0 && window_h > 0 ) {
            const pointer_pos mapped = pointer_to_draw_space(
                                           g_window_mouse.x, g_window_mouse.y,
                                           static_cast<float>( window_w ), static_cast<float>( window_h ),
                                           draw.w, draw.h );
            draw_mouse = ImVec2( mapped.x, mapped.y );
            g_draw_mouse = draw_mouse;
        }
        io.AddMousePosEvent( draw_mouse.x, draw_mouse.y );
    }

    // Keep ImGui's native keyboard navigation for every panel that renders real
    // ImGui widgets, but isolate the self-managed focus-ring panels' main
    // window from ImGui's Tab focus stealing. Restored per frame so entering a
    // confirmation/F1 modal immediately re-enables native navigation.
    if( native_keyboard_nav_allowed() ) {
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    } else {
        io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
    }

    ImGui::NewFrame();
    // Keep SDL text input in step with whoever currently owns the keyboard:
    // the world whenever the overlay does not own the keyboard, an ImGui text
    // widget while one is focused, and the pickup panel's text rows. A bare
    // shell bar owns no keyboard, so the world keeps its letters.
    sync_text_input( want_text_input() );
    trace_frame();
    if( g_clear_text_focus ) {
        // Drop any focused widget so a closed overlay stops consuming keys.
        ImGui::ClearActiveID();
        g_clear_text_focus = false;
    }
    const bool drawn_open = g_open;
    const bool modal_active = ui2::prompt::is_modal_active();
    const bool modal_only = modal_active && g_modal_overlay_depth > 0 &&
                            !g_modal_saved_open;
    if( g_resume_guard_frames > 0 ) {
        // A protection frame draws nothing. Left-button events that arrived since
        // the previous frame would otherwise sit in the aim list's buffer and be
        // replayed in a batch on the first drawn frame, possibly over a row the
        // user never clicked.
        --g_resume_guard_frames;
        g_redraw_pending = true;
        ui2::aim::discard_pending_clicks();
        ui2::consume::discard_pending_clicks();
        ui2::read::discard_pending_clicks();
    } else if( g_open && !modal_only ) {
        if( modal_active ) {
            ImGui::BeginDisabled( true );
        }
        ui2::draw();
        if( modal_active ) {
            ImGui::EndDisabled();
        }
    } else {
        // Overlay hidden (legacy popup in front): the aim panel may still be
        // logically open, so its queue must be emptied here too.
        ui2::aim::discard_pending_clicks();
        ui2::consume::discard_pending_clicks();
        ui2::read::discard_pending_clicks();
    }
    if( !modal_active && ui2::omap::is_active() ) {
        ui2::omap::draw();
    }
    if( modal_active ) {
        ui2::prompt::draw();
    }
    if( trace_on() ) {
        // Live per-frame input facts. `btn`/`hover` used to be fields that
        // nothing incremented, so "btn=0 all session" looked like proof that no
        // button ever received a click. Sample the context instead: a widget
        // that took the press owns ActiveId, and the frame it took it on is the
        // only frame where active changes while the left button is clicked.
        const ImGuiContext &g = *GImGui;
        const bool clicked = ImGui::GetIO().MouseClicked[ImGuiMouseButton_Left];
        if( clicked ) {
            ++g_trace.mouse_clicks;
        }
        if( ImGui::GetIO().MouseReleased[ImGuiMouseButton_Left] ) {
            ++g_trace.mouse_releases;
        }
        if( clicked && g.ActiveId != 0 && g.ActiveId != g.ActiveIdPreviousFrame ) {
            ++g_trace.btn_clicks;
        }
        if( g.HoveredId != 0 ) {
            ++g_trace.btn_hover;
        }
        g_trace.active_id = g.ActiveId;
        g_trace.hovered_id = g.HoveredId;
    }
    // The window can also be closed from inside the frame (title bar X or the
    // 关闭 button). Schedule one repaint so the pixels actually go away, and the
    // focus drop as well -- that repaint is the last frame the overlay runs.
    if( drawn_open && !g_open ) {
        g_redraw_pending = true;
        g_clear_text_focus = true;
    }
    ImGui::Render();
    // Re-assert text-input ownership after ImGui::Render()/EndFrame(): the SDL3
    // backend's Platform_SetImeDataFn calls SDL_StopTextInput() when the last
    // focused InputText closes, which would otherwise leave the map without
    // SDL_EVENT_TEXT_INPUT once g_open becomes false.
    sync_text_input( want_text_input() );
    ImGui_ImplSDLRenderer3_RenderDrawData( ImGui::GetDrawData(), renderer );
    if( trace_on() ) {
        ++g_trace.renders;
        trace_maybe_log();
    }
}

auto should_pump_frames() -> bool
{
    return g_initialized && ( g_open || ui2::omap::is_active() );
}

auto take_redraw_request() -> bool
{
    const bool pending = g_redraw_pending;
    g_redraw_pending = false;
    return pending;
}

auto mouse_owned_by_overlay( bool overlay_visible, bool pointer_over_interactive ) -> bool
{
    // One mouse event belongs to the overlay only when the overlay is visible
    // AND that event is over one of its live windows (or an active widget or
    // popup). This is the same per-window rule process_event() applies to
    // presses; keying it off visibility alone made a bare shell bar claim map
    // clicks, so sdltiles recorded the press as ImGui-owned and dropped the
    // release while the map was visible.
    return overlay_visible && pointer_over_interactive;
}

auto want_capture_mouse( bool pointer_over_interactive ) -> bool
{
    if( ui2::prompt::is_modal_active() ) {
        return true;
    }
    // Geometric form: the caller already did the per-window hit test. The
    // no-argument overload feeds the live ImGui pointer through this one.
    // During zone rectangle selection the map owns the mouse even over the
    // shell bar rectangle.
    if( ui2::zone::is_selecting() ) {
        return false;
    }
    return mouse_owned_by_overlay( g_open, pointer_over_interactive );
}

auto want_capture_mouse() -> bool
{
    if( !g_initialized ) {
        return false;
    }
    if( !g_open ) {
        if( ui2::omap::is_active() ) {
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            return ui2::omap::wants_mouse( mouse.x, mouse.y );
        }
        return false;
    }
    // Match the event router's per-window decision instead of claiming every
    // mouse event while the shell is visible. The bare shell bar is a HUD: the
    // map underneath stays clickable, and the world-inspect panel still owns
    // the rectangle it covers through pointer_over_interactive_window().
    return want_capture_mouse( pointer_over_interactive_window() );
}

auto world_mouse_allowed( const world_mouse_route &route ) -> bool
{
    // A wake event exists only to end the blocking input wait for a queued UI
    // request. It carries no player intent, so no panel state can make it a
    // world click (this used to arrive as SELECT and could start an auto-move).
    if( route.synthetic ) {
        return false;
    }
    return !( route.overlay_open && route.overlay_owns_mouse );
}

void set_mouse_passthrough( bool enabled )
{
    g_mouse_passthrough = enabled;
}

auto want_capture_keyboard() -> bool
{
    // Ownership follows a modal business panel, not the bare shell bar. ImGui
    // keeps WantCaptureKeyboard=true for as long as the shell window is
    // visible, so keying this off g_open alone left every key routed to
    // overlay_capture after Esc closed the last panel: the map was visible but
    // arrow keys could not move. With every panel closed the shell bar is a
    // passive HUD, so the keyboard goes back to the world. Legacy popup scopes
    // hide the overlay first, so they never reach this predicate. The settings
    // overlay is modal too: walking the map behind it would hide the very
    // setting the player is changing. While the zone panel is selecting a map
    // rectangle its still-open logical panel must not keep the keyboard.
    return ( g_open && ( ( ui2::shell::any_open() && !ui2::zone::is_selecting() ) ||
                         ui2::shell::keys_help_open() ||
                         ui2::consume::is_open() || ui2::read::is_open() ||
                         ui2::settings::is_open() || ui2::world::context_menu_open() ||
                         ui2::prompt::is_modal_active() ) ) ||
           ui2::omap::blocks_world_input();
}

auto want_text_input() -> bool
{
    // Ordinary letters reach the world only through SDL_EVENT_TEXT_INPUT; the
    // KEY_DOWN path translates named keys and drops printable ones. SDL text
    // input must therefore be on whenever the overlay does not own the
    // keyboard. While it does own the keyboard, only a focused ImGui text
    // widget or the pickup panel's text rows need it. A blocking UI2 prompt
    // modal outranks the shell context menu: its own filter field decides.
    if( ui2::prompt::is_modal_active() ) {
        return ui2::prompt::wants_text_input();
    }
    if( ui2::omap::blocks_world_input() ) {
        return false;
    }
    // The world tile context menu and shell F1 key table are keyboard-modal too,
    // so letters must not reach the map behind them.
    if( g_open && ( ui2::world::context_menu_open() || ui2::shell::keys_help_open() ) ) {
        return false;
    }
    return !want_capture_keyboard() || ui2::pickup_panel::is_open() ||
           ui2::activate::is_open() ||
           ui2::consume::is_open() || ui2::read::is_open() ||
           ( ImGui::GetCurrentContext() != nullptr && ImGui::GetIO().WantTextInput );
}

void sync_text_input_to_owner()
{
    // Recompute immediately instead of waiting for the next render(): a key
    // pressed right after Esc closed the last panel must already see the
    // post-close owner, not the value synced while the panel still owned it.
    sync_text_input( want_text_input() );
}

void trace_note( const char *note )
{
    if( !trace_on() || note == nullptr ) {
        return;
    }
    const char *const trace_path = SDL_getenv( "CBN_IMGUI_TRACE" );
    const char *const path = ( trace_path != nullptr && trace_path[0] != '\0' &&
                               std::string( trace_path ) != "1" ) ? trace_path : "imgui_trace.log";
    if( FILE *const f = std::fopen( path, "a" ) ) {
        std::fprintf( f, "IMGUI_NOTE t=%llu %s\n",
                      static_cast<unsigned long long>( SDL_GetTicks() ), note );
        std::fclose( f );
    }
}

void trace_game_mouse( int kind )
{
    if( trace_on() && kind >= 0 && kind < 4 ) {
        ++g_trace.game_mouse[kind];
    }
}

void trace_button_click()
{
    if( trace_on() ) {
        ++g_trace.btn_clicks;
    }
}

auto trace_enabled() -> bool
{
    return trace_on();
}

void trace_world_state( const char *tag )
{
    if( !trace_on() ) {
        return;
    }
    const char *const path = trace_file_path();
    const world_sample world = sample_world();
    if( FILE *const f = std::fopen( path, "a" ) ) {
        std::fprintf( f,
                      "IMGUI_WORLD t=%llu tag=%s open=%d aim=%d bub=(%d,%d,%d) turn=%lld moves=%d "
                      "wact=%llu lastact=%s synth=%llu\n",
                      static_cast<unsigned long long>( SDL_GetTicks() ), tag != nullptr ? tag : "?",
                      g_open ? 1 : 0, ui2::aim::is_open() ? 1 : 0,
                      world.valid ? world.x : -1, world.valid ? world.y : -1, world.valid ? world.z : -1,
                      world.valid ? world.turn : -1, world.valid ? world.moves : -1,
                      g_trace.world_actions,
                      g_trace.last_action[0] != '\0' ? g_trace.last_action : "-", g_trace.synth_clicks );
        std::fclose( f );
    }
}

void trace_world_action( const char *ident )
{
    if( !trace_on() ) {
        return;
    }
    ++g_trace.world_actions;
    std::snprintf( g_trace.last_action, sizeof( g_trace.last_action ), "%s",
                   ident != nullptr && ident[0] != '\0' ? ident : "-" );
    trace_world_state( "action" );
}

void trace_synth_click()
{
    if( !trace_on() ) {
        return;
    }
    // Fold into the click counter so `gclick` is truthful, and keep a separate
    // total so a wake click is never mistaken for a player mouse release.
    ++g_trace.synth_clicks;
    ++g_trace.game_mouse[1];
    trace_world_state( "synth_click=1" );
}

void trace_present()
{
    if( trace_on() ) {
        ++g_trace.presents;
        trace_maybe_log();
    }
}

} // namespace cata_imgui

#endif // TILES
