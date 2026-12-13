#include "net.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>

#include "log.h"
#include "steam.h"

#pragma comment(lib, "ws2_32.lib")

namespace coop::net {

namespace {

constexpr int kRetryMs = 1000;
constexpr DWORD kConnectMs = 3000;  // a TCP join gives up on an unreachable host this soon and tries again
// A Steam packet that Steam refuses (session setup, congestion, the peer's Wi-Fi away for a moment) is retried
// for this long before the link is given up.
constexpr int kSteamSendTries = 100;
constexpr DWORD kSteamSendRetryMs = 50;
constexpr DWORD kPeerIdMemoryMs = 30000;
// Host: how long a Steam guest's peer id is remembered after its link ends without a goodbye. A reconnect inside
// this window comes back as the same player - the same puppet, stations and chest keys (session.cpp holds those
// for its own, shorter grace).
constexpr size_t kMaxBody = 8 * 1024 * 1024;  // a whole late-game save fits; bigger means a broken peer
constexpr size_t kHeaderSize = 4;              // u32 little-endian body size
constexpr uint8_t kNetClose = 0;               // a frame of this type: the sender closes the link (Steam P2P has no
                                               // "connection closed" of its own); never handed up
constexpr size_t kP2PChunk = 512 * 1024;       // a reliable Steam P2P packet takes up to 1 MB
constexpr DWORD kSteamIdleMs = 2;              // the Steam receive thread's nap when nothing has arrived
constexpr DWORD kSteamGraceMs = 30000;         // a new Steam link is not checked for this long (being set up)
constexpr uint8_t kNetPing = 0xFF;             // a frame of this type: "still here" (Steam links); never handed up
constexpr DWORD kPingEveryMs = 1000;
// A Steam link silent this long is gone. Steam's own session state is no help: as long as we keep sending, Steam
// keeps "connecting" to a peer that has quit (PLAYTEST2: a guest who left stayed in the game).
// 30 s, not 10: one long load, an overlay hitch or a relay stall is not a lost peer, and dropping a live guest
// mid-join was a common "disconnect" in playtests.
constexpr DWORD kSteamSilentMs = 30000;
// The guest's first frame: this greeting. Until it comes the host shows the link to nobody, sends it nothing, and
// takes nothing from it; a link that does not greet within kGreetMs (anything that is not our patch: a port scan,
// a stuck client) is closed, so it cannot hold a guest slot. Never handed up.
constexpr uint8_t kNetHello = 0xFE;
constexpr char kGreeting[] = "FCOOP1";
constexpr size_t kGreetingSize = sizeof(kGreeting) - 1;
constexpr DWORD kGreetMs = 20000;  // a slow Steam session setup or a long load may delay the greeting
// Frames waiting to go to one peer. A peer that stops reading (suspended, its network gone quiet) would make the
// queue grow for good: past this much the link is dropped.
constexpr size_t kMaxQueued = 96 * 1024 * 1024;
constexpr DWORD kCloseSendTimeoutMs = 2000;    // Stop(): how long the last frames (the host's goodbye) may take

using FramePtr = std::shared_ptr<const std::vector<uint8_t>>;

// One link: a TCP socket, or a Steam account reached through Steam's P2P network. Frames to it go into its own
// queue and its writer thread sends them, so no sender ever waits for the network - not the game thread, and not
// one guest for another (a world snapshot to a slow guest held up the host's game, REVIEW.md).
struct Connection {
    SOCKET socket = INVALID_SOCKET;  // closed when the last owner lets go (receive loop, writer, the list)
    uint64_t steamId = 0;            // a Steam link (then no socket)
    PeerId id = kHostPeer;
    std::atomic<bool> greeted{false};  // host: the guest's greeting came (always true on a guest)
    std::atomic<bool> active{false};   // a frame has arrived from the peer; a pending reconnect is not live
    std::atomic<DWORD> closeAt{0};     // first close request, used to bound transient TCP send retries
    std::atomic<bool> dropped{false};  // Stop() let go of it: whatever still arrives is not queued
    std::atomic<bool> saidBye{false};  // Steam: the peer sent kNetClose - a goodbye, not a dropout
    std::vector<uint8_t> pending;      // Steam: bytes of a frame still coming (Steam receive thread only)
    DWORD since = GetTickCount();
    std::atomic<DWORD> heard{GetTickCount()};  // Steam: when the last packet came

