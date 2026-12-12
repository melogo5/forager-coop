#include "chests.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "MinHook.h"
#include "log.h"
#include "mutant.h"
#include "stations.h"
#include "sync.h"
#include "session.h"
#include "character.h"
#include "chest_pending.h"
#include "chest_reward.h"

namespace coop::chests {

namespace {

constexpr uint8_t kChestOpened = 93;   // ChestMsg, any -> host -> the rest: a keyless chest opened; open yours
constexpr uint8_t kChestMoved = 97;    // host -> guest: ChestMoveMsg, where a new chest came to rest
constexpr uint8_t kChestKey = 98;      // guest -> host: ChestMsg, the guest put a key in this chest
constexpr uint8_t kChestKeys = 99;     // host -> guests: KeysMsg, keys in it so far
constexpr uint8_t kChestReward = 100;  // host -> guests: RewardMsg, every key is in: open it, the reward is this item
// Host -> guest: ChestMsg, the key cannot be used (the host has no such chest, or it is already open). The guest
// takes its key back and the chest can be tried again - before this, a guest's key vanished for good if the host
// could not find its copy of the chest ("chest ... is not here", playtest 11).
constexpr uint8_t kChestKeyRefused = 121;
constexpr uint8_t kChestRefundAck = 124;  // guest -> host: this exact refused key was handled
constexpr uint8_t kChestRewardAck = 125;  // guest -> host: this exact chest reward was applied
// The chests' Other_11 (opening: loot, animation; the chest destroys itself afterwards).
constexpr uint32_t kOpenEvents[] = {
    0x00C3CC20,  // objTreasureChest: needs a key (item 110), gives a gear item (objItemGet)
    0x00C47C10,  // objTreasureChestSmall
    0x00C53AA0,  // objTreasureChestVoid
};
constexpr int kOpenEventCount = sizeof(kOpenEvents) / sizeof(kOpenEvents[0]);
constexpr int kFirstChest = 150, kLastChest = 153;  // objTreasureChest .. objTreasureChestSmallFrozen
constexpr int kObjKeyChest = 150;
// A dungeon's reward chest is an objTreasureChest too, but blue: its Other_11 opens it without a key (it checks
// sprite_index == sprTreasureChestBLue first). Taken for a key chest, it waited for the other players' keys and
// took the host's key (playtest 9).
constexpr double kSprKeylessChest = 1090;
constexpr int kObjItemGet = 289;      // the reward the key chest makes: its `item` is what the player gets
constexpr double kKeyItem = 110;      // what objTreasureChest Other_11 counts and removes (ItemCount/RemoveItem)
constexpr uint32_t kScriptItemCount = 0x006AB090;
constexpr uint32_t kScriptRemoveItem = yyc::script::RemoveItem;
constexpr uint32_t kScriptGainItem = 0x006AC690;
constexpr int kSlotUsable = 0x8CA;    // decompiled/code/var_slots.tsv: false once the chest has opened
constexpr int kSlotGrounded = 0x54D;  // true once the chest has stopped sliding off what it landed on
constexpr int kSlotItem = 0x5B8;
constexpr unsigned kEverySteps = 60;
constexpr double kSameSpot = 4;

#pragma pack(push, 1)
struct ChestMsg {
    int32_t hostId;  // -1 when the sender does not know it
    int32_t object;
    float x, y;
};
struct ChestMoveMsg {
    int32_t hostId;
    int32_t object;
    float fromX, fromY;  // where the guest's copy was spawned
    float x, y;
};
struct KeysMsg {
    ChestMsg chest;
    uint8_t have, need;
};
struct RewardMsg {
    ChestMsg chest;
    float item;
};
#pragma pack(pop)

yyc::EventFn g_orig[kOpenEventCount] = {};
bool (*g_isHost)() = nullptr;
unsigned g_steps = 0;
bool g_opening = false;                          // we run a chest's own opening: not news
std::set<int> g_keyGiven;
struct PendingKey { ChestMsg chest; int local; };
std::vector<PendingKey> g_pendingKey;  // guest: exact chest identity and local chest id awaiting host response
std::map<int, std::set<net::PeerId>> g_keys;  // host: chest -> logical players whose key is in it
std::map<int, ChestMsg> g_keyChests;
std::map<std::string, std::vector<ChestMsg>> g_refunds;  // host: refusals keyed by stable guest name
std::map<std::string, std::vector<RewardMsg>> g_rewards;  // host: completed rewards keyed by stable guest name
RewardReceiptLedger g_appliedRewards;  // guest: rewards already applied, retained across place changes

std::string GuestIdentity(net::PeerId peer) {
    return character::HostGuestName(peer);
}
// Host: where each treasure chest was when the guests last heard of it.
struct Spot {
    double x, y;
    bool sent;  // its resting place went out (or it was there from the start)
};
std::map<int, Spot> g_spots;

bool IsHost() { return g_isHost != nullptr && g_isHost(); }

double ReadNumber(int id, int slot) {
    yyc::RValue value{};
    const double number = yyc::GetVar(id, slot, &value) && yyc::IsNumber(value) ? yyc::ToReal(value) : 0;
    yyc::Free(&value);
    return number;
}

using yyc::CallReal;

double CallScript(uint32_t va, yyc::CInstance* player, double arg) {
    yyc::RValue value = yyc::Real(arg);
    yyc::RValue* args[1] = {&value};
    yyc::RValue result{};
    yyc::At<yyc::ScriptFn>(va)(player, player, &result, 1, args);
    const double number = yyc::ToReal(result);
    yyc::Free(&result);
    return number;
}

// A message about a chest that exists: a broken or spoofed one must not reach a script call.
bool ValidChest(const ChestMsg& msg) {
    return IsTreasureChest(msg.object) && std::isfinite(msg.x) && std::isfinite(msg.y) && msg.hostId >= -1;
}

ChestMsg Describe(yyc::CInstance* chest, int id) {
    return {sync::HostIdOf(id), static_cast<int32_t>(yyc::GetBuiltinReal(chest, yyc::va::YYVar_object_index)),
            static_cast<float>(yyc::GetBuiltinReal(chest, yyc::va::YYVar_x)),
            static_cast<float>(yyc::GetBuiltinReal(chest, yyc::va::YYVar_y))};
}

// kOpenEvents' index for a hooked chest kind (150, 151, 152; the frozen small chest is not hooked).
int EventIndex(int object) { return object == kObjKeyChest ? 0 : object == 151 ? 1 : 2; }

// The chests whose opening event this module hooks (150..152); 153 is the frozen small chest and has no hook.
bool IsHookedChest(int object) { return object >= kFirstChest && object <= 152; }

bool NeedsKeys(yyc::CInstance* chest) {
    return yyc::GetBuiltinReal(chest, yyc::va::YYVar_object_index) == kObjKeyChest &&
           yyc::GetBuiltinReal(chest, yyc::va::YYVar_sprite_index) != kSprKeylessChest;
}

bool Opened(int id) { return yyc::FindInstance(id) == nullptr || ReadNumber(id, kSlotUsable) == 0; }

// The chest's own opening, run here for `player` (as if it pressed E).
void OpenHere(yyc::CInstance* chest, yyc::CInstance* player) {
    if (chest == nullptr) return;
    const int object = static_cast<int>(yyc::GetBuiltinReal(chest, yyc::va::YYVar_object_index));
    if (!IsHookedChest(object)) {
        Log("chests: opening object %d is not hooked - ignored", object);
        return;
    }
    const bool previous = g_opening;
    g_opening = true;
    g_orig[EventIndex(object)](chest, player);
    g_opening = previous;  // nested openings restore the outer state
}

// The newest objItemGet (the one an opening just made: ids only grow), or 0.
int NewestReward(yyc::CInstance* self) {
    int newest = 0;
    const int count = static_cast<int>(CallReal(self, "instance_number", {double(kObjItemGet)}));
    for (int i = 0; i < count; ++i) {
        newest = (std::max)(newest, static_cast<int>(CallReal(self, "instance_find", {double(kObjItemGet), double(i)})));
    }
    return newest;
}

// The key chest's opening for `player`, and the reward it made (0 if none).
int OpenForReward(yyc::CInstance* chest, yyc::CInstance* player) {
    const int before = NewestReward(player);
    OpenHere(chest, player);
    const int after = NewestReward(player);
    return after > before ? after : 0;
}
bool ValidRewardItem(float item) {
    return std::isfinite(item) && (item == -1.0f || (item >= 0.0f && std::floor(item) == item));
}

// Set and read back objItemGet's item slot before acknowledging the reward.
bool SetRewardItem(int drop, float item) {
    if (drop == 0 || yyc::FindInstance(drop) == nullptr) return false;
    yyc::RValue value = yyc::Real(item);
    yyc::SetVar(drop, kSlotItem, &value);
    yyc::RValue stored{};
    const bool readable = yyc::GetVar(drop, kSlotItem, &stored);
    const bool matches = readable && yyc::IsNumber(stored) &&
                         std::abs(yyc::ToReal(stored) - static_cast<double>(item)) < 0.001;
    yyc::Free(&stored);
    return matches;
}

// The original chest is absent after a place transition. Recreate the game's own pickup object at the
// guest's current position, using the exact item selected by the host. -1 means the host had no drop.
bool SpawnRewardDrop(yyc::CInstance* player, float item) {
    if (player == nullptr || !ValidRewardItem(item)) return false;
    if (item == -1.0f) return true;

    const double x = yyc::GetBuiltinReal(player, yyc::va::YYVar_x);
    const double y = yyc::GetBuiltinReal(player, yyc::va::YYVar_y);
    const double depth = yyc::GetBuiltinReal(player, yyc::va::YYVar_depth);
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(depth)) return false;

