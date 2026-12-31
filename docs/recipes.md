# The recipes

The mod needs changed versions of some of the game's files: the levels with the partner's body and a co-op script in them, and the animation file with the partner's movements. It doesn't ship them, because they are mostly the game's own content. It ships recipes, and each player's PC makes the files from its own copy of the game.

`recipes/` holds them, and they go into the download as `coop\recipes\`:

| Path | What it makes |
|---|---|
| `animation.recipe` | the animation file with the partner's movements added |
| `ellen/`, `taylor/` | the files for one of the two bodies the partner can have |
| `<body>/body.src` | nothing by itself: it lists where in the game's files the body's model, textures and shaders are |
| `<body>/GLOBAL.recipe` | the texture set that every level shares, with the body's textures added |
| `<body>/<LEVEL>.recipe` | one level's files, with the body and the co-op script |

`src/core/gamedata.h` applies them: the animation file and the textures at the first start, a level when the game first loads it. The results go to `coop\gen\`, and `src/core/files.h` hands them to the game in place of its own. The game's own files are never changed.

A recipe is a list of steps: copy a range of the original, copy a range of the body, or write some bytes that come with the recipe (the co-op script and the changed tables). It names the size and SHA-1 of every original and every result. If an original isn't the one it was made for, nothing is built, and the mod tells the player to have the store verify the game's files.

## A recipe file

All numbers are little-endian.

| Field | Type |
|---|---|
| `AICOOP02` | 8 characters |
| number of files | u32 |
| the body's size, and its SHA-1 (zeros if no body is used) | u64, 20 bytes |
| for each file: | |
| its path below the game's folder, with backslashes | u16 length, characters |
| the original's size and SHA-1 | u64, 20 bytes |
| the result's size and SHA-1 | u64, 20 bytes |
| number of steps, number of bytes of its own | u32, u32 |
| the steps: kind (1 the original, 2 the body, 3 its own bytes), three zero bytes, length, offset | u8, 3 bytes, u32, u64 |
| its own bytes (a step may use some of them again) | |
| the SHA-1 of everything before it | 20 bytes |

## body.src

| Field | Type |
|---|---|
| `AIBODY01` | 8 characters |
| version (1), number of files, number of pieces | u32, u32, u32 |
| the body's size and SHA-1 | u64, 20 bytes |
| for each file: its path, its size | u16 length, characters, u64 |
| for each piece: the file's number, length, offset | u32, u32, u64 |
| the SHA-1 of everything before it | 20 bytes |

The body is the pieces one after the other.
