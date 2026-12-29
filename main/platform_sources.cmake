# Identical translation units, compiled once for the selected ESP32 product.
# The profile supplies application.c, Matter endpoints and the RPC surface.
set(PLATFORM_SRCS
    "${CMAKE_CURRENT_LIST_DIR}/app_main.c"
    "${CMAKE_CURRENT_LIST_DIR}/miot_protocol.c"
    "${CMAKE_CURRENT_LIST_DIR}/miot_uart.c"
    "${CMAKE_CURRENT_LIST_DIR}/miot_lifecycle.c"
    "${CMAKE_CURRENT_LIST_DIR}/storage_map.c"
    "${CMAKE_CURRENT_LIST_DIR}/wifi_broker.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/matter_factory.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/base64_text.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/factory_record.c"
    "${CMAKE_CURRENT_LIST_DIR}/factory_entropy.c"
    "${CMAKE_CURRENT_LIST_DIR}/onboarding_payload.c"
    "${CMAKE_CURRENT_LIST_DIR}/attestation_common_data.c"
    "${CMAKE_CURRENT_LIST_DIR}/boot_health_core.c"
)

# The production network owns the station, enrollment and authenticated LAN.
# An isolated RVC J1 build uses the same transaction core in RAM.
set(PLATFORM_NETWORK_SRCS
    "${CMAKE_CURRENT_LIST_DIR}/wifi_broker_nvs.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/xiaomi_enrollment.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/xiaomi_policy.c"
    "${CMAKE_CURRENT_LIST_DIR}/miio_wire.c"
    "${CMAKE_CURRENT_LIST_DIR}/miio_lan.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/wifi_broker_platform.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/stock_records.c"
    "${CMAKE_CURRENT_LIST_DIR}/xiaomi_identity.c"
    "${CMAKE_CURRENT_LIST_DIR}/xiaomi_factory.c"
    "${CMAKE_CURRENT_LIST_DIR}/matter_storage_guard.c"
    "${CMAKE_CURRENT_LIST_DIR}/matter_store_rule.c"
    "${CMAKE_CURRENT_LIST_DIR}/nothrow_new.cpp"
)
