#!/bin/bash
# Starts Alien: Isolation in co-op on Linux and Steam Deck. In Steam: Alien: Isolation > Properties > General > Launch options:
#     "<the game's folder>/coop/coop_launch.sh" %command%
# (`python3 coop/coop.py install` prints that line.) It gets a newer build of the mod first, if there is one. Without a whole build
# the game starts without co-op, and coop/logs/update.log says why.
coop="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
mkdir -p "$coop/logs"
(unset LD_PRELOAD; exec python3 "$coop/coop.py" play) >"$coop/logs/update.log" 2>&1 && set -- "$@" -coop
export WINEDLLOVERRIDES="${WINEDLLOVERRIDES:+$WINEDLLOVERRIDES;}dxgi=n,b"
exec "$@"
