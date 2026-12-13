# Security Notes

Do not store provisioning credentials in the repository. Use Matter commissioning and a
secure secret store for OTA signing keys.

The notes below record what the firmware's Matter credentials are worth and who can read them.
Nothing in them has been exercised on a device.

## Test attestation (owner decision SEC-03)

The project uses the Matter SDK's test attestation, not a certified one. Commissioners show
their warning for an uncertified device, or refuse; that is accepted.

- **One certificate and one private key for all units, compiled into the image**
  (`main/attestation_common_data.c`, [FACTORY_DATA.md](FACTORY_DATA.md)). The key is the SDK's
  published development key for this vendor and product id. Consequences, stated plainly:
  - Any unit presents the same attestation. It identifies the firmware family, not a unit: two
    units cannot be told apart by it, and a controller cannot use it to recognise "its" unit.
  - Anyone who has an image of this firmware, or the SDK, has the key and can present the same
    attestation from any device or program. Attestation gives a commissioner no assurance that
    it is talking to this firmware, let alone to this hardware.
  - The key is not a secret and is not treated as one: it is committed, on purpose, with a
    statement of this in the file. Revoking or rotating it would achieve nothing.
  - **It must never be used with, or signed under, a production attestation authority.** A
    production certificate whose key ships in a public image is a credential for everyone. The
    generator refuses any chain that does not end at the SDK's test authority.
  - What still protects commissioning is the passcode (next note), not the attestation.
- There is no per-unit attestation, and nothing provisions one ([DECISIONS.md](DECISIONS.md)).

## The onboarding payload is on the unit

A unit draws its own factory record and stores its **passcode**, because its owner has to be
able to read the QR code and the manual code from it. The record is in the device-record range
of the flash, unencrypted (flash encryption is off on this hardware).

- Readers: someone with physical access and a serial cable or a flash reader (who could also
  rewrite the unit); and an authenticated MIIO LAN caller, through `matter.get_onboarding`
  ([MIIO_LAN.md](MIIO_LAN.md)). Not the Xiaomi Cloud path, not discovery, not `miIO.info`, not
  Matter, not the logs.
- **The LAN token is therefore also the key to the Matter passcode.** The method stays available
  after commissioning, because the token holder is taken to be the owner. If the token leaks,
  the holder, once on the same network, can read the passcode and commission the unit as an
  additional administrator **whenever a commissioning window for that passcode is open**: after a
  start without a fabric, for 300 seconds after the last fabric is removed, and when a window is
  opened at the unit or by an administrator in basic mode. With the token alone, without any
  window, the holder already controls the purifier over MIIO and can start a signed update; the
  payload adds a way into the Matter fabric side. Existing fabrics, their keys and their access
  control are not readable through it.
- The stock firmware obtained its token from the Xiaomi Cloud, and the experimental Cloud
  client reports it there ([XIAOMI_CLOUD.md](XIAOMI_CLOUD.md)): **the Xiaomi account and the
  Cloud are in the set of parties who can know the token.** Whether a unit keeps that token after
  leaving the stock firmware, or gets a new one, is to be decided with the import of the
  manufacturer's records. A factory reset of this firmware replaces the token with a random one
  that none of these parties knows.
- **Matter administrators can read the LAN token** (vendor commands ArmLanToken 5 and
  ReadLanToken 6, [LIFECYCLE_RECOVERY.md](LIFECYCLE_RECOVERY.md)). Required: a CASE session
  with Administer privilege on the vendor cluster, an arm by the same fabric and node less than
  30 seconds old, a timed invoke; one arm gives one answer. Group, PASE and Operate/View
  sessions are refused. The answer travels inside the CASE session and is not logged by the
  unit; a controller tool such as chip-tool may print it, so its log then holds the token. What
  this adds: **every administrator of every fabric can learn the token**, and with it control
  the unit over MIIO LAN and read the Matter onboarding payload. That is no more than an
  administrator can already do through Matter (open a window, add fabrics, reset the unit), but
  it reaches the MIIO side, which has no access control of its own beyond the token. A fabric
  that is given Administer is therefore given the token too. The command never changes the
  token; a factory reset does.
- The passcode of a unit never changes by itself. If a payload is believed to be exposed, its
  owner replaces it with `matter.reset_onboarding`
  ([FACTORY_DATA.md](FACTORY_DATA.md), "Replacing the record"). The fabrics stay, and the old
  code stops opening the unit. This helps only against a reader of the payload, not against a
  holder of the token, who can read the new payload the same way. A leaked token is a matter for
  the token itself.
- The same token can also select the other application slot (`boot.select_other`). It cannot
  pick an arbitrary image: only what the other slot already holds, and only from a confirmed
  image. Before, the token already allowed a signed update.
- The verifier is computed with the specification's minimum of 1000 PBKDF2 iterations. That is
  deliberate: whoever can read the verifier can read the passcode beside it.

## Random numbers before the radio is up

The ESP32's hardware generator is a true random source only while the radio or the SAR ADC
entropy source feeds it ([FACTORY_DATA.md](FACTORY_DATA.md), "Entropy").

- The factory record is drawn with the SAR ADC source switched on, and cannot be drawn
  otherwise.
- **The Matter stack's own generator: finding closed.** The stack's CTR-DRBG is seeded at its
  first use and is the source of session and operational key material until it reseeds. An
  earlier finding was that a factory-data check signed, and so seeded the generator, before the
  radio and outside any entropy source. That check went with the partition layout it belonged
  to ([DECISIONS.md](DECISIONS.md)). The first use is now inside the bracket of the record step:
  the verifier computation of a first start, or the signature of the check when the record
  exists, with the SAR ADC source on. `matter_runtime_start()` begins with that step, and tests
  pin the order (record step first, radio after).
- What remains of it, by reading the code, not a demonstrated weakness: when a record already
  exists, the record step goes on even if the bracket did not open, and the check's signature
  would then seed the DRBG without a source. The bracket only refuses when Wi-Fi is initialised
  or the Bluetooth controller is not idle, which nothing before the step does in `app_main()`;
  but the start does not fail on it. Making it fail would be a small change with a consequence
  for the boot health check (a trial image that cannot open the bracket would hand the unit back);
  for the owner to decide.
- Other uses of `esp_random()`: the per-start origin of the MIIO LAN clock is drawn by the LAN
  service, which starts after the Matter stack and so with the radio up. The remaining ones
  (retry jitter of the Cloud client) were not reviewed in this stage.
