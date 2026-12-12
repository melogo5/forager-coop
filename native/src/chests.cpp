#include "chests.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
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
#include "chest_recovery.h"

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
constexpr uint8_t kChestWorldId = 127;    // host -> guest: durable identity of the current save slot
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
recovery::WorldId g_worldId{};
bool g_worldIdValid = false;
std::vector<ChestMsg> g_refundReceipts;  // durable dedupe for replayed refusals
std::vector<ChestMsg> g_durableRefundReceipts;
std::vector<RewardReceiptKey> g_durableRewards;

std::string GuestIdentity(net::PeerId peer) {
    return character::HostGuestName(peer);
}

namespace fs = std::filesystem;

RewardReceiptKey ReceiptKey(const ChestMsg& msg);
bool SameChest(const ChestMsg& a, const ChestMsg& b);
bool HasPendingKey(const ChestMsg& msg);
bool HasRefundReceipt(const ChestMsg& msg);
bool IsDurableRefundReceipt(const ChestMsg& msg);
bool IsDurableRewardReceipt(const RewardReceiptKey& receipt);

recovery::Record ToRecoveryRecord(uint8_t kind, const ChestMsg& chest, float item = -1.0f) {
    return {kind, chest.hostId, chest.object, chest.x, chest.y, item};
}

ChestMsg FromRecoveryRecord(const recovery::Record& record) {
    return {record.hostId, record.object, record.x, record.y};
}

fs::path GuestRecoveryFile() {
    if (!g_worldIdValid) return {};
    wchar_t local[MAX_PATH] = {};
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return {};
    const std::string filename = "world-" + recovery::WorldIdText(g_worldId) + ".bin";
    return fs::path(local) / L"Forager" / L"coop_chests" / fs::u8path(filename);
}

fs::path HostWorldIdFile() {
    const std::wstring path = character::WorldNoteFile("chest-world.id");
    return path.empty() ? fs::path() : fs::path(path);
}

fs::path HostRecoveryFile(const std::string& guest) {
    const std::wstring guestFile = character::GuestDataFile(guest, ".cin");
    if (guestFile.empty()) return {};
    const std::string key = fs::path(guestFile).stem().u8string();
    if (key.empty()) return {};
    const std::string filename = "chest-" + key + ".bin";
    const std::wstring path = character::WorldNoteFile(filename.c_str());
    return path.empty() ? fs::path() : fs::path(path);
}

bool EnsureHostWorldId() {
    if (g_worldIdValid) return true;
    if (!recovery::EnsureWorldId(HostWorldIdFile(), &g_worldId)) {
        Log("chests: cannot load or create this save's durable identity");
        return false;
    }
    g_worldIdValid = true;
    return true;
}

bool SaveHostOutbox(const std::string& guest) {
    if (!g_worldIdValid) return false;
    std::vector<recovery::Record> records;
    const auto refunds = g_refunds.find(guest);
    if (refunds != g_refunds.end())
        for (const ChestMsg& msg : refunds->second)
            records.push_back(ToRecoveryRecord(recovery::kRefund, msg));
    const auto rewards = g_rewards.find(guest);
    if (rewards != g_rewards.end())
        for (const RewardMsg& msg : rewards->second)
            records.push_back(ToRecoveryRecord(recovery::kReward, msg.chest, msg.item));
    return recovery::Save(HostRecoveryFile(guest), g_worldId, records);
}

bool LoadHostOutbox(const std::string& guest) {
    if (!g_worldIdValid) return false;
    std::vector<recovery::Record> records;
    if (!recovery::Load(HostRecoveryFile(guest), g_worldId, &records)) {
        Log("chests: refusing an unreadable or wrong-world outbox for guest '%s'", guest.c_str());
        return false;
    }
    auto& refunds = g_refunds[guest];
    auto& rewards = g_rewards[guest];
    for (const recovery::Record& record : records) {
        const ChestMsg chest = FromRecoveryRecord(record);
        if (record.kind == recovery::kRefund) {
            if (std::none_of(refunds.begin(), refunds.end(),
                             [&chest](const ChestMsg& old) { return SameChest(old, chest); }))
                refunds.push_back(chest);
        } else if (record.kind == recovery::kReward) {
            if (std::none_of(rewards.begin(), rewards.end(),
                             [&chest](const RewardMsg& old) { return SameChest(old.chest, chest); }))
                rewards.push_back(RewardMsg{chest, record.item});
        }
    }
    return true;
}

