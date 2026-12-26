#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_SHELL_H
#define CATA_SRC_CATA_IMGUI_UI2_SHELL_H

#if defined( TILES )

#include <vector>

namespace ui2
{
namespace shell
{

/// One primary business panel at a time. The shell owns navigation so a closed
/// window never strands the player in a second "home page".
enum class panel {
    none,
    aim,
    gear,
    slash,
    craft,
    messages,
    zone,
    world,
    missions,
    trade,
    vehicle,
    character,
    pickup,
    construction,
    activate,
};

/// Screen rectangle of one shell panel button. Used only by the test observer
/// below so real event-driven tests can click the exact button the frame drew.
struct panel_button_rect {
    panel target = panel::none;
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
};

using panel_button_observer = void ( * )( const panel_button_rect & );

/// Layout snapshot of the shell top bar from the last drawn frame. Used by
/// layout tests to verify 1366x768 / 1920x1080 fit with zero horizontal scroll
/// and non-overlapping tabs.
struct topbar_layout_state {
    bool valid = false;
    float window_x = 0.0f;
    float window_y = 0.0f;
    float window_width = 0.0f;
    float window_height = 0.0f;
    float scroll_x = 0.0f;
    float max_scroll_x = 0.0f;
    bool compact = false;
    bool wrapped = false;
    /// Bottom screen Y of the drawn bar; 0 when the bar is hidden/not drawn.
    float bottom = 0.0f;
    panel_button_rect status_rect;
    std::vector<panel_button_rect> tab_buttons;
    std::vector<panel_button_rect> action_buttons;
};

/// Optional observer invoked for every shell panel button after it is drawn;
/// null in production. Tests use it to locate the real rendered button.
void set_panel_button_observer_for_test( panel_button_observer observer );

/// Last drawn shell top-bar geometry and horizontal scroll telemetry.
auto topbar_layout_for_test() -> const topbar_layout_state &; // *NOPAD*

/// Bottom screen Y of the shell top bar from the last drawn frame, or 0 when
/// the shell bar is hidden. Business panels start below this line.
auto topbar_bottom() -> float;

/// Safe Y where every UI2 business panel must start: below the top bar with a
/// small gap, or the normal panel margin while the shell bar is hidden.
auto workspace_top() -> float;

/// Draw the always-available console while the ImGui overlay is open.
void draw();

/// Open one panel and close every other panel.
void open( panel target );

/// Open one standalone panel directly (without showing the 10-tab shell bar)
/// and ensure the ImGui overlay is visible. Closing the panel exits the overlay.
void open_standalone( panel target );

auto is_shell_bar_visible() -> bool;
void set_shell_bar_visible( bool visible );
void reset_session();
void on_overlay_hidden();

/// Query or toggle the shell/world F1 key table modal when no business panel
/// owns F1 (e.g., world map state or bare shell bar).
auto keys_help_open() -> bool;
auto set_help_open( bool open ) -> void;
auto toggle_help() -> void;
auto has_deferred_action() -> bool;
auto take_deferred_action() -> bool;

/// Close every business panel, leave ImGui and return to the map in one step.
/// Used when a long-running activity starts and the player must see time pass.
void return_to_game();

/// Close every business panel, leaving the overlay itself open.
void close_all();

/// The panel currently visible, or none when all are closed.
auto active() -> panel;

auto any_open() -> bool;

/// One SDL key-down offered to the shell hotkeys.
struct hotkey_event {
    int sdl_key = 0;
    bool text_input = false;
    bool repeat = false;
    bool ctrl = false;
    bool alt = false;
    bool shift = false;
};

/// What one shell hotkey should do, decided from the event facts alone.
enum class hotkey_action {
    none,
    open_aim,
    close_aim,
    open_activate,
};

/// Decide a shell hotkey without touching any state. Auto-repeat and Ctrl/Alt
/// chords are not shell shortcuts, a focused text field or an open popup owns
/// the key first, and `i`/`a` toggle the item/activate panels like the game's
/// inventory/use bindings. `activate_allowed` carries the runtime/build gate so
/// the pure decision still honors the world-only world-state condition.
auto shell_hotkey_action( const hotkey_event &event, bool popup_open,
                          bool aim_open, bool activate_allowed = true ) -> hotkey_action;

/// Handle a direct-panel hotkey at the SDL event layer while the overlay is
/// already open. The modal overlay captures every key before the game's action
/// loop sees it, so `i` from the shell bar used to do nothing; this mirrors the
/// standalone game binding without letting text fields lose characters.
/// Returns true when the key was consumed.
auto handle_hotkey( const hotkey_event &event ) -> bool;

/// Handle a direct-panel hotkey while the overlay is hidden (`F10`, `open=0`).
/// Only applies while UI 2.0 is enabled; game-state guards (vehicle, mount,
/// SHELL2) are honored so a blocked action falls through to the game loop.
/// Returns true when the key was consumed.
auto handle_hidden_hotkey( const hotkey_event &event ) -> bool;

/// One Escape-layer decision: the shell must close one layer per press, and it
/// must never steal the key from a text field, a popup or a focused widget.
enum class escape_action {
    none,
    close_panel,
    leave_overlay,
};

struct escape_state {
    bool text_input = false;
    bool popup_open = false;
    bool item_active = false;
    bool standalone = false;
    bool panel_open = false;
};

/// Pure layer choice for one Escape press. The world panel's own selection
/// layer is handled by the caller before it applies this action.
auto shell_escape_action( const escape_state &state ) -> escape_action;

/// Handle Escape at the SDL event layer, with the same layering the shell used
/// to apply while drawing. Doing it at KEY_DOWN keeps it ordered with `i` (no
/// same-frame open/close race) and survives a tap released before the next
/// overlay frame. Returns true when the key was consumed.
auto handle_escape( bool text_input ) -> bool;

} // namespace shell
} // namespace ui2

#endif // TILES

#endif // CATA_SRC_CATA_IMGUI_UI2_SHELL_H