    const int drop = static_cast<int>(
        CallReal(player, "instance_create_depth", {x, y, depth, static_cast<double>(kObjItemGet)}));
    if (drop == 0 || yyc::FindInstance(drop) == nullptr) return false;
    if (SetRewardItem(drop, item)) return true;

    CallReal(player, "instance_destroy", {static_cast<double>(drop), 0});
    Log("chests: could not set replayed reward item %.0f on pickup %d", item, drop);
    return false;
}


void SayKeys(yyc::CInstance* player, int have, int need) {
    const std::string text = "keys in the chest: " + std::to_string(have) + "/" + std::to_string(need);
    stations::Say(player, text.c_str());
}

RewardReceiptKey ReceiptKey(const ChestMsg& msg) { return {msg.hostId, msg.object, msg.x, msg.y}; }

bool SameChest(const ChestMsg& a, const ChestMsg& b) {
    return SameRewardReceipt(ReceiptKey(a), ReceiptKey(b));
}

// Guest: a completed reward or refusal resolves this exact pending contribution, even if its local chest is gone.
void ForgetPending(const ChestMsg& msg) {
    for (auto it = g_pendingKey.begin(); it != g_pendingKey.end();) {
        if (SameChest(it->chest, msg)) {
            g_keyGiven.erase(it->local);
            it = g_pendingKey.erase(it);
        } else {
            ++it;
        }
    }
}

// Guest: the host could not use the key we put in (no such chest there, or it was already open). Give the key back
// and let the chest be tried again, instead of waiting forever for the other players' keys.
void RefundKey(yyc::CInstance* player, const ChestMsg& msg) {
    const auto pending = std::find_if(g_pendingKey.begin(), g_pendingKey.end(),
                                      [&msg](const PendingKey& entry) { return SameChest(entry.chest, msg); });
    if (pending != g_pendingKey.end()) {
        const int local = pending->local;
        g_pendingKey.erase(pending);
        g_keyGiven.erase(local);
        if (player != nullptr) {
            CallScript(kScriptGainItem, player, kKeyItem);
            stations::Say(player, "the host could not use that chest key - your key was returned");
        }
    } else {
        // Duplicate refusals are harmless. Never guess another pending chest.
        if (player != nullptr) stations::Say(player, "the host refused a chest key");
    }
    net::Send(kChestRefundAck, &msg, sizeof(msg));
}

// Host: tell `to` its key cannot be used here, so it takes the key back and stops waiting.
void QueueRefund(net::PeerId to, const ChestMsg& msg) {
    auto& pending = g_refunds[GuestIdentity(to)];
    if (std::none_of(pending.begin(), pending.end(), [&msg](const ChestMsg& old) { return SameChest(old, msg); }))
        pending.push_back(msg);
    net::SendTo(to, kChestKeyRefused, &msg, sizeof(msg));
}

void RefuseKey(net::PeerId to, const ChestMsg& msg, const char* why) {
    QueueRefund(to, msg);
    Log("chests: guest %u's key for chest %d at (%.0f, %.0f) refused (%s) - telling it to take the key back", to,
        msg.object, msg.x, msg.y, why);
}

// Host: every player's key is in - the host's chest opens with the game's own code (for that it gets back the key
// it put in), and the guests open theirs with the same reward.
void OpenForEveryone(yyc::CInstance* localPlayer, int chestId, const ChestMsg& msg) {
    yyc::CInstance* chest = yyc::FindInstance(chestId);
    const auto foundKeys = g_keys.find(chestId);
    const std::vector<net::PeerId> contributors =
        foundKeys == g_keys.end() ? std::vector<net::PeerId>{}
                                  : std::vector<net::PeerId>(foundKeys->second.begin(), foundKeys->second.end());
    g_keys.erase(chestId);
    g_keyChests.erase(chestId);
    g_keyGiven.erase(chestId);
    if (chest == nullptr) {
        // The host's copy vanished before every key arrived. Refund the actual contributors, including held peers.
        for (const net::PeerId peer : contributors) {
            if (peer == net::kHostPeer) {
                if (localPlayer != nullptr) CallScript(kScriptGainItem, localPlayer, kKeyItem);
            } else {
                QueueRefund(peer, msg);
            }
        }
        Log("chests: chest %d at (%.0f, %.0f) is gone with every key in - refunding contributors",
            msg.object, msg.x, msg.y);
        return;
    }
    CallScript(kScriptGainItem, localPlayer, kKeyItem);
    const int reward = OpenForReward(chest, localPlayer);
    const RewardMsg out{msg, static_cast<float>(reward != 0 ? ReadNumber(reward, kSlotItem) : -1)};
    for (const net::PeerId peer : contributors) {
        if (peer == net::kHostPeer) continue;
        auto& pending = g_rewards[GuestIdentity(peer)];
        if (std::none_of(pending.begin(), pending.end(),
                         [&msg](const RewardMsg& old) { return SameChest(old.chest, msg); }))
            pending.push_back(out);
        net::SendTo(peer, kChestReward, &out, sizeof(out));
    }
    Log("chests: every key is in chest %d at (%.0f, %.0f) - opened for everyone, reward item %.0f", msg.object, msg.x,
        msg.y, out.item);
}

// Host: `from` put a key in the chest.
void AddKey(yyc::CInstance* localPlayer, int chestId, const ChestMsg& msg, net::PeerId from) {
    std::set<net::PeerId>& keys = g_keys[chestId];
    keys.insert(from);
    g_keyChests[chestId] = msg;
    const int need = session::ParticipantCount();
    const int have = static_cast<int>(keys.size());
    const KeysMsg out{msg, static_cast<uint8_t>(have), static_cast<uint8_t>(need)};
    net::Send(kChestKeys, &out, sizeof(out));
    SayKeys(localPlayer, have, need);
    Log("chests: player %u put a key in chest %d at (%.0f, %.0f): %d/%d", from, msg.object, msg.x, msg.y, have, need);
    if (have >= need) OpenForEveryone(localPlayer, chestId, msg);
}

// A key chest: every player puts a key in, and then all get the same reward at once (playtest 5: with each player's
// own chest, a rejoin brought back the host's world, where the host had opened it). Without a session the game's own.
void OpenKeyChest(yyc::CInstance* self, yyc::CInstance* player, int id) {
    if (Opened(id)) return;
    if (g_keyGiven.count(id) > 0) {
        stations::Say(player, "waiting for the other players' keys");
        return;
    }
    if (CallScript(kScriptItemCount, player, kKeyItem) < 1) {
        g_orig[0](self, player);  // the game says a key is needed
        return;
    }
    // A pending entry is the only way to match a later refusal to this local chest. Never evict one after
    // consuming a key: refuse this contribution before inventory or chest state changes instead.
    if (!IsHost() && !CanQueuePendingKey(g_pendingKey.size())) {
        stations::Say(player, "too many pending chest keys - wait for the host");
        return;
    }
    CallScript(kScriptRemoveItem, player, kKeyItem);
    g_keyGiven.insert(id);
    const ChestMsg msg = Describe(self, id);
    if (IsHost()) {
        AddKey(player, id, msg, net::kHostPeer);
    } else {
        g_pendingKey.push_back(PendingKey{msg, id});
        net::Send(kChestKey, &msg, sizeof(msg));
        Log("chests: put a key in chest %d at (%.0f, %.0f)", msg.object, msg.x, msg.y);
    }
}

template <int N>
void __cdecl OpenHook(yyc::CInstance* self, yyc::CInstance* other) {
    if (!net::IsConnected() || self == nullptr || g_opening || Mutant("chests")) {
        g_orig[N](self, other);
        return;
    }
    const int id = static_cast<int>(yyc::GetBuiltinReal(self, yyc::va::YYVar_id));
    if (N == 0 && NeedsKeys(self)) {
        OpenKeyChest(self, other, id);
        return;
    }
    // Keyless: opened here, then at every other player too (each gets its own loot).
    const ChestMsg msg = Describe(self, id);
    const bool wasUsable = !Opened(id);
    g_orig[N](self, other);
    if (!wasUsable || !Opened(id)) return;
    net::Send(kChestOpened, &msg, sizeof(msg));
    Log("chests: opened chest %d at (%.0f, %.0f) here - it opens for everyone", msg.object, msg.x, msg.y);
}

constexpr yyc::EventFn kHooks[] = {&OpenHook<0>, &OpenHook<1>, &OpenHook<2>};
static_assert(sizeof(kHooks) / sizeof(kHooks[0]) == kOpenEventCount, "one hook per chest");

// The local copy of a chest a message is about (woken first if asleep), then `action` with it; `missing` when it is
// not here at all (a guest's key must come back rather than vanish).
template <typename Action, typename Missing>
void WithChest(yyc::CInstance* self, const ChestMsg& msg, Action action, Missing missing, bool woken = false) {
    const int local = sync::Resolve(self, msg.hostId, msg.object, msg.x, msg.y);
    if (local == 0 && !woken) {
        sync::WakeThen(self, msg.object, [self, msg, action, missing] { WithChest(self, msg, action, missing, true); });
        return;
    }
    if (local == 0) {
        Log("chests: chest %d at (%.0f, %.0f) is not here", msg.object, msg.x, msg.y);
        missing();
        return;
    }
    action(local);
}

// Calls `visit(instance, id)` for every active treasure chest.
template <typename Visit>
void ForEachChest(yyc::CInstance* self, Visit visit) {
    for (int object = kFirstChest; object <= kLastChest; ++object) {
        const int count = static_cast<int>(CallReal(self, "instance_number", {double(object)}));
        for (int i = 0; i < count; ++i) {
            const int id = static_cast<int>(CallReal(self, "instance_find", {double(object), double(i)}));
            if (yyc::CInstance* chest = yyc::FindInstance(id)) visit(chest, id);
        }
    }
}

// Host: a new chest slides off whatever it landed on (its Collision events) before it is `grounded`; the guests
// only heard where it was spawned, so they get where it came to rest (playtest 4, bug 2).
void SendRestingPlaces(yyc::CInstance* self) {
    std::map<int, Spot> seen;
    ForEachChest(self, [&seen](yyc::CInstance* chest, int id) {
        const double x = yyc::GetBuiltinReal(chest, yyc::va::YYVar_x);
        const double y = yyc::GetBuiltinReal(chest, yyc::va::YYVar_y);
        const auto known = g_spots.find(id);
        Spot spot = known != g_spots.end() ? known->second : Spot{x, y, false};
        if (!spot.sent && ReadNumber(id, kSlotGrounded) != 0) {
            if (std::hypot(x - spot.x, y - spot.y) > kSameSpot) {
                const ChestMoveMsg msg{id, static_cast<int32_t>(yyc::GetBuiltinReal(chest, yyc::va::YYVar_object_index)),
                                       static_cast<float>(spot.x), static_cast<float>(spot.y), static_cast<float>(x),
                                       static_cast<float>(y)};
                net::Send(kChestMoved, &msg, sizeof(msg));
                Log("chests: chest %d came to rest at (%.0f, %.0f), spawned at (%.0f, %.0f)", msg.object, x, y, spot.x,
                    spot.y);
            }
            spot = {x, y, true};
        }
        seen[id] = spot;
    });
    for (const auto& [id, spot] : g_spots) {
        if (seen.count(id) == 0 && yyc::FindInstance(id) != nullptr) seen[id] = spot;  // asleep, not gone
    }
    g_spots = std::move(seen);
}

void ApplyMove(yyc::CInstance* self, const ChestMoveMsg& msg) {
    const int local = sync::Resolve(self, msg.hostId, msg.object, msg.fromX, msg.fromY);
    yyc::CInstance* chest = local != 0 ? yyc::FindInstance(local) : nullptr;
    if (chest == nullptr) return;
    yyc::SetBuiltinReal(chest, yyc::va::YYVar_x, msg.x);
    yyc::SetBuiltinReal(chest, yyc::va::YYVar_y, msg.y);
    yyc::RValue grounded = yyc::Real(1);
    yyc::SetVar(local, kSlotGrounded, &grounded);
    Log("chests: chest %d moved to (%.0f, %.0f) as at the host", msg.object, msg.x, msg.y);
}

template <typename T>
bool Read(const net::Message& message, T* out) {
    if (message.payload.size() != sizeof(T)) return false;
    memcpy(out, message.payload.data(), sizeof(T));
    return true;
}

}  // namespace

