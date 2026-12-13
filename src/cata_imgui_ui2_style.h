#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_STYLE_H
#define CATA_SRC_CATA_IMGUI_UI2_STYLE_H

#if defined( TILES )

#include <string>

#include <imgui.h>

namespace ui2
{
namespace style
{

/// Apply the UI 2.0 visual language to the global ImGui style.
/// Call once after ImGui::CreateContext().
void apply();

/// The percentage named by a UI2_FONT_SCALE option value. Unknown values fall
/// back to 100 so a hand-edited options.json cannot scale the overlay wildly.
auto font_scale_percent( const std::string &value ) -> int;

/// Set ImGuiStyle::FontScaleMain from a percentage. Only 100, 110 and 125 are
/// accepted; anything else is treated as 100. The factor is recomputed from the
/// argument every call, never multiplied onto the current style, so repeated
/// changes cannot accumulate. Returns the factor actually applied.
auto apply_font_scale( int pct ) -> float;

/// Read UI2_FONT_SCALE and apply it. No-op without a live ImGui context, so it
/// is safe from option load/save paths that run before init().
void apply_font_scale_from_options();

// Palette (kept in one place so every window looks the same).
inline constexpr ImVec4 panel_bg{ 0.0706f, 0.0863f, 0.1020f, 0.94f };
inline constexpr ImVec4 border{ 0.1647f, 0.1961f, 0.2196f, 1.00f };
inline constexpr ImVec4 text{ 0.9020f, 0.8863f, 0.8471f, 1.00f };
inline constexpr ImVec4 text_dim{ 0.6039f, 0.6392f, 0.6588f, 1.00f };
inline constexpr ImVec4 accent{ 0.4980f, 0.6902f, 0.4118f, 1.00f };
inline constexpr ImVec4 warning{ 0.8510f, 0.6275f, 0.2314f, 1.00f };
inline constexpr ImVec4 danger{ 0.7608f, 0.3333f, 0.2902f, 1.00f };
inline constexpr ImVec4 hover_bg{ 0.1098f, 0.1412f, 0.1608f, 1.00f };
inline constexpr ImVec4 active_bg{ 0.2275f, 0.2902f, 0.2471f, 1.00f };

} // namespace style
} // namespace ui2

#endif // TILES

#endif // CATA_SRC_CATA_IMGUI_UI2_STYLE_H
