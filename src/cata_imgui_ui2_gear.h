#ifndef CATA_SRC_CATA_IMGUI_UI2_GEAR_H
#define CATA_SRC_CATA_IMGUI_UI2_GEAR_H

#if defined( TILES )

#include <optional>
#include <string>
#include <vector>

#include "aim_snapshot.h"

class Character;
class item;

namespace ui2
{
namespace gear
{

/// Structural key for one reachable container.
///
/// The root item is identified the same way the backpack rows are (owner source
/// plus content fingerprint, never a raw pointer), and nested containers by the
/// index path into the root's contents. Deferring an action with this key means
/// a deleted or replaced container fails to resolve instead of dereferencing a
/// dangling pointer.
struct container_key {
    aim_row_source root_source = aim_row_source::backpack;
    itype_id root_type;
    std::string root_fingerprint;
    std::vector<int> nested;   ///< indices into contents.all_items_top() per level
    std::string path;          ///< display only, never used for resolution
};

/// One reachable container (wielded, worn, backpack, or nested), used by the
/// backpack panel's inline "move into container" action.
struct container_target {
    item *ptr = nullptr;
    std::string path;
    container_key key;
};

/// Containers reachable from the character, in gear-row order, nested included.
auto container_targets( Character &you ) -> std::vector<container_target>;

/// Re-resolve a deferred key through container_targets(). Returns nothing when
/// the container was removed/replaced or when the key matches more than one
/// reachable container.
auto find_container_target( Character &you, const container_key &key ) ->
std::optional<container_target>;

/// Empty when `child` fits into `dest`; otherwise a player-facing reason.
auto container_rejection( const item &dest, const item &child ) -> std::string;

/// Move `child` into `dest` immediately. On failure adds the reason to messages
/// and returns false. Container/self/capacity checks run first.
auto move_item_to_container( Character &you, item &child, item &dest ) -> bool;

/// Take off a worn item and put it in the backpack, dropping the overflow.
auto take_off_to_backpack( Character &you, item &it ) -> bool;

/// Wear an item from the backpack, returning overflow to the backpack.
auto wear_from_backpack( Character &you, item &it ) -> bool;

/// True when the character's inventory can accept the detached item without
/// falling back to the map. Mirrors the checks used by i_add_or_drop().
bool can_add_to_inventory( const Character &you, const item &it );

/// Read-only worn/wielded equipment inspector, including nested containers.
void draw();
void toggle();
bool is_open();
void set_open( bool open );

/// True when a click queued an item-use request that the game loop still owes.
bool has_deferred_action();

/// Run the queued item-use request from `game::handle_action`, after the
/// ImGui frame has been presented and input returned to the game loop.
/// Returns true when a request was consumed (even if it proved stale).
bool take_deferred_action();

/// Clear raw item pointers and session-scoped notices across saves/new games.
void reset_session();

} // namespace gear
} // namespace ui2

#endif // TILES

#endif // CATA_SRC_CATA_IMGUI_UI2_GEAR_H
