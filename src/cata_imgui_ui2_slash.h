#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_SLASH_H
#define CATA_SRC_CATA_IMGUI_UI2_SLASH_H

#if defined( TILES )

namespace ui2
{
namespace slash
{

/// 0.3 card 1: `/` advanced inventory dual-pane panel.
void draw();

void toggle();
auto is_open() -> bool;
void set_open( bool open );

/// True when the panel queued the legacy advanced-inventory fallback.
bool has_deferred_action();

/// Run the queued legacy `/` screen from game::handle_action().
bool take_deferred_action();

/// Clear selection/notice state on a new game session.
void reset_session();

} // namespace slash
} // namespace ui2

#endif // TILES

#endif // CATA_SRC_CATA_IMGUI_UI2_SLASH_H
