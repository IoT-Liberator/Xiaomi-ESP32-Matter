*** Settings ***
Documentation     ESP32 firmware in esp-emu and the matching controller firmware in Renode.
Resource          ${RENODEKEYWORDS}
Library           ${CURDIR}/PurifierPair.py
Test Teardown     Run Keywords    Stop Esp Emu    AND    Test Teardown

*** Test Cases ***
Both Firmware Images Exchange MIIO
    Start Pair    ${PROFILE}    ${ESP_BUILD}    ${MCU_ELF}
    Verify Pair
