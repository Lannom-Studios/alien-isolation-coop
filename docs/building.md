# Building the mod

Read the [licence](../LICENSE) first: you may build the mod for yourself, but not pass on changed versions.

## What you need

- Windows, and Visual Studio 2022 or newer (or its Build Tools) with **Desktop development with C++**. The mod is a 32-bit program, like the game.
- Python 3.12 or newer, on the path as `python`.
- The Steamworks SDK. Valve doesn't allow others to pass it on. Download it from [partner.steamgames.com](https://partner.steamgames.com/downloads/list) with a free account and unpack it so that `third_party\steamworks\public\steam\steam_api.h` exists.

## Build

```
src\build.cmd
```

This makes `build\dxgi.dll`. The first time, it also fetches and builds two audio libraries (`tools\third_party.py`). The build's number is in the file `VERSION`. Two players need the same one.

To try it, first install a release, then copy your `dxgi.dll` over the one next to `AI.exe` and set `auto_update = 0` in `coop\coop.ini`. Otherwise the next start puts the release's file back.

`src\build.cmd test` makes a variant for tests that a script runs. It never opens a microphone, writes its log to `C:\tmp\coop_console.log`, and has switches in memory with which the script can place the camera.

## The download

```
python tools\package.py 45 build\dxgi.dll
```

This puts the installers (`install`), the recipes (`recipes`) and your `dxgi.dll` into one zip in `out`. Add `--edition telemetry` for a DLL from the branch `telemetry`.

`python tools\publish.py` does all of this for both editions, each from its branch, and with `--release` it publishes them on GitHub.

## Tests

They need no game. For the first one, run `npm ci` in `server` once (it needs Node.js).

| Command | What it tests |
|---|---|
| `tests\link\build.cmd`, then `python tests\link\run.py` | the server, the lobbies, the link on good and bad networks, the installers, the reports of the telemetry edition |
| `wsl python3 tests/link/linux.py` | the Linux installer and launcher |
| `tests\wait\build.cmd` | what waits for both players: the rule on two simulated machines |
| `python tests\menu\menu_text.py` | every Multiplayer page, and whether each text fits |
| `python tests\voice\voicetest.py` | the voice chat, with computer-made speech |

`python tests\link\online.py` tests against the real server and uses a little of its free traffic, so please run it rarely.

## The code's style

`.clang-format` has it for the C++ code, and `ruff format` with 120 columns does it for Python.
