# Forager Coop — native patch

A `version.dll` proxy for the Forager game folder. It forwards calls to the system `version.dll` and uses MinHook to intercept game functions. See the [native implementation specification](../docs/coop/SPEC.md).

## Build and install

Visual Studio Build Tools with the C++ workload and the x86 toolset are required.

```powershell
powershell -File native\build.ps1            # -> native\build\version.dll
powershell -File native\build.ps1 -Install   # also copies the DLL into the game folder
```

To uninstall, delete `version.dll` from the game folder. The log file, `coop_native_<pid>.log`, is written there too.

## Playing

Both players must be on the same network (LAN, Hamachi, or Radmin), and both must have `version.dll` installed.

1. **Host:** Main menu → **COOP** → **CREATE** → choose a save or select **+** to create a new world. The server starts when the host enters the world (TCP 7790) and is advertised on the local network (UDP 7791).
2. **Guest:** Main menu → **COOP** → enter a name in the **NAME** field → select the host from the server list → **JOIN**. If the server is not visible, enter the host's IP address in the **IP** field and select **CONNECT**. The host's world loads automatically into a temporary guest save slot. The guest's character is stored by the host under the guest's name.
3. **Leaving the session:** The guest selects **Save and exit to menu**, then selects **JOIN** again to reconnect; restarting the game is not required. When the host selects **Save and exit to menu**, the guest returns to the main menu too, and both players can start a new session. If the host disappears because the game crashes or the connection is lost, the guest returns to the menu after the timeout.
4. **Islands:** The host purchases islands from the **BUY LAND** tab, and each purchased island appears for both players. The host controls the shared time of day and weather. Each player has their own skills; both receive a skill point for each increase in the shared level. Buildings unlocked by either player's skills can be built by both players.

Windows Firewall may ask for permission for Forager the first time it starts. Allow the connection.

See [project status](../docs/coop/STATUS.md) for details on what is and is not synchronized.

The Humble Bundle and HopFrog intro screens are skipped at startup when `coop_skip_intro.txt` exists next to `Forager.exe` (its contents do not matter; delete the file to restore the intro screens) or when the `COOP_SKIP_INTRO` environment variable is set. `build.ps1 -Install` and `tools\gametest\install.ps1` create this file automatically.

The following launch arguments are available for debugging: `-coop host 7790` and `-coop join <IP> 7790`.

The DLL installs hooks only when `Forager.exe` is the supported build (PE timestamp `0x60148428`). On other builds, it only forwards calls and logs that the build is unsupported.

## Components

- `src/dllmain.cpp` — `version.dll` proxy and startup.
- `src/yyc.h`, `src/yyc.cpp` — GameMaker runtime helpers: RValue, addresses, built-in function calls, and variables.
- `src/menu.cpp` — COOP button in the main menu and co-op screen (server list, CREATE, and IP connection).
- `src/gui.cpp` — drawing and input layered over GML functions.
- `src/lan.cpp` — server discovery: UDP announcements to the broadcast addresses of all adapters.
- `src/session.cpp` — session host/guest roles, player state (including held items), respawning instead of game over, an unpaused menu, and session shutdown (return to menu or missing host).
- `src/puppet.cpp` — the other player represented as an `objPlayer` with its normal logic disabled.
- `src/world.cpp` — sends the host's world to the guest; the guest uses temporary save slot 99.
- `src/sync.cpp` — world objects: creation and destruction, guest hits and XP, resources collected directly into inventory, guest building placement, and health bars.
- `src/mobs.cpp` — enemies: position updates from the host; the host does not deactivate the world around the guest.
- `src/character.cpp` — guest character persistence by name on the host (`saveData<N>/coop_guests/`).
- `src/storage.cpp` — shared chests and locking while a chest is open.
- `src/land.cpp` — island purchases (host only) with a shared generation seed.
- `src/clock.cpp` — time of day and weather controlled by the host.
- `src/unlocks.cpp` — buildings unlocked by the host are unlocked for the guest too.
- `src/net.cpp` — TCP networking: receive thread and frames formatted as `[u32 size][u8 type][data]`, up to 8 MiB.
- `src/intro.cpp` — skips startup intro screens when `coop_skip_intro.txt` is present.
- `src/crash.cpp` — writes the GML stack to the log after a crash.
- `src/trace.cpp` — development tracer: intercepts functions listed in `coop_trace.txt` (next to `Forager.exe`; one `name<TAB>VA` entry per line, as in `decompiled/code/index.tsv`) and logs GML call chains.
- `src/log.cpp` — logging.
- `third_party/minhook` — MinHook v1.3.4 (BSD-2).
