#include "cata_imgui_ui2_character.h"

#if defined( TILES )

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <string>
#include <vector>

#include <imgui.h>

#include "avatar.h"
#include "bionics.h"
#include "bionics_ui.h"
#include "character_display.h"
#include "effect.h"
#include "game.h"
#include "mutation.h"
#include "mutation_ui.h"
#include "perk.h"
#include "skill.h"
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
trait_id g_selected_mutation = trait_id::NULL_ID();
ui2::character::tab_kind g_tab = ui2::character::tab_kind::stats;
bool g_request_tab_select = false;
bool g_only_trained_skills = false;
char g_filter[64] = "";

bool contains_ci( const std::string &haystack, const std::string &needle )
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

void draw_skills_tab( avatar &you )
{
    ImGui::Checkbox( "仅看已提升技能 (>0级)", &g_only_trained_skills );
    ImGui::Separator();

    const std::vector<const Skill *> sorted_skills = Skill::get_skills_sorted_by(
    []( const Skill & a, const Skill & b ) {
        return a.name() < b.name();
    } );

    int shown = 0;
    for( const Skill *sk : sorted_skills ) {
        if( sk == nullptr ) {
            continue;
        }
        const int lvl = you.get_skill_level( sk->ident() );
        if( g_only_trained_skills && lvl <= 0 ) {
            continue;
        }
        const std::string name = sk->name();
        if( !contains_ci( name, g_filter ) ) {
            continue;
        }
        ++shown;
        SkillLevel &sk_lvl = you.get_skill_level_object( sk->ident() );
        const int pct = sk_lvl.exercise();
        bool training = sk_lvl.isTraining();

        ImGui::PushID( sk->ident().c_str() );
        if( ImGui::Checkbox( "##train", &training ) ) {
            sk_lvl.toggleTraining();
        }
        ImGui::SameLine();
        if( training ) {
            ImGui::Text( "%s：Lv %d (%d%%) [训练中]", name.c_str(), lvl, pct );
        } else {
            ImGui::TextDisabled( "%s：Lv %d (%d%%) [已暂停]", name.c_str(), lvl, pct );
        }
        ImGui::PopID();
    }
    if( shown == 0 ) {
        ImGui::TextDisabled( "没有符合条件的技能。" );
    }
}

void draw_traits_tab( const avatar &you )
{
    const std::vector<perk_id> perks = you.get_perks();
    const std::vector<trait_id> muts = you.get_mutations( false );

    ImGui::TextColored( ImVec4( 0.65f, 0.88f, 1.0f, 1.0f ),
                        "专长 (%zu)", perks.size() );
    if( perks.empty() ) {
        ImGui::TextDisabled( "当前无专长。" );
    } else {
        for( const perk_id &pk : perks ) {
            const std::string name = pk.obj().get_name();
            if( contains_ci( name, g_filter ) ) {
                ImGui::BulletText( "%s", name.c_str() );
            }
        }
    }

    ImGui::Separator();
    ImGui::TextColored( ImVec4( 0.65f, 0.88f, 1.0f, 1.0f ),
                        "特质 / 变异 (%zu)", muts.size() );
    if( muts.empty() ) {
        ImGui::TextDisabled( "当前无特质或变异。" );
    } else {
        for( const trait_id &mut : muts ) {
            const mutation_branch &mdata = mut.obj();
            const std::string name = mdata.name();
            if( !contains_ci( name, g_filter ) ) {
                continue;
            }
            const bool active = you.has_active_mutation( mut );
            ImGui::PushID( mut.c_str() );
            char label[256];
            std::snprintf( label, sizeof( label ), "%s%s###mut_row",
                           mdata.activated ? ( active ? "[开启] " : "[关闭] " ) : "",
                           name.c_str() );
            const float toggle_w = mdata.activated
                                   ? ImGui::CalcTextSize( active ? "关闭" : "开启" ).x +
                                   ImGui::GetStyle().FramePadding.x * 2.0f +
                                   ImGui::GetStyle().ItemSpacing.x + 8.0f
                                   : 0.0f;
            const ImVec2 row_size( toggle_w > 0.0f ?
                                   ImGui::GetContentRegionAvail().x - toggle_w : 0.0f, 0.0f );
            if( ImGui::Selectable( label, g_selected_mutation == mut,
                                   ImGuiSelectableFlags_None, row_size ) ) {
                g_selected_mutation = mut;
            }
            if( mdata.activated ) {
                ImGui::SameLine();
                if( active ) {
                    ImGui::PushStyleColor( ImGuiCol_Button, ImVec4( 0.20f, 0.52f, 0.30f, 1.0f ) );
                    ImGui::PushStyleColor( ImGuiCol_ButtonHovered, ImVec4( 0.26f, 0.62f, 0.38f, 1.0f ) );
                }
                if( ImGui::SmallButton( active ? "关闭###mut_btn" : "开启###mut_btn" ) ) {
                    g_pending_mutation = mut;
                    g_deferred = deferred_kind::toggle_mutation;
                }
                if( active ) {
                    ImGui::PopStyleColor( 2 );
                }
            }
            ImGui::PopID();

            if( g_selected_mutation == mut ) {
                ImGui::Indent( 12.0f );
                if( mdata.activated ) {
                    ImGui::Text( "状态：%s", active ? "已开启" : "已关闭" );
                } else {
                    ImGui::TextDisabled( "状态：被动" );
                }
                if( mdata.points != 0 ) {
                    ImGui::Text( "点数：%d", mdata.points );
                }
                ImGui::TextWrapped( "%s", mdata.desc().c_str() );
                if( ImGui::Button( "打开旧版变异界面…###legacy_mut_detail" ) ) {
                    g_deferred = deferred_kind::mutations;
                }
                ImGui::Unindent( 12.0f );
            }
        }
    }
}

