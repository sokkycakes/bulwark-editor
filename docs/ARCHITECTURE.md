# Bulwark Editor (`bulwark-editor`) — Architectural Blueprint

A standalone, unified visual SDK and engine editor for Bulwark—built on a stripped, MIT-licensed Godot fork (`sokkycakes/godot`) linked directly against Bulwark's ISC-licensed C11 libraries (`bwcommon`, `bwscene`), with **native plain-text Bulwark formats** as the single source of truth and first-class **AI agent collaboration**.

---

## 1. Core Design Principles

1. **Zero "Godot Project" Friction:** Launches like Valve's Source SDK or Halo tools (`bulwark-editor -basedir <dir> -game <mod>`, or via an `FTEMANIFEST` game/mod picker). No `project.godot`, no `res://`, no `.tscn`, and no manual Import/Export steps are ever exposed to the user.
2. **Plain-Text Single Source of Truth:** `Ctrl+O` and `Ctrl+S` operate directly on native Bulwark text formats (`.scene`, `.prefab`, `.bmap`, `particles/*.cfg`, AnimGraph JSON, cutscene JSON). Both the visual editor and external AI agents read and edit the exact same files.
3. **Engine Scalability Preserved:** Bulwark's runtime stays pure C11 with lightweight GoldSrc/Quake-class physics and baked lighting, so authored content runs cleanly across modern desktop, WebAssembly, Pentium 4 PCs, Original Xbox, Nintendo 3DS, and Nintendo DS.
4. **Human + Agent Force Multiplier:** Both `bulwark-editor` and the running `bulwark` engine expose a local JSON-RPC / MCP-ready control bridge, headless CLI validators/bakers, and on-demand viewport screenshot capture.

---

## 2. System & Repository Architecture

`bulwark-editor` lives in its own dedicated repository, pulling both `sokkycakes/godot` and `sokkycakes/bulwark-engine` as git submodules and producing standalone desktop release binaries in CI.

```mermaid
flowchart TD
    subgraph Repo["bulwark-editor repo"]
        Mod["modules/bulwark/ (C++ glue)"]
        UI["ui/ (Embedded GDScript workspaces)"]
        SubGodot["thirdparty/godot (sokkycakes/godot submodule)"]
        SubBW["thirdparty/bulwark-engine (submodule)"]
        Baker["bwbake (Headless lightmap & FTEW compiler)"]
    end

    SubBW -->|"links bwcommon + bwscene (C11)"| Mod
    Mod -->|"compiled via SCons custom_modules"| Bin["bulwark-editor binary"]
    UI -->|"packed inside binary"| Bin
    SubGodot --> Bin

    Bin <-->|"Local JSON-RPC / Hot-Reload Socket"| Engine["Running bulwark engine"]
    Agent["External AI Agents (Antigravity / Claude Code / MCP)"] <-->|"JSON-RPC / MCP + Text Files + Screenshots"| Bin
    Agent <-->|"JSON-RPC / CLI + Headless Tests"| Engine
    Bin -->|"invokes with live preview"| Baker
```

### Internal Code Split (C++ Core vs. Embedded Scripts)
* **C++ (`modules/bulwark/`):** Links Bulwark's `bwcommon` and `bwscene` static libraries directly. Owns:
  * Custom CLI startup (`-basedir`, `-game`) and hidden internal editor cache directory.
  * Native VFS bridge over Bulwark's `fs.c` (loose game dirs, `.pk3`, `.pak`, search paths).
  * Native `ResourceFormatLoader` / `ResourceFormatSaver` bindings for `.scene`, `.prefab`, `.bmap`, `.ftew`, `.bsp`, `.mdl`/IQM/Studio models, `.mat`, `.rtlights`, and `.def`/FGD/`entityDef` schemas.
  * Performance-critical Hammer 5-style half-edge mesh operations and `.bmap` → `.ftew` geometry/collision compilation.
  * Local JSON-RPC control server & file watcher.
