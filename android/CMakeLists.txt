# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.22)
project(OpenBF42 LANGUAGES C CXX)
# The menu and Android package share the same public version.
set(app_manifest "${CMAKE_CURRENT_SOURCE_DIR}/AndroidManifest.xml")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${app_manifest}")
file(READ "${app_manifest}" manifest_xml)
if(NOT manifest_xml MATCHES [=[android:versionName="([^"]+)"]=])
    message(FATAL_ERROR "Missing android:versionName in AndroidManifest.xml")
endif()
add_compile_definitions(OPENBF42_ANDROID_VERSION="${CMAKE_MATCH_1}")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(src "${CMAKE_CURRENT_SOURCE_DIR}/../src")
file(GLOB runtime CONFIGURE_DEPENDS "${src}/*.cpp" "${src}/ai/*/*.cpp" "${src}/bfnav/*/*.cpp")
list(FILTER runtime EXCLUDE REGEX "/(main|front_feedback|front_music|front_movie|mod_extension|native_vehicle_audio|network_auth.*|remote_.*|server_discovery|bfv_.*|game_connection|server_browser|game_session|online_movement_log)\\.cpp$")
set_source_files_properties("${src}/ai_hosted_round.cpp" PROPERTIES COMPILE_OPTIONS "-std=c++20")
include_directories(include "${src}" ../vendor/minilzo "${CMAKE_BINARY_DIR}")
add_compile_options(-ffunction-sections -fdata-sections -fvisibility=hidden -Wno-psabi)
add_library(runtime STATIC ${runtime} ../vendor/minilzo/minilzo.c)
set(recast_root "${CMAKE_CURRENT_SOURCE_DIR}/../vendor/recastnavigation")
file(GLOB navigation_sources CONFIGURE_DEPENDS
    "${recast_root}/Recast/Source/*.cpp" "${recast_root}/Detour/Source/*.cpp")
add_library(bfnav_mesh STATIC ${navigation_sources})
target_include_directories(bfnav_mesh PUBLIC
    "${recast_root}/Recast/Include" "${recast_root}/Detour/Include")
target_link_libraries(runtime PUBLIC bfnav_mesh)
set(bink_dir "${CMAKE_BINARY_DIR}/../codecs/${ANDROID_ABI}")
add_library(bink STATIC ../src/front_movie.cpp ../tools/front_movie_codec.c)
target_compile_options(bink PRIVATE -idirafter "${bink_dir}")
target_link_libraries(bink PUBLIC "${bink_dir}/libavformat/libavformat.a"
    "${bink_dir}/libavcodec/libavcodec.a" "${bink_dir}/libavutil/libavutil.a" m)
add_library(openbf42 SHARED client.cpp bink_audio.cpp ../src/front_feedback.cpp)
target_compile_options(openbf42 PRIVATE -idirafter "${bink_dir}")
target_link_options(openbf42 PRIVATE -Wl,--gc-sections -Wl,-z,max-page-size=16384)
add_library(render STATIC render.cpp actor_batch.cpp)
add_library(openbf42_fhsw SHARED compat/fhsw.cpp)
target_link_libraries(openbf42_fhsw PRIVATE z)
target_link_options(openbf42_fhsw PRIVATE -Wl,--gc-sections -Wl,-z,max-page-size=16384)
add_library(match STATIC match.cpp tracer.cpp compat/registry.cpp)
add_dependencies(match openbf42_fhsw)
target_link_libraries(match PUBLIC runtime log dl)
target_link_libraries(render PUBLIC match bink GLESv3 EGL android)
target_link_libraries(openbf42 PRIVATE render aaudio)

# Optional device tests are independent of the APK build.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../tests/mobile/CMakeLists.txt")
    add_subdirectory(../tests/mobile "${CMAKE_CURRENT_BINARY_DIR}/tests/mobile" EXCLUDE_FROM_ALL)
endif()

# Inline across native library boundaries without relaxing floating-point
# semantics. Keep the AI counter replaceable in the benchmark only.
if(ANDROID AND ANDROID_ABI STREQUAL "arm64-v8a" AND CMAKE_BUILD_TYPE STREQUAL "Release" AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    foreach(target runtime render match openbf42)
        target_compile_options(${target} PRIVATE -O3 -flto=thin)
    endforeach()
    set_property(SOURCE "${src}/ai_main_clock.cpp" APPEND PROPERTY COMPILE_OPTIONS -fno-lto)
    target_link_options(runtime INTERFACE -flto=thin -Wl,--thinlto-jobs=8
        "-Wl,--thinlto-cache-dir=${CMAKE_BINARY_DIR}/thin-cache")
endif()
