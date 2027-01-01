#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
# LibrExAO — one-time setup: build tools and the pinned third-party
# sources (Dear ImGui, ImPlot, hidapi, GLFW) listed in deps_pin.env.
#
#   ./setup_deps.sh                  tools + sources
#   ./setup_deps.sh --sources-only   sources only (no package manager call)
set -euo pipefail
cd "$(dirname "$0")"

if [ "${1:-}" != "--sources-only" ]; then
    if [[ "$OSTYPE" == darwin* ]]; then
        command -v brew >/dev/null || { echo "Install Homebrew first: https://brew.sh" >&2; exit 1; }
        brew install cmake
    elif command -v apt >/dev/null; then
        sudo apt update || echo "note: apt update reported errors — continuing"
        sudo apt install -y cmake g++ git libglfw3-dev libgl1-mesa-dev libudev-dev pkg-config
    elif command -v dnf >/dev/null; then
        sudo dnf install -y cmake gcc-c++ git glfw-devel mesa-libGL-devel systemd-devel pkgconf-pkg-config
    elif command -v pacman >/dev/null; then
        sudo pacman -S --needed cmake gcc git glfw mesa systemd-libs pkgconf
    else
        echo "Unknown package manager: install cmake, a C++17 compiler and GLFW 3 development files." >&2
    fi
fi

# shellcheck source=deps_pin.env
source ./deps_pin.env

fetch_pinned() {   # dir repo branch commit
    local dir=$1 repo=$2 branch=$3 commit=$4
    if [ -d "$dir/.git" ] && [ "$(git -C "$dir" rev-parse HEAD 2>/dev/null)" = "$commit" ]; then
        echo "$dir already at ${commit:0:12}"
        return
    fi
    mkdir -p "$dir"
    [ -d "$dir/.git" ] || { git init -q "$dir"; git -C "$dir" remote add origin "$repo"; }
    if git -C "$dir" fetch -q --depth 1 origin "$commit" 2>/dev/null; then
        git -C "$dir" checkout -q FETCH_HEAD
    else
        echo "  ! cannot fetch $commit — using the tip of $branch" >&2
        git -C "$dir" fetch -q --depth 1 origin "$branch"
        git -C "$dir" checkout -q FETCH_HEAD
        echo "  ! WARNING: $dir is at $(git -C "$dir" rev-parse HEAD), not the pinned commit" >&2
    fi
    echo "$dir at $(git -C "$dir" rev-parse --short=12 HEAD)"
}

fetch_pinned third_party/imgui "$IMGUI_REPO" "$IMGUI_BRANCH" "$IMGUI_COMMIT"
fetch_pinned third_party/implot "$IMPLOT_REPO" "$IMPLOT_BRANCH" "$IMPLOT_COMMIT"
fetch_pinned third_party/hidapi "$HIDAPI_REPO" "$HIDAPI_BRANCH" "$HIDAPI_COMMIT"
fetch_pinned third_party/glfw "$GLFW_REPO" "$GLFW_BRANCH" "$GLFW_COMMIT"
echo "Ready:  cmake -S . -B build && cmake --build build --parallel"