bool IsTreasureChest(int object) { return object >= kFirstChest && object <= kLastChest; }

void Tick(yyc::CInstance* localPlayer) {
    if (!net::IsConnected() || ++g_steps % kEverySteps != 0) return;
    if (IsHost()) SendRestingPlaces(localPlayer);
}

void DebugTick(yyc::CInstance* localPlayer) {
    constexpr int kObjTreasureChest = 150;
    static const bool enabled = GetEnvironmentVariableA("COOP_DEBUG_CHEST", nullptr, 0) > 0;
    static unsigned steps = 0;
    if (!enabled || ++steps != 600) return;
    yyc::RValue args[3] = {yyc::Real(yyc::GetBuiltinReal(localPlayer, yyc::va::YYVar_x)),
                           yyc::Real(yyc::GetBuiltinReal(localPlayer, yyc::va::YYVar_y)), yyc::Real(kObjTreasureChest)};
    yyc::RValue result{};
    yyc::CallBuiltin("instance_nearest", localPlayer, 3, args, &result);
    yyc::CInstance* chest = yyc::FindInstance(static_cast<int>(yyc::ToReal(result)));
    yyc::Free(&result);
    if (chest == nullptr) {
        Log("chests: debug: no chest here");
        return;
    }
    yyc::PerformEvent(chest, localPlayer, yyc::kEvOther, yyc::kEvUser0 + 1);
}

