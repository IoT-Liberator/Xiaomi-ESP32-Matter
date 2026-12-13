# The robot build: mijia.vacuum.v2 as a Matter Robotic Vacuum Cleaner (robot/README.md).
# Built from this directory with the SDK pair of the 3H (ESP-IDF 6.0.3, esp-matter 1.6.1).
cmake_minimum_required(VERSION 3.16)
if(NOT DEFINED ENV{ESP_MATTER_PATH})
    message(FATAL_ERROR "Export ESP_MATTER_PATH (robot/README.md)")
endif()
set(ESP_MATTER_PATH "$ENV{ESP_MATTER_PATH}")
set(MATTER_SDK_PATH "${ESP_MATTER_PATH}/connectedhomeip/connectedhomeip")
set(CHIP_ROOT "${MATTER_SDK_PATH}")
# Resolve the same release pair as tools/build-firmware.sh on every configure.
# Keep the defaults out of the cache so a release bump updates existing builds.
if(NOT DEFINED PROJECT_VER AND NOT DEFINED PROJECT_VER_NUMBER)
    set(repo_root "${CMAKE_CURRENT_LIST_DIR}/..")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${repo_root}/CMakeLists.txt" "${repo_root}/tools/release-version.py" "${repo_root}/tools/release_policy.py")
    execute_process(COMMAND python3 -B "${repo_root}/tools/release-version.py" --defaults
                    OUTPUT_VARIABLE release_pair OUTPUT_STRIP_TRAILING_WHITESPACE
                    RESULT_VARIABLE release_status)
    if(NOT release_status STREQUAL "0" OR NOT release_pair MATCHES "^([^ ]+) ([0-9]+)$")
        message(FATAL_ERROR "Cannot read the repository firmware version")
    endif()
    set(PROJECT_VER "${CMAKE_MATCH_1}")
    set(PROJECT_VER_NUMBER "${CMAKE_MATCH_2}")
else()
    # Bench OTA scenarios supply both values, including in reduced source trees.
    if(NOT "${PROJECT_VER}" MATCHES "^(0|[1-9][0-9]?[0-9]?)\\.(0|[1-9][0-9]?[0-9]?)\\.(0|[1-9][0-9]?[0-9]?)$")
        message(FATAL_ERROR "PROJECT_VER must be X.Y.Z with parts 0-999")
    endif()
    math(EXPR rvc_number "${CMAKE_MATCH_1} * 1000000 + ${CMAKE_MATCH_2} * 1000 + ${CMAKE_MATCH_3}")
    if(rvc_number EQUAL 0 OR NOT "${PROJECT_VER_NUMBER}" STREQUAL "${rvc_number}")
        message(FATAL_ERROR "PROJECT_VER_NUMBER must match PROJECT_VER (${rvc_number} for ${PROJECT_VER})")
    endif()
endif()
# time_sntp is shared with the 3H image.
set(EXTRA_COMPONENT_DIRS "${MATTER_SDK_PATH}/config/esp32/components" "${ESP_MATTER_PATH}/components"
    "${CMAKE_CURRENT_LIST_DIR}/../components/time_sntp")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(robot_rvc_matter)
idf_build_set_property(CXX_COMPILE_OPTIONS "-std=gnu++17;-Os;-DCHIP_HAVE_CONFIG_H;-Wno-overloaded-virtual" APPEND)
idf_build_set_property(C_COMPILE_OPTIONS "-Os" APPEND)

# The same NVS correction as the 3H image (tools/nvs_page_fix.cmake): Matter shares its storage.
include(${CMAKE_CURRENT_LIST_DIR}/../tools/nvs_page_fix.cmake)
idf_component_get_property(robot_nvs_lib nvs_flash COMPONENT_LIB)
idf_component_get_property(robot_nvs_dir nvs_flash COMPONENT_DIR)
nvs_page_fix("${robot_nvs_dir}/src/nvs_page.cpp" "${CMAKE_BINARY_DIR}/nvs_page_fixed.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${robot_nvs_dir}/src/nvs_page.cpp")
get_target_property(robot_nvs_sources ${robot_nvs_lib} SOURCES)
set(robot_nvs_kept ${robot_nvs_sources})
list(FILTER robot_nvs_kept EXCLUDE REGEX "(^|/)src/nvs_page\\.cpp$")
list(LENGTH robot_nvs_sources robot_nvs_all)
list(LENGTH robot_nvs_kept robot_nvs_left)
math(EXPR robot_nvs_dropped "${robot_nvs_all} - ${robot_nvs_left}")
if(NOT robot_nvs_dropped EQUAL 1)
    message(FATAL_ERROR "nvs_flash does not compile src/nvs_page.cpp once: see tools/nvs_page_fix.cmake")
endif()
set_property(TARGET ${robot_nvs_lib} PROPERTY SOURCES ${robot_nvs_kept} "${CMAKE_BINARY_DIR}/nvs_page_fixed.cpp")
target_include_directories(${robot_nvs_lib} PRIVATE "${robot_nvs_dir}/src")
