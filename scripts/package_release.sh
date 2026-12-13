#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DIST_DIR="${ROOT_DIR}/dist"
CACHE_DIR="${XDG_CACHE_HOME:-$HOME/.cache}/bulwark-editor/godot-core"
GODOT_VERSION="${GODOT_VERSION:-4.5.2-stable}"

echo "[pkg] Building Linux x86_64 binaries..."
cmake -S "${ROOT_DIR}" -B "${ROOT_DIR}/build" -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build "${ROOT_DIR}/build" -j"$(nproc)"

LINUX_EDITOR="${ROOT_DIR}/build/bulwark-editor"
LINUX_BAKE="${ROOT_DIR}/build/bwbake"
LINUX_SO="${ROOT_DIR}/build/libbweditor.so"

WIN64_OK=0
if command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1; then
	echo "[pkg] Cross-compiling Windows x86_64 (MinGW-w64) binaries..."
	cmake -S "${ROOT_DIR}" -B "${ROOT_DIR}/build-win64" \
		-DCMAKE_SYSTEM_NAME=Windows \
		-DCMAKE_C_COMPILER=x86_64-w64-mingw32-gcc \
		-DCMAKE_RC_COMPILER=x86_64-w64-mingw32-windres \
		-DCMAKE_BUILD_TYPE=RelWithDebInfo
	cmake --build "${ROOT_DIR}/build-win64" -j"$(nproc)"
	WIN64_OK=1
else
	echo "[pkg] WARN: x86_64-w64-mingw32-gcc not found; skipping Windows package." >&2
fi

mkdir -p "${CACHE_DIR}"
LINUX_GODOT="$("${ROOT_DIR}/scripts/fetch_godot_core.sh")"

WIN_GODOT="${CACHE_DIR}/Godot_v${GODOT_VERSION}_win64.exe"
if [[ "${WIN64_OK}" -eq 1 && ! -f "${WIN_GODOT}" ]]; then
	WIN_ZIP="Godot_v${GODOT_VERSION}_win64.exe.zip"
	WIN_URL="https://github.com/godotengine/godot/releases/download/${GODOT_VERSION}/${WIN_ZIP}"
	echo "[pkg] Downloading Windows Godot editor core (${GODOT_VERSION})..." >&2
	curl -fsSL -o "${CACHE_DIR}/${WIN_ZIP}" "${WIN_URL}"
	python3 - "${CACHE_DIR}/${WIN_ZIP}" "${CACHE_DIR}" <<'PY'
import sys, zipfile
with zipfile.ZipFile(sys.argv[1]) as zf:
    zf.extractall(sys.argv[2])
PY
	rm -f "${CACHE_DIR}/${WIN_ZIP}"
fi

rm -rf "${DIST_DIR}"
mkdir -p "${DIST_DIR}"

SAMPLE_DIR="${DIST_DIR}/sample_game"
SAMPLE_BASE="${SAMPLE_DIR}/base"
mkdir -p "${SAMPLE_BASE}/maps" "${SAMPLE_BASE}/models" "${SAMPLE_BASE}/particles"

cat >"${SAMPLE_BASE}/bulwark.fgd" <<'EOF'
@PointClass size(-16 -16 -24, 16 16 32) color(0 255 0) = info_player_start : "Player Spawn"
[
	angle(integer) : "Yaw" : 0
]

@PointClass size(-16 -16 -16, 16 16 16) color(255 180 64) = misc_model : "Static or Animated IQM/MDL Prop"
[
	model(string) : "Model path" : ""
	skin(integer) : "Skin index" : 0
	frame(integer) : "Animation frame" : 0
]

@PointClass size(-8 -8 -8, 8 8 8) color(255 255 160) = light : "Point Light"
[
	light(integer) : "Intensity" : 200
]
EOF

"${LINUX_EDITOR}" --write-stub-progs "${SAMPLE_BASE}/progs.dat" >/dev/null
python3 "${ROOT_DIR}/thirdparty/bulwark-engine/tools/mkiqm_test.py" "${SAMPLE_BASE}/models/crate.iqm"
python3 "${ROOT_DIR}/thirdparty/bulwark-engine/tools/mkstudio_test.py" "${SAMPLE_BASE}/models/prop.mdl"

