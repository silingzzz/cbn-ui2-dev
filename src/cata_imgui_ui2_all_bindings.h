#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_ALL_BINDINGS_H
#define CATA_SRC_CATA_IMGUI_UI2_ALL_BINDINGS_H

#if defined( TILES )

namespace ui2
{
namespace all_bindings
{

/// The one label both F1 tables end with. The item (AIM) panel and the pickup
/// panel read this same function, so the two tables cannot drift to different
/// wording for the same row.
auto action_text() -> const char *;

/// The one hint printed next to that row, shared for the same reason.
auto hint_text() -> const char *;

/// Queue the legacy global keybindings screen. Both F1 tables call this same
/// entry point, so there is one activation path instead of a copy per panel.
/// The screen itself runs in take(), outside the ImGui frame.
auto request_open() -> void;

/// True while request_open() waits for take().
auto is_pending() -> bool;

/// Run the legacy global keybindings screen (blocking) for the queued request;
/// false when nothing was queued. On return the requesting panel's F1 table is
/// marked for reopening, so Escape unwinds one layer at a time
/// (global table -> panel table -> panel).
auto take() -> bool;

/// True once after take(): the panel whose table opened the screen raises its
/// table again. Consuming it is take_reopen_request().
auto take_reopen_request() -> bool;

/// Drop a queued request without running the screen. A panel calls it when its
/// table already returns through another seam, so no stale request can open the
/// screen on a later turn.
auto abandon_request() -> void;

} // namespace all_bindings
} // namespace ui2

#endif // TILES
#endif // CATA_SRC_CATA_IMGUI_UI2_ALL_BINDINGS_H
