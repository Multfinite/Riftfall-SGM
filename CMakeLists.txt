cmake_minimum_required(VERSION 3.22)

project(riftfall_sgm
    VERSION 0.2.0
    DESCRIPTION "Riftfall-SGM (S20) Stage 1: 5-level flecs TopologyGraph, SHM Vector Arena, SaveEpoch, Web-UI"
    LANGUAGES C CXX
)

option(RIFTFALL_BUILD_STAGE1 "Build full Stage 1 server & doctest suite with flecs, cpp-httplib, nlohmann_json, doctest" ON)
option(RIFTFALL_BUILD_NOISE_OFFLINE "Build std-only offline noise/generator doctest suites (no contracts/FetchContent/network)" OFF)
set(RIFTFALL_CONTRACTS_DIR "" CACHE PATH "Optional local path to Riftfall-The-Lazarus-Protocol/contracts")
set(RIFTFALL_DEPS_DIR "" CACHE PATH "Optional local path containing flecs, httplib, nlohmann_json, doctest")
set(RIFTFALL_OFFLINE_FLECS_SUITES "" CACHE STRING "Offline suite names forced to link flecs_amalg (semicolon-separated, e.g. riftfall_offline_test_x)")

# The shared stage1 part below (contracts, riftfall_sgm_core, smoke) stays
# verbatim for every configuration except the pure offline noise build
# (RIFTFALL_BUILD_STAGE1=OFF with RIFTFALL_BUILD_NOISE_OFFLINE=ON), which must
# not touch contracts/FetchContent/network.
if(RIFTFALL_BUILD_STAGE1 OR NOT RIFTFALL_BUILD_NOISE_OFFLINE)
include(FetchContent)

