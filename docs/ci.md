# CI

No workflow here is given the game's files or any secret: everything the game
needs is built by the player, from their own discs, on their own PC or in
their own private copy of [aw-nx-builder](https://github.com/yassinsolim/aw-nx-builder).

| Workflow | When | What it does |
|---|---|---|
| `tests.yml` | every push and pull request | builds `tests/` on Ubuntu 24.04 and runs its checks with `ctest` (the durable write, the log's repeat counting, the block-compressed decoder, the version, adaptive mode, DemonWare) |
| `switch.yml` | every push and pull request, and by hand | refuses a tree with game files in it (`tools/check_no_game_files.py`), checks the scripts and workflows parse, builds the launcher (`aw-nx.nro`) in devkitPro's `devkita64` image, and runs `switch/setup.sh` with devkitPro from that image up to where it checks the disc's executables: it downloads the NVK SDK and must refuse a file that is not an XEX |
| `release.yml` | a `v*.*.*` tag | checks the tag against `switch/VERSION`, builds the launcher and makes a **draft** release with it as `aw-nx.nro` and that version's section of `CHANGELOG.md` as the notes. Nothing is public, and the Discord announcement (`announce-release.yml`, which a published release triggers) is not sent, until the draft is published by hand: `gh release edit <tag> --draft=false --latest` |

The NVK SDK (`aw-nx-nvk-sdk-<mesa>.tar.xz`, Mesa NVK built for Horizon by
`switch/build_mesa.sh`) is a prerelease of its own, `nvk-sdk-<mesa>` (`-2` and
so on after it for a newer patch on the same Mesa commit), made by hand;
`switch/setup.sh` downloads it by that name and checks its SHA-256. A
change to `switch/patches/mesa-mw2nx.patch` reaches a player's build only once
an SDK made with it is published and `setup.sh` names it; until then
`--build-mesa` has it, and the runtime asks the driver it is linked with
(`vk::pipeline::DriverTakesHandles`) and does without.

Run the host checks locally with:

```sh
sudo apt-get install -y ninja-build libvulkan-dev
cmake -S tests -B build-tests -G Ninja
cmake --build build-tests
ctest --test-dir build-tests --no-tests=error --output-on-failure
```