    std::mutex queueLock;  // guards the rest
    std::condition_variable wake;
    std::deque<FramePtr> queue;
    size_t queued = 0;     // bytes in the queue
    bool closing = false;  // the writer sends what is queued, then ends the link
    bool abandon = false;  // ... or ends it right away

    ~Connection() {
        if (socket != INVALID_SOCKET) closesocket(socket);
    }
};
using ConnectionPtr = std::shared_ptr<Connection>;

std::mutex g_lock;                         // guards g_connections, g_listener, g_inbox, g_nextGuestId
std::vector<ConnectionPtr> g_connections;  // in the order they connected; greeted or not
std::atomic<unsigned> g_joinGeneration{0};  // Stop() bumps it: older join threads give up
std::atomic<unsigned> g_hostGeneration{0};  // ... and older host threads
SOCKET g_listener = INVALID_SOCKET;
std::vector<Message> g_inbox;
PeerId g_nextGuestId = 1;
bool g_started = false;
std::atomic<ReceiveHandler> g_handler{nullptr};  // set by the game thread, read by the receive threads
std::atomic<ConnectHandler> g_onConnect{nullptr};
int g_maxGuests = 0;                          // host
std::atomic<bool> g_steamHosting{false};      // host: Steam guests are taken too
std::atomic<unsigned> g_steamGeneration{0};   // Stop() bumps it: the Steam receive thread ends
std::atomic<unsigned> g_steamThreadGeneration{~0u};  // the generation a Steam receive thread was started for
std::atomic<uint64_t> g_steamJoinTarget{0};          // guest: the host's Steam account, for a reconnect
std::atomic<bool> g_listenFailed{false};

// Host, under g_lock: a Steam account's peer id after a link that ended without a goodbye, for kPeerIdMemoryMs.
struct RememberedPeer {
    PeerId id;
    DWORD at;
};
std::unordered_map<uint64_t, RememberedPeer> g_steamPeerIds;

bool RecvExact(SOCKET s, uint8_t* buffer, size_t size) {
    size_t done = 0;
    while (done < size) {
        const int n = recv(s, reinterpret_cast<char*>(buffer + done), static_cast<int>(size - done), 0);
        if (n <= 0) return false;
        done += static_cast<size_t>(n);
    }
    return true;
}

size_t BodySize(const uint8_t* header) {
    return header[0] | (header[1] << 8) | (header[2] << 16) | (static_cast<size_t>(header[3]) << 24);
}

FramePtr Frame(uint8_t type, const void* payload, size_t size) {
    const size_t body = size + 1;
    auto frame = std::make_shared<std::vector<uint8_t>>(kHeaderSize + body);
    for (size_t i = 0; i < kHeaderSize; ++i) (*frame)[i] = static_cast<uint8_t>(body >> (8 * i));
    (*frame)[kHeaderSize] = type;
    if (size > 0) memcpy(frame->data() + kHeaderSize + 1, payload, size);
    return frame;
}

void SetTimeout(SOCKET s, int option, DWORD ms) {
    setsockopt(s, SOL_SOCKET, option, reinterpret_cast<const char*>(&ms), sizeof(ms));
}

// ---- sending: a queue and a writer thread per link ----

// Any thread: ends the link - after what is already queued, unless `now`. The writer does the rest (EndLink).
void Close(Connection& connection, bool now) {
    {
        std::lock_guard<std::mutex> guard(connection.queueLock);
        connection.closing = true;
        DWORD unset = 0;
        connection.closeAt.compare_exchange_strong(unset, GetTickCount());
        connection.abandon = connection.abandon || now;
    }
    connection.wake.notify_all();
}

// False if the link is closing or its queue is full (then it is dropped: the peer is not reading).
bool Enqueue(Connection& connection, const FramePtr& frame) {
    bool queued = false;
    {
        std::lock_guard<std::mutex> guard(connection.queueLock);
        if (connection.closing) return false;
        if (connection.queued + frame->size() > kMaxQueued) {
            Log("net: peer %u does not take what we send (%zu bytes waiting) - dropping it", connection.id,
                connection.queued);
            connection.closing = connection.abandon = true;
            DWORD unset = 0;
            connection.closeAt.compare_exchange_strong(unset, GetTickCount());
        } else {
            connection.queue.push_back(frame);
            connection.queued += frame->size();
            queued = true;
        }
    }
    connection.wake.notify_all();
    return queued;
}

// A close can race a Steam packet retry. A clean close may drain the current frame for at most
// kCloseSendTimeoutMs; an immediate close abandons it at once. Read the non-atomic queue flags under their lock.
bool SteamWriteCancelled(Connection& connection) {
    bool closing = false;
    bool abandon = false;
    {
        std::lock_guard<std::mutex> guard(connection.queueLock);
        closing = connection.closing;
        abandon = connection.abandon;
    }
    if (abandon) return true;
    const DWORD closeAt = connection.closeAt.load();
    return closing && closeAt != 0 && GetTickCount() - closeAt >= kCloseSendTimeoutMs;
}

// A blocking send; send() may take a large frame in several pieces. Over Steam the frame goes in packets of up to
// kP2PChunk, which arrive in order and are joined again (FeedSteam).
bool Write(Connection& connection, const std::vector<uint8_t>& frame) {
    if (connection.steamId != 0) {
        for (size_t at = 0; at < frame.size(); at += kP2PChunk) {
            const size_t size = (std::min)(kP2PChunk, frame.size() - at);
            // Steam can transiently refuse a packet (session setup, congestion, a full buffer), and a peer whose
            // Wi-Fi dropped for a second or two refuses them all until it is back. One refusal used to end the
            // link after a second of retries, and every such end is a reconnect: at the host a new peer id, a new
            // puppet and forgotten drops. Wait out a short dropout, but never let a close wait behind the full
            // five-second retry budget.
            bool ok = false;
            for (int attempt = 0; attempt < kSteamSendTries && !ok; ++attempt) {
                if (SteamWriteCancelled(connection)) return false;
                ok = steam::SendP2P(connection.steamId, frame.data() + at, static_cast<uint32_t>(size));
                if (!ok) {
                    Sleep(kSteamSendRetryMs);
                    if (SteamWriteCancelled(connection)) return false;
                }
            }
            if (!ok) return false;
        }
        return true;
    }
    size_t sent = 0;
    while (sent < frame.size()) {
        const int n = send(connection.socket, reinterpret_cast<const char*>(frame.data() + sent),
                           static_cast<int>(frame.size() - sent), 0);
        if (n <= 0) {
            // A signal or a full local buffer is not a dead peer; a reset or a closed socket is.
            const int error = WSAGetLastError();
            if (error == WSAEINTR || error == WSAEWOULDBLOCK || error == WSAENOBUFS) {
                const DWORD closeAt = connection.closeAt.load();
                if (closeAt != 0 && GetTickCount() - closeAt >= kCloseSendTimeoutMs) return false;
                Sleep(20);
                continue;
            }
            return false;
        }
        sent += static_cast<size_t>(n);
    }
    return true;
}

// Remove the link and update reconnect identity under one lock. The game thread must never observe the gap between
// removal and remembering a dropped Steam peer, or it can destroy that peer's held state.
void ForgetAndRememberPeer(const ConnectionPtr& connection, bool clean) {
    std::lock_guard<std::mutex> guard(g_lock);
    g_connections.erase(std::remove(g_connections.begin(), g_connections.end(), connection), g_connections.end());
    if (connection->steamId == 0 || connection->id == kHostPeer) return;
    if (clean || connection->saidBye) {
        g_steamPeerIds.erase(connection->steamId);
    } else {
        g_steamPeerIds[connection->steamId] = RememberedPeer{connection->id, GetTickCount()};
    }
}

// The writer's last act: the link is over for both directions. A TCP receive loop wakes up from recv() and ends.
void EndLink(const ConnectionPtr& connection, bool clean) {
    ForgetAndRememberPeer(connection, clean);
    if (connection->steamId != 0) {
        if (clean) Write(*connection, *Frame(kNetClose, nullptr, 0));  // Steam says nothing when a link ends: we do
        if (connection->id == kHostPeer && g_steamJoinTarget.load() == connection->steamId &&
            (clean || connection->saidBye)) {
            g_steamJoinTarget = 0;
        }
        steam::CloseP2P(connection->steamId);
        return;
    }
    if (clean) shutdown(connection->socket, SD_SEND);  // what we sent arrives before the end
    shutdown(connection->socket, SD_BOTH);
}

void WriterLoop(ConnectionPtr connection) {
    bool clean = true;
    for (;;) {
        FramePtr frame;
        {
            std::unique_lock<std::mutex> lock(connection->queueLock);
            connection->wake.wait(lock, [&] { return !connection->queue.empty() || connection->closing; });
            if (connection->abandon) {
                connection->queue.clear();
                connection->queued = 0;
                clean = false;
            }
            if (connection->queue.empty()) break;  // closing, and all sent
            frame = std::move(connection->queue.front());
            connection->queue.pop_front();
            connection->queued -= frame->size();
        }
        if (!Write(*connection, *frame)) {
            clean = false;
            break;
        }
    }
    {
        std::lock_guard<std::mutex> guard(connection->queueLock);
        connection->closing = true;  // later sends are refused
        connection->queue.clear();
        connection->queued = 0;
    }
    EndLink(connection, clean);
}

ConnectionPtr NewConnection(SOCKET s, uint64_t steamId, PeerId id, bool greeted) {
    auto connection = std::make_shared<Connection>();
    connection->socket = s;
    connection->steamId = steamId;
    connection->id = id;
    connection->greeted = greeted;
    return connection;
}

void StartWriter(const ConnectionPtr& connection) { std::thread(WriterLoop, connection).detach(); }

void PrepareSocket(SOCKET s) {
    const BOOL noDelay = TRUE;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&noDelay), sizeof(noDelay));
    // A peer gone without a word (VPN cut, power off) would otherwise stay linked for good, holding its slot,
    // puppet, stations and storages: probe after 10 s of silence, every 2 s; Windows drops the link after 10 misses.
    tcp_keepalive keepalive{1, 10000, 2000};
    DWORD unused = 0;
    WSAIoctl(s, SIO_KEEPALIVE_VALS, &keepalive, sizeof(keepalive), nullptr, 0, &unused, nullptr, nullptr);
}

