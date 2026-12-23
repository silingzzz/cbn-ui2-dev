#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_MAP_H
#define CATA_SRC_CATA_IMGUI_UI2_MAP_H

#if defined( TILES )

#include "coordinates.h"

namespace ui2
{
namespace mapview
{

struct card_rect {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    auto valid() const -> bool { return width > 0.0f && height > 0.0f; }
};

/// Feed the tile currently under the game cursor.  Called from handle_mouseview
/// on MOUSE_MOVE, so the tile is already resolved by the game's own input code.
void set_hover( const tripoint_bub_ms &pos );
void clear_hover();
void draw();

/// Read-only geometry and window-flag inspection of the last drawn hover card
/// so tests can verify dual-resolution clamping and NoInputs pass-through.
auto last_card_rect() -> card_rect;
auto last_card_flags() -> int;

} // namespace mapview
} // namespace ui2

#endif // TILES

#endif // CATA_SRC_CATA_IMGUI_UI2_MAP_H