void draw_bionics_tab( const avatar &you )
{
    if( you.my_bionics->empty() ) {
        ImGui::TextDisabled( "当前未安装任何生化义体。" );
        return;
    }
    ImGui::Text( "当前储能：%d / %d kJ",
                 static_cast<int>( units::to_kilojoule( you.get_power_level() ) ),
                 static_cast<int>( units::to_kilojoule( you.get_max_power_level() ) ) );
    ImGui::Separator();
    int shown = 0;
    for( const bionic &bio : *you.my_bionics ) {
        const bionic_data &bdata = bio.info();
        const std::string name = bdata.name.translated();
        if( !contains_ci( name, g_filter ) ) {
            continue;
        }
        ++shown;
        if( bdata.activated ) {
            ImGui::PushID( bio.id.c_str() );
            if( bio.powered ) {
                ImGui::PushStyleColor( ImGuiCol_Button, ImVec4( 0.20f, 0.52f, 0.30f, 1.0f ) );
                ImGui::PushStyleColor( ImGuiCol_ButtonHovered, ImVec4( 0.26f, 0.62f, 0.38f, 1.0f ) );
            }
            if( ImGui::SmallButton( bio.powered ? "关闭###bio_btn" : "开启###bio_btn" ) ) {
                g_pending_bionic = bio.id;
                g_deferred = deferred_kind::toggle_bionic;
            }
            if( bio.powered ) {
                ImGui::PopStyleColor( 2 );
            }
            ImGui::SameLine();
            ImGui::Text( "%s %s", bio.powered ? "[开启]" : "[关闭]", name.c_str() );
            ImGui::PopID();
        } else {
            ImGui::BulletText( "[被动] %s", name.c_str() );
        }
    }
    if( shown == 0 ) {
        ImGui::TextDisabled( "没有符合条件的义体。" );
    }
}

void draw_effects_tab( const avatar &you )
{
    int shown = 0;
    for( const auto &elem : you.get_all_effects() ) {
        for( const auto &bp_eff : elem.second ) {
            const effect &eff = bp_eff.second;
            const std::string name = eff.disp_name();
            if( !contains_ci( name, g_filter ) ) {
                continue;
            }
            ++shown;
            ImGui::BulletText( "%s", name.c_str() );
        }
    }
    if( shown == 0 ) {
        ImGui::TextDisabled( "当前没有生效的状态效果。" );
    }
}

} // namespace