FramePtr Greeting() { return Frame(kNetHello, kGreeting, kGreetingSize); }

// ---- receiving ----

// Host: the first frame of a guest's link must be its greeting; anything else ends the link.
void Greet(const ConnectionPtr& connection, const uint8_t* body, size_t size) {
    if (body[0] != kNetHello || size != 1 + kGreetingSize || memcmp(body + 1, kGreeting, kGreetingSize) != 0) {
        Log("net: guest %u did not greet (first frame type %u, %zu bytes) - not our patch? dropping it",
            connection->id, body[0], size);
        Close(*connection, true);
        return;
    }
    if (connection->socket != INVALID_SOCKET) SetTimeout(connection->socket, SO_RCVTIMEO, 0);
    connection->greeted = true;
    connection->active = true;
    Log("net: guest %u greeted", connection->id);
}

// A frame's body from `connection`: to the receive handler or into the inbox.
void Deliver(const ConnectionPtr& connection, const uint8_t* body, size_t size) {
    if (connection->dropped) return;
    if (!connection->greeted) {
        Greet(connection, body, size);
        return;
    }
    if (body[0] == kNetHello) return;
    Message message;
    message.type = body[0];
    message.from = connection->id;
    message.payload.assign(body + 1, body + size);
    const ReceiveHandler handler = g_handler.load();
    if (handler != nullptr && handler(message)) return;
    std::lock_guard<std::mutex> guard(g_lock);
    g_inbox.push_back(std::move(message));
}

