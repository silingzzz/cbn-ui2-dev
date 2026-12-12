#pragma once
#ifndef CATA_SRC_AIM_SNAPSHOT_H
#define CATA_SRC_AIM_SNAPSHOT_H

#include <cstdint>
#include <string>
#include <vector>

#include "type_id.h"
#include "units.h"

class Character;
class item;

/// Where a row's item currently lives. Backpack rows can be moved to the map;
/// worn/wielded rows are shown so `i` can offer take-off/use/drop inline.
enum class aim_row_source : std::uint8_t {
    backpack,
    worn,
    wielded,
};

/// Why a remembered row could or could not be mapped back to one live item.
enum class aim_row_resolve_status : std::uint8_t {
    ok,
    stale,      ///< no live instance matches any more
    ambiguous,  ///< more than one live instance shares the fingerprint
};

/// Result of re-resolving a row. `live` is set only for `ok`; on `ambiguous`
/// `match_count` says how many indistinguishable instances exist.
struct aim_row_resolution {
    aim_row_resolve_status status = aim_row_resolve_status::stale;
    item *live = nullptr;
    int match_count = 0;
};

/// Structural identity for one carried item instance.
///
/// The engine has no per-instance item id and item containers reallocate
/// freely, so a deferred action cannot keep a raw pointer or trust a slot
/// index alone: two same-type instances shift when an earlier stack goes away.
/// Identity is therefore the owning source plus a fingerprint of the instance's
/// own state (type, birthday, damage, charges, favourite flag, item vars and
/// recursively its contents). Resolution matches the fingerprint against the
/// live inventory and refuses to act when more than one instance matches.
struct aim_item_identity {
    aim_row_source source = aim_row_source::backpack;
    itype_id type_id;
    std::string fingerprint;
};

/// PR-2A AIM-1: read-only snapshot of the player's carried items.
///
/// This layer deliberately holds NO item pointers: the game reallocates item
/// containers freely, so a snapshot only keeps lightweight display fields. The
/// UI rebuilds it every frame and resolves item details from the live inventory
/// inside that same frame.
struct aim_row {
    std::string name;          ///< item::tname()
    std::string category_id;   ///< item::get_category_id()
    std::string category_name; ///< item::get_category().name()
    itype_id type_id;          ///< stable to the *type* level, not per instance
    aim_row_source source = aim_row_source::backpack;
    int stack_index = 0;       ///< position of the stack inside Character::inv
    int source_index = -1;     ///< position inside worn/wielded for non-backpack
    aim_item_identity identity; ///< re-resolvable instance identity, no pointer
    int count = 0;             ///< items in the stack, or charges for charge items
    bool by_charges = false;
    units::mass weight = 0_gram;   ///< summed over the whole stack
    units::volume volume = 0_ml;   ///< summed over the whole stack
    /// Instance fingerprint with consumable state removed: charge counts,
    /// contents and rot. Only the UI uses it, to keep the same row selected
    /// after eating/drinking, filling/emptying or food ageing; deferred actions
    /// still resolve through `identity.fingerprint`.
    std::string selection_fingerprint;
};

struct aim_snapshot {
    std::vector<aim_row> rows;
    units::mass total_weight = 0_gram;
    units::volume total_volume = 0_ml;
    /// Incremented on every rebuild; lets the UI notice that its cached
    /// selection may no longer refer to the same thing.
    std::uint64_t build_id = 0;
};

/// Build the snapshot from the character's backpack, worn and wielded items.
/// Total weight/volume stay backpack-only so the panel keeps its original
/// "carried load" meaning.
aim_snapshot build_aim_snapshot( Character &who );

/// Fingerprint of one live item instance. Stable across frames as long as the
/// instance itself does not change; used instead of a pointer or slot index.
auto aim_item_fingerprint( const item &it ) -> std::string;

