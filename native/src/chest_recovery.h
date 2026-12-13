#pragma once

// Durable chest recovery records. The world id lives beside the host save (not in the
// streamed world snapshot); guest records live outside temporary saveData99.
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "files.h"

namespace coop::chests::recovery {

namespace fs = std::filesystem;

struct WorldId {
    std::array<uint8_t, 16> bytes{};
};

enum Kind : uint8_t {
    kPendingKey = 1,
    kRefund = 2,
    kReward = 3,
    kRewardReceipt = 4,
    kRefundReceipt = 5,
};

struct Record {
    uint8_t kind = 0;
    int32_t hostId = -1;
    int32_t object = 0;
    float x = 0;
    float y = 0;
    float item = -1;
};

constexpr size_t kHeaderSize = 24;
constexpr size_t kRecordSize = 21;
constexpr uint32_t kMaxRecords = 8192;

inline bool SameWorld(const WorldId& a, const WorldId& b) noexcept {
    return a.bytes == b.bytes;
}

inline bool IsValidWorldId(const WorldId& id) noexcept {
    for (uint8_t byte : id.bytes) if (byte != 0) return true;
    return false;
}

inline std::string WorldIdText(const WorldId& id) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(32);
    for (uint8_t byte : id.bytes) {
        result.push_back(digits[byte >> 4]);
        result.push_back(digits[byte & 15]);
    }
    return result;
}

inline bool ValidRecord(const Record& record) noexcept {
    if (record.kind < kPendingKey || record.kind > kRefundReceipt ||
        !std::isfinite(record.x) || !std::isfinite(record.y)) return false;
    if (record.kind == kReward && (!std::isfinite(record.item) ||
        !(record.item == -1.0f || (record.item >= 0.0f && std::floor(record.item) == record.item)))) return false;
    return record.hostId >= -1 && record.object >= 150 && record.object <= 153;
}

inline bool SameChest(const Record& a, const Record& b) noexcept {
    return a.hostId == b.hostId && a.object == b.object &&
           std::abs(a.x - b.x) <= 1.0f && std::abs(a.y - b.y) <= 1.0f;
}

inline void Put32(std::vector<uint8_t>& out, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(value >> (i * 8)));
}

inline uint32_t Get32(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

inline bool EnsureWorldId(const fs::path& path, WorldId* out) {
    if (path.empty() || out == nullptr) return false;
    std::error_code error;
    const bool exists = fs::exists(path, error);
    if (error) return false;
    if (exists) {
        std::ifstream in(path, std::ios::binary);
        char magic[4]{};
        WorldId id{};
        if (!in.read(magic, sizeof(magic)) || std::memcmp(magic, "CHID", 4) != 0 ||
            !in.read(reinterpret_cast<char*>(id.bytes.data()), id.bytes.size()) ||
            in.peek() != std::char_traits<char>::eof() || !IsValidWorldId(id)) return false;
        *out = id;
        return true;
    }

    WorldId id{};
    try {
        std::random_device random;
        for (uint8_t& byte : id.bytes) byte = static_cast<uint8_t>(random());
    } catch (...) {
        return false;
    }
    // Mark this as a version-4-style UUID and ensure it is not all zero.
    id.bytes[6] = static_cast<uint8_t>((id.bytes[6] & 0x0f) | 0x40);
    id.bytes[8] = static_cast<uint8_t>((id.bytes[8] & 0x3f) | 0x80);
    std::vector<uint8_t> data{'C', 'H', 'I', 'D'};
    data.insert(data.end(), id.bytes.begin(), id.bytes.end());
    if (!files::WriteAtomic(path, data.data(), data.size())) return false;
    *out = id;
    return true;
}

inline bool Save(const fs::path& path, const WorldId& world, const std::vector<Record>& records) {
    if (path.empty() || !IsValidWorldId(world) || records.size() > kMaxRecords) return false;
    std::vector<uint8_t> data{'C', 'H', 'S', '1'};
    data.insert(data.end(), world.bytes.begin(), world.bytes.end());
    Put32(data, static_cast<uint32_t>(records.size()));
    for (const Record& record : records) {
        if (!ValidRecord(record)) return false;
        data.push_back(record.kind);
        Put32(data, static_cast<uint32_t>(record.hostId));
        Put32(data, static_cast<uint32_t>(record.object));
        uint32_t bits = 0;
        std::memcpy(&bits, &record.x, sizeof(bits)); Put32(data, bits);
        std::memcpy(&bits, &record.y, sizeof(bits)); Put32(data, bits);
        std::memcpy(&bits, &record.item, sizeof(bits)); Put32(data, bits);
    }
    return files::WriteAtomic(path, data.data(), data.size());
}

inline bool Load(const fs::path& path, const WorldId& world, std::vector<Record>* records) {
    if (path.empty() || records == nullptr || !IsValidWorldId(world)) return false;
    records->clear();
    std::error_code error;
    const bool exists = fs::exists(path, error);
    if (error) return false;
    if (!exists) return true;
    const uintmax_t size = fs::file_size(path, error);
    if (error || size < kHeaderSize || size > kHeaderSize + kRecordSize * kMaxRecords) return false;
    std::ifstream in(path, std::ios::binary);
    std::vector<uint8_t> data(static_cast<size_t>(size));
    if (!in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()))) return false;
    if (std::memcmp(data.data(), "CHS1", 4) != 0 ||
        std::memcmp(data.data() + 4, world.bytes.data(), world.bytes.size()) != 0) return false;
    const uint32_t count = Get32(data.data() + 20);
    if (count > kMaxRecords || data.size() != kHeaderSize + static_cast<size_t>(count) * kRecordSize) return false;
    std::vector<Record> loaded;
    loaded.reserve(count);
    size_t at = kHeaderSize;
    for (uint32_t i = 0; i < count; ++i) {
        Record record{};
        record.kind = data[at++];
        record.hostId = static_cast<int32_t>(Get32(data.data() + at)); at += 4;
        record.object = static_cast<int32_t>(Get32(data.data() + at)); at += 4;
        uint32_t bits = Get32(data.data() + at); at += 4; std::memcpy(&record.x, &bits, sizeof(bits));
        bits = Get32(data.data() + at); at += 4; std::memcpy(&record.y, &bits, sizeof(bits));
        bits = Get32(data.data() + at); at += 4; std::memcpy(&record.item, &bits, sizeof(bits));
        if (!ValidRecord(record)) return false;
        loaded.push_back(record);
    }
    *records = std::move(loaded);
    return true;
}

}  // namespace coop::chests::recovery
