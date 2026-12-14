*** Settings ***
Documentation     The ESP32 simulator image in esp-emu and the matching controller ELF in Renode.
Resource          ${RENODEKEYWORDS}
Library           ${CURDIR}/PurifierPair.py
Test Teardown     Run Keywords    Stop Esp Emu    AND    Test Teardown

*** Test Cases ***
Both Firmware Images Exchange MIIO
    Start Pair    ${PROFILE}    ${ESP_BUILD}    ${MCU_ELF}
    Verify Pair
