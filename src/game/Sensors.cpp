#include "game/Sensors.h"

#include "core/Blows.h"
#include "core/CustomSkills.h"
#include "core/Effects.h"
#include "core/I18n.h"
#include "core/Party.h"
#include "core/Reach.h"
#include "core/Spells.h"
#include "core/Vocabulary.h"
#include "game/Approach.h"
#include "game/Bag.h"
#include "game/Blows.h"
#include "game/CombatArea.h"
#include "game/CustomSkillsFramework.h"
#include "game/Effects.h"
#include "game/HelpUp.h"
#include "game/Hits.h"
#include "game/Inventory.h"
#include "game/Log.h"
#include "game/Magic.h"
#include "game/Packages.h"
#include "game/Pins.h"
#include "game/Places.h"
#include "game/Settings.h"
#include "game/Sheet.h"
#include "game/Spells.h"
#include "game/Taunt.h"
#include "game/Toggles.h"
#include "game/Traits.h"
#include "game/Util.h"
#include "progression/game/Service.h"
#include "progression/game/ValueView.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <mutex>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace ft::game
{

namespace
{

// MagicNoReanimate, Skyrim.esm: the keyword the Reanimate archetype's one
// condition refuses.
constexpr std::uint32_t kMagicNoReanimateKeyword = 0x0006F6FB;

void ScanPotions(RE::Actor *actor, ft::PotionStock &stock)
{
    // Filtered at the source: asking GetInventory for only the consumable
    // types is markedly cheaper than pulling the whole inventory and sorting
    // it here, and a follower's bag can be large.
    auto inventory = actor->GetInventory(
        [](RE::TESBoundObject &obj) { return obj.Is(RE::FormType::AlchemyItem) || obj.Is(RE::FormType::Ingredient); });

    for (auto &[object, entry] : inventory)
    {
        const auto count = entry.first;
        if (count <= 0 || !object)
            continue;
        const auto kind = ConsumableKindOf(object);
        if (!kind)
            continue;
        bool anyLands = true;
        auto effects = ConsumableEffects(actor, object->As<RE::MagicItem>(), *kind, &anyLands);
        stock.carried.push_back({object->GetFormID(), static_cast<int>(count), *kind, std::move(effects), !anyLands});
    }
}

// The alchemy effects in force on an actor -- a potion's, a poison's, a
// food's, an ingredient's -- by name and strength.
//
// ALCHEMY sources only, because that is the stacking rule: alchemy effects
// do not add to one another, only the strongest of a name is in force, but
// they do stack with enchantments (UESP, Skyrim:Alchemy_Effects). A worn
// Fortify One-handed ring shares the potion's name and writes a different
// value (dev/RESEARCH.md 6); counting it would keep a follower off a potion
// that would have stacked. (Until 2026-09-16 any source counted, when the
// question was only "is something of this name up".)
//
// An INSTANT effect has duration 0 and never lingers here, so on a vanilla
// game a Restore is never listed and the settle time in MinimumCooldown
// does the spacing. Potion overhauls convert restores to over-time effects,
// and there this is the exact answer where a fixed settle would be a guess.
// A Fortify or a Resist runs for a minute and is listed throughout.
std::vector<ft::RunningEffect> RunningEffects(RE::Actor *actor)
{
    using Type = RE::MagicSystem::SpellType;
    std::vector<ft::RunningEffect> out;
    ForEachActiveEffect(actor, [&out](RE::ActiveEffect &ae) {
        // duration 0 is an instant effect that has already happened.
        if (!(ae.duration > 0.0f && ae.elapsedSeconds < ae.duration))
            return;
        const auto type = ae.spell ? ae.spell->GetSpellType() : Type::kSpell;
        if (type != Type::kPotion && type != Type::kPoison && type != Type::kIngredient)
            return;
        // The strength as the record of what applied it has it, not as it
        // runs: the bag's side is read off the records too (ConsumableEffects),
        // and the two must be the same kind of number. As it runs, a mod's
        // rescaling after it lands reads as a weaker dose than the same food
        // in the bag: Gourmet's goat cheese, 25 on the record, ran at 10, and
        // "eat the strongest" ate one every few seconds (2026-09-24).
        const char *name = ae.effect->baseEffect->GetFullName();
        if (name && *name)
            out.push_back({name, ae.effect->effectItem.magnitude});
    });
    return out;
}

// The three stats a restore can fill, and only those: a value modifier on
// anything else (a regeneration rate, a skill) is a boon, not a refill.
bool Refillable(RE::ActorValue av)
{
    return av == RE::ActorValue::kHealth || av == RE::ActorValue::kMagicka || av == RE::ActorValue::kStamina;
}

// A healing spell: one of its effects a boon that refills health -- Healing
// Hands, Heal Other, a mod's own -- read off the effect records, not the
// names, as a potion's restore is (PotionNeedOn).
bool RestoresHealth(const RE::MagicItem *spell)
{
    if (!spell)
        return false;
    return std::any_of(spell->effects.begin(), spell->effects.end(), [](const RE::Effect *effect) {
        const auto *base = effect ? effect->baseEffect : nullptr;
        return base && !base->IsDetrimental() && !base->IsHostile() &&
               base->GetArchetype() == RE::EffectArchetypes::ArchetypeID::kValueModifier &&
               base->data.primaryAV == RE::ActorValue::kHealth;
    });
}

// A hand on its way to a spell or holding it: starting, charging, charged
// and held, casting. Not idle, and not the interrupt states it passes
// through on the way out.
bool HandBusy(RE::MagicCaster::State state)
{
    using S = RE::MagicCaster::State;
    return state == S::kUnk01 || state == S::kUnk02 || state == S::kReady || state == S::kUnk04 ||
           state == S::kCharging || state == S::kCasting;
}

// Someone of the party casting a heal at `target` (core/Approach.h,
// GiveClaim::healing): one of our casts armed for them, from the arm --
// before the AI has begun it -- or any hand of `casters` charging or
// casting a healing spell with them as its desired target, which is how
// the combat AI's own heals on an ally are seen. Nobody: an empty claim.
ft::GiveClaim HealClaimOn(RE::Actor *target, const std::vector<RE::Actor *> &casters)
{
    ft::GiveClaim claim;
    if (!target)
        return claim;
    const auto targetId = target->GetFormID();
    claim.by = ArmedCastAt(
        targetId, [](std::uint32_t form) { return RestoresHealth(RE::TESForm::LookupByID<RE::MagicItem>(form)); });
    if (claim.by == 0)
    {
        using Source = RE::MagicSystem::CastingSource;
        for (RE::Actor *caster : casters)
        {
            if (claim.by != 0)
                break;
            if (!caster)
                continue;
            for (const Source source : {Source::kLeftHand, Source::kRightHand})
            {
                const auto *hand = caster->GetMagicCaster(source);
                if (hand && hand->currentSpell && HandBusy(hand->state.get()) &&
                    hand->desiredTarget.get().get() == target && RestoresHealth(hand->currentSpell))
                {
                    claim.by = caster->GetFormID();
                    break;
                }
            }
        }
    }
    claim.healing = claim.by != 0;
    return claim;
}

// Whom an actor is fighting, as the engine sees it, if they are still
// alive: the dead are nobody's target.
ft::ActorId LiveTargetOf(RE::Actor *actor)
{
    auto target = actor ? actor->GetActorRuntimeData().currentCombatTarget.get() : nullptr;
    return target && !target->IsDead() ? target->GetFormID() : 0;
}

} // namespace

ft::Stat ReadStat(RE::Actor *actor, RE::ActorValue av)
{
    auto *owner = actor->AsActorValueOwner();
    if (!owner)
        return {};
    // Current is the damaged value. The maximum is that less the damage
    // modifier, as the HUD's own meter fills (ActorValueMeter::GetFillPct,
    // 51660 on 1.6.1170): the base and both other modifiers, so the
    // TEMPORARY one a follower's Fortify enchantment or potion lands in
    // counts (the player's goes in the permanent one, dev/MODIFIERS.md) --
    // reading the permanent value alone put 346 over 246 (2026-09-09).
    //
    // Not the permanent value plus the temporary modifier, though it is
    // the same sum: the engine adds the modifiers and then the base
    // (38462), and the other order can land a rounding below it, a full
    // bar that "< 100%" never sees as full. A restore clamps the damage
    // modifier at exactly 0 (38468), so undamaged the two here are one
    // number. Their ratio is what the rules read, so both are logged in
    // Tactics.cpp to make a wrong reading visible rather than merely wrong.
    const float current = owner->GetActorValue(av);
    return ft::Stat{current, current - actor->GetActorValueModifier(RE::ACTOR_VALUE_MODIFIER::kDamage, av)};
}

// Each boon of the bottle as its record has it. A value modifier on health,
// magicka or stamina is a restore, read as the stat stands on them --
// instant on a vanilla bottle, over time under a potion overhaul, and a
// refill either way. Any other boon that lasts is held against what runs
// on them, by name and strength, as the bag's own are (RunningEffects,
// LastingOf). A bane is no reason to hand it over and is passed by; an
// instant boon of any other kind is not judged (`unread`).
ft::PotionNeedSeen PotionNeedOn(RE::AlchemyItem *potion, RE::Actor *target)
{
    ft::PotionNeedSeen seen;
    if (!potion || !target)
        return seen;
    using Archetype = RE::EffectArchetypes::ArchetypeID;
    for (auto *effect : potion->effects)
    {
        auto *base = effect ? effect->baseEffect : nullptr;
        if (!base || base->IsDetrimental() || base->IsHostile())
            continue;
        const auto archetype = base->GetArchetype();
        const RE::ActorValue av = base->data.primaryAV;
        if (archetype == Archetype::kValueModifier && Refillable(av))
            seen.restores.push_back(ReadStat(target, av));
        else if (effect->GetDuration() > 0)
        {
            const char *name = base->GetFullName();
            if (name && *name)
                seen.lasting.push_back({name, effect->GetMagnitude()});
            else
                seen.unread = true;
        }
        else
            seen.unread = true;
    }
    seen.inForce = RunningEffects(target);
    return seen;
}

namespace
{

// One random number for one evaluation: what every "any" action indexes
// with (Snapshot::roll). Drawn here, on the game side, so that the rule
// engine stays a pure function of its snapshot and a test names the choice
// instead of sampling for it.
//
// A generator of our own rather than the engine's: this is asked once per
// follower per tick, nothing in the game depends on the sequence, and a
// thread_local one needs no lock. Seeded from the platform's entropy, so
// two followers evaluated on the same tick do not choose in step.
std::uint32_t Roll()
{
    static thread_local std::mt19937 gen{std::random_device{}()};
    return gen();
}

// The steps of a snapshot, in the order BuildSnapshot takes them: the
// actor's own stats, blows and traits; the party, the enemies and the
// corpses; the hands; the spells known with their costs; the effects
// running; the bag. Each timed, so the cost line says which one a slow snapshot is
// paying for rather than the whole.
enum class Step : std::size_t
{
    Self,
    Party,
    // The allies' and enemies' traits alone, one sample each, inside Party.
    Traits,
    Hands,
    Spells,
    Effects,
    Bag,
    COUNT
};
constexpr std::array<const char *, static_cast<std::size_t>(Step::COUNT)> kStepNames{
    "self", "party", "traits(each, in party)", "hands", "spells", "effects", "bag"};
std::array<StepCost, static_cast<std::size_t>(Step::COUNT)> g_stepCost;

void Charge(Step step, std::chrono::steady_clock::time_point since)
{
    const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - since).count();
    StepCost &cost = g_stepCost[static_cast<std::size_t>(step)];
    cost.totalUs += us;
    cost.maxUs = (std::max)(cost.maxUs, us);
    ++cost.samples;
}

// The bag: the potions, food and ingredients; the items of the loadout as
// the pin book sees them, with each variant the bag holds; what is pinned.
// Each a walk of the inventory, and a step of its own on the cost line.
// The scrolls, the spells of the loadout and the soul gems are the spell
// step's (BuildSnapshot), once: until 2026-09-19 this repeated all three,
// left over from a day of reading the bag on demand (on the player it
// measured about a millisecond of a 20 ms snapshot, not worth the
// machinery).
void FillBag(RE::Actor *actor, ft::Snapshot &s)
{
    ScanPotions(actor, s.potions);
    // What they could hold or wear, as the pin book sees it, and what is
    // pinned. A walk of their inventory that keeps only the equipable kinds;
    // the potion scan above walks it too, and the two could share one pass
    // if the cost ever showed, which at tens of microseconds it does not.
    for (const auto &[object, entry] : actor->GetInventory())
    {
        if (!object || entry.first <= 0)
            continue;
        if (!(object->Is(RE::FormType::Weapon) || object->Is(RE::FormType::Armor) || object->Is(RE::FormType::Ammo) ||
              object->Is(RE::FormType::Light)))
            continue;
        // The form, whichever variant; and each variant the bag holds once,
        // for a rule that names one (Action::variant). A variant's count is
        // summed over its rows.
        s.loadout.push_back(DescribeHoldable(actor, object));
        std::vector<ft::ItemVariant> variants;
        const auto noted = [&](const ft::ItemVariant &variant) {
            return std::any_of(variants.begin(), variants.end(),
                               [&](const ft::ItemVariant &had) { return ft::SameVariant(had, variant); });
        };
        std::int32_t listed = 0;
        auto *lists = entry.second ? entry.second->extraLists : nullptr;
        if (lists)
        {
            for (const auto *list : *lists)
            {
                if (!list)
                    continue;
                listed += list->GetCount();
                if (ft::ItemVariant variant = VariantOf(list); !noted(variant))
                    variants.push_back(std::move(variant));
            }
        }
        if (entry.first > listed && !noted(ft::ItemVariant{}))
            variants.emplace_back();
        for (const ft::ItemVariant &variant : variants)
            s.loadout.push_back(DescribeHoldable(actor, object, variant));
    }
    // The player's "pins" are what they have on: an equip rule of theirs is
    // done when the thing is worn, and nothing chooses for them to pin
    // against (game/Pins.h, WornAsPins).
    s.worn = WornAsPins(actor);
    s.pins = actor->IsPlayerRef() ? s.worn : PinsOf(s.self);
}

} // namespace

