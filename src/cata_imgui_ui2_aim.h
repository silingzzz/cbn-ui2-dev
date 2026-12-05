#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_AIM_H
#define CATA_SRC_CATA_IMGUI_UI2_AIM_H

#if defined( TILES )

#include <cstdint>
#include <string>

#include "aim_snapshot.h"

namespace ui2
{
namespace gear
{
struct container_key;
} // namespace gear

namespace aim
{

/// One inline row action. Mirrors the buttons in the row action strip.
enum class row_action : std::uint8_t {
    use,
    eat,
    wear,
    takeoff,
    drop,
};

/// PR-2A AIM-2: real backpack view plus a one-item move command.
/// The command only builds ACT_MOVE_ITEMS; all placement rules stay in the game.
void draw();

/// Development-preview entry point (the demo window button toggles this).
void toggle();
auto is_open() -> bool;
void set_open( bool open );

/// Queue one row action through the same path the inline buttons use. Returns
/// false when the row no longer resolves to a live item.
auto queue_row_action( const aim_row &row, row_action action ) -> bool;

/// Queue "move into container" for a structural target from
/// ui2::gear::container_targets(). The target is re-resolved when applied.
auto queue_container_action( const aim_row &row, const ui2::gear::container_key &container ) -> bool;

/// Last player-facing status line (queue result, refusal reason, completion).
auto status_text() -> std::string;

/// Stable row key of the current selection, empty when nothing is selected.
/// Test/telemetry hook: lets a regression assert that an inline action kept
/// the same instance selected instead of falling back to the old key.
auto selected_key() -> std::string;

/// True when the panel queued the legacy inventory fallback.
bool has_deferred_action();

/// Run the queued legacy inventory fallback from game::handle_action().
bool take_deferred_action();

/// Restore the overlay once a submitted activity finished (the overlay is
/// hidden while the map shows the activity progress bar).
auto poll_activity_hold() -> bool;

/// Clear queued actions and the selection across saves/new games.
void reset_session();

} // namespace aim
} // namespace ui2

#endif // TILES

#endif // CATA_SRC_CATA_IMGUI_UI2_AIM_H
