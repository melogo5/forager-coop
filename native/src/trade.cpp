#include "trade.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <fstream>
#include <map>
#include <thread>

#include "character.h"
#include "files.h"
#include "gui.h"
#include "interiors.h"
#include "log.h"
#include "session.h"
#include "skilltab.h"
#include "stations.h"
#include "trade_bag.h"
#include "trade_capture.h"
#include "trade_input.h"
#include "voidzone.h"
#include "world.h"

namespace coop::trade {
namespace {
using Peer = net::PeerId;
using Clock = std::chrono::steady_clock;
namespace fs = std::filesystem;
constexpr uint8_t kRequest = 115, kView = 116, kPrepared = 117, kDecision = 118, kInstalledAck = 123, kTradePending = 126;
enum Action : uint8_t { OfferItem, Confirm, Cancel, Installed, GiftItem };
enum Status : uint8_t { Invited, Review, Prepare, Aborted, Busy, Completed, PartnerReady };

struct Request {
    uint32_t id;
    Action action;
    Peer other;
    uint16_t reserved = 0;
    Offer offer;
    Request() = default;
    Request(uint32_t tx, Action command, Peer target, Offer value)
        : id(tx), action(command), other(target), offer(value) {}
};
struct View {
    uint32_t id;
    Status status;
    Peer partner;
    uint16_t reserved = 0;
    Offer give, receive;
    View() = default;
    View(uint32_t tx, Status s, Peer target, Offer a, Offer b)
        : id(tx), status(s), partner(target), give(a), receive(b) {}
};
struct Decision {
    uint32_t id;
    uint32_t commit;
};
static_assert(sizeof(Request) == 60 && sizeof(View) == 112);

struct Pair {
    uint32_t id = 0;
    Peer peer[2]{};
    Offer offer[2]{};
    bool ready[2]{};
    bool reviewing = false;
    Clock::time_point expires;
    int Side(Peer who) const { return who == peer[0] ? 0 : who == peer[1] ? 1 : -1; }
};
Pair pair;
struct HostBarrier {
    bool active = false;
    bool committed = false;
    bool localExchanged = false;
    bool localExchangeFailed = false;
    uint32_t id = 0;
    int local = -1;
    std::array<Image, 2> images{};
    Clock::time_point deadline{};
};
struct GuestBarrierState {
    bool active = false;
    View view{};
    Bytes image;
    Clock::time_point deadline{};
};
HostBarrier hostBarrier;
Clock::time_point barrierCooldownUntil{};
GuestBarrierState guestBarrier;
uint32_t serial = GetTickCount() ^ (GetCurrentProcessId() * 0x9E3779B9u);
std::map<Peer, uint32_t> saveFence;
std::map<Peer, uint32_t> installedTransactions;
std::map<Peer, Decision> pendingDecisions;
unsigned guestInstalledSteps = 0, decisionRetrySteps = 0;
uint32_t guestInstalledPending = 0;
Peer guestInstalledPartner = 0;
bool abandonPending = false, waitRelease = false;
bool giftMode = false, dragging = false;
bool open = false, submitted = false, confirmed = false;
View view{};
int whichPeer = 0, whichStack = 0, quantity = 0, focus = 0;
Offer draft{};
Peer selected = 0;
std::string status, partnerName;
bool Host() { return session::CurrentRole() == session::Role::kHost; }
fs::path Guests() { return fs::path(character::WorldNoteFile("trade.pending")).parent_path(); }

std::string GuestKey(Peer peer) {
    // The host has its own save identity. An unintroduced guest has no reserved character filename yet, so use
    // its unique transport id instead of the shared "guest" fallback returned by HostGuestName().
    if (peer == net::kHostPeer) return "host";
    if (!character::Introduced(peer)) return "peer-" + std::to_string(peer);
    // Once introduced, the character filename is stable across peer-id changes and host restarts.
    const fs::path file(character::GuestDataFile(character::HostGuestName(peer), ".cin"));
    const std::string key = file.stem().u8string();
    return key.empty() ? "peer-" + std::to_string(peer) : key;
}
fs::path FencePath(Peer peer) { return Guests() / ("trade-fence-" + GuestKey(peer) + ".bin"); }
fs::path ReceiptPath(Peer peer) { return Guests() / ("trade-installed-" + GuestKey(peer) + ".bin"); }
fs::path DecisionPath(Peer peer) { return Guests() / ("trade-decision-" + GuestKey(peer) + ".bin"); }

bool ReadTransaction(const fs::path& path, uint32_t* id) {
    std::ifstream in(path, std::ios::binary);
    uint32_t value = 0;
    if (!in.read(reinterpret_cast<char*>(&value), sizeof(value)) || in.peek() != EOF) return false;
    if (id) *id = value;
    return true;
}
bool WriteTransaction(const fs::path& path, uint32_t id) {
    return !path.empty() && files::WriteAtomic(path, reinterpret_cast<const uint8_t*>(&id), sizeof(id));
}
void RemoveTransaction(const fs::path& path) {
    std::error_code ec;
    fs::remove(path, ec);
}
fs::path GuestPendingPath() {
    wchar_t local[MAX_PATH] = {};
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
    return length > 0 && length < MAX_PATH ? fs::path(local) / L"Forager" / L"coop_trade_ack.pending" : fs::path();
}
bool StoreGuestPending(uint32_t id) { return WriteTransaction(GuestPendingPath(), id); }
uint32_t LoadGuestPending() {
    uint32_t id = 0;
    return ReadTransaction(GuestPendingPath(), &id) ? id : 0;
}
void ClearGuestPending() { RemoveTransaction(GuestPendingPath()); }

bool InventoryOpen(yyc::CInstance* p) {
    yyc::RValue name = yyc::String("uiInventory"), result{};
    bool ok = yyc::CallBuiltin("asset_get_index", p, 1, &name, &result);
    double object = ok && yyc::IsNumber(result) ? yyc::ToReal(result) : -1;
    yyc::Free(&name);
    yyc::Free(&result);
    return object >= 0 && gui::Call("instance_exists", {object}) != 0;
}
bool Here(yyc::CInstance* p) {
    return yyc::GetBuiltinReal(p, yyc::va::YYVar_room) == yyc::kRoomGame && !interiors::IsInside() &&
           !voidzone::InVoid(p) && !skilltab::IsOpen() && (!session::GameMenuOpen(p) || InventoryOpen(p));
}
bool Present(Peer peer) {
    auto roster = session::TradePartners();
    return std::any_of(roster.begin(), roster.end(), [peer](const auto& row) { return row.first == peer; });
}
bool Same(const Offer& a, const Offer& b) {
    return a.stack.slot == b.stack.slot && a.stack.item == b.stack.item && a.stack.count == b.stack.count &&
           a.stack.SameAttributes(b.stack) && a.amount == b.amount;
}

void ClearView(std::string message) {
    view = {};
    submitted = confirmed = false;
    status = std::move(message);
}
void Show(const View& next, yyc::CInstance* p) {
    if (next.status == Busy) {
        abandonPending = false;
        if (!view.id) ClearView("partner busy");
        return;
    }
    if (next.status == PartnerReady) {
        if (view.id == next.id && view.status == Review && !confirmed) status = "partner ready - review";
        return;
    }
    if (next.status == Aborted || next.status == Completed) {
        if (next.id == view.id) ClearView(next.status == Completed ? "completed" : "cancelled");
        return;
    }
    if ((!view.id && next.status != Invited && next.status != Review) || (view.id && next.id != view.id))
        return;
    if (!view.id && !open && p) stations::Say(p, "trade request - f3");
    if (next.status == Review) {
        giftMode = EmptyOffer(next.give) || EmptyOffer(next.receive);
        submitted = true;
    }
    view = next;
    selected = next.partner;
    if (next.status == Invited) status = submitted ? "waiting for partner" : "choose an offer";
    if (next.status == Review) status = confirmed ? "ready - waiting" : "review both offers";
}
void Notify(int side, Status state, yyc::CInstance* p) {
    const View msg{pair.id, state, pair.peer[1 - side], pair.offer[side], pair.offer[1 - side]};
    if (pair.peer[side] == 0)
        Show(msg, p);
    else
        net::SendTo(pair.peer[side], kView, &msg, sizeof(msg));
}
void Finish(Status state, yyc::CInstance* p) {
    if (!pair.id) return;
    if (state == Aborted && hostBarrier.active && !hostBarrier.committed)
        barrierCooldownUntil = Clock::now() + std::chrono::seconds(5);
    Notify(0, state, p);
    Notify(1, state, p);
    pair = {};
    hostBarrier = {};
}

void TryFinishHostCommit(yyc::CInstance* p) {
    if (!hostBarrier.active || !hostBarrier.committed || !pair.id) return;
    const auto dir = Guests();
    for (const Peer peer : pair.peer) {
        if (!peer) continue;
        saveFence[peer] = hostBarrier.id;
        if (!WriteTransaction(FencePath(peer), hostBarrier.id)) {
            status = "committed - saving recovery fence";
            Log("trade: could not persist save fence for peer %u", peer);
            return;
        }
    }
    if (!Recover()) {
        status = "committed - recovering save files";
        return;
    }
    bool reloadHost = false;
    if (hostBarrier.local >= 0 && !hostBarrier.localExchanged && !hostBarrier.localExchangeFailed) {
        if (!Exchange(p, pair.offer[hostBarrier.local], pair.offer[1 - hostBarrier.local])) {
            // Both committed save images and the peer fences are already durable. Queue the guest decisions first;
            // the host's normal farewell then follows them on each ordered connection before it leaves the world.
            Log("trade: committed images installed but host inventory could not be updated; queueing guest commits and reloading host");
            hostBarrier.localExchangeFailed = true;
            reloadHost = true;
        } else {
            TrackHostSaves(dir);
            hostBarrier.localExchanged = true;
        }
    }

    const Decision decision{hostBarrier.id, 1};
    bool awaitingAck = false;
    for (const Peer peer : pair.peer) {
        if (!peer) continue;
        // Delivery into a socket queue is not proof the guest processed the commit. Persist and retry until
        // the guest confirms Installed, including after the guest crashes or the host restarts.
        pendingDecisions[peer] = decision;
        if (!WriteTransaction(DecisionPath(peer), decision.id)) {
            Log("trade: could not persist commit decision for peer %u", peer);
            awaitingAck = true;
            continue;
        }
        net::SendTo(peer, kDecision, &decision, sizeof(decision));
        awaitingAck = true;
    }
    Log("trade: transaction %u committed%s", hostBarrier.id,
        awaitingAck ? " - waiting for every guest's installed acknowledgement" : "");
    hostBarrier = {};
    pair = {};
    ClearView(awaitingAck ? "committed - waiting for guest acknowledgement" : "completed");
    if (reloadHost) session::HostReloadAfterTrade(p);
}

void CommitHostBarrier(yyc::CInstance* p) {
    if (!hostBarrier.active || hostBarrier.committed || !pair.id ||
        hostBarrier.images[0].bytes.empty() || hostBarrier.images[1].bytes.empty()) return;
    const auto dir = Guests();
    for (int side = 0; side < 2; ++side) {
        hostBarrier.images[side].peerId = pair.peer[side];
        hostBarrier.images[side].transactionId = pair.id;
    }
    if (!CommitImages(dir, hostBarrier.images)) {
        Log("trade: transaction %u could not write its durable journal", pair.id);
        Finish(Aborted, p);
        return;
    }
    hostBarrier.committed = true;
    for (const Peer peer : pair.peer) if (peer) saveFence[peer] = pair.id;
    // Installation and local inventory updates are retried from Tick if the filesystem is temporarily busy.
    TryFinishHostCommit(p);
}

void StartHostBarrier(yyc::CInstance* p) {
    hostBarrier = {};
    hostBarrier.active = true;
    hostBarrier.id = pair.id;
    hostBarrier.local = pair.Side(net::kHostPeer);
    hostBarrier.deadline = Clock::now() + std::chrono::seconds(7);
    bool ok = true;
    for (int side = 0; side < 2; ++side) {
        const Peer peer = pair.peer[side];
        if (peer) {
            const auto path = character::GuestDataFile(character::HostGuestName(peer), ".cin");
            hostBarrier.images[side].guestFile = fs::path(path).filename().u8string();
            if (hostBarrier.images[side].guestFile.empty() || !Present(peer)) ok = false;
        }
        const View prepare{pair.id, Prepare, pair.peer[1 - side], pair.offer[side], pair.offer[1 - side]};
        if (!peer) {
            Show(prepare, p);
        } else if (!net::SendTo(peer, kView, &prepare, sizeof(prepare))) {
            ok = false;
        }
    }
    if (hostBarrier.local >= 0) {
        if (!open || !confirmed || !Here(p)) ok = false;
        if (ok) hostBarrier.images[hostBarrier.local].bytes =
                    Checkpoint(p, pair.offer[hostBarrier.local], pair.offer[1 - hostBarrier.local]);
        if (hostBarrier.images[hostBarrier.local].bytes.empty()) ok = false;
    }
    if (!ok) {
        Finish(Aborted, p);
        return;
    }
    CommitHostBarrier(p);
}
void OnRequest(Peer from, const Request& r, yyc::CInstance* p) {
    if (r.action == Installed) {
        const auto completed = installedTransactions.find(from);
        uint32_t receipt = 0;
        if ((completed != installedTransactions.end() && completed->second == r.id) ||
            (ReadTransaction(ReceiptPath(from), &receipt) && receipt == r.id)) {
            installedTransactions[from] = r.id;
            pendingDecisions.erase(from);
            RemoveTransaction(DecisionPath(from));
            RemoveTransaction(FencePath(from));
            saveFence.erase(from);
            if (pendingDecisions.empty()) status = "completed";
            net::SendTo(from, kInstalledAck, &r.id, sizeof(r.id));
            return;
        }
        uint32_t persistedFence = 0;
        const auto fence = saveFence.find(from);
        const bool fenced = (fence != saveFence.end() && fence->second == r.id) ||
                            (ReadTransaction(FencePath(from), &persistedFence) && persistedFence == r.id);
        if (fenced && Recover() && WriteTransaction(ReceiptPath(from), r.id)) {
            saveFence.erase(from);
            RemoveTransaction(FencePath(from));
            pendingDecisions.erase(from);
            RemoveTransaction(DecisionPath(from));
            installedTransactions[from] = r.id;
            if (pendingDecisions.empty()) status = "completed";
            net::SendTo(from, kInstalledAck, &r.id, sizeof(r.id));
        }
        return;
    }
    if (from && !Present(from)) {
        if ((r.action == OfferItem || r.action == GiftItem) && !r.id) {
            View busy{0, Busy, r.other, {}, {}};
            net::SendTo(from, kView, &busy, sizeof(busy));
        }
        return;
    }
    if ((r.action == OfferItem || r.action == GiftItem) && !r.id) {
        if (r.other == from || !ValidOffer(r.offer)) return;
        if (pair.id || Clock::now() < barrierCooldownUntil || saveFence.count(from) || saveFence.count(r.other) ||
            (r.other && !Present(r.other)) || !Recover()) {
            View msg{0, Busy, r.other, {}, {}};
            if (from)
                net::SendTo(from, kView, &msg, sizeof(msg));
            else
                Show(msg, p);
            return;
        }
        pair.id = ++serial;
        if (!pair.id) pair.id = ++serial;
        pair.peer[0] = from;
        pair.peer[1] = r.other;
        pair.offer[0] = r.offer;
        pair.expires = Clock::now() + std::chrono::seconds(90);
        pair.reviewing = r.action == GiftItem;
        const auto state = pair.reviewing ? Review : Invited;
        Notify(0, state, p);
        Notify(1, state, p);
        return;
    }
    const int side = pair.Side(from);
    if (!pair.id || side < 0 || r.id != pair.id || r.other != pair.peer[1 - side]) return;
    if (r.action == Cancel) {
        Finish(Aborted, p);
        return;
    }
    if (r.action == OfferItem && !pair.reviewing && side == 1 && !ValidOffer(pair.offer[1]) &&
        ValidOffer(r.offer)) {
        pair.offer[1] = r.offer;
        pair.reviewing = true;
        Notify(0, Review, p);
        Notify(1, Review, p);
    }
    if (r.action == Confirm && pair.reviewing && Same(r.offer, pair.offer[side])) {
        pair.ready[side] = true;
        if (pair.ready[0] && pair.ready[1])
            StartHostBarrier(p);
        else
            Notify(1 - side, PartnerReady, p);
    }
}
void Send(const Request& request, yyc::CInstance* p) {
    if (Host())
        OnRequest(0, request, p);
    else if (!net::SendTo(0, kRequest, &request, sizeof(request)))
        ClearView("connection lost");
}

void ClosePhone(yyc::CInstance* player) {
    if (submitted && !view.id) abandonPending = true;
    if (view.id) Send({view.id, Cancel, view.partner, {}}, player);
    open = false;
    dragging = false;
    waitRelease = true;
    ClearView({});
}

void GuestBarrier(const View& next, yyc::CInstance* p) {
    if (guestBarrier.active || guestInstalledPending != 0) return;
    const bool agreed = open && confirmed && view.status == Review && view.id == next.id &&
                        view.partner == next.partner && Same(view.give, next.give) &&
                        Same(view.receive, next.receive);
    Bytes image;
    if (agreed && Here(p)) image = Checkpoint(p, view.give, view.receive);
    Bytes payload(sizeof(next.id));
    memcpy(payload.data(), &next.id, sizeof(next.id));
    payload.insert(payload.end(), image.begin(), image.end());
    if (!net::SendTo(0, kPrepared, payload.data(), payload.size())) {
        session::RejoinAfterTrade(p);
        return;
    }
    if (image.empty()) return;  // the host receives a zero-length vote and aborts immediately
    guestBarrier.active = true;
    guestBarrier.view = next;
    guestBarrier.image = std::move(image);
    guestBarrier.deadline = Clock::now() + std::chrono::seconds(20);
}

void ApplyGuestDecision(const Decision& decision, yyc::CInstance* p) {
    if (!guestBarrier.active || guestBarrier.view.id != decision.id) return;
    if (!decision.commit) {
        guestBarrier = {};
        ClearView("cancelled");
        return;
    }
    const View agreed = guestBarrier.view;
    const Bytes image = guestBarrier.image;
    guestBarrier.active = false;
    if (image.empty() || !Exchange(p, agreed.give, agreed.receive) ||
        !files::WriteAtomic(fs::path(world::GuestSlotPath()) / "Data.cin", image.data(), image.size())) {
        session::RejoinAfterTrade(p);
        return;
    }
    CaptureGuestSaves(image);
    guestInstalledPending = decision.id;
    guestInstalledPartner = agreed.partner;
    guestInstalledSteps = 0;
    if (!StoreGuestPending(decision.id))
        Log("trade: could not persist the guest's pending installed acknowledgement");
    status = "finalizing - waiting for host";
    const Request installed{decision.id, Installed, agreed.partner, {}};
    net::SendTo(0, kRequest, &installed, sizeof(installed));
}

gui::Rect SendButton() {
    double w = gui::GuiWidth(), h = gui::GuiHeight();
    double s = (std::min)(w / 640.0, h / 360.0);
    return {w - 150 * s, h - 45 * s, w - 12 * s, h - 12 * s};
}
struct Layout {
    double scale, x, y;
    gui::Rect Box(double l, double t, double r, double b) const {
        return {x + l * scale, y + t * scale, x + r * scale, y + b * scale};
    }
};
Layout Phone() {
    double w = gui::GuiWidth(), h = gui::GuiHeight();
    double s = (std::min)(w / 326.0, h / 324.0);
    return {s, (w - 296 * s) / 2, (h - 300 * s) / 2};
}
int Wrap(int i, int n) { return n ? (i % n + n) % n : 0; }
std::string Item(const Offer& o) {
    return ValidOffer(o) ? "#" + std::to_string(o.stack.item) + "  x " + std::to_string(o.amount) : "-";
}
}  // namespace

bool Open() { return open; }
bool Recover() {
    const auto dir = Guests();
    return dir.empty() || InstallImages(dir);
}
bool BeforeLoad() {
    const auto dir = Guests();
    if (dir.empty()) return true;
    if (!InstallImages(dir)) {
        if (!QuarantineInvalidJournal(dir)) {
            Log("trade: a pending trade could not be recovered; refusing to load the save slot");
            std::thread([] {
                MessageBoxW(nullptr,
                            L"Forager co-op could not safely recover the pending trade. The save was not loaded "
                            L"or changed. Check the free disk space and save-folder permissions, then retry. "
                            L"The trade journal was kept for recovery.",
                            L"Forager co-op - trade recovery failed",
                            MB_OK | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND);
            }).detach();
            return false;
        }
        Log("trade: invalid trade journal quarantined; loading the untouched save slot");
        std::thread([] {
            MessageBoxW(nullptr,
                        L"Forager co-op found an invalid interrupted-trade journal. The journal and its stale "
                        L"checkpoint were moved to .corrupt files. The untouched save slot will be loaded; "
                        L"the incomplete trade was not applied.",
                        L"Forager co-op - trade recovery", MB_OK | MB_ICONWARNING | MB_TOPMOST | MB_SETFOREGROUND);
        }).detach();
        TrackHostSaves({});
        return true;
    }
    if (!RestoreHostImage(dir)) {
        Log("trade: host save checkpoint could not be restored; refusing to load the save slot");
        std::thread([] {
            MessageBoxW(nullptr,
                        L"Forager co-op could not restore the host save checkpoint. The save was not loaded or "
                        L"changed. Check the free disk space and save-folder permissions, then retry.",
                        L"Forager co-op - trade recovery failed",
                        MB_OK | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND);
        }).detach();
        return false;
    }
    TrackHostSaves({});
    return true;
}
bool AcceptCharacterSave(Peer peer) {
    // Installing a committed journal also materializes its peer save fences. Do this before deciding whether
    // the incoming upload is safe; otherwise an upload arriving in the commit-to-fence window could overwrite it.
    if (!Recover()) return false;
    const fs::path fencePath = FencePath(peer);
    const fs::path receiptPath = ReceiptPath(peer);
    std::error_code ec;
    const bool fenceExists = fs::exists(fencePath, ec);
    if (ec) return false;
    const bool receiptExists = fs::exists(receiptPath, ec);
    if (ec) return false;

    uint32_t persistedFence = 0, receipt = 0;
    const auto memory = saveFence.find(peer);
    const bool memoryFence = memory != saveFence.end();
    const bool diskFence = ReadTransaction(fencePath, &persistedFence);
    const bool hasReceipt = ReadTransaction(receiptPath, &receipt);
    // Corrupt transaction metadata is not equivalent to a missing file. Fail closed rather than allow an
    // unverified older guest upload to replace a committed character.
    if ((fenceExists && !diskFence) || (receiptExists && !hasReceipt)) {
        Log("trade: invalid save-fence metadata for peer %u - rejecting character upload", peer);
        return false;
    }
    const bool receiptMatchesMemory = memoryFence && hasReceipt && receipt == memory->second;
    const bool receiptMatchesDisk = diskFence && hasReceipt && receipt == persistedFence;
    if ((memoryFence || diskFence) && !(receiptMatchesMemory || receiptMatchesDisk)) return false;
    return true;
}
void PeerJoined(Peer peer) {
    uint32_t decisionId = 0;
    if (!ReadTransaction(DecisionPath(peer), &decisionId))
        ReadTransaction(FencePath(peer), &decisionId);  // the durable fence is enough to recover the decision
    if (decisionId != 0) {
        Decision decision{decisionId, 1};
        pendingDecisions[peer] = decision;
        net::SendTo(peer, kDecision, &decision, sizeof(decision));
        net::SendTo(peer, kTradePending, &decisionId, sizeof(decisionId));
        Log("trade: replaying committed transaction %u to returning peer %u", decisionId, peer);
    }
}

void PeerLeft(Peer peer) {
    if (Host() && pair.id && pair.Side(peer) >= 0 && !hostBarrier.committed) Finish(Aborted, nullptr);
    if (view.id && (view.partner == peer || (!Host() && !peer)) && guestInstalledPending == 0)
        ClearView("partner disconnected");
}
void Reset() {
    pair = {};
    hostBarrier = {};
    guestBarrier = {};
    installedTransactions.clear();
    pendingDecisions.clear();
    saveFence.clear();
    guestInstalledPending = Host() ? 0 : LoadGuestPending();
    guestInstalledPartner = 0;
    guestInstalledSteps = decisionRetrySteps = 0;
    barrierCooldownUntil = {};
    ReleaseScratch();
    ResetCapture();
    ClearView({});
    giftMode = dragging = false;
    open = abandonPending = waitRelease = false;
    input::Capture(false);
}
bool Handle(const net::Message& m, yyc::CInstance* p) {
    if (m.type < kRequest || (m.type > kDecision && m.type != kInstalledAck && m.type != kTradePending)) return false;
    if (m.type == kTradePending && !Host() && !m.from && m.payload.size() == sizeof(uint32_t)) {
        uint32_t id = 0;
        memcpy(&id, m.payload.data(), sizeof(id));
        if (id != 0) {
            // A pending-commit replay can race a delayed decision frame. If this process is still holding
            // the matching prepare checkpoint, apply that committed image before acknowledging installation.
            // Otherwise this is an idempotent replay after the save was already installed or after a fresh join.
            if (guestBarrier.active && guestBarrier.view.id == id) {
                ApplyGuestDecision(Decision{id, 1}, p);
            } else {
                guestInstalledPending = id;
                guestInstalledPartner = 0;
                guestInstalledSteps = 0;
                StoreGuestPending(id);
                const Request installed{id, Installed, 0, {}};
                net::SendTo(0, kRequest, &installed, sizeof(installed));
            }
        }
    } else if (m.type == kRequest && Host() && m.from && m.payload.size() == sizeof(Request)) {
        Request r;
        memcpy(&r, m.payload.data(), sizeof(r));
        OnRequest(m.from, r, p);
    } else if (m.type == kPrepared && Host() && hostBarrier.active && m.from &&
               m.payload.size() >= sizeof(uint32_t)) {
        const int side = pair.Side(m.from);
        uint32_t id = 0;
        memcpy(&id, m.payload.data(), sizeof(id));
        if (side >= 0 && id == hostBarrier.id && hostBarrier.images[side].bytes.empty()) {
            const size_t size = m.payload.size() - sizeof(id);
            if (size == 0) {
                Log("trade: peer %u could not prepare transaction %u", m.from, id);
                Finish(Aborted, p);
            } else if (size > kMaxImage ||
                       !files::IsCompleteCinder(m.payload.data() + sizeof(id), size)) {
                Log("trade: peer %u sent an invalid checkpoint for transaction %u", m.from, id);
                Finish(Aborted, p);
            } else {
                hostBarrier.images[side].bytes.assign(m.payload.begin() + sizeof(id), m.payload.end());
                CommitHostBarrier(p);
            }
        }
    } else if (m.type == kDecision && !Host() && !m.from && m.payload.size() == sizeof(Decision)) {
        Decision decision{};
        memcpy(&decision, m.payload.data(), sizeof(decision));
        ApplyGuestDecision(decision, p);
    } else if (m.type == kInstalledAck && !Host() && !m.from && m.payload.size() == sizeof(uint32_t)) {
        uint32_t id = 0;
        memcpy(&id, m.payload.data(), sizeof(id));
        if (guestInstalledPending == id) {
            guestInstalledPending = 0;
            guestInstalledPartner = 0;
            guestInstalledSteps = 0;
            ClearGuestPending();
            ClearView("completed");
        }
    } else if (m.type == kView && !Host() && !m.from && m.payload.size() == sizeof(View)) {
        View v;
        memcpy(&v, m.payload.data(), sizeof(v));
        if (abandonPending && (v.status == Invited || v.status == Review)) {
            abandonPending = false;
            Send({v.id, Cancel, v.partner, {}}, p);
        } else if (v.status == Prepare) {
            GuestBarrier(v, p);
        } else {
            Show(v, p);
        }
    }
    return true;
}

void Tick(yyc::CInstance* p) {
    if (Host()) {
        if (pair.id && !hostBarrier.active && Clock::now() > pair.expires) Finish(Aborted, p);
        if (hostBarrier.active) {
            if (hostBarrier.committed) {
                TryFinishHostCommit(p);
            } else if (Clock::now() >= hostBarrier.deadline) {
                Log("trade: transaction %u timed out waiting for prepared checkpoints", hostBarrier.id);
                Finish(Aborted, p);
            }
        }
        if (++decisionRetrySteps >= 30) {
            decisionRetrySteps = 0;
            // A successful SendTo only means the frame entered the local send queue. Keep the decision
            // until OnRequest(Installed) removes it after the guest has durably installed the committed image.
            for (const auto& [peer, decision] : pendingDecisions)
                net::SendTo(peer, kDecision, &decision, sizeof(decision));
        }
        return;
    }
    if (guestBarrier.active && Clock::now() >= guestBarrier.deadline) {
        Log("trade: host did not decide transaction %u in time; rejoining for recovery", guestBarrier.view.id);
        guestBarrier.active = false;
        session::RejoinAfterTrade(p);
        return;
    }
    if (guestInstalledPending != 0 && net::IsConnected() && ++guestInstalledSteps >= 30) {
        guestInstalledSteps = 0;
        const Request installed{guestInstalledPending, Installed, guestInstalledPartner, {}};
        net::SendTo(0, kRequest, &installed, sizeof(installed));
    }
}

bool Input(yyc::CInstance* p) {
    if (session::CurrentRole() == session::Role::kNone) return false;
    if (voidzone::PromptOpen()) {
        input::Capture(false);  // the prompt itself has to read the real mouse and keys
        const bool handled = voidzone::PromptInput(p);
        input::Capture(handled);  // the game stays still while the choice is up (and for the closing step)
        if (handled) return true;
    }
    input::Capture(open || waitRelease);
    input::ReadPhone read;
    if (Host() && pair.id && Clock::now() > pair.expires) Finish(Aborted, p);
    gui::Begin(p);
    if (waitRelease) {
        if (gui::Call("mouse_check_button", {1}) || gui::Call("keyboard_check", {VK_RETURN})) return true;
        waitRelease = false;
        input::Capture(open);
    }
    const bool toggle = gui::KeyPressed(VK_F3);
    const bool inventoryButton = !open && InventoryOpen(p) &&
                                 SendButton().Contains(gui::MouseX(), gui::MouseY()) && gui::MousePressed();
    if (!open && !toggle && !inventoryButton) return false;
    if (open && (toggle || gui::KeyPressed(VK_ESCAPE) || !net::IsConnected() || !Here(p))) {
        ClosePhone(p);
        return true;
    }
    if (!open) {
        if (!net::IsConnected() || !Here(p)) return false;
        if (!input::Install()) {
            stations::Say(p, "trade: input unavailable");
            return false;
        }
        input::Capture(true);
        open = true;
        if (!view.id) giftMode = inventoryButton;
        focus = whichStack = whichPeer = quantity = 0;
        if (!view.id) status = "choose a partner";
    }
    auto roster = session::TradePartners();
    if (roster.empty() && !view.id && !submitted) status = "no partner available";
    auto stacks = Bag(p, toggle);
    auto l = Phone();
    int direction = int(gui::KeyPressed(VK_RIGHT)) - int(gui::KeyPressed(VK_LEFT));
    focus = Wrap(focus + int(gui::KeyPressed(VK_DOWN)) - int(gui::KeyPressed(VK_UP)), 4);
    bool activate = gui::KeyPressed(VK_RETURN) && !inventoryButton;
    auto slider = l.Box(32, 154, 264, 166);
    if (!submitted && gui::MousePressed() && slider.Contains(gui::MouseX(), gui::MouseY())) dragging = true;
    if (!gui::Call("mouse_check_button", {1})) dragging = false;
    if (gui::MousePressed() && !inventoryButton && !dragging) {
        const double mx = gui::MouseX(), my = gui::MouseY();
        for (int row = 0; row < 4; ++row) {
            if (!l.Box(12, 50 + row * 40, 284, 86 + row * 40).Contains(mx, my)) continue;
            focus = row;
            if (row == 3)
                activate = true;
            else
                direction = mx < l.x + 148 * l.scale ? -1 : 1;
        }
        if (l.Box(246, 4, 290, 40).Contains(mx, my)) {
            ClosePhone(p);
            return true;
        }
    }
    if (!view.id && !submitted && !roster.empty()) {
        whichPeer = Wrap(whichPeer + (focus == 0 ? direction : 0), static_cast<int>(roster.size()));
        selected = roster[whichPeer].first;
    }
    if (!submitted && !stacks.empty()) {
        if (focus == 1 && direction) quantity = 0;
        whichStack = Wrap(whichStack + (focus == 1 ? direction : 0), static_cast<int>(stacks.size()));
        const auto& stack = stacks[whichStack];
        if (quantity <= 0 || quantity > stack.count) quantity = stack.count;
        if (focus == 2 && direction) quantity = 1 + Wrap(quantity - 1 + direction, stack.count);
        if (dragging) {
            double fraction = std::clamp((gui::MouseX() - slider.x1) / (slider.x2 - slider.x1), 0.0, 1.0);
            quantity = 1 + static_cast<int>(fraction * (stack.count - 1) + 0.5);
            focus = 2;
        }
        draft = {stack, quantity};
    } else if (!submitted)
        draft = {};
    partnerName = "-";
    for (const auto& entry : roster)
        if (entry.first == selected) partnerName = entry.second + " #" + std::to_string(selected);
    if (activate && view.status == Review && view.id && !confirmed) {
        if (!CanExchange(p, view.give, view.receive)) {
            status = "check inventory / space";
            return true;
        }
        confirmed = true;
        status = "ready - waiting";
        Send({view.id, Confirm, view.partner, view.give}, p);
    } else if (activate && !submitted && !abandonPending && ValidOffer(draft) && Present(selected)) {
        submitted = true;
        status = "waiting for partner";
        Send({view.id, giftMode ? GiftItem : OfferItem, selected, draft}, p);
    }
    return true;
}
void Draw(yyc::CInstance* p) {
    gui::Begin(p);
    if (!open) {
        if (session::CurrentRole() != session::Role::kNone && net::IsConnected() && InventoryOpen(p) &&
            Here(p)) {
            auto button = SendButton();
            gui::Fill(button, gui::Rgb(41, 56, 63));
            gui::Frame(button, gui::Rgb(133, 228, 184));
            gui::Text((button.x1 + button.x2) / 2, (button.y1 + button.y2) / 2, "send item",
                      (button.y2 - button.y1) / 30, gui::kWhite, gui::kAlignCenter);
        }
        gui::End();
        return;
    }
    auto l = Phone();
    auto text = [&](int x, int y, const std::string& s, int color, double size) {
        gui::Text(l.x + x * l.scale, l.y + y * l.scale, s, size * l.scale, color);
    };
    constexpr auto shell = gui::Rgb(22, 32, 39), surface = gui::Rgb(41, 56, 63),
                   mint = gui::Rgb(133, 228, 184);
    gui::Fill(l.Box(3, 4, 299, 304), 0, 0.48);
    gui::Fill(l.Box(0, 0, 296, 300), shell);
    gui::Frame(l.Box(0, 0, 296, 300), mint);
    text(14, 24, giftMode ? "send item" : "trade", mint, 1.3);
    text(260, 24, "x", gui::kWhite, 1.2);
    const Offer own = view.id ? view.give : draft;
    const std::string rows[] = {
        "partner   " + partnerName,
        ValidOffer(own)
            ? "slot " + std::to_string(own.stack.slot + 1) + "   item #" + std::to_string(own.stack.item)
            : (view.id && giftMode ? "incoming gift" : "no stack"),
        "amount   " + std::to_string(own.amount) + " / " + std::to_string(own.stack.count),
        confirmed               ? "ready"
        : view.status == Review ? "confirm"
        : giftMode              ? "send"
                                : "offer"};
    for (int i = 0; i < 4; ++i) {
        int top = 50 + i * 40;
        gui::Fill(l.Box(12, top, 284, top + 36), surface);
        if (focus == i) gui::Frame(l.Box(12, top, 284, top + 36), mint);
        text(i < 3 ? 37 : 19, top + (i == 2 ? 10 : 18), rows[i], gui::kWhite, 0.85);
        if (i < 3 && !submitted && !(view.id && i == 0)) {
            text(18, top + 18, "<", mint, 0.8);
            text(269, top + 18, ">", mint, 0.8);
        }
    }
    if (ValidOffer(own)) {
        gui::Fill(l.Box(32, 157, 264, 161), surface);
        double fraction = own.stack.count > 1 ? double(own.amount - 1) / (own.stack.count - 1) : 1.0;
        double knob = 32 + 232 * fraction;
        gui::Fill(l.Box(32, 157, knob, 161), mint);
        gui::Fill(l.Box(knob - 3, 154, knob + 3, 166), mint);
    }
    text(16, 227, "receive   " + Item(view.receive), gui::kWhite, 0.85);
    text(16, 254, status, mint, 0.85);
    text(16, 280, "arrows / enter     f3 closes", gui::kWhite, 0.65);
    gui::End();
}
}  // namespace coop::trade
