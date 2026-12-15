# The museum's bundle reward chests (playtest: these went to the host only - a rejoin of the guest lost them too).
# Each player gets its own reward chest for a completed bundle, inside its own copy of the museum; a chest opened by
# one player is that player's mark and says nothing about another's, and the guest's opened bundles are kept with its
# character on the host. Mutant twin: -Mutant museum (the whole grid shared again, as before the fix) must FAIL.
# Usage: museum_rewards.ps1 [-Mutant museum] [-HostSlot 5]
param([string]$Mutant = '', [int]$HostSlot = 5)
$ErrorActionPreference = 'Stop'
Set-Location (Split-Path (Split-Path $PSScriptRoot))
. (Join-Path $PSScriptRoot 'lib.ps1')

$hostEnv = @{COOP_DEBUG_ROOM = '24'; COOP_DEBUG_ROOM_AT = '10'}
$guestEnv = @{COOP_DEBUG_ROOM = '24'; COOP_DEBUG_ROOM_AT = '10'}
if ($Mutant) {
  $hostEnv += @{COOP_DEBUG_MUTANT = $Mutant}
  $guestEnv += @{COOP_DEBUG_MUTANT = $Mutant}
}
$pair = StartPair -Slot $HostSlot -HostEnv $hostEnv -GuestEnv $guestEnv
$h = $pair.Host; $g = $pair.Guest
"HOST=$h GUEST=$g mutant=$Mutant"

function WaitFor([scriptblock]$condition, [int]$seconds = 15) {
  for ($i = 0; $i -lt $seconds; $i++) { if (& $condition) { return $true }; Start-Sleep 1 }
  return $false
}
function CountLog([int]$game, [string]$pattern) {
  $log = "$GameDir\coop_native_$game.log"
  if (-not (Test-Path $log)) { return 0 }
  @(Select-String -Path $log -Pattern $pattern).Count
}
function WaitCount([int]$game, [string]$pattern, [int]$above, [int]$seconds) {
  for ($i = 0; $i -lt $seconds; $i++) {
    if ((CountLog $game $pattern) -gt $above) { return $true }
    Start-Sleep 1
  }
  return $false
}
function Grid([int]$game) { [int](Ask $game 'global 0x68A') }
function Cell([int]$game, [int]$x, [int]$y) { [double](Ask $game "call ds_grid_get $(Grid $game) $x $y") }
function SetCell([int]$game, [int]$x, [int]$y, [double]$value) {
  Ask $game "call ds_grid_set $(Grid $game) $x $y $value" | Out-Null
}
# The reward chests of `bundle` here: id and where it stands (chests away from the player sleep, so get them awake).
function RewardChestsOf([int]$game, [int]$bundle) {
  $list = Ask $game 'woken 150 list 150'
  $out = @()
  foreach ($m in [regex]::Matches($list, '(\d+) ([-\d.]+) ([-\d.]+);')) {
    $id = [int]$m.Groups[1].Value
    if ((Ask $game "var $id 0x129") -eq "$bundle") {
      $out += [pscustomobject]@{ Id = $id; X = [double]$m.Groups[2].Value; Y = [double]$m.Groups[3].Value }
    }
  }
  return $out
}
function InMuseum($chest) {
  return $null -ne $chest -and $chest.X -ge 1700 -and $chest.X -le 1700 + 416 -and $chest.Y -ge 300 -and
    $chest.Y -le 300 + 416
}
$ctl = Join-Path $PSScriptRoot 'gamectl.ps1'
function Click([int]$id, [string]$at) {
  & $ctl -GamePid $id -Click $at -HoldMs 400 | Out-Null; Start-Sleep -Milliseconds 400
  & $ctl -GamePid $id -Click $at -HoldMs 150 | Out-Null
}
# The guest saves and exits to the menu, joins again, and goes into its museum (the room is built by the mod inside
# the world room: room_goto 24 goes there). Every step is checked and retried: a click can land before a menu is up.
function RejoinGuest([int]$game) {
  $left = CountLog $game 'session: left the host'
  & $ctl -GamePid $game -Key Esc | Out-Null; Start-Sleep 1
  for ($i = 0; $i -lt 3 -and [int](Ask $game 'count 238') -eq 0; $i++) {   # parMenu: the player's menu, open here?
    & $ctl -GamePid $game -Key Esc | Out-Null; Start-Sleep 1
  }
  if ([int](Ask $game 'count 238') -eq 0) { "guest ${game}: the player menu did not open" ; return $false }
  Click $game '825,60'; Start-Sleep 1                 # the last tab
  for ($i = 0; $i -lt 3 -and (CountLog $game 'session: left the host') -eq $left; $i++) {
    Click $game '930,505'                             # save and exit to menu
    for ($w = 0; $w -lt 10 -and (CountLog $game 'session: left the host') -eq $left; $w++) { Start-Sleep 1 }
  }
  if ((CountLog $game 'session: left the host') -eq $left) { "guest ${game}: did not leave to the menu" ; return $false }
  Start-Sleep 3
  Click $game '1060,335'; Start-Sleep 3               # COOP in the main menu
  $joins = CountLog $game 'session: joining'
  for ($i = 0; $i -lt 20; $i++) {
    if ((CountLog $game 'session: joining') -gt $joins) { break }
    & $ctl -GamePid $game -Click '995,205' -HoldMs 150 | Out-Null; Start-Sleep 2   # JOIN
  }
  if ((CountLog $game 'session: joining') -eq $joins) { return $false }
  $puppets = CountLog $game 'puppet: objPlayer'
  if (-not (WaitCount $game 'puppet: objPlayer' $puppets 60)) { return $false }
  $rooms = CountLog $game 'interiors: in room 24 inside the world room'
  Ask $game 'call room_goto 24' | Out-Null
  return (WaitCount $game 'interiors: in room 24 inside the world room' $rooms 30)
}

