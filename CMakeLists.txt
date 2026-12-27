cmake_minimum_required(VERSION 3.16)
project(esp32_s3_tamagotchi LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(tama_core STATIC
    core/assets/food_registry.cpp
    core/assets/pet_registry.cpp
    core/engine/pet_state.cpp
    core/games/game_registry.cpp
    core/games/guess_lr_game.cpp
    core/games/mochi_vm.cpp
    core/app.cpp
)
target_include_directories(tama_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/core
)
target_compile_options(tama_core PRIVATE -Wall -Wextra -Wpedantic)

# Zero-dependency headless PC simulator (dumps 480x480 RGB frames to PPM/PNG for visual QA)
add_executable(tama_sim_headless
    platform/sim_pc/main_headless.cpp
)
target_link_libraries(tama_sim_headless PRIVATE tama_core)

# Core unit tests + Python tools & C++/JS MochiVM golden parity gate
enable_testing()
add_executable(tama_tests
    tests/test_core.cpp
)
target_link_libraries(tama_tests PRIVATE tama_core)
add_test(NAME core_unit_tests COMMAND tama_tests)
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(
        NAME python_tools_and_vm_parity
        COMMAND ${Python3_EXECUTABLE} -m unittest discover -s ${CMAKE_CURRENT_SOURCE_DIR}/tests -p "test_*.py" -v
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    )
    set_tests_properties(python_tools_and_vm_parity PROPERTIES
        ENVIRONMENT "TAMA_TESTS_BIN=$<TARGET_FILE:tama_tests>"
    )
endif()

# Optional interactive desktop simulator (auto-enabled when SDL2 is installed)
find_package(SDL2 QUIET)
if(SDL2_FOUND)
    add_executable(tama_sim_sdl2
        platform/sim_pc/main_sdl2.cpp
    )
    target_link_libraries(tama_sim_sdl2 PRIVATE tama_core SDL2::SDL2)
    message(STATUS "SDL2 found: building interactive tama_sim_sdl2")
else()
    message(STATUS "SDL2 not found: building tama_sim_headless + tama_tests (install libsdl2-dev for interactive window)")
endif()
