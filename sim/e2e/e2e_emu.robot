*** Settings ***
Documentation     The real ESP32 image, running in Espressif's esp-emu, joined to the simulated MCU: the unit's two
...               processors with their own firmware and no host stand-in for either side of the UART. The MCU's
...               bootloader and stock application are STAND-INS (sim/standin); the ESP32's identity and network are
...               synthetic (sim/e2e/emu/identity.py), with a loopback MIIO forward. sim/e2e/run-emu.sh builds
...               everything this suite needs; sim/e2e/README.md says what it shows and what
...               it does not.
Resource          ${RENODEKEYWORDS}
Library           ${CURDIR}/E2eEmu.py
Test Tags         e2e-emu
Test Setup        Prepare Unit
Test Teardown     Run Keywords    Stop Esp Emu    AND    Test Teardown

*** Variables ***
${MODELS}         %{MCU_ROOT}/sim/renode/models
${PLATFORM}       %{MCU_ROOT}/sim/renode/platforms/ac-m6-b01-e2e.repl
# Set by sim/e2e/run-emu.sh.
${STANDIN_DIR}    %{MCU_ROOT}/sim/standin/target/thumbv7em-none-eabihf/release
${APP_SLOT}       %{MCU_ROOT}/mcu/target/pack/app-3h-sim.signed.slot.bin
${APP_UNSIGNED}   ${EMPTY}
${ESP_EMU}        ${EMPTY}
${FLASH}          ${EMPTY}
${EFUSE}          ${EMPTY}
${ELF}            ${EMPTY}
${LOG_DIR}        ${OUTPUT DIR}
${DOWNLOAD}       ${FALSE}
&{INSTALL_STOCK}  image=stock
&{INSTALL_APP}    image=app
${FLAG}           0x08008000
${APP_VECTORS}    0x0800C200

*** Keywords ***
Prepare Unit
    ${model_dir}=    Monitor Path    ${MODELS}
    ${platform_file}=    Monitor Path    ${PLATFORM}
    FOR    ${model}    IN    FanModel    PmsModel    Sht3xModel    Ee24Model    TouchModel    CompareZeroFix    Ssd1327Model    FlashEraseFix    WriteTrap
        Execute Command    include @${model_dir}/${model}.cs
    END
    Execute Command    mach create
    Execute Command    machine LoadPlatformDescription @${platform_file}
    Execute Command    emulation SetAdvanceImmediately true
    Execute Command    logLevel 3 sysbus.flash_controller
    ${stock_slot}=    Prepare Images    ${STANDIN_DIR}    ${APP_SLOT}
    Connect Mcu Uart
    Set Test Variable    ${STOCK_SLOT}    ${stock_slot}
    Start Esp Emu    ${ESP_EMU}    ${FLASH}    ${EFUSE}    ${ELF}    ${LOG_DIR}/esp-emu-${TEST NAME}.log    download=${DOWNLOAD}

Prepare Unit With Download
    [Documentation]    Downloads use the host's loopback via the emulated gateway. DNS points at loopback.
    Set Test Variable    ${DOWNLOAD}    ${TRUE}
    Prepare Unit