Check 'the host went into the museum' (WaitLog $h 'interiors: in room 24 inside the world room' 60)
Check 'the guest went into the museum' (WaitLog $g 'interiors: in room 24 inside the world room' 60)
Start-Sleep 2

# A bundle nobody has completed or claimed yet (test runs leave the earlier ones claimed; the test lets go of its
# bundle at the end, so the same slot can run it again).
$bundle = -1
for ($c = 0; $c -lt 8; $c++) {
  if ((Cell $h $c 10) -eq 0 -and (Cell $h $c 11) -eq 0 -and (Cell $g $c 10) -eq 0 -and (Cell $g $c 11) -eq 0 -and
      @(RewardChestsOf $h $c).Count -eq 0 -and @(RewardChestsOf $g $c).Count -eq 0) { $bundle = $c; break }
}
Check "there is a bundle to complete (bundle $bundle)" ($bundle -ge 0)
if ($bundle -lt 0) { Done }

# The donations: the host fills all ten item rows of the bundle (the guest hears of them and fills its own too).
for ($r = 0; $r -lt 10; $r++) { SetCell $h $bundle $r 1000 }
Check 'the donations reached the guest' (WaitFor { (Cell $g $bundle 0) -eq 1000 } 10)

$hostHas = WaitFor { @(RewardChestsOf $h $bundle).Count -ge 1 } 20
$guestHas = WaitFor { @(RewardChestsOf $g $bundle).Count -ge 1 } 20
Check "the host got a reward chest for bundle $bundle" $hostHas
Check "the guest got its own reward chest for bundle $bundle" $guestHas
$hostChest = @(RewardChestsOf $h $bundle) | Select-Object -First 1
$guestChest = @(RewardChestsOf $g $bundle) | Select-Object -First 1
Check "the host's chest is inside the museum ($($hostChest.X), $($hostChest.Y))" (InMuseum $hostChest)
Check "the guest's chest is inside the museum ($($guestChest.X), $($guestChest.Y))" (InMuseum $guestChest)
Check "both copies mark their own chest as made (host $(Cell $h $bundle 10), guest $(Cell $g $bundle 10))" `
  ((Cell $h $bundle 10) -eq 1 -and (Cell $g $bundle 10) -eq 1)

# The host opens its chest with its own key: its mark only; the guest's chest is still there for the guest.
Ask $h 'script 0x006ac690 110' | Out-Null
if ($hostHas) { Ask $h "woken 150 event $($hostChest.Id) 7 11" | Out-Null }
Check 'the host opened its reward chest (its own mark, row 11 = 1)' (WaitFor { (Cell $h $bundle 11) -eq 1 } 5)
Check "the host's opened mark did not reach the guest's grid (row 11 = $(Cell $g $bundle 11))" ((Cell $g $bundle 11) -eq 0)
Check 'the guest still has its own reward chest (the host opening does not take it)' (@(RewardChestsOf $g $bundle).Count -ge 1)

# The host's opened mark does not count for the guest after a rejoin: its own list of opened bundles is empty.
Check 'the guest is back in the host world and its museum after rejoining' (RejoinGuest $g)
$guestAgain = WaitFor { @(RewardChestsOf $g $bundle).Count -ge 1 } 20
Check "after the rejoin the guest still gets its own reward chest (the host's opened one is not its)" $guestAgain
Check "the guest's grid says the reward is still open here (row 11 = $(Cell $g $bundle 11))" ((Cell $g $bundle 11) -eq 0)
$guestChest2 = @(RewardChestsOf $g $bundle) | Select-Object -First 1
Ask $g 'script 0x006ac690 110' | Out-Null
if ($guestAgain) { Ask $g "woken 150 event $($guestChest2.Id) 7 11" | Out-Null }
Check 'the guest opened its chest after the rejoin (row 11 = 1)' (WaitFor { (Cell $g $bundle 11) -eq 1 } 5)
Start-Sleep 2
$claimsFile = Join-Path $env:LOCALAPPDATA "Forager\saveData$HostSlot\coop_guests\Regress.museum"
$claims = if (Test-Path $claimsFile) { [int]((Get-Content $claimsFile -Raw).Trim()) } else { -1 }
Check "the host kept the guest's opened bundle (file says $claims, bundle bit $($claims -band (1 -shl $bundle)))" `
  ($claims -ge 0 -and ($claims -band (1 -shl $bundle)) -ne 0)

# Claimed once: after another rejoin the guest has no reward chest for the bundle any more.
Check 'the guest is back in the host world and its museum again' (RejoinGuest $g)
Start-Sleep 3
Check "the guest has no second reward chest for the bundle after rejoining (claimed once)" (@(RewardChestsOf $g $bundle).Count -eq 0)
Check "the guest's grid still has the bundle claimed here (row 11 = $(Cell $g $bundle 11))" ((Cell $g $bundle 11) -eq 1)

# Let go of the bundle: the test slot can run this again (the donations and both players' marks go).
foreach ($game in $h, $g) {
  for ($r = 0; $r -lt 12; $r++) { SetCell $game $bundle $r 0 }
}
Start-Sleep 2

Check 'no GML errors' (-not ((Get-Item "$env:LOCALAPPDATA\Forager\error.log" -ErrorAction SilentlyContinue).LastWriteTime -gt (Get-Process -Id $h).StartTime))
Done
