#pragma once

#include <list>
#include <optional>
#include <string>
#include <vector>

#include "coordinates.h"
#include "item_stack.h"

class input_context;
class item;
class Character;
class JsonIn;
class JsonOut;
class map;

template<typename T>
class detached_ptr;

namespace pickup
{

struct pick_drop_selection;
struct pickup_pick_value;

enum class pickup_source : int;

/// Register the 18 PICKUP actions on a fresh input context. The legacy window
/// and the ImGui panel call this one function so their action set cannot drift.
auto register_actions( input_context &ctxt ) -> void;

/// The 54 characters row hotkeys are drawn from, in legacy order.
auto all_hotkey_chars() -> const std::string &;

/// True when the ImGui pickup panel can take over the legacy window.
auto uses_imgui_panel() -> bool;

#if defined( TILES )
/// What the caller knows when it chooses between the ImGui panel and the
/// legacy window. `panel_available` is the caller's gate answer, normally
/// `uses_imgui_panel()`; it is never a way to ignore the live overlay state.
struct imgui_panel_request {
    const std::vector<std::list<item_stack::iterator>> &rows;
    pickup_source source;
    std::optional<tripoint_bub_ms> starting_pos;
    bool panel_available = false;
};

/// Hand the pickup screen to the ImGui panel when `panel_available` says the
/// overlay can host it. Returns true when the panel took over; false means the
/// caller must draw the legacy window. This is the only place the branch is
/// chosen and the only place the overlay is raised.
auto try_open_imgui_panel( const imgui_panel_request &request ) -> bool;
#endif

/// Assign the pickup activity from an already built plan. Shared by the legacy
/// tail of the window and the ImGui panel's deferred confirm action.
auto assign_pickup_activity( const std::vector<pickup_pick_value> &pick_values,
                             const std::optional<tripoint_bub_ms> &starting_pos,
                             bool auto_resume ) -> void;

/// Run the immediate W/w path on the row's front item plus its children.
/// Returns true when the pickup happened (the caller must leave the screen).
auto execute_direct_action( const std::vector<item *> &locations, bool wear ) -> bool;

struct nearby_pickup_items {
    std::vector<item_stack::iterator> items;
    bool has_ground_items = false;
};

/**
 * Returns `false` if the player was presented a prompt and decided to cancel the pickup.
 * `true` in other cases.
 */
auto do_pickup( std::vector<pick_drop_selection> &targets, bool autopickup ) -> bool;
auto query_thief() -> bool;
auto nearby_items_for_pickup( const tripoint_bub_ms &center ) -> nearby_pickup_items;

enum from_where : int {
    from_cargo = 0,
    from_ground,
    prompt
};

/** Pick up items; 'g' or ',' or via examine() */
auto pick_up( const tripoint_bub_ms &p, int min, from_where get_items_from = prompt ) -> void;
/** Pick up items from the player's tile and every adjacent tile. */
auto pick_up_all_nearby() -> void;
/// Every item available at this tile: unsealed ground items plus the vehicle
/// CARGO part sharing the tile. Sealed ground tiles contribute no ground items
/// but still expose their vehicle cargo.
auto pickup_items_at( const tripoint_bub_ms &p ) -> std::vector<item *>;
/// Pick up every item returned by pickup_items_at(p) immediately. Returns true
/// when the tile has no available items left afterwards.
auto pick_up_all_at( const tripoint_bub_ms &p ) -> bool;
/** Determines the cost of moving an item by a character. */
auto cost_to_move_item( const Character &who, const item &it ) -> int;

/**
 * If character is handling a potentially spillable bucket, gracefully handle what
 * to do with the contents.
 *
 * Returns nullptr if we handled the container and the container if we chose to spill the
 * contents and the container still needs to be put somewhere.
 * @param c Character handling the spillable item
 * @param it item to handle
 * @param m map they are on
 */
auto handle_spillable_contents( Character &c, detached_ptr<item> &&it,
                                map &m ) -> detached_ptr<item>;
} // namespace pickup


