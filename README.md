# Bulwark Editor SDK

Standalone visual editor and tooling SDK for the [Bulwark Engine](thirdparty/bulwark-engine) (`sokkycakes/godot` editor core + native C Bulwark bridge).

## Download Prebuilt Releases

Zero-setup portable builds (with bundled Godot 4.5.2 runtime, native libraries, UI, and a ready-to-open `sample_game/`) are published on GitHub:

- **GitHub Releases**: https://github.com/sokkycakes/bulwark-editor/releases
  - **Windows (`x86_64`)**: `bulwark-editor-windows-x86_64.zip` — extract and run `bulwark-editor.exe`
  - **Linux (`x86_64`)**: `bulwark-editor-linux-x86_64.tar.gz` — extract and run `./bulwark-editor`
- **GitHub Actions CI Artifacts**: https://github.com/sokkycakes/bulwark-editor/actions — open the latest **Bulwark Editor CI** run to download the `bulwark-editor-bundles` artifact from every commit.

Designed as a unified SDK environment (like Hammer / Source SDK / Halo Editing Kit):
- Launches directly into the Bulwark Editor workspace without Godot's Project Manager or `res://` / `.tscn` project pollution.
- Edits `.scene`, `.prefab`, `.bmap`, `.animgraph`, and `particles/*.cfg` files directly as the plain-text source of truth.
- Switches active mods/games via `FTEMANIFEST` (`.fmf`) and Bulwark's native C VFS.
- Renders real `.iqm` and GoldSrc Studio `.mdl` previews, live AnimGraph CPU vertex skinning, and 3D particles natively via `BulwarkNative` (`libbweditor.so`/`libbweditor.dll` GDExtension or monolithic `modules/bulwark/` SCons module).
- Authors level geometry in `.bmap` (Extrude, Inset, Bevel, Loop Cut, Carve, Align UV) and compiles lightmapped, collision-verified `.ftew` v1 worlds with `bwbake`.
- Exposes a local TCP JSON-RPC 2.0 server (`--rpc-port`, default `19840`) for live agent/script collaboration.

## Architecture

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Quick Start (Build from Source)

```bash
git clone --recursive https://github.com/sokkycakes/bulwark-editor.git
cd bulwark-editor
cmake -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build -j"$(nproc)"
ctest --test-dir build --output-on-failure

# Fetch cached Godot 4.5.2 editor core (one-time)
./scripts/fetch_godot_core.sh

# Launch directly on a game/mod directory and scene
./build/bulwark-editor -basedir /path/to/game_root -game base maps/test.scene
```

## CLI Tools

```bash
./build/bulwark-editor --list-games -basedir /path/to/game_root
./build/bulwark-editor --check maps/stage1.bmap
./build/bwbake maps/stage1.bmap -o maps/stage1.ftew --atlas
./build/bulwark-editor --bmap-op maps/stage1.bmap '{"op":"extrude_face","mesh":0,"face":0,"distance":32}'
./build/bulwark-editor --rpc 19840 editor.status '{}'
```

## Headless E2E Verification

```bash
./tests/test_editor_e2e.sh
```
