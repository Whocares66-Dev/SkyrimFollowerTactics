#include "Evaluator.h"

#include "core/I18n.h"
#include "core/Taunt.h"

#include <algorithm>
#include <optional>

namespace ft
{
namespace
{

// A resistance as the rule's number reads it: the game's percent as a
// fraction, so 50 is 0.5 and a weakness is negative.
float ResistFraction(const ActorTraits &t, DamageKind kind)
{
    return t.Resist(kind) / 100.0f;
}

// What a condition reads of an actor: the three bars and the traits. The
// follower's own are the snapshot's; anyone else's are their view's.
struct Facts
{
    const Stat &health;
    const Stat &magicka;
    const Stat &stamina;
    const ActorTraits &traits;
};

Facts FactsOf(const ActorView &v)
{
    return {v.health, v.magicka, v.stamina, v.traits};
}

Facts FactsOf(const Snapshot &s)
{
    return {s.health, s.magicka, s.stamina, s.traits};
}

// The predicate's measure, read off the actor: what the grid's threshold
// is compared with, and what a group's extreme is chosen by. Nothing for
// a predicate off the grid.
std::optional<float> MeasureOf(const Rule &r, const Facts &f)
{
    switch (GridOf(r.predicate).measure)
    {
    case Measure::Health:
        return f.health.Pct();
    case Measure::Magicka:
        return f.magicka.Pct();
    case Measure::Stamina:
        return f.stamina.Pct();
    case Measure::Armor:
        return f.traits.armor;
    case Measure::Resistance:
        return ResistFraction(f.traits, r.damageKind);
    case Measure::None:
        return std::nullopt;
    }
    return std::nullopt;
}

// The predicates asked alike of everyone -- the follower, the player, an
// ally, an enemy: the grid, the hits, a status, the summons, and Any.
// Nothing for a predicate that is one subject's own (the fight's edges,
// the follower's weapons, an enemy's mark); the callers add those.
std::optional<bool> Common(const Rule &r, const Facts &f)
{
    switch (r.predicate)
    {
    case PredicateKind::Any:
        return true;
    case PredicateKind::HitType:
        return f.traits.Using(r.damageKind);
    case PredicateKind::HitBy:
        return f.traits.HitBy(r.damageKind);
    case PredicateKind::Status:
        return f.traits.Has(r.statusKind);
    case PredicateKind::EffectRunning:
        return f.traits.HasEffect(r.conditionForm);
    case PredicateKind::Type:
        return f.traits.Is(r.typeKind);
    case PredicateKind::Boss:
        return f.traits.boss;
    case PredicateKind::SummonNone:
        return f.traits.summons == 0;
    case PredicateKind::SummonActive:
        return f.traits.summons > 0;
    default:
        break;
    }
    // The group's extreme: everyone qualifies, the selection binds the
    // one. A threshold: the measure against the rule's number, on the
    // side the predicate names.
    if (IsExtreme(r.predicate))
        return true;
    if (const auto measure = MeasureOf(r, f))
        return IsAbove(r.predicate) ? *measure > r.conditionArg : *measure < r.conditionArg;
    return std::nullopt;
}

// The party member a rule names: 0 is the player, the follower's own id is
// themself, anything else another follower. Their id, and whom they are
// fighting.
ActorId MemberId(const Rule &r)
{
    return r.subjectForm == 0 ? kPlayerFormID : r.subjectForm;
}

ActorId MemberTarget(const Rule &r, const Snapshot &s)
{
    if (r.subjectForm == s.self)
        return s.currentTarget;
    const ActorView *member = s.Ally(MemberId(r));
    return member ? member->target : 0;
}

const std::vector<RunningEffect> kNoSpellsInForce;

// What spells have in force on someone here: the follower, an ally or an
// enemy (ActorTraits::running).
const std::vector<RunningEffect> &SpellsInForceOn(const Snapshot &s, ActorId who)
{
    if (who == s.self)
        return s.traits.running;
    if (const ActorView *ally = s.Ally(who))
        return ally->traits.running;
    if (const ActorView *enemy = s.Enemy(who))
        return enemy->traits.running;
    return kNoSpellsInForce;
}

// What an action would do now: nothing, none of it taking (NoEffect);
// nothing new, what it would do being in effect already (EffectActive); or
// act. In that order, so the most of two is what doing both would do.
enum class Outcome : std::uint8_t
{
    None,
    InEffect,
    Acts,
};

constexpr Outcome Most(Outcome a, Outcome b) noexcept
{
    return a > b ? a : b;
}

constexpr Outcome ActsUnless(bool inEffect) noexcept
{
    return inEffect ? Outcome::InEffect : Outcome::Acts;
}

// What the cast would do to `who`: nothing, where none of it would take
// there; nothing new, where anything from this spell is running there
// already; else it acts. The second is the combat AI's own test of a spell
// it would cast -- "active" (45344) of the caster, "affected" (45349) of
// its target, each walking what runs there for an effect whose spell is
// this one, neither asked of a stream -- extended to whoever the cast
// reaches. One the game side did not judge -- an actor it has no word for,
// a spell it could not read -- acts. `about`: `who` is about the cast's
// centre, not at it.
Outcome OutcomeOn(const Snapshot &s, const Action &a, ActorId who, bool about = false)
{
    const SpellState::Landing *landing = s.spells.LandingOn(a.form, who, a.dual, about);
    if (!landing)
        return Outcome::Acts;
    if (!landing->takes)
        return Outcome::None;
    const SpellState::Cast *cast = s.spells.CastOf(a.form);
    if (!cast || cast->concentration)
        return Outcome::Acts;
    const std::vector<RunningEffect> &running = SpellsInForceOn(s, who);
    return ActsUnless(
        std::any_of(running.begin(), running.end(), [&](const RunningEffect &e) { return cast->Owns(e.source); }));
}

// What the cast aimed at `target` would do to anyone it reaches: at its
// centre, the caster for one on oneself or the one aimed at; and for an
// area, everyone here besides, about the centre -- the snapshot knows how
// far each is, not where, so anyone could be in it. A rune may catch anyone.
Outcome CastOutcome(const Snapshot &s, const Action &a, ActorId target)
{
    const SpellState::Cast *cast = s.spells.CastOf(a.form);
    if (!cast || cast->reach == SpellState::Reach::Place)
        return Outcome::Acts;
    const ActorId centre = cast->reach == SpellState::Reach::Self ? s.self : target;
    Outcome outcome = OutcomeOn(s, a, centre);
    if (!cast->area)
        return outcome;
    const auto reach = [&](ActorId who) {
        if (who != centre)
            outcome = Most(outcome, OutcomeOn(s, a, who, true));
    };
    reach(s.self);
    for (const auto &group : {&s.allies, &s.enemies})
        for (const auto &v : *group)
            reach(v.id);
    return outcome;
}

const Action *FirstCast(const Rule &r)
{
    for (const auto &a : r.actions)
        if (IsCast(a.kind) && a.form != 0)
            return &a;
    return nullptr;
}

// Would the rule's cast do anything to this member of its group? Of several
// who match, the rule binds one its spell would act on: "Ally: not Rallied,
// cast Rally" not the undead ally Rally never takes on, "Enemy: lowest
// health, cast Paralyze" not an automaton. Asked where the cast reaches the
// member -- aimed at whom the condition binds, or an area about the caster --
// and of the first cast, as a corpse rule's Reanimate caps the corpses. Only
// a cast: an enemy already being fought is Attack's done state, not a
// reason to turn to another.
bool CastWouldAct(const Rule &r, const Snapshot &s, ActorId who)
{
    const Action *cast = FirstCast(r);
    if (!cast)
        return true;
    if ((r.subject == SubjectKind::Ally && r.actionTarget == ActionTargetKind::Ally) ||
        (r.subject == SubjectKind::Enemy && r.actionTarget == ActionTargetKind::Enemy))
        return CastOutcome(s, *cast, who) == Outcome::Acts;
    const SpellState::Cast *shape = s.spells.CastOf(cast->form);
    if (shape && shape->area && r.actionTarget == ActionTargetKind::Self)
        return OutcomeOn(s, *cast, who, true) == Outcome::Acts;
    return true;
}

// Does one member of a group -- an ally, the player among them, or an
// enemy -- satisfy the rule's condition? The common questions, and the
// enemy's own two; IsPredicateValidFor keeps an ally from being asked
// those. The rule's Not is asked here, of each one, so that a negated
// condition holds of a member the plain one does not: "NOT Enemy: Undead"
// is an enemy that is not undead.
bool MemberSatisfies(const ActorView &v, const Rule &r, const Snapshot &s)
{
    bool held = false;
    switch (r.predicate)
    {
    case PredicateKind::Attacking:
        held = v.target != 0 && v.target == MemberId(r);
        break;
    case PredicateKind::AttackedBy: {
        const ActorId target = MemberTarget(r, s);
        held = target != 0 && v.id == target;
        break;
    }
    default:
        held = Common(r, FactsOf(v)).value_or(false);
        break;
    }
    return held != r.negated;
}

// Does the predicate want the MOST of its measure -- an above, or a
// highest -- rather than the least?
bool WantsMost(PredicateKind p)
{
    const Side side = GridOf(p).side;
    return side == Side::Above || side == Side::Highest || p == PredicateKind::LevelHighest;
}

// When several group members match, which one does the rule bind to? By
// the predicate's own measure: asking about low health hands you the most
// hurt one, about high armour the best armoured, about resistance to fire
// the most or least resistant to fire; anything else binds the nearest.
// That rule matters -- it is what makes "enemy below 30% health" mean the
// WEAKEST such enemy rather than an arbitrary one. Negated, the measure
// ranks nobody -- "not below 30%" names no direction -- so the nearest.
bool Better(const Rule &r, const ActorView &candidate, const ActorView &best)
{
    if (r.negated)
        return candidate.distance < best.distance;
    const auto c = MeasureOf(r, FactsOf(candidate));
    const auto b = MeasureOf(r, FactsOf(best));
    if (!c || !b)
        return candidate.distance < best.distance;
    return WantsMost(r.predicate) ? *c > *b : *c < *b;
}

const ActorView *Select(const std::vector<ActorView> &group, const Rule &r, const Snapshot &s)
{
    const ActorView *best = nullptr;
    for (const auto &v : group)
    {
        if (!MemberSatisfies(v, r, s) || !CastWouldAct(r, s, v.id))
            continue;
        if (!best || Better(r, v, *best))
            best = &v;
    }
    return best;
}

// The rule's first cast of a spell or a staff that raises
// (SpellState::Cast::raises): the corpses are those it would raise, as the
// engine judges each -- its level against the magnitude, its fitness to
// rise (OutcomeOn). A rule with none -- one that conjures, say -- sees
// every corpse.
const Action *FirstRaise(const Rule &r, const Snapshot &s)
{
    for (const auto &a : r.actions)
        if (a.form != 0 && IsCast(a.kind) && IsActionValidFor(ActionTargetKind::Corpse, a.kind) &&
            s.spells.Raises(a.form))
            return &a;
    return nullptr;
}

// The corpse the rule binds: the highest or lowest level the spell would
// raise, the nearer of two at the same level.
const CorpseView *SelectCorpse(const Snapshot &s, const Rule &r)
{
    const Action *raise = FirstRaise(r, s);
    const CorpseView *best = nullptr;
    for (const auto &c : s.corpses)
    {
        if (raise && OutcomeOn(s, *raise, c.id) != Outcome::Acts)
            continue;
        if (!best)
        {
            best = &c;
            continue;
        }
        if (c.level == best->level ? c.distance < best->distance
                                   : (WantsMost(r.predicate) ? c.level > best->level : c.level < best->level))
            best = &c;
    }
    return best;
}

const ActorView *NearestEnemy(const Snapshot &s)
{
    const ActorView *best = nullptr;
    for (const auto &e : s.enemies)
    {
        if (!best || e.distance < best->distance)
            best = &e;
    }
    return best;
}

constexpr Binding Match(ActorId id)
{
    return Binding{id, true};
}

constexpr Binding NoMatch()
{
    return Binding{};
}

// The hands an equip action asks for: its own for a weapon or a spell,
// none for armour and ammunition, which have no hand.
Hand HandsWanted(const Action &a)
{
    return TakesHand(a.kind) ? a.hand : Hand::None;
}

// A "none" action: an equip naming nothing, which lets go of every pin of
// its kind, in the hand it names for a weapon or a spell. An arrow policy
// names nothing in the rule and chooses at evaluation; it is not a none.
bool LetsGo(const Action &a)
{
    return IsEquip(a.kind) && !IsArrowsPolicy(a.kind) && a.form == 0;
}

// Does this none reach this pin: a none for the right hand no weapon pin
// but one holding the right, a none for the head no armour but a piece on
// it.
bool Reaches(const Action &a, const Pin &p)
{
    return UnequipReaches(KindOf(a.kind), HandsWanted(a), PartOf(a), p);
}

bool AnyReached(const Action &a, const std::vector<Pin> &pins)
{
    return std::any_of(pins.begin(), pins.end(), [&a](const Pin &p) { return Reaches(a, p); });
}

// The arrows a policy takes: of the ammunition carried, the hardest-hitting
// or the weakest by the record's damage, the first of a tie in the bag's
// order. The form, whichever variant: arrows are not tempered or renamed,
// and the loadout's form-level entry is the one the pin goes on.
std::uint32_t ChooseArrows(const std::vector<Holdable> &loadout, bool strongest)
{
    const Holdable *pick = nullptr;
    for (const Holdable &thing : loadout)
    {
        if (!thing.IsAmmo() || thing.variant || thing.count <= 0)
            continue;
        if (!pick || (strongest ? thing.damage > pick->damage : thing.damage < pick->damage))
            pick = &thing;
    }
    return pick ? pick->form : 0;
}

// The follower themself: the common questions, the fight's edges, and
// the weapons in their hands.
Binding EvaluateSelf(const Snapshot &s, const Rule &r)
{
    bool held = false;
    switch (r.predicate)
    {
    case PredicateKind::CombatBegins:
        held = s.combatBegan;
        break;
    case PredicateKind::CombatEnds:
        held = s.combatEnded;
        break;
    case PredicateKind::WeaponChargeNeeded:
        held = s.AnyWeaponChargeNeeded();
        break;
    case PredicateKind::WeaponPoisonNone:
        held = s.AnyWeaponClean();
        break;
    case PredicateKind::WeaponPoisonActive:
        held = s.AnyWeaponPoisoned();
        break;
    case PredicateKind::WeaponBoundNone:
        held = !s.AnyWeaponBound();
        break;
    case PredicateKind::WeaponBoundActive:
        held = s.AnyWeaponBound();
        break;
    case PredicateKind::ArrowsNone:
        held = !s.CarriesAmmo();
        break;
    case PredicateKind::ArrowsAvailable:
        held = s.CarriesAmmo();
        break;
    case PredicateKind::Time:
        held = s.timeOfDay == r.timeKind;
        break;
    case PredicateKind::Location:
        held = s.At(r.locationKind, r.conditionForm);
        break;
    case PredicateKind::Weather:
        held = s.Under(r.weatherKind);
        break;
    case PredicateKind::Brightness:
        held = s.In(r.brightnessKind);
        break;
    default:
        held = Common(r, FactsOf(s)).value_or(false);
        break;
    }
    return held != r.negated ? Match(s.self) : NoMatch();
}

// The player: the ally with their id, asked as any ally is. Not in the
// snapshot -- dead, or not yet loaded -- and nothing about them holds.
Binding EvaluatePlayer(const Snapshot &s, const Rule &r)
{
    const ActorView *player = s.Ally(kPlayerFormID);
    return player && MemberSatisfies(*player, r, s) ? Match(kPlayerFormID) : NoMatch();
}

// Who the condition matches, the rule's Not included.
Binding MatchSubject(const Rule &r, const Snapshot &s)
{
    switch (r.subject)
    {
    case SubjectKind::Self:
        return EvaluateSelf(s, r);

    case SubjectKind::Player:
        return EvaluatePlayer(s, r);

    case SubjectKind::Ally: {
        const auto *a = Select(s.allies, r, s);
        return a ? Match(a->id) : NoMatch();
    }

    case SubjectKind::Follower: {
        // The one named, if they are with us, and only if they are.
        const ActorView *a = s.Ally(r.subjectForm);
        return a && MemberSatisfies(*a, r, s) ? Match(a->id) : NoMatch();
    }

    case SubjectKind::Enemy: {
        const auto *e = Select(s.enemies, r, s);
        return e ? Match(e->id) : NoMatch();
    }

    case SubjectKind::Corpse: {
        // None: no corpse the spell could raise. Otherwise the one bound.
        const auto *c = SelectCorpse(s, r);
        if (r.predicate == PredicateKind::CorpseNone)
            return c ? NoMatch() : Match(s.self);
        return c ? Match(c->id) : NoMatch();
    }

    default:
        return NoMatch();
    }
}

} // namespace

Binding EvaluateCondition(const Rule &r, const Snapshot &s)
{
    // The two guards are about the QUESTION, not its answer: a pair that
    // cannot be asked stays unanswered, and the farewell pass after a fight
    // stays the moment it is. The rule's Not is asked of each actor inside
    // the match (MemberSatisfies, EvaluateSelf), never of these.
    if (!IsPredicateValidFor(r.subject, r.predicate) || !IsDamageKindValidFor(r.predicate, r.damageKind))
        return NoMatch();
    if (s.combatEnded && r.predicate != PredicateKind::CombatEnds)
        return NoMatch();
    return MatchSubject(r, s);
}

ActorId ResolveActionTarget(const Rule &r, const Snapshot &s, Binding binding, bool *ok)
{
    const auto yes = [&](ActorId id) {
        if (ok)
            *ok = true;
        return id;
    };
    const auto no = [&]() -> ActorId {
        if (ok)
            *ok = false;
        return 0;
    };

    switch (r.actionTarget)
    {
    case ActionTargetKind::Self:
        return yes(s.self);
    case ActionTargetKind::Player:
        return yes(kPlayerFormID);
    case ActionTargetKind::Enemy: {
        // Under an enemy condition, THE enemy it matched. Under any other,
        // whoever the follower is fighting; and with no one, the nearest
        // enemy sensed -- a cast has to go at someone, and nearest is what
        // the follower's own AI would pick.
        if (r.subject == SubjectKind::Enemy)
            return binding.ok ? yes(binding.id) : no();
        if (s.currentTarget != 0)
            return yes(s.currentTarget);
        const auto *nearest = NearestEnemy(s);
        return nearest ? yes(nearest->id) : no();
    }
    case ActionTargetKind::Ally:
    case ActionTargetKind::Corpse:
        // THE ally or corpse the condition matched -- the rule names them
        // once, in the condition. Valid only for a condition about one,
        // which IsActionTargetValidFor holds and Evaluate has checked. A
        // Corpse: None binds the follower, so a cast aimed at "the corpse"
        // under it has no one; the menu does not offer that pairing.
        if (r.actionTarget == ActionTargetKind::Corpse && r.predicate == PredicateKind::CorpseNone)
            return no();
        return binding.ok && IsActionTargetValidFor(r.subject, r.actionTarget) ? yes(binding.id) : no();
    case ActionTargetKind::Follower:
        for (const auto &a : s.allies)
            if (a.id == r.actionTargetForm && a.id != kPlayerFormID)
                return yes(a.id);
        return no();
    case ActionTargetKind::Attacker: {
        // Whoever last hit the actor the condition bound. That actor is one
        // of the party -- the follower, the player, or an ally -- because
        // IsActionTargetValidFor refuses this target under an enemy or a
        // corpse condition: an enemy's attacker is one of us, and no rule
        // means to aim at that.
        if (!binding.ok)
            return no();
        ActorId attacker = 0;
        if (binding.id == s.self)
            attacker = s.traits.attacker;
        else if (const ActorView *a = s.Ally(binding.id))
            attacker = a->traits.attacker;
        return attacker ? yes(attacker) : no();
    }
    default:
        return no();
    }
}

namespace
{

const std::vector<RunningEffect> kNothingInForce;

// What is in force where a consumable's effects would land: a poison's on
// whoever is struck, the follower's current target being the best guess
// there is; everything else on the follower.
const std::vector<RunningEffect> &InForceFor(ConsumableKind kind, const Snapshot &s)
{
    return kind == ConsumableKind::Poison ? s.targetRunning : s.potions.running;
}

// The thing an action chooses, against what is in force. Asked with
// nothing in force it answers "is there anything in the bag this rule could
// ever use"; asked with what is, "anything worth taking now". The two apart
// are what tell NoResource from EffectActive.
std::uint32_t ChooseAgainst(const Action &a, const Snapshot &snap, const std::vector<RunningEffect> &inForce)
{
    if (IsCharge(a.kind) && a.kind != ActionKind::ChargeSoulGem)
    {
        // The gem for the hand in need, the right before the left.
        const Snapshot::HandWeapon &weapon = snap.rightWeapon.ChargeNeeded() ? snap.rightWeapon : snap.leftWeapon;
        return ChooseSoulGem(snap.soulGems, weapon.Missing(), a.kind == ActionKind::ChargeStrongestSoulGem);
    }
    if (IsArrowsPolicy(a.kind))
        return ChooseArrows(snap.loadout, a.kind == ActionKind::EquipStrongestArrows);
    // An "any" rolls the thing itself; a policy with no effect named rolls
    // the EFFECT and then picks by it, since magnitudes do not compare
    // across effects. Both index with the snapshot's roll, so this answers
    // the same for every call within one evaluation.
    if (IsAny(a.kind))
        return snap.potions.AnyForm(ConsumableOf(a.kind), snap.roll, inForce);
    if (!IsPolicy(a.kind))
        return a.form;
    const ConsumableKind kind = ConsumableOf(a.kind);
    const bool strongest = IsStrongest(a.kind);
    const std::string effect =
        a.effect.empty() ? snap.potions.AnyEffect(kind, snap.roll, inForce, strongest) : a.effect;
    return snap.potions.Choose(kind, effect, strongest, inForce);
}

// What alchemy is in force on the one a potion would be given to: an
// ally's own, read for the allies. Nobody to give to has nothing in force,
// and the give gate refuses that before it matters.
const std::vector<RunningEffect> &AlchemyOn(const Snapshot &s, ActorId target)
{
    const ActorView *ally = target != 0 ? s.Ally(target) : nullptr;
    return ally ? ally->alchemy : kNothingInForce;
}

} // namespace

std::uint32_t ChosenForm(const Action &a, const Snapshot &snap, ActorId target)
{
    // A potion given is held against what runs on the one given to, not on
    // the follower, and like a potion drunk it is not given for an effect
    // already up there at least as strongly.
    if (IsGive(a.kind))
        return ChooseAgainst(a, snap, AlchemyOn(snap, target));
    if (!IsConsume(a.kind) && !IsApply(a.kind))
        return ChooseAgainst(a, snap, kNothingInForce);
    const ConsumableKind kind = ConsumableOf(a.kind);
    const std::uint32_t worthIt = ChooseAgainst(a, snap, InForceFor(kind, snap));
    // A poison already on the target is second best, not useless: the dose
    // lands when a blow does, perhaps after the one in force has worn off,
    // perhaps on someone else. So a poison falls back to the plain choice;
    // a potion drunk for an effect already in force is simply a potion gone,
    // and does not.
    if (worthIt != 0 || kind != ConsumableKind::Poison)
        return worthIt;
    return ChooseAgainst(a, snap, kNothingInForce);
}

namespace
{

// Takes the whole action, not just its kind: a spell action is only
// answerable with the spell in hand, and splitting that across two lookups is
// how the two drift apart.
bool HasResource(const Action &a, const Snapshot &s)
{
    // An action that works out its own thing has what it chooses, or
    // nothing -- asked with nothing in force, so that a bag of buffs all
    // already up reads as "already up" further on, not as an empty bag.
    if (ChoosesForm(a.kind))
        return ChooseAgainst(a, s, kNothingInForce) != 0;
    if (a.kind == ActionKind::ChargeSoulGem)
        return a.form != 0 && std::any_of(s.soulGems.begin(), s.soulGems.end(),
                                          [&](const Snapshot::SoulGemView &g) { return g.form == a.form; });
    if (NamesConsumable(a.kind))
        return a.form != 0 && s.potions.CountOf(a.form, ConsumableOf(a.kind)) > 0;
    // Knowing the spell is the inventory equivalent. Whether the follower
    // can AFFORD to cast it is a separate question and deliberately not
    // asked here: magicka cost depends on perks and skill, which live on
    // the game side. The action reports that back instead. A power and a
    // shout are in the same known list and cost nothing; the menu keeps the
    // three apart by the record's type.
    if (IsCast(a.kind))
        return a.form != 0 && s.spells.Knows(a.form);
    if (IsEquip(a.kind))
    {
        // "None" needs nothing. A named thing must be the follower's, and
        // of the kind the action says: a hand-edited profile could put a
        // spell under equip-weapon, and that is a rule that can never work.
        if (LetsGo(a))
            return true;
        const Holdable *thing = FindHoldable(s.loadout, a.form, a.variant);
        return thing && thing->kind == KindOf(a.kind);
    }
    return true; // Attack and the blows cost nothing from inventory
}

// Would the action do anything now, to `target`? If not, the rule falls
// through to the next: the availability every state-setting action owes
// (Rule.h). The one place the question is asked, for every action. Nothing
// new, its work being in effect already (EffectActive): a dose still
// running, a buff already on whom it would reach, the thing already pinned,
// every weapon in hand already poisoned, none needing a charge, the enemy
// already the target. Nothing at all (NoEffect): a spell whose every effect
// everyone it reaches would refuse, a potion whose every effect the drinker
// would. Where it cannot be shown to do nothing, it acts: a script's work, a
// restore, a rune. Whether it CAN be done -- the magicka, the skill, the
// day's power -- is the gates' (CastAvailability and the rest), asked first.
Outcome WouldHaveEffect(const Action &a, const Snapshot &s, ActorId target)
{
    // A potion to give: the same two questions a drink asks, asked of the
    // one it is given to. Whether the engine would refuse it on them is not
    // known here -- PotionStock::refused is the follower's own landing test
    // -- so a named bottle is judged by its lasting boons alone, a restore
    // spaced by its cooldown.
    if (IsGive(a.kind))
    {
        if (ChoosesForm(a.kind))
            return ActsUnless(ChosenForm(a, s, target) == 0);
        return ActsUnless(!AnyWouldLand(s.potions.LastingOf(a.form, ConsumableKind::Potion), AlchemyOn(s, target)));
    }
    // Reported separately from "no potion" because the fix is different:
    // the follower has plenty, and is simply still absorbing the last one.
    // A named consumable could restore anything or nothing; only the
    // per-form cooldown spaces it.
    //
    // Asked of what is in force against what the bag holds, so it is
    // exact: nothing left that would beat an effect already up -- the same
    // dose still working, or every buff carried already on at least as
    // strongly. A stronger bottle over a weaker dose is a gain and is not
    // this. HasResource has already said the bag is not empty.
    if (IsConsume(a.kind) && ChoosesForm(a.kind))
        return ActsUnless(ChosenForm(a, s) == 0);
    // A named thing to eat or drink: nothing at all if the engine would
    // refuse every effect of it on them; else something of it would land, a
    // lasting boon it gives not already in force from alchemy at least as
    // strongly. One with nothing lasting (a restore) is spaced by its
    // cooldown alone.
    if (IsConsume(a.kind) && NamesConsumable(a.kind))
    {
        if (s.potions.Refused(a.form, ConsumableOf(a.kind)))
            return Outcome::None;
        return ActsUnless(!AnyWouldLand(s.potions.LastingOf(a.form, ConsumableOf(a.kind)), s.potions.running));
    }
    // A poison goes on a clean weapon; a gem into one that cannot pay for
    // its next hit. None such in hand, and the rule waits, as a buff rule
    // waits on the buff.
    if (IsApply(a.kind))
        return ActsUnless(!s.AnyWeaponClean());
    if (IsCharge(a.kind))
        return ActsUnless(!s.AnyWeaponChargeNeeded());
    // Already fighting them is the done state.
    if (a.kind == ActionKind::Attack)
        return ActsUnless(target != 0 && target == s.currentTarget);
    // A spell, a scroll, a power or a shout: something of it would take on
    // someone it reaches who has nothing from it running (CastOutcome) --
    // Oakflesh not while the caster's is up, Courage not on the ally who
    // has it; and nothing at all where none of it would take -- Rally at
    // the undead ally it never takes on, a Calm at an enemy above its level.
    if (IsCast(a.kind))
        return a.form == 0 ? Outcome::Acts : CastOutcome(s, a, target);
    if (IsEquip(a.kind))
    {
        // Availability, the mechanism the note in Rule.h says every
        // state-setting action owes: without it a rule that pins what is
        // already pinned wins every evaluation and starves every rule below
        // it -- first-match-wins makes that a monopoly, not a nuisance.
        // Pinned, not merely equipped: the rule's promise is the pin, and a
        // thing the AI happens to be holding is not yet kept. "None" is done
        // when there is nothing of its kind to let go of or take off.
        if (LetsGo(a))
            return ActsUnless(!AnyReached(a, s.pins) && !AnyReached(a, s.worn));
        // An arrow policy is done while the arrows it would choose are the
        // ones pinned: with those gone, the next kind is a new pin.
        const std::uint32_t form = IsArrowsPolicy(a.kind) ? ChosenForm(a, s) : a.form;
        const Pin *pin = FindPin(s.pins, form, a.variant);
        return ActsUnless(pin && Covers(pin->hands, HandsWanted(a)));
    }
    return Outcome::Acts;
}

// The equips' own gates: a thing above the follower's skill, and a hand
// or slot a rule above holds. A pin is a promise the AI will use it; a
// spell above the follower's skill it never would, so the promise cannot
// be kept, and the rule says so rather than equipping something that gets
// swapped straight out.
Verdict EquipAvailability(const Action &a, const Snapshot &snap, const std::vector<Pin> &heldAbove)
{
    const std::uint32_t form = IsArrowsPolicy(a.kind) ? ChosenForm(a, snap) : a.form;
    const Holdable *thing = LetsGo(a) ? nullptr : FindHoldable(snap.loadout, form, a.variant);
    if (thing && thing->unusable)
        return Verdict::AboveSkill;
    const Hand hands = HandsWanted(a);
    const bool outranked = std::any_of(heldAbove.begin(), heldAbove.end(), [&](const Pin &held) {
        return thing ? Conflicts(*thing, hands, held.thing, held.hands) : Reaches(a, held);
    });
    return outranked ? Verdict::Outranked : Verdict::Fired;
}

// The casts' own gates. A cast they cannot pay for is not a cast: the AI
// would decline the package and the rule would have spent its cooldown
// on nothing -- the 12:20 run fired four heals at empty magicka. A spell
// above the follower's skill is not cast either: the package would make
// them cast it regardless; it is refused so that cast and equip agree,
// and the menus offer neither. Whether a dual cast is possible, and what it
// costs, the snapshot has judged. A follower mid-cast on a spell of their own is left to
// finish it: firing our package then interrupts the cast in progress -- a
// Lightning Bolt rule on "magicka above half" cut off every spell the AI
// began -- so the rule waits, as a busy action does: no cooldown
// spent, the next rule gets its turn. (The risk, stated: an AI that never
// stops casting never lets the rule through. If that shows in play, the
// cast cooldown is the next knob, 2 s to 4 s. Our own cast in progress is
// reported Busy before this. A power goes through a package too, and
// would interrupt as well.) The voice recovers between shouts, NPCs
// included; a shout asked for inside that is one the AI will not make, so
// the rule waits. A power does not: the engine's cast check refuses only a
// shout's word inside it (issue #12), and the game side keeps a follower's
// wrapped power clear of it.
Verdict CastAvailability(const Action &a, const Snapshot &snap)
{
    if (a.kind == ActionKind::CastSpell)
    {
        if (const Holdable *spell = FindHoldable(snap.loadout, a.form); spell && spell->unusable)
            return Verdict::AboveSkill;
        if (a.dual && !snap.spells.CanDualCast(a.form))
            return Verdict::CannotDualCast;
        if (snap.magicka.current < (a.dual ? snap.spells.DualCostOf(a.form) : snap.spells.CostOf(a.form)))
            return Verdict::CannotAfford;
    }
    if (a.kind == ActionKind::UsePower && snap.spells.UsedToday(a.form))
        return Verdict::PowerUsed;
    if (a.kind == ActionKind::UseStaff && snap.spells.Spent(a.form))
        return Verdict::CannotAfford;
    if (snap.traits.Has(StatusKind::Casting))
        return Verdict::Casting;
    if (a.kind == ActionKind::Shout && snap.voiceRecovery > 0.0f)
        return Verdict::Recovering;
    return Verdict::Fired;
}

// A target is picked from a fight, and only an enemy can be one: aimed at
// the player, an ally, or someone who has died or fled since the hit, the
// rule has no one to point at.
Verdict AttackAvailability(const Snapshot &snap, ActorId target)
{
    if (!snap.inCombat)
        return Verdict::NotInCombat;
    if (target == 0 || !snap.Enemy(target))
        return Verdict::NoTarget;
    return Verdict::Fired;
}

// A blow -- a power attack, a bash, a power bash: in a fight, at one who
// is still an enemy, with something in hand for it, the stamina it costs,
// and within its reach.
Verdict BlowAvailability(const Action &a, const Snapshot &snap, ActorId target)
{
    const Snapshot::Blow &blow = snap.BlowFor(a.kind);
    if (!snap.inCombat)
        return Verdict::NotInCombat;
    // What the player asked to be required of it, before what is in the
    // hands: a perk the follower will never have this fight is the plainer
    // reason.
    if (!blow.perk)
        return Verdict::NoPerk;
    if (!blow.possible)
        return Verdict::NoMeleeWeapon;
    const ActorView *enemy = target != 0 ? snap.Enemy(target) : nullptr;
    if (!enemy)
        return Verdict::NoTarget;
    if (snap.stamina.current < blow.stamina)
        return Verdict::NoStamina;
    if (enemy->reachDistance > blow.reach)
        return Verdict::OutOfReach;
    return Verdict::Fired;
}

// A potion goes to one of the party who is there: the player or another
// follower, alive and loaded (the allies are only that), and not the
// follower themself. Within a hand's reach it is handed over at once;
// further, and within the approach reach, the rule fires too and the game
// walks the giver to them first (core/Approach.h); beyond that, or with no
// approach to be had, it waits and the rules beneath it are tried.
Verdict GiveAvailability(const Snapshot &snap, ActorId target)
{
    const ActorView *ally = target != 0 && target != snap.self ? snap.Ally(target) : nullptr;
    if (!ally)
        return Verdict::NoTarget;
    // Never to someone bleeding out (decided 2026-12-04): a bottle is for
    // the hurt, and the fallen are another tactic's. Built into the action
    // rather than left to a rule, since a rule has one condition and could
    // not say "hurt AND not down".
    if (ally->traits.Has(StatusKind::BleedingOut))
        return Verdict::TargetDown;
    const float reach = ally->noWalk ? snap.giveReach : (std::max)(snap.giveReach, snap.approachReach);
    if (ally->distance > reach)
        return Verdict::OutOfReach;
    // Another of the party is on their way with one, or has just given one:
    // left to them, unless this follower is a good deal nearer. Someone
    // casting a heal at them: left to the spell, whoever is nearer.
    if (YieldsTo(ally->giving, snap.self, ally->distance, snap.giveReach))
        return ally->giving.healing ? Verdict::BeingHealed : Verdict::Taken;
    return Verdict::Fired;
}

// One of the party down in bleedout, within a step or two (core/HelpUp.h).
// Each reason it waits is its own, so the rule's line says which: not
// down, raised once already this fight, someone else at it or casting a
// heal at them, the helper resting after an attempt given up, too far, too
// tired. Whether the moment by them goes undisturbed is the game's to
// see, after it fires.
Verdict HelpUpAvailability(ActionKind kind, const Snapshot &snap, ActorId target)
{
    const ActorView *ally = target != 0 && target != snap.self ? snap.Ally(target) : nullptr;
    if (!ally)
        return Verdict::NoTarget;
    if (!ally->traits.Has(StatusKind::BleedingOut))
        return Verdict::NotDown;
    if (ally->helpedUp)
        return Verdict::HelpedThisFight;
    // Another helper at them, or a heal on its way, which stands them up
    // as well: left to them, whoever is nearer.
    if (ally->helping.by != 0 && ally->helping.by != snap.self)
        return Verdict::Taken;
    if (ally->giving.healing && ally->giving.by != snap.self)
        return Verdict::BeingHealed;
    if (snap.helpUpResting)
        return Verdict::HelpUpResting;
    // Help up only within a step or two; Run to help up as far as the
    // follower can be drawn through the fight.
    const float reach = RunsToHelp(kind) ? (std::max)(snap.helpUpReach, snap.helpUpRunReach) : snap.helpUpReach;
    if (reach <= 0.0f || ally->distance > reach)
        return Verdict::OutOfReach;
    if (snap.stamina.current < snap.helpUpStaminaCost)
        return Verdict::TooTired;
    return Verdict::Fired;
}

// Taunt (core/Taunt.h): in a fight, an enemy near whom the taunt could
// turn, and the stamina for it. Every enemy near already on them is its
// is-it-done-already check (dev/PLAN.md 3.5.1): the rule falls through
// rather than shouting at enemies who are attacking them anyway. Which of
// them are turned, and how, is the game's, from the same plan. Aimed by the
// rule's target: at the taunter, the enemies around; at an enemy, that one;
// at one of the party, those on them or on their helper (core/Taunt.h).
Verdict TauntAvailability(const Snapshot &snap, ActorId target)
{
    if (!snap.inCombat)
        return Verdict::NotInCombat;
    const TauntAim aim = AimTaunt(snap.self, target, snap.allies, snap.enemies);
    const TauntPlan plan = PlanTaunt(snap.self, snap.allies, snap.enemies, snap.tauntReach, 1, aim);
    switch (plan.why)
    {
    case TauntWhy::NoneNear:
        return Verdict::NoEnemyNear;
    case TauntWhy::AllOnUs:
        return Verdict::AllOnUs;
    case TauntWhy::CannotTurn:
        return Verdict::CannotTurn;
    case TauntWhy::NoneOnThem:
        return Verdict::NoneOnThem;
    case TauntWhy::Turns:
        break;
    }
    if (snap.stamina.current < snap.tauntStaminaCost)
        return Verdict::TooTired;
    return Verdict::Fired;
}

// What goes on cooldown when this action fires. The action, its form and
// its target, so that healing the player does not block healing an ally --
// except Attack and the blows, which are keyed by the action alone: the
// point of their cooldown is that the follower is not flicked between two
// enemies on consecutive ticks, and per-target keys would allow exactly
// that.
EvalContext::ActionKey CooldownKey(const Action &a, ActorId target)
{
    if (a.kind == ActionKind::Attack || IsBlow(a.kind) || IsTaunt(a.kind))
        return {a.kind, 0, 0, {}};
    return {a.kind, a.form, target, a.effect};
}

// Can this action be done now? Fired if so; otherwise why not. The equip
// actions add their satisfied pin to `heldAbove`, which is what outranks a
// conflicting equip beneath them.
Verdict Availability(const Action &a, const Snapshot &snap, const EvalContext &ctx, ActionTargetKind aimedAt,
                     ActorId target, std::vector<Pin> &heldAbove)
{
    // An action that makes no sense on its target -- a potion drunk on the
    // player -- is one the menus never offer; from a hand-edited profile it
    // is as unfireable as an action this runtime cannot do.
    if (a.kind == ActionKind::None || !ctx.caps.Supports(a.kind) || !IsActionValidFor(aimedAt, a.kind))
        return Verdict::Unsupported;
    // Only a Reanimate goes at a corpse: a spell or a staff with the
    // Reanimate archetype, the record property the engine raises by. The
    // menu offers nothing else there; a hand-edited profile that aims
    // Firebolt at a corpse is as unfireable.
    if (aimedAt == ActionTargetKind::Corpse && !snap.spells.Raises(a.form))
        return Verdict::Unsupported;
    if (ctx.caps.Busy(a.kind))
        return Verdict::Busy;
    if (!HasResource(a, snap))
        return Verdict::NoResource;
    // A poison goes on a weapon, a gem into an enchanted one: none in hand
    // that takes it, and the rule is not met.
    if (IsApply(a.kind) && !snap.AnyWeaponTakesPoison())
        return Verdict::NothingToPoison;
    if (IsCharge(a.kind) && !snap.AnyWeaponEnchanted())
        return Verdict::NothingToCharge;

    // The family's own gates.
    Verdict gate = Verdict::Fired;
    if (IsEquip(a.kind))
        gate = EquipAvailability(a, snap, heldAbove);
    else if (IsCast(a.kind))
        gate = CastAvailability(a, snap);
    else if (a.kind == ActionKind::Attack)
        gate = AttackAvailability(snap, target);
    else if (IsBlow(a.kind))
        gate = BlowAvailability(a, snap, target);
    else if (IsGive(a.kind))
        gate = GiveAvailability(snap, target);
    else if (IsHelpUp(a.kind))
        gate = HelpUpAvailability(a.kind, snap, target);
    else if (IsTaunt(a.kind))
        gate = TauntAvailability(snap, target);
    if (gate != Verdict::Fired)
        return gate;

    // Nothing it would do: the rule falls through, saying whether that is
    // because its work is in effect already or because none of it would take.
    // Exact where the settle time is a guess -- on a game whose potions
    // restore over time, the previous dose may still have seconds to run --
    // and for an equip, the pin it holds outranks a conflicting equip
    // beneath it.
    if (const Outcome outcome = WouldHaveEffect(a, snap, target); outcome != Outcome::Acts)
    {
        if (IsEquip(a.kind) && !LetsGo(a))
            if (const Pin *pin = FindPin(snap.pins, a.form, a.variant))
                heldAbove.push_back(*pin);
        return outcome == Outcome::None ? Verdict::NoEffect : Verdict::EffectActive;
    }

    if (snap.now < ctx.BlockedUntil(CooldownKey(a, target)))
        return Verdict::ActionCooldown;
    return Verdict::Fired;
}

// Cannot be done YET, as opposed to cannot be done: worth waiting for.
bool Transient(Verdict v)
{
    return v == Verdict::Busy || v == Verdict::Casting || v == Verdict::Recovering || v == Verdict::ActionCooldown;
}
// (A power used today is not transient: the day turns in hours, and a
// list waiting on it would wait the fight out.)

// Do the NEXT action of a list, from `from`, in order: one per tick, like
// nested rules firing on successive ticks. Not as many as can be done at
// once -- ten casts on one tick would want ten UseMagic records and an AI
// that could run them, and a half-second stagger is the cadence of
// everything else here. The action done goes into the decision and onto
// cooldown, and the list waits at the one after it for the next tick.
// One that cannot be done at all is skipped. One that cannot be done YET
// stops the run: it is left for the next tick -- IF the rule has
// `committed`, which it has once any of its actions is done, and which an
// edge rule's list has from the start (the edge holds for one evaluation,
// so a list that yielded on it would be lost). A rule whose very first
// action is only blocked for the moment has otherwise not begun, and
// yields to the rules beneath it, as a single-action rule always did.
// Returns whether the run stopped on a wait.
bool Run(const Rule &rule, std::size_t from, int ruleIndex, ActorId subject, ActorId target, bool committed,
         const Snapshot &snap, EvalContext &ctx, Decision &decision, std::vector<Verdict> &verdicts,
         std::vector<Pin> &heldAbove)
{
    const std::vector<Action> &actions = rule.actions;
    verdicts.assign(actions.size(), Verdict::NotReached);
    for (std::size_t i = from; i < actions.size(); ++i)
    {
        const Action &a = actions[i];
        const Verdict v = Availability(a, snap, ctx, rule.actionTarget, target, heldAbove);
        verdicts[i] = v;
        if (v == Verdict::Fired)
        {
            decision.ruleIndex = ruleIndex;
            decision.rule = rule;
            // The step carries the bottle or gem a policy chose, so the
            // game side has only to consume it.
            Action resolved = a;
            resolved.form = ChosenForm(a, snap, target);
            decision.step = Decision::Step{resolved, target, subject};
            // The one cooldown there is: the ACTION goes on cooldown for as
            // long as its effect takes to show, and every rule that uses it
            // reports it. Nothing is keyed by rule or by condition.
            ctx.Block(CooldownKey(a, target), snap.now + MinimumCooldown(a.kind));
            // The rest waits for the next tick, or the list is through.
            ctx.pending = i + 1 < actions.size() ? EvalContext::Sequence{ruleIndex, rule, subject, target, i + 1}
                                                 : EvalContext::Sequence{};
            return false;
        }
        if (!Transient(v))
            continue; // cannot be done at all: skipped
        if (committed)
        {
            ctx.pending = {ruleIndex, rule, subject, target, i};
            return true;
        }
        // Not begun: the rest of this rule is not reached this tick either.
        return false;
    }
    ctx.pending = {};
    return false;
}

// The word for the whole rule: fired if anything was done, else the first
// action's reason -- which for a single-action rule is the reason.
Verdict Summary(const Decision &decision, const std::vector<Verdict> &verdicts)
{
    if (decision.Fired())
        return Verdict::Fired;
    for (const Verdict v : verdicts)
        if (v != Verdict::NotReached)
            return v;
    return Verdict::Unsupported;
}

// Whether a rule gets as far as its actions this tick, whom its condition
// bound, and against whom it acts.
// Fired here means admitted; anything else is the verdict that stopped it,
// and stands for the rule in the trace.
Verdict Admit(const Rule &r, Moment moment, const Snapshot &snap, const EvalContext &ctx, ActorId &subject,
              ActorId &target)
{
    if (!r.enabled)
        return Verdict::Disabled;
    // Nothing this runtime can do: said before the condition is looked at,
    // because the answer does not depend on it.
    const bool anySupported = std::any_of(r.actions.begin(), r.actions.end(), [&](const Action &a) {
        return a.kind != ActionKind::None && ctx.caps.Supports(a.kind);
    });
    if (!anySupported)
        return Verdict::Unsupported;
    // Reported separately from ConditionFalse on purpose: a pair that can
    // never be answered is an authoring mistake, not a condition that
    // happens to be untrue right now, and the log must not send
    // someone off to investigate a follower's health for nothing.
    // The same of a rule its list has no use for -- an enemy in the idle
    // list -- which a hand-edited profile can hold and the editor never
    // offers.
    if (!IsPredicateValidFor(r.subject, r.predicate) || !IsActionTargetValidFor(r.subject, r.actionTarget) ||
        !IsDamageKindValidFor(r.predicate, r.damageKind) || (r.negated && !CanNegate(r.predicate)) ||
        !IsSubjectValidIn(moment, r.subject) || !IsPredicateValidIn(moment, r.predicate) ||
        (r.predicate == PredicateKind::Status && !IsStatusValidIn(moment, r.statusKind)) ||
        !IsActionTargetValidIn(moment, r.actionTarget))
        return Verdict::InvalidCondition;
    const Binding binding = EvaluateCondition(r, snap);
    if (!binding)
        return Verdict::ConditionFalse;
    subject = r.predicate == PredicateKind::CorpseNone ? 0 : binding.id;
    bool targetOk = false;
    target = ResolveActionTarget(r, snap, binding, &targetOk);
    return targetOk ? Verdict::Fired : Verdict::NoTarget;
}

} // namespace

bool WaitsOnOwnCast(const ActionTrace &trace) noexcept
{
    return std::any_of(trace.begin(), trace.end(), [](const std::vector<Verdict> &rule) {
        return std::find(rule.begin(), rule.end(), Verdict::Casting) != rule.end();
    });
}

void RestartCooldown(EvalContext &ctx, const Action &a, ActorId target, double now)
{
    ctx.Block(CooldownKey(a, target), now + MinimumCooldown(a.kind));
}

ActionTrace ProbeAvailability(const RuleSet &rs, const Snapshot &snap, const EvalContext &ctx)
{
    ActionTrace out(rs.rules.size());
    std::vector<Pin> heldAbove;
    for (std::size_t i = 0; i < rs.rules.size(); ++i)
    {
        const Rule &r = rs.rules[i];
        ActorId subject = 0;
        ActorId target = 0;
        // The target only: what the condition says is not the question here.
        static_cast<void>(Admit(r, rs.moment, snap, ctx, subject, target));
        out[i].reserve(r.actions.size());
        for (const Action &a : r.actions)
            out[i].push_back(Availability(a, snap, ctx, r.actionTarget, target, heldAbove));
    }
    return out;
}

Wants Standing(const RuleSet &rs, const Snapshot &snap, const EvalContext &ctx)
{
    Wants out;
    const Layer own = rs.moment == Moment::Idle ? Layer::Idle : Layer::Fight;
    std::vector<Pin> heldAbove;
    for (const Rule &r : rs.rules)
    {
        // A pin of another layer is not this list's to keep or let go.
        if (LayerOf(rs.moment, r.predicate) != own)
            continue;
        if (std::none_of(r.actions.begin(), r.actions.end(), [](const Action &a) { return IsEquip(a.kind); }))
            continue;
        ActorId subject = 0;
        ActorId target = 0;
        if (Admit(r, rs.moment, snap, ctx, subject, target) != Verdict::Fired)
            continue;
        for (const Action &a : r.actions)
        {
            if (!IsEquip(a.kind))
                continue;
            // Held: done, about to be, or waiting its turn. Not one a rule
            // above outranks, or that names what they cannot have. What
            // only delays it is not asked -- a cast of ours in the air, the
            // action's cooldown -- or every pin would be let go for the
            // length of a cast.
            if (!ctx.caps.Supports(a.kind) || !IsActionValidFor(r.actionTarget, a.kind) || !HasResource(a, snap) ||
                EquipAvailability(a, snap, heldAbove) != Verdict::Fired)
                continue;
            if (LetsGo(a))
            {
                out.holes.push_back({KindOf(a.kind), HandsWanted(a), PartOf(a)});
                continue;
            }
            const std::uint32_t form = IsArrowsPolicy(a.kind) ? ChosenForm(a, snap) : a.form;
            const Holdable *thing = FindHoldable(snap.loadout, form, a.variant);
            if (!thing)
                continue;
            // An either-hand thing asked for both is pinned once in each.
            const bool each = a.hand == Hand::Both && thing->grip == Grip::Either;
            out.pins.push_back({*thing, each ? Hand::Both : HandsFor(thing->grip, HandsWanted(a))});
            // Done, it holds its hand against the rules beneath, as in
            // Availability.
            if (WouldHaveEffect(a, snap, target) != Outcome::Acts)
                if (const Pin *pin = FindPin(snap.pins, a.form, a.variant))
                    heldAbove.push_back(*pin);
        }
    }
    return out;
}

Decision Evaluate(const RuleSet &rs, const Snapshot &snap, EvalContext &ctx, Trace *trace, ActionTrace *actionTrace)
{
    if (trace)
        trace->assign(rs.rules.size(), Verdict::NotReached);
    if (actionTrace)
    {
        actionTrace->resize(rs.rules.size());
        for (std::size_t i = 0; i < rs.rules.size(); ++i)
            (*actionTrace)[i].assign(rs.rules[i].actions.size(), Verdict::NotReached);
    }
    const auto put = [&](std::size_t i, Verdict v) {
        if (trace && i < trace->size())
            (*trace)[i] = v;
    };

    Decision decision;

    // The idle list decides nothing in a fight, and a list of its own in
    // progress is dropped with the combat list's on the fight's first edge
    // (below): the tick hands a fight to the combat list, so this is a
    // guard, not a path.
    const bool idle = rs.moment == Moment::Idle;
    if (idle && snap.inCombat)
        return decision;

    // The edge of a fight. What a rule was in the middle of is dropped: the
    // fight it was for is over, or a new one has begun. Then every rule on
    // this edge is looked at first, wherever it sits in the list, and the
    // lists of those that hold are queued in order, one after another, to
    // run one action per tick from here -- the edge holds for this one
    // evaluation, and a rule not begun on it would never be. The rest of
    // the list gets a turn only if the edge rules can do nothing. The
    // edges are the combat list's: the idle list is never handed one.
    const bool edge = !idle && (snap.combatBegan || snap.combatEnded);
    const PredicateKind at = snap.combatBegan ? PredicateKind::CombatBegins : PredicateKind::CombatEnds;
    if (edge)
    {
        ctx.pending = {};
        ctx.queued.clear();
        // A new fight starts with no cooldowns. A cooldown exists to stop a
        // rule thrashing WITHIN a fight; carried into the next one it would
        // silently suppress that fight's first heal. Here, on the edge the
        // tick reports, rather than on a gap in the tick's own clock: a
        // bleedout longer than the gap mid-fight was read as a new fight.
        if (snap.combatBegan)
            ctx.blocked.clear();
        for (std::size_t i = 0; i < rs.rules.size(); ++i)
        {
            const Rule &r = rs.rules[i];
            if (r.predicate != at)
                continue;
            ActorId subject = 0;
            ActorId target = 0;
            const Verdict admitted = Admit(r, rs.moment, snap, ctx, subject, target);
            if (admitted != Verdict::Fired)
            {
                put(i, admitted);
                continue;
            }
            ctx.queued.push_back({static_cast<int>(i), r, subject, target, 0});
        }
    }

    // A list in progress owns the tick while it is doing or waiting, and
    // the lists queued behind it wait their turn. If what remains of one
    // turns out to be nothing it can do -- no potion left, the cast
    // unaffordable -- it is through, and the next queued list, or the
    // rules from the top, get the same tick, as they would have without it.
    for (;;)
    {
        if (!ctx.pending.Active())
        {
            if (ctx.queued.empty())
                break;
            ctx.pending = std::move(ctx.queued.front());
            ctx.queued.erase(ctx.queued.begin());
        }
        const EvalContext::Sequence seq = ctx.pending;
        std::vector<Pin> none;
        std::vector<Verdict> verdicts;
        const bool waiting =
            Run(seq.rule, seq.next, seq.ruleIndex, seq.subject, seq.target, true, snap, ctx, decision, verdicts, none);
        const auto i = static_cast<std::size_t>(seq.ruleIndex);
        put(i, Summary(decision, verdicts));
        if (actionTrace && i < actionTrace->size() && (*actionTrace)[i].size() == verdicts.size())
            (*actionTrace)[i] = verdicts;
        for (const EvalContext::Sequence &later : ctx.queued)
            put(static_cast<std::size_t>(later.ruleIndex), Verdict::Queued);
        if (decision.Fired() || waiting)
            return decision;
    }

    // Out of a fight only the Combat end lists of the combat list run, and
    // they have: the farewell evaluation itself goes on, so the trace can
    // say the standing rules are false on it, but the ticks after it decide
    // nothing. The idle list's standing rules are for exactly those ticks.
    if (!idle && !snap.inCombat && !snap.combatEnded)
        return decision;

    // What the satisfied equip rules above hold. An equip rule whose
    // condition holds and whose thing is pinned is DONE, and falls through
    // so a complementary rule beneath it -- the helm after the shield --
    // gets its turn; but a rule beneath it that would take the same hand or
    // slot must not, or the two trade places every tick: the sword rule
    // pins the sword, falls through as done, the bow rule takes the hands,
    // the sword rule is undone and fires again. Priority means the rule
    // above keeps what it holds for as long as its condition holds.
    std::vector<Pin> heldAbove;

    for (std::size_t i = 0; i < rs.rules.size(); ++i)
    {
        const Rule &r = rs.rules[i];
        // The edge's own rules were looked at above, first; their word
        // stands.
        if (edge && r.predicate == at)
            continue;

        ActorId subject = 0;
        ActorId target = 0;
        const Verdict admitted = Admit(r, rs.moment, snap, ctx, subject, target);
        if (admitted != Verdict::Fired)
        {
            put(i, admitted);
            continue;
        }

        std::vector<Verdict> verdicts;
        const bool waiting =
            Run(r, 0, static_cast<int>(i), subject, target, false, snap, ctx, decision, verdicts, heldAbove);
        put(i, Summary(decision, verdicts));
        if (actionTrace)
            (*actionTrace)[i] = verdicts;
        if (decision.Fired() || waiting)
            break;
        // Nothing of this rule could be done: the next gets its turn, in the
        // same tick, exactly as for "no potion in the bag".
    }

    return decision;
}

const char *Explain(Verdict v, ActionKind action) noexcept
{
    switch (v)
    {
    case Verdict::NoResource:
        // The consumables read the way the Consume menu shows them, by count.
        // An "any" is narrower than the bag: a follower with six health
        // potions and no Fortify carries plenty and still has nothing this
        // rule can drink, so it says which.
        if (IsConsume(action) || IsGive(action))
            return IsAny(action) ? N_("carries nothing that buffs") : N_("none in inventory");
        switch (action)
        {
        case ActionKind::ApplyAny:
            return N_("carries no poison");
        case ActionKind::CastSpell:
        case ActionKind::EquipSpell:
            return N_("does not know that spell");
        case ActionKind::UsePower:
            return N_("does not know that power");
        case ActionKind::Shout:
            return N_("does not know that shout");
        case ActionKind::UseStaff:
            return N_("does not carry that staff");
        case ActionKind::UseScroll:
            return N_("does not carry that scroll");
        case ActionKind::EquipWeapon:
            return N_("does not carry that weapon");
        case ActionKind::EquipArrows:
            return N_("does not carry those arrows");
        case ActionKind::EquipStrongestArrows:
        case ActionKind::EquipWeakestArrows:
            return N_("carries no arrows");
        case ActionKind::EquipArmor:
            return N_("does not carry that armour");
        default:
            return ToString(v);
        }

    case Verdict::NoTarget:
        if (action == ActionKind::Attack || IsBlow(action))
            return N_("no enemy to point at");
        if (IsGive(action))
            return N_("no one of the party to give it to");
        if (IsHelpUp(action))
            return N_("no one of the party to help up");
        return ToString(v);

    case Verdict::TooTired:
        if (IsTaunt(action))
            return N_("too tired to taunt");
        return ToString(v);

    case Verdict::OutOfReach:
        if (IsGive(action))
            return N_("too far away to hand it over");
        if (IsHelpUp(action))
            return N_("too far away to help them up");
        return ToString(v);

    case Verdict::NoMeleeWeapon:
        return action == ActionKind::PowerAttack ? N_("nothing to power attack with") : N_("nothing to bash with");

    case Verdict::CannotAfford:
        // A staff pays from its own charge, not from magicka.
        if (action == ActionKind::UseStaff)
            return N_("not enough charge");
        return ToString(v);

    case Verdict::NothingToPoison:
        return N_("no weapon in hand can be poisoned");

    case Verdict::NothingToCharge:
        return N_("no enchanted weapon in hand");

    case Verdict::EffectActive:
        if (IsEquip(action))
            return N_("already pinned, or nothing of that kind on to take off");
        if (action == ActionKind::Attack)
            return N_("already fighting them");
        if (IsApply(action))
            return N_("every weapon in hand is already poisoned");
        if (IsCharge(action))
            return N_("no weapon in hand needs a charge");
        // Only Drink reaches here; Apply is answered above. The roll only
        // lands on a buff that would gain something, so reaching this means
        // none carried would.
        if (IsAny(action))
            return N_("every buff carried is already up");
        return ToString(v);

    default:
        return ToString(v);
    }
}

const char *ToString(Verdict v) noexcept
{
    switch (v)
    {
    case Verdict::Fired:
        return N_("fired");
    case Verdict::Disabled:
        return N_("disabled");
    case Verdict::ConditionFalse:
        return N_("does not meet condition");
    case Verdict::ActionCooldown:
        return N_("action used too recently");
    case Verdict::NoTarget:
        return N_("no target");
    case Verdict::NoResource:
        return N_("none in inventory");
    case Verdict::NotInCombat:
        return N_("not in a fight");
    case Verdict::NothingToPoison:
        return N_("no weapon to poison");
    case Verdict::NothingToCharge:
        return N_("no enchanted weapon");
    case Verdict::CannotAfford:
        return N_("not enough magicka");
    case Verdict::CannotDualCast:
        return N_("cannot dual cast that spell");
    case Verdict::NoMeleeWeapon:
        return N_("nothing in hand for that blow");
    case Verdict::NoPerk:
        return N_("lacks the perk Settings requires for it");
    case Verdict::NoStamina:
        return N_("not enough stamina");
    case Verdict::OutOfReach:
        return N_("out of reach");
    case Verdict::EffectActive:
        return N_("already in effect");
    case Verdict::NoEffect:
        return N_("would have no effect");
    case Verdict::AboveSkill:
        return N_("above the follower's skill");
    case Verdict::Outranked:
        return N_("a rule above holds that hand or slot");
    case Verdict::Unsupported:
        return N_("unsupported");
    case Verdict::Busy:
        return N_("busy, skipped this evaluation");
    case Verdict::Casting:
        return N_("mid-cast on their own spell, waiting");
    case Verdict::Recovering:
        return N_("shout on cooldown, waiting");
    case Verdict::PowerUsed:
        return N_("power already used today");
    case Verdict::Taken:
        return N_("someone else is seeing to them");
    case Verdict::BeingHealed:
        return N_("someone is casting a heal at them");
    case Verdict::TargetDown:
        return N_("they are bleeding out: a potion is not for the fallen");
    case Verdict::NotDown:
        return N_("they are not down");
    case Verdict::HelpedThisFight:
        return N_("already helped up once this fight");
    case Verdict::TooTired:
        return N_("too tired to help them up");
    case Verdict::NoEnemyNear:
        return N_("no enemy near enough to taunt");
    case Verdict::AllOnUs:
        return N_("every enemy near is on them already");
    case Verdict::CannotTurn:
        return N_("no enemy near who could be turned: out of sight, or held by a script");
    case Verdict::NoneOnThem:
        return N_("no enemy near is on the one to guard");
    case Verdict::HelpUpResting:
        return N_("catching breath after a failed attempt");
    case Verdict::InvalidCondition:
        return N_("invalid condition");
    case Verdict::Queued:
        return N_("waiting its turn behind the rule above on the same edge");
    case Verdict::NotReached:
        return N_("not reached");
    }
    return "?";
}

const char *WireName(Verdict v) noexcept
{
    switch (v)
    {
    case Verdict::Fired:
        return "fired";
    case Verdict::Disabled:
        return "disabled";
    case Verdict::ConditionFalse:
        return "condition-false";
    case Verdict::ActionCooldown:
        return "cooldown";
    case Verdict::NoTarget:
        return "no-target";
    case Verdict::NoResource:
        return "no-resource";
    case Verdict::NotInCombat:
        return "not-in-combat";
    case Verdict::NothingToPoison:
        return "nothing-to-poison";
    case Verdict::NothingToCharge:
        return "nothing-to-charge";
    case Verdict::CannotAfford:
        return "cannot-afford";
    case Verdict::CannotDualCast:
        return "cannot-dual-cast";
    case Verdict::NoMeleeWeapon:
        return "no-melee-weapon";
    case Verdict::NoPerk:
        return "no-perk";
    case Verdict::NoStamina:
        return "no-stamina";
    case Verdict::OutOfReach:
        return "out-of-reach";
    case Verdict::EffectActive:
        return "effect-active";
    case Verdict::NoEffect:
        return "no-effect";
    case Verdict::AboveSkill:
        return "above-skill";
    case Verdict::Outranked:
        return "outranked";
    case Verdict::Unsupported:
        return "unsupported";
    case Verdict::Busy:
        return "busy";
    case Verdict::Casting:
        return "casting";
    case Verdict::Recovering:
        return "recovering";
    case Verdict::PowerUsed:
        return "power-used";
    case Verdict::Taken:
        return "taken";
    case Verdict::BeingHealed:
        return "being-healed";
    case Verdict::TargetDown:
        return "target-down";
    case Verdict::NotDown:
        return "not-down";
    case Verdict::HelpedThisFight:
        return "helped-this-fight";
    case Verdict::TooTired:
        return "too-tired";
    case Verdict::NoEnemyNear:
        return "no-enemy-near";
    case Verdict::AllOnUs:
        return "all-on-us";
    case Verdict::CannotTurn:
        return "cannot-turn";
    case Verdict::NoneOnThem:
        return "none-on-them";
    case Verdict::HelpUpResting:
        return "help-up-resting";
    case Verdict::InvalidCondition:
        return "invalid-condition";
    case Verdict::Queued:
        return "queued";
    case Verdict::NotReached:
        return "not-reached";
    }
    return "?";
}

std::vector<std::size_t> VerdictChanges(Trace &reported, const Trace &now)
{
    if (reported.size() != now.size())
        reported.assign(now.size(), Verdict::NotReached);
    std::vector<std::size_t> changed;
    for (std::size_t i = 0; i < now.size(); ++i)
    {
        const Verdict v = now[i];
        if (v == Verdict::NotReached || v == reported[i])
            continue;
        reported[i] = v;
        if (v != Verdict::Fired)
            changed.push_back(i);
    }
    return changed;
}

std::uint32_t ChooseSoulGem(const std::vector<Snapshot::SoulGemView> &gems, float missing, bool strongest) noexcept
{
    const Snapshot::SoulGemView *smallest = nullptr;
    const Snapshot::SoulGemView *bestFit = nullptr;
    for (const auto &gem : gems)
    {
        if (gem.count <= 0 || gem.charge <= 0.0f)
            continue;
        if (!smallest || gem.charge < smallest->charge)
            smallest = &gem;
        if (gem.charge <= missing && (!bestFit || gem.charge > bestFit->charge))
            bestFit = &gem;
    }
    if (!smallest)
        return 0;
    if (!strongest)
        return smallest->form;
    return bestFit ? bestFit->form : smallest->form;
}

} // namespace ft

namespace ft
{

ActionKind ExplainedKind(const Rule &rule, std::span<const Verdict> actionVerdicts) noexcept
{
    for (std::size_t a = 0; a < actionVerdicts.size() && a < rule.actions.size(); ++a)
        if (actionVerdicts[a] != Verdict::NotReached)
            return rule.actions[a].kind;
    return rule.actions.empty() ? ActionKind::None : rule.actions.front().kind;
}

} // namespace ft