/// Selection key for a row. Backpack rows are keyed by their stack slot, so the
/// key survives a stack count change (moving/eating one item out); worn and
/// wielded rows add the instance fingerprint because each of them is one item.
/// Actions themselves always re-resolve through `identity.fingerprint`.
///
/// A carried backpack key is (source, type, slot), so on its own it cannot tell
/// "the same stack moved" from "a different stack of the same type slid into
/// that slot". The panel narrows that gap to fingerprint collisions with an
/// `aim_carried_selection` recorded when the row is selected: it keeps the
/// stack's member fingerprints plus the front's full identity and the stack
/// size, and `aim_anchor_selection` keeps, migrates or clears the selection
/// against them. Rows whose anchor fingerprints are identical (same birthday
/// empty/filled container, same-charge battery) cannot be told apart once their
/// structure changes, so they clear instead of guessing. The checked batch still
/// stores keys only (stage 2).
auto aim_row_key( const aim_row &row ) -> std::string;

/// Runtime record of one selected row's identity.
struct aim_carried_selection {
    std::string key;   ///< `aim_row_key` at selection time
    aim_row_source source = aim_row_source::backpack;
    itype_id type;
    /// Member multiset (sorted, duplicates kept) of the stack at selection time,
    /// built from the reduced selection fingerprint (charges/contents/rot
    /// dropped) so in-place changes keep the stack recognisable. A stack of two
    /// identical items therefore holds two entries. Captured when a row is
    /// selected and when the anchor re-records after a migration, never once per
    /// frame.
    std::vector<std::string> members;
    /// Full `aim_item_fingerprint` multiset of the same members (sorted,
    /// duplicates kept). Two colliding rows share the reduced fingerprints but
    /// not these, so an inline action can name the exact member it took out of
    /// the stack instead of letting the anchor re-identify a live row by slot.
    std::vector<std::string> member_identities;
    /// Full `identity.fingerprint` of the stack front at selection time. Unlike
    /// the member fingerprints this keeps charges/contents/rot, so a container
    /// that stays empty and one holding water do not look structurally equal.
    std::string front_identity;
    /// Stack size / charge count at selection time (the row's `count`).
    int count = 0;
    /// How many same-source, same-type rows had their front in `members` at
    /// selection time (always at least one: the selected row itself). A change
    /// here means a colliding row appeared or vanished, so the stack cannot be
    /// told apart any more. Kept records carry the live count, so it never goes
    /// stale while the row itself is unchanged.
    int member_rows = 0;
};

/// Capture a complete anchor record for `row` of `snap`.
auto aim_carried_selection_from( Character &who, const aim_snapshot &snap, const aim_row &row )
-> aim_carried_selection;

/// What an inline action did to one member of the selected stack. The call site
/// knows it because it held the live instance; the anchor turns it into "what
/// the stack must still hold" instead of guessing afterwards.
enum class aim_member_change : std::uint8_t {
    removed, ///< the instance left this stack (dropped, moved into a container)
    changed, ///< stayed, but its full identity changed (charge/contents/rot)
    moved,   ///< the instance left this stack for another row source (wear/take-off)
};

struct aim_member_mutation {
    /// Full `aim_item_fingerprint` taken before the action.
    std::string identity;
    /// Full `aim_item_fingerprint` taken after the action, when the instance is
    /// still carried and only its charge/contents/rot state or its itype changed.
    /// Empty when the instance left (whole-item consumption, drop, container
    /// transfer), so it can never claim a row the action really removed.
    ///
    /// This is the one piece of evidence restack cannot invalidate: eating or
    /// drinking rewrites the instance in place, then `inv.restack` re-sorts the
    /// whole inventory and may even split the stack into two rows. The slot key
    /// then names another row and the recorded member multiset no longer finds
    /// the split one, but the changed instance's new fingerprint still names it.
    /// A transform use action (`smart_phone` -> `smart_phone_flashlight`) also
    /// rewrites the itype of the same instance, so the anchor matches this
    /// fingerprint without requiring the type recorded before the action.
    std::string result_identity;
    aim_member_change change = aim_member_change::removed;
    /// Row source the instance moved to; only read for `moved`.
    aim_row_source destination = aim_row_source::backpack;
};

/// One anchor check. Empty `mutations` is the per-frame check; an inline action
/// adds the member changes it made.
struct aim_anchor_request {
    /// Borrowed, not copied: the panel owns this record and only ever replaces
    /// it with the record an `aim_anchor_result` carries, so it outlives the
    /// call. The per-frame path therefore copies the member multisets once (into
    /// the result the panel keeps) instead of twice more on the way in.
    const aim_carried_selection &selection;
    std::vector<aim_member_mutation> mutations;
};

