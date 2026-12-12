#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace coop::chests {

struct RewardReceiptKey {
    int32_t hostId;
    int32_t object;
    float x;
    float y;
};

inline bool SameRewardReceipt(const RewardReceiptKey& a, const RewardReceiptKey& b) noexcept {
    return a.hostId == b.hostId && a.object == b.object && std::abs(a.x - b.x) <= 1.0f &&
           std::abs(a.y - b.y) <= 1.0f;
}

// A reward acknowledgement can be lost. Keep receipts through place changes so replaying the same reward
// acknowledges it again without creating another pickup.
class RewardReceiptLedger {
public:
    bool Contains(const RewardReceiptKey& key) const noexcept {
        return std::any_of(applied_.begin(), applied_.end(),
                           [&key](const RewardReceiptKey& old) { return SameRewardReceipt(old, key); });
    }

    void MarkApplied(const RewardReceiptKey& key) {
        if (!Contains(key)) applied_.push_back(key);
    }

    void Clear() noexcept { applied_.clear(); }

    const std::vector<RewardReceiptKey>& Entries() const noexcept { return applied_; }

    void RemoveApplied(const RewardReceiptKey& key) noexcept {
        applied_.erase(std::remove_if(applied_.begin(), applied_.end(),
                                       [&key](const RewardReceiptKey& old) { return SameRewardReceipt(old, key); }),
                       applied_.end());
    }

private:
    std::vector<RewardReceiptKey> applied_;
};

}  // namespace coop::chests
