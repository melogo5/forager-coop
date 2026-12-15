#include "progress.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <string>
#include <vector>

#include "MinHook.h"
#include "character.h"
#include "files.h"
#include "log.h"
#include "mutant.h"

namespace coop::progress {

namespace {

// Either way: u8 grid index, u16 width, u16 rows, then the cells column by column (f64 each). The receiver keeps
// the larger value of each cell: donations only ever add, so two donations within a second both stay (each side used
// to replace the whole thing with the other's, and one of them was lost - with its items already taken).
constexpr uint8_t kProgressGrid = 90;
constexpr uint8_t kMuseumStored = 115;   // host -> guest: u32 mask, bundles whose reward chest this guest opened
constexpr uint8_t kMuseumClaimed = 116;  // guest -> host: u32 mask, bundles whose reward chest it just opened
constexpr unsigned kEverySteps = 60;
constexpr int kMaxCells = 4096;
constexpr double kDsTypeGrid = 5;

// global.museumBundles: a column per bundle (objMuseumBundle `number`), 8 x 12 cells: rows 0..9 how many of the
// bundle's items are in (everyone sees these), row 10 a reward chest was made, row 11 it was opened. The last two
// are each player's own: a chest lives in the local copy of the museum (interiors.cpp), so one player's chest being
// made or opened says nothing about another's. A guest's opened ones are kept with its character on the host; the
// host's own are the saved grid's row. The museum's grid was taken for a ds_list until playtest 6, so the museum
// was never shared: ds_list calls on its id reached whatever list had the same number.
constexpr int kMuseumSharedRows = 10;
constexpr int kMuseumSpawnedRow = 10;
constexpr int kMuseumClaimedRow = 11;
constexpr int kMaxBundles = 32;  // a u32 mask in the messages

struct SharedGrid {
    const char* name;
    int slot;  // a global holding a ds_grid id (decompiled/code/var_slots.tsv)
    bool ownTail;  // the last rows are each player's own (the museum's chest marks)
};
constexpr SharedGrid kGrids[] = {
    {"museum", 0x68A, true},
};
constexpr size_t kGridCount = sizeof(kGrids) / sizeof(kGrids[0]);
constexpr size_t kMuseumGrid = 0;  // kGrids[0]

struct Cells {
    int width = 0, height = 0;  // the grid's size here
    int rows = 0;               // how many of its rows are shared
    std::vector<double> values;  // column by column, `rows` each
    bool operator==(const Cells& other) const {
        return width == other.width && rows == other.rows && values == other.values;
    }
};

Cells g_last[kGridCount];  // what both sides have, as far as this side knows
bool g_seen[kGridCount] = {};
double g_gridId[kGridCount] = {};
bool g_gridIdSet[kGridCount] = {};
unsigned g_steps = 0;
uint32_t g_claims = 0;      // guest: bundles whose reward chest this player already opened
bool g_claimsKnown = false;  // guest: the host has said which those are (its own, not the host's)

// The museum takes two of an item instead of one (QUESTIONS.md) - the donation is shared, so the price doubles.
// In the socket menu (objSocketMenu, owner = the museum) an item with fewer than two copies cannot be put in
// (the selection is dropped for that step); with two or more, RemoveItem takes two.
constexpr uint32_t kSocketMenuStep = 0x00E787F0;   // objSocketMenu Step_0: putting the selected item in
constexpr uint32_t kScriptRemoveItem = yyc::script::RemoveItem;
constexpr int kObjMuseum = 171;                     // decompiled/data/objects.tsv
constexpr int kObjMuseumBundle = 172;
constexpr int kSlotOwner = yyc::slot::owner;
constexpr int kSlotSelected = 0x7C7;
constexpr int kSlotInventory = 0x5A4;
constexpr int kMuseumCopies = 2;
yyc::EventFn g_origSocketStep = nullptr;
yyc::ScriptFn g_origRemoveItem = nullptr;
yyc::CInstance* g_player = nullptr;  // the local player, from Tick
int g_doubleRemove = 0;

double GridId(size_t i) {
    const yyc::RValue* id = yyc::GlobalVar(kGrids[i].slot);
    return id != nullptr && yyc::IsNumber(*id) ? yyc::ToReal(*id) : -1;
}

bool Exists(yyc::CInstance* self, double id) {
    if (id < 0) return false;
    yyc::RValue args[2] = {yyc::Real(id), yyc::Real(kDsTypeGrid)};
    yyc::RValue result{};
    yyc::CallBuiltin("ds_exists", self, 2, args, &result);
    const bool exists = yyc::ToReal(result) != 0;
    yyc::Free(&result);
    return exists;
}

double GridCall(yyc::CInstance* self, const char* builtin, std::initializer_list<double> values) {
    yyc::RValue args[4] = {};
    int argc = 0;
    for (const double v : values) args[argc++] = yyc::Real(v);
    yyc::RValue result{};
    yyc::CallBuiltin(builtin, self, argc, args, &result);
    const double value = yyc::IsNumber(result) ? yyc::ToReal(result) : NAN;
    yyc::Free(&result);
    return value;
}

// The grid's cells (the first `maxRows`, or all of them with -1); false if one is not a number (then it is not
// shared: a maximum of numbers would not do).
bool Read(yyc::CInstance* self, double id, Cells* cells, int maxRows = -1) {
    cells->width = static_cast<int>(GridCall(self, "ds_grid_width", {id}));
    cells->height = static_cast<int>(GridCall(self, "ds_grid_height", {id}));
    cells->rows = maxRows < 0 || maxRows > cells->height ? cells->height : maxRows;
    cells->values.clear();
    if (cells->width <= 0 || cells->height <= 0 || cells->width * cells->height > kMaxCells) return false;
    for (int x = 0; x < cells->width; ++x) {
        for (int y = 0; y < cells->rows; ++y) {
            const double v = GridCall(self, "ds_grid_get", {id, double(x), double(y)});
            if (!std::isfinite(v)) return false;
            cells->values.push_back(v);
        }
    }
    return true;
}

// The mutant: the whole grid shared again (and the chests' rows with it), as before the fix.
bool WholeGrid() { return Mutant("museum"); }

int GridColumns(yyc::CInstance* self, double id) {
    return static_cast<int>(GridCall(self, "ds_grid_width", {id}));
}

// The bundles whose reward chest this player opened here (a bit per bundle column).
uint32_t ClaimsHere(yyc::CInstance* self, double id) {
    const int columns = GridColumns(self, id);
    uint32_t mask = 0;
    for (int x = 0; x < columns && x < kMaxBundles; ++x) {
        if (GridCall(self, "ds_grid_get", {id, double(x), double(kMuseumClaimedRow)}) != 0) mask |= 1u << x;
    }
    return mask;
}

// This copy of the museum has no reward chest made yet: the bundles make them again where they are complete.
void ClearSpawned(yyc::CInstance* self, double id) {
    for (int x = 0, columns = GridColumns(self, id); x < columns; ++x) {
        GridCall(self, "ds_grid_set", {id, double(x), double(kMuseumSpawnedRow), 0});
    }
}

// A guest's own opened bundles in the grid here (the host's row is the host's own and is left alone on the host).
void StampClaims(yyc::CInstance* self, double id) {
    for (int x = 0, columns = GridColumns(self, id); x < columns; ++x) {
        const double claimed = x < kMaxBundles && ((g_claims >> x) & 1u) != 0 ? 1.0 : 0.0;
        GridCall(self, "ds_grid_set", {id, double(x), double(kMuseumClaimedRow), claimed});
    }
}

// Testing aid: COOP_DEBUG_MUSEUM=<bundle> puts one more of that bundle's first item in ~5 s in, as a donation would.
void DebugDonate(yyc::CInstance* self) {
    static const int bundle = [] {
        char value[16] = {};
        return GetEnvironmentVariableA("COOP_DEBUG_MUSEUM", value, sizeof(value)) > 0 ? atoi(value) : -1;
    }();
    if (bundle < 0 || g_steps != 300) return;
    const double id = GridId(0);
    if (!Exists(self, id)) return;
    const double count = GridCall(self, "ds_grid_get", {id, double(bundle), 0});
    GridCall(self, "ds_grid_set", {id, double(bundle), 0, (std::isfinite(count) ? count : 0) + 1});
    Log("progress: debug donated to museum bundle %d", bundle);
}

double ReadReal(int id, int slot, bool* ok) {
    yyc::RValue value{};
    *ok = yyc::GetVar(id, slot, &value) && (value.kind & yyc::kKindMask) == yyc::kReal;
    const double real = *ok ? value.real : 0;
    yyc::Free(&value);
    return real;
}

// How many of the selected inventory entry the player has, or -1 if the inventory is not laid out as expected
// (then the museum is left alone).
double SelectedCount(int playerId, double slot) {
    yyc::RValue inventory{};
    if (!yyc::GetVar(playerId, kSlotInventory, &inventory)) return -1;
    double count = -1;
    if ((inventory.kind & yyc::kKindMask) == yyc::kArray) {
        yyc::RValue entry = yyc::ArrayElement(&inventory, static_cast<int>(slot));
        if ((entry.kind & yyc::kKindMask) == yyc::kArray) {
            const yyc::RValue item = yyc::ArrayElement(&entry, 0);
            const yyc::RValue amount = yyc::ArrayElement(&entry, 1);
            if ((amount.kind & yyc::kKindMask) == yyc::kReal) count = amount.real;
            static bool reported = false;
            if (!reported) {
                reported = true;
                Log("progress: museum socket: slot %.0f holds item %.0f x%.0f", slot, yyc::ToReal(item), count);
            }
        }
    }
    yyc::Free(&inventory);
    return count;
}

void __cdecl SocketStepHook(yyc::CInstance* self, yyc::CInstance* other) {
    const int menu = static_cast<int>(yyc::GetBuiltinReal(self, yyc::va::YYVar_id));
    bool ok = false;
    const double owner = ReadReal(menu, kSlotOwner, &ok);
    yyc::CInstance* target = ok ? yyc::FindInstance(static_cast<int>(owner)) : nullptr;
    const int object = target != nullptr ? static_cast<int>(yyc::GetBuiltinReal(target, yyc::va::YYVar_object_index)) : -1;
    if (!net::IsConnected() || g_player == nullptr || (object != kObjMuseum && object != kObjMuseumBundle)) {
        g_origSocketStep(self, other);
        return;
    }
    const double slot = ReadReal(menu, kSlotSelected, &ok);
    const double count = ok && slot >= 0 ? SelectedCount(static_cast<int>(yyc::GetBuiltinReal(g_player, yyc::va::YYVar_id)), slot) : -1;
    if (count >= 0 && count < kMuseumCopies) {
        yyc::RValue none = yyc::Real(-1);
        yyc::SetVar(menu, kSlotSelected, &none);
        g_origSocketStep(self, other);
        yyc::RValue back = yyc::Real(slot);
        yyc::SetVar(menu, kSlotSelected, &back);
        return;
    }
    if (count >= kMuseumCopies) ++g_doubleRemove;
    g_origSocketStep(self, other);
    if (count >= kMuseumCopies) --g_doubleRemove;
}

yyc::RValue* __cdecl RemoveItemHook(yyc::CInstance* self, yyc::CInstance* other, yyc::RValue* result, int argc,
                                    yyc::RValue** args) {
    yyc::RValue* r = g_origRemoveItem(self, other, result, argc, args);
    if (g_doubleRemove > 0) {
        yyc::Free(r);
        r = g_origRemoveItem(self, other, result, argc, args);
        Log("progress: museum took a second %.0f", argc > 0 ? yyc::ToReal(*args[0]) : -1.0);
    }
    return r;
}

}  // namespace

bool InstallHooks() {
    const bool ok = MH_CreateHook(yyc::At<void*>(kSocketMenuStep), reinterpret_cast<void*>(&SocketStepHook),
                                  reinterpret_cast<void**>(&g_origSocketStep)) == MH_OK &&
                    MH_CreateHook(yyc::At<void*>(kScriptRemoveItem), reinterpret_cast<void*>(&RemoveItemHook),
                                  reinterpret_cast<void**>(&g_origRemoveItem)) == MH_OK;
    if (!ok) Log("progress: hooks failed");
    return ok;
}

// The museum's own rows in a fresh grid here: no chest made yet, and a guest's opened ones are its stored claims
// (the host's are in the world's save, the grid's row 11). A whole grid sent by an older host (or the mutant) is
// merged as it is: both its rows belong to whoever sent it.
void StartOwnRows(yyc::CInstance* self, size_t i, bool host) {
    if (kGrids[i].ownTail && !WholeGrid()) {
        const double id = GridId(i);
        ClearSpawned(self, id);
        if (!host && g_claimsKnown) StampClaims(self, id);
    }
    g_last[i] = Cells{};
    g_seen[i] = false;
}

void Tick(yyc::CInstance* localPlayer, bool host) {
    g_player = localPlayer;
    ++g_steps;
    DebugDonate(localPlayer);
    if (g_steps % kEverySteps != 0) return;
    for (size_t i = 0; i < kGridCount; ++i) {
        const double id = GridId(i);
        if (!Exists(localPlayer, id)) continue;
        if (!g_gridIdSet[i] || g_gridId[i] != id) {  // a new grid: a world loaded or a save took over
            g_gridIdSet[i] = true;
            g_gridId[i] = id;
            StartOwnRows(localPlayer, i, host);
        }
        // Guest: a chest opened here goes to the host, to be kept with this character (row 10 is ours too: the
        // bundle makes the chest when the museum is built, not from the save).
        if (kGrids[i].ownTail && !WholeGrid() && !host && g_claimsKnown) {
            const uint32_t claims = ClaimsHere(localPlayer, id);
            if (claims != g_claims) {
                g_claims = claims;
                if (net::Send(kMuseumClaimed, &claims, sizeof(claims))) {
                    Log("progress: museum rewards opened here: %u, sent", claims);
                }
            }
        }
        Cells cells;
        if (!Read(localPlayer, id, &cells, kGrids[i].ownTail && !WholeGrid() ? kMuseumSharedRows : -1)) {
            static bool reported = false;
            if (!reported) Log("progress: %s holds something other than numbers - not shared", kGrids[i].name);
            reported = true;
            continue;
        }
        if (!g_seen[i]) {  // the first look: both sides start from the same save
            g_last[i] = cells;
            g_seen[i] = true;
            continue;
        }
        if (cells == g_last[i]) continue;
        std::vector<uint8_t> payload(5 + cells.values.size() * sizeof(double));
        payload[0] = static_cast<uint8_t>(i);
        const uint16_t size[2] = {static_cast<uint16_t>(cells.width), static_cast<uint16_t>(cells.rows)};
        memcpy(payload.data() + 1, size, sizeof(size));
        memcpy(payload.data() + 5, cells.values.data(), cells.values.size() * sizeof(double));
        if (net::Send(kProgressGrid, payload.data(), payload.size())) {
            Log("progress: %s changed here (%dx%d), sent", kGrids[i].name, cells.width, cells.rows);
            g_last[i] = cells;
        }
    }
}

bool Handle(const net::Message& message, yyc::CInstance* localPlayer) {
    if (message.type == kMuseumStored) {  // host -> guest: this guest's own opened bundles
        if (message.from != net::kHostPeer || message.payload.size() != sizeof(uint32_t)) return true;
        uint32_t claims = 0;
        memcpy(&claims, message.payload.data(), sizeof(claims));
        g_claims = claims;
        g_claimsKnown = true;
        const double id = GridId(kMuseumGrid);
        if (localPlayer != nullptr && Exists(localPlayer, id)) {
            ClearSpawned(localPlayer, id);
            StampClaims(localPlayer, id);
        }
        Log("progress: this guest's museum rewards: %u", claims);
        return true;
    }
    if (message.type == kMuseumClaimed) {  // guest -> host: what it opened here, kept with its character
        if (message.from == net::kHostPeer || message.payload.size() != sizeof(uint32_t)) return true;
        uint32_t claims = 0;
        memcpy(&claims, message.payload.data(), sizeof(claims));
        const std::string name = character::HostGuestName(message.from);
        const std::wstring path = character::GuestDataFile(name, ".museum");
        if (path.empty()) return true;
        const std::string text = std::to_string(claims) + "\n";
        if (!files::WriteAtomic(path, reinterpret_cast<const uint8_t*>(text.data()), text.size())) {
            Log("progress: cannot keep guest '%s' museum rewards", name.c_str());
            return true;
        }
        Log("progress: kept guest '%s' museum rewards (%u)", name.c_str(), claims);
        return true;
    }
    if (message.type != kProgressGrid) return false;
    const auto& p = message.payload;
    if (p.size() < 5 || p[0] >= kGridCount) return true;
    const size_t i = p[0];
    uint16_t size[2] = {};
    memcpy(size, p.data() + 1, sizeof(size));
    const size_t count = static_cast<size_t>(size[0]) * size[1];
    if (count == 0 || count > kMaxCells || p.size() != 5 + count * sizeof(double)) {
        Log("progress: invalid museum grid rejected");
        return true;
    }
    Cells theirs{size[0], 0, size[1], std::vector<double>(count)};
    memcpy(theirs.values.data(), p.data() + 5, theirs.values.size() * sizeof(double));
    const double id = GridId(i);
    Cells here;
    if (!Exists(localPlayer, id) || !Read(localPlayer, id, &here)) return true;
    if (here.width != theirs.width || here.height < theirs.rows) {
        Log("progress: %s from the peer is %dx%d, here %dx%d - not taken", kGrids[i].name, theirs.width,
            theirs.rows, here.width, here.height);
        return true;
    }
    int raised = 0;
    for (int x = 0; x < here.width; ++x) {
        for (int y = 0; y < theirs.rows; ++y) {
            const size_t k = static_cast<size_t>(x) * theirs.rows + y;
            const double have = here.values[static_cast<size_t>(x) * here.rows + y];
            if (!std::isfinite(theirs.values[k]) || theirs.values[k] <= have) continue;
            GridCall(localPlayer, "ds_grid_set", {id, double(x), double(y), theirs.values[k]});
            ++raised;
        }
    }
    // What both have is the peer's grid: a cell only we raised (a donation of ours it has not heard of yet) differs
    // from it, so our next look sends it.
    g_last[i] = theirs;
    g_seen[i] = true;
    Log("progress: %s from the peer: %d cells raised here", kGrids[i].name, raised);
    return true;
}

void HostOnGuest(const std::string& name, net::PeerId peer) {
    uint32_t claims = 0;
    const std::wstring path = character::GuestDataFile(name, ".museum");
    if (!path.empty()) {
        std::ifstream in(path.c_str());
        unsigned long value = 0;
        if (in >> value) claims = static_cast<uint32_t>(value);
    }
    net::SendTo(peer, kMuseumStored, &claims, sizeof(claims));
    Log("progress: guest '%s' museum rewards: %u sent", name.c_str(), claims);
}

void MuseumBuilt(yyc::CInstance* localPlayer) {
    if (localPlayer == nullptr || WholeGrid()) return;
    const double id = GridId(kMuseumGrid);
    if (!Exists(localPlayer, id)) return;
    ClearSpawned(localPlayer, id);  // the chests of the old copy went with it; the bundles make them again
}

void Reset() {
    for (size_t i = 0; i < kGridCount; ++i) {
        g_last[i] = Cells{};
        g_seen[i] = false;
        g_gridId[i] = 0;
        g_gridIdSet[i] = false;
    }
    g_claims = 0;
    g_claimsKnown = false;
    g_player = nullptr;
}

}  // namespace coop::progress
