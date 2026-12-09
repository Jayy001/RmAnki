#!/bin/sh
ANKI_DIR="$(cd "$(dirname "$0")" && pwd)"
cd "${ANKI_DIR}" || exit 1

export LD_LIBRARY_PATH="${ANKI_DIR}/libs"
export QT_QPA_PLATFORM=offscreen
export QT_QPA_PLATFORM_PLUGIN_PATH="${ANKI_DIR}/platforms"
export RMANKI_RES_DIR="${ANKI_DIR}"
export RMANKI_DATA=/home/root/.local/share/rmanki
export RMANKI_IMPORT_DIR=/home/root/anki-import
mkdir -p "$RMANKI_DATA" "$RMANKI_IMPORT_DIR"

exec ./entry
