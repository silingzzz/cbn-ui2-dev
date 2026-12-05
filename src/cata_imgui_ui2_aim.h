#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_AIM_H
#define CATA_SRC_CATA_IMGUI_UI2_AIM_H

#if defined( TILES )

namespace ui2
{
namespace aim
{

/// PR-2A AIM-2: real backpack view plus a one-item move command.
/// The command only builds ACT_MOVE_ITEMS; all placement rules stay in the game.
void draw();

/// Development-preview entry point (the demo window button toggles this).
void toggle();
auto is_open() -> bool;
void set_open( bool open );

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