// Receives frames until the peer goes away, then ends the link.
void ReceiveLoop(ConnectionPtr connection) {
    const SOCKET s = connection->socket;
    uint8_t header[kHeaderSize];
    std::vector<uint8_t> body;
    while (RecvExact(s, header, sizeof(header))) {
        const size_t size = BodySize(header);
        if (size == 0 || size > kMaxBody) {
            Log("net: bad frame size %zu from peer %u, dropping connection", size, connection->id);
            break;
        }
        body.resize(size);
        if (!RecvExact(s, body.data(), size)) break;
        connection->heard = GetTickCount();
        connection->active = true;
        Deliver(connection, body.data(), size);
    }
    Log("net: connection to peer %u closed", connection->id);
    Close(*connection, true);
}

// Under g_lock: is a link with this id listed (greeted or not)?
bool IdInUse(PeerId id) {
    return std::any_of(g_connections.begin(), g_connections.end(),
                       [id](const ConnectionPtr& c) { return c->id == id; });
}

// Under g_lock: the next guest id, skipping the host's and any still in use.
PeerId NextGuestId() {
    while (g_nextGuestId == kHostPeer || IdInUse(g_nextGuestId)) ++g_nextGuestId;
    return g_nextGuestId++;
}

// Host: a new guest's link, listed at once (so two guests connecting together cannot both take the last slot);
// nullptr if the session is full or hosting stopped meanwhile. `wanted` (a Steam guest's remembered id) is used
// when it is still free; anything else gets the next unused id.
ConnectionPtr AddGuest(SOCKET s, uint64_t steamId, unsigned generation, const std::atomic<unsigned>& current,
                       PeerId wanted = kHostPeer) {
    std::lock_guard<std::mutex> guard(g_lock);
    if (current != generation || static_cast<int>(g_connections.size()) >= g_maxGuests) return nullptr;
    const PeerId id = wanted != kHostPeer && !IdInUse(wanted) ? wanted : NextGuestId();
    ConnectionPtr connection = NewConnection(s, steamId, id, false);
    g_connections.push_back(connection);
    return connection;
}