AG_FILE="${SAMPLE_BASE}/models/crate.animgraph"
IQM_FILE="${SAMPLE_BASE}/models/crate.iqm"
"${LINUX_EDITOR}" --animgraph-op "${AG_FILE}" '{"op":"init_default"}' -model "${IQM_FILE}" >/dev/null
"${LINUX_EDITOR}" --animgraph-op "${AG_FILE}" '{"op":"add_clip","id":"idle_c","anim":"still","loop_mode":"loop"}' -model "${IQM_FILE}" >/dev/null
"${LINUX_EDITOR}" --animgraph-op "${AG_FILE}" '{"op":"add_clip","id":"bend_c","anim":"bend","loop_mode":"loop"}' -model "${IQM_FILE}" >/dev/null
"${LINUX_EDITOR}" --animgraph-op "${AG_FILE}" '{"op":"add_blend","id":"loco","a":"idle_c","b":"bend_c","param":"speed","min":0,"max":300}' -model "${IQM_FILE}" >/dev/null
"${LINUX_EDITOR}" --animgraph-op "${AG_FILE}" '{"op":"add_statemachine","id":"sm","states":[{"name":"idle","node":"idle_c"},{"name":"move","node":"loco"}],"transitions":[{"from":"idle","to":"move","cond":"speed > 10","fade":0.1},{"from":"move","to":"idle","cond":"speed <= 10","fade":0.1}]}' -model "${IQM_FILE}" >/dev/null
"${LINUX_EDITOR}" --animgraph-op "${AG_FILE}" '{"op":"set_output","output":"sm"}' -model "${IQM_FILE}" >/dev/null

FX_FILE="${SAMPLE_BASE}/particles/fx_stage2.cfg"
"${LINUX_EDITOR}" --particle-op "${FX_FILE}" '{"op":"init_default"}' >/dev/null
"${LINUX_EDITOR}" --particle-op "${FX_FILE}" '{"op":"set_stage_prop","effect":"main","stage":0,"props":{"type":"spark","count":[16,16,0],"gravity":300,"lightradius":128,"lighttime":1.0}}' >/dev/null

python3 - "${SAMPLE_BASE}/particles/test_fx.pcf" <<'PY'
import struct, sys
hdr = b"<!-- dmx encoding binary 2 format pcf 1 -->\n\x00"
s0 = b"DmeParticleSystemDefinition\x00"
s1 = b"max_particles\x00"
body = (
    struct.pack("<H", 2) + s0 + s1
    + struct.pack("<i", 1)
    + struct.pack("<H", 0) + b"boom_sys\x00" + (b"\x11" * 16)
    + struct.pack("<i", 1)
    + struct.pack("<H", 1) + struct.pack("<B", 2) + struct.pack("<i", 64)
)
open(sys.argv[1], "wb").write(hdr + body)
PY

BMAP_FILE="${SAMPLE_BASE}/maps/stage1_lab.bmap"
cat >"${BMAP_FILE}" <<'EOF'
{
  "version": 1,
  "ambient": [0.16, 0.16, 0.18],
  "skyname": "sky1",
  "meshes": [],
  "lights": [
    {"name": "sun1", "origin": [0, 0, 128], "color": [1.0, 0.95, 0.86], "radius": 512.0, "intensity": 1.8, "directional": false}
  ]
}
EOF
"${LINUX_EDITOR}" --bmap-op "${BMAP_FILE}" '{"op":"add_box","name":"floor","mins":[-256,-256,-16],"maxs":[256,256,0],"material":"concrete","contents":"solid"}' >/dev/null
"${LINUX_EDITOR}" --bmap-op "${BMAP_FILE}" '{"op":"add_box","name":"crate_brush","mins":[-48,-48,0],"maxs":[48,48,48],"material":"brick","contents":"solid"}' >/dev/null
"${LINUX_EDITOR}" --bmap-op "${BMAP_FILE}" "{\"op\":\"export_rtlights\",\"path\":\"${SAMPLE_BASE}/maps/stage1_lab.rtlights\"}" >/dev/null

cat >"${SAMPLE_BASE}/maps/stage1_lab.scene" <<'EOF'
{
  "__guid": "00000000-0000-4000-8000-0000000000ff",
  "GameObjects": [
    {
      "__guid": "11111111-1111-1111-1111-111111111111",
      "__version": 2,
      "Flags": 0,
      "Name": "MapWorld",
      "Enabled": true,
      "Position": "0,0,0",
      "Components": [
        {
          "__type": "Sandbox.MapInstance",
          "__guid": "11111111-1111-1111-1111-111111111112",
          "__enabled": true,
          "Flags": 0,
          "MapName": "stage1_lab.ftew",
          "NoClientEntities": false,
          "EnableCollision": true
        }
      ],
      "Children": []
    },
    {
      "__guid": "22222222-2222-2222-2222-222222222222",
      "__version": 2,
      "Flags": 0,
      "Name": "PlayerSpawn",
      "Enabled": true,
      "Position": "0,0,16",
      "Components": [
        {
          "__type": "Bulwark.Entity",
          "__guid": "22222222-2222-2222-2222-222222222223",
          "__enabled": true,
          "Flags": 0,
          "classname": "info_player_start",
          "angle": "0"
        }
      ],
      "Children": []
    },
    {
      "__guid": "33333333-3333-3333-3333-333333333333",
      "__version": 2,
      "Flags": 0,
      "Name": "CrateIQM",
      "Enabled": true,
      "Position": "96,0,0",
      "Components": [
        {
          "__type": "Bulwark.Entity",
          "__guid": "33333333-3333-3333-3333-333333333334",
          "__enabled": true,
          "Flags": 0,
          "classname": "misc_model",
          "model": "models/crate.iqm"
        }
      ],
      "Children": []
    },
    {
      "__guid": "44444444-4444-4444-4444-444444444444",
      "__version": 2,
      "Flags": 0,
      "Name": "PropMDL",
      "Enabled": true,
      "Position": "-96,0,0",
      "Components": [
        {
          "__type": "Bulwark.Entity",
          "__guid": "44444444-4444-4444-4444-444444444445",
          "__enabled": true,
          "Flags": 0,
          "classname": "misc_model",
          "model": "models/prop.mdl"
        }
      ],
      "Children": []
    }
  ]
}
EOF