bool InstallHooks(bool (*isHost)()) {
    g_isHost = isHost;
    bool ok = true;
    for (int i = 0; i < kOpenEventCount; ++i) {
        ok = MH_CreateHook(yyc::At<void*>(kOpenEvents[i]), reinterpret_cast<void*>(kHooks[i]),
                           reinterpret_cast<void**>(&g_orig[i])) == MH_OK &&
             ok;
    }
    if (!ok) Log("chests: hooks failed");
    return ok;
}

bool Handle(const net::Message& message, yyc::CInstance* localPlayer) {
    switch (message.type) {
        case kChestMoved: {
            ChestMoveMsg msg{};
            if (Read(message, &msg) && !IsHost()) ApplyMove(localPlayer, msg);
            return true;
        }
        case kChestOpened: {  // a keyless chest someone opened: ours opens too
            ChestMsg msg{};
            // A key chest opens only when every key is in; the session already passes this on to the others.
            if (!Read(message, &msg) || !ValidChest(msg)) return true;
            WithChest(localPlayer, msg, [localPlayer, msg](int local) {
                if (Opened(local) || NeedsKeys(yyc::FindInstance(local))) return;
                OpenHere(yyc::FindInstance(local), localPlayer);
                Log("chests: the other player opened chest %d at (%.0f, %.0f) - opened here too", msg.object, msg.x,
                    msg.y);
            }, [] {});
            return true;
        }
        case kChestKey: {  // host: a guest's key
            ChestMsg msg{};
            if (!Read(message, &msg) || !IsHost() || !ValidChest(msg) || msg.object != kObjKeyChest) return true;
            const net::PeerId from = message.from;
            WithChest(localPlayer, msg, [localPlayer, msg, from](int local) {
                if (Opened(local)) {
                    RefuseKey(from, msg, "already open");
                    return;
                }
                AddKey(localPlayer, local, msg, from);
            }, [from, msg] { RefuseKey(from, msg, "not here"); });
            return true;
        }
        case kChestKeyRefused: {
            ChestMsg msg{};
            if (!Read(message, &msg) || IsHost() || !ValidChest(msg)) return true;
            RefundKey(localPlayer, msg);
            return true;
        }
        case kChestRefundAck: {
            ChestMsg msg{};
            if (!Read(message, &msg) || !IsHost() || !ValidChest(msg)) return true;
            auto found = g_refunds.find(GuestIdentity(message.from));
            if (found != g_refunds.end()) {
                auto& pending = found->second;
                pending.erase(std::remove_if(pending.begin(), pending.end(),
                                             [&msg](const ChestMsg& old) { return SameChest(old, msg); }),
                              pending.end());
                if (pending.empty()) g_refunds.erase(found);
            }
            return true;
        }
        case kChestKeys: {
            KeysMsg msg{};
            if (Read(message, &msg)) SayKeys(localPlayer, msg.have, msg.need);
            return true;
        }
        case kChestRewardAck: {
            ChestMsg msg{};
            if (!Read(message, &msg) || !IsHost() || !ValidChest(msg)) return true;
            auto found = g_rewards.find(GuestIdentity(message.from));
            if (found != g_rewards.end()) {
                auto& pending = found->second;
                pending.erase(std::remove_if(pending.begin(), pending.end(),
                                             [&msg](const RewardMsg& old) { return SameChest(old.chest, msg); }),
                              pending.end());
                if (pending.empty()) g_rewards.erase(found);
            }
            return true;
        }
        case kChestReward: {  // every key is in: open ours, or recreate the recorded pickup if the chest is gone
            RewardMsg msg{};
            if (!Read(message, &msg) || !ValidChest(msg.chest) || !ValidRewardItem(msg.item)) return true;
            const RewardReceiptKey receipt = ReceiptKey(msg.chest);
            WithChest(localPlayer, msg.chest, [localPlayer, msg, receipt](int local) {
                if (g_appliedRewards.Contains(receipt)) {
                    net::Send(kChestRewardAck, &msg.chest, sizeof(msg.chest));
                    return;
                }
                ForgetPending(msg.chest);
                if (!Opened(local)) {
                    CallScript(kScriptGainItem, localPlayer, kKeyItem);  // the key its opening takes
                    const int reward = OpenForReward(yyc::FindInstance(local), localPlayer);
                    if (msg.item >= 0) {
                        if (reward != 0) {
                            if (!SetRewardItem(reward, msg.item)) {
                                CallReal(localPlayer, "instance_destroy", {static_cast<double>(reward), 0});
                                if (!SpawnRewardDrop(localPlayer, msg.item)) return;
                            }
                        } else if (!SpawnRewardDrop(localPlayer, msg.item)) {
                            return;
                        }
                    }
                    Log("chests: chest %d at (%.0f, %.0f) opened for everyone - reward item %.0f", msg.chest.object,
                        msg.chest.x, msg.chest.y, msg.item);
                }
                g_appliedRewards.MarkApplied(receipt);
                // Acknowledge only after the reward pickup exists with the host-selected item.
                net::Send(kChestRewardAck, &msg.chest, sizeof(msg.chest));
            }, [localPlayer, msg, receipt] {
                if (g_appliedRewards.Contains(receipt)) {
                    net::Send(kChestRewardAck, &msg.chest, sizeof(msg.chest));
                    return;
                }
                ForgetPending(msg.chest);
                if (!SpawnRewardDrop(localPlayer, msg.item)) {
                    Log("chests: could not apply replayed reward for chest %d - host will retry", msg.chest.hostId);
                    return;
                }
                g_appliedRewards.MarkApplied(receipt);
                Log("chests: original chest is gone; replayed reward item %.0f at the guest's current position",
                    msg.item);
                net::Send(kChestRewardAck, &msg.chest, sizeof(msg.chest));
            });
            return true;
        }
        default:
            return false;
    }
}

