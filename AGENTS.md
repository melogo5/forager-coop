# Project instructions

## In-game text is lowercase

Every string the game draws must be written in lowercase. The Forager font draws lowercase letters as capitals and
uses the uppercase codes (`A`-`Z`) for icons (coins, timers, keys...), so `"Ready"` shows an icon in place of `R`.
This covers `draw_text` in `mods/ForagerCoop/Main.gml.in`, strings passed to game scripts (dialogue bubbles via
`stations::Say`, a button's `text` variable) and anything else that reaches the game font. `gui::Text` in
`native/src/gui.cpp` lowercases its input itself, so it is the safe way to draw from native code; any other path
(a new `draw_text*` call, a string handed to a game script or object) must get lowercase text. Log and console messages
(`Log`, `Trace`) and Steam Workshop/README texts are not affected.

## Releases

Releasing a version (tag, GitHub release, Steam Workshop upload, folders, troubleshooting): follow
`.Codex/RELEASE.md`. Upload to Steam only with SteamCMD and `G:\SteamCMD\forager-workshop\item.vdf` (Workshop
item 3831217775), never as a new item.

## The mod can be installed in two ways, in two places

1. **`version.dll` next to `Forager.exe`** (`Z:\SteamLibrary\steamapps\common\Forager`). This is the dev install:
   `native\build.ps1 -Install` copies it there.
2. **The Steam Workshop mod** (`mods/ForagerCoop`). Building it produces the co-op DLL; the mod puts it into
   `%LOCALAPPDATA%\Forager` (`ForagerCoop-<hash>.dll`, the bridge `catch_error.dll`, `ForagerCoop-current.txt`,
   `ForagerCoop-*.ready`), and the game loads it through `catch_error.dll`.

Before running or testing the game, check both places, so that two copies (possibly different versions) never
load at once. In particular, an old bridge (`ForagerCoopWorkshop v1`) loads its own copy even when `version.dll`
is present: two debug ports in one process, and the old one answers. For a dev run with `version.dll`, rename
`%LOCALAPPDATA%\Forager\catch_error.dll` (e.g. to `catch_error.dll.off`) for the run, and put it back afterwards.
