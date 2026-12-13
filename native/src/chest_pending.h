#pragma once

#include <cstddef>

namespace coop::chests {

// A guest must retain every pending chest identity until its matching refusal or reward is acknowledged.
constexpr std::size_t kMaxPendingKeys = 64;

constexpr bool CanQueuePendingKey(std::size_t pendingCount) noexcept {
    return pendingCount < kMaxPendingKeys;
}

}  // namespace coop::chests