void HostThread(uint16_t port, unsigned generation) {
    SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(port);
    if (listener == INVALID_SOCKET || bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 ||
        listen(listener, SOMAXCONN) != 0) {
        Log("net: cannot listen on port %u (error %d)", port, WSAGetLastError());
        if (listener != INVALID_SOCKET) closesocket(listener);
        g_listenFailed = true;
        return;
    }
    {
        std::lock_guard<std::mutex> guard(g_lock);
        if (g_hostGeneration != generation) {  // stopped meanwhile
            closesocket(listener);
            return;
        }
        g_listener = listener;
    }
    Log("net: hosting on port %u for up to %d guests", port, g_maxGuests);
    while (g_hostGeneration == generation) {
        sockaddr_in peer{};
        int peerSize = sizeof(peer);
        const SOCKET client = accept(listener, reinterpret_cast<sockaddr*>(&peer), &peerSize);
        if (client == INVALID_SOCKET) {  // Stop() closes the listener: the loop then ends
            if (g_hostGeneration == generation) Sleep(50);
            continue;
        }
        char ip[INET_ADDRSTRLEN] = {};
        inet_ntop(AF_INET, &peer.sin_addr, ip, sizeof(ip));
        PrepareSocket(client);
        SetTimeout(client, SO_RCVTIMEO, kGreetMs);  // lifted by its greeting
        ConnectionPtr connection = AddGuest(client, 0, generation, g_hostGeneration);
        if (connection == nullptr) {
            Log("net: rejecting %s, the session is full (%d guests)", ip, g_maxGuests);
            closesocket(client);
            continue;
        }
        Log("net: guest %u connected from %s", connection->id, ip);
        StartWriter(connection);
        std::thread(ReceiveLoop, connection).detach();
    }
    Log("net: stopped hosting");
}

// connect() on a blocking socket waits ~20 s for a host that is not answering (a router reboot, the Wi-Fi gone
// for a moment): the guest showed "connecting" long after the network was back. Non-blocking connect, a short
// wait, then the join thread retries every kRetryMs as usual.
bool ConnectWithTimeout(SOCKET s, const sockaddr* address, int addressLength, DWORD timeoutMs) {
    u_long nonBlocking = 1;
    if (ioctlsocket(s, FIONBIO, &nonBlocking) != 0) return connect(s, address, addressLength) == 0;
    const int started = connect(s, address, addressLength);
    bool connected = started == 0;
    if (!connected && WSAGetLastError() == WSAEWOULDBLOCK) {
        fd_set writable, failed;
        FD_ZERO(&writable);
        FD_ZERO(&failed);
        FD_SET(s, &writable);
        FD_SET(s, &failed);
        timeval wait{static_cast<long>(timeoutMs / 1000), static_cast<long>(timeoutMs % 1000) * 1000};
        const int ready = select(0, nullptr, &writable, &failed, &wait);
        if (ready > 0 && FD_ISSET(s, &writable)) {
            int error = 0, length = sizeof(error);
            connected = getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &length) == 0 &&
                        error == 0;
        }
    }
    u_long blocking = 0;
    ioctlsocket(s, FIONBIO, &blocking);
    return connected;
}

void JoinThread(std::string host, uint16_t port, unsigned generation) {
    while (g_joinGeneration == generation) {
        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* result = nullptr;
        const std::string service = std::to_string(port);
        SOCKET s = INVALID_SOCKET;
        if (getaddrinfo(host.c_str(), service.c_str(), &hints, &result) == 0 && result != nullptr) {
            s = socket(result->ai_family, result->ai_socktype, result->ai_protocol);
            if (s != INVALID_SOCKET &&
                !ConnectWithTimeout(s, result->ai_addr, static_cast<int>(result->ai_addrlen), kConnectMs)) {
                closesocket(s);
                s = INVALID_SOCKET;
            }
            freeaddrinfo(result);
        }
        if (s == INVALID_SOCKET) {
            Sleep(kRetryMs);
            continue;
        }
        PrepareSocket(s);
        ConnectionPtr connection = NewConnection(s, 0, kHostPeer, true);
        {
            std::lock_guard<std::mutex> guard(g_lock);
            if (g_joinGeneration != generation) break;  // stopped meanwhile: the socket closes with `connection`
            g_connections.push_back(connection);
        }
        Log("net: connected to %s:%u", host.c_str(), port);
        Enqueue(*connection, Greeting());
        StartWriter(connection);
        if (const ConnectHandler onConnect = g_onConnect.load()) onConnect(kHostPeer);
        ReceiveLoop(connection);
        connection.reset();
        Sleep(kRetryMs);
    }
}