enum class aim_anchor_status : std::uint8_t {
    none,      ///< no anchor recorded; nothing to validate
    kept,      ///< the same row, unchanged structure: stored record is reused
    migrated,  ///< the stack moved or changed; exactly one row holds a member
    gone,      ///< no live row holds a recorded member any more
    ambiguous, ///< several rows hold members, or a colliding row appeared/vanished
};

/// Result of re-validating a carried selection against a fresh snapshot.
struct aim_anchor_result {
    aim_anchor_status status = aim_anchor_status::none;
    int row = -1; ///< snapshot index to keep selected; -1 when cleared
    /// Record to keep. `kept` returns the input record with its collision count
    /// refreshed; `migrated` carries a freshly computed one. Empty when cleared.
    aim_carried_selection selection;
};

/// Decide where a selected row went.
///
/// ① The key still names a row and the row's own structure is unchanged (the
/// recorded front identity and count): keep it and return the stored record
/// with the live collision count. Only when the structure drifted does the
/// collision count decide — a change there means a colliding row appeared or
/// vanished, and the drifted row could be that other stack, so the selection
/// clears instead of guessing.
/// ② Otherwise the key is stale or the structure drifted with a stable
/// collision count. Exactly one same-source, same-type row whose front is a
/// recorded member adopts the selection and a fresh record is captured. Zero
/// rows means gone; more than one is a fingerprint collision and guessing would
/// select the wrong stack.
///
/// `mutations` is what an inline action did to the stack's members. It is
/// known at the call site, which held the live instance, so the action path
/// never has to re-identify a live row by fingerprint plus slot. With
/// mutations the stack keeps its selection as long as it still holds the
/// members the action left behind; a row whose members are gone never adopts it,
/// even when another stack of the same type slid into the freed slot. A
/// `changed` member that also carries its post-action fingerprint names its own
/// row directly: eating or drinking rewrites the instance in place and the
/// following restack may move the slot and split the stack, but the row whose
/// front now has that fingerprint is still the selected stack, so it wins over
/// the slot key and over the collision count. The `removed` branch, and a
/// `changed` branch without that fingerprint, additionally require the recorded
/// collision count to be unchanged, which is what stops eating or using the whole
/// selected item from handing the selection to a colliding row.
///
/// Known limitation (stage 2+): a replacement that happens outside this panel
/// within one frame — the selected instance disappears and another instance of
/// the same type and reduced shape takes its place with the collision count
/// unchanged (1 -> 1) — is indistinguishable from an in-place charge/contents
/// change on the same instance, because the snapshot keeps no instance id. Rule
/// ② then migrates onto that other row. Any external consumer of the same
/// inventory can trigger it between two panel frames (legacy inventory menu,
/// activity completion, crafting, item destruction); panel-run actions are
/// covered by the mutation path above.
auto aim_anchor_selection( Character &who, const aim_snapshot &snap,
                           const aim_anchor_request &request ) -> aim_anchor_result;

/// Resolve a row and report why it failed instead of collapsing "gone" and
/// "cannot tell apart" into one null pointer.
auto resolve_aim_row( Character &who, const aim_row &row ) -> aim_row_resolution;

/// Resolve a row back to its live item. Returns null when the row is stale or
/// when its fingerprint matches more than one instance (refuses to guess).
auto aim_row_item( Character &who, const aim_row &row ) -> item *;

/// Case-insensitive substring match on the display name. UTF-8 bytes that are
/// not ASCII are passed through untouched, so CJK still matches exactly.
auto aim_row_matches( const aim_row &row, const std::string &needle ) -> bool;

/// Indices of rows to display, grouped by category then sorted by name.
/// Empty category_id means "all categories".
auto aim_visible_rows( const aim_snapshot &snap, const std::string &category_id,
                       const std::string &needle ) -> std::vector<std::size_t>;