ft::Snapshot BuildSnapshot(RE::Actor *actor, double now, const std::vector<std::uint32_t> &priced)
{
    ft::Snapshot s;

    if (!actor)
        return s;

    s.self = actor->GetFormID();
    s.now = now;
    s.roll = Roll();

    // Where the time goes, step by step, for the cost line (TakeSnapshotCosts).
    auto last = std::chrono::steady_clock::now();
    const auto lap = [&last](Step step) {
        Charge(step, last);
        last = std::chrono::steady_clock::now();
    };

    s.health = ReadStat(actor, RE::ActorValue::kHealth);
    s.magicka = ReadStat(actor, RE::ActorValue::kMagicka);
    s.stamina = ReadStat(actor, RE::ActorValue::kStamina);

    s.inCombat = actor->IsInCombat();
    ReadPlaces(actor, s);
    s.voiceRecovery = VoiceRecoveryOf(actor);
    for (const auto kind : {ft::ActionKind::PowerAttack, ft::ActionKind::Bash, ft::ActionKind::PowerBash})
    {
        const BlowPlan plan = PlanBlow(actor, kind);
        s.BlowFor(kind) = {plan.Possible(), plan.perk, plan.stamina, plan.reach};
    }

    s.traits = ReadTraits(actor);
    lap(Step::Self);

    // Whom the follower is fighting, as the engine sees it: what "current
    // target" resolves to.
    s.currentTarget = LiveTargetOf(actor);

    // The party, the enemies and the corpses: who is who is core's
    // (core/Party.h, AssembleParty, tested) over one walk of the loaded
    // actors, each read the same way; the views are then built for the
    // ones chosen, in the order the plan gives.
    auto *player = RE::PlayerCharacter::GetSingleton();
    const auto viewOf = [&](RE::Actor *other) {
        ft::ActorView view;
        view.id = other->GetFormID();
        view.health = ReadStat(other, RE::ActorValue::kHealth);
        view.magicka = ReadStat(other, RE::ActorValue::kMagicka);
        view.stamina = ReadStat(other, RE::ActorValue::kStamina);
        view.distance = actor->GetPosition().GetDistance(other->GetPosition());
        view.reachDistance = ReachDistance(actor, other);
        view.target = LiveTargetOf(other);
        const auto started = std::chrono::steady_clock::now();
        view.traits = ReadTraits(other);
        Charge(Step::Traits, started);
        return view;
    };
    std::vector<ft::ActorSeen> loaded;
    std::unordered_map<ft::ActorId, RE::Actor *> byId;
    if (auto *lists = RE::ProcessLists::GetSingleton())
    {
        auto *noReanimate = RE::TESForm::LookupByID<RE::BGSKeyword>(kMagicNoReanimateKeyword);
        lists->ForEachHighActor([&](RE::Actor *otherPtr) {
            if (!otherPtr || otherPtr == player)
                return RE::BSContainer::ForEachResult::kContinue;
            RE::Actor &other = *otherPtr;
            ft::ActorSeen seen;
            seen.id = other.GetFormID();
            seen.dead = other.IsDead();
            if (!seen.dead)
            {
                seen.teammate = other.IsPlayerTeammate();
                seen.inCombat = other.IsInCombat();
                seen.hostile = player && other.IsHostileToActor(player);
            }
            else
            {
                seen.commanded = other.IsCommandedActor();
                seen.noReanimate = noReanimate && other.HasKeyword(noReanimate);
                seen.distance = actor->GetPosition().GetDistance(other.GetPosition());
                seen.level = static_cast<int>(other.GetLevel());
            }
            loaded.push_back(seen);
            byId[seen.id] = otherPtr;
            return RE::BSContainer::ForEachResult::kContinue;
        });
    }
    if (player)
        byId[player->GetFormID()] = player;
    const ft::PartyPlan party = ft::AssembleParty(actor->GetFormID(), player ? player->GetFormID() : 0,
                                                  player && !player->IsDead(), loaded, s.currentTarget);
    const auto actorOf = [&](ft::ActorId id) -> RE::Actor * {
        const auto it = byId.find(id);
        return it != byId.end() ? it->second : RE::TESForm::LookupByID<RE::Actor>(id);
    };
    // Who could be casting a heal at one of them: the party and this
    // follower (HealClaimOn).
    std::vector<RE::Actor *> casters{actor};
    for (const ft::ActorId id : party.allies)
        if (auto *other = actorOf(id))
            casters.push_back(other);
    for (const ft::ActorId id : party.allies)
        if (auto *other = actorOf(id))
        {
            s.allies.push_back(viewOf(other));
            // What a potion given to them is held against: their alchemy
            // in force, as the follower's own is read below. One more walk
            // of an effect list per ally; enemies are never given anything.
            s.allies.back().alchemy = RunningEffects(other);
            // Who else is seeing to them with a potion, and whether this
            // follower has given up walking to them (game/Approach.h).
            const double clock = TacticsSeconds();
            s.allies.back().giving = GiveClaimOn(id, clock);
            // No giver on them: is someone healing them by spell instead?
            if (s.allies.back().giving.by == 0)
                s.allies.back().giving = HealClaimOn(other, casters);
            // Someone raising them from bleedout, and whether they have
            // been raised once already this fight (game/HelpUp.h).
            s.allies.back().helping = HelpClaimOn(id);
            s.allies.back().helpedUp = RaisedThisFight(id);
            s.allies.back().noWalk = WalkGivenUp(actor, id, clock);
        }
    // A taunt by this follower (core/Taunt.h): a follower's, in a fight,
    // where the selector's layout is read. What it could do to each enemy
    // is read only then.
    const bool taunts = !actor->IsPlayerRef() && s.inCombat && TauntsAvailable();
    for (const ft::ActorId id : party.enemies)
        if (auto *other = actorOf(id))
        {
            s.enemies.push_back(viewOf(other));
            if (taunts)
                s.enemies.back().taunt = ReadTauntSight(actor, other);
        }
    if (taunts)
    {
        const ft::TauntStyle &taunt = CurrentTauntStyle();
        s.tauntReach = taunt.reach;
        s.tauntStaminaCost = taunt.staminaCost * ReadStat(actor, RE::ActorValue::kStamina).max;
        NoteTauntSight(actor->GetFormID(), s.allies, s.enemies, s.tauntReach);
    }
    s.corpses = party.corpses;
    // How far a follower will walk to hand a potion over (core/Approach.h):
    // in a fight, with the setting on and combat areas to draw them with.
    // The player gives nothing (core/Routes.h). Not for a moment after a
    // walk given up as stuck or too slow (game/Approach.h).
    if (!actor->IsPlayerRef() && s.inCombat && CurrentSettings().giveApproach && CombatAreasAvailable() &&
        !ApproachResting(actor, TacticsSeconds()))
        s.approachReach = CurrentSettings().approach.reach;
    // Raising one of the party from bleedout (core/HelpUp.h): a follower's,
    // in a fight. The cost is in stamina points, a share of their maximum.
    if (!actor->IsPlayerRef() && s.inCombat)
    {
        const ft::HelpUpStyle &help = CurrentHelpUpStyle();
        s.helpUpReach = help.reach;
        // Run to help up goes as far as a give walks, where the follower
        // can be drawn at all (game/CombatArea.h).
        if (CombatAreasAvailable())
            s.helpUpRunReach = CurrentSettings().approach.reach;
        s.helpUpStaminaCost = help.staminaCost * ReadStat(actor, RE::ActorValue::kStamina).max;
        s.helpUpResting = HelpUpResting(actor, TacticsSeconds());
    }

    lap(Step::Party);
    for (const bool left : {false, true})
    {
        auto &hand = left ? s.leftWeapon : s.rightWeapon;
        const Hand which = left ? Hand::Left : Hand::Right;
        if (auto *weapon = PoisonableWeaponIn(actor, left))
        {
            hand.takesPoison = true;
            hand.poisoned = WeaponPoisoned(actor, weapon, which);
        }
        if (auto *weapon = WeaponIn(actor, left))
        {
            const WeaponCharge c = ChargeOf(actor, weapon, which);
            hand.enchanted = c.enchanted;
            hand.charge = c.charge;
            hand.maxCharge = c.maxCharge;
            hand.costPerHit = c.costPerHit;
            hand.bound = weapon->IsBound();
        }
    }
    s.soulGems = ScanSoulGems(actor);

    s.potions.running = RunningEffects(actor);
    // What a poison would land on, as far as can be told before the blow:
    // the follower's own mark. One more walk of an effect list, and only
    // with a mark.
    if (auto *mark = s.currentTarget ? RE::TESForm::LookupByID<RE::Actor>(s.currentTarget) : nullptr)
        s.targetRunning = RunningEffects(mark);

    lap(Step::Hands);
    // Spells: what they know and what is in hand, ids only -- Snapshot never
    // sees an RE:: type -- and which of the records read is known, used
    // today or castable is core's (core/Spells.h, ClassifySpells, tested);
    // this reads the records, and prices the castable spells a rule names.
    std::vector<ft::SpellSeen> seen;
    if (auto *npc = actor->GetActorBase())
    {
        if (auto *list = npc->GetSpellList())
        {
            for (std::uint32_t i = 0; i < list->numShouts; ++i)
            {
                RE::TESShout *shout = list->shouts[i];
                if (!shout)
                    continue;
                ft::SpellSeen fact;
                fact.id = shout->GetFormID();
                fact.kind = ft::SpellSeen::Kind::Shout;
                fact.wrapper = IsWrapperShout(fact.id);
                fact.highestWord = HighestUnlockedWord(shout);
                seen.push_back(fact);
            }
        }
    }
    for (const auto &[object, entry] :
         actor->GetInventory([](RE::TESBoundObject &obj) { return obj.Is(RE::FormType::Scroll); }))
    {
        if (!object)
            continue;
        ft::SpellSeen fact;
        fact.id = object->GetFormID();
        fact.kind = ft::SpellSeen::Kind::Scroll;
        fact.carried = entry.first;
        seen.push_back(fact);
    }
    // The staves carried, by the weapon's own form, which is what a Staff
    // rule names. Whether a copy can pay is asked only of one a rule names
    // (Sensors.h): it walks the staff's copies.
    for (const auto &[object, entry] : actor->GetInventory([](RE::TESBoundObject &obj) {
             const auto *weapon = obj.As<RE::TESObjectWEAP>();
             return weapon && weapon->IsStaff();
         }))
    {
        auto *staff = object ? object->As<RE::TESObjectWEAP>() : nullptr;
        if (!staff)
            continue;
        ft::SpellSeen fact;
        fact.id = staff->GetFormID();
        fact.kind = ft::SpellSeen::Kind::Staff;
        fact.carried = entry.first;
        if (std::find(priced.begin(), priced.end(), fact.id) != priced.end())
            fact.charged = StaffCastOf(actor, staff).canPay;
        seen.push_back(fact);
    }
    std::unordered_map<std::uint32_t, RE::SpellItem *> spellsById;
    ForEachSpell(actor, [&](RE::SpellItem *spell) {
        ft::SpellSeen fact;
        fact.id = spell->GetFormID();
        if (IsPower(spell))
        {
            fact.kind = ft::SpellSeen::Kind::Power;
            fact.greater = spell->GetSpellType() == RE::MagicSystem::SpellType::kPower;
            fact.usedToday = fact.greater && actor->IsInCastPowerList(spell);
        }
        else
        {
            fact.castable = IsCastable(spell);
            spellsById[fact.id] = spell;
        }
        seen.push_back(fact);
    });
    const ft::SpellsKnown known = ft::ClassifySpells(seen);
    s.spells.known.insert(s.spells.known.end(), known.known.begin(), known.known.end());
    s.spells.usedToday.insert(s.spells.usedToday.end(), known.usedToday.begin(), known.usedToday.end());
    s.spells.spent.insert(s.spells.spent.end(), known.spent.begin(), known.spent.end());
    for (const std::uint32_t id : known.castable)
    {
        RE::SpellItem *spell = spellsById[id];
        // As the pin book sees it, for an equip rule.
        s.loadout.push_back(DescribeHoldable(actor, spell));
        // Priced only if a rule names it (Sensors.h): the engine's cost
        // calculation is the dear part of the whole snapshot.
        if (std::find(priced.begin(), priced.end(), id) == priced.end())
            continue;
        // Their cost, not the base cost: CalculateMagickaCost applies their
        // skill and perks, which is what the AI will charge them.
        const bool dualable = CanDualCast(actor, spell);
        s.spells.costs.push_back(
            {id, spell->CalculateMagickaCost(actor), dualable, dualable ? DualCastCost(actor, spell) : 0.0f});
    }

    lap(Step::Spells);
    // What each cast a rule names would put on whom it reaches, as the
    // engine lands it (AddLandings); what is in force on each of them is
    // their traits' (ReadTraits). Timed as its own step: the engine's test,
    // once per effect, actor and way of casting.
    for (const std::uint32_t id : priced)
        AddLandings(actor, id, s);

    lap(Step::Effects);
    FillBag(actor, s);
    lap(Step::Bag);

    return s;
}

