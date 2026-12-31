# How it works

An overview for programmers. Each file in `src/` begins with a description of its own part.

## The idea

Alien: Isolation is a single-player game, and nothing in it expects a second player. The mod is a `dxgi.dll` that the game loads in place of Windows' own. It hooks the game's functions while the game runs, and passes on what Windows' file is asked for.

Both players run the whole game, each with their own player, their own first-person view and their own copy of the level. The mod keeps the two worlds the same:

- **The partner** is an extra character in each game. The game takes it for a person without a mind of its own. It moves, aims and climbs as the other player does, a fraction of a second later.
- **One of the two is the host.** The host's Alien, androids and people decide what to do. In the other game, the client's, the same characters are copies: their own minds are switched off, and they repeat what the host's do.
- **The levels' scripts run in both games.** What one player does to the world, such as starting a generator, is passed on and happens in the other game too. What the host's characters do to the script (a door they open, a scene they finish) is repeated in the client's script.
- **Some steps of the story wait for both players:** a film that moves them somewhere else, the end of a level. If a scene takes the player's controls before that (a shuttle that shuts its door and flies off), the wait comes before the scene. Each game tells the other whether its player is ready, and the host lets both go on at the same moment (`src/world/waits.h`).
- **Damage** goes to whoever owns the victim. A hit on the partner's character is sent to the partner's game, where it hurts their player. A client's hit on an enemy is sent to the host.

The game's own code still has parts of a multiplayer mode that was never finished: characters that collect their own actions for sending, and an event system built to cross a network. The mod uses these where they are sound.

## The source

| Folder | What is in it |
|---|---|
| `src/coop.cpp` | the start, the settings, the main loop, the log's regular lines |
| `src/core` | what everything uses: addresses and hooks, the log, crash records, the game's threads, the files made from the player's copy |
| `src/net` | the lobby, the link through the relay (or Steam), the packets |
| `src/menu` | the Multiplayer pages in the game's own main menu |
| `src/partner` | the partner's character: its body, movement, items, wounds, hiding places and deaths |
| `src/npc` | the host's characters on the client: their actions, movement, weapons and senses |
| `src/world` | the level's script, doors, containers, items |
| `src/audio` | the voice chat, and the partner's sounds |
| `install` | the installers and updaters for Windows and Linux |
| `recipes` | how to make the changed game files: [recipes.md](recipes.md) |
| `server` | the co-op server: [its readme](../server/README.md) |
| `tests`, `tools` | [building.md](building.md) |

It's one program in one translation unit: `coop.cpp` includes the headers.

## The threads

The game runs its characters on several threads. A hook must never wait there, or the game stutters or hangs. So hooks only copy what they see into rings without locks, or act on what is already there. `EngineTick` (`src/core/tick.h`) runs once a frame on one of the game's threads and does what has to happen inside the game. The mod's own main loop, a separate thread, sends and receives.

## Addresses

The mod names the game's functions by their address in the Steam version. For the Epic version, `src/core/addr_epic.h` has the same places in its program, and `GameBase` (`src/core/base.h`) translates. Before a function is hooked, its first bytes are compared with what they should be. If they differ, the hook stays out and the log says so.

A handle (a number that names an entity of the level) is the same on both machines, because both load the same level. That is how the two games talk about the same door, character or script node.

## The link

Two games find each other through a small server by a lobby code, and then talk through Cloudflare's relay, encrypted with keys that only the two of them have. Each keeps two addresses there, because now and then the relay stops answering one of them. [The server's readme](../server/README.md) describes it.

Positions and poses are sent about 30 times a second, and only the newest counts. They're played back a moment behind the newest one, so that a late packet doesn't make anybody jump. Everything that must not get lost (an action, a hit, a door) goes over a reliable channel in order, with the time at which it happened.

## Files the game can't do without

The partner's body has to be part of a level's files, and so do the script nodes that pass on what a player does. The mod builds changed copies of the level files from the player's own and hands them to the game when it opens the originals. The originals stay as they are, and a normal start of the game doesn't use the copies.