/// Rows the panel may draw, plus whether a search keyword narrowed them.
///
/// `filtering` is false whenever the keyword is blank, so the caller can tell
/// "the search excludes everything" apart from "this category is empty" and,
/// above all, never render an empty list for an empty keyword: an empty keyword
/// always yields the full snapshot, never a remembered match set.
struct aim_filter_view {
    std::vector<std::size_t> rows;
    bool filtering = false;
};

/// Apply the search box keyword to the snapshot. The keyword is trimmed, so a
/// box that only holds spaces is the same as an empty box (the full list).
auto aim_filter_rows( const aim_snapshot &snap, const std::string &category_id,
                      const std::string &needle ) -> aim_filter_view;

/// Clear the search box buffer in place. Returns true only when it still held
/// text, so calling it twice reports the second call as a no-op and leaves the
/// buffer empty either way. `capacity` is the full buffer size, INCLUDING the
/// terminator; the whole buffer is zeroed so no stale byte survives.
auto aim_search_clear( char *buffer, std::size_t capacity ) -> bool;

/// Move a keyboard list cursor by `delta` and clamp it into [0, count - 1].
/// An unset cursor (-1) lands on the first row. Returns -1 for an empty list.
/// Pure so the keyboard navigation rules can be regression-tested without a
/// live ImGui frame.
auto aim_clamp_cursor( int cursor, int delta, int count ) -> int;

/// Move the container picker's cursor. `count` is the number of destinations
/// that can actually accept the item, never the disabled ones, so the highlight
/// can never sit on a row Return would refuse. The picker keeps its own cursor
/// because it is opened from a button: ImGui's navigation starts outside a
/// mouse-opened popup, so the first Down was spent entering the popup and the
/// highlight appeared not to move at all.
auto aim_pick_cursor( int cursor, int delta, bool to_home, bool to_end, int count ) -> int;

/// True when the whole row rect [row_top, row_bottom] lies inside the visible
/// list viewport [view_top, view_bottom]. A mouse click on a row that is already
/// on screen must not scroll the list, otherwise the rows move under the
/// pointer and the next click lands on the freshly scrolled layout.
auto aim_row_fully_visible( float row_top, float row_bottom, float view_top,
                            float view_bottom ) -> bool;

/// Scroll anchor for a row selected from the keyboard: 0.5 (center) for an
/// ordinary row, 1.0 (bottom) for the last one so its inline action strip stays
/// inside the list. Pure so the rule can be regression-tested.
auto aim_row_scroll_anchor( int row, int last_row ) -> float;

/// Which part of the list the pointer's Y line belongs to. The aimhover trace
/// reports this so `row=-1` can never again be read as "the hit test is a few
/// rows off": the selected row's inline action strip and the disabled-reason
/// text under it are real, non-row zones.
enum class aim_list_zone : std::uint8_t {
    blank,        ///< no row and no strip on that line
    row,          ///< the row band itself (checkbox + name + weight)
    action_strip, ///< the selected row's inline action buttons
};

/// Pixel band one visible row occupies. `row_top .. row_bottom` is the whole
/// visual row (from the checkbox's top to the weight text's bottom);
/// `strip_top .. strip_bottom` is the *button group* of the inline action strip
/// that follows the selected row (empty, top >= bottom, for unselected rows);
/// `reason_top .. reason_bottom` is the "不可用：…" line under that button group,
/// a separate zone that the strip band never absorbs. `hit_top .. hit_bottom` is
/// the rectangle ImGui actually click-tests for that row's Selectable: it is what
/// the offset trace compares the pointer against, because only a pointer outside
/// this band can be "the hit test is off".
struct aim_row_band {
    int row = -1;
    float row_top = 0.0f;
    float row_bottom = 0.0f;
    float strip_top = 0.0f;
    float strip_bottom = 0.0f;
    float reason_top = 0.0f;
    float reason_bottom = 0.0f;
    float hit_top = 0.0f;
    float hit_bottom = 0.0f;
};

