#include "mobs.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "MinHook.h"
#include "interiors.h"
#include "log.h"
#include "mutant.h"
#include "net.h"
#include "puppet.h"
#include "sync.h"

namespace coop::mobs {

namespace {

constexpr uint8_t kMobs = 20;  // host -> guest
constexpr int kParEnemy = yyc::obj::parEnemy;
// Streamed like enemies: parEnemy, and parCritter (fireflies, butterflies, cows...; PLAYTEST.md #15).
constexpr int kStreamedKinds[] = {kParEnemy, 64};
constexpr unsigned kSendEverySteps = 6;  // 10 updates/s
constexpr size_t kMaxMobs = 2000;        // the count is a u16; more than this means something is wrong
constexpr double kFollow = 0.5;          // replica moves this fraction of the way per step
constexpr double kSnapDistance = 64;
constexpr double kAdoptDistance = 48;  // a guest enemy this close to an unknown host enemy is the same one
constexpr int kSlotHpMax = 0x576;     // an enemy's hpMax (decompiled/code/var_slots.tsv)
constexpr int kNoOne = yyc::kNoOne;

// Globals with the host camera's bounds, used by CullObject/ProcessCulls (decompiled/code/var_slots.tsv).
constexpr int kSlotCameraBottom = yyc::slot::cameraBottom;
constexpr int kSlotCameraLeft = yyc::slot::cameraLeft;
constexpr int kSlotCameraRight = yyc::slot::cameraRight;
constexpr int kSlotCameraTop = yyc::slot::cameraTop;

constexpr uint32_t kScriptCullObject = 0x004D0DC0;
constexpr uint32_t kScriptProcessCulls = 0x004D21D0;
constexpr uint32_t kWorldControlEndStep = 0x008F4BD0;  // WorldControl Step_2

#pragma pack(push, 1)
struct MobState {
    int32_t id;
    int16_t object;
    int16_t pad;
    float x, y;
    int32_t sprite;
    float imageIndex;
    float xscale;
    float hp;  // so the replica's health bar shows the guest's hits (which land on the host)
    float alpha;  // a bone pile's skeleton fades in (Create: 0, its step raises it): replicas stayed unseen
};
#pragma pack(pop)
constexpr int kSlotHp = yyc::slot::hp;
constexpr uint32_t kYYVarImageAlpha = 0x01AD8790;  // decompiled/code/yyvar_map.tsv

bool (*g_isHost)() = nullptr;
bool (*g_isGuest)() = nullptr;
unsigned g_steps = 0;
std::unordered_map<int, MobState> g_targets;  // guest: host id -> latest state
unsigned g_received = 0;
unsigned g_purgedAt = 0;  // guest: the update the last purge followed
unsigned g_applySteps = 0;
// Guest: each replica's health as Follow last set it. Lower by the next Follow, something of ours hit it (an arrow,
// a staff's bolt, our bomb: they work on the replica here) - the host never heard, and its health came back over it:
// a guest's bow did nothing to enemies (playtest 9). The difference goes to the host as our hit.
std::unordered_map<int, float> g_hpSet;
constexpr float kNoticedDamage = 0.01f;
constexpr unsigned kTraceEverySteps = 120;  // log replica positions every ~2 s

yyc::ScriptFn g_origCullObject = nullptr;
yyc::ScriptFn g_origProcessCulls = nullptr;
yyc::EventFn g_origEndStep = nullptr;

using yyc::CallReal;

// ---- host: keep the guest's surroundings simulated ----

struct CameraBounds {
    double left, right, top, bottom;
};

bool ReadCamera(CameraBounds* out) {
    const int slots[4] = {kSlotCameraLeft, kSlotCameraRight, kSlotCameraTop, kSlotCameraBottom};
    double* fields[4] = {&out->left, &out->right, &out->top, &out->bottom};
    for (int i = 0; i < 4; ++i) {
        const yyc::RValue* v = yyc::GlobalVar(slots[i]);
        if (v == nullptr || (v->kind & yyc::kKindMask) != yyc::kReal) return false;
        *fields[i] = v->real;
    }
    return true;
}

void WriteCamera(const CameraBounds& c) {
    const int slots[4] = {kSlotCameraLeft, kSlotCameraRight, kSlotCameraTop, kSlotCameraBottom};
    const double values[4] = {c.left, c.right, c.top, c.bottom};
    for (int i = 0; i < 4; ++i) {
        yyc::RValue* v = yyc::GlobalVar(slots[i]);
        if (v != nullptr) v->real = values[i];
    }
}

// The host keeps awake what any player sees: its own camera and a camera-sized frame around each guest. Not
// one box over everyone - players far apart would keep everything between them awake.
constexpr int kSlotActive = 0x4F;     // an instance's `active` (CullObject clears it when putting it to sleep)
constexpr double kSpareMargin = 64;   // CullObject also keeps an object's light in view: a little slack

std::vector<CameraBounds> GuestFrames(const CameraBounds& camera) {
    std::vector<CameraBounds> frames;
    if (g_isHost == nullptr || !g_isHost() || !net::IsConnected()) return frames;
    const double halfWidth = (camera.right - camera.left) / 2;
    const double halfHeight = (camera.bottom - camera.top) / 2;
    for (yyc::CInstance* guest : puppet::Instances()) {
        const double gx = yyc::GetBuiltinReal(guest, yyc::va::YYVar_x);
        const double gy = yyc::GetBuiltinReal(guest, yyc::va::YYVar_y);
        frames.push_back({gx - halfWidth, gx + halfWidth, gy - halfHeight, gy + halfHeight});
    }
    return frames;
}

// While the host's CullObject runs: the guests' frames, and the instances it would have put to sleep that a guest
// sees. For each such instance CullObject calls instance_deactivate_object, then ds_list_add twice (its cell's
// list, global.deactivatedInstances), then clears `active`: all of it is skipped or undone.
bool g_culling = false;
std::vector<CameraBounds> g_cullFrames;
std::vector<int> g_spared;
yyc::BuiltinFn g_origDeactivate = nullptr;
yyc::BuiltinFn g_origListAdd = nullptr;
bool g_cullBuiltinsTried = false;
size_t g_sparedLastStep = 0;  // instances kept awake for guests since the last LogCulling
bool g_inCull = false;            // inside CullObject (both sides)
std::set<double> g_cellLists;     // the per-cell lists CullObject files sleepers in (culledInstances)
// id -> the cell lists CullObject filed it in, until a destroy takes it off them
std::unordered_map<int, std::set<double>> g_filed;
constexpr int kSlotDeactivatedInstances = 0x16C;  // global.deactivatedInstances (var_slots.tsv)

bool SeenByGuest(int id) {
    yyc::CInstance* instance = yyc::FindInstance(id);
    if (instance == nullptr) return false;
    const double x = yyc::GetBuiltinReal(instance, yyc::va::YYVar_x);
    const double y = yyc::GetBuiltinReal(instance, yyc::va::YYVar_y);
    for (const CameraBounds& f : g_cullFrames) {
        if (x >= f.left - kSpareMargin && x <= f.right + kSpareMargin && y >= f.top - kSpareMargin &&
            y <= f.bottom + kSpareMargin) {
            return true;
        }
    }
    return false;
}

void __cdecl DeactivateHook(yyc::RValue* result, yyc::CInstance* self, yyc::CInstance* other, int argc,
                            yyc::RValue* args) {
    if (g_culling && argc == 1) {
        const int id = static_cast<int>(yyc::ToReal(args[0]));
        if (SeenByGuest(id)) {
            g_spared.push_back(id);
            return;
        }
    }
    g_origDeactivate(result, self, other, argc, args);
}

// What CullObject files: the id in global.deactivatedInstances, its stashID [id, left, right, top, bottom] in the
// cell's list (ProcessCulls compares the box with the camera).
int EntryId(yyc::RValue* entry) {
    const bool array = (entry->kind & yyc::kKindMask) == yyc::kArray;
    return static_cast<int>(yyc::ToReal(array ? yyc::ArrayElement(entry, 0) : *entry));
}

void __cdecl ListAddHook(yyc::RValue* result, yyc::CInstance* self, yyc::CInstance* other, int argc,
                         yyc::RValue* args) {
    if (!g_inCull || argc != 2) {
        g_origListAdd(result, self, other, argc, args);
        return;
    }
    const yyc::RValue* asleep = yyc::GlobalVar(kSlotDeactivatedInstances);
    const double list = yyc::ToReal(args[0]);
    const bool cellList = asleep == nullptr || yyc::ToReal(*asleep) != list;
    const int id = EntryId(&args[1]);
    // A spared instance is filed nowhere. Its stashID went into the cell's list each step it was spared until
    // 2026-10-25 (compared as a number, an array is 0): spared in the margin outside a guest's frame, nothing woke
    // it off that list, and once it died ProcessCulls stopped the host on it.
    if (g_culling && !g_spared.empty() && id == g_spared.back()) return;
    if (cellList) {
        g_cellLists.insert(list);
        g_filed[id].insert(list);
    }
    g_origListAdd(result, self, other, argc, args);
}

// Deletes the entries of `id` from a list (an id or a stashID array).
void Unlist(yyc::CInstance* self, double list, int id) {
    for (double i = CallReal(self, "ds_list_size", {list}) - 1; i >= 0; --i) {
        yyc::RValue args[2] = {yyc::Real(list), yyc::Real(i)};
        yyc::RValue entry{};
        yyc::CallBuiltin("ds_list_find_value", self, 2, args, &entry);
        const bool match = EntryId(&entry) == id;
        yyc::Free(&entry);
        if (match) CallReal(self, "ds_list_delete", {list, i});
    }
}

bool HookBuiltin(const char* name, void* detour, yyc::BuiltinFn* original) {
    const yyc::BuiltinFn target = yyc::BuiltinAddress(name);
    const bool ok = target != nullptr &&
                    MH_CreateHook(reinterpret_cast<void*>(target), detour, reinterpret_cast<void**>(original)) ==
                        MH_OK &&
                    MH_EnableHook(reinterpret_cast<void*>(target)) == MH_OK;
    if (!ok) Log("mobs: %s hook FAILED", name);
    return ok;
}

// The builtin table is filled once the game runs: hooked on first need.
bool CullBuiltinsReady() {
    if (!g_cullBuiltinsTried) {
        g_cullBuiltinsTried = true;
        const bool ok = HookBuiltin("instance_deactivate_object", reinterpret_cast<void*>(&DeactivateHook),
                                    &g_origDeactivate) &&
                        HookBuiltin("ds_list_add", reinterpret_cast<void*>(&ListAddHook), &g_origListAdd);
        Log("mobs: cull hooks %s", ok ? "enabled" : "FAILED");
    }
    return g_origDeactivate != nullptr && g_origListAdd != nullptr;
}

yyc::RValue* __cdecl CullObjectHook(yyc::CInstance* self, yyc::CInstance* other, yyc::RValue* result, int argc,
                                    yyc::RValue** args) {
    sync::BeforeCull(self);
    CameraBounds camera{};
    std::vector<CameraBounds> frames = ReadCamera(&camera) ? GuestFrames(camera) : std::vector<CameraBounds>{};
    const bool hooked = CullBuiltinsReady();
    if (frames.empty() || !hooked) {
        g_inCull = hooked;
        yyc::RValue* r = g_origCullObject(self, other, result, argc, args);
        g_inCull = false;
        return r;
    }
    g_cullFrames = std::move(frames);
    g_spared.clear();
    g_culling = g_inCull = true;
    yyc::RValue* r = g_origCullObject(self, other, result, argc, args);
    g_culling = g_inCull = false;
    g_sparedLastStep += g_spared.size();
    for (const int id : g_spared) {
        yyc::RValue active = yyc::Real(1);
        yyc::SetVar(id, kSlotActive, &active);
    }
    return r;
}

}  // namespace

// The game takes a dying instance off its sleep lists only by its `stashList` (TrueInstanceCleanup): the cell it was
// last filed in. Filed in another cell too - woken there by anything but ProcessCulls, then moved on and culled
// again - it stays in that one, and ProcessCulls stops the game on it later ("Unable to find any instance", the
// host's and the guest's crashes in playtest 5). So every instance_destroy takes the id off every list it was filed
// in: global.deactivatedInstances holds ids, the cell lists hold stashID arrays (EntryId).
void ForgetInstance(yyc::CInstance* self, int id) {
    if (Mutant("forget")) return;
    constexpr double kDsTypeList = yyc::kDsTypeList;
    constexpr int kSlotStashList = 0x824;  // the cell it was last filed in (var_slots.tsv)
    std::set<double> lists;
    if (const auto filed = g_filed.find(id); filed != g_filed.end()) {
        lists = std::move(filed->second);
        g_filed.erase(filed);
    }
    yyc::RValue stash{};
    if (yyc::FindInstance(id) != nullptr && yyc::GetVar(id, kSlotStashList, &stash) && yyc::IsNumber(stash)) {
        lists.insert(yyc::ToReal(stash));
    }
    yyc::Free(&stash);
    for (const double list : lists) {
        if (CallReal(self, "ds_exists", {list, kDsTypeList}) == 0) {
            g_cellLists.erase(list);  // the room's lists were made again
            continue;
        }
        Unlist(self, list, id);
    }
    if (const yyc::RValue* asleep = yyc::GlobalVar(kSlotDeactivatedInstances); asleep != nullptr && yyc::IsNumber(*asleep)) {
        const double list = yyc::ToReal(*asleep);
        for (double at; (at = CallReal(self, "ds_list_find_index", {list, double(id)})) >= 0;) {
            CallReal(self, "ds_list_delete", {list, at});
        }
    }
}

std::string DeadCellEntries(yyc::CInstance* self) {
    std::string text;
    int count = 0, awake = 0;
    for (const double list : g_cellLists) {
        if (CallReal(self, "ds_exists", {list, yyc::kDsTypeList}) == 0) continue;
        const int n = static_cast<int>(CallReal(self, "ds_list_size", {list}));
        for (int i = 0; i < n; ++i) {
            yyc::RValue args[2] = {yyc::Real(list), yyc::Real(i)};
            yyc::RValue entry{};
            yyc::CallBuiltin("ds_list_find_value", self, 2, args, &entry);
            const int id = EntryId(&entry);
            yyc::Free(&entry);
            const yyc::CInstance* instance = yyc::FindInstance(id);
            if (instance != nullptr && !yyc::IsDeactivated(instance)) ++awake;
            if (instance == nullptr && count++ < 20) text += " " + std::to_string(id) + ";";
        }
    }
    return std::to_string(count) + ":" + text + " awake " + std::to_string(awake);
}

namespace {

// Every ~10 s: how many instances the guests keep awake, and how long the game's list of sleeping instances is
// (it must not grow while the players stand still).
void LogCulling(yyc::CInstance* self, unsigned steps) {
    constexpr unsigned kEvery = 600;
    if (steps % kEvery != 0) return;
    const yyc::RValue* list = yyc::GlobalVar(kSlotDeactivatedInstances);
    const double asleep = list != nullptr ? CallReal(self, "ds_list_size", {yyc::ToReal(*list)}) : -1;
    Log("mobs: culling: %zu kept awake for guests in the last %u steps, %.0f asleep, %zu cell lists",
        g_sparedLastStep, kEvery, asleep, g_cellLists.size());
    g_sparedLastStep = 0;
}

// A filed id gone without passing ForgetInstance (some destroy no hook sees) would stop the game in ProcessCulls
// ("Unable to find any instance"). Such ids go off the lists before ProcessCulls reads them; the log names their
// count so the way they went can be found.
void ForgetDead(yyc::CInstance* self) {
    std::vector<int> dead;
    for (const auto& [id, lists] : g_filed) {
        if (yyc::FindInstance(id) == nullptr) dead.push_back(id);
    }
    for (const int id : dead) ForgetInstance(self, id);
    if (!dead.empty()) Log("mobs: %zu gone instance(s) taken off the sleep lists (first %d)", dead.size(), dead[0]);
}

// Wakes what the host's camera shows, then what each guest's frame shows.
yyc::RValue* __cdecl ProcessCullsHook(yyc::CInstance* self, yyc::CInstance* other, yyc::RValue* result, int argc,
                                      yyc::RValue** args) {
    ForgetDead(self);
    yyc::RValue* r = g_origProcessCulls(self, other, result, argc, args);
    CameraBounds camera{};
    if (!ReadCamera(&camera)) return r;
    for (const CameraBounds& frame : GuestFrames(camera)) {
        WriteCamera(frame);
        yyc::RValue ignored{};
        g_origProcessCulls(self, other, &ignored, argc, args);
        yyc::Free(&ignored);
    }
    WriteCamera(camera);
    return r;
}

// ---- host: stream enemies ----

MobState Capture(yyc::CInstance* mob, int id) {
    MobState s{};
    s.id = id;
    s.object = static_cast<int16_t>(yyc::GetBuiltinReal(mob, yyc::va::YYVar_object_index));
    s.x = static_cast<float>(yyc::GetBuiltinReal(mob, yyc::va::YYVar_x));
    s.y = static_cast<float>(yyc::GetBuiltinReal(mob, yyc::va::YYVar_y));
    s.sprite = static_cast<int32_t>(yyc::GetBuiltinReal(mob, yyc::va::YYVar_sprite_index));
    s.imageIndex = static_cast<float>(yyc::GetBuiltinReal(mob, yyc::va::YYVar_image_index));
    s.xscale = static_cast<float>(yyc::GetBuiltinReal(mob, yyc::va::YYVar_image_xscale));
    s.alpha = static_cast<float>(yyc::GetBuiltinReal(mob, kYYVarImageAlpha));
    yyc::RValue hp{};
    yyc::GetVar(id, kSlotHp, &hp);
    s.hp = static_cast<float>(yyc::ToReal(hp));
    yyc::Free(&hp);
    return s;
}

// ---- guest: follow the host ----

int AdoptOrSpawn(yyc::CInstance* self, const MobState& s) {
    const int nearest = static_cast<int>(CallReal(self, "instance_nearest", {s.x, s.y, double(s.object)}));
    if (nearest != kNoOne && !sync::IsReplica(nearest)) {
        if (yyc::CInstance* mob = yyc::FindInstance(nearest)) {
            const double dx = yyc::GetBuiltinReal(mob, yyc::va::YYVar_x) - s.x;
            const double dy = yyc::GetBuiltinReal(mob, yyc::va::YYVar_y) - s.y;
            if (std::sqrt(dx * dx + dy * dy) <= kAdoptDistance) {
                sync::AdoptReplica(s.id, nearest);
                return nearest;
            }
        }
    }
    return sync::SpawnReplica(self, s.id, s.object, s.x, s.y, 0);
}

void Follow(yyc::CInstance* mob, const MobState& s) {
    const double x = yyc::GetBuiltinReal(mob, yyc::va::YYVar_x);
    const double y = yyc::GetBuiltinReal(mob, yyc::va::YYVar_y);
    const double dx = s.x - x;
    const double dy = s.y - y;
    const bool snap = std::sqrt(dx * dx + dy * dy) > kSnapDistance;
    yyc::SetBuiltinReal(mob, yyc::va::YYVar_x, snap ? s.x : x + dx * kFollow);
    yyc::SetBuiltinReal(mob, yyc::va::YYVar_y, snap ? s.y : y + dy * kFollow);
    yyc::SetBuiltinReal(mob, yyc::va::YYVar_sprite_index, s.sprite);
    yyc::SetBuiltinReal(mob, yyc::va::YYVar_image_index, s.imageIndex);
    yyc::SetBuiltinReal(mob, yyc::va::YYVar_image_xscale, s.xscale);
    if (s.alpha >= 0 && s.alpha <= 1) yyc::SetBuiltinReal(mob, kYYVarImageAlpha, s.alpha);
    const int id = static_cast<int>(yyc::GetBuiltinReal(mob, yyc::va::YYVar_id));
    if (const auto set = g_hpSet.find(id); set != g_hpSet.end()) {
        yyc::RValue now{};
        if (yyc::GetVar(id, kSlotHp, &now) && yyc::IsNumber(now) && yyc::ToReal(now) < set->second - kNoticedDamage) {
            sync::SendDamage(id, set->second - static_cast<float>(yyc::ToReal(now)));
        }
        yyc::Free(&now);
    }
    yyc::RValue hp = yyc::Real(s.hp);
    yyc::SetVar(id, kSlotHp, &hp);
    g_hpSet[id] = s.hp;
}

// Guest: enemies are exactly what the host streams. Any other active enemy here - one from the loaded save that
// the host does not have (dead or asleep there), or a replica the host stopped sending (it fell asleep there,
// and its own AI would walk it around) - is a ghost the guest could see and hit for nothing: it goes.
void PurgeGhosts(yyc::CInstance* self, const std::vector<int>& followed) {
    std::vector<int> ghosts;
    for (const int kind : kStreamedKinds) {
        const int count = static_cast<int>(CallReal(self, "instance_number", {double(kind)}));
        for (int i = 0; i < count; ++i) {
            const int id = static_cast<int>(CallReal(self, "instance_find", {double(kind), double(i)}));
            if (id != kNoOne && std::find(followed.begin(), followed.end(), id) == followed.end()) ghosts.push_back(id);
        }
    }
    for (const int id : ghosts) sync::RemoveLocal(self, id);
    if (!ghosts.empty()) Log("mobs: removed %zu enemies the host does not have", ghosts.size());
}

// After every Step event: whatever the replicas' own AI did, they stand where the host says.
void ApplyTargets(yyc::CInstance* self) {
    std::vector<int> followed;
    for (auto it = g_targets.begin(); it != g_targets.end();) {
        const MobState& s = it->second;
        int local = sync::ReplicaOf(s.id);
        if (local == 0 && !sync::WasDestroyed(s.id)) local = AdoptOrSpawn(self, s);
        yyc::CInstance* mob = local != 0 ? yyc::FindInstance(local) : nullptr;
        if (mob == nullptr) {
            g_hpSet.erase(local);
            it = g_targets.erase(it);  // gone here (destroyed by the host); a new update brings it back
            continue;
        }
        Follow(mob, s);
        followed.push_back(local);
        if (g_applySteps % kTraceEverySteps == 0) {
            Log("mobs: host %d at (%.0f, %.0f) -> replica %d at (%.0f, %.0f)", s.id, s.x, s.y, local,
                yyc::GetBuiltinReal(mob, yyc::va::YYVar_x), yyc::GetBuiltinReal(mob, yyc::va::YYVar_y));
        }
        ++it;
    }
    if (g_purgedAt != g_received) {  // once per update, right after it is applied
        g_purgedAt = g_received;
        PurgeGhosts(self, followed);
    }
    ++g_applySteps;
}

void __cdecl EndStepHook(yyc::CInstance* self, yyc::CInstance* other) {
    g_origEndStep(self, other);
    interiors::AfterWorldEndStep(self);  // its camera: the game keeps the camera inside the world room
    if (g_isGuest == nullptr || !g_isGuest() || (g_targets.empty() && g_purgedAt == g_received)) return;
    __try {
        ApplyTargets(self);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("mobs: apply crashed (code 0x%08lX)", GetExceptionCode());
        g_targets.clear();
        sync::ResetTransient();
    }
}

bool Hook(uint32_t va, void* detour, void* original) {
    const MH_STATUS status = MH_CreateHook(yyc::At<void*>(va), detour, static_cast<void**>(original));
    if (status != MH_OK) Log("mobs: hook @ VA %08X failed: %s", va, MH_StatusToString(status));
    return status == MH_OK;
}

}  // namespace

bool InstallHooks(bool (*isHost)(), bool (*isGuest)()) {
    g_isHost = isHost;
    g_isGuest = isGuest;
    bool ok = Hook(kScriptCullObject, reinterpret_cast<void*>(&CullObjectHook), &g_origCullObject);
    ok = Hook(kScriptProcessCulls, reinterpret_cast<void*>(&ProcessCullsHook), &g_origProcessCulls) && ok;
    ok = Hook(kWorldControlEndStep, reinterpret_cast<void*>(&EndStepHook), &g_origEndStep) && ok;
    return ok;
}

// Testing aid: COOP_DEBUG_ENEMY=<object index> makes the host spawn that enemy next to the guest
// ~10 s after the guest connects.
void DebugSpawnEnemy(yyc::CInstance* localPlayer) {
    char value[16] = {};
    if (GetEnvironmentVariableA("COOP_DEBUG_ENEMY", value, sizeof(value)) == 0) return;
    const std::vector<yyc::CInstance*> guests = puppet::Instances();
    if (guests.empty()) return;
    yyc::CInstance* guest = guests.front();
    const double x = yyc::GetBuiltinReal(guest, yyc::va::YYVar_x) + 64;
    const double y = yyc::GetBuiltinReal(guest, yyc::va::YYVar_y);
    const int id = static_cast<int>(CallReal(localPlayer, "instance_create_depth", {x, y, -y, double(atoi(value))}));
    if (yyc::CInstance* enemy = yyc::FindInstance(id)) {
        // A spawned test enemy used to die within a second or two (the players' droids, the guest's own hits), so
        // the guest had nothing to hit (regress: guest hits on the host): give it health no test runs out.
        yyc::RValue health = yyc::Real(100000);
        yyc::SetVar(id, yyc::slot::hp, &health);
        yyc::SetVar(id, kSlotHpMax, &health);
    }
    Log("mobs: debug enemy %s spawned as %d at (%.0f, %.0f)", value, id, x, y);
}

void HostTick(yyc::CInstance* localPlayer) {
    constexpr unsigned kDebugSpawnStep = 600;
    if (++g_steps == kDebugSpawnStep) DebugSpawnEnemy(localPlayer);
    LogCulling(localPlayer, g_steps);
    if (g_steps % kSendEverySteps != 0) return;
    std::vector<uint8_t> payload(2);
    uint16_t sent = 0;
    for (const int kind : kStreamedKinds) {
        const int count = static_cast<int>(CallReal(localPlayer, "instance_number", {double(kind)}));
        for (int i = 0; i < count && sent < kMaxMobs; ++i) {
            const int id = static_cast<int>(CallReal(localPlayer, "instance_find", {double(kind), double(i)}));
            yyc::CInstance* mob = yyc::FindInstance(id);
            if (mob == nullptr) continue;
            const MobState s = Capture(mob, id);
            const auto* bytes = reinterpret_cast<const uint8_t*>(&s);
            payload.insert(payload.end(), bytes, bytes + sizeof(s));
            ++sent;
        }
    }
    payload[0] = static_cast<uint8_t>(sent & 0xFF);
    payload[1] = static_cast<uint8_t>(sent >> 8);
    net::Send(kMobs, payload.data(), payload.size());
}

bool Handle(const net::Message& message, yyc::CInstance* localPlayer) {
    if (message.type != kMobs) return false;
    const auto& p = message.payload;
    if (p.size() < 2 || g_isGuest == nullptr || !g_isGuest()) return true;
    const size_t count = p[0] | (p[1] << 8);
    if (p.size() != 2 + count * sizeof(MobState)) return true;
    g_targets.clear();  // the host sends all its active enemies every time
    for (size_t i = 0; i < count; ++i) {
        MobState s{};
        memcpy(&s, p.data() + 2 + i * sizeof(MobState), sizeof(s));
        g_targets[s.id] = s;
    }
    if (++g_received % 100 == 1) Log("mobs: update #%u with %zu enemies", g_received, count);
    return true;
}

void NoteHostHp(int localId, float hp) {
    if (const auto set = g_hpSet.find(localId); set != g_hpSet.end()) set->second = hp;
}

void Reset() {
    g_targets.clear();
    g_hpSet.clear();
    g_cellLists.clear();
    g_filed.clear();
    g_received = 0;
    g_purgedAt = 0;
}

}  // namespace coop::mobs
