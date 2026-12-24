cmake_minimum_required(VERSION 3.16)
if(NOT DEFINED ENV{ESP_MATTER_PATH})
    message(FATAL_ERROR "Export ESP_MATTER_PATH using tools/build-firmware.sh")
endif()
set(ESP_MATTER_PATH "$ENV{ESP_MATTER_PATH}")
set(MATTER_SDK_PATH "${ESP_MATTER_PATH}/connectedhomeip/connectedhomeip")
set(CHIP_ROOT "${MATTER_SDK_PATH}")
set(PROJECT_VER "0.9.3" CACHE STRING "Firmware version string")
set(PROJECT_VER_NUMBER 9003 CACHE STRING "Monotonically increasing Matter OTA version")
# The firmware derives X*1000000+Y*1000+Z from the version string and refuses to install an update
# while it disagrees with the Matter number (main/ota_identity.c): an image built with the two out
# of step can never update itself.
if(NOT PROJECT_VER MATCHES "^(0|[1-9][0-9]?[0-9]?)\\.(0|[1-9][0-9]?[0-9]?)\\.(0|[1-9][0-9]?[0-9]?)$")
    message(FATAL_ERROR "PROJECT_VER ${PROJECT_VER} is not X.Y.Z with parts 0-999")
endif()
math(EXPR threeh_ver_number "${CMAKE_MATCH_1} * 1000000 + ${CMAKE_MATCH_2} * 1000 + ${CMAKE_MATCH_3}")
if(NOT PROJECT_VER_NUMBER EQUAL threeh_ver_number)
    message(FATAL_ERROR "PROJECT_VER_NUMBER ${PROJECT_VER_NUMBER} must be ${threeh_ver_number} for ${PROJECT_VER}")
endif()
set(EXTRA_COMPONENT_DIRS "${MATTER_SDK_PATH}/config/esp32/components" "${ESP_MATTER_PATH}/components")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
set(PURIFIER_PROFILE "mb3" CACHE STRING "Purifier controller profile")
set(PURIFIER_VARIANT "sim" CACHE STRING "Additional models: sim or candidate")
set_property(CACHE PURIFIER_VARIANT PROPERTY STRINGS sim candidate)
set_property(CACHE PURIFIER_PROFILE PROPERTY STRINGS mb3 meb1 mb5 vb4 za1 all)
if(PURIFIER_PROFILE STREQUAL "mb3")
    project(airpurifier_3h_matter)
elseif(PURIFIER_PROFILE STREQUAL "all")
    # One image for the five models, which finds the model at the start (docs/UNIFIED_IMAGE.md).
    project(airpurifier_matter)
elseif(PURIFIER_PROFILE MATCHES "^(meb1|mb5|vb4|za1)$")
    # The signed ESP application descriptor is the model boundary for OTA.
    if(PURIFIER_VARIANT STREQUAL "candidate")
        project(airpurifier_${PURIFIER_PROFILE}_matter)
    elseif(PURIFIER_VARIANT STREQUAL "sim")
        project(airpurifier_${PURIFIER_PROFILE}_sim)
    else()
        message(FATAL_ERROR "Unknown PURIFIER_VARIANT: ${PURIFIER_VARIANT}")
    endif()
else()
    message(FATAL_ERROR "Unknown PURIFIER_PROFILE: ${PURIFIER_PROFILE}")
endif()
target_link_options(${CMAKE_PROJECT_NAME}.elf PRIVATE "-Wl,--size-opt")
idf_build_set_property(CXX_COMPILE_OPTIONS "-std=gnu++17;-Os;-DCHIP_HAVE_CONFIG_H;-Wno-overloaded-virtual" APPEND)
idf_build_set_property(C_COMPILE_OPTIONS "-Os" APPEND)

# NVS: ESP-IDF's nvs_page.cpp with the one correction of tools/nvs_page_fix.cmake, compiled in its
# place (docs/STORAGE_MAP.md, "A blob replacement and power loss"). The SDK checkout is not edited.
include(tools/nvs_page_fix.cmake)
idf_component_get_property(threeh_nvs_lib nvs_flash COMPONENT_LIB)
idf_component_get_property(threeh_nvs_dir nvs_flash COMPONENT_DIR)
nvs_page_fix("${threeh_nvs_dir}/src/nvs_page.cpp" "${CMAKE_BINARY_DIR}/nvs_page_fixed.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${threeh_nvs_dir}/src/nvs_page.cpp")
get_target_property(threeh_nvs_sources ${threeh_nvs_lib} SOURCES)
set(threeh_nvs_kept ${threeh_nvs_sources})
list(FILTER threeh_nvs_kept EXCLUDE REGEX "(^|/)src/nvs_page\\.cpp$")
list(LENGTH threeh_nvs_sources threeh_nvs_all)
list(LENGTH threeh_nvs_kept threeh_nvs_left)
math(EXPR threeh_nvs_dropped "${threeh_nvs_all} - ${threeh_nvs_left}")
if(NOT threeh_nvs_dropped EQUAL 1)
    message(FATAL_ERROR "nvs_flash does not compile src/nvs_page.cpp once: see tools/nvs_page_fix.cmake")
endif()
set_property(TARGET ${threeh_nvs_lib} PROPERTY SOURCES ${threeh_nvs_kept} "${CMAKE_BINARY_DIR}/nvs_page_fixed.cpp")
target_include_directories(${threeh_nvs_lib} PRIVATE "${threeh_nvs_dir}/src")

# Diagnostics policy (docs/SIZE_BUDGET.md). The configured log level, error, applies to the
# application, to the Matter stack and to the two ESP-IDF components whose error lines report
# what nothing else reports: esp_system (task watchdog, start-up) and esp-tls (TLS sessions).
# Every other ESP-IDF component is compiled without log statements. Its failures still reach the
# caller as error codes, and the Matter platform layer prints those with their names. vfs sets its
# own level in its source.
set(THREEH_LOGGING_COMPONENTS main time_sntp chip esp_matter esp_system esp-tls vfs)
idf_build_get_property(threeh_components BUILD_COMPONENTS)
foreach(threeh_component ${threeh_components})
    # CONFIG_THREEH_TEST_LOGGING (main/Kconfig, tools/e2e-test-image.kconfig): the simulation's own image keeps them.
    if(NOT threeh_component IN_LIST THREEH_LOGGING_COMPONENTS AND NOT CONFIG_THREEH_TEST_LOGGING)
        idf_component_get_property(threeh_library ${threeh_component} COMPONENT_LIB)
        get_target_property(threeh_type ${threeh_library} TYPE)
        if(NOT threeh_type STREQUAL "INTERFACE_LIBRARY")
            target_compile_definitions(${threeh_library} PRIVATE LOG_LOCAL_LEVEL=0)
        endif()
    endif()
endforeach()