/// Where one row is drawn and where ImGui click-tests it.
///
/// A `Selectable` extends its item rectangle by half the item spacing on each
/// side (`IM_TRUNC(spacing * 0.5)` above, the remainder below) so adjacent
/// selectables tile without a dead line between them. `draw_*` is the row's
/// visual frame (checkbox included) and `hit_*` is the clickable band. Keeping
/// this arithmetic here is the point: the drawn band and the hit band are two
/// expressions, and a click on the drawn centre must land on the hit centre.
struct aim_row_hit {
    float draw_top = 0.0f;
    float draw_bottom = 0.0f;
    float hit_top = 0.0f;
    float hit_bottom = 0.0f;
};

/// Clickable band of a drawn row, mirroring how `Selectable` pads its box.
/// `hit_top = draw_top - trunc(spacing/2)` and
/// `hit_bottom = draw_bottom + (spacing - trunc(spacing/2))`, so the two bands
/// share a centre for every even spacing and differ by half a pixel for an odd
/// one. A caller that draws the Selectable at `[draw_top, draw_bottom]` and then
/// checks this band against `GetItemRectMin/Max()` proves that the pointer space
/// and the drawn space still agree.
auto aim_row_hit_band( float draw_top, float draw_height, float item_spacing_y ) -> aim_row_hit;

/// One row's inline block, split into the pieces a trace must be able to tell
/// apart: the row itself, the button group of its action strip and the
/// disabled-reason line below the buttons. The three bands never overlap, and a
/// strip never grows by the reason line, so a 26 px button row can no longer be
/// recorded (and reported) as 56 px tall.
struct aim_row_block {
    aim_row_hit row;
    float strip_top = 0.0f;
    float strip_bottom = 0.0f;
    float reason_top = 0.0f;
    float reason_bottom = 0.0f;
};

/// Lay out one row's block: the row band at `draw_top` / `row_height`, then an
/// optional button strip of `strip_height` and an optional reason line of
/// `reason_height`, each separated by `item_spacing_y`. A zone with a height of
/// zero keeps top == bottom == 0. `row` depends only on the row arguments, so the
/// row band and every row above it are independent of both strip heights.
auto aim_row_block_bands( float draw_top, float row_height, float item_spacing_y,
                          float strip_height, float reason_height ) -> aim_row_block;

/// Convert the rectangle ImGui submitted for a Selectable back into the row band
/// the user sees. This is the inverse of `aim_row_hit_band`: a Selectable pads
/// its item rectangle by `trunc(spacing/2)` above and the remainder below, so
/// subtracting FramePadding (what the trace used to do) produced a band that was
/// systematically short and never matched the model. `hit_top` / `hit_bottom`
/// are the submitted rectangle itself.
auto aim_row_draw_band( float item_min_y, float item_max_y, float item_spacing_y ) -> aim_row_hit;

/// One row's inputs to the per-frame assertion. `band` is the row the layout
/// meant to draw (built from the list cursor); `item_min_y` / `item_max_y` are
/// the Selectable rectangle ImGui actually submitted this frame. Keeping both
/// makes this a real "drawn rect vs table rect" comparison — passing the
/// submitted rect as both arguments compared a value with itself and could
/// never fail.
struct aim_row_check {
    aim_row_band band;
    float item_min_y = 0.0f;     ///< ImGui::GetItemRectMin().y of the Selectable
    float item_max_y = 0.0f;     ///< ImGui::GetItemRectMax().y of the Selectable
    float item_spacing_y = 0.0f; ///< the pad Selectable adds on both sides
    float row_height = 0.0f;
    float button_height = 0.0f;  ///< height of one action button
};

/// True when one recorded row block matches what was drawn. False means the row
/// band drifted from the Selectable ImGui submitted (the trace prints
/// `aimrect_check … ok=0`), the submitted rectangle does not carry exactly the
/// half-spacing pad, the strip band is not exactly one button row tall (a 56 px
/// strip over a 26 px button row folded in the reason line) or the strip and
/// reason bands overlap the row.
auto aim_row_block_ok( const aim_row_check &check ) -> bool;

/// Closed rectangle in screen space; used for the action strip's buttons.
struct aim_rect {
    float x0 = 0.0f;
    float y0 = 0.0f;
    float x1 = 0.0f;
    float y1 = 0.0f;
};

auto aim_rect_contains( const aim_rect &rect, float x, float y ) -> bool;
auto aim_rect_center_y( const aim_rect &rect ) -> float;

