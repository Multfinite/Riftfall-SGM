cmake_minimum_required(VERSION 3.22)

project(riftfall_sgm
    VERSION 0.2.0
    DESCRIPTION "Riftfall-SGM (S20) Stage 1: 5-level flecs TopologyGraph, SHM Vector Arena, SaveEpoch, Web-UI"
    LANGUAGES C CXX
)

option(RIFTFALL_BUILD_STAGE1 "Build full Stage 1 server & doctest suite with flecs, cpp-httplib, nlohmann_json, doctest" ON)
set(RIFTFALL_CONTRACTS_DIR "" CACHE PATH "Optional local path to Riftfall-The-Lazarus-Protocol/contracts")
set(RIFTFALL_DEPS_DIR "" CACHE PATH "Optional local path containing flecs, httplib, nlohmann_json, doctest")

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

    option(RIFTFALL_WITH_PG "PostgreSQL delta store via sqlpp11 + connector" ON)

    set(SGM_PG_SOURCES "")
    set(SGM_PG_LIBS "")
    set(SGM_PG_INCLUDE_DIRS "")
    if(RIFTFALL_WITH_PG)
        set(PostgreSQL_ROOT "C:/Program Files/PostgreSQL/18" CACHE PATH "PostgreSQL install root")
        find_package(PostgreSQL REQUIRED)
        set(SQLPP11_DIR "${RIFTFALL_DEPS_DIR}/sqlpp11")
        set(SQLPP_PG_DIR "${RIFTFALL_DEPS_DIR}/sqlpp11-connector-postgresql")
        if(EXISTS "${SQLPP11_DIR}/CMakeLists.txt")
            add_subdirectory("${SQLPP11_DIR}" sqlpp11_build EXCLUDE_FROM_ALL)
        endif()
        if(EXISTS "${SQLPP_PG_DIR}/CMakeLists.txt")
            add_subdirectory("${SQLPP_PG_DIR}" sqlpp_pg_build EXCLUDE_FROM_ALL)
        endif()
        list(APPEND SGM_PG_SOURCES src/pg_delta_store.cpp)
        list(APPEND SGM_PG_LIBS sqlpp11-connector-postgresql ${PostgreSQL_LIBRARIES})
        list(APPEND SGM_PG_INCLUDE_DIRS
            "${SQLPP11_DIR}/include"
            "${SQLPP_PG_DIR}/include"
            "${RIFTFALL_DEPS_DIR}/date/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/include/generated"
            ${PostgreSQL_INCLUDE_DIRS})
    endif()

    add_library(riftfall_sgm_lib STATIC
        src/topology.cpp
        src/projection.cpp
        src/projection_router.cpp
        src/cli_commands.cpp
        src/shm_vector_writer.cpp
        src/save_store.cpp
        src/http_server.cpp
        ${SGM_PG_SOURCES}
    )
    target_link_libraries(riftfall_sgm_lib
        PUBLIC
            riftfall_sgm_core
            ${SGM_FLECS_TARGET}
            ${SGM_HTTP_TARGET}
            ${SGM_JSON_TARGET}
            Threads::Threads
            ${SGM_PG_LIBS}
    )
    if(SGM_PG_INCLUDE_DIRS)
        target_include_directories(riftfall_sgm_lib PRIVATE ${SGM_PG_INCLUDE_DIRS})
        target_compile_definitions(riftfall_sgm_lib PUBLIC RIFTFALL_WITH_PG=1)
    endif()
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
endif()
