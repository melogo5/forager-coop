#include <cassert>

#include "../../native/src/chest_pending.h"

using coop::chests::CanQueuePendingKey;
using coop::chests::kMaxPendingKeys;

static_assert(kMaxPendingKeys == 64);
static_assert(CanQueuePendingKey(0));
static_assert(CanQueuePendingKey(kMaxPendingKeys - 1));
static_assert(!CanQueuePendingKey(kMaxPendingKeys));
static_assert(!CanQueuePendingKey(kMaxPendingKeys + 1));

int main() {
    assert(CanQueuePendingKey(0));
    assert(CanQueuePendingKey(kMaxPendingKeys - 1));
    assert(!CanQueuePendingKey(kMaxPendingKeys));
    assert(!CanQueuePendingKey(kMaxPendingKeys + 1));
}