/// Clip `rect` to `viewport`. A rect that lies completely outside collapses to
/// a zero-area rectangle. The hit table stores clipped rectangles, so a row or
/// button that is half scrolled out of the list is only clickable in the part
/// the user can actually see.
auto aim_rect_clip( const aim_rect &rect, const aim_rect &viewport ) -> aim_rect;
auto aim_rect_is_empty( const aim_rect &rect ) -> bool;

/// One visible row as it was really drawn this frame. `rect` is the row's
/// clickable rectangle clipped to the list viewport; `row_key` is the stable
/// snapshot identity (`aim_row_key`), never a slot index or pointer.
struct aim_hit_row_rect {
    std::string row_key;
    aim_rect rect;
    bool visible = true;
    bool disabled = false;
};

/// One inline action button as it was really drawn this frame. `action_id` is a
/// stable ASCII id ("use", "eat", ...), not the localised label.
struct aim_hit_action_rect {
    std::string row_key;
    std::string action_id;
    aim_rect rect;
    bool enabled = true;
};

/// Every row and button rectangle that was drawn this frame. It is rebuilt on
/// each draw, so the scroll offset and the clip are already baked into `rect`;
/// nothing here replays a layout model.
struct aim_hit_table {
    std::vector<aim_hit_row_rect> rows;
    std::vector<aim_hit_action_rect> actions;
};

enum class aim_hit_kind : std::uint8_t {
    none,
    row,
    action,
};

/// Result of a table lookup. A disabled entry is still returned (so a trace can
/// name the target the pointer is over) but `aim_hit_target_activatable` is
/// false for it. `dy` is the pointer's Y minus this rectangle's centre.
struct aim_hit_target {
    aim_hit_kind kind = aim_hit_kind::none;
    std::string row_key;
    std::string action_id;
    aim_rect rect;
    bool enabled = true;
    float dy = 0.0f;
};

/// Resolve a pointer against the frame's recorded rectangles. Buttons are drawn
/// over their row, so an action wins an overlap; otherwise the result is the one
/// entry whose clipped rect contains the point. A gap, the blank area below the
/// list or a row that was clipped away returns `kind == none`.
auto aim_hit_test( const aim_hit_table &table, float x, float y ) -> aim_hit_target;

/// A press remembered for press/release pairing. It carries the identity, not
/// the rectangle: the release is looked up again in the release frame's table.
struct aim_hit_press {
    bool valid = false;
    aim_hit_kind kind = aim_hit_kind::none;
    std::string row_key;
    std::string action_id;
};

auto aim_hit_press_from( const aim_hit_target &target ) -> aim_hit_press;
auto aim_hit_target_activatable( const aim_hit_target &target ) -> bool;

/// True only when the release hits the same row/action identity as the press
/// and that entry is enabled. The release point was already resolved against
/// the release frame's table, so it lies inside the same identity's current
/// rectangle. Pressing one button and releasing over another never fires.
auto aim_hit_release_matches( const aim_hit_press &press, const aim_hit_target &release ) -> bool;

/// One raw left-button event in draw-space coordinates, captured at the SDL
/// layer. `down` is true for a press and false for a release.
struct aim_mouse_click {
    bool down = false;
    float x = 0.0f;
    float y = 0.0f;
};

/// Append one event to the buffer for the frame that is about to be drawn,
/// keeping at most `capacity` events (the oldest is dropped). The cap only
/// bounds one frame's burst; nothing is meant to survive the frame.
auto aim_click_push( std::vector<aim_mouse_click> &pending, bool down, float x, float y,
                     std::size_t capacity = 32 ) -> void;

/// Hand out the events that arrived since the previous frame, then always empty
/// the buffer. `list_drawn` is whether this frame actually built a hit table:
/// when the list was collapsed, hidden behind a resume/protection frame or
/// closed, the clicks are dropped instead of being replayed in a batch on the
/// next drawn frame. A click therefore never outlives its own frame, and the
/// first frame after the list appears starts with an empty buffer.
auto aim_click_take_frame( std::vector<aim_mouse_click> &pending, bool list_drawn )
-> std::vector<aim_mouse_click>;

