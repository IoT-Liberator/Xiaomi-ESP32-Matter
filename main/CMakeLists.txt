include("${CMAKE_CURRENT_LIST_DIR}/platform_sources.cmake")
set(APP_SRCS ${PLATFORM_SRCS} ${PLATFORM_NETWORK_SRCS}
    "${CMAKE_CURRENT_LIST_DIR}/../products/zhimi.airpurifier.mb3/application.c"
    "diag_journal.c"
    "update_progress.c"


    "xiaomi_rpc.cpp"
    "xiaomi_ots.c"
    "xiaomi_cloud_session.cpp"
    "xiaomi_cloud.cpp"
    "xiaomi_property_report.cpp"
    "xiaomi_event_report.cpp"
    "xiaomi_ota.cpp"
    "xiaomi_http.cpp"
    "matter_runtime.cpp"
    "matter_bridge.c"
    "matter_fan_map.c"
    "favorite_speed.c"
    "matter_ota.cpp"
    "ota_identity.c"
    "matter_lifecycle.cpp"
    "matter_lan_token.cpp"
    "admin_arm.c"
    "matter_store_gate.c"
    "purifier_model.c"
    "purifier_profile.c"
    "matter_features.cpp"
    "purifier_settings.cpp"
    "purifier_particles.c"
    "purifier_automation.cpp"
    "matter_electrical.cpp"
    "matter_vendor.cpp"
    "matter_binding.cpp")

# The MCU link is MIIO in every image (mcu_link_miio.c). Where the MCU runs this project's
# firmware the image also speaks the MIIO extensions of docs/MIIO_EXTENSIONS.md (miot_ext.c) and
# mcu_port.c owns the UART, to hand it to the MCU updater.
list(APPEND APP_SRCS "miot_map_3h.c" "mcu_link_miio.c")
if(CONFIG_MCU_MIIO_EXT)
    list(APPEND APP_SRCS "miot_ext.c" "mcu_port.c")
endif()
if(PURIFIER_PROFILE STREQUAL "all")
    list(APPEND APP_SRCS "purifier_select.c")
endif()
if(CONFIG_MCU_MIIO_EXT)
    # The Auto and Sleep curve profiles (docs/AUTO_CURVE.md), on every purifier. Whether they act is
    # the MCU's to say: the curve capability in 91:2.
    list(APPEND APP_SRCS "autocurve_state.c" "autocurve_store.c" "autocurve_sync.c"
         "autocurve_switch.c" "autocurve_start.c" "autocurve_matter.c" "autocurve_safe.c"
         "autocurve_link.c"
         "matter_autocurve.cpp" "matter_autocurve_check.cpp")
endif()
if(CONFIG_MCU_MIIO_EXT)
    # MCU images (main/stm32_update.h): the store in `mimcu`, the download, the hand-over and the
    # sender to the stock bootloader. Only where the MCU runs this project's firmware: an image
    # for a stock MCU must contain none of it (tools/check-mcu-link-symbols.py).
    list(APPEND APP_SRCS "stm32_update_store.c" "stm32_update_sender.c" "stm32_update_fetch.cpp"
         "stm32_update_job.cpp" "stm32_update_link.c" "mcu_auto.c")
endif()

# The application itself confirms or gives up a new image (main/boot_health.h): the bootloader
# on the unit is the manufacturer's.
list(APPEND APP_SRCS "boot_health.c")
# What the unit needs to run, from what it knows about itself (docs/SERVICE_LIFECYCLE.md).
# Built in every image; only a diagnostic build prints the plan (CONFIG_SERVICE_PLAN_LOG).
list(APPEND APP_SRCS "service_plan.c" "device_state.c" "device_state_port.cpp" "service_report.c" "heap_trace_hooks.c"
     "ble_policy.cpp" "service_manager.c" "service_manager_port.c")

# The vendor's Bluetooth LE side beside Matter's (main/ble_coordinator.h, docs/XIAOMI_BLE.md): one
# owner of advertising and of the routing between the two services. Off unless CONFIG_XIAOMI_BLE:
# an image without the option contains none of it.
if(CONFIG_XIAOMI_BLE)
    list(APPEND APP_SRCS "ble_coordinator.c" "ble_coordinator_port.c" "ble_adv_arbiter.c"
         "ble_router.c" "xiaomi_beacon.c" "xiaomi_ble_auth.c" "xiaomi_ble_session.c" "xiaomi_ble_net.c")
endif()

set(APP_REQUIRES esp_driver_uart esp_timer esp_hw_support esp_event esp_netif time_sntp esp_matter
    nvs_flash esp_partition app_update esp_wifi espressif__cjson mbedtls esp-tls efuse bootloader_support bt)