std::vector<StepCost> TakeSnapshotCosts()
{
    std::vector<StepCost> out;
    for (std::size_t i = 0; i < g_stepCost.size(); ++i)
    {
        StepCost step = g_stepCost[i];
        step.name = kStepNames[i];
        out.push_back(step);
        g_stepCost[i] = {};
    }
    return out;
}

std::string FollowerMarks(RE::Actor *actor)
{
    if (!actor)
        return "no actor";
    const auto in = [actor](std::uint32_t id) {
        const auto *faction = RE::TESForm::LookupByID<RE::TESFaction>(id);
        return faction && actor->IsInFaction(faction) ? 1 : 0;
    };
    return fmt::format("teammate={} current={} dismissed={} potential={}", actor->IsPlayerTeammate() ? 1 : 0,
                       in(kCurrentFollowerFaction), in(kDismissedFollowerFaction), in(kPotentialFollowerFaction));
}

bool IsDismissedFollower(RE::Actor *actor)
{
    if (!actor)
        return false;
    // Looked up each call rather than cached: the cache would be the one
    // thing here that outlives a load, and a faction is a pointer lookup.
    const auto *faction = RE::TESForm::LookupByID<RE::TESFaction>(kDismissedFollowerFaction);
    return faction && actor->IsInFaction(faction);
}

bool IsPerson(RE::Actor *actor)
{
    if (!actor)
        return false;
    struct Keywords
    {
        RE::BGSKeyword *npc, *animal, *creature;
    };
    static const Keywords k = [] {
        const auto by = [](const char *id) { return RE::TESForm::LookupByEditorID<RE::BGSKeyword>(id); };
        return Keywords{by("ActorTypeNPC"), by("ActorTypeAnimal"), by("ActorTypeCreature")};
    }();
    const auto has = [&](const RE::BGSKeyword *keyword) { return keyword && actor->HasKeyword(keyword); };
    // Marked a person: that settles it, whatever else is on the race. A
    // werewolf's beast race carries the creature keyword over an NPC.
    if (has(k.npc))
        return true;
    return !has(k.animal) && !has(k.creature);
}

} // namespace ft::game
