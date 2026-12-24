#pragma once
#ifndef CATA_SRC_CATA_IMGUI_H
#define CATA_SRC_CATA_IMGUI_H

#if defined( TILES )

#include <array>
#include <cstddef>

struct SDL_Window;
struct SDL_Renderer;
union SDL_Event;

namespace cata_imgui
{

/// Tracks physical key presses so the repeat/release tail of a key that
/// dismissed a layer can be swallowed until KEY_UP. A fresh press of the same
/// key after release is never affected. One slot per SDL scancode.
struct key_repeat_guard {
    static constexpr std::size_t slot_count = 512;
    std::array<bool, slot_count> held{};
    std::array<bool, slot_count> armed{};

    /// Record a KEY_DOWN. Returns true when this event is the guarded tail of
    /// an earlier press (the repeat or a duplicate down) and must be consumed.
    auto on_down( int scancode ) -> bool;
    /// Record a KEY_UP. Returns true when this release belongs to a guarded
    /// press and must be consumed too, so the world sees neither half.
    auto on_up( int scancode ) -> bool;
    /// Consume all later repeats of `scancode` until its KEY_UP.
    void arm( int scancode );
    /// Arm every key currently held (used when a layer closes or a legacy
    /// popup returns while the dismissing key is still down).
    void arm_held();
    /// Reset all state after focus loss or shutdown.
    void clear();
};

/// One pointer position in the coordinate space ImGui draws in.
struct pointer_pos {
    float x = 0.0f;
    float y = 0.0f;
};

/// Map a pointer position from SDL window coordinates into the space the frame
/// is drawn in. Hit-testing only works when it uses the same mapping as
/// rendering, and io.DisplaySize is the renderer's draw size, so the pointer
/// must be scaled by exactly draw_size / window_size. The mapping is purely
/// proportional: no additive term, so the top-left of the window is the
/// top-left of the frame and a drawn row and the row a click hits can never
/// drift apart by a constant offset. (The previous path asked SDL to convert
/// through its *current* render state -- viewport, render scale and logical
/// rect, read while no frame was being drawn -- so leftover state there shifted
/// every hit by the same number of pixels in Y.)
auto pointer_to_draw_space( float window_x, float window_y, float window_w, float window_h,
                            float draw_w, float draw_h ) -> pointer_pos;

/// Inverse of pointer_to_draw_space(). Used by tests to prove the round trip.
auto pointer_to_window_space( float draw_x, float draw_y, float window_w, float window_h,
                              float draw_w, float draw_h ) -> pointer_pos;

/// True when render() must append the converted event pointer position after
/// ImGui_ImplSDL3_NewFrame(). The backend queues its own fallback position
/// during NewFrame(), so the previous frame's io.MousePos cannot tell whether
/// a correction is needed; whenever any event pointer was converted, the last
/// queued position must be that converted draw-space position.
auto draw_mouse_must_override_backend( bool has_draw_mouse ) -> bool;

/// True when the ImGui context has been created and the feature flag is on.
auto initialized() -> bool;

/// Draw the prototype window on the next frame.
auto render( SDL_Renderer *renderer ) -> void;

/// Feed one SDL event to ImGui.  Returns true if the game should ignore it.
auto process_event( const SDL_Event &event ) -> bool;

/// Create the ImGui context and backends.  No-op when the feature flag is off.
void init( SDL_Window *window, SDL_Renderer *renderer );

/// Re-read UI2_FONT_SCALE and apply it to the live ImGui style.  No-op until
/// init() has created the context, so the option load/save paths can call it.
void refresh_ui2_font_scale();

/// Whether init() may create the overlay.  `env_hook` is whether CBN_IMGUI is
/// present, `option_value` the stored IMGUI_PROTOTYPE and `option_explicit`
/// whether the player has ever changed that option.  The environment variable
/// is only a default for machines that never made a choice: once the player
/// changed the option, the stored value alone decides.
auto prototype_enabled( bool env_hook, bool option_value, bool option_explicit ) -> bool;

/// True when the player changed IMGUI_PROTOTYPE through the settings overlay or
/// the native options page.  Recorded in config/ui2_prefs.json because
/// options.json is rewritten with every default on each start, so a stored
/// default cannot be told apart from a player choice.
auto prototype_explicitly_set() -> bool;

/// Record that the player changed IMGUI_PROTOTYPE.  `persist` writes the marker
/// to disk; tests pass false so a regression cannot rewrite the marker.
void mark_prototype_explicit( bool persist );

/// Test hook: forget the cached marker so the next prototype_explicitly_set()
/// reads the file again.  The file itself is left alone.
void reset_prototype_explicit_for_test();

void shutdown();

auto is_open() -> bool;
void toggle();

/// True while the overlay window is shown; the game uses this to know whether
/// it should keep pumping frames for the overlay.
auto should_pump_frames() -> bool;

/// One-shot repaint request, set when the overlay stops showing. The host must
/// repaint once so the last presented frame does not keep the window on screen.
auto take_redraw_request() -> bool;

/// True when ImGui is consuming mouse input (hover / drag / popup). Safe to
/// call before init and after shutdown.
auto want_capture_mouse() -> bool;

/// Geometric form of want_capture_mouse() with the pointer hit test supplied by
/// the caller. Production uses the no-argument overload, which feeds
/// pointer_over_interactive_window(); this form lets the routing tests drive
/// the same decision without an ImGui frame. It applies the same per-window
/// rule (see set_mouse_passthrough()).
auto want_capture_mouse( bool pointer_over_interactive ) -> bool;

/// One mouse event's ownership decision, factored out so the SDL event router
/// (which uses event geometry) and the input delivery boundary cannot
/// disagree: the overlay owns it only when visible and over a live ImGui
/// window. A bare shell bar leaves map clicks, releases, motion and wheel to
/// the world.
auto mouse_owned_by_overlay( bool overlay_visible, bool pointer_over_interactive ) -> bool;

/// Facts that decide whether a mouse event belongs to the world or to the
/// overlay. `synthetic` marks the wake event the platform layer fabricates
/// when a queued UI request has to end a blocking input wait; that event is
/// never a player click.
struct world_mouse_route {
    bool synthetic = false;
    bool overlay_open = false;
    bool overlay_owns_mouse = false;
};

/// True when a mouse event may drive a world action or hit test. A synthetic
/// wake event is always rejected; a real click is rejected while the overlay
/// keeps the pointer. Reusing the same `want_capture_mouse()` ownership rule
/// as the SDL event router keeps the two layers from disagreeing.
auto world_mouse_allowed( const world_mouse_route &route ) -> bool;

/// Mouse ownership is per window, not a full-screen modal. While the overlay is
/// visible, a mouse event whose pointer is inside any interactive window
/// (panel, shell bar, search box, popup) belongs to the UI; an event whose
/// pointer is outside those windows — the map — belongs to the world. Panels
/// are windows, not a mask, so clicking the map beside a panel is a world
/// click. Set by ui2::world::set_open().
void set_mouse_passthrough( bool enabled );

/// True when the overlay owns the keyboard for the current state: the shell is
/// visible and at least one modal business panel is open. A bare shell bar is a
/// passive HUD, so movement keys go back to the world. This is the single
/// ownership predicate both the SDL event router and the input delivery
/// boundary must consult.
auto want_capture_keyboard() -> bool;

/// True when SDL text input must be active so ordinary letters reach their
/// owner: the world when the overlay does not own the keyboard, otherwise only
/// a focused ImGui text widget or the pickup panel's text rows. Shares
/// want_capture_keyboard() as the single ownership source.
auto want_text_input() -> bool;

/// Recompute and apply SDL text input for the current owner immediately. Call
/// after a state change that hands the keyboard back (for example Esc closing
/// the last panel) so the next key sees the new owner.
void sync_text_input_to_owner();

/// Append one diagnostic line to the CBN_IMGUI_TRACE file. No-op when tracing
/// is off. UI code uses it for per-frame decisions that the aggregate counters
/// cannot explain (which key arrived, which path consumed it).
void trace_note( const char *note );

/// Drop all latched keyboard ownership (focus loss). Without this a key taken
/// by the overlay before losing focus could stay "owned" and swallow its release.
void forget_key_ownership();

/// Drop the focused ImGui widget so the overlay releases keyboard focus
/// (Esc / Enter-commit semantics for forms).
void clear_widget_focus();

/// True when called from inside an ImGui frame (for example a panel's draw
/// callback), where a blocking modal loop must not nest another frame.
auto in_frame() -> bool;

/// True while legacy_popup_scope has yielded the overlay to an ncurses popup.
auto legacy_popup_active() -> bool;

/// Temporarily show the overlay for a blocking UI 2.0 modal (confirm/menu) and
/// restore the previous overlay/focus state when the modal closes.
void begin_modal_overlay();
void end_modal_overlay();

/// Pump one real frame for an active blocking modal. Production repaints through
/// the game display path; tests without the sdltiles display render directly.
void pump_modal_frame();

/// Temporarily yield the mouse/keyboard to a legacy ncurses popup.
/// The overlay is hidden while the popup is active and restored afterwards.
void begin_legacy_popup();
void end_legacy_popup();

/// RAII helper for legacy modal loops (direction queries, look-around).
struct legacy_popup_scope {
    legacy_popup_scope();
    ~legacy_popup_scope();
    legacy_popup_scope( const legacy_popup_scope & ) = delete;
    legacy_popup_scope &operator=( const legacy_popup_scope & ) = delete;
};

/// Diagnostic counter (only active with CBN_IMGUI_TRACE set): count presented frames.
void trace_present();

/// True when CBN_IMGUI_TRACE is set. Use it to guard arguments that would
/// otherwise build strings or query game state on the default path.
auto trace_enabled() -> bool;

/// Diagnostic counter: record a mouse input that was actually handed to the
/// game (0 = move, 1 = click/release, 2 = wheel). Used to prove routing.
void trace_game_mouse( int kind );

/// Diagnostic counter: record one button activation that the overlay panel
/// itself decided to run. ImGui-only presses are counted separately per frame
/// from the context, so `btn=` in IMGUI_TRACE is no longer a dead field and a
/// click routed around ImGui still shows up.
void trace_button_click();

/// Diagnostic: write one `IMGUI_WORLD` line with the avatar position, game
/// turn, remaining moves, world action count and synthetic-click count. No-op
/// when tracing is off. Used at panel open/close edges and key frames so the
/// log says whether the world moved between two screenshots.
void trace_world_state( const char *tag );

/// Diagnostic: count one action that reached `game::handle_action()` and write
/// an `IMGUI_WORLD` line naming it. This is the world layer's own input count,
/// independent of the overlay's `gkey`/`gclick` routing counters.
void trace_world_action( const char *ident );

/// Diagnostic: the loop injected a synthetic wake click into `last_input`.
/// Counts it in `gclick`, keeps a separate `synth` total, and writes a
/// `tag=synth_click` world line. No-op when tracing is off.
void trace_synth_click();

} // namespace cata_imgui

#endif // TILES

#endif // CATA_SRC_CATA_IMGUI_H
