# Select the RVC adapter while building the same platform sources as the 3H.
set(SHARED "${CMAKE_CURRENT_LIST_DIR}/../../main")
include("${SHARED}/platform_sources.cmake")
option(RVC_BENCH_AMICRO "Isolated ESP32 with an in-memory Amicro and no UART1 pins" OFF)
option(RVC_BENCH_J1 "Use the temporary J1 station setup on an isolated bench" OFF)
option(RVC_UART_DIAGNOSTICS "Numeric MIoT activity on J1 and the enrolled LAN service" OFF)
option(RVC_MIOT_CONTROL "Allow MIoT SET and ACTION through the product RPC dispatcher" OFF)
option(RVC_XIAOMI_CLOUD "Enable the Xiaomi transport on an enrolled MJSTG1" OFF)
if(NOT RVC_BENCH_J1)
    list(APPEND PLATFORM_SRCS ${PLATFORM_NETWORK_SRCS}
         "${SHARED}/ble_policy.cpp" "${SHARED}/service_plan.c"
         "${SHARED}/matter_lan_token.cpp"
         "${SHARED}/service_manager.c"
         "${SHARED}/../products/mijia.vacuum.v2/lan_rpc.cpp")
    if(RVC_XIAOMI_CLOUD)
        list(APPEND PLATFORM_SRCS "${SHARED}/xiaomi_cloud.cpp" "${SHARED}/xiaomi_cloud_session.cpp"
             "${SHARED}/xiaomi_ots.c" "${SHARED}/xiaomi_property_report.cpp"
             "${SHARED}/xiaomi_event_report.cpp")
    endif()
    if(CONFIG_ENABLE_OTA_REQUESTOR)
        list(APPEND PLATFORM_SRCS "rvc_ota.cpp" "${SHARED}/boot_health.c"
             "${SHARED}/ota_identity.c" "${SHARED}/matter_ota.cpp"
             "${SHARED}/xiaomi_ota.cpp" "${SHARED}/xiaomi_http.cpp")
    endif()
endif()
option(RVC_SOFTAP_LAB "Run the empty-station SoftAP fixture in esp-emu only" OFF)
set(RVC_SOFTAP_ADAPTER "" CACHE FILEPATH "Authorized SoftAP transport implementing rvc_softap_radio.h")
set(RVC_SOFTAP_UDP_PROVIDER "" CACHE FILEPATH "Device pairing provider implementing rvc_softap_udp.h")
option(RVC_SOFTAP_OWNER "Enable Xiaomi Home setup on an unconfigured RVC" OFF)
if(RVC_SOFTAP_OWNER)
    if(RVC_SOFTAP_UDP_PROVIDER OR NOT RVC_XIAOMI_CLOUD)
        message(FATAL_ERROR "Owner setup requires the Xiaomi FULL profile and its own provider")
    endif()
    set(RVC_SOFTAP_UDP_PROVIDER "rvc_softap_owner.cpp")
endif()
if(RVC_SOFTAP_UDP_PROVIDER)
    if(RVC_SOFTAP_LAB OR RVC_SOFTAP_ADAPTER OR RVC_BENCH_J1)
        message(FATAL_ERROR "Select a single SoftAP provider with the full Wi-Fi broker")
    endif()
    list(APPEND PLATFORM_SRCS "rvc_softap_udp.cpp" "rvc_softap_miio.cpp"
         "${RVC_SOFTAP_UDP_PROVIDER}")
elseif(RVC_SOFTAP_LAB)
    set(RVC_SOFTAP_ADAPTER "rvc_softap_lab.cpp")
endif()
if(RVC_SOFTAP_ADAPTER AND NOT RVC_BENCH_J1)
    list(APPEND PLATFORM_SRCS "${RVC_SOFTAP_ADAPTER}")
endif()
if((RVC_SOFTAP_ADAPTER OR RVC_SOFTAP_UDP_PROVIDER) AND NOT RVC_BENCH_J1)
    list(APPEND PLATFORM_SRCS "rvc_softap_radio.cpp")
endif()
if(RVC_BENCH_AMICRO)
    list(APPEND PLATFORM_SRCS "${SHARED}/../sim/rvc/bench_peer.c")
endif()
idf_component_register(
    SRCS ${PLATFORM_SRCS} "${SHARED}/../products/mijia.vacuum.v2/application.c"
         "${SHARED}/../products/mijia.vacuum.v2/lan_service.cpp"
         "rvc_model.c" "rvc_spec.c" "robot_link.c" "matter_rvc.cpp" "rvc_watchdog.c"
    INCLUDE_DIRS "." "${SHARED}"
    REQUIRES esp_driver_uart esp_timer esp_hw_support esp_event esp_netif esp_wifi esp_partition nvs_flash
             esp_app_format app_update esp-tls time_sntp esp_matter bt bootloader_support efuse mbedtls lwip espressif__cjson)
target_compile_definitions(${COMPONENT_LIB} PRIVATE MIOT_PRODUCT_MJSTG1=1 RVC_BENCH_J1=$<BOOL:${RVC_BENCH_J1}>)
# Preserve the RTC offsets across OTA in either direction. Pull the UART
# guard and (on OTA builds) boot health from libmain before the new watchdog
# record. The linker lays out .rtc_noinit in archive extraction order.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u miot_uart_init")
if(CONFIG_ENABLE_OTA_REQUESTOR AND NOT RVC_BENCH_J1)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-u boot_health_begin")
endif()
# Use IDF's V1 LOG_FORMAT colors in the robot component only. Keep the
# global SDK/CHIP verbosity and the original bootloader unchanged.
target_compile_definitions(${COMPONENT_LIB} PRIVATE ESP_LOG_COLOR_DISABLED=0)
target_compile_options(${COMPONENT_LIB} PRIVATE -fstack-usage)
if(NOT RVC_BENCH_J1)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE RVC_MIOT_RPC=1)
    if(RVC_MIOT_CONTROL)
        target_compile_definitions(${COMPONENT_LIB} PRIVATE RVC_MIOT_CONTROL=1)
    endif()
    if(RVC_XIAOMI_CLOUD)
        target_compile_definitions(${COMPONENT_LIB} PRIVATE RVC_XIAOMI_CLOUD=1)
    endif()
endif()
if(RVC_SOFTAP_OWNER)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE RVC_SOFTAP_OWNER=1)
endif()
if(RVC_UART_DIAGNOSTICS)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE MIOT_UART_STATS=1)
endif()

if((RVC_SOFTAP_ADAPTER OR RVC_SOFTAP_UDP_PROVIDER) AND NOT RVC_BENCH_J1)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE RVC_SOFTAP=1)
endif()

if(RVC_BENCH_AMICRO)
    target_include_directories(${COMPONENT_LIB} PRIVATE "${SHARED}/../sim/rvc")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE RVC_BENCH_AMICRO=1)
endif()