/// Lay out one inline action strip left to right. `widths` is the measured width
/// of every button, so the result is exactly the button row ImGui draws; each
/// rect starts at `left + sum(widths + spacing_x)`. Pure so "the button centre
/// hits that button and not its neighbour" can be asserted without a frame.
auto aim_strip_button_rects( float left, float top, float height,
                             const std::vector<float> &widths, float spacing_x )
-> std::vector<aim_rect>;

/// Index of the button whose rect contains the point, -1 when none does. The
/// search covers the whole strip, so a point in the gap between two buttons is
/// reported as no button instead of silently snapping to a neighbour.
auto aim_hit_strip_button( float x, float y, const std::vector<aim_rect> &buttons ) -> int;

/// One row as the list draws it. `header_height` is the extra cursor advance
/// before the row (a category header plus the spacing after it), `height` the
/// drawn row band, `strip_height` the button group of the inline action strip
/// that follows the selected row and `reason_height` the disabled-reason line
/// under those buttons. The two inline heights are laid out separately; neither
/// is ever folded into `height`.
struct aim_list_row_spec {
    float header_height = 0.0f;
    float height = 0.0f;
    float strip_height = 0.0f;
    float reason_height = 0.0f;
};

/// One row's screen-space placement, derived from `aim_list_row_spec`.
struct aim_list_row_place {
    int row = -1;
    float draw_top = 0.0f;
    float draw_bottom = 0.0f;
    float hit_top = 0.0f;
    float hit_bottom = 0.0f;
    float strip_top = 0.0f;
    float strip_bottom = 0.0f;
    float reason_top = 0.0f;
    float reason_bottom = 0.0f;
};

/// Walk the list in draw order: header, row band, item spacing, then the action
/// strip's button group, its reason line (when the row has one) and the spacing
/// after each. `content_top` is the cursor Y the list starts at *after* the
/// window scroll was applied, so a scrolled list is modelled by passing its
/// shifted top and needs no separate offset maths. Every row's drawn band is
/// `height` tall and its hit band comes from `aim_row_hit_band()`, so the
/// returned places are the ruler the draw code checks itself against.
auto aim_list_layout( const std::vector<aim_list_row_spec> &rows, float content_top,
                      float item_spacing_y ) -> std::vector<aim_list_row_place>;

/// Row whose clickable band contains `y`; -1 for a gap, a strip or outside the
/// list. The result is an index into `places` (the order the rows were laid out
/// in), not a snapshot row id. Bands never overlap by construction, so a centre
/// click has one answer.
auto aim_hit_row( float y, const std::vector<aim_list_row_place> &places ) -> int;

/// Midpoint of one band; -1 for an empty or inverted band.
auto aim_band_center( float top, float bottom ) -> float;

struct aim_zone_hit {
    aim_list_zone zone = aim_list_zone::blank;
    int row = -1;
};

/// Classify a pointer Y against the drawn row bands. Edges are inclusive. Row
/// bands win over strips when a band overlaps (they should not).
auto aim_zone_at_y( float y, const std::vector<aim_row_band> &bands ) -> aim_zone_hit;

/// Decide whether a button activation has to be run from the press/release pair
/// the panel saw itself, because ImGui's own press→release sequence was lost.
/// `armed` means the press happened inside this button's rect; the fallback only
/// fires on a release inside the same rect and never when ImGui already
/// reported the press (so one click can never run an action twice).
auto aim_click_fallback( bool imgui_pressed, bool armed, bool released_inside,
                         bool enabled ) -> bool;

/// Decide whether Return may run the row's default action. Focus belongs to the
/// focused widget first: a navigation-focused action-strip button or any other
/// panel widget (search box, toolbar) keeps Return for itself. With no widget
/// focus at all (plain mouse use) the row default still works, and so does a
/// navigation-focused row.
auto aim_row_key_fallback_allowed( bool strip_button_focused, bool row_nav_focused,
                                   bool any_item_focused ) -> bool;

/// Category ids present in the snapshot, in first-seen order.
auto aim_categories( const aim_snapshot &snap ) -> std::vector<std::string>;

#endif // CATA_SRC_AIM_SNAPSHOT_H