"${LINUX_EDITOR}" --bake "${BMAP_FILE}" -o "${SAMPLE_BASE}/maps/stage1_lab.ftew" >/dev/null

write_readme() {
	local out_file="$1"
	local exe_name="$2"
	cat >"${out_file}" <<EOF
Bulwark Editor SDK (Stage 2)
============================

Quick Launch (bundled sample game):
  Run ${exe_name} with no arguments to open sample_game/base/maps/stage1_lab.scene
  immediately with bundled .bmap geometry, .ftew world, IQM/MDL models,
  .animgraph locomotion graph, particles/*.cfg, and .pcf samples.

Open your own Bulwark game/mod folder:
  ${exe_name} -basedir /path/to/your/game_root -game base
  ${exe_name} -basedir /path/to/your/game_root -game base maps/your_map.scene

Useful Workspaces (Top Toolbar):
  - Map / Scene:      Edit .bmap faces (extrude, inset, UV align), entities, bake .ftew, RCON hot-reload.
  - Model & AnimGraph: Open .iqm / .vvm / .mdl / .animgraph to inspect bones/hitboxes and test live blends & CPU skinning.
  - Particles:        Open particles/*.cfg (or inspect .pcf) for 3D particle + dynamic light preview.

CLI Tools:
  ${exe_name} --help
  ${exe_name} --check sample_game/base/maps/stage1_lab.bmap
  ${exe_name} --rpc 19840 editor.status "{}"
EOF
}

# Assemble Linux portable bundle
LINUX_PKG_NAME="bulwark-editor-linux-x86_64"
LINUX_STAGE="${DIST_DIR}/${LINUX_PKG_NAME}"
mkdir -p "${LINUX_STAGE}"
cp "${LINUX_EDITOR}" "${LINUX_STAGE}/bulwark-editor"
cp "${LINUX_BAKE}" "${LINUX_STAGE}/bwbake"
cp "${LINUX_SO}" "${LINUX_STAGE}/libbweditor.so"
cp "${LINUX_GODOT}" "${LINUX_STAGE}/bulwark-editor-core"
chmod +x "${LINUX_STAGE}/bulwark-editor" "${LINUX_STAGE}/bwbake" "${LINUX_STAGE}/bulwark-editor-core"
cp -r "${ROOT_DIR}/ui" "${LINUX_STAGE}/ui"
cp -r "${SAMPLE_DIR}" "${LINUX_STAGE}/sample_game"
write_readme "${LINUX_STAGE}/README.txt" "./bulwark-editor"

tar -C "${DIST_DIR}" -czf "${DIST_DIR}/${LINUX_PKG_NAME}.tar.gz" "${LINUX_PKG_NAME}"
echo "[pkg] Created ${DIST_DIR}/${LINUX_PKG_NAME}.tar.gz ($(stat -c%s "${DIST_DIR}/${LINUX_PKG_NAME}.tar.gz") bytes)"

# Assemble Windows portable bundle
if [[ "${WIN64_OK}" -eq 1 ]]; then
	WIN_PKG_NAME="bulwark-editor-windows-x86_64"
	WIN_STAGE="${DIST_DIR}/${WIN_PKG_NAME}"
	mkdir -p "${WIN_STAGE}"
	cp "${ROOT_DIR}/build-win64/bulwark-editor.exe" "${WIN_STAGE}/bulwark-editor.exe"
	cp "${ROOT_DIR}/build-win64/bwbake.exe" "${WIN_STAGE}/bwbake.exe"
	cp "${ROOT_DIR}/build-win64/libbweditor.dll" "${WIN_STAGE}/libbweditor.dll"
	cp "${WIN_GODOT}" "${WIN_STAGE}/bulwark-editor-core.exe"
	cp -r "${ROOT_DIR}/ui" "${WIN_STAGE}/ui"
	cp -r "${SAMPLE_DIR}" "${WIN_STAGE}/sample_game"
	write_readme "${WIN_STAGE}/README.txt" "bulwark-editor.exe"

	(cd "${DIST_DIR}" && zip -qr "${WIN_PKG_NAME}.zip" "${WIN_PKG_NAME}")
	echo "[pkg] Created ${DIST_DIR}/${WIN_PKG_NAME}.zip ($(stat -c%s "${DIST_DIR}/${WIN_PKG_NAME}.zip") bytes)"
fi
