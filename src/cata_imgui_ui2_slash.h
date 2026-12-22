#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_SLASH_H
#define CATA_SRC_CATA_IMGUI_UI2_SLASH_H

#if defined( TILES )

#include <string>
#include <vector>

#include "cata_imgui_ui2_list.h"

namespace ui2
{
namespace slash
{

/// 0.3 card 1: `/` advanced inventory dual-pane panel.
void draw();

void toggle();
auto is_open() -> bool;
void set_open( bool open );

/// Queue the legacy advanced-inventory fallback. The panel's 旧版界面… control
/// calls this; the input loop then wakes game::handle_action() through
/// ui2::has_pending_deferred_action().
void request_legacy_fallback();

/// True when the panel queued the legacy advanced-inventory fallback.
bool has_deferred_action();

/// Run the queued legacy `/` screen from game::handle_action().
bool take_deferred_action();

/// Replace the legacy screen opener. Tests use this to verify the click ->
/// wake -> consume chain without entering the blocking native UI.
using legacy_opener = void ( * )();
void set_legacy_opener_for_test( legacy_opener opener );

/// Test hook: in-place panel state, used to assert the return-from-native
/// cleanup (stale checks and notice must not survive the old screen).
struct debug_state {
    std::vector<std::string> checked[2];
    std::string status;
    bool status_error = false;
    ui2::list::viewport viewport[2];
};
auto debug_state_for_test() -> debug_state;
/// Test hook: seed a pane's selection without driving the ImGui overlay.
void set_debug_checked_for_test( int pane, std::vector<std::string> keys );
/// Test hook: seed the shared list viewport used by one pane.
void set_debug_viewport_for_test( int pane, ui2::list::viewport viewport );
/// Test hook: run the exact page flip the list buttons use.
void debug_page_for_test( int pane, bool next, int total );
/// Test hook: replace the footer notice without executing a move.
void set_debug_status_for_test( std::string status, bool error );

/// Layout of the per-pane summary plus checked estimate. The estimate stays on
/// the summary line when both fit, otherwise it moves to its own wrapped line.
struct stats_layout_options {
    std::string summary;
    std::string estimate;
    float max_width = 0.0f;
    float gap = 0.0f;
    ui2::list::text_measure measure;
};
struct stats_layout {
    std::vector<ui2::list::text_line> summary_lines;
    std::vector<ui2::list::text_line> estimate_lines;
    bool estimate_inline = false;
};
auto layout_stats_lines( const stats_layout_options &opts ) -> stats_layout;

/// The strings and geometry the last draw() submitted, for truncation tests.
struct debug_render_state {
    std::vector<std::string> status_lines;
    float status_max_line_width = 0.0f;
    float status_available_width = 0.0f;
    float footer_height = 0.0f;
    struct pane_stats {
        std::string summary;
        std::string estimate;
        std::vector<std::string> summary_lines;
        std::vector<std::string> estimate_lines;
        bool estimate_inline = false;
        float available_width = 0.0f;
        float max_line_width = 0.0f;
    };
    pane_stats stats[2];
};
auto debug_last_render_for_test() -> debug_render_state;

/// Clear selection/notice state on a new game session.
void reset_session();

} // namespace slash
} // namespace ui2

#endif // TILES

#endif // CATA_SRC_CATA_IMGUI_UI2_SLASH_H
