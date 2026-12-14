#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_TEXT_H
#define CATA_SRC_CATA_IMGUI_UI2_TEXT_H

#include <string>
#include <string_view>

#include "output.h"

namespace ui2
{

/// The one entry UI 2.0 panels use to turn a name into drawable ImGui text.
/// item::tname() and item::display_name() embed `<color_*>` markup for damage
/// bars, dirt levels and mod suffixes, and ImGui draws that markup verbatim.
/// Every panel routes names through here instead of growing its own stripper,
/// so the panels cannot drift apart on which tags survive.
inline auto plain_text( std::string_view raw ) -> std::string
{
    return remove_color_tags( std::string( raw ) );
}

} // namespace ui2

#endif // CATA_SRC_CATA_IMGUI_UI2_TEXT_H
