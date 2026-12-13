#include "trade_store.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <chrono>
#include <string>

#include "files.h"

namespace coop::trade {
namespace fs = std::filesystem;
namespace {
constexpr char kJournal[] = "trade.pending";

bool Valid(const Image& image) {
    const auto& name = image.guestFile;
    if (!name.empty()) {
        if (name.size() > 80 || name.size() < 5 || name.substr(name.size() - 4) != ".cin") return false;
        if (!std::all_of(name.begin(), name.end() - 4, [](unsigned char c) {
                return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
            }))
            return false;
        if (fs::u8path(name).filename().u8string() != name || name.find_first_of("/\\:") != name.npos ||
            name.find("..") != name.npos || name.find('\0') != name.npos)
            return false;
    }
    return image.bytes.size() <= kMaxImage && files::IsCompleteCinder(image.bytes.data(), image.bytes.size());
}

void Put(Bytes& out, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(value >> (8 * i)));
}
bool Read(std::istream& in, Image& image, bool version2) {
    if (version2) {
        unsigned char metadata[8];
        if (!in.read(reinterpret_cast<char*>(metadata), sizeof(metadata))) return false;
        for (int i = 0; i < 4; ++i) {
            image.peerId |= uint32_t(metadata[i]) << (8 * i);
            image.transactionId |= uint32_t(metadata[i + 4]) << (8 * i);
        }
    }
    unsigned char header[5];
    if (!in.read(reinterpret_cast<char*>(header), sizeof(header))) return false;
    uint32_t size = 0;
    for (int i = 0; i < 4; ++i) size |= uint32_t(header[i + 1]) << (8 * i);
    if (header[0] > 80 || !size || size > kMaxImage) return false;
    image.guestFile.resize(header[0]);
    image.bytes.resize(size);
    return in.read(image.guestFile.data(), header[0]) && in.read(reinterpret_cast<char*>(image.bytes.data()), size) &&
           Valid(image);
}

bool ReadJournal(const fs::path& journal, std::array<Image, 2>& images, bool* readable) {
    std::ifstream in(journal, std::ios::binary);
    if (!in) {
        if (readable) *readable = false;
        return false;
    }
    if (readable) *readable = true;
    char magic[4];
    if (!in.read(magic, 4)) return false;
    const bool version2 = std::memcmp(magic, "TRD2", 4) == 0;
    if (!version2 && std::memcmp(magic, "TRD1", 4) != 0) return false;
    if (!Read(in, images[0], version2) || !Read(in, images[1], version2) || in.peek() != EOF ||
        images[0].guestFile == images[1].guestFile)
        return false;
    if (version2) {
        if (images[0].transactionId == 0 || images[0].transactionId != images[1].transactionId ||
            images[0].peerId == images[1].peerId)
            return false;
        for (const Image& image : images) {
            if (image.peerId != 0 && image.guestFile.empty()) return false;
            if (image.peerId == 0 && !image.guestFile.empty()) return false;
        }
    }
    return true;
}
}  // namespace
bool CommitImages(const fs::path& guests, const std::array<Image, 2>& images) {
    std::error_code ec;
    if (guests.empty() || fs::exists(guests / kJournal, ec) || ec || !Valid(images[0]) || !Valid(images[1]) ||
        images[0].guestFile == images[1].guestFile)
        return false;
    const bool identified = images[0].transactionId != 0 || images[1].transactionId != 0;
    if (identified &&
        (images[0].transactionId == 0 || images[0].transactionId != images[1].transactionId ||
         images[0].peerId == images[1].peerId ||
         (images[0].peerId != 0 && images[0].guestFile.empty()) ||
         (images[1].peerId != 0 && images[1].guestFile.empty()) ||
         (images[0].peerId == 0 && !images[0].guestFile.empty()) ||
         (images[1].peerId == 0 && !images[1].guestFile.empty())))
        return false;
    Bytes data{'T', 'R', 'D', static_cast<uint8_t>(identified ? '2' : '1')};
    for (const Image& image : images) {
        if (identified) {
            Put(data, image.peerId);
            Put(data, image.transactionId);
        }
        data.push_back(static_cast<uint8_t>(image.guestFile.size()));
        Put(data, static_cast<uint32_t>(image.bytes.size()));
        data.insert(data.end(), image.guestFile.begin(), image.guestFile.end());
        data.insert(data.end(), image.bytes.begin(), image.bytes.end());
    }
    return files::WriteAtomic(guests / kJournal, data.data(), data.size());
}

