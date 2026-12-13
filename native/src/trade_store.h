#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace coop::trade {
using Bytes = std::vector<uint8_t>;
constexpr size_t kMaxImage = 3 * 1024 * 1024;
struct Image {
    // Empty for the host. Guest filenames are chosen locally by character.cpp.
    std::string guestFile;
    Bytes bytes;
    // Populated for live transactions. The journal uses these IDs to persist save fences before
    // installing either image, closing the crash window between commit and fence creation.
    uint32_t peerId = 0;
    uint32_t transactionId = 0;
};

bool CommitImages(const std::filesystem::path& guests, const std::array<Image, 2>& images);
bool RestoreHostImage(const std::filesystem::path& guests);
bool InstallImages(const std::filesystem::path& guests);
// Quarantines a readable but invalid journal; false means there was no safe quarantine to perform.
bool QuarantineInvalidJournal(const std::filesystem::path& guests);
}  // namespace coop::trade