bool Startup() {
    if (g_started) return true;
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
        Log("net: WSAStartup failed");
        return false;
    }
    g_started = true;
    return true;
}

// The links a game can see: greeted ones (a guest's link to its host always is).
std::vector<ConnectionPtr> Connections() {
    std::lock_guard<std::mutex> guard(g_lock);
    std::vector<ConnectionPtr> greeted;
    for (const auto& connection : g_connections) {
        if (connection->greeted) greeted.push_back(connection);
    }
    return greeted;
}

std::vector<ConnectionPtr> AllConnections() {
    std::lock_guard<std::mutex> guard(g_lock);
    return g_connections;
}

// ---- Steam P2P links ----

ConnectionPtr FindSteam(uint64_t steamId) {
    std::lock_guard<std::mutex> guard(g_lock);
    for (const auto& connection : g_connections) {
        if (connection->steamId == steamId) return connection;
    }
    return nullptr;
}

// Adds a packet's bytes to the link's stream and hands up every complete frame; false when the link is over (the
// peer closed it, or sent garbage).
bool FeedSteam(const ConnectionPtr& connection, const std::vector<uint8_t>& data) {
    std::vector<uint8_t>& pending = connection->pending;
    pending.insert(pending.end(), data.begin(), data.end());
    size_t at = 0;
    while (pending.size() - at >= kHeaderSize) {
        const uint8_t* h = pending.data() + at;
        const size_t size = BodySize(h);
        if (size == 0 || size > kMaxBody) {
            Log("net: bad frame size %zu from peer %u", size, connection->id);
            return false;
        }
        if (pending.size() - at < kHeaderSize + size) break;
        const uint8_t* body = h + kHeaderSize;
        if (body[0] == kNetClose) {
            connection->saidBye = true;
            if (connection->id == kHostPeer && g_steamJoinTarget.load() == connection->steamId)
                g_steamJoinTarget = 0;  // a clean host goodbye must not be reconnected
            return false;
        }
        if (body[0] != kNetPing) Deliver(connection, body, size);
        at += kHeaderSize + size;
    }
    pending.erase(pending.begin(), pending.begin() + at);
    return true;
}

// Host: a packet from a Steam account with no link yet - a new guest if steam.cpp accepted it (in our lobby).
ConnectionPtr NewSteamGuest(uint64_t steamId, unsigned generation) {
    if (!g_steamHosting || !steam::IsAccepted(steamId)) return nullptr;
    // A guest that lost its link a moment ago comes back as itself: the same peer id, so its puppet, stations and
    // chest keys are still its own (session.cpp holds them while the link is away).
    PeerId wanted = kHostPeer;
    DWORD rememberedAt = 0;
    bool hasRemembered = false;
    {
        std::lock_guard<std::mutex> guard(g_lock);
        const auto remembered = g_steamPeerIds.find(steamId);
        if (remembered != g_steamPeerIds.end()) {
            if (GetTickCount() - remembered->second.at < kPeerIdMemoryMs) {
                wanted = remembered->second.id;
                rememberedAt = remembered->second.at;
                hasRemembered = true;
            } else {
                g_steamPeerIds.erase(remembered);
            }
        }
    }
    ConnectionPtr connection = AddGuest(INVALID_SOCKET, steamId, generation, g_steamGeneration, wanted);
    if (connection == nullptr) {
        // Do not consume a remembered identity when capacity is temporarily full. A later retry can still reclaim
        // the same logical guest instead of entering as a new player.
        Log("net: rejecting Steam account %llu, the session is full", static_cast<unsigned long long>(steamId));
        steam::CloseP2P(steamId);
        return nullptr;
    }
    if (hasRemembered) {
        std::lock_guard<std::mutex> guard(g_lock);
        const auto remembered = g_steamPeerIds.find(steamId);
        if (remembered != g_steamPeerIds.end() && remembered->second.id == wanted &&
            remembered->second.at == rememberedAt) {
            g_steamPeerIds.erase(remembered);
        }
    }
    Log("net: guest %u connected through Steam (%llu)%s", connection->id, static_cast<unsigned long long>(steamId),
        wanted != kHostPeer ? " - back after a dropout" : "");
    StartWriter(connection);
    return connection;
}