bool InstallImages(const fs::path& guests) {
    if (guests.empty()) return false;
    const fs::path journal = guests / kJournal;
    std::error_code ec;
    if (!fs::exists(journal, ec)) return !ec;
    std::array<Image, 2> images;
    if (!ReadJournal(journal, images, nullptr)) return false;
    // Persist every guest save fence before installing either character image or removing the journal. If the
    // process crashes at any point after commit, a stale pre-trade upload is still rejected on the next join.
    for (const Image& image : images) {
        if (image.peerId == 0 || image.transactionId == 0) continue;
        const std::string guestKey = fs::u8path(image.guestFile).stem().u8string();
        if (guestKey.empty()) return false;
        const fs::path fence = guests / ("trade-fence-" + guestKey + ".bin");
        if (!files::WriteAtomic(fence, reinterpret_cast<const uint8_t*>(&image.transactionId),
                                sizeof(image.transactionId)))
            return false;
    }
    for (const Image& image : images) {
        const auto dest =
            image.guestFile.empty() ? guests.parent_path() / "Data.cin" : guests / fs::u8path(image.guestFile);
        if (image.guestFile.empty() &&
            !files::WriteAtomic(guests / "trade-host.checkpoint", image.bytes.data(), image.bytes.size()))
            return false;
        if (!files::WriteAtomic(dest, image.bytes.data(), image.bytes.size())) return false;
    }
    return fs::remove(journal, ec) && !ec;
}
bool QuarantineInvalidJournal(const fs::path& guests) {
    if (guests.empty()) return false;
    const fs::path journal = guests / kJournal;
    std::error_code ec;
    if (!fs::exists(journal, ec) || ec) return false;
    std::array<Image, 2> images;
    bool readable = false;
    if (ReadJournal(journal, images, &readable) || !readable) return false;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    // The host checkpoint is written while installing a committed journal. If that journal is corrupt,
    // restoring an older leftover checkpoint on the next load would overwrite the untouched save slot.
    // Quarantine the mirror first: if that fails, keep the journal in place and do not alter the save.
    const fs::path mirror = guests / "trade-host.checkpoint";
    ec.clear();
    if (fs::exists(mirror, ec)) {
        if (ec) return false;
        fs::path mirrorQuarantine = mirror;
        mirrorQuarantine += ".corrupt-" + std::to_string(stamp);
        fs::rename(mirror, mirrorQuarantine, ec);
        if (ec) return false;
    }

    fs::path quarantine = journal;
    quarantine += ".corrupt-" + std::to_string(stamp);
    ec.clear();
    fs::rename(journal, quarantine, ec);
    return !ec;
}

bool RestoreHostImage(const fs::path& guests) {
    const auto mirror = guests / "trade-host.checkpoint";
    std::error_code ec;
    if (!fs::exists(mirror, ec)) return !ec;
    auto length = fs::file_size(mirror, ec);
    if (ec || length > kMaxImage) return false;
    std::ifstream in(mirror, std::ios::binary);
    Bytes bytes(static_cast<size_t>(length));
    if (!in.read(reinterpret_cast<char*>(bytes.data()), length) || !files::IsCompleteCinder(bytes.data(), bytes.size()))
        return false;
    in.close();
    if (!files::WriteAtomic(guests.parent_path() / "Data.cin", bytes.data(), bytes.size())) return false;
    return fs::remove(mirror, ec) && !ec;
}

}  // namespace coop::trade