std::vector<recovery::Record> GuestRecoveryRecords() {
    std::vector<recovery::Record> records;
    for (const PendingKey& pending : g_pendingKey)
        records.push_back(ToRecoveryRecord(recovery::kPendingKey, pending.chest));
    for (const ChestMsg& msg : g_refundReceipts)
        records.push_back(ToRecoveryRecord(recovery::kRefundReceipt, msg));
    for (const RewardReceiptKey& receipt : g_appliedRewards.Entries()) {
        const ChestMsg msg{receipt.hostId, receipt.object, receipt.x, receipt.y};
        records.push_back(ToRecoveryRecord(recovery::kRewardReceipt, msg));
    }
    return records;
}

bool SaveGuestRecovery() {
    return g_worldIdValid && recovery::Save(GuestRecoveryFile(), g_worldId, GuestRecoveryRecords());
}

bool LoadGuestRecovery() {
    if (!g_worldIdValid) return false;
    g_pendingKey.clear();
    g_refundReceipts.clear();
    g_durableRefundReceipts.clear();
    g_durableRewards.clear();
    g_appliedRewards.Clear();
    std::vector<recovery::Record> records;
    if (!recovery::Load(GuestRecoveryFile(), g_worldId, &records)) {
        Log("chests: refusing an unreadable guest recovery journal for this world");
        return false;
    }
    size_t pendingCount = 0;
    for (const recovery::Record& record : records)
        if (record.kind == recovery::kPendingKey && ++pendingCount > kMaxPendingKeys) return false;

    for (const recovery::Record& record : records) {
        const ChestMsg chest = FromRecoveryRecord(record);
        if (record.kind == recovery::kPendingKey) {
            if (!HasPendingKey(chest)) g_pendingKey.push_back(PendingKey{chest, 0});
        } else if (record.kind == recovery::kRefundReceipt) {
            if (!HasRefundReceipt(chest)) {
                g_refundReceipts.push_back(chest);
                g_durableRefundReceipts.push_back(chest);
            }
        } else if (record.kind == recovery::kRewardReceipt) {
            const RewardReceiptKey receipt = ReceiptKey(chest);
            g_appliedRewards.MarkApplied(receipt);
            g_durableRewards.push_back(receipt);
        }
    }
    return true;
}

bool HasPendingKey(const ChestMsg& msg) {
    return std::any_of(g_pendingKey.begin(), g_pendingKey.end(),
                       [&msg](const PendingKey& pending) { return SameChest(pending.chest, msg); });
}

bool HasRefundReceipt(const ChestMsg& msg) {
    return std::any_of(g_refundReceipts.begin(), g_refundReceipts.end(),
                       [&msg](const ChestMsg& old) { return SameChest(old, msg); });
}

bool IsDurableRefundReceipt(const ChestMsg& msg) {
    return std::any_of(g_durableRefundReceipts.begin(), g_durableRefundReceipts.end(),
                       [&msg](const ChestMsg& old) { return SameChest(old, msg); });
}

bool IsDurableRewardReceipt(const RewardReceiptKey& receipt) {
    return std::any_of(g_durableRewards.begin(), g_durableRewards.end(),
                       [&receipt](const RewardReceiptKey& old) { return SameRewardReceipt(old, receipt); });
}

bool PersistRefundReceipt(const ChestMsg& msg) {
    if (!HasRefundReceipt(msg)) g_refundReceipts.push_back(msg);
    if (!SaveGuestRecovery()) return false;
    if (!IsDurableRefundReceipt(msg)) g_durableRefundReceipts.push_back(msg);
    return true;
}

// The game pickup and this file cannot be committed atomically. Keep the in-process receipt after a failed
// write to suppress a live duplicate; only ack after it reaches disk. A process crash between effect and
// receipt write can still replay the reward, so this is durable retry suppression, not exactly-once delivery.
bool PersistRewardReceipt(const RewardReceiptKey& receipt) {
    if (!g_appliedRewards.Contains(receipt)) g_appliedRewards.MarkApplied(receipt);
    if (!SaveGuestRecovery()) return false;
    if (!IsDurableRewardReceipt(receipt)) g_durableRewards.push_back(receipt);
    return true;
}

bool SendHostOutboxTo(net::PeerId peer, const std::string& identity) {
    if (!SaveHostOutbox(identity)) return false;
    const auto refunds = g_refunds.find(identity);
    if (refunds != g_refunds.end())
        for (const ChestMsg& msg : refunds->second)
            net::SendTo(peer, kChestKeyRefused, &msg, sizeof(msg));
    const auto rewards = g_rewards.find(identity);
    if (rewards != g_rewards.end())
        for (const RewardMsg& msg : rewards->second)
            net::SendTo(peer, kChestReward, &msg, sizeof(msg));
    return true;
}

