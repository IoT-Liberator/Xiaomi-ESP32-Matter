# Matter OTA test procedure

Use the exact pinned SDK pair and retain the ECDSA app signing key from the initial firmware. A different key, test CI artifact or raw unsigned application will not pass the running firmware's signature check.

1. Set a new `PROJECT_VER` and its derived `PROJECT_VER_NUMBER` (see below), then run `tools/verify-firmware.py`. The VID/PID must remain `FFF2/8001` for the generated development factory identity.
2. On a controlled test network, build/run the official connectedhomeip `chip-ota-provider-app` for Linux. Supply the generated `airpurifier_3h_matter-ota.bin` with `--filepath`. The image contains the signed IDF application, not the bootloader or partition table.
3. Commission the OTA Provider and purifier into the same fabric. Configure the Provider endpoint ACL to permit the purifier's node ID to read its OTA Provider cluster (`0x29`) over CASE. Do not use a wildcard ACL on a shared network.
4. Announce the provider using `chip-tool otasoftwareupdaterequestor announce-ota-provider <provider-node> 0 0 <purifier-node> 0`. The third argument is the provider endpoint (normally0 for the official example). Verify arguments with the chip-tool from the pinned SDK.
5. Observe Requestor download, signed payload validation, apply and reboot. Confirm the new numeric version and persistent fabric membership. No valid clock is required (owner's decision of 2026-12-09): download, apply and the startup rollback confirmation go through the same signature, identity and version checks with an unsynchronised clock, and nothing starts SNTP for an update (`tests/matter_ota_test.cpp`).
6. Exercise rejected signatures, same/older version, interrupted download, network loss, boot initialization failure and absent STM32 replies. On a candidate boot, local startup/readback must succeed within 60 seconds; a candidate that fails it in three starts gives the unit back to the previous slot.

The SDK's `examples/ota_provider` is an alternative ESP32 Provider. Primary references: [OTA Requestor guide](https://docs.espressif.com/projects/esp-matter/en/latest/esp32/ota.html), [CHIP OTA Provider](https://github.com/espressif/connectedhomeip/tree/93abd8e6891bb578ea63254fb29d099936f345c8/examples/ota-provider-app).

The bootloader is the manufacturer's: the application confirms or gives up a new image itself,
for both update paths and for the first installation ([BOOT_HEALTH.md](BOOT_HEALTH.md)).

No hardware OTA test has yet been performed for this implementation. This document is a bench procedure, not evidence of a successful device update.

Since 0.4.0, OTA owns a maintenance lease excluding lifecycle actions. UART control continues
through download. Apply waits for idle transport (up to 15 one-second retries), then pauses
RPC/heartbeat through restart. Async `kOtaApplyFailed` cancels the update and restores the pause.
A 20-second watchdog either cancels an unapplied image or completes the intended restart after
a successful boot-partition switch. These fault paths are implemented/reviewed but not HIL-tested.

Tag releases build and sign with the retained `OTA_SIGNING_KEY_PEM` in the `firmware-release`
GitHub environment; a missing key fails closed and publishes nothing. A release attaches the
signed images with their verification record, source hashes, the MCU public key and coverage
reports. See `LIFECYCLE_RECOVERY.md`.

## Release version policy (0.4.1 onward)

Use canonical stable SemVer with each component in 0..999 and numeric OTA version
`MAJOR * 1000000 + MINOR * 1000 + PATCH`; `0.0.0` is reserved. This injective mapping
preserves SemVer ordering and fits uint32. Bumping the version string without the matching
number fails before building. Legacy local 0.4.0 used number 4; 0.4.1 migrates to 4001,
which is newer. Do not renumber an already distributed image. Prerelease tags are not
supported by this stable-release pipeline.

The serialized release job reads all published non-draft release tags and rejects a tag
that is not newer than every prior stable version. API errors fail the job. Prerelease
labels are outside this stable comparison. The final verifier binds the expected source/tag
to the OTA header's numeric/string version, VID/PID, payload size and SHA256, checks the
fixed header's magic/total length and exact signed payload, and checks the ESP application
descriptor's project/version. Signature and corrupted-payload rejection checks still apply.
Host regression tests cover stale/reused numbers, downgrade/repeated tags and mismatched
image metadata. These gates do not constitute a real GitHub release or hardware OTA test.

Authenticated MIIO LAN can initiate an update independently of Cloud in 0.5.0. It uses the
same Matter OTA container and retained application signature, with the URL, identity, deadline
and maintenance rules in [MIIO_LAN.md](MIIO_LAN.md#authenticated-local-ota). It is a local
downloader, not a Xiaomi Cloud OTA implementation.