idf_component_register(SRCS ${APP_SRCS}
                       INCLUDE_DIRS "."
                       REQUIRES ${APP_REQUIRES})

# After registration: ESP-IDF first evaluates this file in script mode to collect requirements,
# where source properties cannot be set.
if(PURIFIER_PROFILE STREQUAL "all")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE PURIFIER_UNIFIED=1)
elseif(NOT PURIFIER_PROFILE STREQUAL "mb3")
    string(TOUPPER "${PURIFIER_PROFILE}" profile)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE "PURIFIER_${profile}=1")
    if(PURIFIER_VARIANT STREQUAL "candidate")
        target_compile_definitions(${COMPONENT_LIB} PRIVATE PURIFIER_CANDIDATE=1)
    endif()
endif()
if(CONFIG_MCU_MIIO_EXT AND NOT PURIFIER_PROFILE MATCHES "^(za1|all)$")
    # PM2.5 up to 1000 ug/m3 from this project's MCU firmware and the bound sensor (docs/AUTO_CURVE.md,
    # "Information"); the MIIO-only image keeps 600.
    target_compile_definitions(${COMPONENT_LIB} PRIVATE PURIFIER_PM_MAX=1000)
endif()
if(CONFIG_MCU_MIIO_EXT)
    # The public key that this project's MCU firmware must be signed with (docs/MCU_UPDATE.md,
    # "Who made the image"): a P-256 key in PEM, which tools/build-firmware.sh puts beside the
    # project. The image links it as 65 bytes of constant data.
    set(mcu_key "${PROJECT_DIR}/mcu-signing-key.pub.pem")
    if(NOT EXISTS "${mcu_key}")
        message(FATAL_ERROR "No public key for MCU images: give MCU_SIGNING_PUBKEY to "
                            "tools/build-firmware.sh (docs/MCU_UPDATE.md)")
    endif()
    idf_build_get_property(python PYTHON)
    set(mcu_key_source "${CMAKE_CURRENT_BINARY_DIR}/stm32_update_key.c")
    add_custom_command(OUTPUT "${mcu_key_source}"
                       COMMAND "${python}" "${PROJECT_DIR}/tools/sign-mcu-image.py" c-source
                               "${mcu_key}" "${mcu_key_source}"
                       DEPENDS "${mcu_key}" "${PROJECT_DIR}/tools/sign-mcu-image.py"
                               "${PROJECT_DIR}/tools/mcu_signature.py"
                       VERBATIM)
    target_sources(${COMPONENT_LIB} PRIVATE "${mcu_key_source}")
    # The controller firmware this application belongs with, and where it comes from
    # (docs/MCU_UPDATE.md, "By itself"). A test gives another MCU_RELEASE_URL.
    file(STRINGS "${PROJECT_DIR}/mcu-release.txt" mcu_release LIMIT_COUNT 1)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${PROJECT_DIR}/mcu-release.txt")
    if(NOT mcu_release MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
        message(FATAL_ERROR "mcu-release.txt: ${mcu_release} is not X.Y.Z")
    endif()
    set(MCU_RELEASE_URL "http://ota.iot-liberator.org/stm32" CACHE STRING "Folder of the controller releases")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE MCU_RELEASE="${mcu_release}" MCU_RELEASE_URL="${MCU_RELEASE_URL}")
endif()

# Every write to NVS goes through the gate that keeps Matter's storage from filling up
# (matter_store_gate.c): the linker redirects the C interface of nvs_flash that stores a value or
# opens and closes a handle, for every component of the image. tools/verify-firmware.py requires
# each wrapper in the linked image.
foreach(symbol nvs_open nvs_open_from_partition nvs_close nvs_set_i8 nvs_set_u8 nvs_set_i16
        nvs_set_u16 nvs_set_i32 nvs_set_u32 nvs_set_i64 nvs_set_u64 nvs_set_str nvs_set_blob)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=${symbol}")
endforeach()
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u __wrap_nvs_set_blob")

# The coordinator stands in front of the NimBLE functions the Matter SDK advertises and registers
# its service with: the linker redirects every caller of them to main/ble_coordinator.c.
# tools/verify-firmware.py requires each wrapper in an image with the option and none without.
if(CONFIG_XIAOMI_BLE)
    foreach(ble_symbol ble_gap_adv_start ble_gap_adv_stop ble_gap_adv_active ble_gap_adv_set_data
            ble_gap_adv_rsp_set_data ble_gatts_add_svcs)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=${ble_symbol}")
    endforeach()
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-u __wrap_ble_gap_adv_start")
endif()

# Retain stack usage evidence for the bounded RX/parser call chain.
target_compile_options(${COMPONENT_LIB} PRIVATE -fstack-usage)
