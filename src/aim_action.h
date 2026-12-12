#pragma once
#ifndef CATA_SRC_AIM_ACTION_H
#define CATA_SRC_AIM_ACTION_H

#include <array>
#include <cstdint>
#include <vector>

#include "coordinates.h"
#include "type_id.h"

class Character;
class item;

/// PR-2A AIM-2: one-to-N item move command.
///
/// This layer only builds the existing game activity request. Capacity, weight
/// and placement stay with `ACT_MOVE_ITEMS` when it runs, so the UI cannot fork
/// the rules. The two conditions the activity uses to drop an item outright
/// (liquid, owner that would object) are exposed through
/// `aim_move_skip_reason()` so a batch can count them instead of losing them
/// silently.
enum class aim_move_result {
    started,
    /// The stack slot no longer exists, is empty, or now holds another type.
    stale_selection,
};

struct aim_move_target {
    tripoint_rel_ms offset;
    const char *label;
};

struct aim_move_request {
    int stack_index = -1;
    itype_id type;
    int amount = 0;
};

/// One checked batch submission. `requests` holds only rows whose live instance
/// the identity rule can name uniquely; the skipped counts are reported in the
/// status line, so a batch never shrinks without saying so.
struct aim_batch_plan {
    std::vector<aim_move_request> requests;
    int total = 0;
    /// Largest `count` among the planned rows, used to clamp the amount field.
    int row_max = 0;
    int skipped_ambiguous = 0;
    int skipped_changed = 0;
    /// Checked rows that cannot be moved as a batch: not in the backpack.
    int skipped_unmovable = 0;
    /// Checked rows the move activity would silently drop: liquids and items
    /// owned by someone else. Counted here so the status line can say so.
    int skipped_liquid = 0;
    int skipped_owned = 0;
    auto empty() const -> bool { return requests.empty(); }
    auto skipped() const -> int {
        return skipped_ambiguous + skipped_changed + skipped_unmovable +
               skipped_liquid + skipped_owned;
    }
};

/// Why the move activity will not move `it` for `who`. The activity applies
/// these same rules when it runs, so a planner that skips such rows up front
/// never hands it an item it would drop without a word.
enum class aim_move_skip : std::uint8_t {
    none,
    liquid,    ///< liquids cannot be carried to the map as items
    not_owned, ///< owned by a faction that would object to the taking
};

auto aim_move_skip_reason( const Character &who, const item &it ) -> aim_move_skip;

/// The nine map tiles under and around the player, in screen order.
auto aim_move_targets() -> const std::array<aim_move_target, 9> &;

/// Move a batch of stacks out of the player's backpack to `dest`, relative to
/// the player. Each request is validated against the current inventory before
/// any pointer is put into the activity, so a stale batch is rejected as a
/// whole instead of half-starting.
///
/// Returns `started` after the activity has been assigned. The items are still
/// in the backpack until the game processes the activity.
auto aim_move_items( Character &who, const std::vector<aim_move_request> &requests,
                     tripoint_rel_ms dest ) -> aim_move_result;

/// Single-stack wrapper used by drag/drop and the row context menu.
auto aim_move_items( Character &who, int stack_index, const itype_id &type,
                     int amount, tripoint_rel_ms dest ) -> aim_move_result;

/// Convenience wrapper for `aim_move_items( ..., 1, ... )`.
auto aim_move_one( Character &who, int stack_index, const itype_id &type,
                   tripoint_rel_ms dest ) -> aim_move_result;

/// Ground-to-backpack pickup request.  The index/type pair is validated against
/// the map stack at execution time, mirroring the inventory requests above.
struct aim_ground_request {
    int stack_index = -1;
    itype_id type;
    int amount = 0;
};

enum class aim_pickup_result {
    started,
    stale_selection,
};

/// Assign `ACT_PICKUP` for items lying on `ground`.  Volume, weight, ownership
/// and thief prompts stay inside `pickup_activity_actor`; the UI only selects.
auto aim_pickup_items( Character &who, const tripoint_bub_ms &ground,
                       const std::vector<aim_ground_request> &requests ) -> aim_pickup_result;

#endif // CATA_SRC_AIM_ACTION_H
