# Online deathmatch (lockstep over a lobby server)

Two to four players, each on their own machine (a Pi Zero 2 W or a PC), play the normal GoldenEye
multiplayer deathmatch against each other. Everybody runs the whole game; only the controller
inputs travel over the network (deterministic lockstep). Nothing from the ROM is sent.

## Playing

1. Mode select (after the file select): the third row, **ONLINE**. It does not need a second
   local controller. The multiplayer row (local split screen) is unchanged.
2. **Name**: up/down changes the last letter, right adds a letter, left deletes one, A connects,
   B goes back. The name is kept in `Net.Name`.
3. **Lobbies**: `CREATE A LOBBY`, `REFRESH` and the lobbies the server knows (host, players, open
   or playing). The list refreshes itself every 2 s. A joins, B leaves the screen.
4. **Lobby**: the members with HOST / READY marks. The host edits LEVEL, LENGTH, WEAPONS and MODE
   (left/right or A) and chooses START once everybody else is READY. A guest picks a CHARACTER and
   presses A for READY. Everybody plays full screen (their own view); the other players' views
   are still computed, hidden.
5. After the match (time or score limit, normal results screen) everybody lands in the lobby
   again ("MATCH OVER"); the host's END sends the lobby back to open. B leaves the lobby.
6. If a player drops, the connection is lost or the machines disagree, the match ends for
   everybody and each player sees the lobby list with a short message ("A PLAYER LEFT",
   "CONNECTION LOST", "OUT OF SYNC", "A PLAYER STOPPED ANSWERING").

Everything is controller only (D-pad or stick, A, B).

## Configuration (`ge007.ini`)

```
[Net]
Name = FRED               ; <= 15 chars, default: the host name
Server = pi.munden.org    ; the lobby/relay server
Port = 27007
```

## How it works

* `port/include/net.h`, `port/src/net.c`: client of the lobby server (`pilobby`): one TCP
  connection, non-blocking, `netPump()` every frame. The server lists/creates/joins lobbies,
  relays settings, READY, START (with a random seed) and the per-frame INPUT messages in a
  single global order, and tells everybody about a DROP.
* `port/src/netplay.c`: the match. A fixed 60 Hz step (`frameDelta` game ticks per net frame,
  default 2), `inputDelay` net frames of input delay (default 3). Every net frame each machine
  sends its pad (stick, buttons) for frame F+delay plus a hash of the game state before frame F.
  The frame loop of `boss.c` calls `portNetFrame()`, which waits (bounded: 20 s) until all pads
  for F are there, compares hashes, and steps the game with the shared pads (`joySetPlaybackFunc`).
  The frame counters are canonical, both random generators start from the lobby seed, options that
  change simulation (look, auto-aim, ...) are pinned for the match.
* The state hash covers player positions, health, scores, the clock and both RNG states every
  frame, and a deep hash (props, chrs) every 16th frame.
* The local player's pane is shown full screen (`gfx_set_present_pane`, presentation only), so
  every machine still computes all panes identically.
* A player that leaves the stage normally sends a BYE first; any other loss of a player ends the
  match (`abortMatch`). Until then a dropped player's pad is neutral from the first missing frame,
  the same frame on every machine.
* `port/src/netmenu.c` + `src/game/front.c` (`MENU_ONLINE`, `#ifdef PORT`): the screens above.

Levels offered: Temple, Complex, Caves, Library, Basement, Stack (those with converted multiplayer
setups, `Ump_setup*Z`; the converter is `tools_pc/d88_emit.py`, the copy that the Pi bundle ships is
`bundle/prepare-assets/d88_emit.py`). Modes: normal, The Man With the Golden Gun, License to Kill.
Teams, flag tag and the other scenarios are not offered.

## Testing

* `tools_pc/net/nettest.sh N dir`: private `pilobby` + N instances (1 host, N-1 joiners via the
  headless walker `GE_NETTEST=host|join`), bot or scripted pads, prints `NETFINAL` hashes.
  Knobs: `GE_NETBOT`, `GE_NETSTAGE`, `GE_NETWPN`, `GE_NETFAST`, `GE_NETMAXFRAMES`, `GE_NETSKIP`
  (jump the match clock), `GE_NETDUEL`/`GE_NETDUELDIST` (two or more players placed face to face
  and fighting, so damage, deaths, scores and respawns are covered by the hash),
  `GE_NETCORRUPT` (flip an RNG bit on one machine to provoke a desync).
* `tools_pc/net/menutest.sh N dir`: drives the lobby screens with `GE_INPUTSCRIPT` pads, own Xvfb
  per instance, screenshots at given times, `KILLAT=<instance>:<s>` to simulate a drop.
  `GE_NETMENU=1` jumps to the lobby screens, `2` to the mode select.
* `tools_pc/net/mptest.sh`: offline split screen with scripted pads (no network).

## Builds

Everybody in a lobby must run the same build (the build id, a hash of version + ROM id + sim version, is
checked by the server). `GE_NETBUILDID=<hex>` forces an id for dev tests only. An x86-64 and an arm64
build stayed in step for 1200 frames when forced to the same id (D333); `tools_pc/net/nettest.sh` takes
`GE_BIN_<k>` per instance, and `GE_DBG`-free arm64 runs go through a qemu wrapper as `GE_BIN`.

## Known problems

* Intermittent crash after a death near an armour pickup (D332), not fixed.
* Not measured on the device: frame time, input feel, audio.

## Findings

D323-D333 in `docs/dev/findings.md`.
