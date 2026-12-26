#!/usr/bin/env bash
# Host test of the Android plan scheduling branch, without Android-only CPU
# affinity instrumentation. This is not an NDK link or device execution.
set -euo pipefail
cd "$(dirname "$0")/.."
CXX=${CXX:-clang++}; CC=${CC:-clang}
out=$(mktemp -d); trap 'rm -rf "$out"' EXIT
flags=(-std=c++17 -O1 -ffunction-sections -fdata-sections -Iandroid/include -Isrc -Ivendor/minilzo)
"$CC" -O2 -Ivendor/minilzo -c vendor/minilzo/minilzo.c -o "$out/minilzo.o"
for src in ai_bot_runtime ai_main_clock; do
    "$CXX" "${flags[@]}" -DOPENBF42_HOST_ANDROID_PLAN_TEST -c "src/$src.cpp" -o "$out/$src.o"
done
"$CXX" "${flags[@]}" android/tests/team_tactics_test.cpp src/bfnav/traffic/bfnav_traffic.cpp src/ai_astar.cpp src/ai_local_search.cpp src/ai_navigation.cpp src/ai_path_geometry.cpp src/ai_navigation_layer.cpp src/ai_path_progress.cpp src/ai_path_smoothing.cpp src/ai_potential_obstacles.cpp src/ai/decision/ai_bot_decisions.cpp src/ai/decision/ai_bot_morale.cpp src/ai_goto_waypoint.cpp src/ai/decision/ai_plan.cpp src/ai_start_avoidance.cpp src/ai_waypoints.cpp src/ai_waypoint_orders.cpp src/ai_known_information.cpp src/ai/perception/ai_information_grid.cpp src/ai/strategy/ai_strategic_area_registry.cpp src/ai/strategy/ai_strategic_runtime.cpp src/soldier_lifecycle.cpp src/frame_workers.cpp src/rfa.cpp src/ai_runtime_lifecycle.cpp src/object_graph.cpp src/collision_transform.cpp "$out/minilzo.o" "$out/ai_bot_runtime.o" "$out/ai_main_clock.o" -Wl,--gc-sections -pthread -o "$out/team_tactics_test"
"$out/team_tactics_test"
