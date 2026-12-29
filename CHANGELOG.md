# Changelog

## 0.9.4 (unreleased)

- Align the unified purifier, MJSTG1 FULL and the XDUMPER companion on 0.9.4 (9004). The automatic purifier controller update targets MCU 0.9.4.
- For experimental 9004 installations with separate selectors, use [authenticated LAN reinstallation](docs/OTA.md#reinstalling-an-experimental-094-build) and rediscover the Matter endpoints.

- Keep [battery and ICD reporting intervals](docs/BINDING_SOURCES.md#event-driven-acquisition) when an endpoint rename overlaps a sensor confirmation. A newer report takes priority for the same metadata field.
- Report 100% for [MCU installation](docs/MCU_UPDATE.md#after-the-transfer) when the bootloader acknowledges EOT. Boot confirmation remains separate.
- Move [Operating Profiles](docs/OPERATING_PROFILES.md) to EP1. Review [9003 and 9004 paths](docs/MATTER_ENDPOINTS.md) before upgrading.
- [Cooperative Auto](docs/COOPERATIVE_AUTO.md) accepts six measurement channels from up to eight bound endpoints across authorized fabrics. A v1 companion owns the fan loop and OLED presentations. The previous external Favorite controller is gone.
- Publish local climate and particulate measurements on Air Quality Sensor endpoint 2. Electrical measurements move to 3. Check [changed paths and profile defaults](docs/COOPERATIVE_AUTO.md#development-firmware-changes) before upgrading development units.
- Store AutoCurve profiles as binary records. Text profiles are ignored. Use the existing Mijia DER root and share CHIP's Base64 encoder between factory setup and Xiaomi OTS.

- Bring the controller firmware that belongs with the application. A purifier with the original or an older controller firmware fetches the signed file from `ota.iot-liberator.org` and installs it. An image that the owner installed over the LAN stays.
- Wait for the original controller firmware of the Smartmi, which restarts only two seconds after it has taken the offer of an update.
- Take the image for all five purifiers over an image for one model. `tools/rename-image.py` makes the file for that step.
- Register PM1 and PM10 in Matter only when the particle sensor of the unit supplies them. A 3H with an H43 sensor has neither. With an H42 or H44 sensor the unit restarts once and then has both.
- Publish the particle sensor (serial, kind and fan), the MCU version, the target RPM, the filter days and the ionizer setting in the vendor cluster, attributes 44 to 50.
- AutoCurve on every purifier uses the 60 s PM2.5 average. The profiles act when the controller publishes the curve capability.
- Build one image for all five purifiers, `airpurifier_matter`, in place of one for each model. It finds its model at the start, see [One image for five purifiers](docs/UNIFIED_IMAGE.md).
- Pass on the filter reset (action `4:1`) of the 4 and 4 Pro, and the used filter hours, statistics and filter tag of the Elite and Smartmi. Read the filter life of these two periodically, for controllers that supply it.
- Update the controller of the 4 and Smartmi over the LAN, as on the 4 Pro. It has not run on a real unit of these three. A file for another model is refused, also between 4 and 4 Pro, whose files are alike in length and checks.
- Stop a build whose image does not hold the public keys it was built with. A build folder used before with another key could keep that key in the image.
- Update the controller of the Elite over the LAN. Its application takes the file and survives a transfer that breaks. It has not run on a real unit.
- Accept a factory reset at the panel right after a pairing request. It was refused for 30 seconds, while the controller had already restored its own defaults.
- Take the Xiaomi account from the original settings whenever the purifier has none, whatever LAN token it has. A return from the original firmware no longer leaves it offline in Xiaomi Home.
- Delete the account from the original settings too when it is removed in Xiaomi Home or by a factory reset.

## 0.9.3 (development only)

- Update the 4 Pro controller over the LAN with the methods of the 3H. The original bootloader overwrites the application in place, so the update is recorded and taken up again after a restart or a power cut. The image needs the project's signature, made with `sign-mcu-image.py sign --product vb4`.
- Elite, 4 and Smartmi answer the MCU update methods with a clear error. Their way into the bootloader is not known or not implemented.
- Install the running version again over the LAN with `"same_version": true` in `miIO.ota`. Older versions stay refused.
- Bind the appliance to a Xiaomi account over the LAN with `cloud.set_account`. Wi-Fi, LAN token and Matter fabrics stay.
- Read the filter tag, the reset cause, the country, the PM2.5 band and the countdown of the 4 and 4 Pro over MIoT, and the room areas of the 4 Pro.
- Start on a partition table without an MD5 entry, as found on a 4 Pro, in the Elite, 4, 4 Pro and Smartmi applications. The 0.9.2 images of these four models restart without end on such a unit and never return to the original firmware.
- Accept a saved station whose PMF capability is off, as the original 4 Pro firmware stores it. ESP-IDF always turns it on, and the readback check refused the Matter start.
- Complete the startup of the original Elite, 4 and 4 Pro controller firmware, which waits for `ok` on `set_mcu_auto_ota on`.
- Read the filter life and used hours of the 4 and 4 Pro periodically, accept their fault codes 3 and 4, and pass on the filter days `4:4`.

## 0.9.2

- All six ESP32 applications expose a timed Matter administrator command for local miIO access on an existing fabric. It returns the existing device token or saves one on first use. Repeated calls and reboots preserve it. See [access and persistence](docs/MIIO_LAN_TOKEN_MATTER.md).
- Retain the MJSTG1 setup recovery path if first provisioning is interrupted before a client confirms independent LAN access. Saved Xiaomi tokens keep their existing behavior.
- Package the matching signed one-boot XDUMPER companion. The 3H controller and the four Renode images stay on STM32 Embassy 0.9.1.
- Document [Matter features and missing mappings](docs/MATTER_FEATURES.md) by appliance. Separate current ESP32 behavior from MCU internals, simulator coverage and earlier hardware results.

## 0.9.1

- Build Xiaomi CRC and Matter OTA packages from each signed ESP32 application.
- Add distinct candidates for Elite, 4, 4 Pro and Smartmi and exercise the paired controllers in simulation. Physical MCU updates on these boards remain unsupported.
- Support an explicit, authenticated LAN backup request for the signed XDUMPER companion. It exports the complete post-restoration SPI flash and readable eFuse registers, then returns to Matter.
- Allow an authenticated owner update to overwrite the inactive Xiaomi slot without `replace_stock`. Signature, identity, version and trial-boot checks remain in force.

## 0.9.0

- Add emulator profiles for Elite, 4, 4 Pro and Smartmi. Each selects its own product identity, accepted MIoT properties, modes and fan limits. The MCU updater and 3H AutoCurve remain specific to the 3H.
- Exercise discovery and UART exchanges in esp-emu, with a Python peer and the matching [STM32 0.9.0](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/releases/tag/v0.9.0) controller in Renode.
- Publish separate signed ESP32 applications and Matter OTA packages for the 3H and MJSTG1 FULL. The four simulator builds have no hardware release.

### Included since 0.8.1

- Share the ESP32 platform across Mi Air Purifier 3H and Mi Robot Vacuum-Mop Essential while building separate application images.
- Add the MJSTG1 Matter vacuum profile, Xiaomi Home hotspot setup, signed ESP32 updates, task watchdog diagnostics and a simulated Amicro peer.
- Advertise product names on BLE and DNS-SD. The 3H name includes a discriminator suffix.
- Run the 3H integration tests against the pinned [Xiaomi STM32 Embassy](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy) revision. The STM32 project contains the controller, stand-in and Renode suites.

### Earlier changes

- Lost UART bytes while a request waited for the MCU's answer latched the MIIO link until an MCU reset was confirmed, and the latch was kept in NVS across restarts and power cycles: Xiaomi's clients got "UART busy or awaiting recovery" and Matter stopped updating. Units lose a burst of bytes every few hours, so a unit stopped within a day. The request now stays pending and expires like an unanswered one (a read is abandoned, a write is quarantined and read again); the link only waits for the core to be read again. Version 0.8.1 (8001). Host-tested.

- The MCU is told how far an update is (`docs/UPDATE_PROGRESS.md`): `down MIIO_net_change updating <step>`, over MIIO only. An update this image writes (LAN or Matter) shows 0..49 for the application bytes written to the slot and 50 once the image is written, verified and selected, before the restart. A start after an update (an image on trial) shows 51 as soon as its UART runs, then the base MAC's eFuse check (52 for `ESP_ERR_INVALID_CRC`, shown for up to 1.5 s before the start goes on unchanged and never followed by 100), the Matter start, the Wi-Fi start, the join and its result, and 100 only when boot health confirms the image; every start of a trial image begins again at 51, and a normal start shows no update. The stock firmware's own update still shows `updating` alone; the first number on that path is this image's 51. Host-tested on the model unit (stock to ours, a normal start, an update with no network, a first installation with no network, a MAC CRC error, kept), the Matter driver, the MIIO wire and the map.

- The MCU showed nothing while the ESP32 took an update: the stock module sends the network state `updating` and the stock MCU draws its "Updating" screen, seen on a stock unit taking this project's image; this firmware never sent it (`docs/MIOT_PROTOCOL.md`). An update of the ESP32 (Matter or LAN) or of the MCU now shows `updating` over MIIO, and `Updating` over mlink, from the moment it takes the maintenance lease; the state the network reports meanwhile is kept and sent again if the update ends without a restart. And a start reported its network state to the MCU only when it changed from the initial `unprov`: a stock unit that took this project's image without joining a network stayed on the stock module's "Updating" screen. The MCU's first poll after a start now gets the state, whatever it is. Host-tested over both links.

- An image on trial on a unit with no network configured restarted every minute and went back to the other slot after three starts (`docs/BOOT_HEALTH.md`, `docs/DECISIONS.md` 2026-12-08): it gave the owner minutes to set the unit up, and set-up is refused during a trial. A factory reset on a trial image left a unit that could not be added. With no network configured, an update of this firmware is now confirmed as soon as it works; the 300 s reachability check stays for units with a network. A first installation over the stock firmware with no network keeps the earlier rule and goes back to the stock firmware after three starts of 60 s: as first written, the change applied to it too, and an installation whose import of the stock settings found nothing would have kept an image nobody could reach or commission. Host-tested: the rule for every combination, the first installation with every fault, and an update with no network.

- The unit asked for its DHCP lease without a host name of its own, so routers listed it under the SDK's default, `espressif`. It now gives the stock firmware's, the model with dots as dashes, `_mibt` and the last two bytes of the station address (`zhimi-airpurifier-mb3_mibt314D`), set when the station starts. Host-tested; seen on a development board. The 3H image with the vendor's Bluetooth LE side has 1,131 bytes left before the slot limit.

- A phone could not add the unit over the vendor's Bluetooth LE side (`docs/XIAOMI_BLE.md`), for two reasons found with the phone application on a development board. The vendor's advertisement was started before the MCU gave its product number, failed, and the vendor side stayed off until the next start: the order of the start decided whether the unit was ever found. Nothing is offered now until the number is there, and the offer begins within a second of it. And the application does not send the registration's confirmation: it goes on to the Wi-Fi set-up under the new token. Its first frame, the start with the account, read well under that token now completes the registration and counts as the set-up's start. With both, the board registered, took the set-up and joined the network; the Cloud's login was not tried with a real device key. Host-tested: the coordinator, the registration and the session fail without the fixes.

- A factory reset left a unit that never started Matter again (`docs/SDK_INTEGRATION.md`, "What the driver keeps of a station policy"): the state the reset leaves has a listen interval of 0, the Wi-Fi driver reads it back as its default, 3, and the broker's readback refused the difference at every start ("Connectivity Manager initialization failed"), so neither Matter's commissioning nor the vendor's Bluetooth LE side came up. The readback now accepts the driver's default. Found on a development board with a stock MCU's `restore`; the host fixture now changes the listen interval as the driver does, and the stock-boot and factory-reset tests fail without the fix.

- A panic restarts the unit silently (`docs/DECISIONS.md`, 2026-12-08): no register dump or backtrace on UART0. The 3H image with the vendor's Bluetooth LE side (`CONFIG_XIAOMI_BLE`, built by CI) had gone 228 bytes past its slot with the fixes of the review of `beb7f86`; with this and a shared CRC-32C loop it has 1,791 bytes left, and the 3H image 9,987 (`docs/SIZE_BUDGET.md`, "Silent panic").

- A blob of the NVS could be lost when power went at one instant of its replacement (`docs/STORAGE_MAP.md`, "A blob replacement and power loss"), the fabric index and the counters written at every start among them: the pinned ESP-IDF (v6.0.3) took the new version's last data chunk for a duplicate of the old one at the next start and erased the old data. The firmware now compiles ESP-IDF's `nvs_page.cpp` with the chunk number passed to that lookup, generated at build time from the SDK's own file (`tools/nvs_page_fix.cmake`), and the host check requires that no instant of a replacement loses the value; a separate characterization over ESP-IDF's own page still requires the defect there, so that an ESP-IDF update is noticed.

- An MCU install was reported done when the bootloader acknowledged the end of the transfer, before anything showed what the MCU then started (`docs/MCU_UPDATE.md`, "After the transfer"). The unit now watches the MCU for up to 60 s after the transfer and reports it as `boot` in `mcu.get_update`: this project's firmware is confirmed only in a new mlink session with the version and the running image CRC of the image sent and its status received; the way back shows the stock firmware answering on MIIO, and an mlink session after it as a mismatch. `result` 0 now says only that the transfer ended. Host-tested with a model of the MCU's restart. With the four other fixes of this review, the 3H image with mlink grew by 2,700 bytes and has 8,059 bytes of raw growth left before the slot limit.

- The way back to the stock MCU firmware compared the EEPROM's CRC alone with the backup's (`docs/MCU_UPDATE.md`). With the MCU reporting its EEPROM as it is now, any counter this project's firmware keeps as the stock firmware does (filter use, use time, statistics) would have refused the way back. A CRC other than the backup's is now read out over `Nv` `Read` and compared word by word: a difference only in the words the stock firmware's own setters write, each in its range, lets the way back go on; any other difference, a refused read or an EEPROM that changed while it was read refuses it, as before. Nothing is written back. Host-tested against a model of the MCU's `Nv`.

- The panel's pairing and factory reset gestures did nothing on an mlink unit (`docs/rust-rewrite/MLINK.md`, §4.4): the ESP32 acknowledged `Event::LocalRequest` and dropped it, and never sent `ShowQr` or `HideQr`, so the panel had no pairing code to draw. An `OpenCommissioning` now opens the commissioning window through the same lifecycle path as the MIIO and Matter commands, `FactoryReset` runs the Matter factory reset, and the frame is refused with the reason the panel shows (`NotReady`, `Denied` with no controller slot left, `Busy` within the lifecycle limit, `Unsupported`) instead of acknowledged first. While the window is open the ESP32 sends the QR payload and manual code with the remaining time, again to a restarted MCU, and hides them when the window closes. Host-tested: the window, the reset and the QR reach the model's command queue.

- `miiocli` could not drive the unit twice in a row (`docs/MIIO_LAN.md`, "Wire and RPC scope"). The LAN refused a request id seen in the last 120 s with "Repeated request id", and python-miio, which counts its ids from 1 in every process, got that error from its second command on; and the unit answered one hello a second per peer, so a command started in the same second as the previous one found no unit. A repetition is now the same datagram only, an older one that only reads is answered again, and every hello is answered within the global budget of eight a second. Found with python-miio 0.5.12 against a development board running the image with the stock unit's token.

- The Auto curve endpoints were left out at every start (`docs/AUTO_CURVE.md`, "Safe mode"): the On/Off cluster of the two switches (EP8, EP9) lacked the On and Toggle commands, because the legacy data model of the pinned esp-matter creates Off only. The check after the start then failed, and the unit restarted into safe mode, which holds until the power goes. The switches now add both commands. Found and checked on a development board running the image: the check passes and endpoints 6 to 12 stay.

- A restart at every start on a unit taken over from the stock firmware (`docs/SDK_INTEGRATION.md`, "The stock firmware's Wi-Fi mode"): the stock firmware leaves the Wi-Fi driver in soft-AP mode, the SDK adds the station, and this image, built without a soft-AP, could not start the radio in that mode; the Wi-Fi broker restarted the unit each time, and boot health gave it back to the stock firmware after three starts. The broker now sets the station mode at its start, in RAM only. Found on a development board running the image on a copy of a stock unit's flash, where the migration of the stock settings then ran to the end: network joined, enrollment imported, Matter commissionable.

- Two start failures on a unit taken over from the stock firmware, found by starting the image in an emulator on a flash copy of a stock unit (`docs/SDK_INTEGRATION.md`, "What ESP-IDF 6 changed for this firmware"). ESP-IDF 6 renumbered the SAE PWE methods, and the Wi-Fi broker cast them: the station's default ("both", now 3) was refused, and with it the first start. The values are now mapped both ways. And the driver stores an "open" authentication floor with a password as WPA2-PSK (a mixed floor as its stronger half, an RSSI floor of 0 or more as -127), which failed the broker's readback for any network with a password, the stock unit's imported one included; the readback now accepts what the driver keeps. Either failure stopped the Matter stack, and boot health gave the unit back to the stock firmware after three starts. The 3H image with `CONFIG_XIAOMI_BLE` has 2,491 bytes left before the slot limit.

- Migration of the stock settings (`docs/STORAGE_MAP.md`, "What `minvs` holds", issue #24): at the first start without a journal or a provisioned enrollment record, the firmware reads the stock firmware's `minvs` (read-only, `storage_map_stock_records_read()`), checks each record's CRC, and takes the LAN token, account, region, offset from UTC, Bluetooth registration and network of a `zhimi.airpurifier.mb3`. It writes the enrollment record from the chip's eFuse identity, then the journal, so LAN and, for a bound unit in a served region, the Cloud start with the stock token. Host-tested on synthetic records only. The 3H image with `CONFIG_XIAOMI_BLE` has 2,691 bytes left before the slot limit.

- Event uploads as the stock firmware sends them (`docs/XIAOMI_CLOUD.md`, "Reports and events", issue #21): `event_occured` carries `retry`, `timestamp` and `tick` beside `params`, and an occurrence is sent again until it is acknowledged or 30 min old (before: 3 attempts within 60 s). The stock client's host list and back-off are recorded, not copied. Host-tested only.

- Binding methods (`docs/XIAOMI_CLOUD.md`, "Unbinding", issue #18): `miIO.bind_stat` and `user.bind_key` answer `["ok"]`; `miIO.reboot` restarts the unit 4 s after its answer; `miIO.restore` from the Cloud forgets the Xiaomi account, the Cloud switch, the offset from UTC and the Bluetooth registration, keeps the network, the region and the LAN token, and restarts the unit (from the LAN it is refused, as on the stock unit). Host-tested only.

- The stock firmware, further documented (issues #20, #22, #24, #25): it draws a new LAN token when an unconfigured unit is given a network (`docs/MIIO_LAN.md`, "The token across provisioning and reset", which now sets this firmware's token at the factory reset beside it); its remote UDP path is never switched on, and this firmware will have none (`docs/XIAOMI_CLOUD.md`, "Remote UDP (OTU)", `docs/DECISIONS.md`); the record format and the names of `minvs`, with the enrollment field each maps to (`docs/STORAGE_MAP.md`); its MCU update offer, a 6 s wait for `result "ready"` and its two errors (`docs/MCU_UPDATE.md`, "The stock firmware's offer").

- The stock firmware's MCU sender (`docs/MCU_UPDATE.md`, "The stock firmware's sender", issue #25): its block size, waits, repeats, cancel rule, padding and end of transmission, beside this firmware's. The sender is not changed.

- Regions (`docs/XIAOMI_CLOUD.md`, "Regions", issue #23): the region now also comes from the Bluetooth LE set-up, and the stock firmware's rule is recorded (any two characters, no list, the mainland server without one) beside this image's table, which it keeps.

- LAN token and methods (`docs/MIIO_LAN.md`, issues #19 and #20): the token across each transition, stock against this firmware (this one keeps it through restarts, Matter commissioning and the Bluetooth LE set-up, and replaces it on a factory reset), with the test of each; the platform test now checks that the Xiaomi set-up keeps the token. The method inventory lists the stock firmware's own LAN methods with a decision for each.

- Wi-Fi set-up over Bluetooth LE (`docs/XIAOMI_BLE.md`, "Wi-Fi provisioning", issue #17), behind `CONFIG_XIAOMI_BLE`, which stays off: after a registration or a login, the phone's set-up frames (account, network, offset from UTC, region) are collected as on the stock unit and handed to the Wi-Fi broker, which runs them as a Xiaomi transaction (`docs/WIFI_BROKER.md`, "Xiaomi set-up") on a unit with no network and no fabric only. It commits network, account and Bluetooth registration when the station has an address, and rolls back on a refused key, after 35 s without association, or on a cancel. The unit notifies the stock status byte each second. The 3H image leaves out ESP-IDF's table of error names (`CONFIG_ESP_ERR_TO_NAME_LOOKUP=n`, about 7.9 KB) to make room: an error line shows the number only.

- Bluetooth LE registration and login (`docs/XIAOMI_BLE.md`, "Registration and login", issue #16), behind `CONFIG_XIAOMI_BLE`, which stays off: the vendor's FE95 service now has the stock firmware's five characteristics, and registers and logs in a phone application with the stock firmware's legacy scheme (RC4 under keys from the public address and the product number, a 12-byte token). A registration is admitted only while the unit holds none in its enrollment; a login uses the token of the committed enrollment. The advertisement carries the stock values (frame control `30 30`, capability `1d` with the last two bytes of the Wi-Fi address) and the product number the MCU gives with `ble_config set`. The frames that follow a login (#17) are decrypted and refused. Host-tested against a phone written from the protocol's side and built only; nothing ran with a phone.

- One image for the 3H (`docs/DECISIONS.md`, 2026-12-06): the image with MIIO and mlink, the MCU updater and the Auto curve endpoints is the one `tools/build-firmware.sh` builds by default, the one CI publishes as `development-firmware-ephemeral-signing-key` (with the public MCU key it trusts) and the one a release builds, with the public MCU key from the `firmware-release` environment (`MCU_SIGNING_PUBKEY_PEM`). The MIIO-only image is no longer built for the 3H, and the separate bench artifact is gone.

- ESP-IDF v6.0.3 and esp-matter release/v1.6.1 (`docs/SDK_INTEGRATION.md`, "What ESP-IDF 6 changed for this firmware"): the cryptography of the application (MIIO wire, identity, MCU image check, boot health, Xiaomi OTA) uses the PSA API of mbedTLS 4, cJSON comes from the component registry, the group keys per fabric stay at 3, and the unused-clusters patch follows esp-matter's new gates. Both images grew; the mlink image has 6,927 bytes left before the slot limit (`docs/SIZE_BUDGET.md`, "ESP-IDF 6"). Host-tested and built only.

- PM2.5 up to 1000 and its 60 s mean on EP2 (`docs/AUTO_CURVE.md`, "Information"): the mlink image takes PM2.5 up to 1000 ug/m3 from the mlink MCU and the bound sensor (EP2 `MaxMeasuredValue` 1000, classifiers alike); MIIO stays at 600. The PM2.5 cluster of EP2 has Average Measurement, with the MCU's 60 s mean from the CurveState, null when it is missing or older than 25 s. Host-tested only.

- Auto curve and the factory reset (`docs/AUTO_CURVE.md`, "Factory reset"): in the mlink image the ESP32 factory reset first replaces the profile state with the defaults and erases `su_skip`, also in safe mode; when that cannot be written the reset is refused with `Failed` and nothing is erased. Nothing of the state is stored after that on the same boot.

- Auto curve program actions (`docs/AUTO_CURVE.md`, "Program actions"): in the mlink image the power and mode action of a schedule rule goes out, while the MCU offers the curve (S2, S3), as one `SetIfGen` under the generation of the last CurveState, so a panel press in between wins; otherwise power then mode, each tried once. Nothing of it is sent after the rule's minute, and it is never retried. Host-tested only.

- Auto curve FanMode Auto on EP1 (`docs/AUTO_CURVE.md`, "FanMode Auto"): in the mlink image, while the MCU runs the curve (S3), Sleep is published as FanMode Auto, and a write of FanMode Auto keeps Sleep, turns another mode into Auto, or starts a purifier that is off directly in the mode the contexts ask for with one `SetModeIf(start = true)` once that set is confirmed. While another power or mode change is not read back the write is Busy, and while a start is not read back every power or mode change on EP1 is Busy. A mode the contexts switched is never a manual change for the purifier automation. Host-tested only.

- Auto curve attributes on EP1 (`docs/AUTO_CURVE.md`, "EP1 attributes"): in the mlink image the vendor cluster of EP1 has `CurveDesired`, `CurveApplied`, `CurvePending` and `CurveError` (36 to 39), computed from the link, and the four context rules `ContextRule0` to `3` (40 to 43), written with Manage, validated and stored with the profile state. Absent in safe mode. The rules run at each new local minute (both switches in one commit, so a rule can switch Auto and Sleep) and are recovered once at boot when the time is known (the last occurrence of the last 7 days that is newer than the switch's mark, never a switch of the mode). Not run with a controller.

- Auto curve profiles on the mlink link (`docs/AUTO_CURVE.md`, "On the link"): the mlink image offers mlink 0.4 with the `AUTO_CURVE` capability. With an MCU that offers it too, both curve sets are loaded at every session once endpoints 6 to 12 have started, edits of the profiles and of the Away and Night switches send new revisions, and a Matter change of Away or Night switches the MCU between Auto and Sleep (`SetModeIf`), unless a user intent came first. Typed 0.4 commands in `mlink_model`, the glue `main/autocurve_link.c`, and a host test against a bare MCU link. Host-tested only.

- Display brightness over mlink (`main/mcu_link_mlink.c`, `main/mlink_model.c`): Matter DisplayBrightness and MIoT 6:1 count 0 bright and 2 off, mlink counts 0 off and 2 bright. The value went to and came from the MCU unchanged, so "bright" turned the display off. It is now inverted both ways (commands from Matter and MIoT, and the status read back); a reported value above 2 is not shown. The MIIO path was already right. Host-tested only.

- Auto curve profiles, first slice (`docs/AUTO_CURVE.md`): the persistent state of the ESP32 side
  in the mlink image. Two records in the namespace `autocurve`, written in turn with a generation
  that orders them across its wrap, so a power cut leaves the old or the new state whole; a write
  without space is refused, any other NVS error degrades the store until the next boot. Revisions
  of the two curve sets, time marks of the Away and Night switches, the context rules
  (attributes 40-43, validator and same-minute order), the recovery at boot over the last 7 days
  and the StartUpOnOff policies, as pure functions with host tests. The loading of the two curve
  sets onto the MCU and the host states with the EP1 attributes 36-39, as pure logic with a port
  to send through, the switching between Auto and Sleep from the contexts, and FanMode Auto with
  the start from off. Nothing uses them yet.
- Auto curve profiles, Matter endpoints 6 to 12 in the mlink image: five Mode Select selectors
  (home, night and away profile, Custom gamma and offset) with Manage checked by the application,
  and the Away and Night switches as On/Off Plug-in Units with Scenes and Groups, stored on every
  change, with StartUpOnOff applied once per boot and skipped once after an OTA. The mlink build
  turns Scenes Management on and allows 13 endpoints (48 groups per fabric in esp-matter's
  store, two worst-case fabrics admitted instead of four). To fit the stock slot the mlink image
  prints no log line of connectedhomeip (owner's decision, `docs/DECISIONS.md`); the build
  checks, the storage figures and the reserve's configuration check follow the image.
- Auto curve profiles, safe mode of endpoints 6 to 12 (`docs/AUTO_CURVE.md`, "Safe mode"): a
  start of the group that fails, does not come back within 60 s, or shows a client anything but
  the composition derived from the pinned data model restarts the unit with the group left out
  until the power goes; the base node is unchanged. `tools/sdk-patches/start-result.patch` lets
  the application read whether the server and every endpoint started. Built by CI only; not run
  on a unit.

- Reading the LAN token through Matter (`docs/LIFECYCLE_RECOVERY.md`, `docs/SECURITY_NOTES.md`): vendor commands ArmLanToken (5) and ReadLanToken (6) of cluster `0xFFF20000` give the current 16-byte LAN token, in LanTokenResponse (7), to a CASE session with Administer privilege that armed within 30 seconds, as a timed invoke; one arm, one answer. The token is never logged. This is how an owner learns the token a factory reset drew. The arm rule, shared with the factory-reset command, is a pure function with a host test (`main/admin_arm.c`). Not run with a controller.

- Factory reset from the purifier's buttons (`docs/LIFECYCLE_RECOVERY.md`, `docs/DECISIONS.md`): the MIIO `restore` line a stock MCU sends for both two-button gestures (five and fifteen seconds) is now a factory reset of this firmware, no longer a commissioning window. It is the same reset as the authenticated vendor command: Matter fabrics and configuration, Wi-Fi, schedules and air policy are erased. Both now also clear what the owner bound in the Wi-Fi journal (Xiaomi account id, Cloud switch, BLE registration, time offset); the LAN token is replaced by 16 bytes from the hardware RNG, written to the Xiaomi enrollment record (read back, account id and Cloud switch removed) and then to the journal, so the old token is refused and cannot be re-imported; the factory record (Matter code), DID, MAC, region, calibration and the boot health record are kept, and `minvs` is not written. `restore` is admitted like `reboot` (idle link, no update or maintenance, at most one per 30 seconds); neither path resets while a new image is on trial. The mlink path is unchanged. Host-tested only; the gestures have not been captured on a unit.

- Boot health report (`docs/BOOT_HEALTH.md`, `docs/MIIO_LAN.md`, issue #74): `boot` in `miIO.info` says `confirmed` only once the confirmation succeeded (the bootloader told, the record written and read back). An image with nothing missing whose confirmation failed reports `trial-confirming` (or `kept-confirming`), and one confirmed in RTC memory alone, because the record could not be written, reports `trial-confirming` too; before, both read `confirmed`. Host-tested; nothing ran on a unit.

- SNTP (`docs/TIME_SYNC.md`, issue #75): DHCP-provided servers and smooth adjustment follow `APP_SNTP_DHCP4_ENABLE`, `APP_SNTP_DHCP6_ENABLE` and `APP_SNTP_SMOOTH_SYNC` in every path. A switch that was off was read as on, because sdkconfig.h omits it; the fallback servers never ask DHCP. One pure decision function (`time_sync_plan()`) serves both paths, and the host tests also run with the switches off. Host-tested only.

- `docs/DECISIONS.md` records four accepted security properties (issue #76): no Secure Boot and no flash encryption, the MCU's requests for a reboot or a commissioning window over the UART, the device ID in the miIO hello reply, and the stock second-stage bootloader.

- mlink offer (`docs/rust-rewrite/LINK_NEGOTIATION.md` section 2): the ESP32 accepts an MCU's `mlink` offer for any minor of its own major, so one ESP32 image works with MCU firmware on protocol 0.3 and 0.4. The session uses the smaller `Hello` minor, and a message added in a later minor is sent only when that minor and the peer's capability bit allow it (`link_switch_peer_has`). Host-tested.

- MCU image trust (`docs/MCU_UPDATE.md`, `docs/DECISIONS.md`, issues #37 and #38): this project's MCU firmware is offered only when a signature in the reserved bytes of its slot header (ECDSA P-256 over the kind, the version, the length and the image's SHA-256) verifies with the public key built into the ESP32 image; an image signed otherwise ends a download with `result` 13 before anything is stored, and one stored earlier is no longer offered. `tools/sign-mcu-image.py` signs and verifies, CI and the end-to-end simulation use a key drawn for the run, and the simulation shows an image signed with another key refused before the MCU is sent anything. The stock backup keeps the digest it was stored with. Before the way back the ESP32 compares the EEPROM's CRC-32C, read over the read-only mlink `Nv` query, with its backup and refuses the way back over mlink unless they are equal (`result` 14; a difference, no backup or no answer) or the request says `without_backup` (`--eeprom-differs-ok`); nothing writes the EEPROM, and how it would be restored is an open owner decision. A bench draws its own MCU key outside the repository (`sign-mcu-image.py keygen`) and builds the mb3 image with its public half; CI uploads the mb3 image, the only one with the MCU updater, as `bench-firmware-mb3-mlink-ephemeral-keys` (`docs/BUILDING.md`). Only the image with mlink grows; the default image contains none of it. Host-tested and simulated; nothing ran on a unit.

- The other slot counts as the stock firmware only when its image identity matches the one recorded at the first trial start; another project's image is reported as unknown, and `boot.select_other` needs `force` for it. Every restart of the boot health check now logs a warning naming the missing check and the start (n of 3). Host-tested; nothing ran on a unit.

- Fixes from the bench-readiness review. (1) The boot health check rests on power and mode answered by the MCU: a sensor answered with an error no longer makes a working image unhealthy. (2) An otadata selection that fails or does not read back leaves the image on trial, not kept. Updates and commissioning stay held off, and the selection is retried every 300 s and at the next start; the success is logged only after the read-back. (3) An image whose rollback state cannot be marked valid is not confirmed. (4) `boot.select_other` towards stock succeeds only after the cleared record reads back. (5) Before the first use erases a device-record range that is not NVS, its first bytes and CRC-32 are logged. (6) A LAN update is refused while the stock firmware is in the other slot, unless the request carries `replace_stock`. All six are host-tested; nothing ran on a unit.

- Onboarding reset and the other slot (`docs/FACTORY_DATA.md`, `docs/BOOT_HEALTH.md`, `docs/MIIO_LAN.md`, `docs/DECISIONS.md`, issues #39 and #40). `matter.reset_onboarding`, for authenticated LAN callers, takes the current manual code as confirmation. It marks the factory record, closes an open commissioning window and restarts the unit. The next start draws a new passcode, discriminator, salt and unique id inside its entropy bracket and replaces the seal by way of a second key, so that one complete seal is in force at every instant. Fabrics stay: a commissioned unit needs `keep_fabrics`. `boot.select_other` starts the stock firmware or this project's previous image from the other slot, after the same otadata write as the way back. It is refused during a trial, while an update or an MCU job runs, when that slot holds nothing bootable, and when it holds an image of the other kind. Nothing is erased. `tools/matter-onboarding.py` has `--reset`. Host-tested, including a power cut before every write of a renewal and of a selection. Nothing ran on a unit, and whether the stock firmware comes back on the network is not verified.

- End-to-end update simulation, first slice (`docs/rust-rewrite/END_TO_END_SIMULATION.md`, issue #49): the ESP32's own update sources (image store, hand-over, sender), built for the host, drive the Rust MCU firmware in Renode through its update entry and a bootloader to the new image running, in both directions and with a power cut of the MCU in the transfer and in the copy and a restart of the ESP32 in the transfer. The bootloader and the stock application are stand-ins written from this repository's documents (`sim/standin`); the stand-in bootloader passes the test bodies that pin the stock bootloader down and, where the private capture is present, is compared with it byte for byte on the link and operation for operation on the flash. Its own CI job, started only by pushes that touch what it joins. Simulation only: nothing has met a unit.
- Bluetooth LE (`docs/XIAOMI_BLE.md`, `docs/DECISIONS.md`, issues #14 and #15), behind `CONFIG_XIAOMI_BLE`, which is off: one owner of advertising and of the NimBLE host. A coordinator the linker places in front of the NimBLE functions the Matter SDK calls shares the one advertising set between Matter's commissioning advertisement and the vendor's FE95 advertisement by a rule that is a pure function (Matter alone while it has a connection and during its fast phase; 700 ms of every 2,700 ms for the vendor in Matter's slow phase), registers the vendor's service after Matter's, and gives every connection to the stack whose advertisement it answered, so that neither stack's characteristics can be reached over the other's connection. The vendor's authentication is not known: every exchange is refused, and no advertisement is sent until its field values are configured. Without the option an image contains none of it, which the verifier holds; with it, 4,340 bytes of the default image and 4,344 of the image with mlink, and 472 bytes of static DRAM. Host-tested against a stand-in for NimBLE and built by CI; nothing ran on a unit or with a phone.

- Size (`docs/SIZE_BUDGET.md`, `docs/DECISIONS.md`): the implementations of Level Control, Scenes Management and Colour Control, which no endpoint has, are no longer linked: 24,496 bytes of the default image and 24,696 of the image with mlink, and 6,272 bytes of static DRAM in each. esp-matter compiled their coupling into the On/Off, Mode Select and Groups servers whatever its three options said; `tools/sdk-patches/unused-clusters.patch` makes it follow them, applied and hash-checked like the broker patch. The data model is unchanged, and the verifier now holds every image to the product's list of clusters and device types (`tools/matter_clusters.py`). Built by CI only; not tried with a controller.

- Size (`docs/SIZE_BUDGET.md`, `docs/DECISIONS.md`): the three levers the Bluetooth LE size study classes as safe are applied together, after a search for users of what each removes: no directory functions in the VFS (and with them no file functions in mbedTLS), no elliptic-curve keys with explicit curve parameters, no ready-made NimBLE services or test mode. 2,112 bytes of the default image and 2,220 of the image with mlink, 56 bytes of static DRAM in each. `docs/BLE_SIZE_STUDY.md` is the record of the study. Built by CI only.

- Regions (`docs/XIAOMI_CLOUD.md`, issue #23): one image serves the Cloud regions `de` (default), `i2`, `ru`, `sg` and `us`. The region is an optional key of the enrollment record, kept in the Wi-Fi journal as before; the OTS host and the radio country are derived from it at run time, a region outside the table leaves the Cloud client off and never selects another server, and `tools/dev-enrollment.py` takes `cloud_region`. Only `de` is a host this repository describes; nothing was run on a unit or against the backend.

- MIIO LAN (`docs/MIIO_LAN.md`, issue #19): `action` for the two argument-free actions toggle `8:1` and toggle-mode `8:2`, answered with the MCU's matched status, for LAN and Cloud callers; the write of `13:9` that an unmodified python-miio `status()` sends first is accepted and passed to the MCU, and does not count as a manual control; an inventory of the methods public clients send, with a decision for each. The filter reset `4:1`, the motor-favourite write `10:7` and a second request in flight stay refused (`docs/DECISIONS.md`). Host-tested only; the list of what needs a unit is in the document.


- MCU images, in the image for an MCU that runs this project's firmware only: a store in the manufacturer's `mimcu` partition for the image to offer, the backup of the stock MCU firmware and of the EEPROM, in which a slot is either absent or complete and verified by SHA-256 after a power cut at any instant; delivery with `mcu_url` from an authenticated LAN caller, in bounded chunks with a digest named by the request; a sender for the stock bootloader's update window (128-byte XMODEM-CRC), after the mlink hand-over when the MCU speaks mlink; `mcu.install` to offer what is stored, the stock backup included. Host-tested against models written from this repository's documents; how a stock MCU application enters its bootloader is not specified, and nothing has met a unit (`docs/MCU_UPDATE.md`, issue #25). `tools/dev-enrollment.py` builds the Xiaomi enrollment record of a development board as an image of the device record range.

- One partition layout: the firmware is built for the manufacturer's partition table alone, which is never rewritten on a unit. This project's own table, its bootloader rollback, the provisioned factory partition with per-unit attestation and the cable provisioning tools are removed; the application's boot health check and the record a unit draws itself, with the common test attestation chain, take their place (`docs/DECISIONS.md`). CI builds the MIIO-only and the mlink image on that layout.

- Stock partition layout: the unit draws its Matter factory record itself at its first start (passcode, discriminator, salt, verifier), before the radio is initialised and with the SAR ADC entropy source switched on; all units present one test attestation chain compiled into the image, whose key is public; the owner reads the onboarding payload over MIIO LAN (`matter.get_onboarding`, `tools/matter-onboarding.py`). See `docs/FACTORY_DATA.md` and `docs/SECURITY_NOTES.md`. The project layout behaves as before. Host-tested only; the LAN identity a stock unit needs for the payload is not imported yet.

- Matter storage never runs out of space: every NVS write passes one gate that keeps a reserve for the writes the stack cannot do without and answers "no space" to the rest before NVS is touched. A fabric is admitted by the room that remains (AddNOC answers TableFull, UpdateNOC ResourceExhausted, a request for a commissioning window Busy), on both partition layouts; the project layout now admits one fabric. The worst-case sizing is corrected for the twenty groups per fabric esp-matter allows. A defect of the pinned NVS that loses a blob when power fails at one instant of its replacement is documented and pinned by a test; it is not fixed.

- Stock partition layout: keep the Wi-Fi broker journal, the factory record and the Xiaomi enrollment record in the unallocated flash below `minvs`, registered at start-up; refuse a fabric that Matter's storage could not hold; let the application confirm a new image or return to the previous slot (`docs/BOOT_HEALTH.md`). The project layout behaves as before. Host-tested only.

- Add reliable link events, a PM sensor silence fault and falling auto-curve hysteresis for the simulation.

- Stop the fan clock and halt on panic or unhandled faults; add attributed fault tests, direct HardFault entry with an exhausted stack, mutation tests, and release ELF vector allowlist and complete HardFault stub checks. Real stack overflow and physical stop behavior require hardware testing.

- Add simulated USART1 mlink control, atomic supervisor coupling, and Renode link safety and mutation scenarios. Speed values and session ID remain simulation placeholders.

- Wire the simulated door, tachometer and TIM5 fan clock to the motor supervisor; add sampled door qualification, watchpoint-timed Renode safety tests, an unknown-parameter variant and three attributable mutant checks, with GPIO-to-EXTI simulation wiring. Physical motor parameters and the board stop action remain unverified.

- Add the host-testable motor safety supervisor in `purifier-core` (door interlock, stall detection with bounded retries and latch, request clamps and rate limit, fail-closed on unknown parameters, supervision gaps and backwards time); see `docs/rust-rewrite/SUPERVISOR.md`.
- Add the mlink 0.1 specification, the `mlink-proto` crate (framing, messages, link state machine), golden vectors with CI verification, and nightly fuzzing.
- Add Rust MCU and Renode CI workflows with locked xtask dependency resolution.
- Add Renode STM32F412 smoke tests, simulated defmt transport and ELF load-segment safety checks.
- Add the Rust MCU workspace, stock-compatible flash map, placeholder firmware and development xtask.
- Restore the recovery-readback barrier in locked telemetry snapshots; unsolicited reports
  after RX loss or peer reset cannot mark the link healthy before a matched core GET.
- Capture scalar cache and diagnostic reference clocks under the UART mutex, including
  Toggle, buzzer, fallback-mode confirmation and Cloud freshness consumers.
- Exercise production OTA identity persistence and candidate startup confirmation/rollback
  with injected NVS failures; assert queued abort completion before maintenance release.
  Enforce identity, startup, OTA-driver and automation coverage in the standard host gate.
- Record the PR #7 follow-up validation. Stock `ble_config dump` version spelling remains
  unverified without an authorized stock UART capture; retain the current wire bytes.

- Bind Matter and LAN OTA boot selection and candidate confirmation to the signed app
  descriptor project/version and a strictly increasing target; reject older signed images
  advertised as newer. Retain the signing key and unreleased 0.7.0 version.
- Release Matter maintenance ownership after failed/Idle downloads and queued abort cleanup.
- Select and validate Clang C/C++ together for coverage in all host runners and CI/release.
- Keep the SDK fabric commit-marker key alive across deletion/readback; regenerate and verify
  the pinned patch hashes with a production-function sanitizer regression.
- Capture telemetry and its reference clock under one transport lock; arm the retained crash
  guard only for mutating RPCs, preserving GET wire behavior.
- Reject Cloud-triggered LAN OTA; require the HTTP image host to equal the authenticated LAN
  requester's IPv4 address before any downloader starts.
- Separate settings, automation and electrical adapters; centralize the vendor wire contract
  and attribute registration; extract transport-independent Xiaomi RPC. Test controller
  transitions directly and remove the pure model's dependency on Matter.
- Name the RO/de deployment policy, keep broker-owned radio readback, remove redundant
  regional NVS writes and obsolete endpoint/vendor/power stubs, enforce writability at the
  outgoing engine validation boundary, and document the unchanged BLE dump capture caveat.
- Record the fix-pass commands and results in `docs/VALIDATION.md`; physical qualification
  remains outstanding.

- Retain the integrated bounded ASCII transport, confirmed-state Matter endpoints, shared
  Wi-Fi/enrollment broker, experimental Cloud OTS, and signed OTA on the pinned SDK pair.
  Xiaomi BLE authentication/provisioning and physical qualification remain unfinished.

## 0.7.0 — active shared Wi-Fi broker, 2026-09-10

- Register the application-owned endpoint-0 Matter Wi-Fi driver with bounded scan/connect/rollback and exact station configuration readback.
- Persist generation/index/operation receipts across WLAN and Matter fabric writes through a pinned, hash-checked SDK patch; check deferred cleanup and preserve uncertain evidence on restart.
- Publish committed Xiaomi enrollment to LAN and Cloud with operation leases, session invalidation and coordinated reload.
- Preserve legacy Wi-Fi backups until OTA validation; require completed local broker recovery and UART health before cancelling rollback.
- Retain Xiaomi enrollment on Matter reset while writing a WLAN tombstone.
- Add production-driver and enrollment sanitizer fixtures, joint decision fault cases, reproducible SDK patch tests and content-aware build staging.
- Xiaomi BLE authentication/GAP/application enrollment and physical qualification remain unfinished. Interrupted UpdateNOC inherits SDK deletion of the affected fabric.


## 0.6.0 — experimental OTS, 2026-09-09

- Add bounded certificate-verified Germany OTS, private eFuse identity signing, lossless DID/UID, login, periodic metadata, keepalive and clock sync.
- Reuse validated LAN/UART commands through a separate asynchronous Cloud worker; preserve timer service and invalidate stale queued work.
- Upload canonical typed MIOT property snapshots with bounded batches, correlation, retries and protection of newer updates.
- Bound replay history with cached replies and controlled session rotation; add optional per-device Cloud activation without importing PSKs.
- Validate the Xiaomi combined eFuse CRC before configuring its base MAC; forbid IDF BLOCK3 anti-rollback writes.
- Add sanitizer-backed codec/session/worker/reporting fixtures and native signed-image verification. Xiaomi BLE enrollment, shared transactional Wi-Fi provisioning and complete Cloud diagnostics/events remain unfinished.


## 0.5.0 — local LAN foundation, 2026-09-09

- Add bounded token-authenticated MIIO LAN with DID64, replay protection and confirmed UART GET/SET results.
- Preserve opaque property correlation IDs and split 15-property reads into UART batches; keep unsupported methods and internal heartbeat controls explicit.
- Add local LAN OTA using the common Matter container, retained signature, version/identity checks, shared maintenance and rollback.
- Persist radio RO and Xiaomi region de; import per-device LAN identity into a separate private factory image without replacing Matter credentials.
- Add codec, policy, loopback HTTP-deadline and fake-UART RPC tests. Cloud login, Xiaomi BLE enrollment and shared transactional provisioning remain unfinished; no device was flashed.


## 0.4.1 — local development, 2026-09-09

- Preserve SNTP across IPv4-only address loss while station IPv6 remains available; stop on Wi-Fi disconnection and retain independent Matter time validity.
- Derive numeric OTA versions from SemVer, reject stale published release tags, and bind final OTA/app metadata to the expected release identity.
- Add address-family and release-integrity regressions, include the shared SNTP transition logic in host coverage, and refresh the MIoT protocol contract.
- Resolve the two Medium findings from the independent Daybreak 0.4.0 audit; hardware qualification remains outstanding.


## 0.4.0 — local development, 2026-09-09

- Implement deferred UART lifecycle and authenticated Matter administration; retain BLE for reopening commissioning.
- Add non-ambiguous RX recovery, core-readback admission, retained UART uncertainty and diagnostics.
- Quiesce UART atomically during OTA apply; handle asynchronous apply failure and stalled restart.
- Expose buzzer control/readback and poll MCU reboot cause; report real application version and differentiated network states.
- Build and verify retained-key releases from their tag; refresh cached version defaults and export source manifests.
- Document conditional MIIO LAN/Cloud and shared-BLE feasibility; no MIIO client or hardware validation added.



## 0.3.0 — local development, 2026-09-09

- Add HEPA condition, OperationalState, regional instantaneous PM categories and a nominal one-minute mean/peak.
- Add FanControl.Step, Groups and an owned PM2.5 Binding subscription with confirmed native-Auto fallback.
- Bridge Matter/SNTP time validity; add four persisted local schedules with manual priority and clock-replay protection.
- Add configurable provisional linear RPM/speed/noise/power modeling and estimated EPM/EEM telemetry with integration coverage.
- Add sanitizer-backed model/automation regressions; physical calibration and HIL remain deferred.
