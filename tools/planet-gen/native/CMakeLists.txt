cmake_minimum_required(VERSION 3.16)
project(planetgen_kernels LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(PLANETGEN_BUILD_TESTS "Build native smoke tests" OFF)

add_library(planetgen_kernels SHARED
    src/kernels.cpp
    src/point_in_polygon.cpp
    src/moisture.cpp
    src/ocean.cpp
)

target_include_directories(planetgen_kernels
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_definitions(planetgen_kernels
    PRIVATE
        PLANETGEN_KERNELS_EXPORTS
)

if (MSVC)
    target_compile_options(planetgen_kernels PRIVATE /W4 /permissive-)
else()
    target_compile_options(planetgen_kernels PRIVATE -Wall -Wextra -Wpedantic)
endif()

set_target_properties(planetgen_kernels PROPERTIES
    OUTPUT_NAME planetgen_kernels
    POSITION_INDEPENDENT_CODE ON
)

# Install target (optional): puts dll/so into native/build/install/bin|lib.
install(TARGETS planetgen_kernels
    RUNTIME DESTINATION bin
    LIBRARY DESTINATION lib
    ARCHIVE DESTINATION lib
)
install(FILES include/planetgen_kernels.h DESTINATION include)