// Guest: opens (or re-opens) the link to the host's Steam account. The greeting's first packet opens the P2P
// session; a later reconnect uses the same path.
void OpenSteamJoinLink(uint64_t hostSteamId) {
    ConnectionPtr connection;
    {
        std::lock_guard<std::mutex> guard(g_lock);
        for (const auto& existing : g_connections) {
            if (existing->steamId == hostSteamId) return;  // already connected (or connecting)
        }
        connection = NewConnection(INVALID_SOCKET, hostSteamId, kHostPeer, true);
        g_connections.push_back(connection);
    }
    Enqueue(*connection, Greeting());
    StartWriter(connection);
    if (const ConnectHandler onConnect = g_onConnect.load()) onConnect(kHostPeer);
}

// Every second: a ping down each Steam link, and links silent for too long (the peer quit, crashed or lost Steam)
// or that never greeted are let go. A guest whose Steam link is gone opens a new one instead of waiting for the
// menu: Steam has no reconnect of its own.
void CheckSteamLinks() {
    const FramePtr ping = Frame(kNetPing, nullptr, 0);
    const DWORD now = GetTickCount();
    const uint64_t target = g_steamJoinTarget.load();
    if (target != 0 && FindSteam(target) == nullptr) {
        Log("net: Steam link to the host is gone - reconnecting");
        OpenSteamJoinLink(target);
    }
    for (const auto& connection : AllConnections()) {
        if (connection->steamId == 0) continue;
        if (!connection->greeted && now - connection->since > kGreetMs) {
            Log("net: Steam guest %u did not greet - dropping it", connection->id);
            Close(*connection, true);
            continue;
        }
        if (now - connection->since >= kSteamGraceMs && now - connection->heard > kSteamSilentMs) {
            Log("net: Steam link to peer %u is gone (silent for %lu ms)", connection->id, now - connection->heard);
            Close(*connection, true);
            continue;
        }
        Enqueue(*connection, ping);
    }
}

void SteamThread(unsigned generation) {
    std::vector<uint8_t> data;
    DWORD lastCheck = GetTickCount();
    while (g_steamGeneration == generation) {
        bool any = false;
        // A bounded batch: a large world snapshot must not keep this thread draining packets forever, or the
        // keepalive pings below never go out and the host drops a live guest mid-join.
        int budget = 64;
        uint64_t from = 0;
        while (budget-- > 0 && g_steamGeneration == generation && steam::ReadP2P(&data, &from)) {
            any = true;
            ConnectionPtr connection = FindSteam(from);
            if (connection == nullptr) connection = NewSteamGuest(from, generation);
            if (connection == nullptr) continue;
            connection->heard = GetTickCount();
            connection->active = true;
            if (FeedSteam(connection, data)) continue;
            Log("net: Steam link to peer %u closed", connection->id);
            Close(*connection, true);
        }
        if (GetTickCount() - lastCheck >= kPingEveryMs) {
            lastCheck = GetTickCount();
            CheckSteamLinks();
        }
        if (!any) Sleep(kSteamIdleMs);
    }
}

// One receive thread per generation: an old one (after Stop) ends by itself on its generation check.
void EnsureSteamThread() {
    const unsigned generation = g_steamGeneration.load();
    if (g_steamThreadGeneration.exchange(generation) == generation) return;
    std::thread(SteamThread, generation).detach();
}

}  // namespace

void StartHost(uint16_t port, int maxGuests) {
    g_maxGuests = maxGuests;
    g_listenFailed = false;
    if (Startup()) std::thread(HostThread, port, g_hostGeneration.load()).detach();
}

void HostSteam() {
    if (!steam::Ready()) return;
    g_steamHosting = true;
    EnsureSteamThread();
    Log("net: taking guests through Steam too");
}

void StartJoinSteam(uint64_t hostSteamId) {
    if (!steam::Ready()) return;
    EnsureSteamThread();
    Log("net: connecting to Steam account %llu", static_cast<unsigned long long>(hostSteamId));
    g_steamJoinTarget = hostSteamId;
    OpenSteamJoinLink(hostSteamId);  // its first packet opens the P2P session
}

void StartJoin(const std::string& host, uint16_t port) {
    if (Startup()) std::thread(JoinThread, host, port, g_joinGeneration.load()).detach();
}

