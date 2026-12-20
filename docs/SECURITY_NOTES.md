# Security and access in 0.9.2

[Report a security issue](https://github.com/IoT-Liberator/.github/blob/main/SECURITY.md) · [Commissioning data](FACTORY_DATA.md) · [OTA verification](OTA.md#signing-and-release-checks)

## Which protections apply?

| Mechanism | Release behavior | Consequence |
| --- | --- | --- |
| ESP32 hardware Secure Boot | Disabled by design. OTA keeps the manufacturer's bootloader and eFuses. | There is no hardware chain of trust for every boot. |
| Signed application updates | The running firmware checks the application signature against its trusted key. Ordinary upgrades also require the matching project and a higher version. | Keep the signing private key outside source control. A development build can trust a different key. |
| Flash encryption and hardware anti-rollback | Both disabled. The application enforces the update policy and [trial boot](BOOT_HEALTH.md). | A person with physical flash access can read or change the device state. |
| Matter attestation | Shared SDK development certificate and key for VID/PID `FFF2/8001`. | Commissioners may warn or refuse. Attestation cannot identify a particular appliance or prove it runs an official build. |
| 3H controller updates | The ESP32 verifies the project MCU image with a separate embedded public key. | Use the [3H controller guide](MCU_UPDATE.md) for accepted images and owner backups. |

`CONFIG_SECURE_SIGNED_ON_UPDATE_NO_SECURE_BOOT` selects update-time verification. The build flag `CONFIG_SECURE_BOOT_BUILD_SIGNED_BINARIES` controls signing. It does not enable hardware Secure Boot. See the [3H board notes](HARDWARE_EVIDENCE_3H.md) for the layout and eFuse readback.

The [common development attestation](FACTORY_DATA.md#the-common-test-attestation) is public SDK material. Never issue a production certificate for that key. The release signing key is independent and private.

## Who can administer the appliance?

- **Matter commissioning** uses an individual pairing code and an open commissioning window. The device keeps the passcode with its factory record to support the panel and local setup. The verifier uses 1,000 PBKDF2 iterations. See [record creation and entropy](FACTORY_DATA.md#entropy).
- **Matter administrators** on any fabric can use the [timed LAN administration command](MIIO_LAN_TOKEN_MATTER.md). A CASE session and Administer privilege on the command path are required. The purifier's older two-step read operation is documented under [administration](LIFECYCLE_RECOVERY.md#authenticated-administration). A controller may record responses even though the firmware omits credentials from its logs.
- **miIO LAN** uses one shared device token. An authenticated local client can control the appliance, request maintenance and read the onboarding payload. A basic commissioning window is still required to pair. Existing fabric keys and ACLs are outside the payload.
- **Xiaomi integration** uses that same device credential when configured. Matter administration does not establish ownership of a Xiaomi account. No account password or OAuth credentials are returned.

Consider these permissions before granting another administrator access. The device token gives its holder LAN access independently of the holder's continued membership in a fabric. Replacing the Matter pairing code alone leaves that access intact. See [factory reset behavior](LIFECYCLE_RECOVERY.md#what-a-factory-reset-erases-and-keeps) and [MJSTG1 last-fabric behavior](../robot/docs/SOFTAP.md#removing-the-last-matter-fabric).

## Backups and reports

A [one-boot backup](OTA.md#one-boot-matter-backup) includes the complete post-restoration SPI flash, with network configuration, device credentials and Matter state, plus software-readable eFuse data. Treat each backup as private recovery material. Its installation can replace the last copy of an earlier application in the inactive slot. Preserve the factory backup separately.

Keep backups and controller credentials in protected local storage. Do not include raw flash, eFuse files, QR codes, LAN tokens, signing keys or unredacted logs in issues, build artifacts or release notes. For a reproducible report, use synthetic fixtures and include the firmware version, model, observed behavior and redacted error status.