void RetryHostOutboxes() {
    if (!EnsureHostWorldId()) return;
    for (const net::PeerId peer : net::Peers()) {
        if (!character::Introduced(peer)) continue;
        const std::string identity = GuestIdentity(peer);
        if (!LoadHostOutbox(identity)) continue;
        // The id is tiny and idempotent; resend it so a transiently lost greeting cannot strand a guest.
        net::SendTo(peer, kChestWorldId, g_worldId.bytes.data(), g_worldId.bytes.size());
        const auto refunds = g_refunds.find(identity);
        const auto rewards = g_rewards.find(identity);
        const bool hasRefunds = refunds != g_refunds.end() && !refunds->second.empty();
        const bool hasRewards = rewards != g_rewards.end() && !rewards->second.empty();
        if (hasRefunds || hasRewards) SendHostOutboxTo(peer, identity);
    }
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
bool ForgetPending(const ChestMsg& msg) {
    const std::vector<PendingKey> before = g_pendingKey;
    for (auto it = g_pendingKey.begin(); it != g_pendingKey.end();) {
        if (SameChest(it->chest, msg)) it = g_pendingKey.erase(it);
        else ++it;
    }
    if (before.size() == g_pendingKey.size()) return true;
    if (!SaveGuestRecovery()) {
        g_pendingKey = before;
        Log("chests: could not persist resolution of pending key for chest %d", msg.object);
        return false;
    }
    for (const PendingKey& pending : before)
        if (SameChest(pending.chest, msg)) g_keyGiven.erase(pending.local);
    return true;
}

// Guest: the host could not use the key we put in (no such chest there, or it was already open). Give the key back
// and let the chest be tried again, instead of waiting forever for the other players' keys.
void RefundKey(yyc::CInstance* player, const ChestMsg& msg) {
    if (player == nullptr) return;
    if (HasRefundReceipt(msg)) {
        if (!IsDurableRefundReceipt(msg) && !PersistRefundReceipt(msg)) return;
        net::Send(kChestRefundAck, &msg, sizeof(msg));
        return;
    }
    const auto pending = std::find_if(g_pendingKey.begin(), g_pendingKey.end(),
                                      [&msg](const PendingKey& entry) { return SameChest(entry.chest, msg); });
    if (pending == g_pendingKey.end()) {
        Log("chests: ignored unmatched refund for chest %d - no pending key exists", msg.object);
        return;
    }
    const PendingKey old = *pending;
    g_pendingKey.erase(pending);
    // Commit the receipt before granting the item so replay cannot double-refund. The game's inventory save
    // and this journal are separate stores; a crash between this commit and GainItem can still lose the key.
    g_refundReceipts.push_back(msg);
    if (!SaveGuestRecovery()) {
        g_pendingKey.push_back(old);
        g_refundReceipts.pop_back();
        Log("chests: could not durably record refund for chest %d; host will retry", msg.object);
        return;
    }
    g_durableRefundReceipts.push_back(msg);
    g_keyGiven.erase(old.local);
    CallScript(kScriptGainItem, player, kKeyItem);
    stations::Say(player, "the host could not use that chest key - your key was returned");
    net::Send(kChestRefundAck, &msg, sizeof(msg));
}

// Host: tell `to` its key cannot be used here, so it takes the key back and stops waiting.
void QueueRefund(net::PeerId to, const ChestMsg& msg) {
    const std::string identity = GuestIdentity(to);
    auto& pending = g_refunds[identity];
    if (std::none_of(pending.begin(), pending.end(), [&msg](const ChestMsg& old) { return SameChest(old, msg); }))
        pending.push_back(msg);
    if (!SaveHostOutbox(identity)) {
        Log("chests: could not persist refund outbox for guest '%s'", identity.c_str());
        return;
    }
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
        const std::string identity = GuestIdentity(peer);
        auto& pending = g_rewards[identity];
        if (std::none_of(pending.begin(), pending.end(),
                         [&msg](const RewardMsg& old) { return SameChest(old.chest, msg); }))
            pending.push_back(out);
        // The chest-open effect and this outbox are separate stores. A successful write is durable before send,
        // but a process crash after opening and before this write can still lose this guest's reward.
        if (!SaveHostOutbox(identity)) {
            Log("chests: could not persist reward outbox for guest '%s' (chest %d)", identity.c_str(), msg.object);
            continue;
        }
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
    const ChestMsg msg = Describe(self, id);
    if (!IsHost() && HasPendingKey(msg)) {
        g_keyGiven.insert(id);
        stations::Say(player, "waiting for the host's chest result");
        return;
    }
    if (CallScript(kScriptItemCount, player, kKeyItem) < 1) {
        g_orig[0](self, player);  // the game says a key is needed
        return;
    }
    if (!IsHost()) {
        if (!g_worldIdValid) {
            stations::Say(player, "waiting for the host's save identity before using a chest key");
            return;
        }
        if (!CanQueuePendingKey(g_pendingKey.size())) {
            stations::Say(player, "too many pending chest keys - wait for the host");
            return;
        }
        // Save the exact chest identity before sending. The game inventory and this file are separate stores,
        // so no cross-store exactly-once guarantee is possible if the process dies mid-transition.
        CallScript(kScriptRemoveItem, player, kKeyItem);
        g_pendingKey.push_back(PendingKey{msg, id});
        if (!SaveGuestRecovery()) {
            g_pendingKey.pop_back();
            CallScript(kScriptGainItem, player, kKeyItem);
            stations::Say(player, "could not save the pending chest key - your key was returned");
            return;
        }
        g_keyGiven.insert(id);
        if (!net::Send(kChestKey, &msg, sizeof(msg)))
            Log("chests: key for chest %d is saved locally; host will receive it after reconnect", msg.object);
        else
            Log("chests: put a key in chest %d at (%.0f, %.0f)", msg.object, msg.x, msg.y);
        return;
    }
    CallScript(kScriptRemoveItem, player, kKeyItem);
    g_keyGiven.insert(id);
    AddKey(player, id, msg, net::kHostPeer);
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
    if (IsHost()) {
        SendRestingPlaces(localPlayer);
        RetryHostOutboxes();
    } else if (g_worldIdValid) {
        for (const PendingKey& pending : g_pendingKey)
            net::Send(kChestKey, &pending.chest, sizeof(pending.chest));
    }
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
        case kChestWorldId: {
            if (IsHost() || message.from != net::kHostPeer ||
                message.payload.size() != g_worldId.bytes.size()) return true;
            recovery::WorldId incoming{};
            memcpy(incoming.bytes.data(), message.payload.data(), incoming.bytes.size());
            if (!recovery::IsValidWorldId(incoming)) {
                Log("chests: host sent an invalid save identity");
                return true;
            }
            if (!g_worldIdValid || !recovery::SameWorld(g_worldId, incoming)) {
                g_worldId = incoming;
                g_worldIdValid = true;
                g_keyGiven.clear();
                if (!LoadGuestRecovery()) {
                    g_worldIdValid = false;
                    return true;
                }
                // Replay on a new world greeting. Same-world reconnects are retried by the regular guest tick.
                for (const PendingKey& pending : g_pendingKey)
                    net::Send(kChestKey, &pending.chest, sizeof(pending.chest));
            }
            return true;
        }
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
            if (!character::Introduced(from)) return true;
            const std::string identity = GuestIdentity(from);
            const auto rewards = g_rewards.find(identity);
            if (rewards != g_rewards.end()) {
                const auto result = std::find_if(rewards->second.begin(), rewards->second.end(),
                                                 [&msg](const RewardMsg& old) { return SameChest(old.chest, msg); });
                if (result != rewards->second.end()) {
                    SendHostOutboxTo(from, identity);
                    return true;
                }
            }
            const auto refunds = g_refunds.find(identity);
            if (refunds != g_refunds.end() &&
                std::any_of(refunds->second.begin(), refunds->second.end(),
                            [&msg](const ChestMsg& old) { return SameChest(old, msg); })) {
                SendHostOutboxTo(from, identity);
                return true;
            }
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
            if (!Read(message, &msg) || IsHost() || message.from != net::kHostPeer ||
                !g_worldIdValid || !ValidChest(msg)) return true;
            RefundKey(localPlayer, msg);
            return true;
        }
        case kChestRefundAck: {
            ChestMsg msg{};
            if (!Read(message, &msg) || !IsHost() || !ValidChest(msg)) return true;
            if (!character::Introduced(message.from)) return true;
            const std::string identity = GuestIdentity(message.from);
            auto found = g_refunds.find(identity);
            if (found == g_refunds.end()) {
                Log("chests: ignored unmatched refund acknowledgement from guest '%s'", identity.c_str());
                return true;
            }
            const std::vector<ChestMsg> before = found->second;
            auto& pending = found->second;
            pending.erase(std::remove_if(pending.begin(), pending.end(),
                                         [&msg](const ChestMsg& old) { return SameChest(old, msg); }),
                          pending.end());
            if (pending.size() == before.size()) return true;
            if (pending.empty()) g_refunds.erase(found);
            if (!SaveHostOutbox(identity)) {
                g_refunds[identity] = before;
                Log("chests: could not persist refund acknowledgement for guest '%s'", identity.c_str());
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
            if (!character::Introduced(message.from)) return true;
            const std::string identity = GuestIdentity(message.from);
            auto found = g_rewards.find(identity);
            if (found == g_rewards.end()) {
                Log("chests: ignored unmatched reward acknowledgement from guest '%s'", identity.c_str());
                return true;
            }
            const std::vector<RewardMsg> before = found->second;
            auto& pending = found->second;
            pending.erase(std::remove_if(pending.begin(), pending.end(),
                                         [&msg](const RewardMsg& old) { return SameChest(old.chest, msg); }),
                          pending.end());
            if (pending.size() == before.size()) return true;
            if (pending.empty()) g_rewards.erase(found);
            if (!SaveHostOutbox(identity)) {
                g_rewards[identity] = before;
                Log("chests: could not persist reward acknowledgement for guest '%s'", identity.c_str());
            }
            return true;
        }
        case kChestReward: {  // every key is in: open ours, or recreate the recorded pickup if the chest is gone
            RewardMsg msg{};
            if (!Read(message, &msg) || IsHost() || message.from != net::kHostPeer ||
                !g_worldIdValid || !ValidChest(msg.chest) || !ValidRewardItem(msg.item)) return true;
            const RewardReceiptKey receipt = ReceiptKey(msg.chest);
            WithChest(localPlayer, msg.chest, [localPlayer, msg, receipt](int local) {
                if (g_appliedRewards.Contains(receipt)) {
                    if (PersistRewardReceipt(receipt))
                        net::Send(kChestRewardAck, &msg.chest, sizeof(msg.chest));
                    return;
                }
                if (!ForgetPending(msg.chest)) return;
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
                // The pickup effect and filesystem receipt are separate stores. Persist before ack;
                // a crash between pickup creation and this write can still replay (at-least-once).
                if (!PersistRewardReceipt(receipt)) {
                    Log("chests: reward pickup exists but its receipt could not be saved; withholding acknowledgement");
                    return;
                }
                net::Send(kChestRewardAck, &msg.chest, sizeof(msg.chest));
            }, [localPlayer, msg, receipt] {
                if (g_appliedRewards.Contains(receipt)) {
                    if (PersistRewardReceipt(receipt))
                        net::Send(kChestRewardAck, &msg.chest, sizeof(msg.chest));
                    return;
                }
                if (!ForgetPending(msg.chest)) return;
                if (!SpawnRewardDrop(localPlayer, msg.item)) {
                    Log("chests: could not apply replayed reward for chest %d - host will retry", msg.chest.hostId);
                    return;
                }
                if (!PersistRewardReceipt(receipt)) {
                    Log("chests: replayed reward pickup exists but its receipt could not be saved; withholding acknowledgement");
                    return;
                }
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
    if (!character::Introduced(peer) || !EnsureHostWorldId()) return;
    const std::string identity = GuestIdentity(peer);
    if (!LoadHostOutbox(identity)) return;
    if (!net::SendTo(peer, kChestWorldId, g_worldId.bytes.data(), g_worldId.bytes.size())) {
        Log("chests: could not send durable world identity to guest '%s'", identity.c_str());
        return;
    }
    if (!SendHostOutboxTo(peer, identity)) {
        Log("chests: could not persist outbox before replay to guest '%s'", identity.c_str());
        return;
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
    } else if (!g_pendingKey.empty()) {
        // The host owns the authoritative decision. Keep pending contributions durable across place changes
        // and offline resets; the host will replay its persisted refund/reward result after reconnect.
    }
    g_keyGiven.clear();
    g_keys.clear();
    g_keyChests.clear();
    g_spots.clear();
    g_steps = 0;
    g_opening = false;
}

void ForgetRewardReceipts() {
    g_appliedRewards.Clear();
    g_refundReceipts.clear();
    g_durableRefundReceipts.clear();
    g_durableRewards.clear();
    g_pendingKey.clear();
    g_refunds.clear();
    g_rewards.clear();
    g_worldId = {};
    g_worldIdValid = false;
}

}  // namespace coop::chests
