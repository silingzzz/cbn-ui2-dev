#pragma once
#ifndef CATA_SRC_SLASH_INVENTORY_H
#define CATA_SRC_SLASH_INVENTORY_H

#include <string>
#include <vector>

#include "coordinates.h"
#include "type_id.h"
#include "units.h"

class Character;
class item;

/// 0.3 card 1: `/` advanced inventory dual-pane data layer.
///
/// The UI keeps only display fields and stable-ish row keys; item pointers are
/// resolved again from the live map/inventory in the same frame before a move.
/// This layer performs the move synchronously so the panel can refresh in place
/// instead of closing the overlay and waiting for an activity to run.

enum class slash_source_kind {
    inventory,
    ground,
    vehicle,
    /// AIM_ALL: the nine tiles around and under the avatar, aggregated.
    all_around,
    /// AIM_DRAGGED: the vehicle the avatar is currently grabbing.
    dragged_vehicle,
};

enum class slash_sort {
    name,
    weight,
    volume,
    count,
};

struct slash_source {
    slash_source_kind kind = slash_source_kind::inventory;
    /// Only used by ground/vehicle sources; relative to the avatar.
    tripoint_rel_ms offset = tripoint_rel_ms::zero();
};

struct slash_row {
    std::string name;
    std::string category_id;
    std::string category_name;
    /// Non-empty for the AIM_ALL aggregate, where the row also says which of
    /// the nine tiles it comes from.
    std::string origin_label;
    itype_id type_id;
    /// Index of the stack inside the resolved source. Stable only for the frame
    /// that built the snapshot.
    int stack_index = -1;
    int count = 0;
    bool by_charges = false;
    units::mass weight = 0_gram;
    units::volume volume = 0_ml;
};

struct slash_snapshot {
    std::vector<slash_row> rows;
    units::mass total_weight = 0_gram;
    units::volume total_volume = 0_ml;
    bool available = true;
    std::string label;
    std::string problem;
};

enum class slash_move_status {
    ok,
    no_selection,
    stale_selection,
    same_source,
    not_available,
    overweight,
    overvolume,
    no_space,
    liquid,
    /// Destination tile or item flags (DESTROY_ITEM, NO_DROP, DESTROY_ON_DROP)
    /// reject the drop before anything is detached.
    no_drop,
};

struct slash_move_request {
    std::string key;
};

struct slash_move_report {
    slash_move_status status = slash_move_status::ok;
    int moved = 0;
    std::string message;
};

/// Stable identity for a row inside one snapshot: category|type|stack slot.
auto slash_row_key( const slash_row &row ) -> std::string;

auto slash_source_label( const slash_source &source ) -> std::string;

/// Build the rows for one pane. The snapshot is cheap and rebuilt every frame.
auto build_slash_snapshot( Character &who, const slash_source &source ) -> slash_snapshot;

/// Case-insensitive substring match on the display name.
auto slash_row_matches( const slash_row &row, const std::string &needle ) -> bool;

/// Indices of rows to display after filtering and sorting.
auto slash_visible_rows( const slash_snapshot &snap, const std::string &needle,
                         slash_sort order ) -> std::vector<std::size_t>;

/// Move the requested rows from `from` to `to` immediately.
///
/// The whole selection is validated first (same source, capacity, liquids), so a
/// rejected batch leaves every item untouched. On success the panel rebuilds its
/// snapshots on the next frame and shows the new totals without closing.
auto slash_move_rows( Character &who, const slash_source &from, const slash_source &to,
                      const std::vector<slash_move_request> &requests ) -> slash_move_report;

/// Move every row currently present in `from` to `to`.
auto slash_move_all( Character &who, const slash_source &from, const slash_source &to )
-> slash_move_report;

#endif // CATA_SRC_SLASH_INVENTORY_H
