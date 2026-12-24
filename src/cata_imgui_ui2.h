#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_H
#define CATA_SRC_CATA_IMGUI_UI2_H

#if defined( TILES )

namespace ui2
{

/// True when UI 2.0 is enabled in options (`IMGUI_PROTOTYPE`).
auto is_enabled() -> bool;

/// Draw the UI 2.0 platform shell and business panels. Must be called inside
/// an ImGui frame (between NewFrame and Render).
void draw();

/// Reset game-session state across UI 2.0 modules when starting or loading
/// a world so raw item pointers and crafting/notice state do not leak across saves.
void reset_session();

/// True when any UI 2.0 panel has a queued deferred action awaiting game::handle_action().
auto has_pending_deferred_action() -> bool;

} // namespace ui2

#endif // TILES

#endif // CATA_SRC_CATA_IMGUI_UI2_H
