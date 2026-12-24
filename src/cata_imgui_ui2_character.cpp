#if defined( TILES )
#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>
#endif

#include "cata_imgui_ui2_character.h"

#if defined( TILES )

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <optional>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

#include "avatar.h"
#include "bionics.h"
#include "bionics_ui.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_layout.h"
#include "cata_imgui_ui2_list.h"
#include "cata_imgui_ui2_shell.h"
#include "character_display.h"
#include "effect.h"
#include "game.h"
#include "mutation.h"
#include "mutation_ui.h"
#include "options.h"
#include "perk.h"
#include "skill.h"
#include "string_formatter.h"
#include "translations.h"
#include "units.h"

namespace
{

enum class deferred_kind {
    none,
    legacy_info,
    bionics,
    mutations,
    perks,
    toggle_bionic,
    toggle_mutation,
};

bool g_open = false;
deferred_kind g_deferred = deferred_kind::none;
bionic_id g_pending_bionic = bionic_id::NULL_ID();
trait_id g_pending_mutation = trait_id::NULL_ID();
ui2::character::tab_kind g_tab = ui2::character::tab_kind::stats;
bool g_request_tab_select = false;
bool g_only_trained_skills = false;
char g_filter[64] = "";

std::vector<ui2::character::row_info> g_rows;
std::vector<int> g_visible;
ui2::character::tab_kind g_applied_tab = ui2::character::tab_kind::stats;
std::string g_applied_filter;
bool g_applied_only_trained = false;
ui2::list::viewport g_viewport;
ui2::character::focus_slot g_focus = ui2::character::focus_slot::list;
bool g_focus_sync = false;

// F1 key table: an ImGui modal owned by this panel, mirroring messages/trade.
bool g_help_open = false;
bool g_help_open_requested = false;
bool g_help_close_requested = false;
ImGuiID g_help_popup_id = 0;

// Set when a navigation key moves the selection: only then does the list scroll
// the selected row into view, so F1/Escape keep the player's scroll position.
bool g_scroll_to_selection = false;
float g_list_scroll_y = 0.0f;
int g_list_page_size = 0;
bool g_drawn_focus_ring = false;
std::string g_keybar_shown;
std::vector<ui2::character::switch_rect> g_switch_rects;

auto contains_ci( const std::string &haystack, const std::string &needle ) -> bool
{
    if( needle.empty() ) {
        return true;
    }
    const auto it = std::search( haystack.begin(), haystack.end(),
                                 needle.begin(), needle.end(),
    []( char a, char b ) {
        return std::tolower( static_cast<unsigned char>( a ) ) ==
               std::tolower( static_cast<unsigned char>( b ) );
    } );
    return it != haystack.end();
}

auto popup_open_by_id( ImGuiID id ) -> bool
{
    return id != 0 && ImGui::GetCurrentContext() != nullptr &&
           ImGui::IsPopupOpen( id, ImGuiPopupFlags_AnyPopupLevel );
}

auto help_layer_open() -> bool
{
    return g_help_open || popup_open_by_id( g_help_popup_id );
}

auto effect_has_real_bodypart( const bodypart_str_id &bp ) -> bool
{
    return bp.is_valid() && bp != bodypart_str_id::NULL_ID();
}

auto effect_row_key( const efftype_id &id, const bodypart_str_id &bp ) -> std::string
{
    std::string key = "effect:" + id.str();
    if( effect_has_real_bodypart( bp ) ) {
        key += "@" + bp.str();
    }
    return key;
}

auto build_skill_rows() -> std::vector<ui2::character::row_info>
{
    std::vector<ui2::character::row_info> rows;
    if( g == nullptr ) {
        return rows;
    }
    avatar &you = get_avatar();
    const std::vector<const Skill *> sorted_skills = Skill::get_skills_sorted_by(
    []( const Skill & a, const Skill & b ) {
        return a.name() < b.name();
    } );
    rows.reserve( sorted_skills.size() );
    for( const Skill *sk : sorted_skills ) {
        if( sk == nullptr ) {
            continue;
        }
        const skill_id id = sk->ident();
        const int lvl = you.get_skill_level( id );
        const bool training = you.get_skill_level_object( id ).isTraining();
        const int pct = you.get_skill_level_object( id ).exercise();
        ui2::character::row_info row;
        row.kind = ui2::character::row_kind::skill;
        row.key = id.str();
        row.name = sk->name();
        row.meta = string_format( "Lv %d (%d%%)", lvl, pct );
        row.suffix = training ? "[训练中]" : "[已暂停]";
        row.switchable = true;
        row.enabled = training;
        row.level = lvl;
        rows.push_back( std::move( row ) );
    }
    return rows;
}

auto build_trait_rows() -> std::vector<ui2::character::row_info>
{
    std::vector<ui2::character::row_info> rows;
    if( g == nullptr ) {
        return rows;
    }
    const avatar &you = get_avatar();
    std::vector<perk_id> perks = you.get_perks();
    std::sort( perks.begin(), perks.end(), []( const perk_id & lhs, const perk_id & rhs ) {
        const std::string lname = lhs.obj().get_name();
        const std::string rname = rhs.obj().get_name();
        return lname != rname ? lname < rname : lhs.str() < rhs.str();
    } );
    for( const perk_id &pk : perks ) {
        ui2::character::row_info row;
        row.kind = ui2::character::row_kind::perk;
        row.key = "perk:" + pk.str();
        row.name = pk.obj().get_name();
        row.meta = _( "专长" );
        row.switchable = false;
        row.enabled = false;
        rows.push_back( std::move( row ) );
    }
    std::vector<trait_id> muts = you.get_mutations( false );
    std::sort( muts.begin(), muts.end(), []( const trait_id & lhs, const trait_id & rhs ) {
        const std::string lname = lhs.obj().name();
        const std::string rname = rhs.obj().name();
        return lname != rname ? lname < rname : lhs.str() < rhs.str();
    } );
    for( const trait_id &mut : muts ) {
        const mutation_branch &mdata = mut.obj();
        const bool active = you.has_active_mutation( mut );
        ui2::character::row_info row;
        row.kind = ui2::character::row_kind::mutation;
        row.key = "trait:" + mut.str();
        row.name = mdata.name();
        row.meta = _( "变异" );
        if( mdata.activated ) {
            row.suffix = active ? "[开启]" : "[关闭]";
            row.switchable = true;
            row.enabled = active;
        } else {
            row.suffix = "[被动]";
            row.switchable = false;
            row.enabled = false;
        }
        rows.push_back( std::move( row ) );
    }
    return rows;
}

auto build_bionic_rows() -> std::vector<ui2::character::row_info>
{
    std::vector<ui2::character::row_info> rows;
    if( g == nullptr ) {
        return rows;
    }
    const avatar &you = get_avatar();
    rows.reserve( you.my_bionics->size() );
    for( const bionic &bio : *you.my_bionics ) {
        const bionic_data &bdata = bio.info();
        ui2::character::row_info row;
        row.kind = ui2::character::row_kind::bionic;
        row.key = bio.id.str();
        row.name = bdata.name.translated();
        if( bdata.activated ) {
            row.suffix = bio.powered ? "[开启]" : "[关闭]";
            row.switchable = true;
            row.enabled = bio.powered;
        } else {
            row.suffix = "[被动]";
            row.switchable = false;
            row.enabled = false;
        }
        rows.push_back( std::move( row ) );
    }
    return rows;
}

auto build_effect_rows() -> std::vector<ui2::character::row_info>
{
    std::vector<ui2::character::row_info> rows;
    if( g == nullptr ) {
        return rows;
    }
    const avatar &you = get_avatar();
    const effects_map effects = you.get_all_effects();
    for( const auto &elem : effects ) {
        for( const auto &bp_eff : elem.second ) {
            const effect &eff = bp_eff.second;
            ui2::character::row_info row;
            row.kind = ui2::character::row_kind::effect;
            row.key = effect_row_key( eff.get_id(), bp_eff.first );
            row.name = eff.disp_name();
            row.meta = effect_has_real_bodypart( bp_eff.first ) ?
                       bp_eff.first->name.translated() : std::string();
            row.switchable = false;
            row.enabled = false;
            rows.push_back( std::move( row ) );
        }
    }
    std::sort( rows.begin(), rows.end(), []( const ui2::character::row_info &lhs,
    const ui2::character::row_info &rhs ) {
        return lhs.name != rhs.name ? lhs.name < rhs.name : lhs.key < rhs.key;
    } );
    return rows;
}

auto build_source_rows( ui2::character::tab_kind tab ) -> std::vector<ui2::character::row_info>
{
    switch( tab ) {
        case ui2::character::tab_kind::skills:
            return build_skill_rows();
        case ui2::character::tab_kind::traits:
            return build_trait_rows();
        case ui2::character::tab_kind::bionics:
            return build_bionic_rows();
        case ui2::character::tab_kind::effects:
            return build_effect_rows();
        case ui2::character::tab_kind::stats:
        default:
            return {};
    }
}

auto filter_indices_for( ui2::character::tab_kind tab,
                         const std::vector<ui2::character::row_info> &rows ) -> std::vector<int>
{
    const std::string query( g_filter );
    return ui2::list::filtered_indices( rows.size(),
    [&tab, &rows, &query]( size_t index ) {
        const ui2::character::row_info &row = rows[index];
        if( tab == ui2::character::tab_kind::skills && g_only_trained_skills &&
            row.level <= 0 ) {
            return false;
        }
        return contains_ci( row.name, query );
    } );
}

auto filtered_rows_for( ui2::character::tab_kind tab ) -> std::vector<ui2::character::row_info>
{
    const std::vector<ui2::character::row_info> source = build_source_rows( tab );
    const std::vector<int> indices = filter_indices_for( tab, source );
    return indices
           | std::views::transform( [&source]( int index ) -> ui2::character::row_info {
        return source[static_cast<size_t>( index )];
    } )
           | std::ranges::to<std::vector>();
}

auto selected_row_internal() -> std::optional<ui2::character::row_info>
{
    const int source = ui2::list::true_index( g_visible, g_viewport.selected );
    if( source < 0 || source >= static_cast<int>( g_rows.size() ) ) {
        return std::nullopt;
    }
    return g_rows[static_cast<size_t>( source )];
}

auto context_from_state() -> ui2::character::keybar_context
{
    ui2::character::keybar_context context;
    context.has_list = g_tab != ui2::character::tab_kind::stats;
    context.has_rows = !g_visible.empty();
    if( const std::optional<ui2::character::row_info> row = selected_row_internal() ) {
        context.selected_switchable = row->switchable;
    }
    context.filter_focused = g_focus == ui2::character::focus_slot::filter;
    context.help_open = help_layer_open();
    context.focus = g_focus;
    return context;
}

auto sync_state() -> void
{
    if( g == nullptr ) {
        g_rows.clear();
        g_visible.clear();
        g_applied_tab = g_tab;
        g_applied_filter.clear();
        g_applied_only_trained = false;
        ui2::list::reset_view( g_viewport );
        return;
    }
    std::vector<ui2::character::row_info> next_rows = build_source_rows( g_tab );
    std::vector<int> next_visible = filter_indices_for( g_tab, next_rows );
    const std::string query( g_filter );
    const bool tab_changed = g_tab != g_applied_tab;
    const bool query_changed = query != g_applied_filter ||
                               g_only_trained_skills != g_applied_only_trained;
    const bool reset_requested = tab_changed || query_changed;
    const int old_source = ui2::list::true_index( g_visible, g_viewport.selected );
    const bool visible_changed = next_visible != g_visible;
    if( visible_changed || reset_requested ) {
        if( reset_requested ) {
            // A tab switch or a new filter must never carry the previous
            // tab's selection or page start into the new row set.
            g_visible = std::move( next_visible );
            g_rows = std::move( next_rows );
            g_applied_tab = g_tab;
            g_applied_filter = query;
            g_applied_only_trained = g_only_trained_skills;
            ui2::list::reset_view( g_viewport );
            // The bionics tab commonly starts with a passive implant such as
            // power storage. Landing the list cursor on the first row that
            // actually has an inline switch makes Tab reach that switch in one
            // step instead of skipping row_switch and wrapping to the filter.
            if( g_tab == ui2::character::tab_kind::bionics ) {
                for( size_t display = 0; display < g_visible.size(); ++display ) {
                    const auto source = g_visible[display];
                    if( source >= 0 && source < static_cast<int>( g_rows.size() ) &&
                        g_rows[static_cast<size_t>( source )].switchable ) {
                        g_viewport.selected = static_cast<int>( display );
                        if( g_viewport.maxitems > 0 ) {
                            const auto page = g_viewport.maxitems;
                            g_viewport.start = ( g_viewport.selected / page ) * page;
                            ui2::list::clamp_view( g_viewport, g_visible.size() );
                        } else {
                            // The first layout pass has not measured the page
                            // yet; keep row 0 visible and let that pass clamp
                            // against the real page size.
                            g_viewport.start = 0;
                        }
                        return;
                    }
                }
            }
            ui2::list::clamp_view( g_viewport, g_visible.size() );
            return;
        }
        const bool preserve_source = old_source >= 0;
        g_visible = std::move( next_visible );
        g_applied_tab = g_tab;
        g_applied_filter = query;
        g_applied_only_trained = g_only_trained_skills;
        int display = -1;
        if( preserve_source ) {
            const auto found = std::ranges::find( g_visible, old_source );
            if( found != g_visible.end() ) {
                display = static_cast<int>( found - g_visible.begin() );
            }
        }
        if( display < 0 ) {
            if( g_visible.empty() ) {
                g_rows = std::move( next_rows );
                ui2::list::reset_view( g_viewport );
                return;
            }
            display = 0;
            ui2::list::reset_view( g_viewport );
        }
        g_viewport.selected = display;
        if( display == 0 ) {
            const int page = std::max( 1, g_viewport.maxitems );
            g_viewport.start = ( display / page ) * page;
        }
        g_rows = std::move( next_rows );
        ui2::list::clamp_view( g_viewport, g_visible.size() );
    } else {
        g_rows = std::move( next_rows );
        g_applied_tab = g_tab;
        g_applied_filter = query;
        g_applied_only_trained = g_only_trained_skills;
        if( g_visible.empty() ) {
            g_viewport.selected = 0;
            g_viewport.start = 0;
        } else {
            ui2::list::clamp_view( g_viewport, g_visible.size() );
        }
    }
}

auto switch_tab_delta( int delta ) -> bool
{
    const int count = static_cast<int>( ui2::character::tab_kind::effects ) + 1;
    int index = ( static_cast<int>( g_tab ) + delta ) % count;
    if( index < 0 ) {
        index += count;
    }
    const ui2::character::tab_kind next = static_cast<ui2::character::tab_kind>( index );
    if( next == g_tab ) {
        return false;
    }
    g_tab = next;
    g_request_tab_select = true;
    g_scroll_to_selection = false;
    sync_state();
    return true;
}

auto ensure_focus_valid() -> void
{
    const ui2::character::keybar_context context = context_from_state();
    if( !ui2::character::focus_enabled( g_focus, context ) ) {
        g_focus = context.has_list ? ui2::character::focus_slot::list :
                  ui2::character::focus_slot::top;
        g_focus_sync = true;
    }
}

auto clear_layer_state() -> void
{
    g_help_open = false;
    g_help_open_requested = false;
    g_help_close_requested = false;
    g_help_popup_id = 0;
    g_keybar_shown.clear();
    g_scroll_to_selection = false;
    g_focus_sync = false;
}

auto queue_row_toggle( const ui2::character::row_info &row ) -> bool
{
    switch( row.kind ) {
        case ui2::character::row_kind::skill:
            // Skill training is a plain state flag with no legacy UI loop.
            return ui2::character::toggle_skill_training( skill_id( row.key ) );
        case ui2::character::row_kind::bionic:
            g_pending_bionic = bionic_id( row.key );
            g_deferred = deferred_kind::toggle_bionic;
            return true;
        case ui2::character::row_kind::mutation: {
            const std::string prefix = "trait:";
            if( row.key.starts_with( prefix ) ) {
                g_pending_mutation = trait_id( row.key.substr( prefix.size() ) );
                g_deferred = deferred_kind::toggle_mutation;
                return true;
            }
            return false;
        }
        case ui2::character::row_kind::perk:
        case ui2::character::row_kind::effect:
        default:
            return false;
    }
}

auto draw_rect_ring( const ImVec2 &min, const ImVec2 &max ) -> void
{
    ImGui::GetWindowDrawList()->AddRect(
        ImVec2( min.x - 2.0f, min.y - 2.0f ),
        ImVec2( max.x + 2.0f, max.y + 2.0f ),
        ImGui::GetColorU32( ImVec4( 1.0f, 0.78f, 0.25f, 1.0f ) ), 2.0f, 0, 2.0f );
    g_drawn_focus_ring = true;
}

auto draw_focus_ring( bool focused ) -> void
{
    if( !focused ) {
        return;
    }
    draw_rect_ring( ImGui::GetItemRectMin(), ImGui::GetItemRectMax() );
}

auto bar_action_for( const ui2::character::key_entry &entry,
                     const ui2::character::keybar_context &context ) -> std::string
{
    if( entry.id == ui2::character::key_id::activate_focus ) {
        if( context.focus == ui2::character::focus_slot::top ) {
            return _( "切页签" );
        }
        if( context.focus == ui2::character::focus_slot::row_switch ) {
            return _( "开关" );
        }
        if( context.focus == ui2::character::focus_slot::legacy ) {
            return _( "旧版" );
        }
    }
    if( entry.id == ui2::character::key_id::dismiss ) {
        if( context.help_open ) {
            return _( "关闭键位表" );
        }
        if( context.filter_focused ) {
            return _( "退出过滤" );
        }
    }
    return entry.bar_action;
}

auto row_cells_for( const ui2::character::row_info &row ) -> ui2::list::row_cells
{
    ui2::list::row_cells cells;
    if( row.kind == ui2::character::row_kind::skill ) {
        cells.letter = ui2::list::letter_cell( row.enabled ? "[x]" : "[ ]" );
    }
    cells.name = row.name;
    cells.meta = row.meta;
    cells.suffix = row.suffix;
    return cells;
}

auto empty_state_for_tab() -> std::string
{
    switch( g_tab ) {
        case ui2::character::tab_kind::skills:
            return _( "没有符合条件的技能。" );
        case ui2::character::tab_kind::traits:
            return g_rows.empty() ? _( "当前无专长或特质。" ) : _( "没有符合条件的专长或特质。" );
        case ui2::character::tab_kind::bionics:
            return g_rows.empty() ? _( "当前未安装任何生化义体。" ) :
                   _( "没有符合条件的义体。" );
        case ui2::character::tab_kind::effects:
            return g_rows.empty() ? _( "当前没有生效的状态效果。" ) :
                   _( "没有符合条件的状态效果。" );
        case ui2::character::tab_kind::stats:
        default:
            return {};
    }
}

void draw_stat_row( const char *label, int cur, int base )
{
    if( cur > base ) {
        ImGui::TextColored( ImVec4( 0.45f, 0.92f, 0.55f, 1.0f ),
                            "%s：%d (基础 %d)", label, cur, base );
    } else if( cur < base ) {
        ImGui::TextColored( ImVec4( 1.0f, 0.55f, 0.45f, 1.0f ),
                            "%s：%d (基础 %d)", label, cur, base );
    } else {
        ImGui::Text( "%s：%d (基础 %d)", label, cur, base );
    }
}

void draw_stats_tab( const avatar &you )
{
    const ui2::character::stats_snapshot snap = ui2::character::read_stats_snapshot();

    ImGui::TextColored( ImVec4( 0.65f, 0.88f, 1.0f, 1.0f ), "基础属性" );
    draw_stat_row( "力量", snap.str, snap.str_base );
    draw_stat_row( "敏捷", snap.dex, snap.dex_base );
    draw_stat_row( "智力", snap.intel, snap.intel_base );
    draw_stat_row( "感知", snap.per, snap.per_base );

    ImGui::Separator();
    ImGui::TextColored( ImVec4( 0.65f, 0.88f, 1.0f, 1.0f ), "即时状态" );
    ImGui::Text( "速度：%d  │  痛感：%d  │  耐力：%d / %d",
                 snap.speed, snap.pain, snap.stamina, snap.stamina_max );
    ImGui::Text( "负重：%.1f / %.1f kg  │  体积：%.2f / %.2f L",
                 static_cast<double>( units::to_gram( you.weight_carried() ) ) / 1000.0,
                 static_cast<double>( units::to_gram( you.weight_capacity() ) ) / 1000.0,
                 static_cast<double>( units::to_milliliter( you.volume_carried() ) ) / 1000.0,
                 static_cast<double>( units::to_milliliter( you.volume_capacity() ) ) / 1000.0 );
    if( snap.max_power_kj > 0 ) {
        ImGui::Text( "义体能量：%d / %d kJ", snap.power_kj, snap.max_power_kj );
    } else {
        ImGui::TextDisabled( "义体能量：无储能" );
    }

    ImGui::Separator();
    ImGui::TextColored( ImVec4( 0.65f, 0.88f, 1.0f, 1.0f ), "部位生命值" );
    for( const auto &bp : you.get_body() ) {
        const int hp = bp.second.get_hp_cur();
        const int max_hp = bp.second.get_hp_max();
        ImGui::BulletText( "%s：%d / %d", bp.first->name.translated().c_str(), hp, max_hp );
    }
}

void draw_list_pane( float list_width, float list_height )
{
    if( !ImGui::BeginChild( "##char_list", ImVec2( list_width, list_height ), true,
                            ImGuiWindowFlags_NoNavInputs ) ) {
        ImGui::EndChild();
        return;
    }
    if( g_visible.empty() ) {
        ImGui::PushTextWrapPos( 0.0f );
        ImGui::TextDisabled( "%s", empty_state_for_tab().c_str() );
        ImGui::PopTextWrapPos();
    } else {
        const int start = g_viewport.start;
        const int limit = g_viewport.visible_end( g_visible.size() );
        const float row_width = ImGui::GetContentRegionAvail().x;
        const ImGuiStyle &style = ImGui::GetStyle();
        bool row_toggled = false;
        for( int current = start; current < limit; ++current ) {
            const int source = ui2::list::true_index( g_visible, current );
            if( source < 0 || source >= static_cast<int>( g_rows.size() ) ) {
                continue;
            }
            const ui2::character::row_info &row = g_rows[static_cast<size_t>( source )];
            const bool is_selected = g_viewport.selected == current;
            ui2::list::row_cells cells = row_cells_for( row );
            const bool has_switch = row.switchable && !row.suffix.empty();
            const float switch_width = has_switch ?
                                       ImGui::CalcTextSize( row.suffix.c_str() ).x +
                                       style.FramePadding.x * 2.0f + 2.0f : 0.0f;
            const float select_width = has_switch ?
                                       std::max( 1.0f, row_width - switch_width - style.ItemSpacing.x ) :
                                       row_width;
            if( has_switch ) {
                // The switch is a real button to the right of the row, so the
                // row Selectable and the switch never overlap in hit testing
                // and a mouse click can only trigger the control it hit.
                cells.suffix.clear();
            }
            const ui2::list::row_colors colors =
                ui2::list::colors_for( is_selected, row.enabled ? c_light_green : c_white,
                                       false, false, false, false );
            const ImVec2 row_pos = ImGui::GetCursorScreenPos();
            const ui2::list::row_event event =
                ui2::list::draw_row( current, select_width, is_selected, cells, colors );
            if( is_selected && g_focus == ui2::character::focus_slot::list ) {
                draw_focus_ring( true );
            }
            const ImVec2 row_item_min = ImGui::GetItemRectMin();
            const ImVec2 row_item_max = ImGui::GetItemRectMax();
            const float row_item_height = std::max( 1.0f, row_item_max.y - row_item_min.y );
            if( event.clicked ) {
                g_viewport.selected = current;
                g_focus = ui2::character::focus_slot::list;
            }
            if( has_switch ) {
                const float switch_x = row_pos.x + row_width - switch_width;
                ImGui::SetCursorScreenPos( ImVec2( switch_x, row_item_min.y ) );
                ImGui::PushID( source );
                ImGui::PushStyleVar( ImGuiStyleVar_FramePadding,
                                     ImVec2( style.FramePadding.x, 0.0f ) );
                const std::string switch_label = row.suffix + "###char_row_switch";
                const bool switch_clicked = ImGui::Button( switch_label.c_str(),
                                           ImVec2( switch_width, row_item_height ) );
                {
                    const ImVec2 min = ImGui::GetItemRectMin();
                    const ImVec2 max = ImGui::GetItemRectMax();
                    g_switch_rects.push_back( {
                        .display_row = current,
                        .key = row.key,
                        .x = min.x,
                        .y = min.y,
                        .width = std::max( 0.0f, max.x - min.x ),
                        .height = std::max( 0.0f, max.y - min.y ),
                    } );
                }
                if( switch_clicked ) {
                    g_viewport.selected = current;
                    g_focus = ui2::character::focus_slot::row_switch;
                    if( queue_row_toggle( row ) ) {
                        row_toggled = true;
                    }
                }
                ImGui::PopStyleVar();
                if( is_selected && g_focus == ui2::character::focus_slot::row_switch ) {
                    draw_focus_ring( true );
                }
                ImGui::PopID();
            }
            if( is_selected && g_scroll_to_selection ) {
                ImGui::SetScrollHereY( 0.5f );
                g_scroll_to_selection = false;
            }
        }
        if( row_toggled ) {
            // Rebuild rows after the loop so no row reference/iterator is
            // invalidated while the list is still being drawn in this frame.
            sync_state();
        }
    }
    g_list_scroll_y = ImGui::GetScrollY();
    g_list_page_size = g_viewport.maxitems;
    ImGui::EndChild();
}

auto draw_selected_detail( const avatar &you, const ui2::character::row_info &row ) -> void
{
    const auto wrapped = []( const std::string &text ) {
        ImGui::PushTextWrapPos( 0.0f );
        ImGui::TextWrapped( "%s", text.c_str() );
        ImGui::PopTextWrapPos();
    };
    switch( row.kind ) {
        case ui2::character::row_kind::skill: {
            const skill_id id( row.key );
            if( !id.is_valid() ) {
                return;
            }
            const int lvl = you.get_skill_level( id );
            const SkillLevel &sk_lvl = you.get_skill_level_object( id );
            ImGui::TextColored( ImVec4( 0.65f, 0.88f, 1.0f, 1.0f ), "%s", row.name.c_str() );
            ImGui::Text( "等级：%d  │  练习：%d%%", lvl, sk_lvl.exercise() );
            ImGui::Text( "训练：%s", sk_lvl.isTraining() ? "训练中" : "已暂停" );
            ImGui::Separator();
            wrapped( id.obj().description() );
            break;
        }
        case ui2::character::row_kind::perk: {
            const std::string prefix = "perk:";
            if( !row.key.starts_with( prefix ) ) {
                return;
            }
            const perk_id id( row.key.substr( prefix.size() ) );
            if( !id.is_valid() ) {
                return;
            }
            ImGui::TextColored( ImVec4( 0.65f, 0.88f, 1.0f, 1.0f ), "%s", id.obj().get_name().c_str() );
            ImGui::TextDisabled( "类别：%s  │  点数：%d", id.obj().get_category().c_str(),
                                 id.obj().points );
            ImGui::Separator();
            wrapped( id.obj().get_description() );
            break;
        }
        case ui2::character::row_kind::mutation: {
            const std::string prefix = "trait:";
            if( !row.key.starts_with( prefix ) ) {
                return;
            }
            const trait_id id( row.key.substr( prefix.size() ) );
            if( !id.is_valid() || !you.has_trait( id ) ) {
                return;
            }
            const mutation_branch &mdata = id.obj();
            const bool active = you.has_active_mutation( id );
            ImGui::TextColored( ImVec4( 0.65f, 0.88f, 1.0f, 1.0f ), "%s", mdata.name().c_str() );
            if( mdata.activated ) {
                ImGui::Text( "状态：%s", active ? "已开启" : "已关闭" );
            } else {
                ImGui::TextDisabled( "状态：被动" );
            }
            if( mdata.points != 0 ) {
                ImGui::Text( "点数：%d", mdata.points );
            }
            ImGui::Separator();
            wrapped( mdata.desc() );
            break;
        }
        case ui2::character::row_kind::bionic: {
            const bionic_id id( row.key );
            if( !id.is_valid() ) {
                return;
            }
            for( const bionic &bio : *you.my_bionics ) {
                if( bio.id != id ) {
                    continue;
                }
                const bionic_data &bdata = bio.info();
                ImGui::TextColored( ImVec4( 0.65f, 0.88f, 1.0f, 1.0f ), "%s",
                                    bdata.name.translated().c_str() );
                if( bdata.activated ) {
                    ImGui::Text( "状态：%s", bio.powered ? "已开启" : "已关闭" );
                } else {
                    ImGui::TextDisabled( "状态：被动" );
                }
                ImGui::Text( "当前储能：%d / %d kJ",
                             static_cast<int>( units::to_kilojoule( you.get_power_level() ) ),
                             static_cast<int>( units::to_kilojoule( you.get_max_power_level() ) ) );
                ImGui::Separator();
                wrapped( bdata.description.translated() );
                return;
            }
            break;
        }
        case ui2::character::row_kind::effect: {
            const effects_map effects = you.get_all_effects();
            for( const auto &elem : effects ) {
                for( const auto &bp_eff : elem.second ) {
                    const effect &eff = bp_eff.second;
                    if( effect_row_key( eff.get_id(), bp_eff.first ) != row.key ) {
                        continue;
                    }
                    ImGui::TextColored( ImVec4( 0.65f, 0.88f, 1.0f, 1.0f ), "%s",
                                        eff.disp_name().c_str() );
                    ImGui::Separator();
                    wrapped( eff.disp_desc() );
                    return;
                }
            }
            break;
        }
    }
}

void draw_detail_pane( const avatar &you, float detail_height )
{
    if( !ImGui::BeginChild( "##char_detail", ImVec2( 0.0f, detail_height ), true,
                            ImGuiWindowFlags_NoNavInputs ) ) {
        ImGui::EndChild();
        return;
    }
    if( g_tab == ui2::character::tab_kind::skills ) {
        if( ImGui::Checkbox( "仅看已提升技能 (>0级)", &g_only_trained_skills ) ) {
            sync_state();
            ensure_focus_valid();
        }
        ImGui::Separator();
    }
    const std::optional<ui2::character::row_info> row = selected_row_internal();
    if( !row.has_value() ) {
        ImGui::TextDisabled( "选择一行查看详情。" );
    } else {
        draw_selected_detail( you, *row );
        if( row->switchable ) {
            ImGui::Separator();
            ImGui::TextDisabled( "Tab 聚焦行内开关后按 Enter / Space 切换。" );
        }
    }
    ImGui::EndChild();
}

void draw_key_table( const ImVec2 &display )
{
    const std::string help_title = std::string( _( "键位表" ) ) + "##character";
    if( g_help_open && g_help_open_requested ) {
        g_help_popup_id = ImGui::GetCurrentWindow()->GetID( help_title.c_str() );
        ImGui::OpenPopup( help_title.c_str() );
        g_help_open_requested = false;
    }
    if( help_layer_open() ) {
        const ui2::layout::panel_placement key_table_placement = ui2::layout::centered_panel_placement( {
            .display = display,
            .size = ui2::layout::key_table_size( display, ImGui::GetStyle().FontScaleMain ),
            .top = ui2::shell::workspace_top(),
        } );
        ImGui::SetNextWindowPos( key_table_placement.pos, ImGuiCond_Always );
        ImGui::SetNextWindowSize( key_table_placement.size, ImGuiCond_Always );
        if( ImGui::BeginPopupModal( help_title.c_str(), nullptr,
                                    ImGuiWindowFlags_NoSavedSettings ) ) {
            ImGui::TextDisabled( "%s", "键位表 · Esc 关闭，不离开人物面板" );
            const std::pair<ui2::character::key_group, const char *> groups[] = {
                { ui2::character::key_group::nav, "导航" },
                { ui2::character::key_group::list, "列表与焦点" },
                { ui2::character::key_group::panel, "面板" },
            };
            if( ImGui::BeginChild( "##character_keytable",
                                   ImVec2( 0.0f, -ui2::layout::key_table_footer_height( 1, 1 ) ),
                                   false ) ) {
                for( const auto &[group, title] : groups ) {
                    ImGui::Spacing();
                    ImGui::SeparatorText( title );
                    for( const ui2::character::key_entry &entry :
                         ui2::character::key_table_entries() ) {
                        if( entry.id != ui2::character::key_id::all_bindings &&
                            entry.group == group ) {
                            ImGui::Text( "%s —— %s", entry.label.c_str(),
                                         entry.action.c_str() );
                        }
                    }
                }
            }
            ImGui::EndChild();
            ImGui::Separator();
            ImGui::TextDisabled( "%s", "关闭后选中行、过滤条件与滚动位置保持不变。" );
            const ui2::character::key_entry footer =
                ui2::character::key_table_all_bindings();
            const std::string footer_button =
                std::string( footer.action ) + "##character_all_bindings";
            if( ImGui::Button( footer_button.c_str() ) ) {
                ui2::character::activate_key_table_all_bindings();
            }
            ImGui::SameLine();
            ImGui::TextDisabled( "%s", footer.hint.c_str() );
            if( g_help_close_requested ) {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    }
    g_help_close_requested = false;
    if( g_help_popup_id != 0 && !popup_open_by_id( g_help_popup_id ) ) {
        g_help_open = false;
        g_help_open_requested = false;
        g_help_popup_id = 0;
    }
}

} // namespace

namespace ui2
{
namespace character
{

auto is_open() -> bool
{
    return g_open;
}

void toggle()
{
    set_open( !g_open );
}

void set_open( bool open )
{
    g_open = open;
    if( !open ) {
        clear_layer_state();
    } else {
        g_request_tab_select = true;
        g_focus = g_tab == tab_kind::stats ? focus_slot::top : focus_slot::list;
        g_focus_sync = true;
    }
}

void reset_session()
{
    g_open = false;
    g_deferred = deferred_kind::none;
    g_pending_bionic = bionic_id::NULL_ID();
    g_pending_mutation = trait_id::NULL_ID();
    g_tab = tab_kind::stats;
    g_request_tab_select = false;
    g_only_trained_skills = false;
    g_filter[0] = '\0';
    g_rows.clear();
    g_visible.clear();
    g_applied_tab = tab_kind::stats;
    g_applied_filter.clear();
    g_applied_only_trained = false;
    g_viewport = {};
    g_focus = focus_slot::list;
    g_focus_sync = false;
    g_list_scroll_y = 0.0f;
    g_list_page_size = 0;
    g_drawn_focus_ring = false;
    g_switch_rects.clear();
    clear_layer_state();
}

void set_tab( tab_kind tab )
{
    g_tab = tab;
    g_request_tab_select = true;
}

auto current_tab() -> tab_kind
{
    return g_tab;
}

auto is_skill_training( const skill_id &id ) -> bool
{
    if( g == nullptr ) {
        return false;
    }
    return get_avatar().get_skill_level_object( id ).isTraining();
}

auto toggle_skill_training( const skill_id &id ) -> bool
{
    if( g == nullptr ) {
        return false;
    }
    return get_avatar().get_skill_level_object( id ).toggleTraining();
}

auto toggle_bionic( const bionic_id &id ) -> bool
{
    if( g == nullptr || !id.is_valid() ) {
        return false;
    }
    avatar &you = get_avatar();
    for( bionic &bio : *you.my_bionics ) {
        if( bio.id != id ) {
            continue;
        }
        if( !bio.info().activated ) {
            return false;
        }
        if( bio.powered ) {
            return you.deactivate_bionic( bio );
        }
        return you.activate_bionic( bio );
    }
    return false;
}

auto toggle_mutation( const trait_id &id ) -> bool
{
    if( g == nullptr || !id.is_valid() ) {
        return false;
    }
    avatar &you = get_avatar();
    if( !you.has_trait( id ) || !id.obj().activated ) {
        return false;
    }
    if( you.has_active_mutation( id ) ) {
        you.deactivate_mutation( id );
    } else {
        you.activate_mutation( id );
    }
    return true;
}

auto bionic_enabled( const bionic_id &id ) -> bool
{
    if( g == nullptr || !id.is_valid() ) {
        return false;
    }
    const avatar &you = get_avatar();
    for( const bionic &bio : *you.my_bionics ) {
        if( bio.id == id ) {
            return bio.info().activated && bio.powered;
        }
    }
    return false;
}

auto mutation_enabled( const trait_id &id ) -> bool
{
    if( g == nullptr || !id.is_valid() ) {
        return false;
    }
    const avatar &you = get_avatar();
    return you.has_trait( id ) && you.has_active_mutation( id );
}

void set_filter( const std::string &text )
{
    const size_t limit = sizeof( g_filter ) - 1;
    const size_t copy = std::min( text.size(), limit );
    std::copy_n( text.data(), copy, g_filter );
    g_filter[copy] = '\0';
}

auto filter_text() -> std::string
{
    return std::string( g_filter );
}

void set_only_trained_skills( bool only )
{
    g_only_trained_skills = only;
}

auto only_trained_skills() -> bool
{
    return g_only_trained_skills;
}

auto visible_rows( tab_kind tab ) -> std::vector<row_info>
{
    return filtered_rows_for( tab );
}

auto preferred_panel_size( float display_w, float display_h, float font_scale ) -> panel_size
{
    const float scale = std::max( 1.0f, font_scale );
    const ImVec2 fitted = ui2::layout::fit_panel( ImVec2( display_w, display_h ),
                          ImVec2( 1040.0f * scale, 640.0f * scale ) );
    return { .width = fitted.x, .height = fitted.y };
}

auto key_catalog() -> std::vector<key_entry>
{
    std::vector<key_entry> keys;
    keys.reserve( 12 );

    keys.push_back( { .id = key_id::nav_up, .group = key_group::nav,
                      .label = "↑", .action = _( "选择上一行" ),
                      .bar_action = _( "上移" ), .sdl_key = SDLK_UP } );
    keys.push_back( { .id = key_id::nav_down, .group = key_group::nav,
                      .label = "↓", .action = _( "选择下一行" ),
                      .bar_action = _( "下移" ), .sdl_key = SDLK_DOWN } );
    keys.push_back( { .id = key_id::page_prev, .group = key_group::nav,
                      .label = "PgUp", .action = _( "上一页" ),
                      .bar_action = _( "上页" ), .sdl_key = SDLK_PAGEUP } );
    keys.push_back( { .id = key_id::page_next, .group = key_group::nav,
                      .label = "PgDn", .action = _( "下一页" ),
                      .bar_action = _( "下页" ), .sdl_key = SDLK_PAGEDOWN } );
    keys.push_back( { .id = key_id::first_row, .group = key_group::nav,
                      .label = "Home", .action = _( "跳到首项" ),
                      .bar_action = _( "首项" ), .sdl_key = SDLK_HOME } );
    keys.push_back( { .id = key_id::last_row, .group = key_group::nav,
                      .label = "End", .action = _( "跳到末项" ),
                      .bar_action = _( "末项" ), .sdl_key = SDLK_END } );
    keys.push_back( { .id = key_id::tab_prev, .group = key_group::nav,
                      .label = "←", .action = _( "焦点在顶部时切换到上一个页签" ),
                      .bar_action = _( "上页签" ), .sdl_key = SDLK_LEFT } );
    keys.push_back( { .id = key_id::tab_next, .group = key_group::nav,
                      .label = "→", .action = _( "焦点在顶部时切换到下一个页签" ),
                      .bar_action = _( "下页签" ), .sdl_key = SDLK_RIGHT } );

    keys.push_back( { .id = key_id::focus_next, .group = key_group::list,
                      .label = "Tab / Shift+Tab",
                      .action = _( "切换焦点（顶部页签→过滤框→列表→行内开关→旧版按钮）" ),
                      .bar_action = _( "切焦点" ), .sdl_key = SDLK_TAB } );
    keys.push_back( { .id = key_id::activate_focus, .group = key_group::list,
                      .label = "Enter / Space",
                      .action = _( "切换顶部页签、切换选中行开关或激活旧版按钮" ),
                      .bar_action = _( "激活" ), .sdl_key = SDLK_SPACE } );

    keys.push_back( { .id = key_id::help_keys, .group = key_group::panel,
                      .label = "F1", .action = _( "打开 / 关闭键位表" ),
                      .bar_action = _( "键位表" ), .sdl_key = SDLK_F1 } );
    keys.push_back( { .id = key_id::dismiss, .group = key_group::panel,
                      .label = "Esc", .action = _( "关闭键位表、退出过滤或关闭面板" ),
                      .bar_action = _( "关闭/返回" ), .sdl_key = SDLK_ESCAPE } );
    keys.push_back( { .id = key_id::hide_overlay, .group = key_group::panel,
                      .label = "F10", .action = _( "隐藏界面回到地图" ),
                      .bar_action = _( "隐藏界面" ), .sdl_key = SDLK_F10 } );
    keys.push_back( { .id = key_id::all_bindings, .group = key_group::panel,
                      .action = ui2::all_bindings::action_text(),
                      .hint = ui2::all_bindings::hint_text() } );
    return keys;
}

auto key_table_entries() -> std::vector<key_entry>
{
    return key_catalog();
}

auto key_handles( key_id id, const keybar_context &context ) -> bool
{
    if( id == key_id::all_bindings ) {
        return false;
    }
    switch( id ) {
        case key_id::hide_overlay:
            return true;
        case key_id::help_keys:
            return true;
        case key_id::dismiss:
            return true;
        case key_id::focus_next:
            return !context.help_open;
        default:
            break;
    }
    if( context.help_open || context.filter_focused ) {
        return false;
    }
    switch( id ) {
        case key_id::nav_up:
        case key_id::nav_down:
        case key_id::page_prev:
        case key_id::page_next:
        case key_id::first_row:
        case key_id::last_row:
            return context.has_list && context.has_rows &&
                   context.focus == focus_slot::list;
        case key_id::tab_prev:
        case key_id::tab_next:
            return context.focus == focus_slot::top;
        case key_id::activate_focus:
            return context.focus == focus_slot::top ||
                   ( context.focus == focus_slot::row_switch &&
                     context.selected_switchable ) ||
                   context.focus == focus_slot::legacy;
        default:
            return false;
    }
}

auto key_dispatch_effect( key_id id, const keybar_context &context ) -> key_effect
{
    if( !key_handles( id, context ) ) {
        return key_effect::none;
    }
    switch( id ) {
        case key_id::nav_up:
        case key_id::nav_down:
        case key_id::page_prev:
        case key_id::page_next:
        case key_id::first_row:
        case key_id::last_row:
        case key_id::tab_prev:
        case key_id::tab_next:
        case key_id::focus_next:
            return key_effect::changed;
        case key_id::activate_focus:
            return key_effect::activate;
        case key_id::help_keys:
            return key_effect::help;
        case key_id::dismiss:
            return key_effect::dismiss;
        case key_id::hide_overlay:
            return key_effect::overlay;
        default:
            return key_effect::none;
    }
}

auto keybar_entries( const keybar_context &context ) -> std::vector<key_entry>
{
    std::vector<key_entry> shown;
    const key_group order[] = { key_group::nav, key_group::list, key_group::panel };
    for( const key_group group : order ) {
        for( const key_entry &entry : key_catalog() ) {
            if( entry.group == group && key_handles( entry.id, context ) ) {
                shown.push_back( entry );
            }
        }
    }
    return shown;
}

auto keybar_text( const keybar_context &context ) -> std::string
{
    std::string text;
    if( context.filter_focused ) {
        text = _( "输入过滤关键词…" );
    }
    for( const key_entry &entry : keybar_entries( context ) ) {
        if( !text.empty() ) {
            text += " · ";
        }
        text += entry.label + " " + bar_action_for( entry, context );
    }
    return text;
}

auto keybar_context_now() -> keybar_context
{
    if( g_open ) {
        sync_state();
    }
    return context_from_state();
}

auto key_for_key( int sdl_key, bool /*shift*/, const keybar_context &context )
-> std::optional<key_id>
{
    if( sdl_key == SDLK_RETURN || sdl_key == SDLK_KP_ENTER ) {
        if( key_handles( key_id::activate_focus, context ) ) {
            return key_id::activate_focus;
        }
        return std::nullopt;
    }
    if( sdl_key == SDLK_SPACE ) {
        if( key_handles( key_id::activate_focus, context ) ) {
            return key_id::activate_focus;
        }
        return std::nullopt;
    }
    for( const key_entry &entry : key_catalog() ) {
        if( entry.id == key_id::activate_focus ) {
            continue;
        }
        if( entry.sdl_key != 0 && entry.sdl_key == sdl_key ) {
            return entry.id;
        }
    }
    return std::nullopt;
}

auto focus_order() -> std::vector<focus_slot>
{
    return { focus_slot::top, focus_slot::filter, focus_slot::list,
             focus_slot::row_switch, focus_slot::legacy };
}

auto focus_enabled( focus_slot slot, const keybar_context &context ) -> bool
{
    switch( slot ) {
        case focus_slot::top:
        case focus_slot::filter:
        case focus_slot::legacy:
            return true;
        case focus_slot::list:
            return context.has_list;
        case focus_slot::row_switch:
            return context.has_list && context.has_rows && context.selected_switchable;
        default:
            return false;
    }
}

auto cycle_focus( focus_slot current, bool backwards, const keybar_context &context )
-> focus_slot
{
    const std::vector<focus_slot> order = focus_order();
    const int count = static_cast<int>( order.size() );
    int index = 0;
    for( int i = 0; i < count; ++i ) {
        if( order[static_cast<size_t>( i )] == current ) {
            index = i;
            break;
        }
    }
    for( int step = 0; step < count; ++step ) {
        index = ( index + ( backwards ? count - 1 : 1 ) ) % count;
        if( focus_enabled( order[static_cast<size_t>( index )], context ) ) {
            return order[static_cast<size_t>( index )];
        }
    }
    return current;
}

auto keybar_shown_text() -> std::string
{
    return g_keybar_shown;
}

auto keys_help_open() -> bool
{
    return g_help_open;
}

auto native_nav_allowed() -> bool
{
    return !g_open || help_layer_open();
}

auto focus_ring_visible() -> bool
{
    return g_drawn_focus_ring;
}

auto focused_slot() -> focus_slot
{
    return g_focus;
}

auto switch_rects_for_test() -> const std::vector<switch_rect> & // *NOPAD*
{
    return g_switch_rects;
}

auto key_table_all_bindings() -> key_entry
{
    const std::vector<key_entry> catalog = key_catalog();
    const auto found = std::ranges::find( catalog, key_id::all_bindings, &key_entry::id );
    return found == catalog.end() ? key_entry{} : *found;
}

void activate_key_table_all_bindings()
{
    ui2::all_bindings::request_open();
    g_help_open = false;
    g_help_close_requested = true;
}

auto all_bindings_pending() -> bool
{
    return ui2::all_bindings::is_pending();
}

void reopen_key_table_after_all_bindings()
{
    ui2::all_bindings::abandon_request();
    ui2::all_bindings::take_reopen_request();
    g_help_open = true;
    g_help_open_requested = true;
    g_help_close_requested = false;
}

auto handle_key( int sdl_key, bool shift, bool /*num_lock*/ ) -> bool
{
    if( !g_open || g == nullptr ) {
        return false;
    }
    sync_state();
    const keybar_context context = context_from_state();
    const std::optional<key_id> mapped = key_for_key( sdl_key, shift, context );
    if( !mapped.has_value() ) {
        return false;
    }
    const key_id id = *mapped;
    if( !key_handles( id, context ) ) {
        return false;
    }
    const key_effect effect = key_dispatch_effect( id, context );
    if( effect == key_effect::none ) {
        return false;
    }
    switch( effect ) {
        case key_effect::help:
            if( g_help_open ) {
                g_help_open = false;
                g_help_close_requested = true;
            } else {
                g_help_open = true;
                g_help_open_requested = true;
            }
            return true;
        case key_effect::dismiss:
            if( g_help_open ) {
                g_help_open = false;
                g_help_close_requested = true;
                return true;
            }
            if( g_focus == focus_slot::filter ) {
                g_focus = g_tab == tab_kind::stats ? focus_slot::top : focus_slot::list;
                g_focus_sync = true;
                return true;
            }
            if( !ui2::shell::handle_escape( false ) ) {
                ui2::shell::close_all();
            }
            return true;
        case key_effect::activate:
            if( g_focus == focus_slot::top ) {
                switch_tab_delta( 1 );
                return true;
            }
            if( g_focus == focus_slot::legacy ) {
                g_deferred = deferred_kind::mutations;
                return true;
            }
            if( g_focus == focus_slot::row_switch ) {
                const std::optional<row_info> row = selected_row_internal();
                if( row.has_value() && queue_row_toggle( *row ) ) {
                    sync_state();
                }
                return true;
            }
            return false;
        case key_effect::changed:
            switch( id ) {
                case key_id::nav_up:
                    g_viewport.move_up( g_visible.size() );
                    g_scroll_to_selection = true;
                    return true;
                case key_id::nav_down:
                    g_viewport.move_down( g_visible.size() );
                    g_scroll_to_selection = true;
                    return true;
                case key_id::page_prev:
                    g_viewport.prev_page( g_visible.size() );
                    g_scroll_to_selection = true;
                    return true;
                case key_id::page_next:
                    g_viewport.next_page( g_visible.size() );
                    g_scroll_to_selection = true;
                    return true;
                case key_id::first_row:
                    if( !g_visible.empty() ) {
                        g_viewport.focus( 0 );
                        g_scroll_to_selection = true;
                    }
                    return true;
                case key_id::last_row:
                    if( !g_visible.empty() ) {
                        g_viewport.focus( static_cast<int>( g_visible.size() ) - 1 );
                        g_scroll_to_selection = true;
                    }
                    return true;
                case key_id::tab_prev:
                    switch_tab_delta( -1 );
                    return true;
                case key_id::tab_next:
                    switch_tab_delta( 1 );
                    return true;
                case key_id::focus_next:
                    g_focus = cycle_focus( g_focus, shift, context );
                    g_focus_sync = true;
                    return true;
                default:
                    return false;
            }
        case key_effect::overlay:
            return true;
        case key_effect::none:
            return false;
    }
    return false;
}

auto selected_row_index() -> int
{
    if( g_open && g != nullptr ) {
        sync_state();
    }
    return g_visible.empty() ? -1 : g_viewport.selected;
}

auto selected_row_key() -> std::string
{
    if( g_open && g != nullptr ) {
        sync_state();
    }
    const std::optional<row_info> row = selected_row_internal();
    return row.has_value() ? row->key : std::string();
}

auto selected_row() -> std::optional<row_info>
{
    if( g_open && g != nullptr ) {
        sync_state();
    }
    return selected_row_internal();
}

auto list_page_size() -> int
{
    return g_list_page_size != 0 ? g_list_page_size : g_viewport.maxitems;
}

auto list_start_index() -> int
{
    if( g_open && g != nullptr ) {
        sync_state();
    }
    return g_viewport.start;
}

auto list_scroll_y() -> float
{
    return g_list_scroll_y;
}

auto read_stats_snapshot() -> stats_snapshot
{
    stats_snapshot snap;
    if( g == nullptr ) {
        return snap;
    }
    avatar &you = get_avatar();
    snap.str = you.get_str();
    snap.str_base = you.get_str_base();
    snap.dex = you.get_dex();
    snap.dex_base = you.get_dex_base();
    snap.intel = you.get_int();
    snap.intel_base = you.get_int_base();
    snap.per = you.get_per();
    snap.per_base = you.get_per_base();
    snap.speed = you.get_speed();
    snap.pain = you.get_pain();
    snap.stamina = you.get_stamina();
    snap.stamina_max = you.get_stamina_max();
    snap.power_kj = static_cast<int>( units::to_kilojoule( you.get_power_level() ) );
    snap.max_power_kj = static_cast<int>( units::to_kilojoule( you.get_max_power_level() ) );
    return snap;
}

auto has_deferred_action() -> bool
{
    return ui2::all_bindings::is_pending() || g_deferred != deferred_kind::none;
}

auto take_deferred_action() -> bool
{
    if( ui2::all_bindings::is_pending() ) {
        ui2::all_bindings::take();
        return true;
    }
    if( g == nullptr || g_deferred == deferred_kind::none ) {
        return false;
    }
    const deferred_kind kind = g_deferred;
    const bionic_id pending_bio = g_pending_bionic;
    const trait_id pending_mut = g_pending_mutation;
    g_deferred = deferred_kind::none;
    g_pending_bionic = bionic_id::NULL_ID();
    g_pending_mutation = trait_id::NULL_ID();
    avatar &you = get_avatar();
    switch( kind ) {
        case deferred_kind::legacy_info: {
            cata_imgui::legacy_popup_scope imgui_gate;
            character_display::disp_info( you );
            return true;
        }
        case deferred_kind::bionics: {
            cata_imgui::legacy_popup_scope imgui_gate;
            show_bionics_ui( you );
            return true;
        }
        case deferred_kind::mutations: {
            cata_imgui::legacy_popup_scope imgui_gate;
            show_mutations_ui( you );
            return true;
        }
        case deferred_kind::perks: {
            cata_imgui::legacy_popup_scope imgui_gate;
            draw_perk_menu( you );
            return true;
        }
        case deferred_kind::toggle_bionic: {
            // Interactive bionics may open legacy UI loops internally; run the
            // activation outside the ImGui frame under the shared popup gate.
            cata_imgui::legacy_popup_scope imgui_gate;
            toggle_bionic( pending_bio );
            return true;
        }
        case deferred_kind::toggle_mutation: {
            cata_imgui::legacy_popup_scope imgui_gate;
            toggle_mutation( pending_mut );
            return true;
        }
        case deferred_kind::none:
        default:
            return false;
    }
}

void draw()
{
    if( !g_open ) {
        return;
    }
    if( ui2::all_bindings::take_reopen_request() ) {
        g_help_open = true;
        g_help_open_requested = true;
    }

    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const panel_size size = preferred_panel_size( display.x, display.y,
                            ImGui::GetStyle().FontScaleMain );
    const float workspace_top = ui2::shell::workspace_top();
    const ui2::layout::panel_placement placement = ui2::layout::centered_panel_placement( {
        .display = display,
        .size = ImVec2( size.width, size.height ),
        .top = workspace_top,
    } );
    ImGui::SetNextWindowPos( placement.pos, ImGuiCond_Always );
    ImGui::SetNextWindowSize( placement.size, ImGuiCond_Always );
    if( !ImGui::Begin( "人物总览 (只读)###ui2_character_window", &g_open,
                       ImGuiWindowFlags_NoNavInputs ) ) {
        if( help_layer_open() ) {
            g_help_close_requested = true;
        }
        clear_layer_state();
        ImGui::End();
        return;
    }
    g_drawn_focus_ring = false;
    g_switch_rects.clear();

    if( g == nullptr ) {
        ImGui::TextDisabled( "世界尚未载入。" );
        ImGui::End();
        return;
    }
    avatar &you = get_avatar();
    if( you.get_body().empty() ) {
        ImGui::TextDisabled( "角色尚未初始化。" );
        ImGui::End();
        return;
    }

    const bool focus_filter_now = g_focus_sync && g_focus == focus_slot::filter;
    if( g_focus_sync ) {
        g_focus_sync = false;
        ImGui::ClearActiveID();
    }

    const ImGuiStyle &style = ImGui::GetStyle();
    const float filter_width = std::max( 140.0f,
                                         std::min( 240.0f, ImGui::GetContentRegionAvail().x * 0.35f ) );
    ImGui::SetNextItemWidth( filter_width );
    if( focus_filter_now ) {
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::InputTextWithHint( "##char_filter", "过滤技能/特质/义体/状态…",
                              g_filter, IM_ARRAYSIZE( g_filter ) );
    if( ImGui::IsItemActivated() ) {
        g_focus = focus_slot::filter;
    }
    draw_focus_ring( g_focus == focus_slot::filter );
    if( g_filter[0] != '\0' ) {
        ImGui::SameLine();
        if( ImGui::Button( "清空##char_clear" ) ) {
            g_filter[0] = '\0';
        }
    }
    ImGui::SameLine();
    ImGui::TextDisabled( "│ %s", you.get_name().c_str() );

    if( ImGui::Button( "完整人物 (@)…###char_legacy_info" ) ) {
        g_deferred = deferred_kind::legacy_info;
    }
    ImGui::SameLine();
    if( ImGui::Button( "义体 (p)…###char_legacy_bionics" ) ) {
        g_deferred = deferred_kind::bionics;
    }
    ImGui::SameLine();
    if( ImGui::Button( "变异 ([)…###char_legacy_mutations" ) ) {
        g_deferred = deferred_kind::mutations;
    }
    ImGui::SameLine();
    if( ImGui::Button( "专长…###char_legacy_perks" ) ) {
        g_deferred = deferred_kind::perks;
    }

    ImGui::Separator();

    const bool request_tab_select = g_request_tab_select;
    const bool tab_request_pending = request_tab_select;
    bool requested_tab_shown = !tab_request_pending;
    const bool keybar_visible = get_option<bool>( "UI2_KEYBAR" );
    const float keybar_height = keybar_visible ?
                                ImGui::GetTextLineHeightWithSpacing() * 2.0f +
                                style.ItemSpacing.y * 4.0f : 0.0f;
    const float legacy_height = ImGui::GetFrameHeightWithSpacing() + style.ItemSpacing.y * 2.0f;

    const auto draw_tab_body = [&]() {
        sync_state();
        ensure_focus_valid();
        const float main_height = std::max(
                                      1.0f, ImGui::GetContentRegionAvail().y - keybar_height - legacy_height );
        const float row_height = std::max( 1.0f, ImGui::GetTextLineHeightWithSpacing() );
        const int rows_per_page = std::max( 1,
                                            static_cast<int>( ( main_height - 8.0f ) / row_height ) );
        if( g_viewport.maxitems != rows_per_page ) {
            const bool first_layout = g_viewport.maxitems == 0;
            g_viewport.maxitems = rows_per_page;
            ui2::list::clamp_view( g_viewport, g_visible.size() );
            if( first_layout ) {
                // The initial sync ran before the list height was measured;
                // align the page to the chosen row now that the page size is
                // real, instead of leaving a one-row-misaligned start at 1.
                g_viewport.clamp_to_selection();
            }
        }
        if( g_tab == tab_kind::stats ) {
            if( ImGui::BeginChild( "##char_stats_body", ImVec2( 0.0f, main_height ), false ) ) {
                draw_stats_tab( you );
                ImGui::EndChild();
            }
        } else {
            const float content_width = ImGui::GetContentRegionAvail().x;
            const float list_width = std::clamp(
                                         ( content_width - style.ItemSpacing.x ) * 0.48f, 220.0f,
                                         std::max( 220.0f,
                                                   content_width - style.ItemSpacing.x - 220.0f ) );
            draw_list_pane( list_width, main_height );
            ImGui::SameLine();
            draw_detail_pane( you, main_height );
        }
    };

    const ImVec2 tabs_min = ImGui::GetCursorScreenPos();
    if( ImGui::BeginTabBar( "##char_overview_tabs" ) ) {
        const auto tab_flags = [&]( tab_kind tab ) -> ImGuiTabItemFlags {
            return request_tab_select && g_tab == tab ?
                   ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
        };
        const auto draw_tab_item = [&]( const char *label, tab_kind tab ) {
            if( !ImGui::BeginTabItem( label, nullptr, tab_flags( tab ) ) ) {
                return;
            }
            // ImGui applies SetSelected on the next frame when the tab bar was
            // previously showing another tab. Do not draw or accept the old
            // tab's body while a programmatic tab request is still pending, or
            // the first frame of @/p/[ would flash the wrong tab and reset
            // focus away from the list.
            if( !tab_request_pending || g_tab == tab ) {
                g_tab = tab;
                draw_tab_body();
                if( tab_request_pending && g_tab == tab ) {
                    requested_tab_shown = true;
                }
            }
            ImGui::EndTabItem();
        };
        draw_tab_item( "属性与状态###char_stats", tab_kind::stats );
        draw_tab_item( "技能###char_skills", tab_kind::skills );
        draw_tab_item( "专长与特质###char_traits", tab_kind::traits );
        draw_tab_item( "义体###char_bionics", tab_kind::bionics );
        draw_tab_item( "状态效果###char_effects", tab_kind::effects );
        ImGui::EndTabBar();
    }
    if( requested_tab_shown ) {
        g_request_tab_select = false;
    }
    const ImVec2 tabs_max = ImVec2( tabs_min.x + ImGui::GetContentRegionAvail().x,
                                    tabs_min.y + ImGui::GetFrameHeight() );
    if( g_focus == focus_slot::top ) {
        draw_rect_ring( tabs_min, tabs_max );
    }
    sync_state();
    ensure_focus_valid();

    ImGui::Separator();
    if( ImGui::Button( "打开旧版变异界面…###char_legacy_mutations_button" ) ) {
        g_deferred = deferred_kind::mutations;
    }
    draw_focus_ring( g_focus == focus_slot::legacy );

    draw_key_table( display );

    const keybar_context key_context = context_from_state();
    g_keybar_shown.clear();
    if( keybar_visible ) {
        g_keybar_shown = keybar_text( key_context );
        ImGui::Separator();
        ImGui::TextWrapped( "%s", g_keybar_shown.c_str() );
    }

    ImGui::End();
    if( !g_open ) {
        clear_layer_state();
    }
}

} // namespace character
} // namespace ui2

#endif // TILES