Power On With
    [Documentation]    A unit whose primary slot holds `image` (`stock`: the stand-in stock application; `app`: this
    ...    project's firmware), started from its reset vector.
    [Arguments]    ${image}
    Load Mcu Flash    ${image}
    Execute Command    sysbus.cpu Reset

Store Stock Backup
    [Documentation]    A controller on the LAN stores the backup of the MCU's stock firmware (here the stand-in slot).
    ${url}    ${sha}=    Serve    ${STOCK_SLOT}    stock.slot.bin
    &{request}=    Create Dictionary    mcu_url=${url}    file_sha256=${sha}    mcu_kind=stock    install=${0}
    Miio Call    miIO.ota    ${request}
    Miio Ota Job Should Finish

Store This Firmware
    [Arguments]    ${install}=${0}    ${slot}=${APP_SLOT}
    ${url}    ${sha}=    Serve    ${slot}    app.slot.bin
    &{request}=    Create Dictionary    mcu_url=${url}    file_sha256=${sha}    mcu_kind=app    install=${install}
    Miio Call    miIO.ota    ${request}
    [Return]    ${request}

Stock Application Should Be Running
    Mark
    Run Until    polls >= 3 and word(0xE000ED08) == ${APP_VECTORS}    60000
    Slot Should Hold    primary    stock
    State Should Be    byte(${FLAG}) == 0

This Firmware Should Be Running
    [Documentation]    This project's firmware: its vector table is the slot's and it polls the ESP32, which answers.
    Mark
    Run Until    polls >= 3 and heard    60000
    Slot Should Hold    primary    app
    State Should Be    byte(${FLAG}) == 0


*** Test Cases ***
The Image Boots And Both Processors Talk Over The UART
    [Documentation]    The first checkpoint of the whole arrangement: the ESP32 image starts from its own bootloader, its
    ...    MIIO LAN answers through the one UDP forward, and the MCU, started from the stock stand-in, is polled
    ...    over the UART by the ESP32's firmware, not by a stand-in.
    Power On With    stock
    Stock Application Should Be Running
    # The ESP32's own firmware answers the MCU's poll: bytes came back over UART1.
    State Should Be    b'down' in heard
    ${info}=    Miio Call    miIO.info
    Should Be Equal    ${info}[model]    zhimi.airpurifier.mb3
    Check Emulated Network

Upgrade From The Stock Application To This Firmware
    [Tags]    download
    [Setup]    Prepare Unit With Download
    [Documentation]    U1 with the real ESP32 image: a controller on the LAN stores the stock application's backup, then
    ...    hands the unit this project's MCU image (`miIO.ota` with `mcu_url`); the firmware downloads and verifies it,
    ...    answers the stock application's poll with the offer, and the stock bootloader takes the image.
    Power On With    stock
    Stock Application Should Be Running
    ${stock_url}    ${stock_sha}=    Serve    ${STOCK_SLOT}    stock.slot.bin
    ${app_url}    ${app_sha}=    Serve    ${APP_SLOT}    app.slot.bin
    &{backup}=    Create Dictionary    mcu_url=${stock_url}    file_sha256=${stock_sha}    mcu_kind=stock    install=${0}
    Miio Call    miIO.ota    ${backup}
    Miio Ota Job Should Finish
    &{offer}=    Create Dictionary    mcu_url=${app_url}    file_sha256=${app_sha}    mcu_kind=app    install=${1}
    Miio Call    miIO.ota    ${offer}
    Mcu Update Should Be Confirmed
    Slot Should Hold    primary    app
    Check Emulated Network

Downgrade From This Firmware To The Stock Application
    [Documentation]    The way back, the stock way too: the stored backup is offered, the firmware stops the fan and
    ...    resets into the bootloader, which takes the stock image. A firmware that answers and reports no image is
    ...    "seen, not confirmed" (`boot` 3).
    [Setup]    Prepare Unit With Download
    Power On With    app
    This Firmware Should Be Running
    Store Stock Backup
    Miio Call    mcu.install    ${INSTALL_STOCK}
    Mcu Update Should Be Confirmed    boot=3
    Stock Application Should Be Running
    Slot Should Hold    primary    stock
    Slot Should Hold    staging    stock
    Bootloader Sectors Should Be Untouched
    Check Emulated Network

Round Trip Without A Power Cycle
    [Documentation]    Both directions on one unit, one after the other.
    [Setup]    Prepare Unit With Download
    Power On With    stock
    Stock Application Should Be Running
    Store Stock Backup
    Store This Firmware    install=${1}
    Mcu Update Should Be Confirmed
    Miio Call    mcu.install    ${INSTALL_STOCK}
    Mcu Update Should Be Confirmed    boot=3
    Stock Application Should Be Running
    Miio Call    mcu.install    ${INSTALL_APP}
    Mcu Update Should Be Confirmed
    Slot Should Hold    primary    app
    Bootloader Sectors Should Be Untouched
    Check Emulated Network

An Image Signed With Another Key Is Refused Before Anything Is Erased
    [Documentation]    docs/MCU_UPDATE.md, "Who made the image": the ESP32 image trusts one key. An image signed with
    ...    another is not stored (`result` 13); the MCU is sent nothing but the answers to its polls, its bootloader
    ...    opens no session and nothing on it is erased or written.
    [Setup]    Prepare Unit With Download
    Power On With    stock
    Stock Application Should Be Running
    Store Stock Backup
    ${other}=    Image Signed With Another Key    ${APP_UNSIGNED}
    Mark
    Store This Firmware    install=${1}    slot=${other}
    Mcu Job Should End With    13
    Run Until    polls >= 5    5000
    State Should Be    b'result' not in sent and byte(${FLAG}) == 0
    Stock Application Should Be Running
    Slot Should Hold    primary    stock
    Bootloader Sectors Should Be Untouched
    Check Emulated Network

MCU Power Cut During The Transfer Keeps The Old Firmware And A Repeat Succeeds
    [Documentation]    docs/MCU_UPDATE.md, "MCU loses power during the transfer": the sender runs out of retries
    ...    (`result` 11), the bootloader's window reopens because the flag is still set, closes, and the old
    ...    firmware starts. A repeat of the offer then goes through.
    [Setup]    Prepare Unit With Download
    Power On With    app
    This Firmware Should Be Running
    Store Stock Backup
    Mark
    Miio Call    mcu.install    ${INSTALL_STOCK}
    # About a third of the stock stand-in's image (4,900 bytes) has gone over the UART.
    Run Until    len(heard) > 1700    120000
    Mcu Loses Power
    State Should Be    byte(${FLAG}) == 0xFF
    Mcu Job Should End With    11
    Run Until    byte(${FLAG}) == 0    60000
    This Firmware Should Be Running
    State Should Be    not slot('staging', 'stock')
    # docs/MIIO_LAN.md, result 8: a transfer cut short less than 90 s ago is not repeated before they have passed.
    Run Ms    90000
    Miio Call    mcu.install    ${INSTALL_STOCK}
    Mcu Update Should Be Confirmed    boot=3
    Stock Application Should Be Running
    Bootloader Sectors Should Be Untouched
    Check Emulated Network

ESP32 Restart During The Transfer Keeps The Old Firmware And A Repeat Succeeds
    [Documentation]    docs/MCU_UPDATE.md, "Transfer breaks off": the receiver gives up after 32 waits, goes back to
    ...    polling, its window closes and the old firmware starts. The restarted ESP32 still has the stored image.
    [Setup]    Prepare Unit With Download
    Power On With    stock
    Stock Application Should Be Running
    Store Stock Backup
    Store This Firmware
    Miio Ota Job Should Finish
    Mark
    Miio Call    mcu.install    ${INSTALL_APP}
    Run Until    len(heard) > 40000    300000
    Esp32 Restarts
    Mark
    Run Until    sent.count(b'\x18') >= 3    60000
    Run Until    byte(${FLAG}) == 0    60000
    Stock Application Should Be Running
    State Should Be    not slot('staging', 'app')
    # The unit is back (its MIIO LAN answers) and the image it stored is still there.
    Miio Call    mcu.install    ${INSTALL_APP}
    Mcu Update Should Be Confirmed
    Slot Should Hold    primary    app
    Bootloader Sectors Should Be Untouched
    Check Emulated Network
