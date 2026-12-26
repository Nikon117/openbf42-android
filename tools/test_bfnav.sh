#!/usr/bin/env bash
# Native host test; no Android SDK, game executable or proprietary resources required.
set -euo pipefail
cd "$(dirname "$0")/.."
CXX=${CXX:-clang++}; CC=${CC:-clang}
out=$(mktemp -d); trap 'rm -rf "$out"' EXIT
"$CC" -O2 -Ivendor/minilzo -c vendor/minilzo/minilzo.c -o "$out/minilzo.o"
"$CXX" -std=c++17 -O2 -ffunction-sections -fdata-sections -Iandroid/include -Isrc -Ivendor/minilzo \
    android/tests/bfnav_test.cpp src/bfnav/world/bfnav_world.cpp src/bfnav/world/static_collision.cpp src/collision_transform.cpp src/bfnav/infantry/walking.cpp src/bfnav/routing/local_repair.cpp src/bfnav/infantry/bfnav_orca.cpp src/bfnav/routing/bfnav_surface.cpp src/bfnav/traffic/bfnav_traffic.cpp src/bfnav/aviation/flight.cpp src/bfnav/naval/marine.cpp src/ai_navigation.cpp src/ai_path_geometry.cpp \
    src/ai_navigation_layer.cpp src/collision_mesh.cpp src/rfa.cpp "$out/minilzo.o" -Wl,--gc-sections -o "$out/bfnav_test"
"$out/bfnav_test" "$@"
