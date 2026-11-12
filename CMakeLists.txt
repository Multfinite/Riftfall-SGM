cmake_minimum_required(VERSION 3.22)

project(riftfall_sgm
    VERSION 0.1.0
    DESCRIPTION "Riftfall-SGM (S20) Stage 0 service skeleton"
    LANGUAGES CXX
)

option(RIFTFALL_FETCH_DEPS "Fetch flecs, cpp-httplib, nlohmann_json, doctest via FetchContent" OFF)
set(RIFTFALL_CONTRACTS_DIR "" CACHE PATH "Optional local path to Riftfall-The-Lazarus-Protocol/contracts")

include(FetchContent)

if(RIFTFALL_CONTRACTS_DIR AND EXISTS "${RIFTFALL_CONTRACTS_DIR}/CMakeLists.txt")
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

add_library(riftfall_sgm_core INTERFACE)
target_compile_features(riftfall_sgm_core INTERFACE cxx_std_20)
target_include_directories(riftfall_sgm_core
    INTERFACE
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(riftfall_sgm_core INTERFACE riftfall::contracts)

if(RIFTFALL_FETCH_DEPS)
    FetchContent_Declare(flecs GIT_REPOSITORY https://github.com/SanderMertens/flecs.git GIT_TAG v4.0.4)
    FetchContent_Declare(httplib GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git GIT_TAG v0.18.1)
    FetchContent_Declare(nlohmann_json GIT_REPOSITORY https://github.com/nlohmann/json.git GIT_TAG v3.11.3)
    FetchContent_Declare(doctest GIT_REPOSITORY https://github.com/doctest/doctest.git GIT_TAG v2.4.11)
    FetchContent_MakeAvailable(flecs httplib nlohmann_json doctest)

    target_link_libraries(riftfall_sgm_core INTERFACE
        flecs::flecs_static httplib::httplib nlohmann_json::nlohmann_json doctest::doctest
    )
    target_compile_definitions(riftfall_sgm_core INTERFACE
        RIFTFALL_HAS_FLECS=1
        RIFTFALL_HAS_HTTPLIB=1
        RIFTFALL_HAS_NLOHMANN_JSON=1
        RIFTFALL_HAS_DOCTEST=1
    )
endif()

add_executable(riftfall_sgm_service src/main.cpp)
target_link_libraries(riftfall_sgm_service PRIVATE riftfall_sgm_core)
if(MSVC)
    target_compile_options(riftfall_sgm_service PRIVATE /W4 /WX)
else()
    target_compile_options(riftfall_sgm_service PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

enable_testing()
add_executable(riftfall_sgm_smoke tests/test_smoke.cpp)
target_link_libraries(riftfall_sgm_smoke PRIVATE riftfall_sgm_core)
if(MSVC)
    target_compile_options(riftfall_sgm_smoke PRIVATE /W4 /WX)
else()
    target_compile_options(riftfall_sgm_smoke PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME riftfall_sgm_smoke COMMAND riftfall_sgm_smoke)