void OnPeerLeft(yyc::CInstance* localPlayer, net::PeerId peer) {
    // Called before session::TrackPeers removes this peer from the logical roster.
    const int need = (std::max)(1, session::ParticipantCount() - 1);
    std::vector<int> ready;
    for (auto& [chestId, keys] : g_keys) {
        if (keys.count(peer)) {
            const auto chest = g_keyChests.find(chestId);
            if (chest != g_keyChests.end()) {
                // The contribution has already removed a key from this guest's inventory. If the logical peer
                // finally leaves after the hold window, return it and replay the refund on a later fresh PeerId.
                QueueRefund(peer, chest->second);
            }
        }
        keys.erase(peer);
        if (!keys.empty() && static_cast<int>(keys.size()) >= need) ready.push_back(chestId);
    }
    for (const int chestId : ready) {
        const ChestMsg msg = g_keyChests[chestId];
        Log("chests: player %u left - the keys in chest %d are enough now", peer, chestId);
        OpenForEveryone(localPlayer, chestId, msg);
    }
}

void OnPeerJoined(net::PeerId peer) {
    const std::string identity = GuestIdentity(peer);
    const auto refunds = g_refunds.find(identity);
    if (refunds != g_refunds.end()) {
        for (const ChestMsg& msg : refunds->second) net::SendTo(peer, kChestKeyRefused, &msg, sizeof(msg));
    }
    const auto rewards = g_rewards.find(identity);
    if (rewards != g_rewards.end()) {
        for (const RewardMsg& msg : rewards->second) net::SendTo(peer, kChestReward, &msg, sizeof(msg));
    }
    for (const auto& [chestId, keys] : g_keys) {
        const auto chest = g_keyChests.find(chestId);
        if (chest == g_keyChests.end()) continue;
        const KeysMsg state{chest->second, static_cast<uint8_t>(keys.size()),
                            static_cast<uint8_t>(session::ParticipantCount())};
        net::SendTo(peer, kChestKeys, &state, sizeof(state));
    }
}

void Reset(yyc::CInstance* localPlayer) {
    if (IsHost()) {
        for (const auto& [chestId, keys] : g_keys) {
            const auto chest = g_keyChests.find(chestId);
            if (chest == g_keyChests.end()) continue;
            for (const net::PeerId peer : keys) {
                if (peer == net::kHostPeer) {
                    if (localPlayer != nullptr) CallScript(kScriptGainItem, localPlayer, kKeyItem);
                } else {
                    QueueRefund(peer, chest->second);
                }
            }
        }
    } else if (localPlayer != nullptr) {
        for (const PendingKey& pending : g_pendingKey) {
            (void)pending;
            CallScript(kScriptGainItem, localPlayer, kKeyItem);
        }
        if (!g_pendingKey.empty()) stations::Say(localPlayer, "chest changed - pending keys were returned");
    }
    g_keyGiven.clear();
    g_pendingKey.clear();
    g_keys.clear();
    g_keyChests.clear();
    g_spots.clear();
    g_steps = 0;
    g_opening = false;
}

void ForgetRewardReceipts() { g_appliedRewards.Clear(); }

}  // namespace coop::chests
