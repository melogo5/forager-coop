#include "dungeons.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "log.h"
#include "puppet.h"
#include "voidzone.h"

namespace coop::dungeons {

namespace {

constexpr uint8_t kGoRoom = 38;   // host -> guests: RoomMsg, everyone into this room (the host is on its way)
constexpr uint8_t kAskRoom = 39;     // guest -> host: RoomMsg, the guest's way in or out of a dungeon
constexpr uint8_t kLanternLit = 44;  // either way: x, y (float) of a dungeon lantern lit here
constexpr int kFirstDungeon = 14, kLastDungeon = 21;  // decompiled/data/rooms.tsv
constexpr int kRoomGame = yyc::kRoomGame;
constexpr int kObjWorldControl = 3;     // holds currentDungeon (the entrances set it there)
constexpr int kObjTransition = 287;     // the fade between rooms: room_goto(target) at its darkest
constexpr int kSlotTarget = 0x852;
constexpr int kSlotCurrentDungeon = 0x15E;
constexpr int kSlotSpawnPlayerX = 0x7E6, kSlotSpawnPlayerY = 0x7E7;  // globals: where the world puts the player
constexpr uint32_t kScriptSaveGame = 0x004FAE80;
// Dungeon lanterns: lit by a hit (Other_10) or with E (Other_11, lit = 1); the last one lit opens the way on (the
// lantern's own events check them all). A guest's E stayed its own: the host lit it for the guest, nothing opened.
constexpr int kObjDungeonLantern = 207;
constexpr int kSlotLit = 0x610;
constexpr unsigned kLanternEverySteps = 30;
constexpr double kLanternMatch = 8;
// Minecarts ride a path (`path`) to its end, where their step reverses it for the ride back.
constexpr int kObjMinecart = 201;
constexpr int kSlotPath = 0x6D2;
constexpr uint32_t kYYVarXstart = 0x01AD8BA0, kYYVarYstart = 0x01AD8BA8;  // decompiled/code/yyvar_map.tsv
constexpr double kCartAtStart = 8;

#pragma pack(push, 1)
struct RoomMsg {
    int32_t room;
    float currentDungeon;  // WorldControl.currentDungeon, as the entrance set it
    float spawnX, spawnY;  // the way back out: where the world puts the player
};
#pragma pack(pop)

bool (*g_isGuest)() = nullptr;
bool IsGuest() { return g_isGuest != nullptr && g_isGuest(); }

RoomMsg g_lastGo{};         // guest: the host's last "into room N"
unsigned g_waitSteps = 0;   // guest: steps outside the host's room
constexpr unsigned kRetrySteps = 240;  // 4 s: a fade takes about one
double g_entryX = 0, g_entryY = 0;  // where the player came into the current dungeon
int g_entryRoom = -1;
std::vector<int> g_litHere;  // lanterns lit at the last look
unsigned g_lanternSteps = 0;
int g_following = -1;      // guest: the room the host told us to go to, allowed through once
int g_guestRoom = kRoomGame;  // guest: the host's room as last told
int g_guestRetries = 0;    // guest: how many times the last room change was retried
constexpr int kMaxGuestRetries = 3;  // a reload re-creates the dungeon (and its chests): do not loop

bool IsDungeon(int room) { return room >= kFirstDungeon && room <= kLastDungeon; }

int CurrentRoom(yyc::CInstance* any) { return static_cast<int>(yyc::GetBuiltinReal(any, yyc::va::YYVar_room)); }

// The room, or a level of the Void (a zone of the world room): what "the host's room" means here.
int CurrentPlace(yyc::CInstance* any) { return voidzone::Place(any); }

bool IsSharedPlace(int place) { return place == kRoomGame || IsDungeon(place) || voidzone::IsVoidPlace(place); }

constexpr int kObjZoneLoader = 324;  // a zone being loaded (the Void's levels, the world back from them)

double GlobalReal(int slot) {
    const yyc::RValue* value = yyc::GlobalVar(slot);
    return value != nullptr ? yyc::ToReal(*value) : 0;
}

void SetGlobalReal(int slot, double value) {
    if (yyc::RValue* global = yyc::GlobalVar(slot)) {
        yyc::Free(global);
        *global = yyc::Real(value);
    }
}

int WorldControl(yyc::CInstance* self) {
    const int id = static_cast<int>(yyc::CallReal(self, "instance_find", {double(kObjWorldControl), 0}));
    return yyc::FindInstance(id) != nullptr ? id : 0;
}

RoomMsg Describe(yyc::CInstance* self, int room) {
    RoomMsg msg{room, 0, static_cast<float>(GlobalReal(kSlotSpawnPlayerX)), static_cast<float>(GlobalReal(kSlotSpawnPlayerY))};
    if (const int control = WorldControl(self)) {
        yyc::RValue value{};
        if (yyc::GetVar(control, kSlotCurrentDungeon, &value) && yyc::IsNumber(value)) {
            msg.currentDungeon = static_cast<float>(yyc::ToReal(value));
        }
        yyc::Free(&value);
    }
    return msg;
}

// What an entrance (or the door back) does, from the message: the dungeon's globals, a save of the world when
// leaving it, and the fade that ends in room_goto.
void Go(yyc::CInstance* player, const RoomMsg& msg) {
    if (IsDungeon(msg.room)) {
        SetGlobalReal(kSlotSpawnPlayerX, msg.spawnX);
        SetGlobalReal(kSlotSpawnPlayerY, msg.spawnY);
        if (const int control = WorldControl(player)) {
            yyc::RValue value = yyc::Real(msg.currentDungeon);
            yyc::SetVar(control, kSlotCurrentDungeon, &value);
        }
    }
    if (CurrentRoom(player) == kRoomGame) {
        yyc::RValue result{};
        yyc::At<yyc::ScriptFn>(kScriptSaveGame)(player, player, &result, 0, nullptr);
        yyc::Free(&result);
    }
    const double x = yyc::GetBuiltinReal(player, yyc::va::YYVar_x), y = yyc::GetBuiltinReal(player, yyc::va::YYVar_y);
    const int fade = static_cast<int>(yyc::CallReal(player, "instance_create_depth", {x, y, -10000, double(kObjTransition)}));
    if (yyc::FindInstance(fade) != nullptr) {
        yyc::RValue target = yyc::Real(msg.room);
        yyc::SetVar(fade, kSlotTarget, &target);
    }
}

bool IsLit(int id) {
    yyc::RValue value{};
    const bool lit = yyc::GetVar(id, kSlotLit, &value) && yyc::IsNumber(value) && yyc::ToReal(value) != 0;
    yyc::Free(&value);
    return lit;
}

void SendNewlyLit(yyc::CInstance* self) {
    std::vector<int> lit;
    const int count = static_cast<int>(yyc::CallReal(self, "instance_number", {double(kObjDungeonLantern)}));
    for (int i = 0; i < count; ++i) {
        const int id = static_cast<int>(yyc::CallReal(self, "instance_find", {double(kObjDungeonLantern), double(i)}));
        if (!IsLit(id)) continue;
        lit.push_back(id);
        if (std::find(g_litHere.begin(), g_litHere.end(), id) != g_litHere.end()) continue;
        yyc::CInstance* lantern = yyc::FindInstance(id);
        const float xy[2] = {static_cast<float>(yyc::GetBuiltinReal(lantern, yyc::va::YYVar_x)),
                             static_cast<float>(yyc::GetBuiltinReal(lantern, yyc::va::YYVar_y))};
        net::Send(kLanternLit, xy, sizeof(xy));
    }
    g_litHere = lit;
}

void ApplyLanternLit(yyc::CInstance* localPlayer, net::PeerId from, float x, float y) {
    const int count = static_cast<int>(yyc::CallReal(localPlayer, "instance_number", {double(kObjDungeonLantern)}));
    for (int i = 0; i < count; ++i) {
        const int id = static_cast<int>(yyc::CallReal(localPlayer, "instance_find", {double(kObjDungeonLantern), double(i)}));
        yyc::CInstance* lantern = yyc::FindInstance(id);
        if (lantern == nullptr || IsLit(id)) continue;
        const double dx = yyc::GetBuiltinReal(lantern, yyc::va::YYVar_x) - x;
        const double dy = yyc::GetBuiltinReal(lantern, yyc::va::YYVar_y) - y;
        if (std::sqrt(dx * dx + dy * dy) > kLanternMatch) continue;
        yyc::CInstance* puppet = puppet::Instance(from);
        if (!IsGuest() && puppet != nullptr) {
            puppet::BeginActing(from);  // as the guest: what it opens is the host's world, sent on as usual
            yyc::PerformEvent(lantern, puppet, yyc::kEvOther, yyc::kEvUser0 + 1);  // Other_11: E
            puppet::EndActing();
        } else {
            yyc::RValue one = yyc::Real(1);
            yyc::SetVar(id, kSlotLit, &one);
        }
        g_litHere.push_back(id);  // not news to send back
        Log("dungeons: lantern at (%.0f, %.0f) lit by player %u", x, y, from);
        return;
    }
}

double Distance(double x0, double y0, double x1, double y1) { return std::hypot(x1 - x0, y1 - y0); }

// A dead player gets up at the dungeon's way in, but the minecarts it rode stood at the far ends of their rails: it
// could not get back (playtest 9). Every cart here is the local player's (the others ride theirs on their own
// screens only), so each goes back to where the dungeon put it, its path turned the way it was then.
void ResetMinecarts(yyc::CInstance* localPlayer) {
    int moved = 0;
    const int count = static_cast<int>(yyc::CallReal(localPlayer, "instance_number", {double(kObjMinecart)}));
    for (int i = 0; i < count; ++i) {
        const int id = static_cast<int>(yyc::CallReal(localPlayer, "instance_find", {double(kObjMinecart), double(i)}));
        yyc::CInstance* cart = yyc::FindInstance(id);
        if (cart == nullptr) continue;
        const double sx = yyc::GetBuiltinReal(cart, kYYVarXstart), sy = yyc::GetBuiltinReal(cart, kYYVarYstart);
        if (Distance(yyc::GetBuiltinReal(cart, yyc::va::YYVar_x), yyc::GetBuiltinReal(cart, yyc::va::YYVar_y), sx, sy) <=
            kCartAtStart) {
            continue;
        }
        yyc::RValue value{};
        const double path = yyc::GetVar(id, kSlotPath, &value) && yyc::IsNumber(value) ? yyc::ToReal(value) : -1;
        yyc::Free(&value);
        if (path < 0 || yyc::CallReal(cart, "path_exists", {path}) == 0) continue;
        const double toFirst = Distance(yyc::CallReal(cart, "path_get_x", {path, 0}), yyc::CallReal(cart, "path_get_y", {path, 0}), sx, sy);
        const double toLast = Distance(yyc::CallReal(cart, "path_get_x", {path, 1}), yyc::CallReal(cart, "path_get_y", {path, 1}), sx, sy);
        if (toLast < toFirst) yyc::CallReal(cart, "path_reverse", {path});
        yyc::CallReal(cart, "path_start", {path, 0, 0, 1});  // to the path's start, path_position 0: E rides it again
        yyc::CallReal(cart, "path_end");
        yyc::SetBuiltinReal(cart, yyc::va::YYVar_x, sx);
        yyc::SetBuiltinReal(cart, yyc::va::YYVar_y, sy);
        ++moved;
    }
    if (moved > 0) Log("dungeons: %d minecart(s) back where they started", moved);
}

}  // namespace

void Install(bool (*isGuest)()) { g_isGuest = isGuest; }

bool InterceptRoomGoto(yyc::CInstance* self, int room) {
    if (!net::IsConnected() || self == nullptr) return false;
    const int current = CurrentRoom(self);
    const bool ours = IsDungeon(room) || (IsDungeon(current) && room == kRoomGame);
    if (!ours) return false;
    if (!IsGuest()) {
        const RoomMsg msg = Describe(self, room);
        net::Send(kGoRoom, &msg, sizeof(msg));
        Log("dungeons: the host goes from room %d to %d - the guests follow", current, room);
        return false;
    }
    if (g_following == room) {
        g_following = -1;
        Log("dungeons: following the host into room %d", room);
        return false;
    }
    const RoomMsg msg = Describe(self, room);
    net::Send(kAskRoom, &msg, sizeof(msg));
    Log("dungeons: asked the host to go from room %d to %d", current, room);
    return true;
}

int SharedRoom(yyc::CInstance* localPlayer) {
    if (IsGuest()) return g_guestRoom;
    const int place = CurrentPlace(localPlayer);
    return IsSharedPlace(place) ? place : kRoomGame;
}

void HostAnnounce(yyc::CInstance* self, int place) {
    const RoomMsg msg = Describe(self, place);
    net::Send(kGoRoom, &msg, sizeof(msg));
}

void HostAnnounceTo(yyc::CInstance* self, net::PeerId peer, int place) {
    const RoomMsg msg = Describe(self, place);
    net::SendTo(peer, kGoRoom, &msg, sizeof(msg));
}

void GuestAsk(yyc::CInstance* self, int place) {
    const RoomMsg msg = Describe(self, place);
    net::Send(kAskRoom, &msg, sizeof(msg));
}

bool Handle(const net::Message& message, yyc::CInstance* localPlayer, bool* stop) {
    if (message.type == kLanternLit) {
        float xy[2] = {};
        if (message.payload.size() == sizeof(xy)) {
            memcpy(xy, message.payload.data(), sizeof(xy));
            if (std::isfinite(xy[0]) && std::isfinite(xy[1])) ApplyLanternLit(localPlayer, message.from, xy[0], xy[1]);
        }
        return true;
    }
    if (message.type != kGoRoom && message.type != kAskRoom) return false;
    if (message.payload.size() != sizeof(RoomMsg)) return true;
    RoomMsg msg{};
    memcpy(&msg, message.payload.data(), sizeof(msg));
    const bool valid = IsSharedPlace(msg.room) && std::isfinite(msg.spawnX) && std::isfinite(msg.spawnY) &&
                       std::isfinite(msg.currentDungeon);
    if (!valid) return true;
    if (message.type == kAskRoom && !IsGuest()) {
        if (CurrentPlace(localPlayer) == msg.room) {
            const RoomMsg current = Describe(localPlayer, msg.room);
            net::SendTo(message.from, kGoRoom, &current, sizeof(current));
            return true;
        }
        Log("dungeons: guest %u asks to go to place %d - going", message.from, msg.room);
        if (!voidzone::HostGo(localPlayer, msg.room)) Go(localPlayer, msg);
        return true;
    }
    if (message.type == kGoRoom && IsGuest()) {
        g_guestRoom = msg.room;
        g_lastGo = msg;
        g_waitSteps = 0;
        g_guestRetries = 0;
        if (CurrentPlace(localPlayer) != msg.room) {
            if (!voidzone::GuestGo(localPlayer, msg.room)) {
                g_following = msg.room;
                Go(localPlayer, msg);
            }
            Log("dungeons: the host went to place %d - following", msg.room);
        }
        // The Void state belongs to one run. Leaving it must reset it even when a reconnect announcement
        // arrives after this guest has already returned to the world.
        if (msg.room == kRoomGame) voidzone::Reset();
        *stop = true;  // what comes after it is news of that place
    }
    return true;
}

void Tick(yyc::CInstance* localPlayer) {
    if (!IsDungeon(CurrentRoom(localPlayer)) || ++g_lanternSteps % kLanternEverySteps != 0) return;
    SendNewlyLit(localPlayer);
}

void GuestTick(yyc::CInstance* localPlayer) {
    if (CurrentPlace(localPlayer) == g_guestRoom) {
        g_guestRetries = 0;
        return;
    }
    if (++g_waitSteps < kRetrySteps) return;
    g_waitSteps = 0;
    if (yyc::CallReal(localPlayer, "instance_exists", {double(kObjTransition)}) != 0 ||
        yyc::CallReal(localPlayer, "instance_exists", {double(kObjZoneLoader)}) != 0) {
        return;
    }
    // Each retry reloads the dungeon and re-creates everything in it (playtest 11: ~230 chests in 100 s, then a
    // crash). Three failed tries mean the room cannot be reached; stay in the world rather than reload for ever.
    if (g_guestRetries >= kMaxGuestRetries) {
        if (g_guestRetries == kMaxGuestRetries) {
            g_guestRetries = kMaxGuestRetries + 1;
            Log("dungeons: place %d still not reached after %d tries - staying put", g_guestRoom, kMaxGuestRetries);
        }
        return;
    }
    ++g_guestRetries;
    Log("dungeons: still not in place %d - going again (%d/%d)", g_guestRoom, g_guestRetries, kMaxGuestRetries);
    if (voidzone::GuestGo(localPlayer, g_guestRoom)) return;
    g_following = g_guestRoom;
    Go(localPlayer, g_lastGo.room == g_guestRoom ? g_lastGo : RoomMsg{g_guestRoom, 0, 0, 0});
}

void DebugTick(yyc::CInstance* localPlayer, bool isHost) {
    static const int room = [] {
        char value[32] = {};
        return GetEnvironmentVariableA("COOP_DEBUG_DUNGEON", value, sizeof(value)) > 0 ? atoi(value) : 0;
    }();
    static const unsigned at = [] {
        char value[32] = {};
        if (GetEnvironmentVariableA("COOP_DEBUG_DUNGEON", value, sizeof(value)) == 0) return 0u;
        const char* comma = strchr(value, ',');
        return (comma != nullptr ? static_cast<unsigned>(atoi(comma + 1)) : 8u) * 60u;
    }();
    static unsigned steps = 0;
    if (!isHost || !IsDungeon(room) || !net::IsConnected()) return;
    ++steps;
    if (steps == at) {
        Log("dungeons: debug goes into room %d", room);
        Go(localPlayer, Describe(localPlayer, room));
    } else if (steps == at + 20 * 60) {
        Log("dungeons: debug goes back to the world");
        Go(localPlayer, Describe(localPlayer, kRoomGame));
    }
}

void OnRoomEntered(yyc::CInstance* localPlayer, int room) {
    g_guestRetries = 0;
    g_litHere.clear();  // what this room starts with is the same for everyone: lanterns lit from here on are news
    const int count = static_cast<int>(yyc::CallReal(localPlayer, "instance_number", {double(kObjDungeonLantern)}));
    for (int i = 0; i < count; ++i) {
        const int id = static_cast<int>(yyc::CallReal(localPlayer, "instance_find", {double(kObjDungeonLantern), double(i)}));
        if (IsLit(id)) g_litHere.push_back(id);
    }
    if (!IsDungeon(room)) return;
    g_entryRoom = room;
    g_entryX = yyc::GetBuiltinReal(localPlayer, yyc::va::YYVar_x);
    g_entryY = yyc::GetBuiltinReal(localPlayer, yyc::va::YYVar_y);
}

bool RespawnPoint(yyc::CInstance* localPlayer, double* x, double* y) {
    const int place = CurrentPlace(localPlayer);
    if (voidzone::IsVoidPlace(place)) return voidzone::StartPoint(place, x, y);  // its generation places the player
    if (!IsDungeon(place) || place != g_entryRoom) return false;
    *x = g_entryX;
    *y = g_entryY;
    if (IsDungeon(place)) ResetMinecarts(localPlayer);
    return true;
}

void Reset() {
    g_entryRoom = -1;
    g_following = -1;
    g_waitSteps = 0;
    g_guestRoom = kRoomGame;
    g_guestRetries = 0;
}

}  // namespace coop::dungeons