if(RIFTFALL_CONTRACTS_DIR AND EXISTS "${RIFTFALL_CONTRACTS_DIR}/CMakeLists.txt")
    # Тесты контрактов живут в главном репозитории и собираются там; сервису нужен только интерфейс.
    set(RIFTFALL_CONTRACTS_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    add_subdirectory("${RIFTFALL_CONTRACTS_DIR}" contracts_build EXCLUDE_FROM_ALL)
else()
    FetchContent_Declare(
        riftfall_contracts
        GIT_REPOSITORY https://github.com/Multfinite/Riftfall-The-Lazarus-Protocol.git
        GIT_TAG main
        SOURCE_SUBDIR contracts
    )
    set(RIFTFALL_CONTRACTS_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(riftfall_contracts)
endif()

if(MSVC)
    add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
endif()

add_library(riftfall_sgm_core INTERFACE)
target_compile_features(riftfall_sgm_core INTERFACE cxx_std_20)
target_include_directories(riftfall_sgm_core
    INTERFACE
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(riftfall_sgm_core INTERFACE riftfall::contracts)

enable_testing()
add_executable(riftfall_sgm_smoke tests/test_smoke.cpp)
target_link_libraries(riftfall_sgm_smoke PRIVATE riftfall_sgm_core)
if(MSVC)
    # `/WX` включается обратно после чистки предупреждений C4244/C4324 (S0 плана).
    target_compile_options(riftfall_sgm_smoke PRIVATE /W4)
else()
    target_compile_options(riftfall_sgm_smoke PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME riftfall_sgm_smoke COMMAND riftfall_sgm_smoke)
endif()

if(RIFTFALL_BUILD_STAGE1)
    if(RIFTFALL_DEPS_DIR AND EXISTS "${RIFTFALL_DEPS_DIR}/flecs/distr/flecs.c")
        add_library(flecs_amalg STATIC "${RIFTFALL_DEPS_DIR}/flecs/distr/flecs.c")
        target_include_directories(flecs_amalg PUBLIC "${RIFTFALL_DEPS_DIR}/flecs/distr")
        add_library(httplib_hdr INTERFACE)
        target_include_directories(httplib_hdr INTERFACE "${RIFTFALL_DEPS_DIR}/httplib")
        add_library(nlohmann_hdr INTERFACE)
        target_include_directories(nlohmann_hdr INTERFACE "${RIFTFALL_DEPS_DIR}/nlohmann_json/single_include")
        add_library(doctest_hdr INTERFACE)
        target_include_directories(doctest_hdr INTERFACE "${RIFTFALL_DEPS_DIR}/doctest")

        set(SGM_FLECS_TARGET flecs_amalg)
        set(SGM_HTTP_TARGET httplib_hdr)
        set(SGM_JSON_TARGET nlohmann_hdr)
        set(SGM_DOCTEST_TARGET doctest_hdr)
    else()
        FetchContent_Declare(flecs GIT_REPOSITORY https://github.com/SanderMertens/flecs.git GIT_TAG v4.0.4)
        FetchContent_Declare(httplib GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git GIT_TAG v0.18.1)
        FetchContent_Declare(nlohmann_json GIT_REPOSITORY https://github.com/nlohmann/json.git GIT_TAG v3.11.3)
        FetchContent_Declare(doctest GIT_REPOSITORY https://github.com/doctest/doctest.git GIT_TAG v2.4.11)
        FetchContent_MakeAvailable(flecs httplib nlohmann_json doctest)

        set(SGM_FLECS_TARGET flecs::flecs_static)
        set(SGM_HTTP_TARGET httplib::httplib)
        set(SGM_JSON_TARGET nlohmann_json::nlohmann_json)
        set(SGM_DOCTEST_TARGET doctest::doctest)
    endif()

    find_package(Threads REQUIRED)

    add_library(riftfall_sgm_lib STATIC
        src/topology.cpp
        src/projection.cpp
        src/projection_router.cpp
        src/cli_commands.cpp
        src/shm_vector_writer.cpp
        src/save_store.cpp
        src/http_server.cpp
    )
    target_link_libraries(riftfall_sgm_lib
        PUBLIC
            riftfall_sgm_core
            ${SGM_FLECS_TARGET}
            ${SGM_HTTP_TARGET}
            ${SGM_JSON_TARGET}
            Threads::Threads
    )
    if(MSVC)
        # `/WX` включается обратно после чистки предупреждений C4244/C4324 (S0 плана).
        target_compile_options(riftfall_sgm_lib PRIVATE /W4)
    else()
        target_compile_options(riftfall_sgm_lib PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()

    add_executable(riftfall_sgm_service src/main.cpp)
    target_link_libraries(riftfall_sgm_service PRIVATE riftfall_sgm_lib)

    add_executable(riftfall_sgm_stage1_tests tests/test_sgm_stage1.cpp)
    target_link_libraries(riftfall_sgm_stage1_tests PRIVATE riftfall_sgm_lib ${SGM_DOCTEST_TARGET})
    add_test(NAME riftfall_sgm_stage1_tests COMMAND riftfall_sgm_stage1_tests)

    add_executable(riftfall_sgm_projection_tests tests/test_sgm_projection.cpp)
    target_link_libraries(riftfall_sgm_projection_tests PRIVATE riftfall_sgm_lib ${SGM_DOCTEST_TARGET})
    add_test(NAME riftfall_sgm_projection_tests COMMAND riftfall_sgm_projection_tests)

    # Remainder: the noise core is std-only header-only, but this doctest target
    # stays inside RIFTFALL_BUILD_STAGE1 and links riftfall_sgm_core ->
    # riftfall::contracts (FetchContent/network), so it cannot be built offline
    # without stage1/contracts. Keep existing targets intact; extracting an
    # offline std-only noise test target (doctest_hdr only) is planned for
    # M1-D2 in the clone build dir build-msvc (MSVC 14.51 + doctest/deps).
    add_executable(riftfall_sgm_noise_tests tests/test_sgm_noise_core.cpp)
    target_link_libraries(riftfall_sgm_noise_tests PRIVATE riftfall_sgm_core ${SGM_DOCTEST_TARGET})
    add_test(NAME riftfall_sgm_noise_tests COMMAND riftfall_sgm_noise_tests)
endif()

# ---------------------------------------------------------------------------
# Offline std-only build path (M1-D2): noise/generator doctest suites that use
# only include/ + doctest (+ optional flecs amalgamation). It never touches
# riftfall_sgm_core, riftfall::contracts or FetchContent/network.
#
# Usage (pure offline, nothing from stage1 is configured):
#   cmake -S . -B <build> \
#         -DRIFTFALL_BUILD_STAGE1=OFF \
#         -DRIFTFALL_BUILD_NOISE_OFFLINE=ON \
#         -DRIFTFALL_DEPS_DIR=<deps root with doctest/, optionally flecs/>
#   cmake --build <build> && ctest --test-dir <build> --output-on-failure
#
# New P0 suites are discovered automatically from tests/test_*.cpp: one
# executable per file (each file defines DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
# and cannot share a binary with another suite). CONFIGURE_DEPENDS makes the
# build system re-run configure when a suite file is added; generators that do
# not support it need a manual re-run of the cmake configure command.
# ---------------------------------------------------------------------------
if(RIFTFALL_BUILD_NOISE_OFFLINE)
    if(NOT RIFTFALL_DEPS_DIR)
        message(FATAL_ERROR
            "RIFTFALL_BUILD_NOISE_OFFLINE=ON requires -DRIFTFALL_DEPS_DIR=<dir> "
            "containing doctest/doctest/doctest.h (and optionally flecs/distr/flecs.c). "
            "The offline path does not use FetchContent or the network.")
    endif()

    set(RIFTFALL_OFFLINE_DOCTEST_DIR "${RIFTFALL_DEPS_DIR}/doctest")
    if(NOT EXISTS "${RIFTFALL_OFFLINE_DOCTEST_DIR}/doctest/doctest.h")
        message(FATAL_ERROR
            "doctest header not found at ${RIFTFALL_OFFLINE_DOCTEST_DIR}/doctest/doctest.h. "
            "Set RIFTFALL_DEPS_DIR to a local deps root containing doctest/; "
            "the offline path never falls back to FetchContent/network.")
    endif()

    enable_testing()

    if(MSVC)
        # Same baseline defines as the stage1 path (duplicates are harmless).
        add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
    endif()

    if(NOT TARGET doctest_hdr)
        add_library(doctest_hdr INTERFACE)
        target_include_directories(doctest_hdr INTERFACE "${RIFTFALL_OFFLINE_DOCTEST_DIR}")
    endif()

    # Header-only C++20 interface for the new generator/noise code under
    # include/. Deliberately separate from riftfall_sgm_core, which links
    # riftfall::contracts and therefore pulls FetchContent/network.
    add_library(riftfall_sgm_offline_headers INTERFACE)
    target_compile_features(riftfall_sgm_offline_headers INTERFACE cxx_std_20)
    target_include_directories(riftfall_sgm_offline_headers
        INTERFACE
            $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    )

    # One executable per suite file; stage1 suites are excluded because they
    # require riftfall_sgm_core -> contracts/flecs/httplib.
    file(GLOB RIFTFALL_OFFLINE_SUITE_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_*.cpp")
    list(REMOVE_ITEM RIFTFALL_OFFLINE_SUITE_SOURCES
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_smoke.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_sgm_stage1.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_sgm_projection.cpp"
    )
    list(SORT RIFTFALL_OFFLINE_SUITE_SOURCES)

    # Determine which suites use flecs before creating any flecs target: the
    # std-only noise core must not build flecs at all. A suite needs flecs when
    # its source includes flecs.h / uses flecs::, or when its name/target is
    # listed in RIFTFALL_OFFLINE_FLECS_SUITES (e.g. W9/W12 suites).
    set(_offline_flecs_targets "")
    foreach(_suite_src IN LISTS RIFTFALL_OFFLINE_SUITE_SOURCES)
        get_filename_component(_suite_name "${_suite_src}" NAME_WE)
        set(_suite_target "riftfall_offline_${_suite_name}")
        file(READ "${_suite_src}" _suite_text)
        set(_suite_needs_flecs FALSE)
        if(_suite_text MATCHES "#include[ \t]*[<\"]flecs" OR _suite_text MATCHES "flecs::")
            set(_suite_needs_flecs TRUE)
        endif()
        if(_suite_name IN_LIST RIFTFALL_OFFLINE_FLECS_SUITES OR
           _suite_target IN_LIST RIFTFALL_OFFLINE_FLECS_SUITES)
            set(_suite_needs_flecs TRUE)
        endif()
        if(_suite_needs_flecs)
            list(APPEND _offline_flecs_targets "${_suite_target}")
        endif()
    endforeach()

    # Optional flecs amalgamation: created only when a suite needs it, from
    # local deps (never FetchContent).
    set(RIFTFALL_OFFLINE_FLECS_TARGET "")
    if(_offline_flecs_targets)
        if(NOT EXISTS "${RIFTFALL_DEPS_DIR}/flecs/distr/flecs.c")
            message(FATAL_ERROR
                "Offline suites (${_offline_flecs_targets}) need flecs, but "
                "${RIFTFALL_DEPS_DIR}/flecs/distr/flecs.c was not found.")
        endif()
        if(NOT TARGET flecs_amalg)
            add_library(flecs_amalg STATIC "${RIFTFALL_DEPS_DIR}/flecs/distr/flecs.c")
            target_include_directories(flecs_amalg PUBLIC "${RIFTFALL_DEPS_DIR}/flecs/distr")
        endif()
        set(RIFTFALL_OFFLINE_FLECS_TARGET flecs_amalg)
    endif()

    foreach(_suite_src IN LISTS RIFTFALL_OFFLINE_SUITE_SOURCES)
        get_filename_component(_suite_name "${_suite_src}" NAME_WE)
        set(_suite_target "riftfall_offline_${_suite_name}")

        add_executable(${_suite_target} "${_suite_src}")
        target_link_libraries(${_suite_target}
            PRIVATE
                riftfall_sgm_offline_headers
                doctest_hdr
        )
        if(MSVC)
            target_compile_options(${_suite_target} PRIVATE /W4)
        else()
            target_compile_options(${_suite_target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
        endif()

        # Link flecs only to suites that actually use it (computed above).
        if(_suite_target IN_LIST _offline_flecs_targets)
            target_link_libraries(${_suite_target} PRIVATE ${RIFTFALL_OFFLINE_FLECS_TARGET})
        endif()

        add_test(NAME ${_suite_target} COMMAND ${_suite_target})
    endforeach()

    # C++ planet generator CLI (vector-first: SVG/GeoJSON/JSON, no raster).
    add_executable(riftfall_sgm_gen tools/gen_main.cpp)
    target_link_libraries(riftfall_sgm_gen PRIVATE riftfall_sgm_offline_headers)
    if(MSVC)
        target_compile_options(riftfall_sgm_gen PRIVATE /W4)
    else()
        target_compile_options(riftfall_sgm_gen PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
endif()
