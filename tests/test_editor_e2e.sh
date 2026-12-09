#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${ROOT_DIR}/build"
EDITOR_BIN="${BUILD_DIR}/bulwark-editor"
BAKE_BIN="${BUILD_DIR}/bwbake"

if [[ ! -x "${EDITOR_BIN}" || ! -x "${BAKE_BIN}" ]]; then
	echo "ERROR: build binaries missing; run cmake --build build first." >&2
	exit 1
fi

GODOT_BIN="${BULWARK_GODOT_BIN:-$("${ROOT_DIR}/scripts/fetch_godot_core.sh")}"
export BULWARK_GODOT_BIN="${GODOT_BIN}"

WORK_DIR="/tmp/bw_e2e_$$"
GAME_DIR="${WORK_DIR}/game"
ED_HOME="${WORK_DIR}/editor_home"
RPC_PORT="$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()')"
SHOT_PATH="${WORK_DIR}/viewport_shot.png"

cleanup() {
	"${EDITOR_BIN}" --rpc "${RPC_PORT}" editor.quit '{}' >/dev/null 2>&1 || true
	if [[ -n "${ED_PID:-}" ]] && kill -0 "${ED_PID}" 2>/dev/null; then
		pkill -P "${ED_PID}" 2>/dev/null || true
		kill "${ED_PID}" 2>/dev/null || true
		wait "${ED_PID}" 2>/dev/null || true
	fi
	rm -rf "${WORK_DIR}"
}
trap cleanup EXIT

mkdir -p "${GAME_DIR}/base/maps" "${GAME_DIR}/base/models" "${GAME_DIR}/base/prefabs" "${ED_HOME}"
export BULWARK_EDITOR_HOME="${ED_HOME}"

cat >"${GAME_DIR}/demo.fmf" <<'EOF'
FTEMANIFEST
GAME "Stage 1 E2E"
BASEGAME base
EOF

if [[ -f /home/antigravity/sokkycakes/nuclide/base/maps/demo.def ]]; then
	cp /home/antigravity/sokkycakes/nuclide/base/maps/demo.def "${GAME_DIR}/base/maps/demo.def"
else
	cat >"${GAME_DIR}/base/maps/demo.def" <<'EOF'
/*QUAKED info_player_start (1 0 0) (-16 -16 -24) (16 16 32)
Player spawn
*/
/*QUAKED misc_model (0.4 0.8 0.9) (-16 -16 0) (16 16 32)
Static IQM/MDL model prop
"model" "Model path"
*/
/*QUAKED light (1 1 0.6) (-8 -8 -8) (8 8 8)
Point light
"light" "Intensity"
*/
EOF
fi

python3 "${ROOT_DIR}/thirdparty/bulwark-engine/tools/mkiqm_test.py" "${GAME_DIR}/base/models/crate.iqm"
python3 "${ROOT_DIR}/thirdparty/bulwark-engine/tools/mkstudio_test.py" "${GAME_DIR}/base/models/prop.mdl"

cat >"${GAME_DIR}/base/maps/stage1_lab.bmap" <<'EOF'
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

"${EDITOR_BIN}" --bmap-op "${GAME_DIR}/base/maps/stage1_lab.bmap" \
	'{"op":"add_box","name":"floor","mins":[-256,-256,-16],"maxs":[256,256,0],"material":"concrete","contents":"solid"}' >/dev/null

cat >"${GAME_DIR}/base/maps/stage1_lab.scene" <<'EOF'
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
    }
  ]
}
EOF

echo "[e2e] Starting bulwark-editor headlessly under xvfb-run..."
xvfb-run -a -s "-screen 0 1280x720x24" \
	"${EDITOR_BIN}" -basedir "${GAME_DIR}" -game base maps/stage1_lab.scene \
	--rpc-port "${RPC_PORT}" --rendering-driver opengl3 \
	>"${WORK_DIR}/editor.log" 2>&1 &
ED_PID=$!

READY=0
for _ in $(seq 1 90); do
	if STATUS_JSON="$("${EDITOR_BIN}" --rpc "${RPC_PORT}" editor.status '{}' 2>/dev/null)"; then
		if echo "${STATUS_JSON}" | grep -q '"native":true' && echo "${STATUS_JSON}" | grep -q '"bmap_meshes":1'; then
			READY=1
			break
		fi
	fi
	if ! kill -0 "${ED_PID}" 2>/dev/null; then
		echo "ERROR: Editor exited unexpectedly. Log:" >&2
		cat "${WORK_DIR}/editor.log" >&2
		exit 1
	fi
	sleep 0.5
done

if [[ "${READY}" -ne 1 ]]; then
	echo "ERROR: Timed out waiting for editor RPC with loaded scene/bmap. Log:" >&2
	cat "${WORK_DIR}/editor.log" >&2
	exit 1
fi
echo "[e2e] Editor RPC online: ${STATUS_JSON}"

ADD_RES="$("${EDITOR_BIN}" --rpc "${RPC_PORT}" editor.bmap_add_box \
	'{"name":"crate_brush","mins":[-48,-48,0],"maxs":[48,48,48],"material":"brick","contents":"solid"}')"
