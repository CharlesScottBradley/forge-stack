cmake_minimum_required(VERSION 3.20)
project(forge_stack VERSION 0.3.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(FORGE_STRICT_WARNINGS "Treat C++ compiler warnings as errors (-Werror)" OFF)
option(FORGE_BUILD_VIEWER "Build optional SDL2 interactive forge_view executable" ON)

# Homebrew prefixes on macOS (harmlessly ignored on Linux)
if(APPLE)
    list(APPEND CMAKE_PREFIX_PATH
        "/opt/homebrew/opt/opencascade"
        "/opt/homebrew/opt/sqlite"
        "/opt/homebrew/opt/nlohmann-json"
        "/opt/homebrew/opt/z3"
        "/opt/homebrew/opt/sdl2-compat"
        "/opt/homebrew/opt/sdl2"
        "/usr/local/opt/opencascade"
        "/usr/local/opt/z3"
    )
endif()

find_package(Threads REQUIRED)
find_package(OpenCASCADE REQUIRED)
find_package(SQLite3 REQUIRED)
find_package(nlohmann_json REQUIRED)

find_library(Z3_LIB NAMES z3
    HINTS /opt/homebrew/opt/z3/lib /usr/local/opt/z3/lib /usr/lib /usr/lib/x86_64-linux-gnu /usr/lib/aarch64-linux-gnu
    REQUIRED
)
find_path(Z3_INCLUDE_DIR NAMES z3++.h
    HINTS /opt/homebrew/opt/z3/include /usr/local/opt/z3/include /usr/include
    REQUIRED
)

# Support both CMake FindSQLite3 (SQLite3::SQLite3 preferred on newer CMake, SQLite::SQLite3 on Ubuntu 24.04)
if(TARGET SQLite3::SQLite3)
    set(FORGE_SQLITE_TARGET SQLite3::SQLite3)
elseif(TARGET SQLite::SQLite3)
    set(FORGE_SQLITE_TARGET SQLite::SQLite3)
else()
    set(FORGE_SQLITE_TARGET ${SQLite3_LIBRARIES})
endif()

# OpenCascade 7.8+ consolidated TKSTEP + TKXDESTEP -> TKDESTEP; support both Ubuntu 24.04 (OCCT 7.6) and macOS/modern Linux (OCCT 7.8+/7.9)
if(TARGET TKDESTEP)
    set(OCCT_STEP_LIBS TKDESTEP TKXCAF TKLCAF TKCDF)
else()
    set(OCCT_STEP_LIBS TKXDESTEP TKSTEP TKSTEPAttr TKSTEPBase TKSTEP209 TKXCAF TKLCAF TKCDF)
endif()

set(FORGE_WARN_FLAGS -O3 -Wall -Wextra)
if(FORGE_STRICT_WARNINGS)
    list(APPEND FORGE_WARN_FLAGS -Werror)
endif()

add_library(fir INTERFACE)
target_include_directories(fir INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/fir/include
)
target_link_libraries(fir INTERFACE nlohmann_json::nlohmann_json)

add_library(printguard_core STATIC
    printguard/cpp/y145_validator.cpp
    printguard/cpp/step_checker.cpp
    printguard/cpp/assist_graph.cpp
    printguard/cpp/custom_overlay.cpp
    printguard/cpp/skill_tree.cpp
    printguard/cpp/weld_bom_validator.cpp
)

target_include_directories(printguard_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/printguard/cpp
)
target_include_directories(printguard_core SYSTEM PUBLIC
    ${OpenCASCADE_INCLUDE_DIR}
    ${Z3_INCLUDE_DIR}
)

target_link_libraries(printguard_core PUBLIC
    fir
    ${FORGE_SQLITE_TARGET}
    ${Z3_LIB}
    ${OCCT_STEP_LIBS}
    TKXSBase
    TKBO
    TKPrim
    TKBRep
    TKG3d
    TKG2d
    TKGeomBase
    TKTopAlgo
    TKMath
    TKernel
)

add_executable(printguard_cli printguard/cpp/main.cpp)
target_link_libraries(printguard_cli PRIVATE printguard_core)
target_compile_options(printguard_core PRIVATE ${FORGE_WARN_FLAGS})
target_compile_options(printguard_cli PRIVATE ${FORGE_WARN_FLAGS})

enable_testing()
add_executable(test_printguard_cpp printguard/tests/test_printguard_cpp.cpp)
target_link_libraries(test_printguard_cpp PRIVATE printguard_core)
target_compile_options(test_printguard_cpp PRIVATE ${FORGE_WARN_FLAGS})
add_test(NAME printguard_cpp_unit_tests COMMAND test_printguard_cpp ${CMAKE_CURRENT_SOURCE_DIR})

# --- Path 2: ForgeECS (C++20 SoA Industrial-Economics Factory Sandbox + OpenUSD) ---
add_library(forge_ecs_core STATIC
    forge_ecs/cpp/brick_catalog.cpp
    forge_ecs/cpp/spatial_checker.cpp
    forge_ecs/cpp/soa_des_engine.cpp
    forge_ecs/usd_export/usd_exporter.cpp
)
target_include_directories(forge_ecs_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/forge_ecs/cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/forge_ecs/usd_export
)
target_link_libraries(forge_ecs_core PUBLIC fir Threads::Threads)
target_compile_options(forge_ecs_core PRIVATE ${FORGE_WARN_FLAGS})

add_executable(forge_ecs_cli forge_ecs/cpp/main.cpp)
target_link_libraries(forge_ecs_cli PRIVATE forge_ecs_core)
target_compile_options(forge_ecs_cli PRIVATE ${FORGE_WARN_FLAGS})

add_executable(test_forge_ecs_cpp forge_ecs/tests/test_forge_ecs_cpp.cpp)
target_link_libraries(test_forge_ecs_cpp PRIVATE forge_ecs_core)
target_compile_options(test_forge_ecs_cpp PRIVATE ${FORGE_WARN_FLAGS})
add_test(NAME forge_ecs_cpp_unit_tests COMMAND test_forge_ecs_cpp)

# Optional 120 FPS SDL2 Interactive Factory Viewport (forge-view)
if(FORGE_BUILD_VIEWER)
    find_package(SDL2 QUIET)
    if(SDL2_FOUND)
        add_executable(forge_view forge_ecs/viewer/forge_view.cpp)
        target_link_libraries(forge_view PRIVATE forge_ecs_core SDL2::SDL2)
        target_compile_options(forge_view PRIVATE ${FORGE_WARN_FLAGS})
    endif()
endif()
