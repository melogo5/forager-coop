// Standalone C++17 regression tests for durable world-scoped chest recovery.
// Link with native/src/files.cpp on Windows.
#include <algorithm>
#include <cassert>
#include <chrono>
#include <filesystem>
#include <limits>
#include <vector>

#include "../../native/src/chest_recovery.h"

using namespace coop::chests::recovery;
namespace fs = std::filesystem;

bool Has(const std::vector<Record>& records, uint8_t kind, const Record& key) {
    return std::any_of(records.begin(), records.end(), [kind, &key](const Record& record) {
        return record.kind == kind && SameChest(record, key);
    });
}

int main() {
    const fs::path dir = fs::temp_directory_path() /
        ("forager-chest-recovery-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    assert(fs::create_directories(dir));

    WorldId world{};
    assert(EnsureWorldId(dir / "world.id", &world));
    WorldId reloaded{};
    assert(EnsureWorldId(dir / "world.id", &reloaded));
    assert(SameWorld(world, reloaded));
    assert(IsValidWorldId(world));
    assert(WorldIdText(world).size() == 32);

    const Record pendingKey{kPendingKey, 42, 150, 128.0f, 256.0f, -1.0f};
    const Record refundOutbox{kRefund, 43, 150, 128.0f, 256.0f, -1.0f};
    const Record rewardOutbox{kReward, 44, 150, 128.0f, 256.0f, 17.0f};
    const Record rewardReceipt{kRewardReceipt, 44, 150, 128.0f, 256.0f, -1.0f};
    const Record refundReceipt{kRefundReceipt, 43, 150, 128.0f, 256.0f, -1.0f};

    // A guest's consumed key remains pending after a process restart.
    const fs::path guestJournal = dir / "guest-outbox.bin";
    assert(Save(guestJournal, world, {pendingKey, rewardReceipt}));
    std::vector<Record> guestAfterRestart;
    assert(Load(guestJournal, reloaded, &guestAfterRestart));
    assert(Has(guestAfterRestart, kPendingKey, pendingKey));
    assert(Has(guestAfterRestart, kRewardReceipt, rewardReceipt));

    // A durable refund resolution replaces the pending contribution before it is acknowledged.
    guestAfterRestart.erase(std::remove_if(guestAfterRestart.begin(), guestAfterRestart.end(),
        [&pendingKey](const Record& r) { return r.kind == kPendingKey && SameChest(r, pendingKey); }),
        guestAfterRestart.end());
    guestAfterRestart.push_back(refundReceipt);
    assert(Save(guestJournal, world, guestAfterRestart));
    std::vector<Record> guestAfterRefundRestart;
    assert(Load(guestJournal, world, &guestAfterRefundRestart));
    assert(!Has(guestAfterRefundRestart, kPendingKey, pendingKey));
    assert(Has(guestAfterRefundRestart, kRefundReceipt, refundReceipt));

    // Host refund/reward outboxes survive a restart until their matching acknowledgements are committed.
    const fs::path hostJournal = dir / "host-outbox.bin";
    assert(Save(hostJournal, world, {refundOutbox, rewardOutbox}));
    std::vector<Record> hostAfterRestart;
    assert(Load(hostJournal, world, &hostAfterRestart));
    assert(Has(hostAfterRestart, kRefund, refundOutbox));
    assert(Has(hostAfterRestart, kReward, rewardOutbox));
    hostAfterRestart.erase(std::remove_if(hostAfterRestart.begin(), hostAfterRestart.end(),
        [&rewardOutbox](const Record& r) { return r.kind == kReward && SameChest(r, rewardOutbox); }),
        hostAfterRestart.end());
    assert(Save(hostJournal, world, hostAfterRestart));
    std::vector<Record> hostAfterAckRestart;
    assert(Load(hostJournal, world, &hostAfterAckRestart));
    assert(Has(hostAfterAckRestart, kRefund, refundOutbox));
    assert(!Has(hostAfterAckRestart, kReward, rewardOutbox));

    // A world copy with a different identity must not consume another world's recovery records.
    WorldId other{};
    other.bytes[0] = static_cast<uint8_t>(world.bytes[0] ^ 0xff);
    assert(!SameWorld(world, other));
    assert(!Load(hostJournal, other, &hostAfterRestart));
    assert(hostAfterRestart.empty());

    // Chest matching uses the same bounded coordinate tolerance as the network recovery keys.
    assert(SameChest(pendingKey, Record{kPendingKey, 42, 150, 128.5f, 255.5f, -1.0f}));
    assert(!SameChest(pendingKey, Record{kPendingKey, 43, 150, 128.0f, 256.0f, -1.0f}));

    Record invalid{kReward, 1, 150, 0.0f, 0.0f,
                   std::numeric_limits<float>::infinity()};
    hostAfterAckRestart.push_back(invalid);
    assert(!Save(hostJournal, world, hostAfterAckRestart));

    assert(EnsureWorldId(dir / "other-world.id", &other));
    assert(!SameWorld(world, other));
    fs::remove_all(dir);
}