echo "[e2e] AddBox: ${ADD_RES}"
echo "${ADD_RES}" | grep -q '"ok":true'

EXT_RES="$("${EDITOR_BIN}" --rpc "${RPC_PORT}" editor.bmap_extrude_face \
	'{"mesh":1,"face":0,"distance":24}')"
echo "[e2e] Extrude: ${EXT_RES}"
echo "${EXT_RES}" | grep -q '"ok":true'

ALIGN_RES="$("${EDITOR_BIN}" --rpc "${RPC_PORT}" editor.bmap_align_uv \
	'{"src_mesh":0,"src_face":0,"dst_mesh":1,"dst_face":1}')"
echo "[e2e] AlignUV: ${ALIGN_RES}"
echo "${ALIGN_RES}" | grep -q '"ok":true'

IQM_RES="$("${EDITOR_BIN}" --rpc "${RPC_PORT}" editor.place_entity \
	'{"classname":"misc_model","name":"CrateIQM","origin":[96,0,0],"properties":{"model":"models/crate.iqm"}}')"
echo "[e2e] Place IQM: ${IQM_RES}"
echo "${IQM_RES}" | grep -q '"ok":true'

MDL_RES="$("${EDITOR_BIN}" --rpc "${RPC_PORT}" editor.place_entity \
	'{"classname":"misc_model","name":"PropMDL","origin":[-96,0,0],"properties":{"model":"models/prop.mdl"}}')"
echo "[e2e] Place MDL: ${MDL_RES}"
echo "${MDL_RES}" | grep -q '"ok":true'

STATUS2="$("${EDITOR_BIN}" --rpc "${RPC_PORT}" editor.status '{}')"
echo "[e2e] Updated status: ${STATUS2}"

BAKE_RES="$("${EDITOR_BIN}" --rpc "${RPC_PORT}" editor.bake_world '{}')"
echo "[e2e] Bake result: ${BAKE_RES}"
python3 - "${BAKE_RES}" <<'PY'
import json, sys
r = json.loads(sys.argv[1])["result"]
assert r["ok"] is True, r
assert r["triangles"] > 0, f"expected triangles > 0: {r}"
assert r["colliders"] >= 2, f"expected >= 2 colliders: {r}"
assert r["lights"] >= 1, f"expected >= 1 light: {r}"
assert r["lgrid_cells"] > 0, f"expected lgrid_cells > 0: {r}"
PY

SAVE_RES="$("${EDITOR_BIN}" --rpc "${RPC_PORT}" editor.save_scene '{}')"
echo "[e2e] Save result: ${SAVE_RES}"
echo "${SAVE_RES}" | grep -q '"ok":true'

# Let Godot render a couple frames then capture screenshot
sleep 1
SHOT_RES="$("${EDITOR_BIN}" --rpc "${RPC_PORT}" editor.capture_screenshot "{\"path\":\"${SHOT_PATH}\"}")"
echo "[e2e] Screenshot result: ${SHOT_RES}"
echo "${SHOT_RES}" | grep -q '"ok":true'

python3 - "${SHOT_PATH}" <<'PY'
import os, struct, sys
p = sys.argv[1]
data = open(p, "rb").read()
assert data[:8] == b"\x89PNG\r\n\x1a\n", "Not a PNG file"
w, h = struct.unpack(">II", data[16:24])
print(f"[e2e] Verified screenshot PNG {p}: {w}x{h} ({len(data)} bytes)")
assert w >= 100 and h >= 100 and len(data) > 2000, "Screenshot too small/blank"
PY

# Verify NO .tscn or project.godot touched the game directory
LEAKED="$(find "${GAME_DIR}" \( -name '*.tscn' -o -name 'project.godot' \) || true)"
if [[ -n "${LEAKED}" ]]; then
	echo "ERROR: Leaked Godot files in game workspace: ${LEAKED}" >&2
	exit 1
fi

"${EDITOR_BIN}" --check "${GAME_DIR}/base/maps/stage1_lab.ftew"
"${EDITOR_BIN}" --check "${GAME_DIR}/base/maps/stage1_lab.bmap"

# Verify non-zero triangles/colliders/entities cleanly inside dedicated server if built
if [[ -x "${ROOT_DIR}/build-engine/bulwark-ded" ]]; then
	echo "[e2e] Verifying baked .scene + .ftew inside bulwark-ded..."
	DED_OUT="$("${ROOT_DIR}/build-engine/bulwark-ded" \
		-basedir "${GAME_DIR}" -game base +map stage1_lab +wait 30 +quit 2>&1 || true)"
	echo "${DED_OUT}" | tail -n 15
	if echo "${DED_OUT}" | grep -qiE "segmentation fault|fatal error|has no MapInstance"; then
		echo "ERROR: bulwark-ded failed loading baked world" >&2
		exit 1
	fi
fi

echo "[e2e] ALL STAGE 1 E2E CHECKS PASSED."
