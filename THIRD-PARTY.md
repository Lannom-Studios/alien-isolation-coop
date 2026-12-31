# Third-party code

| What | Used for | Licence | Where |
|---|---|---|---|
| [MinHook](https://github.com/TsudaKageyu/minhook) | hooking the game's functions | BSD 2-Clause | `third_party/minhook` |
| [Monocypher](https://monocypher.org) | the link's encryption | CC0 or BSD 2-Clause | `third_party/monocypher` |
| [Opus](https://opus-codec.org) | the voice chat's codec | BSD 3-Clause | fetched by `tools/third_party.py` |
| [RNNoise](https://github.com/xiph/rnnoise) | taking the noise out of the microphone | BSD 3-Clause | fetched by `tools/third_party.py` |
| [stb_vorbis](https://github.com/nothings/stb) | playing the game's own sounds | MIT or public domain | `third_party/stb` |
| [ww2ogg](https://github.com/hcs64/ww2ogg) | its table of codebooks, for the same | BSD 3-Clause | `third_party/ww2ogg` |
| [libjuice](https://github.com/paullouisageneau/libjuice) | the relay in the tests; not part of the mod | MPL 2.0 | `third_party/libjuice` |
| Steamworks SDK | talking to Steam, with the Steam version | Valve's SDK agreement | not included, see [building](docs/building.md) |

The download has the licences of what is in `dxgi.dll` in `coop\LICENSES.txt`.

What is known about the game's file formats comes to a large part from [CathodeLib](https://github.com/OpenCAGE/CathodeLib) and [OpenCAGE](https://github.com/MattFiler/OpenCAGE) (both MIT).
