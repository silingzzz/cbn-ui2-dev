#pragma once
#ifndef CATA_SRC_SLASH_INVENTORY_H
#define CATA_SRC_SLASH_INVENTORY_H

#include <optional>
#include <string>
#include <vector>

#include "cata_imgui_ui2_list.h"
#include "color.h"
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
    /// One reachable item container (worn/wielded/backpack or nested).
    container,
};

/// Where a container's root item is carried. The key intentionally ignores the
/// container's contents: a container pane stays on the same container while its
/// contents change in place, which a content fingerprint could not do.
enum class slash_container_root {
    backpack,
    worn,
    wielded,
};

/// One validated step of a nested container chain. The index alone is not an
/// identity: adding/removing a sibling shifts it, so every level also records
/// the exact item address, type and shell fingerprint captured with that index.
struct slash_container_level {
    /// Position inside the parent's all_items_top() at capture time.
    int index = -1;
    /// Exact instance captured at that position. Compared, never dereferenced,
    /// when the reference is resolved again.
    item *ptr = nullptr;
    itype_id type;
    /// Type, birthday and damage at capture time; rejects address reuse.
    std::string shell;
};

struct slash_container_ref {
    slash_container_root root = slash_container_root::backpack;
    itype_id root_type;
    /// Type, birthday and damage of the root item, i.e. stable instance state
    /// that does not change when its contents move in or out.
    std::string root_shell;
    /// Exact root instance captured with the reference.
    item *root_ptr = nullptr;
    /// One entry per nested level, root's direct children first. Resolution
    /// re-checks index, address, type and shell at every level and fails
    /// explicitly on any mismatch instead of redirecting to a sibling.
    std::vector<slash_container_level> chain;
    /// Type of the selected container, checked after walking `chain`.
    itype_id container_type;
    /// Display only, never used for resolution.
    std::string path;
};

struct slash_source {
    slash_source_kind kind = slash_source_kind::inventory;
    /// Only used by ground/vehicle sources; relative to the avatar.
    tripoint_rel_ms offset = tripoint_rel_ms::zero();
    /// Only used by the container source.
    slash_container_ref container;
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
    nc_color color = c_white;
    /// 0 for a row directly inside the source; >0 for rows inside a nested
    /// container. The UI uses the depth for indentation and the parent marker.
    int depth = 0;
    /// Snapshot row index of the enclosing container row, or -1.
    int parent_index = -1;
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

/// Project a snapshot row into the shared ui2::list sort key.
auto slash_sort_key( const slash_row &row ) -> ui2::list::sort_key;

/// Build a persistent container reference for a reachable container item.
/// Returns nothing when the item is not carried or cannot be named uniquely.
auto slash_container_ref_of( Character &who, item &container )
-> std::optional<slash_container_ref>;

/// Resolve a container reference against the live character. Every level is
/// re-validated (index, address, type, shell) on each use; any drift or removal
/// returns null so callers show "container invalid, select again" instead of
/// silently moving items into a same-type sibling.
auto slash_resolve_container( Character &who, const slash_container_ref &ref ) -> item *;

/// Structural equality; the display path is ignored.
auto slash_same_container( const slash_container_ref &a, const slash_container_ref &b ) -> bool;

auto slash_source_label( const slash_source &source ) -> std::string;

/// Build the rows for one pane. The snapshot is cheap and rebuilt every frame.
auto build_slash_snapshot( Character &who, const slash_source &source ) -> slash_snapshot;

/// Case-insensitive substring match on the display name.
auto slash_row_matches( const slash_row &row, const std::string &needle ) -> bool;

/// Move the requested rows from `from` to `to` immediately.
///
/// The whole selection is validated first (same source, capacity, liquids), so a
/// rejected batch leaves every item untouched. On success the panel rebuilds its
/// snapshots on the next frame and shows the new totals without closing.
///
/// A checked row is a whole stack, so this moves every item in it for every
/// destination, container included. The equipment window's "move into
/// container" moves one instance per click; the difference is deliberate (the
/// dual pane's existing contract is whole-row movement) and per-item quantity
/// control is stage 2. A single item, the common case, behaves identically.
auto slash_move_rows( Character &who, const slash_source &from, const slash_source &to,
                      const std::vector<slash_move_request> &requests ) -> slash_move_report;

/// Move every row currently present in `from` to `to`.
auto slash_move_all( Character &who, const slash_source &from, const slash_source &to )
-> slash_move_report;

#endif // CATA_SRC_SLASH_INVENTORY_H
