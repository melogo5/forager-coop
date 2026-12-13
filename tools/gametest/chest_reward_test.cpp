#include <cassert>

#include "../../native/src/chest_reward.h"

using coop::chests::RewardReceiptKey;
using coop::chests::RewardReceiptLedger;

int main() {
    RewardReceiptLedger receipts;
    const RewardReceiptKey chest{42, 150, 128.0f, 256.0f};
    const RewardReceiptKey duplicate{42, 150, 128.5f, 255.5f};

    assert(!receipts.Contains(chest));
    receipts.MarkApplied(chest);
    assert(receipts.Contains(chest));
    assert(receipts.Contains(duplicate));  // same tolerance as chest identity matching
    receipts.MarkApplied(duplicate);      // replay does not add another receipt

    assert(!receipts.Contains({43, 150, 128.0f, 256.0f}));
    assert(!receipts.Contains({42, 151, 128.0f, 256.0f}));
    assert(!receipts.Contains({42, 150, 130.0f, 256.0f}));

    receipts.Clear();
    assert(!receipts.Contains(chest));
}