void Stop() {
    ++g_joinGeneration;
    ++g_hostGeneration;
    ++g_steamGeneration;
    g_steamHosting = false;
    g_steamJoinTarget = 0;
    std::vector<ConnectionPtr> connections;
    {
        std::lock_guard<std::mutex> guard(g_lock);
        connections.swap(g_connections);
        if (g_listener != INVALID_SOCKET) {
            closesocket(g_listener);  // wakes the host thread up from accept()
            g_listener = INVALID_SOCKET;
        }
        g_inbox.clear();
        g_steamPeerIds.clear();
    }
    // Each writer sends what is queued (the host's goodbye) - for a short while at most - and ends its link.
    for (const auto& connection : connections) {
        connection->dropped = true;
        if (connection->socket != INVALID_SOCKET) SetTimeout(connection->socket, SO_SNDTIMEO, kCloseSendTimeoutMs);
        Close(*connection, false);
    }
}

std::vector<ConnectionPtr> LiveConnections() {
    const DWORD now = GetTickCount();
    std::vector<ConnectionPtr> live;
    for (const auto& connection : Connections()) {
        if (!connection->active) continue;
        if (connection->steamId != 0 && now - connection->heard.load() > kSteamSilentMs) continue;
        live.push_back(connection);
    }
    return live;
}

bool IsConnected() { return !LiveConnections().empty(); }

bool RememberedSteamPeer(PeerId peer) {
    const DWORD now = GetTickCount();
    std::lock_guard<std::mutex> guard(g_lock);
    for (const auto& entry : g_steamPeerIds) {
        if (entry.second.id == peer && now - entry.second.at < kPeerIdMemoryMs) return true;
    }
    // LiveConnections deliberately stops reporting a silent Steam link at the liveness deadline, just before
    // CheckSteamLinks necessarily runs Close() on its receive thread. Treat that still-listed silent connection
    // as remembered too, so TrackPeers cannot remove its state in the narrow pre-close window.
    for (const auto& connection : g_connections) {
        if (connection->steamId != 0 && connection->id == peer && connection->active &&
            !connection->saidBye && now - connection->heard.load() > kSteamSilentMs)
            return true;
    }
    return false;
}

bool ListenFailed() { return g_listenFailed; }

std::vector<PeerId> Peers() {
    std::vector<PeerId> peers;
    for (const auto& connection : LiveConnections()) peers.push_back(connection->id);
    return peers;
}

bool Send(uint8_t type, const void* payload, size_t size) {
    if (size + 1 > kMaxBody) return false;
    const std::vector<ConnectionPtr> connections = Connections();
    if (connections.empty()) return false;
    const FramePtr frame = Frame(type, payload, size);
    bool ok = true;
    for (const auto& connection : connections) ok = Enqueue(*connection, frame) && ok;
    return ok;
}

bool SendTo(PeerId peer, uint8_t type, const void* payload, size_t size) {
    if (size + 1 > kMaxBody) return false;
    for (const auto& connection : Connections()) {
        if (connection->id == peer) return Enqueue(*connection, Frame(type, payload, size));
    }
    return false;
}

void SendExcept(PeerId except, uint8_t type, const void* payload, size_t size) {
    if (size + 1 > kMaxBody) return;
    const FramePtr frame = Frame(type, payload, size);
    for (const auto& connection : Connections()) {
        if (connection->id != except) Enqueue(*connection, frame);
    }
}

size_t Backlog(PeerId peer) {
    for (const auto& connection : Connections()) {
        if (connection->id != peer) continue;
        std::lock_guard<std::mutex> guard(connection->queueLock);
        return connection->queued;
    }
    return 0;
}

void SetReceiveHandler(ReceiveHandler handler) { g_handler = handler; }
void SetConnectHandler(ConnectHandler handler) { g_onConnect = handler; }

std::vector<Message> DrainType(uint8_t type) {
    std::vector<Message> result;
    std::lock_guard<std::mutex> guard(g_lock);
    auto keep = g_inbox.begin();
    for (auto it = g_inbox.begin(); it != g_inbox.end(); ++it) {
        if (it->type == type) result.push_back(std::move(*it));
        else {
            if (keep != it) *keep = std::move(*it);
            ++keep;
        }
    }
    g_inbox.erase(keep, g_inbox.end());
    return result;
}

void Drain(std::vector<Message>& out) {
    std::lock_guard<std::mutex> guard(g_lock);
    for (auto& message : g_inbox) out.push_back(std::move(message));
    g_inbox.clear();
}

}  // namespace coop::net
