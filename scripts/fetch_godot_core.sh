#!/usr/bin/env bash
set -euo pipefail

CACHE_DIR="${XDG_CACHE_HOME:-$HOME/.cache}/bulwark-editor/godot-core"
GODOT_VERSION="${GODOT_VERSION:-4.5.2-stable}"
ARCHIVE="Godot_v${GODOT_VERSION}_linux.x86_64.zip"
BIN_NAME="Godot_v${GODOT_VERSION}_linux.x86_64"
URL="https://github.com/godotengine/godot/releases/download/${GODOT_VERSION}/${ARCHIVE}"

mkdir -p "${CACHE_DIR}"

if [[ -x "${CACHE_DIR}/${BIN_NAME}" ]]; then
	echo "${CACHE_DIR}/${BIN_NAME}"
	exit 0
fi

echo "Downloading Godot editor core (${GODOT_VERSION}) to ${CACHE_DIR}..." >&2
curl -fsSL -o "${CACHE_DIR}/${ARCHIVE}" "${URL}"
python3 - "${CACHE_DIR}/${ARCHIVE}" "${CACHE_DIR}" <<'PY'
import sys, zipfile
with zipfile.ZipFile(sys.argv[1]) as zf:
    zf.extractall(sys.argv[2])
PY
chmod +x "${CACHE_DIR}/${BIN_NAME}"
rm -f "${CACHE_DIR}/${ARCHIVE}"

echo "${CACHE_DIR}/${BIN_NAME}"