* **Embedded GDScript (`ui/`, packed inside the binary):** Owns the dockable tool workspaces, FGD-driven entity inspector, Find Entity dialog, workspace switcher, AnimGraph/Particle/Cutscene panels, and viewport gizmo overlays—allowing seconds-fast iteration for both human developers and AI agents without waiting on Godot C++ rebuilds.
* **Stripped Godot Build (SCons):** Compiles out unused Godot modules (2D physics, C#/Mono, XR, AssetLib, export templates) and hides non-Bulwark UI tabs and node types, keeping the binary lean and fast to boot.

---

## 3. Native File Layout & World Pipeline

Every level cleanly separates **entities/prefabs**, **editable geometry**, and **compiled runtime output**:

| File | Role | Format | Edited By |
|---|---|---|---|
| `maps/<name>.scene` | Entities, hierarchy, prefabs, `MapInstance` ref | s&box-compatible JSON | Bulwark Editor, AI Agents, `bwscene` |
| `maps/<name>.bmap` | Editable Hammer 5 half-edge meshes, volumes, UVs, clip/trigger/detail tags | Clean text/JSON | Bulwark Editor, AI Agents |
| `maps/<name>.ftew` | Compiled runtime world: optimized meshes, baked lightmaps + light grid, convex/triangle collision brushes | Binary FTEW | Compiled by `bwbake` / editor on Save or `F9` |
| `maps/<name>.rtlights` | Dynamic/realtime lights & coronas | Text (`r_rtlights`) | Bulwark Editor, in-engine `r_editlights`, AI Agents |
| `prefabs/<name>.prefab` | Reusable object/entity hierarchies with patchable overrides | s&box-compatible JSON | Bulwark Editor, AI Agents |

> [!TIP]
> Opening `maps/foo.scene` in `bulwark-editor` automatically loads `maps/foo.bmap` (if present) for live geometry editing, or falls back to previewing `maps/foo.ftew` / `.bsp`. Keeping `.bmap` separate keeps `.scene` 100% s&box-compatible and keeps git diffs clean between architectural edits and entity scripting edits.

### Level Geometry & Lighting Pipeline
* **Authoring:** Grid-snapped Hammer 5-style half-edge mesh & volume tools inside the 3D/4-view viewport (draw rooms/polygons, extrude faces, loop-cut, bevel, carve doorways, continuous world-space UV projection, brush-entity/trigger/clip tagging). No 1996 convex-brush BSP leak rules.
* **Collision:** Compiles clean convex hulls/brushes and triangle colliders into `.ftew`, preserving GoldSrc/Quake-simple collision performance for Pentium 4, Original Xbox, 3DS, and DS targets.
* **Lighting (`bwbake`):** Standalone headless lightmap + light-grid baker (no RTX hardware required) invoked by the editor with live preview, writing baked lightmaps and ambient probes directly into `.ftew`, paired with in-viewport `rtlights` editing.

---

## 4. Viewport, Playtesting & Live Hot-Reload

* **Phase 1 (Hammer + Live Link):** Godot's viewport renders the workspace using Bulwark-matched preview shaders (lightmaps, `rtlights`, entity bounds/icons, I/O link lines, skeletal model previews). Pressing `F9` launches `bulwark`, and saving (`Ctrl+S`) pushes hot-reload notifications over a local socket to any running `bulwark` window so maps, lights, AnimGraphs, particles, and UI update in place without restarting.
* **Future Phase (Halo Sapien Mode):** Optionally embed Bulwark's live C renderer and `qcvm` inside an editor viewport tab for in-place gameplay/bot simulation once the core workspaces are mature.

---

## 5. AI Agent Collaboration Architecture

Both `bulwark-editor` and `bulwark` expose an identical, agent-agnostic **local JSON-RPC / MCP-ready control bridge** alongside file-watching and headless CLI commands:

* **Observation (Read):**
  * Query open scene, current user selection, camera transform, entity I/O graph, active AnimGraph states/weights, and console warnings/errors.
  * Capture **viewport screenshots** on demand (from the active camera, named bookmarks, or model-viewer orbit angles) so agents can visually verify geometry, lighting, `clazy`/`vagrant` animations, particles, and Panorama UI.
* **Action (Write):**
  * Edit plain-text assets directly on disk (auto-reloaded by both editor and engine), or invoke **undoable editor commands** over JSON-RPC (place/modify entities, wire I/O outputs, bake lightmaps, focus camera).
  * Run headless verification (`bwscene check`, `bwbake`, `bulwark-editor --headless`, `bulwark-ded -frames N`).

---

## 6. Staged Workspace Roadmap

### Stage 1 — Core Standalone SDK & Level Studio
* `bulwark-editor` repository, submodules (`sokkycakes/godot`, `bulwark-engine`), SCons build & CI release binaries.
* Game/mod launcher (`FTEMANIFEST` + `-basedir`/`-game`) and stripped Godot UI shell.
* `modules/bulwark/` C++ module linking `bwcommon` + `bwscene` with native VFS and direct `Ctrl+O`/`Ctrl+S` on `.scene`, `.prefab`, `.bmap`, `.ftew`, `.bsp`, and `.rtlights`.
* Unified **Map / Scene / Prefab** workspace: Hammer 4-view + Bulwark-unit grid, FGD/`.def` inspector, real skeletal/static model previews, nested prefab previews, and Hammer 5-style half-edge mesh editing (`.bmap` → `.ftew`).
* Headless lightmap + light-grid baker (`bwbake`) with live editor preview + in-viewport `rtlights`.
* Live hot-reload socket + JSON-RPC/MCP agent bridge (scene inspection, screenshot capture, undoable commands, `F9` launch).

### Stage 2 — Character, Animation & FX Workspaces
* **Model & AnimGraph Workspace:** Load IQM/`.vvm`/Studio MDL models via `skel.c`/`studio.c`; inspect bones, tags, and hitboxes; visually edit AnimGraph state machines, blend spaces, and bone masks (backed by Godot's `AnimationTree` UI) saving directly to Bulwark's AnimGraph JSON—with live parameter sliders and hot-reload into `bulwark`.
* **Particle Workspace:** Visual 3D preview and property/curve editor for `r_part` (`particles/*.cfg`) and PCF effects, with live reload in-engine.

### Stage 3 — Cinematics, Materials & UI Workspaces
* **Cutscene / Choreography Workspace:** Visual 3D timeline (backed by Godot's `AnimationPlayer`) inside the map viewport for scrubbing cameras, character marks, AnimGraph triggers, sounds, and entity I/O sequences, saving to clean JSON choreo files.
* **Material & Panorama UI Previewer:** Visual `.mat`/Q3-shader tweaking and live Panorama XML/CSS preview wired to Bulwark's UI hot-reload.
