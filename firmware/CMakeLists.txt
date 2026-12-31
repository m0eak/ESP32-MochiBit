cmake_minimum_required(VERSION 3.16)

# Select target board (use a distinct -B build_<board> per board; run multi-board builds
# sequentially in the same working tree because IDF Component Manager shares managed_components/):
#   idf.py -B build_waveshare_216 -DBOARD=waveshare_s3_amoled_216 build
#   idf.py -B build_st7789_240    -DBOARD=esp32s3_st7789_240_3btn build
set(BOARD "waveshare_s3_amoled_216" CACHE STRING "Target board directory under firmware/boards/")

set(MOCHI_BOARD_DIR "${CMAKE_CURRENT_LIST_DIR}/boards/${BOARD}")
if(NOT EXISTS "${MOCHI_BOARD_DIR}/board.cmake")
    message(FATAL_ERROR "Unknown BOARD='${BOARD}'. Expected ${MOCHI_BOARD_DIR}/board.cmake")
endif()

# Guard against silently reusing a build directory that was configured for a different board
set(_MOCHI_BOARD_STAMP "${CMAKE_BINARY_DIR}/.mochi_board")
if(EXISTS "${_MOCHI_BOARD_STAMP}")
    file(READ "${_MOCHI_BOARD_STAMP}" _PREV_BOARD)
    string(STRIP "${_PREV_BOARD}" _PREV_BOARD)
    if(NOT "${_PREV_BOARD}" STREQUAL "${BOARD}")
        message(FATAL_ERROR
            "Build dir '${CMAKE_BINARY_DIR}' was configured for BOARD='${_PREV_BOARD}', not '${BOARD}'. "
            "Use a separate -B build_${BOARD} directory or run fullclean first.")
    endif()
elseif(EXISTS "${CMAKE_BINARY_DIR}/sdkconfig")
    message(FATAL_ERROR
        "Build dir '${CMAKE_BINARY_DIR}' already contains a legacy sdkconfig without a .mochi_board stamp. "
        "Remove '${CMAKE_BINARY_DIR}' or run fullclean before building BOARD='${BOARD}'.")
else()
    file(WRITE "${_MOCHI_BOARD_STAMP}" "${BOARD}\n")
endif()

include("${MOCHI_BOARD_DIR}/board.cmake")

if(NOT DEFINED MOCHI_BOARD_ID OR NOT DEFINED MOCHI_CHIP_ID)
    message(FATAL_ERROR "${MOCHI_BOARD_DIR}/board.cmake must define MOCHI_BOARD_ID and MOCHI_CHIP_ID")
endif()

# Inject semantic release version into esp_app_desc_t.version (override via -DPROJECT_VER=x.y.z in CI)
if(NOT DEFINED PROJECT_VER OR "${PROJECT_VER}" STREQUAL "")
    set(PROJECT_VER "1.4.9")
endif()

# Isolate sdkconfig inside each board's build directory by default so switching boards NEVER
# lets a stale firmware/sdkconfig override another board's flash size, PSRAM, or partition defaults.
if(NOT DEFINED SDKCONFIG OR "${SDKCONFIG}" STREQUAL "")
    set(SDKCONFIG "${CMAKE_BINARY_DIR}/sdkconfig")
endif()

# Expose ONLY shared components + the single selected board component so third-party BSPs
# (e.g. waveshare/esp32_s3_touch_amoled_2_16) NEVER leak into other boards' builds.
list(APPEND EXTRA_COMPONENT_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/components"
    "${MOCHI_BOARD_DIR}"
)

if(EXISTS "${MOCHI_BOARD_DIR}/sdkconfig.defaults" AND NOT DEFINED SDKCONFIG_DEFAULTS)
    set(SDKCONFIG_DEFAULTS "${MOCHI_BOARD_DIR}/sdkconfig.defaults")
endif()

message(STATUS "ESP32-MochiBit board=${BOARD} (id=${MOCHI_BOARD_ID}, chip_id=${MOCHI_CHIP_ID}, ver=${PROJECT_VER})")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(esp32_mochibit)
