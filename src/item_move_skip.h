#pragma once
#ifndef CATA_SRC_ITEM_MOVE_SKIP_H
#define CATA_SRC_ITEM_MOVE_SKIP_H

#include <cstdint>

class Character;
class item;

/// Why the move-items activity refuses to move `it` for `who`. The activity and
/// any planner that feeds it must agree on this rule, so it lives in core and
/// both sides call it instead of duplicating the conditions.
enum class item_move_skip : std::uint8_t {
    none,
    liquid,    ///< liquids cannot be carried to the map as items
    not_owned, ///< owned by a faction that would object to the taking
};

auto item_move_skip_reason( const Character &who, const item &it ) -> item_move_skip;

#endif // CATA_SRC_ITEM_MOVE_SKIP_H
