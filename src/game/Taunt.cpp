#include "game/Taunt.h"

#include "game/Addresses.h"
#include "game/Log.h"
#include "game/Sensors.h"
#include "game/Util.h"

#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>

namespace ft::game
{
namespace
{

// After the hold, how long a turned enemy is still watched: whether the
// engine, choosing again by its own score, keeps them on the taunter. What
// tells a taunt that drew them from one they shook off at once.
constexpr double kWatchAfter = 3.0;

// One enemy turned by one taunt, watched until the hold and a little after
// are over.
struct Turned
{
    RE::ActorHandle enemy;
    RE::ActorHandle taunter;
    std::uint32_t enemyId = 0;
    std::uint32_t taunterId = 0;
    std::uint32_t before = 0; // whom they were on
    float distance = 0.0f;
    double at = 0.0;   // tactics clock, when turned
    double hold = 0.0; // the hold given
    // What the watch saw: when they were first seen on the taunter, the
    // last time they were, and whether they still were when the hold ran
    // out.
    double firstOnUs = -1.0;
    double lastOnUs = -1.0;
    bool onUsAtHoldEnd = false;
    bool holdEndSeen = false;
    const char *letGo = nullptr; // why the hold was ended early, if it was
};

// The light a taunter wears while their taunt holds: vanilla's red ghostly
// glow, GhostRedFXShader in Skyrim.esm. A shader only -- no spell, no magic
// effect, nothing on the actor's values -- so it shows the taunt and does
// nothing else.
constexpr RE::FormID kGlowShader = 0x000FE68C;

// A taunter glowing, until when (tactics clock).
struct Glow
{
    RE::ActorHandle taunter;
    double until = 0.0;
};

// Game thread, all of it.
std::vector<Turned> g_turned;
// What the snapshot saw, per taunter: the enemies as read, the allies only
// as far as a plan asks of them (who they are, who is helping them up).
struct Sight
{
    std::vector<ft::ActorView> allies;
    std::vector<ft::ActorView> enemies;
    float reach = 0.0f;
};
std::unordered_map<std::uint32_t, Sight> g_sights;
std::unordered_map<std::uint32_t, Glow> g_glows;

RE::TESEffectShader *GlowShader()
{
    static RE::TESEffectShader *const shader = RE::TESForm::LookupByID<RE::TESEffectShader>(kGlowShader);
    return shader;
}

void StartGlow(RE::Actor *taunter, float seconds, double now)
{
    auto *shader = GlowShader();
    if (!taunter || !shader)
        return;
    taunter->ApplyEffectShader(shader, seconds);
    g_glows[taunter->GetFormID()] = {taunter->GetHandle(), now + seconds};
}

// Ends the glow before its time, as the engine ends one whose time is up:
// the effect on the taunter with that shader is marked finished.
void StopGlow(const Glow &glow)
{
    auto *shader = GlowShader();
    auto *lists = RE::ProcessLists::GetSingleton();
    const auto taunter = glow.taunter.get();
    if (!shader || !lists || !taunter)
        return;
    const RE::ObjectRefHandle target = taunter->GetHandle();
    lists->ForEachShaderEffect([&](RE::ShaderReferenceEffect *effect) {
        if (effect && effect->effectData == shader && effect->target == target)
            effect->finished = true;
        return RE::BSContainer::ForEachResult::kContinue;
    });
}

std::uint32_t &Field32(void *base, std::ptrdiff_t offset)
{
    return *reinterpret_cast<std::uint32_t *>(static_cast<std::byte *>(base) + offset);
}

float &FieldF(void *base, std::ptrdiff_t offset)
{
    return *reinterpret_cast<float *>(static_cast<std::byte *>(base) + offset);
}

// The selector the controller's update asks (game/Addresses.h): the first
// of its list enabled and not skipped. Null unless it is the engine's
// standard one, whose layout is the one read, and its controller field
// says it is this controller's -- the layout confirmed on every use.
void *EngineSelector(RE::CombatController *controller)
{
    if (!controller || !TauntsAvailable())
        return nullptr;
    static const std::uintptr_t standard =
        REL::Relocation<std::uintptr_t>{RE::VTABLE_CombatTargetSelectorStandard[0]}.address();
    for (auto *selector : controller->GetRuntimeData().targetSelectors)
    {
        if (!selector)
            continue;
        const std::uint32_t flags = Field32(selector, addr::kSelectorFlags);
        if ((flags & addr::kSelectorEnabled) == 0 || (flags & addr::kSelectorSkipped) != 0)
            continue;
        // The first one asked: the engine's standard selector, or a fixed
        // one a script set, which a taunt leaves alone.
        if (*reinterpret_cast<std::uintptr_t *>(selector) != standard)
            return nullptr;
        const auto owner =
            *reinterpret_cast<std::uintptr_t *>(reinterpret_cast<std::byte *>(selector) + addr::kSelectorController);
        return owner == reinterpret_cast<std::uintptr_t>(controller) ? selector : nullptr;
    }
    return nullptr;
}

RE::CombatController *ControllerOf(RE::Actor *actor)
{
    return actor ? actor->GetActorRuntimeData().combatController : nullptr;
}

// The enemy's fight knows the taunter: they are among its group's targets,
// the same test the selector puts its kept pick to before keeping it.
bool GroupKnows(RE::CombatController *controller, RE::Actor *taunter)
{
    auto *group = controller ? controller->combatGroup : nullptr;
    if (!group || !taunter)
        return false;
    const RE::ActorHandle handle = taunter->GetHandle();
    RE::BSReadLockGuard lock(group->lock);
    return std::any_of(group->targets.begin(), group->targets.end(),
                       [&](const RE::CombatTarget &t) { return t.targetHandle == handle; });
}

std::uint32_t TargetIdOf(RE::CombatController *controller)
{
    const auto target = controller ? controller->targetHandle.get() : RE::NiPointer<RE::Actor>{};
    return target ? target->GetFormID() : 0;
}

bool Down(RE::Actor *actor)
{
    return !actor || actor->IsDead() || actor->AsActorState()->IsBleedingOut();
}

void ReportWatch(const Turned &t, RE::Actor *enemy)
{
    const char *how = t.letGo             ? t.letGo
                      : t.firstOnUs < 0.0 ? "never turned to them"
                      : !t.onUsAtHoldEnd  ? "turned, but left them before the hold was over"
                      : t.lastOnUs >= t.at + t.hold + kWatchAfter - 0.75 ? "turned, and stayed by its own choice after"
                                                                         : "turned for the hold, then chose another";
    log::actions.info("taunt: {} -> {:08X}: {} (turned after {:.1f} s, on them until {:.1f} s, hold {:.0f} s)",
                      enemy ? Describe(enemy) : fmt::format("{:08X}", t.enemyId), t.taunterId, how,
                      t.firstOnUs < 0.0 ? -1.0 : t.firstOnUs - t.at, t.lastOnUs < 0.0 ? -1.0 : t.lastOnUs - t.at,
                      t.hold);
}

} // namespace

const ft::TauntStyle &CurrentTauntStyle()
{
    static const ft::TauntStyle style = ft::TauntStyle{}.Clamped();
    return style;
}

bool TauntsAvailable()
{
    return REL::Module::IsAE() && !REL::Module::IsVR();
}

ft::ActorView::TauntSight ReadTauntSight(RE::Actor *taunter, RE::Actor *enemy)
{
    ft::ActorView::TauntSight sight;
    if (!taunter || !enemy || enemy->IsDead())
        return sight;
    auto *controller = ControllerOf(enemy);
    sight.knowsUs = EngineSelector(controller) != nullptr && GroupKnows(controller, taunter);
    bool unused = false;
    sight.inSight = taunter->HasLineOfSight(enemy, unused);
    return sight;
}

void NoteTauntSight(std::uint32_t taunterId, std::span<const ft::ActorView> allies,
                    std::span<const ft::ActorView> enemies, float reach)
{
    Sight &sight = g_sights[taunterId];
    sight.allies.clear();
    for (const ft::ActorView &a : allies)
    {
        ft::ActorView slim;
        slim.id = a.id;
        slim.helping = a.helping;
        sight.allies.push_back(slim);
    }
    sight.enemies.clear();
    for (const ft::ActorView &e : enemies)
    {
        ft::ActorView slim;
        slim.id = e.id;
        slim.distance = e.distance;
        slim.target = e.target;
        slim.taunt = e.taunt;
        sight.enemies.push_back(slim);
    }
    sight.reach = reach;
}

ActionResult RequestTaunt(RE::Actor *taunter, ft::ActorId target, int ruleIndex, std::string_view ruleName)
{
    if (!taunter)
        return ActionResult::NoTarget;
    const auto it = g_sights.find(taunter->GetFormID());
    if (it == g_sights.end())
        return ActionResult::NoTarget;
    const ft::TauntStyle &style = CurrentTauntStyle();
    const Sight &sight = it->second;
    const ft::TauntAim aim = ft::AimTaunt(taunter->GetFormID(), target, sight.allies, sight.enemies);
    const ft::TauntPlan plan =
        ft::PlanTaunt(taunter->GetFormID(), sight.allies, sight.enemies, sight.reach, style.most, aim);
    if (plan.enemies.empty())
        return ActionResult::NoTarget;
    const double now = TacticsSeconds();
    const float clock = RE::AITimer::QTimer();
    const RE::ActorHandle us = taunter->GetHandle();

    std::vector<log::Field> fields;
    std::string said;
    int turned = 0;
    for (const std::uint32_t id : plan.enemies)
    {
        auto *enemy = RE::TESForm::LookupByID<RE::Actor>(id);
        if (!enemy || enemy->IsDead())
            continue;
        auto *controller = ControllerOf(enemy);
        void *selector = EngineSelector(controller);
        // Checked again at the dispatch: the plan is this tick's, the
        // engine's state is now.
        if (!selector || !GroupKnows(controller, taunter))
            continue;
        const std::uint32_t before = TargetIdOf(controller);
        // As the selector leaves itself after a new pick of its own: the
        // pick, when, and how long to hold it. Its controller's next update
        // sets the target by the engine's own setter.
        FieldF(selector, addr::kSelectorHold) = style.holdSeconds;
        FieldF(selector, addr::kSelectorChosenAt) = clock;
        Field32(selector, addr::kSelectorTarget) = us.native_handle();

        Turned t;
        t.enemy = enemy->GetHandle();
        t.taunter = us;
        t.enemyId = id;
        t.taunterId = taunter->GetFormID();
        t.before = before;
        t.distance = taunter->GetPosition().GetDistance(enemy->GetPosition());
        t.at = now;
        t.hold = style.holdSeconds;
        g_turned.erase(
            std::remove_if(g_turned.begin(), g_turned.end(), [&](const Turned &o) { return o.enemyId == id; }),
            g_turned.end());
        g_turned.push_back(t);
        said += fmt::format("{}{} (from {:08X}, {:.0f} away)", turned ? "; " : "", Describe(enemy), before, t.distance);
        ++turned;
    }
    if (turned == 0)
        return ActionResult::NoTarget;
    StartGlow(taunter, style.holdSeconds, now);

    // The price, paid once for the shout, however many it turned.
    const ft::Stat stamina = ReadStat(taunter, RE::ActorValue::kStamina);
    const float paid = (std::min)(stamina.current, style.staminaCost * stamina.max);
    if (auto *owner = taunter->AsActorValueOwner(); owner && paid > 0.0f)
        owner->DamageActorValue(RE::ActorValue::kStamina, paid);

    fields.emplace_back("ruleIndex", ruleIndex);
    fields.emplace_back("ruleName", std::string(ruleName));
    fields.emplace_back("kind", "taunt");
    fields.emplace_back("aim", aim.focus == ft::TauntFocus::Enemy   ? "enemy"
                               : aim.focus == ft::TauntFocus::Guard ? "guard"
                                                                    : "around");
    fields.emplace_back("outcome", "taunted");
    fields.emplace_back("turned", turned);
    fields.emplace_back("holdS", static_cast<double>(style.holdSeconds));
    fields.emplace_back("staminaPaid", static_cast<double>(paid));
    log::actions.event(log::Level::Info, "rule.resolved", taunter, fields,
                       "{} rule {} \"{}\": taunt{} turned {} for {:.0f} s ({:.0f} stamina): {}", Describe(taunter),
                       ruleIndex, ruleName,
                       aim.focus == ft::TauntFocus::Enemy   ? fmt::format(" at {:08X}", aim.who)
                       : aim.focus == ft::TauntFocus::Guard ? fmt::format(" guarding {:08X}", aim.who)
                                                            : std::string{},
                       turned, style.holdSeconds, paid, said);
    g_sights.erase(it);
    return ActionResult::Performed;
}

void TickTaunts(double now)
{
    if (g_turned.empty() && g_glows.empty())
        return;
    const ft::TauntStyle &style = CurrentTauntStyle();
    std::erase_if(g_turned, [&](Turned &t) {
        const auto enemyPtr = t.enemy.get();
        const auto taunterPtr = t.taunter.get();
        RE::Actor *enemy = enemyPtr.get();
        RE::Actor *taunter = taunterPtr.get();
        auto *controller = enemy && !enemy->IsDead() ? ControllerOf(enemy) : nullptr;
        if (!controller)
        {
            if (!t.letGo)
                t.letGo = "the enemy died or left the fight";
            ReportWatch(t, enemy);
            return true;
        }
        const bool onUs = TargetIdOf(controller) == t.taunterId;
        if (onUs)
        {
            if (t.firstOnUs < 0.0)
                t.firstOnUs = now;
            t.lastOnUs = now;
        }
        const bool holding = now < t.at + t.hold;
        if (!holding && !t.holdEndSeen)
        {
            t.holdEndSeen = true;
            t.onUsAtHoldEnd = onUs;
        }
        // While the hold lasts, a taunter who is down or far away is no
        // longer worth the enemy's attention: the selector is told to choose
        // again at once, by its own score.
        if (holding && !t.letGo)
        {
            const char *why = Down(taunter) ? "let go: the taunter is down"
                              : taunter->GetPosition().GetDistance(enemy->GetPosition()) > style.letGoDistance
                                  ? "let go: the taunter is too far"
                                  : nullptr;
            if (why)
            {
                t.letGo = why;
                void *selector = EngineSelector(controller);
                if (selector && Field32(selector, addr::kSelectorTarget) == t.taunter.native_handle())
                    FieldF(selector, addr::kSelectorHold) = 0.0f;
                ReportWatch(t, enemy);
                return true;
            }
        }
        if (now >= t.at + t.hold + kWatchAfter)
        {
            ReportWatch(t, enemy);
            return true;
        }
        return false;
    });

    // A glow outlives its taunt only if every enemy it held was let go
    // early: then it is ended with them.
    std::erase_if(g_glows, [&](const auto &entry) {
        const auto &[taunterId, glow] = entry;
        if (now >= glow.until)
            return true;
        const bool held = std::any_of(g_turned.begin(), g_turned.end(),
                                      [&](const Turned &t) { return t.taunterId == taunterId && now < t.at + t.hold; });
        if (held)
            return false;
        StopGlow(glow);
        return true;
    });
}

void ResetTaunts()
{
    g_turned.clear();
    g_sights.clear();
    g_glows.clear();
}

} // namespace ft::game
