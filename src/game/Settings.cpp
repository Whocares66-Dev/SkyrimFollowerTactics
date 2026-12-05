#include "game/Settings.h"

#include "game/CombatStyles.h"
#include "game/Log.h"

#include <atomic>
#include <mutex>

namespace ft::game
{
namespace
{

// Atomics rather than a lock: read on every snapshot, written by a click
// and by a load. The defaults are vanilla's own answer -- the combat style
// decides who dual wields, and no perk is asked of a follower.
std::atomic_bool g_requireDualWieldStyle{true};
std::atomic_bool g_requireDualCastPerks{false};
std::atomic_bool g_requirePowerBashPerk{false};
// Read by the AI's score, on its own threads.
std::atomic_bool g_variedAiChoices{true};
std::atomic_bool g_selfDamageSpells{true};
std::atomic_bool g_manageCombatStyle{true};
std::atomic_bool g_giveApproach{true};
// Read each snapshot and each walk; written by a slider and by a load.
std::mutex g_approachLock;
ft::ApproachStyle g_approach;

} // namespace

ft::Settings CurrentSettings()
{
    ft::Settings settings;
    settings.requireDualWieldStyle = g_requireDualWieldStyle.load(std::memory_order_relaxed);
    settings.requireDualCastPerks = g_requireDualCastPerks.load(std::memory_order_relaxed);
    settings.requirePowerBashPerk = g_requirePowerBashPerk.load(std::memory_order_relaxed);
    settings.variedAiChoices = g_variedAiChoices.load(std::memory_order_relaxed);
    settings.selfDamageSpells = g_selfDamageSpells.load(std::memory_order_relaxed);
    settings.manageCombatStyle = g_manageCombatStyle.load(std::memory_order_relaxed);
    settings.giveApproach = g_giveApproach.load(std::memory_order_relaxed);
    {
        std::lock_guard lock(g_approachLock);
        settings.approach = g_approach;
    }
    return settings;
}

void SetSettings(const ft::Settings &settings)
{
    const ft::Settings before = CurrentSettings();
    g_requireDualWieldStyle.store(settings.requireDualWieldStyle, std::memory_order_relaxed);
    g_requireDualCastPerks.store(settings.requireDualCastPerks, std::memory_order_relaxed);
    g_requirePowerBashPerk.store(settings.requirePowerBashPerk, std::memory_order_relaxed);
    g_variedAiChoices.store(settings.variedAiChoices, std::memory_order_relaxed);
    g_selfDamageSpells.store(settings.selfDamageSpells, std::memory_order_relaxed);
    g_manageCombatStyle.store(settings.manageCombatStyle, std::memory_order_relaxed);
    g_giveApproach.store(settings.giveApproach, std::memory_order_relaxed);
    {
        std::lock_guard lock(g_approachLock);
        g_approach = settings.approach.Clamped();
    }
    if (before.manageCombatStyle != settings.manageCombatStyle)
        RequestCombatStylesSynced();
    if (before.requireDualWieldStyle == settings.requireDualWieldStyle &&
        before.requireDualCastPerks == settings.requireDualCastPerks &&
        before.requirePowerBashPerk == settings.requirePowerBashPerk &&
        before.variedAiChoices == settings.variedAiChoices && before.selfDamageSpells == settings.selfDamageSpells &&
        before.manageCombatStyle == settings.manageCombatStyle && before.giveApproach == settings.giveApproach &&
        before.approach == settings.approach.Clamped())
        return;
    log::tactics.event(log::Level::Info, "settings.changed",
                       {{"requireDualWieldStyle", settings.requireDualWieldStyle},
                        {"requireDualCastPerks", settings.requireDualCastPerks},
                        {"requirePowerBashPerk", settings.requirePowerBashPerk},
                        {"variedAiChoices", settings.variedAiChoices},
                        {"selfDamageSpells", settings.selfDamageSpells},
                        {"manageCombatStyle", settings.manageCombatStyle},
                        {"giveApproach", settings.giveApproach},
                        {"giveApproachReach", static_cast<double>(settings.approach.reach)},
                        {"giveApproachMaxSeconds", settings.approach.maxSeconds},
                        {"giveApproachRestSeconds", settings.approach.restSeconds},
                        {"giveApproachTries", settings.approach.tries}},
                       "settings: dual wield combat style {}, dual casting perks {}, power bash perk {}, "
                       "varied AI choices {}, self-targeting damage spells {}, combat style tuning {}, walk to give {} "
                       "(up to {:.0f} units, {:.0f} s; rest {:.0f} s; {} tries)",
                       settings.requireDualWieldStyle ? "required" : "not required",
                       settings.requireDualCastPerks ? "required" : "not required",
                       settings.requirePowerBashPerk ? "required" : "not required",
                       settings.variedAiChoices ? "on" : "off", settings.selfDamageSpells ? "on" : "off",
                       settings.manageCombatStyle ? "on" : "off", settings.giveApproach ? "on" : "off",
                       settings.approach.reach, settings.approach.maxSeconds, settings.approach.restSeconds,
                       settings.approach.tries);
}

} // namespace ft::game
