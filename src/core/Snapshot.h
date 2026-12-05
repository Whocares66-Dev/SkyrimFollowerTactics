#pragma once
// Snapshot: everything the rule engine is allowed to know about the world.
//
// HARD RULE: no RE:: types below this line, ever. This header must compile
// with a plain C++23 compiler and no Skyrim, no SKSE, no CommonLibSSE.
// That is the only reason any of this is testable -- there is no headless
// test harness for Skyrim, so the logic has to not need the game.
//
// src/game/ builds one of these per follower per tick. Everything in
// src/core/ consumes it and nothing else.

#include "Approach.h"
#include "Kinds.h"
#include "Loadout.h"
#include "Rule.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ft
{

using ActorId = std::uint32_t; // a FormID, as the game reports it

// The player is always 0x14. Named here so the evaluator does not carry a
// bare magic number, and so src/game/ and src/core/ agree on it.
inline constexpr ActorId kPlayerFormID = 0x14;

struct Stat
{
    float current{0.0f};
    float max{0.0f};

    [[nodiscard]] constexpr float Pct() const noexcept
    {
        return max > 0.0f ? current / max : 0.0f;
    }
};

// An effect in force on someone right now, or one a thing would put there,
// by the name the game shows, and how strongly. The strength is the point:
// alchemy effects do not add to one another -- only the strongest of a name
// is in force (UESP, Skyrim:Alchemy_Effects) -- so a second bottle is worth
// taking only when it would beat what is already there. Different effects
// stack freely: a Fortify Health up is no reason not to drink a Resist Fire.
// A spell's carry what applied them too, `source` the spell, scroll, power
// or shout word and `effect` the base effect, and whether it was dual cast;
// a hidden one has no name, so only its record answers for it.
struct RunningEffect
{
    std::string name;
    float magnitude{0.0f};
    std::uint32_t source{0};
    std::uint32_t effect{0};
    bool dual{false};
};

// Does an effect in force leave one that would land nothing to do: at least
// as strong, dual cast where that one would be, and either the same record
// from the same thing -- which the engine only refreshes -- or of its name,
// which this snapshot holds does not stack with it within a family: alchemy
// with alchemy, spells with spells. Records against records: a mod that
// rescales an effect once it lands (Gourmet's food, run at 10 of a record's
// 25) cannot make the same dose read as weaker than itself.
[[nodiscard]] inline bool Covers(const RunningEffect &running, const RunningEffect &landing)
{
    if (running.magnitude < landing.magnitude || (landing.dual && !running.dual))
        return false;
    if (landing.effect != 0 && running.effect == landing.effect && running.source == landing.source)
        return true;
    return !landing.name.empty() && running.name == landing.name;
}

// Would taking or casting a thing add anything: one of its lasting effects
// not already covered by one in force (Covers). `lasting` is the thing's
// effects that last, as its record has them; `inForce` what runs on the
// actor from things of its family. A thing with nothing lasting -- a
// restore, an attack -- is not judged here (true): its cooldown spaces it.
[[nodiscard]] inline bool AnyWouldLand(const std::vector<RunningEffect> &lasting,
                                       const std::vector<RunningEffect> &inForce)
{
    if (lasting.empty())
        return true;
    return std::any_of(lasting.begin(), lasting.end(), [&](const RunningEffect &effect) {
        return std::none_of(inForce.begin(), inForce.end(),
                            [&](const RunningEffect &running) { return Covers(running, effect); });
    });
}

// What a potion on its way to someone would still do for them, read on
// them each step of a walk (game/Approach.cpp): the stats its restores
// fill, as they stand on them; its lasting boons, as its record has them;
// the alchemy running on them. An effect the game side could put in
// neither is `unread`. Until 2026-12-04 a walk asked only whether their
// HEALTH was full, so a Restore Magicka or a Fortify carried to someone
// unhurt was called off the moment it began, and never handed over.
struct PotionNeedSeen
{
    std::vector<Stat> restores;
    std::vector<RunningEffect> lasting;
    std::vector<RunningEffect> inForce;
    bool unread{false};
};

// Is the bottle still worth handing over: a stat it restores below its
// top, a lasting boon not already covered on them (AnyWouldLand), or an
// effect not read -- which is not judged, since giving up a walk on what
// is not known would be a guess, and the walk's deadline bounds it anyway.
// A bottle with nothing in it does nothing.
[[nodiscard]] inline bool PotionStillWanted(const PotionNeedSeen &seen)
{
    if (seen.unread)
        return true;
    if (std::any_of(seen.restores.begin(), seen.restores.end(),
                    [](const Stat &s) { return s.max > 0.0f && s.current < s.max; }))
        return true;
    return !seen.lasting.empty() && AnyWouldLand(seen.lasting, seen.inForce);
}

// What is true of an actor beyond the numbers, read off the actor each
// tick: the statuses it is in, as one bit each. The same for the follower,
// the player, an ally and an enemy, so a Status condition asks the same
// question of any of them.
struct ActorTraits
{
    bool boss{false};
    std::uint32_t status{0};
    // The share of physical damage the actor's armour turns away, 0 to
    // 0.8: the rating with the hidden per-piece bonus, scaled and capped as
    // the engine does it.
    float armor{0.0f};
    // The resistance to each kind of damage, as the game holds it: percent,
    // negative for a weakness, uncapped. Melee, Ranged and Any stay 0;
    // armour is the physical answer.
    std::array<float, static_cast<std::size_t>(DamageKind::COUNT)> resist{};

    // What has hit the actor in the last few seconds, a bit per DamageKind,
    // and who did it last: the Attacked by condition, and the Attacker
    // target. From the hit table on the game side.
    std::uint8_t hitBy{0};
    ActorId attacker{0};

    // How many summons and raised corpses the actor commands right now:
    // the engine's commanded-actor list, counted. The Summon condition.
    int summons{0};

    // The effects running on the actor, by name: for each, the FormID of
    // every base effect of its name, whatever applied it -- a scroll's
    // Oakflesh is the spell's, a food's Fortify Health Regeneration a
    // potion's. The Effect condition.
    std::vector<std::uint32_t> effects;

    [[nodiscard]] bool HasEffect(std::uint32_t effect) const noexcept
    {
        return effect != 0 && std::find(effects.begin(), effects.end(), effect) != effects.end();
    }

    // What spells, scrolls, powers and shouts have in force on the actor,
    // live and acting, hidden ones by their record alone: what a cast at
    // them is held against (Evaluator.cpp, OutcomeOn). Not abilities or
    // enchantments, which stack with a spell of the same name as they do
    // with a potion, and not alchemy (PotionStock::running): each family is
    // asked of its own.
    std::vector<RunningEffect> running;

    // What is in the actor's hands, a bit per DamageKind: Melee for a
    // blade, Ranged for a bow or crossbow, Magic for a spell or a staff,
    // and the kind of damage any of it does -- an enchantment's, a staff's
    // or a spell's effects, a poison on the blade. The Using condition.
    std::uint8_t wielding{0};

    [[nodiscard]] constexpr bool Using(DamageKind kind) const noexcept
    {
        if (kind == DamageKind::Any)
            return wielding != 0;
        return (wielding & Bit(kind)) != 0;
    }

    constexpr void Wield(DamageKind kind) noexcept
    {
        wielding |= Bit(kind);
    }

    [[nodiscard]] constexpr bool HitBy(DamageKind kind) const noexcept
    {
        if (kind == DamageKind::Any)
            return hitBy != 0;
        return (hitBy & Bit(kind)) != 0;
    }

    [[nodiscard]] constexpr float Resist(DamageKind kind) const noexcept
    {
        return resist[static_cast<std::size_t>(kind)];
    }

    constexpr void SetResist(DamageKind kind, float value) noexcept
    {
        resist[static_cast<std::size_t>(kind)] = value;
    }

    [[nodiscard]] constexpr bool Has(StatusKind kind) const noexcept
    {
        return (status & Bit(kind)) != 0;
    }

    constexpr void Set(StatusKind kind) noexcept
    {
        status |= Bit(kind);
    }

    // What kind of being the actor is, a bit per TypeKind, set by the game
    // side from the race and the actor's keywords. The Type condition.
    std::uint32_t kinds{0};

    // Of this kind: the kind's own bit, or for a group's head any member's.
    [[nodiscard]] constexpr bool Is(TypeKind kind) const noexcept
    {
        if ((kinds & Bit(kind)) != 0)
            return true;
        return IsGroupHead(kind) && (kinds & GroupBits(kind)) != 0;
    }

    constexpr void SetType(TypeKind kind) noexcept
    {
        kinds |= Bit(kind);
    }
};

// Another actor as a condition reads them: an ally (the player among
// them) or an enemy, the same view either way.
struct ActorView
{
    ActorId id{0};
    Stat health{};
    float distance{0.0f};
    // Whom they are fighting -- an enemy's mark, the player's or a
    // follower's; an ally's target -- or 0 for nobody, the dead included.
    ActorId target{0};
    ActorTraits traits{};
    Stat magicka{};
    Stat stamina{};
    // How far a swing has to reach to strike them, as the engine's melee
    // test measures it (dev/ACTIONS.md 6): centre to centre, less both
    // bodies. What a blow's reach is held against.
    float reachDistance{0.0f};
    // The alchemy in force on them, as PotionStock::running is for the
    // follower: what a potion given to them is held against, so a Fortify
    // already up on the player is not handed a second time. Read for the
    // allies only; an enemy is never given anything.
    std::vector<RunningEffect> alchemy;
    // Another of the party seeing to them with a potion: walking over, or
    // having just handed one (core/Approach.h). Read for the allies only.
    GiveClaim giving{};
    // This follower has given up walking to them for a while, after walks
    // that failed (game/Approach.cpp): a give reaches them only by hand.
    bool noWalk{false};
    // Another of the party raising them from bleedout right now (`by`, the
    // helper), or one who just has (core/HelpUp.h, game/HelpUp.cpp). Read
    // for the allies only.
    GiveClaim helping{};
    // Raised from bleedout once already this fight: once a fight each.
    bool helpedUp{false};
    // What a taunt by this follower could do to them (core/Taunt.h). Read
    // for the enemies only.
    struct TauntSight
    {
        // Their fight knows this follower -- they are among the targets of
        // the enemy's combat group -- and the enemy chooses by the engine's
        // own target selector, not one a script fixed: a taunt could turn
        // them.
        bool knowsUs{false};
        // This follower sees them: one shouts at whom one sees.
        bool inSight{false};
    } taunt{};
};

// A corpse nearby: dead, not already raised or summoned, loaded. Its level
// is what a Reanimate's cap is measured against.
struct CorpseView
{
    ActorId id{0};
    int level{0};
    float distance{0.0f};
};

// What the follower carries to drink, eat or apply, with what each bottle
// does. Populated by an inventory scan in src/game/, which is expensive --
// see the sensor gating note in dev/PLAN.md section 3.3.
struct PotionStock
{
    // One effect of a bottle, by the name the game shows for it, with what
    // the bottle has of it. A potion's boons and a poison's banes: what a
    // Strongest or Weakest policy chooses by. Strength is the magnitude,
    // and among equal magnitudes the duration -- a lingering poison's
    // "1 point for 15 s" over its "1 point for 10 s" -- and for an effect
    // with no magnitude at all (Invisibility, Paralysis) the duration.
    struct Effect
    {
        std::string name;
        float magnitude{0.0f};
        float duration{0.0f};
        // A lingering boon: a Fortify, a Resist, a Regenerate -- what a
        // follower is worth buffing with before the swords come out, as
        // against a Restore, which is the emergency being saved for. Judged
        // on the game side from the effect record, not from its name, so a
        // mod's own Fortify counts (src/game/Effects.cpp, dev/ACTIONS.md).
        // Meaningless on a poison, where every bane goes at the enemy.
        bool buff{false};
        // A bane: Detrimental or Hostile on the record. Kept beside the boons
        // rather than dropped at the scan, so the rules see the whole item --
        // a wine's regeneration damage beside its resist -- and ChoosableBy
        // decides which half a rule may choose it by.
        bool harmful{false};

        [[nodiscard]] bool StrongerThan(const Effect &o) const noexcept
        {
            return magnitude != o.magnitude ? magnitude > o.magnitude : duration > o.duration;
        }
    };

    // Whether an effect would gain nothing: one of its name is already in
    // force at least as strongly. Magnitude alone, not duration -- a
    // second dose of equal strength only lengthens what is up, which is not
    // worth a bottle mid-fight. An effect with no magnitude (Paralysis) is
    // outdone by any of its name. What is in force against a bottle that
    // gives the same effect weaker is a bottle spent for nothing; against
    // one that gives it stronger, a real gain, the weaker still running.
    //
    // Known exception, not modelled: Weakness to Magic and Weakness to
    // Poison DO stack with themselves (the same UESP note). Telling them
    // apart would take their names, and a table of names is what the effect
    // record route exists to avoid; the cost is a follower passing over a
    // second Weakness it could have stacked.
    [[nodiscard]] static bool Outdone(const std::vector<RunningEffect> &inForce, const Effect &e)
    {
        return std::any_of(inForce.begin(), inForce.end(),
                           [&](const RunningEffect &r) { return r.name == e.name && r.magnitude >= e.magnitude; });
    }

    // Every consumable carried -- potion, food, ingredient, poison -- by
    // form, with its count, kind and effects: what a named consume rule
    // checks against, and what a policy chooses from. Names are display
    // and live on the game side. The kind is checked as well as the form
    // so a hand-edited profile cannot put food under drink-potion: that is
    // a rule that could never work, and the evaluator says so instead of
    // drinking it.
    struct Carried
    {
        std::uint32_t form{0};
        int count{0};
        ConsumableKind kind{ConsumableKind::Potion};
        std::vector<Effect> effects;
        // Nothing of it would take on the one consuming it, by the engine's
        // own landing test (game/Effects.cpp, LandsOn): its conditions or a
        // resistance refuse every effect. It would do nothing.
        bool refused{false};
    };
    std::vector<Carried> carried;

    [[nodiscard]] bool Refused(std::uint32_t form, ConsumableKind kind) const
    {
        for (const auto &c : carried)
            if (c.form == form && c.kind == kind)
                return c.refused;
        return false;
    }

    // The effects in force on the follower right now: a bottle that would
    // not beat one of them is not drunk, as a buff is not re-cast.
    //
    // Vanilla alchemy Restore Health is INSTANT -- duration 0, nothing
    // lingers -- so on an unmodded game it is never here and the settle
    // time in MinimumCooldown does the spacing. Potion overhauls commonly
    // convert restores to over-time effects (Potions Restore Over Time,
    // Apothecary, and others), and there a fixed settle is guesswork: the
    // dose might run for ten seconds. Asking the game whether the previous
    // dose is still working is exact, and it costs one walk of the
    // active-effect list we already have. A Fortify or a Resist runs for
    // a minute and is here throughout.
    std::vector<RunningEffect> running;

    // A carried thing's lasting boons, as its record has them: what a rule
    // naming it would take it for. Its banes do not count -- a wine's
    // regeneration damage is no reason to drink it -- nor an instant effect,
    // which never lingers to be in force.
    [[nodiscard]] std::vector<RunningEffect> LastingOf(std::uint32_t form, ConsumableKind kind) const
    {
        std::vector<RunningEffect> out;
        for (const auto &c : carried)
            if (c.form == form && c.kind == kind)
                for (const auto &e : c.effects)
                    if (e.duration > 0.0f && !e.harmful)
                        out.push_back({e.name, e.magnitude});
        return out;
    }

    [[nodiscard]] int CountOf(std::uint32_t form, ConsumableKind kind) const
    {
        for (const auto &c : carried)
            if (c.form == form && c.kind == kind)
                return c.count;
        return 0;
    }

    // The bottle a policy chooses: of that kind, with that effect, the
    // strongest or the weakest by it. 0 for none, and 0 when what is in
    // force already beats the one chosen.
    //
    // STRENGTH ALONE CHOOSES THE BOTTLE. What is in force only says whether
    // to take it now. A Weakest that finds its bottle already covered does
    // nothing this tick -- it does not reach past it for the next one up.
    // That is the whole point of asking for the weakest: the strong ones
    // are being kept back, and a rule that climbs to them when the cheap
    // one is in force spends exactly what the player meant to save. Found
    // in play on a Fortify Health Regeneration food (2026-09-19): with the
    // weak one running, "eat the weakest food" ate the strongest in the
    // bag.
    //
    // The bottle passed over is not wasted either way: for a lingering boon
    // a second of a name does not stack, and for a restore a second dose
    // under one still running is a bottle poured after the wound closed.
    // Either way the answer is to wait, not to spend more.
    //
    // A POISON is the exception and is STEERED instead: its dose lands on
    // the target, not the follower, so one the target already exceeds is
    // thrown away and the next that would bite is taken. ChosenForm then
    // falls back to the plain choice, so a poison is never withheld.
    [[nodiscard]] std::uint32_t Choose(ConsumableKind kind, std::string_view effect, bool strongest,
                                       const std::vector<RunningEffect> &inForce) const
    {
        const bool steer = kind == ConsumableKind::Poison;
        const Carried *best = nullptr;
        const Effect *bestEffect = nullptr;
        for (const auto &c : carried)
        {
            if (c.kind != kind || c.count <= 0)
                continue;
            for (const auto &e : c.effects)
            {
                if (e.name != effect || !ChoosableBy(kind, e) || (steer && Outdone(inForce, e)))
                    continue;
                if (!bestEffect || (strongest ? e.StrongerThan(*bestEffect) : bestEffect->StrongerThan(e)))
                {
                    best = &c;
                    bestEffect = &e;
                }
            }
        }
        // Steered candidates were passed over above, so this bites only on
        // what the follower takes themselves.
        return best && !Outdone(inForce, *bestEffect) ? best->form : 0;
    }

    // Which effects a rule may choose an item of this kind BY: a poison's
    // banes, since it goes at the enemy, and the boons of anything drunk or
    // eaten. The one place that says so. A wine carries both and is chosen
    // by its resist; its regeneration damage is no reason to drink it, and
    // no Strongest or Weakest can name it. The scan hands over every effect
    // an item has, so this is decided here, under test, and not filtered
    // away on the game side where nothing can test it.
    [[nodiscard]] static constexpr bool ChoosableBy(ConsumableKind kind, const Effect &e) noexcept
    {
        return kind == ConsumableKind::Poison ? e.harmful : !e.harmful;
    }

    // What an "any" action may take of a kind, of what it may be chosen by:
    // every bane a poison carries -- they all go at the enemy, so "put
    // something on the blade" needs no further judgement -- but only the
    // lingering boons of anything drunk or eaten. "Drink any potion" would
    // as happily pick the health potion being kept for the emergency, which
    // is the opposite of what a buff-before-the-fight rule is for.
    [[nodiscard]] static constexpr bool WantedByAny(ConsumableKind kind, const Effect &e) noexcept
    {
        return ChoosableBy(kind, e) && (kind == ConsumableKind::Poison || e.buff);
    }

    // A bottle an "any" may roll: of the kind, carried, and with at least
    // one effect it would be taken for that nothing in force already beats.
    // The roll therefore never lands on a bottle that would do nothing, and
    // a follower with a Fortify Health up still rolls among the rest.
    [[nodiscard]] bool Rollable(ConsumableKind kind, const Carried &c, const std::vector<RunningEffect> &inForce) const
    {
        return c.kind == kind && c.count > 0 && std::any_of(c.effects.begin(), c.effects.end(), [&](const Effect &e) {
                   return WantedByAny(kind, e) && !Outdone(inForce, e);
               });
    }

    // One thing of the kind carried, by the snapshot's roll: what an "any"
    // action chooses. Uniform over the FORMS carried and not over the
    // bottles, so twenty of one poison and one of another are equally
    // likely -- which is what makes emptying a bag of odds and ends into a
    // follower work as a tactic rather than as twenty of the commonest.
    // 0 for none.
    [[nodiscard]] std::uint32_t AnyForm(ConsumableKind kind, std::uint32_t roll,
                                        const std::vector<RunningEffect> &inForce) const
    {
        const auto total = static_cast<std::uint32_t>(std::count_if(
            carried.begin(), carried.end(), [&](const Carried &c) { return Rollable(kind, c, inForce); }));
        if (total == 0)
            return 0;
        std::uint32_t wanted = roll % total;
        for (const auto &c : carried)
            if (Rollable(kind, c, inForce) && wanted-- == 0)
                return c.form;
        return 0;
    }

    // One EFFECT of the kind carried, by the same roll: what a Strongest or
    // a Weakest with no effect named chooses by, before choosing the bottle.
    // Effects, not magnitudes, because magnitudes across effects do not
    // compare -- 3 points of Damage Health against 10 of Damage Stamina is
    // not a question with an answer -- so "the strongest poison" has to mean
    // "the strongest of one effect". Distinct names only: two bottles of
    // Damage Health do not make it twice as likely. Empty for none.
    //
    // The roll only ever lands on an effect the policy will actually take
    // something for, which is why it asks Choose rather than testing the
    // bottles itself: the two must agree, or "any" rolls a name and then
    // declines it. For a Weakest they part company -- an effect can have a
    // stronger bottle that would gain while its WEAKEST is already covered,
    // and that effect is no use to a rule that will only take the weakest.
    [[nodiscard]] std::string AnyEffect(ConsumableKind kind, std::uint32_t roll,
                                        const std::vector<RunningEffect> &inForce, bool strongest) const
    {
        std::vector<std::string_view> names;
        for (const auto &c : carried)
        {
            if (c.kind != kind || c.count <= 0)
                continue;
            for (const auto &e : c.effects)
                if (WantedByAny(kind, e) && !Outdone(inForce, e) &&
                    std::find(names.begin(), names.end(), e.name) == names.end() &&
                    Choose(kind, e.name, strongest, inForce) != 0)
                    names.emplace_back(e.name);
        }
        return names.empty() ? std::string{} : std::string(names[roll % names.size()]);
    }

    // Add a bottle, or one effect to a bottle already listed.
    void Add(std::uint32_t form, int count, ConsumableKind kind, const Effect &effect)
    {
        for (auto &c : carried)
        {
            if (c.form == form && c.kind == kind)
            {
                c.effects.push_back(effect);
                return;
            }
        }
        carried.push_back({form, count, kind, {effect}});
    }
};

// Spells the follower knows, what the ones a rule names cost, and what each
// of those would do to whom it reaches.
//
// FormIDs, opaque to core -- it never resolves them, it only asks whether
// one is in a list. Whom a cast would reach and whether anything of it
// would take there is the game side's reading of the engine; whether that
// is anything new, against what is running there, is core's (Evaluator.cpp,
// WouldHaveEffect). A buff like Oakflesh runs for sixty seconds, far longer
// than any cooldown worth choosing, so spacing cannot solve re-casting and
// only what is in force can.
struct SpellState
{
    std::vector<std::uint32_t> known;
    // The greater powers used today: the engine keeps them on the actor and
    // refuses one until the day turns, so a rule for one reports it rather
    // than firing into the refusal every cooldown.
    std::vector<std::uint32_t> usedToday;

    [[nodiscard]] bool UsedToday(std::uint32_t form) const
    {
        return std::find(usedToday.begin(), usedToday.end(), form) != usedToday.end();
    }

    // The staves carried that cannot pay for a cast: no copy holds the
    // charge one use costs THEM. The game judges it, since the cost is the
    // enchantment's with their perks and the charge is a copy's, or the
    // hand's for one in hand (game/Bag.h, ChargeOf).
    std::vector<std::uint32_t> spent;

    [[nodiscard]] bool Spent(std::uint32_t form) const
    {
        return std::find(spent.begin(), spent.end(), form) != spent.end();
    }

    // What each known spell costs THEM, in magicka, with their perks and skill
    // already applied. The game computes it; core only compares it against
    // the magicka they have, so a cast rule they cannot afford is reported as
    // such instead of firing a package the AI will decline.
    struct Cost
    {
        std::uint32_t form{0};
        float magicka{0.0f};
        // Whether they can dual cast it, and what that costs: the game
        // side's CanDualCast and DualCastCost (game/Spells.cpp).
        bool dualable{false};
        float dualMagicka{0.0f};
    };
    // Of the spells a rule names, not of every spell known: the game prices
    // those alone (game/Sensors.h, BuildSnapshot), since only a Cast rule's
    // own spell is read from here. A spell not here reads as costing
    // nothing, which only a hand-edited rule can reach.
    std::vector<Cost> costs;

    [[nodiscard]] bool CanDualCast(std::uint32_t form) const
    {
        for (const auto &c : costs)
            if (c.form == form)
                return c.dualable;
        return false;
    }

    [[nodiscard]] float DualCostOf(std::uint32_t form) const
    {
        for (const auto &c : costs)
            if (c.form == form)
                return c.dualMagicka;
        return 0.0f;
    }

    // Zero for a spell with no recorded cost, so a snapshot that does not
    // carry costs (a test, an older sensor) never blocks a cast.
    [[nodiscard]] float CostOf(std::uint32_t form) const
    {
        for (const auto &c : costs)
            if (c.form == form)
                return c.magicka;
        return 0.0f;
    }

    [[nodiscard]] bool Knows(std::uint32_t form) const
    {
        return std::find(known.begin(), known.end(), form) != known.end();
    }

    // Where a cast of a spell a rule names is centred: on the caster, on the
    // one it is aimed at, or on a place whoever steps on (a rune), which
    // cannot be known.
    enum class Reach : std::uint8_t
    {
        Self,
        Target,
        Place,
    };
    // `raises`: it carries a Reanimate effect, the only kind a corpse takes,
    // and its landings are asked of each corpse here too -- the engine's
    // own test holds the corpse's level against the magnitude the caster's
    // perks make of it (Reanimate Corpse 13, Revenant 21, Dread Zombie 30).
    // `area`: an effect of it has an area, and reaches everyone about the
    // centre as well, with those effects alone. `concentration`: a stream,
    // which the combat AI's gates never hold back for its own effect
    // running. `from`: the spells whose effects are this cast's own besides
    // the form itself -- each word's spell, for a shout.
    struct Cast
    {
        std::uint32_t form{0};
        Reach reach{Reach::Target};
        bool raises{false};
        bool area{false};
        bool concentration{false};
        std::vector<std::uint32_t> from;

        // Did an effect running with this source come from this cast?
        [[nodiscard]] bool Owns(std::uint32_t source) const
        {
            return source != 0 && (source == form || std::find(from.begin(), from.end(), source) != from.end());
        }
    };
    std::vector<Cast> casts;

    [[nodiscard]] bool Raises(std::uint32_t form) const
    {
        const Cast *cast = CastOf(form);
        return cast && cast->raises;
    }

    // Whether anything of a cast would take on one actor, singly or dual
    // cast, as the engine lands each effect there (game/Effects.cpp,
    // LandsOn). Asked of the caster, each ally and each enemy the cast can
    // reach: at its centre with every effect, and, for a cast with an area,
    // about the centre (`about`) with only the effects that have an area of
    // their own and reach that far -- MagicCaster::FindTargets' rule.
    // Dragonhide's Fortify Armor goes on the caster alone and Adamant's
    // Bastion on those about them; held against every ally with both, the
    // rule cast it again and again over Bastion already on them
    // (2026-09-26).
    struct Landing
    {
        std::uint32_t form{0};
        ActorId target{0};
        bool dual{false};
        bool takes{false};
        bool about{false};
    };
    std::vector<Landing> landings;

    [[nodiscard]] const Cast *CastOf(std::uint32_t form) const
    {
        for (const auto &c : casts)
            if (c.form == form)
                return &c;
        return nullptr;
    }

    // Nothing for a pair the game side did not judge.
    [[nodiscard]] const Landing *LandingOn(std::uint32_t form, ActorId target, bool dual, bool about = false) const
    {
        for (const auto &l : landings)
            if (l.form == form && l.target == target && l.dual == dual && l.about == about)
                return &l;
        return nullptr;
    }
};

// How many hits' worth of charge is the low mark. Charge is wanted at it,
// not at the last hit: a charge rule may be far down a list and seldom
// reached, and a staff spent down to nothing leaves the AI's hands for the
// bag, where the rule does not look -- Serana used Rahgot's Staff once and
// put it away before the rule's turn came (2026-09-23). Nothing in the game
// holds fewer than three hits, and the full-charge test below keeps a
// weapon that did from being charged full.
inline constexpr float kChargeLowMarkHits = 3.0f;

// Charge wanted: three hits or fewer left, and not full.
[[nodiscard]] constexpr bool ChargeWanted(float charge, float maxCharge, float costPerHit) noexcept
{
    return maxCharge > 0.0f && charge < maxCharge && charge <= kChargeLowMarkHits * costPerHit;
}

struct Snapshot
{
    ActorId self{0};
    double now{0.0}; // seconds, monotonic

    // One random number for this evaluation, drawn on the game side. Every
    // "any" choice indexes with it -- which poison, which effect -- so the
    // engine stays a pure function of its snapshot and a test pins the
    // choice by setting this.
    //
    // Deliberately a value on the snapshot rather than an RNG inside the
    // evaluator: ChosenForm is called more than once per evaluation (once
    // to ask whether the action has what it needs, once to fill the step),
    // and an evaluator that rolled afresh each call would answer those two
    // questions about two different bottles. Fresh each tick, so a rule
    // that fires repeatedly spreads over what is carried.
    std::uint32_t roll{0};

    Stat health{};
    Stat magicka{};
    Stat stamina{};

    bool inCombat{false};
    // Where the actor is, for the Location condition: a bit per
    // LocationKind, and the hold's location record, 0 outside any.
    std::uint64_t places{0};
    std::uint32_t hold{0};
    // In that kind of place; for Hold, in the hold `form` names.
    [[nodiscard]] constexpr bool At(LocationKind kind, std::uint32_t form = 0) const noexcept
    {
        return kind == LocationKind::Hold ? hold != 0 && hold == form : (places & Bit(kind)) != 0;
    }
    // The part of the day, for the Time condition.
    TimeKind timeOfDay{TimeKind::Morning};
    // The weather over the actor, for the Weather condition: a bit per
    // WeatherKind, none indoors.
    std::uint8_t weather{0};
    [[nodiscard]] constexpr bool Under(WeatherKind kind) const noexcept
    {
        return (weather & Bit(kind)) != 0;
    }
    // How bright it is where the actor stands, for the Brightness condition:
    // a bit per BrightnessKind, none where the engine has no reading
    // (core/Kinds.h, BrightnessOf).
    std::uint8_t brightness{0};
    [[nodiscard]] constexpr bool In(BrightnessKind kind) const noexcept
    {
        return (brightness & Bit(kind)) != 0;
    }
    // A blow the actor could strike with what is in the hands, priced on
    // the game side: whether it is possible at all, the stamina it costs,
    // and how far it reaches, held against an enemy's reachDistance. A
    // blow at an enemy further than that lands on
    // nothing, and the engine charges no stamina for it, so the rule waits
    // for the AI to close. A power attack takes a melee weapon or the
    // fists; a bash takes what blocks: a shield or a torch in the left
    // hand, or the right hand's weapon with the left hand empty.
    struct Blow
    {
        bool possible{false};
        // Whether the follower has what the Settings page requires of this
        // blow: the Power Bash perk, where that is asked for. True when
        // nothing is asked, which is the default and vanilla's own answer.
        bool perk{true};
        float stamina{0.0f};
        float reach{0.0f};
    };
    Blow powerAttack;
    Blow bash;
    Blow powerBash;
    // The blow an action strikes: the power attack for any kind but the
    // two bashes.
    [[nodiscard]] constexpr const Blow &BlowFor(ActionKind kind) const noexcept
    {
        return kind == ActionKind::Bash ? bash : kind == ActionKind::PowerBash ? powerBash : powerAttack;
    }
    [[nodiscard]] constexpr Blow &BlowFor(ActionKind kind) noexcept
    {
        return kind == ActionKind::Bash ? bash : kind == ActionKind::PowerBash ? powerBash : powerAttack;
    }
    // The edges: this is the first evaluation of a fight, or the one
    // farewell evaluation after it. On the farewell pass only CombatEnds
    // holds -- see PredicateKind.
    bool combatBegan{false};
    bool combatEnded{false};
    // Each hand's weapon: whether it takes a poison (anything but a staff;
    // false with no weapon there) and whether it carries one. The Weapon
    // poison condition reads both; an Apply rule needs a hand that takes
    // one and is clean, the right before the left.
    struct HandWeapon
    {
        bool takesPoison{false};
        bool poisoned{false};
        // Its enchantment's charge, when it has one: what is left, the
        // full amount, and what one hit draws. Needed with a buffer, not at
        // the last hit (ChargeWanted).
        bool enchanted{false};
        float charge{0.0f};
        float maxCharge{0.0f};
        float costPerHit{0.0f};
        // A weapon a spell conjured, Bound Sword or a mod's own.
        bool bound{false};
        [[nodiscard]] constexpr bool Clean() const noexcept
        {
            return takesPoison && !poisoned;
        }
        [[nodiscard]] constexpr bool ChargeNeeded() const noexcept
        {
            return enchanted && ChargeWanted(charge, maxCharge, costPerHit);
        }
        // What a charge would fill: how a Charge policy sizes its gem.
        [[nodiscard]] constexpr float Missing() const noexcept
        {
            return enchanted ? maxCharge - charge : 0.0f;
        }
    };
    HandWeapon rightWeapon;
    HandWeapon leftWeapon;
    [[nodiscard]] constexpr bool AnyWeaponTakesPoison() const noexcept
    {
        return rightWeapon.takesPoison || leftWeapon.takesPoison;
    }
    [[nodiscard]] constexpr bool AnyWeaponClean() const noexcept
    {
        return rightWeapon.Clean() || leftWeapon.Clean();
    }
    [[nodiscard]] constexpr bool AnyWeaponPoisoned() const noexcept
    {
        return rightWeapon.poisoned || leftWeapon.poisoned;
    }
    [[nodiscard]] constexpr bool AnyWeaponEnchanted() const noexcept
    {
        return rightWeapon.enchanted || leftWeapon.enchanted;
    }
    [[nodiscard]] constexpr bool AnyWeaponChargeNeeded() const noexcept
    {
        return rightWeapon.ChargeNeeded() || leftWeapon.ChargeNeeded();
    }
    [[nodiscard]] constexpr bool AnyWeaponBound() const noexcept
    {
        return rightWeapon.bound || leftWeapon.bound;
    }

    // The filled soul gems carried, each with what its soul puts into a
    // charge. A reusable one is emptied when spent, not lost.
    struct SoulGemView
    {
        std::uint32_t form{0};
        int count{0};
        float charge{0.0f};
    };
    std::vector<SoulGemView> soulGems;
    // Seconds until the voice can shout again, 0 when it can. The engine
    // keeps this per actor -- NPCs too -- as a shout's word recovery time
    // set when the shout fires, and a Shout rule inside it reports
    // Recovering rather than firing into a shout the AI will not make.
    float voiceRecovery{0.0f};
    ActorTraits traits{};

    ActorId currentTarget{0};
    // The effects in force on currentTarget, empty with none: what a poison
    // is chosen against, since its banes land on whoever is struck.
    //
    // A guess, and treated as one. The dose goes on the blade now and lands
    // when a blow does -- perhaps seconds later, perhaps on someone else, by
    // when the Slow already on the target may have worn off. So this only
    // STEERS the choice toward a poison the target is not already under,
    // and never withholds the poison: with every one carried already beaten
    // on the target, one is put on regardless (Evaluator.cpp, ChosenForm).
    // A potion drunk for an effect already in force is certainly wasted; a
    // poison is only probably so.
    std::vector<RunningEffect> targetRunning;

    // The party and the enemies, by definition (dev/CONDITIONS.md 6): the
    // allies are the player and every other teammate, so the player is
    // read as an ally with kPlayerFormID; the enemies are whoever the
    // compass paints red. Alive ones only.
    std::vector<ActorView> enemies;
    std::vector<ActorView> allies;
    std::vector<CorpseView> corpses;

    [[nodiscard]] const ActorView *Ally(ActorId id) const noexcept
    {
        for (const auto &a : allies)
            if (a.id == id)
                return &a;
        return nullptr;
    }
    [[nodiscard]] const ActorView *Enemy(ActorId id) const noexcept
    {
        for (const auto &e : enemies)
            if (e.id == id)
                return &e;
        return nullptr;
    }

    PotionStock potions;
    // How close the one given a potion must be, in game units, centre to
    // centre (ActorView::distance): about 3.5 m, a couple of strides. A potion is
    // handed over, not thrown; further than this the give rule waits
    // (Verdict::OutOfReach) and the rules beneath it are tried.
    float giveReach{kDefaultGiveReach};
    static constexpr float kDefaultGiveReach = 256.0f;
    // How far the follower will walk to hand one over: further than the
    // give reach and no further than this, the rule fires all the same and
    // the game draws the giver to them first (core/Approach.h). Zero where
    // they cannot be drawn -- out of a fight, the player, the setting off,
    // or the engine's layout not what was read (game/CombatArea.h) -- and
    // then a give further than a hand's reach waits, as it always did.
    float approachReach{0.0f};
    // Help up (core/HelpUp.h): how close the fallen must be, zero where
    // this follower cannot raise anyone (out of a fight, the player); the
    // stamina a raise costs them, in points; and whether they are fighting
    // on for a while after an attempt given up.
    float helpUpReach{0.0f};
    // How far Run to help up goes over to them: the walk's reach, zero
    // where this follower cannot be drawn (game/CombatArea.h).
    float helpUpRunReach{0.0f};
    float helpUpStaminaCost{0.0f};
    bool helpUpResting{false};
    // Taunt (core/Taunt.h): how near an enemy must be to be turned, zero
    // where this follower cannot taunt (out of a fight, the player, a
    // runtime whose target selector was not read); and its cost, in
    // stamina points.
    float tauntReach{0.0f};
    float tauntStaminaCost{0.0f};
    static constexpr float kDefaultApproachReach = 1536.0f;
    SpellState spells;

    // What they could hold or wear, as the pin book describes it -- weapons,
    // shields, torches, armour, ammunition, and the spells they know -- and
    // what is pinned right now, by the panel or by a rule. The equip actions
    // read both: a thing not here cannot be pinned, and one already pinned
    // in the hands asked for is done, so the rule falls through.
    std::vector<Holdable> loadout;
    std::vector<Pin> pins;
    // What is on and in hand, pinned or not, worded as pins: an Unequip
    // takes all of it off, so it is done only when neither this nor the
    // book holds anything of its kind. The worn armour of a follower is
    // the AI's, never pinned, and a check of the book alone never let the
    // rule fire.
    std::vector<Pin> worn;

    // Any ammunition carried, arrows or bolts, as the arrow policies count
    // it: the Arrows condition.
    [[nodiscard]] bool CarriesAmmo() const noexcept
    {
        return std::any_of(loadout.begin(), loadout.end(),
                           [](const Holdable &thing) { return thing.IsAmmo() && thing.count > 0; });
    }
};

} // namespace ft