namespace ui2
{
namespace character
{

bool is_open()
{
    return g_open;
}

void toggle()
{
    g_open = !g_open;
}

void set_open( bool open )
{
    g_open = open;
    if( open ) {
        g_request_tab_select = true;
    }
}

void reset_session()
{
    g_open = false;
    g_deferred = deferred_kind::none;
    g_pending_bionic = bionic_id::NULL_ID();
    g_pending_mutation = trait_id::NULL_ID();
    g_selected_mutation = trait_id::NULL_ID();
    g_tab = tab_kind::stats;
    g_request_tab_select = false;
    g_only_trained_skills = false;
    g_filter[0] = '\0';
}

void set_tab( tab_kind tab )
{
    g_tab = tab;
    g_request_tab_select = true;
}

tab_kind current_tab()
{
    return g_tab;
}

bool is_skill_training( const skill_id &id )
{
    if( g == nullptr ) {
        return false;
    }
    return get_avatar().get_skill_level_object( id ).isTraining();
}

bool toggle_skill_training( const skill_id &id )
{
    if( g == nullptr ) {
        return false;
    }
    return get_avatar().get_skill_level_object( id ).toggleTraining();
}

bool toggle_bionic( const bionic_id &id )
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

bool toggle_mutation( const trait_id &id )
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

bool has_deferred_action()
{
    return g_deferred != deferred_kind::none;
}

bool take_deferred_action()
{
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
        case deferred_kind::legacy_info:
            character_display::disp_info( you );
            return true;
        case deferred_kind::bionics:
            show_bionics_ui( you );
            return true;
        case deferred_kind::mutations:
            show_mutations_ui( you );
            return true;
        case deferred_kind::perks:
            draw_perk_menu( you );
            return true;
        case deferred_kind::toggle_bionic:
            toggle_bionic( pending_bio );
            return true;
        case deferred_kind::toggle_mutation:
            toggle_mutation( pending_mut );
            return true;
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

    ImGui::SetNextWindowPos( ImVec2( 12.0f, 132.0f ), ImGuiCond_FirstUseEver );
    ImGui::SetNextWindowSize( ImVec2( 920.0f, 540.0f ), ImGuiCond_FirstUseEver );
    if( !ImGui::Begin( "人物总览 (只读)###ui2_character_window", &g_open ) ) {
        ImGui::End();
        return;
    }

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

    ImGui::SetNextItemWidth( 220.0f );
    ImGui::InputTextWithHint( "##char_filter", "过滤技能/特质/义体/状态…",
                              g_filter, IM_ARRAYSIZE( g_filter ) );
    if( g_filter[0] != '\0' ) {
        ImGui::SameLine();
        if( ImGui::Button( "清空" ) ) {
            g_filter[0] = '\0';
        }
    }
    ImGui::SameLine();
    if( ImGui::Button( "完整人物 (@)…" ) ) {
        g_deferred = deferred_kind::legacy_info;
    }
    ImGui::SameLine();
    if( ImGui::Button( "义体 (p)…" ) ) {
        g_deferred = deferred_kind::bionics;
    }
    ImGui::SameLine();
    if( ImGui::Button( "变异 ([)…" ) ) {
        g_deferred = deferred_kind::mutations;
    }
    ImGui::SameLine();
    if( ImGui::Button( "专长…" ) ) {
        g_deferred = deferred_kind::perks;
    }
    ImGui::SameLine();
    ImGui::TextDisabled( "│ %s", you.get_name().c_str() );

    ImGui::Separator();

    const bool request_tab_select = g_request_tab_select;
    if( ImGui::BeginTabBar( "##char_overview_tabs" ) ) {
        const ImGuiTabItemFlags stats_flags =
            request_tab_select && g_tab == tab_kind::stats ?
            ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
        const ImGuiTabItemFlags skills_flags =
            request_tab_select && g_tab == tab_kind::skills ?
            ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
        const ImGuiTabItemFlags traits_flags =
            request_tab_select && g_tab == tab_kind::traits ?
            ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
        const ImGuiTabItemFlags bionics_flags =
            request_tab_select && g_tab == tab_kind::bionics ?
            ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
        const ImGuiTabItemFlags effects_flags =
            request_tab_select && g_tab == tab_kind::effects ?
            ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
        if( ImGui::BeginTabItem( "属性与状态###char_stats", nullptr, stats_flags ) ) {
            g_tab = tab_kind::stats;
            draw_stats_tab( you );
            ImGui::EndTabItem();
        }
        if( ImGui::BeginTabItem( "技能###char_skills", nullptr, skills_flags ) ) {
            g_tab = tab_kind::skills;
            draw_skills_tab( you );
            ImGui::EndTabItem();
        }
        if( ImGui::BeginTabItem( "专长与特质###char_traits", nullptr, traits_flags ) ) {
            g_tab = tab_kind::traits;
            draw_traits_tab( you );
            ImGui::EndTabItem();
        }
        if( ImGui::BeginTabItem( "义体###char_bionics", nullptr, bionics_flags ) ) {
            g_tab = tab_kind::bionics;
            draw_bionics_tab( you );
            ImGui::EndTabItem();
        }
        if( ImGui::BeginTabItem( "状态效果###char_effects", nullptr, effects_flags ) ) {
            g_tab = tab_kind::effects;
            draw_effects_tab( you );
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    g_request_tab_select = false;

    ImGui::End();
}

} // namespace character
} // namespace ui2

#endif // TILES
