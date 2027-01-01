#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
# LibrExAO — WebAssembly build.
#
# Output: web/dist/  (index.html, librexao.js, librexao.wasm) — static files,
# to open through any web server. Serial ports need a Chromium-based browser
# (Web Serial) and a secure origin: https, or http://localhost.
#
#   ./build_wasm.sh            release build
#   ./build_wasm.sh --clean    remove build_wasm/ first
#   ./build_wasm.sh --serve    build, then serve on http://localhost:8080
set -euo pipefail
cd "$(dirname "$0")"

CLEAN=0; SERVE=0
for arg in "$@"; do
    case "$arg" in
        --clean) CLEAN=1 ;;
        --serve) SERVE=1 ;;
        -h|--help) sed -n '2,/^set -e/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "unknown flag: $arg" >&2; exit 2 ;;
    esac
done

if ! command -v emcmake >/dev/null 2>&1; then
    echo "Emscripten not found: install the emsdk and 'source emsdk_env.sh'" >&2
    echo "  https://emscripten.org/docs/getting_started/downloads.html" >&2
    exit 1
fi
[ -f third_party/imgui/imgui.h ] || ./setup_deps.sh --sources-only
[ "$CLEAN" = 1 ] && rm -rf build_wasm

emcmake cmake -S . -B build_wasm -DCMAKE_BUILD_TYPE=Release
cmake --build build_wasm --parallel

mkdir -p web/dist
cp build_wasm/librexao.html web/dist/index.html
cp build_wasm/librexao.js build_wasm/librexao.wasm web/dist/
echo "→ web/dist/ ($(du -sh web/dist | cut -f1))"

if [ "$SERVE" = 1 ]; then
    echo "http://localhost:8080  (Ctrl+C pour arrêter)"
    python3 -m http.server 8080 --directory web/dist
fi
