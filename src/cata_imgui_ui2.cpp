#include "cata_imgui_ui2.h"
#include "cata_imgui_ui2_activate.h"
#include "cata_imgui_ui2_aim.h"
#include "cata_imgui_ui2_consume.h"
#include "cata_imgui_ui2_construction.h"
#include "cata_imgui_ui2_craft.h"
#include "cata_imgui_ui2_gear.h"
#include "cata_imgui_ui2_messages.h"
#include "cata_imgui_ui2_missions.h"
#include "cata_imgui_ui2_pickup.h"
#include "cata_imgui_ui2_settings.h"
#include "cata_imgui_ui2_slash.h"
#include "cata_imgui_ui2_trade.h"
#include "cata_imgui_ui2_vehicle.h"
#include "cata_imgui_ui2_character.h"
#include "cata_imgui_ui2_zone.h"
#include "cata_imgui_ui2_shell.h"

#if defined( TILES )

#include "cata_imgui_ui2_map.h"
#include "cata_imgui_ui2_world.h"

namespace ui2
{

auto is_enabled() -> bool
{
    return ui2::settings::ui2_enabled();
}

void reset_session()
{
    ui2::shell::reset_session();
    ui2::activate::reset_session();
    ui2::consume::reset_session();
    ui2::read::reset_session();
    ui2::aim::reset_session();
    ui2::gear::reset_session();
    ui2::slash::reset_session();
    ui2::craft::reset_session();
    ui2::construction::reset_session();
    ui2::messages::reset_session();
    ui2::zone::reset_session();
    ui2::missions::reset_session();
    ui2::trade::reset_session();
    ui2::veh::reset_session();
    ui2::character::reset_session();
    ui2::world::reset_session();
    ui2::pickup_panel::reset_session();
    ui2::settings::reset_session();
}

auto has_pending_deferred_action() -> bool
{
    return ui2::shell::has_deferred_action() ||
           ui2::aim::has_deferred_action() ||
           ui2::consume::has_deferred_action() ||
           ui2::read::has_deferred_action() ||
           ui2::zone::has_deferred_action() ||
           ui2::gear::has_deferred_action() ||
           ui2::slash::has_deferred_action() ||
           ui2::messages::has_deferred_action() ||
           ui2::craft::has_deferred_action() ||
           ui2::construction::has_deferred_action() ||
           ui2::character::has_deferred_action() ||
           ui2::missions::has_deferred_action() ||
           ui2::trade::has_deferred_action() ||
           ui2::veh::has_deferred_action() ||
           ui2::world::has_request() ||
           ui2::pickup_panel::has_deferred_action() ||
           ui2::activate::has_deferred_action();
}

void draw()
{
    // Platform layer first: it owns navigation and consumes Escape before the
    // business windows draw their own frame.
    shell::draw();
    // PR-2A AIM-1: read-only real backpack window.
    ui2::aim::draw();
    // PR-3A: read-only worn/wielded equipment and nested containers.
    ui2::gear::draw();
    // 0.3 card 1: `/` dual-pane advanced inventory.
    ui2::slash::draw();
    // PR-4A: recipe browser with a direct path into the existing craft flow.
    ui2::craft::draw();
    // Phase B-3: construction browser with direct handoff to native tile placement.
    ui2::construction::draw();
    // PR-5A: read-only zone inspector with a deferred enable toggle.
    ui2::zone::draw();
    // Message history viewer with a mouse-driven list and detail pane.
    ui2::messages::draw();
    // World inspect: non-modal map selection plus a small action panel.
    ui2::world::draw();
    // P3 Missions: read-only mission tracker with instant active-mission switching.
    ui2::missions::draw();
    // P3 Trade: read-only trade valuation preview with legacy popup handoff.
    ui2::trade::draw();
    // P3 Vehicle: read-only nearby vehicle overview.
    ui2::veh::draw();
    // Stage 3 Character: read-only stats, skills, perks/traits, bionics, and effects.
    ui2::character::draw();
    // PR-6A: hover card for the tile under the game cursor.
    ui2::mapview::draw();
    // Stage 1b pickup reskin: same model and actions, drawn as an ImGui panel.
    ui2::pickup_panel::draw();
    // Phase B-2 activate/use item (`a`) panel.
    ui2::activate::draw();
    // E consume and R read panels.
    ui2::consume::draw();
    ui2::read::draw();
    // Settings overlay last: it floats above whichever panel is open and is the
    // one window both the shell bar and the item panel's F1 table open.
    ui2::settings::draw();
}

} // namespace ui2

#endif // TILES
