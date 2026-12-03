#include "game/CombatArea.h"

#include "game/Log.h"
#include "game/Util.h"

#include <atomic>
#include <cstddef>
#include <cstring>
#include <mutex>

namespace ft::game
{
namespace
{

// CombatAreaReference, as its 1.5.97 constructor (43261) and the
// controller's area update (32523) lay it out (Fight With Me's reading;
// dev/VERSIONS.md). The fields the engine updates -- the centre from the
// reference every `interval` seconds -- are left to it.
struct Area
{
    void *vtable;                     // 00
    std::uint32_t refCount;           // 08
    std::uint32_t pad0C;              // 0C
    RE::CombatController *controller; // 10
    const void *owner;                // 18 - the procedure that made it; ours is the address of g_ours
    float updatedAt;                  // 20
    float interval;                   // 24
    std::int32_t priority;            // 28 - the default area 1, Hold Position 3
    bool valid;                       // 2C
    bool enabled;                     // 2D
    std::uint16_t pad2E;              // 2E
    RE::NiPoint3 centre;              // 30
    std::uint32_t pad3C;              // 3C
    void *space;                      // 40 - the worldspace outdoors, the cell indoors
    float radius;                     // 48
    std::uint32_t pad4C;              // 4C
    std::uint32_t reference;          // 50 - the handle the centre follows
    float refreshedAt;                // 54
    float refresh;                    // 58
    std::uint32_t pad5C;              // 5C
};
static_assert(offsetof(Area, controller) == 0x10);
static_assert(offsetof(Area, owner) == 0x18);
static_assert(offsetof(Area, priority) == 0x28);
static_assert(offsetof(Area, enabled) == 0x2D);
static_assert(offsetof(Area, centre) == 0x30);
static_assert(offsetof(Area, radius) == 0x48);
static_assert(offsetof(Area, reference) == 0x50);
static_assert(sizeof(Area) == 0x60);

// Above Hold Position's 3: the walk to someone down outranks a post.
constexpr std::int32_t kPriority = 4;

// Its address marks an area as ours.
const std::uint8_t g_ours = 0;

enum class State : std::uint8_t
{
    Ready,
    Off
};

State g_state = State::Off;
bool g_layoutConfirmed = false;
std::uintptr_t g_referenceVtable = 0;
std::uintptr_t g_standardVtable = 0;
// The engine counts every combat object in at its constructor and out at
// its destructor. Ours never see the constructor, so the count is kept by
// hand; where it lives is read from the destructor's own decrement.
std::int32_t *g_liveObjects = nullptr;

bool InSegment(std::uintptr_t address, REL::Segment::Name name)
{
    const REL::Segment segment = REL::Module::get().segment(name);
    return address >= segment.address() && address < segment.address() + segment.size();
}

// Code is in .text; the count is a global, in .data.
bool InCode(std::uintptr_t address)
{
    return InSegment(address, REL::Segment::textx);
}
bool InData(std::uintptr_t address)
{
    return InSegment(address, REL::Segment::data);
}

// The first `lock dec dword [rip+disp32]` (F0 FF 0D) before the first ret.
std::int32_t *DecrementIn(std::uintptr_t code)
{
    const auto *bytes = reinterpret_cast<const std::uint8_t *>(code);
    for (std::size_t i = 0; i + 7 <= 128; ++i)
    {
        if (bytes[i] == 0xC3)
            break;
        if (bytes[i] == 0xF0 && bytes[i + 1] == 0xFF && bytes[i + 2] == 0x0D)
        {
            std::int32_t disp = 0;
            std::memcpy(&disp, bytes + i + 3, sizeof(disp));
            const std::uintptr_t at = code + i + 7 + static_cast<std::intptr_t>(disp);
            return InData(at) ? reinterpret_cast<std::int32_t *>(at) : nullptr;
        }
    }
    return nullptr;
}

// In the class's destructor, or in a base destructor it calls (E8 rel32;
// such a byte can sit inside another instruction, so each candidate is
// tried, and the caller checks two classes agree).
std::int32_t *LiveCountOf(std::uintptr_t vtable)
{
    const auto destructor = *reinterpret_cast<const std::uintptr_t *>(vtable);
    if (!InCode(destructor))
        return nullptr;
    if (auto *count = DecrementIn(destructor))
        return count;
    const auto *bytes = reinterpret_cast<const std::uint8_t *>(destructor);
    for (std::size_t i = 0; i + 5 <= 96; ++i)
    {
        if (bytes[i] != 0xE8)
            continue;
        std::int32_t rel = 0;
        std::memcpy(&rel, bytes + i + 1, sizeof(rel));
        const std::uintptr_t callee = destructor + i + 5 + static_cast<std::intptr_t>(rel);
        if (InCode(callee))
            if (auto *count = DecrementIn(callee))
                return count;
    }
    return nullptr;
}

// Once, whoever asks first: the snapshot's builder or the dispatch.
std::once_flag g_read;

void ReadOnce()
{
    g_state = State::Off;
    if (REL::Module::IsVR())
    {
        log::actions.info("combat areas: not on VR; a give further than a hand's reach waits for them to be close");
        return;
    }
    g_referenceVtable = REL::Relocation<std::uintptr_t>{RE::VTABLE_CombatAreaReference[0]}.address();
    g_standardVtable = REL::Relocation<std::uintptr_t>{RE::VTABLE_CombatAreaStandard[0]}.address();
    if (!g_referenceVtable || !g_standardVtable)
    {
        log::actions.warn("combat areas: vtables not found; a give further than a hand's reach waits");
        return;
    }
    g_liveObjects = LiveCountOf(g_referenceVtable);
    if (!g_liveObjects || g_liveObjects != LiveCountOf(g_standardVtable))
    {
        log::actions.warn("combat areas: the engine's count of combat objects was not found; a give further than a "
                          "hand's reach waits");
        g_liveObjects = nullptr;
        return;
    }
    g_state = State::Ready;
    log::actions.info("combat areas: ready (object count at +{:X}); a giver walks to whom they give",
                      reinterpret_cast<std::uintptr_t>(g_liveObjects) - REL::Module::get().base());
}

// Before the first area is made, the controller's own default area must be
// where the layout puts things: its controller at +10, a small priority at
// +28. Asked again on a controller that has no default area yet.
bool LayoutConfirmed(RE::CombatController *controller)
{
    if (g_layoutConfirmed)
        return true;
    for (auto *entry : controller->GetRuntimeData().areas)
    {
        const auto *area = reinterpret_cast<const Area *>(entry);
        if (!area || reinterpret_cast<std::uintptr_t>(area->vtable) != g_standardVtable)
            continue;
        if (area->controller == controller && area->priority >= 0 && area->priority <= 8)
        {
            g_layoutConfirmed = true;
            log::actions.info("combat areas: layout confirmed against a default area (priority {})", area->priority);
            return true;
        }
        g_state = State::Off;
        log::actions.warn("combat areas: the default area is not laid out as read; a give further than a hand's "
                          "reach waits");
        return false;
    }
    return false;
}

Area *OursOn(RE::CombatController *controller)
{
    for (auto *entry : controller->GetRuntimeData().areas)
    {
        auto *area = reinterpret_cast<Area *>(entry);
        if (area && reinterpret_cast<std::uintptr_t>(area->vtable) == g_referenceVtable && area->owner == &g_ours)
            return area;
    }
    return nullptr;
}

// The worldspace outdoors, the cell indoors.
void *SpaceOf(RE::TESObjectREFR *ref)
{
    auto *cell = ref->GetParentCell();
    if (!cell)
        return nullptr;
    if (cell->IsInteriorCell())
        return cell;
    auto *world = cell->GetRuntimeData().worldSpace;
    return world ? static_cast<void *>(world) : static_cast<void *>(cell);
}

void Aim(Area &area, RE::TESObjectREFR *centre, float radius)
{
    const auto handle = centre->GetHandle().native_handle();
    if (area.reference != handle)
    {
        area.reference = handle;
        area.centre = centre->GetPosition();
        area.space = SpaceOf(centre);
        area.updatedAt = 0.0f; // stale on purpose: the next update re-centres it
    }
    area.priority = kPriority;
    area.radius = radius;
    area.enabled = true;
}

// What the constructor does, field by field. The controller's list holds
// the one reference to it, and frees it with itself.
Area *Make(RE::CombatController *controller, RE::TESObjectREFR *centre, float radius)
{
    auto *area = static_cast<Area *>(RE::malloc(sizeof(Area)));
    if (!area)
        return nullptr;
    std::memset(area, 0, sizeof(Area));
    area->vtable = reinterpret_cast<void *>(g_referenceVtable);
    std::atomic_ref<std::int32_t>(*g_liveObjects).fetch_add(1);
    area->controller = controller;
    area->owner = &g_ours;
    area->interval = 0.25f;
    area->valid = true;
    Aim(*area, centre, radius);
    controller->GetRuntimeData().areas.push_back(reinterpret_cast<RE::CombatAreaStandard *>(area));
    std::atomic_ref<std::uint32_t>(area->refCount).fetch_add(1);
    return area;
}

RE::CombatController *ControllerOf(RE::Actor *actor)
{
    return actor ? actor->GetActorRuntimeData().combatController : nullptr;
}

} // namespace

bool CombatAreasAvailable()
{
    std::call_once(g_read, ReadOnce);
    return g_state == State::Ready;
}

bool DrawInCombat(RE::Actor *actor, RE::TESObjectREFR *centre, float radius)
{
    if (!CombatAreasAvailable() || !centre || radius <= 0.0f)
        return false;
    auto *controller = ControllerOf(actor);
    if (!controller)
        return false;
    if (auto *area = OursOn(controller))
    {
        Aim(*area, centre, radius);
        return true;
    }
    if (!LayoutConfirmed(controller))
        return false;
    if (!Make(controller, centre, radius))
        return false;
    auto *centreActor = centre->As<RE::Actor>();
    log::actions.debug("{} drawn within {:.0f} of {}", Describe(actor), radius,
                       centreActor ? Describe(centreActor) : log::NameOf(centre));
    return true;
}

void ReleaseDraw(RE::Actor *actor)
{
    if (g_state != State::Ready)
        return;
    auto *controller = ControllerOf(actor);
    if (!controller)
        return;
    if (auto *area = OursOn(controller); area && area->enabled)
    {
        area->enabled = false;
        log::actions.debug("{} let go", Describe(actor));
    }
}

} // namespace ft::game
