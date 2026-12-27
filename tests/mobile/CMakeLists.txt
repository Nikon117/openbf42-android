# SPDX-License-Identifier: GPL-3.0-or-later
# Keep the existing test commands and output paths for device-side runs.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
include_directories("${PROJECT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}")

add_executable(smoke EXCLUDE_FROM_ALL smoke.cpp)
target_link_libraries(smoke PRIVATE render)

add_executable(menu_test EXCLUDE_FROM_ALL menu_test.cpp)
target_link_libraries(menu_test PRIVATE render)

add_executable(frame_worker_test EXCLUDE_FROM_ALL frame_workers_test.cpp ${src}/frame_workers.cpp)
add_executable(team_tactics_test EXCLUDE_FROM_ALL team_tactics_test.cpp)
target_link_libraries(team_tactics_test PRIVATE runtime)
add_executable(bfnav_test EXCLUDE_FROM_ALL bfnav_test.cpp mesh_tests.cpp)
target_compile_definitions(bfnav_test PRIVATE OPENBF42_TEST_MESH)
target_link_libraries(bfnav_test PRIVATE runtime)
add_executable(dds_test EXCLUDE_FROM_ALL check_dds_upload.cpp)
target_link_libraries(dds_test PRIVATE runtime)
add_executable(benchmark EXCLUDE_FROM_ALL benchmark.cpp replay_clock.cpp)
add_executable(check_av EXCLUDE_FROM_ALL check_av.cpp)
target_link_libraries(check_av PRIVATE render aaudio)
target_link_libraries(benchmark PRIVATE render aaudio)
# Test-only clock for comparing identical AI budget decisions across builds.
target_link_options(benchmark PRIVATE -Wl,--wrap=_ZN2bf26nativeAiPerformanceCounterEv -Wl,--wrap=glDrawElements -Wl,--wrap=glDrawArrays -Wl,--wrap=glDrawElementsInstanced)

add_executable(mobile_test EXCLUDE_FROM_ALL mobile_test.cpp)
target_link_libraries(mobile_test PRIVATE render)

add_executable(view_test EXCLUDE_FROM_ALL view_test.cpp)
target_link_libraries(view_test PRIVATE render)

add_executable(catalog_check EXCLUDE_FROM_ALL catalog_check.cpp)
target_link_libraries(catalog_check PRIVATE render)

# Exercise the same factories without mounting extra roots in the APK.
add_executable(component_test EXCLUDE_FROM_ALL component_test.cpp
    ${src}/vehicle_model.cpp ${src}/vehicle_weapons.cpp)
target_compile_definitions(component_test PRIVATE OPENBF42_COMPONENT_TEST)
target_link_libraries(component_test PRIVATE render aaudio)

add_executable(kit_test EXCLUDE_FROM_ALL kit_test.cpp ${src}/soldier_inventory.cpp)
target_compile_definitions(kit_test PRIVATE OPENBF42_KIT_TEST)
target_link_libraries(kit_test PRIVATE render aaudio)

add_executable(mod_test EXCLUDE_FROM_ALL mod_test.cpp replay_clock.cpp)
target_link_libraries(mod_test PRIVATE render dl aaudio)
target_sources(mod_test PRIVATE navigation_lab.cpp)
target_compile_definitions(mod_test PRIVATE OPENBF42_NAVIGATION_LAB)
target_link_options(mod_test PRIVATE -Wl,--wrap=__cxa_throw -Wl,--wrap=_ZN2bf26nativeAiPerformanceCounterEv)
# Exercise catalog vehicles independently of map spawner timing and team locks.
add_executable(vehicle_test EXCLUDE_FROM_ALL mod_test.cpp ${src}/vehicle_model.cpp)
target_compile_definitions(vehicle_test PRIVATE OPENBF42_COMPONENT_TEST)
target_link_libraries(vehicle_test PRIVATE render dl aaudio)
target_link_options(vehicle_test PRIVATE -Wl,--wrap=__cxa_throw)
