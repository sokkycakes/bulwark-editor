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
SV_PORT="$(python3 -c 'import socket; s=socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()')"
if [[ "${SV_PORT}" == "${RPC_PORT}" ]]; then
	SV_PORT="$((SV_PORT + 1))"
fi
SHOT_PATH="${WORK_DIR}/viewport_shot.png"

cleanup() {
	"${EDITOR_BIN}" --rpc "${RPC_PORT}" editor.quit '{}' >/dev/null 2>&1 || true
	if [[ -n "${ED_PID:-}" ]] && kill -0 "${ED_PID}" 2>/dev/null; then
		pkill -P "${ED_PID}" 2>/dev/null || true
		kill "${ED_PID}" 2>/dev/null || true
		wait "${ED_PID}" 2>/dev/null || true
	fi
	if [[ -n "${DED_PID:-}" ]] && kill -0 "${DED_PID}" 2>/dev/null; then
		pkill -P "${DED_PID}" 2>/dev/null || true
		kill "${DED_PID}" 2>/dev/null || true
		wait "${DED_PID}" 2>/dev/null || true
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

"${EDITOR_BIN}" --write-stub-progs "${GAME_DIR}/base/progs.dat" >/dev/null
test -s "${GAME_DIR}/base/progs.dat"

# Initial bake so bulwark-ded boots into stage1_lab before live hot-reload edits
"${BAKE_BIN}" "${GAME_DIR}/base/maps/stage1_lab.bmap" -o "${GAME_DIR}/base/maps/stage1_lab.ftew" >/dev/null

DED_BIN="${ROOT_DIR}/build-engine/bulwark-ded"
if [[ ! -x "${DED_BIN}" ]]; then
	echo "ERROR: ${DED_BIN} not found; build engine binaries in build-engine/ first." >&2
	exit 1
fi

echo "[e2e] Starting bulwark-ded with UDP RCON on 127.0.0.1:${SV_PORT}..."
"${DED_BIN}" -basedir "${GAME_DIR}" -game base \
	+set maxclients 2 +set sv_port "${SV_PORT}" \
	+set rcon_password bweditor +set sv_cheats 1 \
	+map stage1_lab >"${WORK_DIR}/ded.log" 2>&1 </dev/null &
DED_PID=$!

RCON_READY=0
for _ in $(seq 1 40); do
	if RCON_CHK="$("${EDITOR_BIN}" --rcon "127.0.0.1:${SV_PORT}" bweditor status 2>/dev/null)"; then
		if echo "${RCON_CHK}" | grep -q '"ok":true' && echo "${RCON_CHK}" | grep -qi "stage1_lab"; then
			RCON_READY=1
			break
		fi
	fi
	if ! kill -0 "${DED_PID}" 2>/dev/null; then
		echo "ERROR: bulwark-ded exited unexpectedly. Log:" >&2
		cat "${WORK_DIR}/ded.log" >&2
		exit 1
	fi
	sleep 0.25
done

if [[ "${RCON_READY}" -ne 1 ]]; then
	echo "ERROR: Timed out waiting for bulwark-ded UDP RCON. Log:" >&2
	cat "${WORK_DIR}/ded.log" >&2
	exit 1
fi
echo "[e2e] Live bulwark-ded UDP RCON ready on port ${SV_PORT}"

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

CONN_RES="$("${EDITOR_BIN}" --rpc "${RPC_PORT}" editor.engine_connect \
	"{\"host\":\"127.0.0.1\",\"port\":${SV_PORT},\"password\":\"bweditor\",\"auto_reload\":true}")"
echo "[e2e] EngineConnect: ${CONN_RES}"
python3 - "${CONN_RES}" <<'PY'
import json, sys
r = json.loads(sys.argv[1])["result"]
assert r.get("ok") is True and r.get("connected") is True, f"engine_connect failed: {r}"
PY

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

FINFO_BEFORE="$("${EDITOR_BIN}" --rpc "${RPC_PORT}" editor.bmap_face_info '{"mesh":1,"face":0}')"
echo "[e2e] FaceInfo before drag: ${FINFO_BEFORE}"
python3 - "${FINFO_BEFORE}" <<'PY'
import json, sys
r = json.loads(sys.argv[1])["result"]
assert r.get("ok") is True, r
assert "normal" in r and "edges" in r and "bounds" in r, f"missing face_info keys: {r}"
assert len(r["edges"]) >= 3, f"expected polygon edges: {r}"
PY

DRAG_RES="$("${EDITOR_BIN}" --rpc "${RPC_PORT}" editor.bmap_drag_handle \
	'{"mesh":1,"face":0,"handle":"normal","amount":32}')"
echo "[e2e] DragHandle(normal,+32): ${DRAG_RES}"
echo "${DRAG_RES}" | grep -q '"ok":true'

FINFO_DRAGGED="$("${EDITOR_BIN}" --rpc "${RPC_PORT}" editor.bmap_face_info '{"mesh":1,"face":0}')"
UNDO_RES="$("${EDITOR_BIN}" --rpc "${RPC_PORT}" editor.bmap_undo '{}')"
echo "[e2e] Undo: ${UNDO_RES}"
echo "${UNDO_RES}" | grep -q '"ok":true'
FINFO_UNDONE="$("${EDITOR_BIN}" --rpc "${RPC_PORT}" editor.bmap_face_info '{"mesh":1,"face":0}')"

REDO_RES="$("${EDITOR_BIN}" --rpc "${RPC_PORT}" editor.bmap_redo '{}')"
echo "[e2e] Redo: ${REDO_RES}"
echo "${REDO_RES}" | grep -q '"ok":true'
FINFO_REDONE="$("${EDITOR_BIN}" --rpc "${RPC_PORT}" editor.bmap_face_info '{"mesh":1,"face":0}')"

python3 - "${FINFO_BEFORE}" "${FINFO_DRAGGED}" "${FINFO_UNDONE}" "${FINFO_REDONE}" <<'PY'
import json, sys
b = json.loads(sys.argv[1])["result"]["bounds"]
d = json.loads(sys.argv[2])["result"]["bounds"]
u = json.loads(sys.argv[3])["result"]["bounds"]
r = json.loads(sys.argv[4])["result"]["bounds"]
assert d != b, f"DragHandle did not change bounds: before={b} dragged={d}"
assert u == b, f"Undo did not restore bounds: before={b} undone={u}"
assert r == d, f"Redo did not restore dragged bounds: dragged={d} redone={r}"
PY

INSET_RES="$("${EDITOR_BIN}" --rpc "${RPC_PORT}" editor.bmap_drag_handle \
	'{"mesh":1,"face":0,"handle":"inset","amount":0.75}')"
echo "[e2e] DragHandle(inset,0.75): ${INSET_RES}"
echo "${INSET_RES}" | grep -q '"ok":true'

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
python3 - "${STATUS2}" <<'PY'
import json, sys
r = json.loads(sys.argv[1])["result"]
assert r.get("handles_count", 0) > 0, f"expected handles_count > 0: {r}"
assert r.get("bmap_meshes", 0) >= 2, f"expected bmap_meshes >= 2: {r}"
PY

SAVE_RES="$("${EDITOR_BIN}" --rpc "${RPC_PORT}" editor.save_scene '{}')"
echo "[e2e] Save result: ${SAVE_RES}"
echo "${SAVE_RES}" | grep -q '"ok":true'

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

HOT_RES="$("${EDITOR_BIN}" --rpc "${RPC_PORT}" editor.hot_reload '{}')"
echo "[e2e] HotReload result: ${HOT_RES}"
echo "${HOT_RES}" | grep -q '"ok":true'
test -s "${GAME_DIR}/base/maps/stage1_lab.rtlights"

sleep 0.5
EDICTS_RES="$("${EDITOR_BIN}" --rpc "${RPC_PORT}" editor.engine_rcon '{"command":"edicts"}')"
echo "[e2e] Live RCON edicts: ${EDICTS_RES}"
python3 - "${EDICTS_RES}" <<'PY'
import json, sys
r = json.loads(sys.argv[1])["result"]
reply = r.get("reply", "")
assert r.get("ok") is True, r
assert "info_player_start" in reply, f"missing info_player_start in live edicts: {reply}"
assert "misc_model" in reply, f"missing misc_model in live edicts after hot-reload: {reply}"
PY

# Let Godot render a couple frames then capture screenshot with 3D handles visible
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

# Check editor + server logs for GDScript parse errors or fatal errors
if grep -qiE "Parse Error|SCRIPT ERROR" "${WORK_DIR}/editor.log"; then
	echo "ERROR: GDScript error detected in editor.log:" >&2
	cat "${WORK_DIR}/editor.log" >&2
	exit 1
fi
if grep -qiE "segmentation fault|fatal error|has no MapInstance" "${WORK_DIR}/ded.log"; then
	echo "ERROR: bulwark-ded reported fatal error:" >&2
	cat "${WORK_DIR}/ded.log" >&2
	exit 1
fi

echo "[e2e] ALL STAGE 1.5 E2E CHECKS PASSED."
