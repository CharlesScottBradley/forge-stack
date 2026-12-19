cmake_minimum_required(VERSION 3.20)
project(forge_stack VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Homebrew prefixes on Apple Silicon
list(APPEND CMAKE_PREFIX_PATH
    "/opt/homebrew/opt/opencascade"
    "/opt/homebrew/opt/sqlite"
    "/opt/homebrew/opt/nlohmann-json"
    "/opt/homebrew/opt/z3"
)

find_package(OpenCASCADE REQUIRED)
find_package(SQLite3 REQUIRED)
find_package(nlohmann_json REQUIRED)
find_library(Z3_LIB NAMES z3 PATHS /opt/homebrew/opt/z3/lib REQUIRED)
set(Z3_INCLUDE_DIR "/opt/homebrew/opt/z3/include")

add_library(fir INTERFACE)
target_include_directories(fir INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/fir/include
)
target_link_libraries(fir INTERFACE nlohmann_json::nlohmann_json)

add_library(printguard_core STATIC
    printguard/cpp/y145_validator.cpp
    printguard/cpp/step_checker.cpp
    printguard/cpp/assist_graph.cpp
    printguard/cpp/skill_tree.cpp
)

target_include_directories(printguard_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/printguard/cpp
    ${OpenCASCADE_INCLUDE_DIR}
    ${Z3_INCLUDE_DIR}
)

target_link_libraries(printguard_core PUBLIC
    fir
    SQLite3::SQLite3
    ${Z3_LIB}
    TKDESTEP
    TKXSBase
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
target_compile_options(printguard_core PRIVATE -O3 -Wall -Wextra)
target_compile_options(printguard_cli PRIVATE -O3 -Wall -Wextra)

enable_testing()
add_executable(test_printguard_cpp printguard/tests/test_printguard_cpp.cpp)
target_link_libraries(test_printguard_cpp PRIVATE printguard_core)
target_compile_options(test_printguard_cpp PRIVATE -O3 -Wall -Wextra)
add_test(NAME printguard_cpp_unit_tests COMMAND test_printguard_cpp ${CMAKE_CURRENT_SOURCE_DIR})
