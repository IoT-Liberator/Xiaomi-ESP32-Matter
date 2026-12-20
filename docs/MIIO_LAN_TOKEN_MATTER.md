# Xiaomi LAN token through the existing Matter fabric (0.9.2)

All five purifier builds and MJSTG1 expose the same command on endpoint 1, manufacturer
cluster `0xFFF2FC00`.

| Item | Wire value |
| --- | --- |
| `GetOrProvisionLanToken` | accepted command 8, empty TLV structure |
| `LanTokenResponse` | generated command 9, field 0: octet string of exactly 16 bytes |

Invoke it over an existing CASE session with **Administer** privilege and a
timed interaction (5 seconds on clients that choose the timeout). It does not
open a commissioning window or add a Matter fabric. The response is the
ordinary miIO token inside the authenticated Matter interaction. There is no
second token, envelope, key exchange, or additional application encryption.

The device reads the primary miIO token already saved in NVRAM first, whether
or not Xiaomi Cloud is currently associated. It returns that token unchanged.
Only when no primary token is saved does it generate one random 16-byte token,
store it with the device's Xiaomi identity, make the LAN service use it, and
return it after persistence succeeds. The command never rotates an existing
token or changes the Cloud account or the Wi-Fi/Matter configuration. A configured Xiaomi integration uses this same device credential. The response contains no Xiaomi account password or OAuth tokens.

An administrator of the Matter fabric can therefore obtain the same credential
used by Xiaomi miIO LAN and, where configured, Xiaomi Cloud. The token grants
access to authenticated LAN RPCs, including OTA and XDUMPER. The command's
authorization is the Matter fabric's Administer privilege. It does not attest
ownership of a Xiaomi account.

Invalid request shape receives `InvalidCommand`. A non-administrator receives
`UnsupportedAccess`. A request without a timed interaction receives
`NeedsTimedInteraction`. An identity error or recoverable storage failure returns `Failure`.

If a journal write has an uncertain outcome, the firmware restarts. The CASE
session can end without a reply, just as it can during a power cut. Reconnect
and repeat the request. The device reuses the saved primary credential, even
if only the device record reached storage before the restart. A missing
response does not mean the device discarded its record.

On MJSTG1 a newly generated credential alone does not establish independent
access after the [last fabric is removed](../robot/docs/SOFTAP.md#removing-the-last-matter-fabric).
The robot uses the same ownership marker as after a factory reset. An
authenticated LAN exchange confirms independent access. This affects
last-fabric cleanup only. It adds no step to the Matter command.

The firmware omits the credential from logs. Controller tools may log
responses, so keep them out of diagnostics and telemetry. A client can
hold the token in private memory while the user needs it and discard it
afterwards. If the user chooses to save it, use the platform's protected
credential store. The device retains its primary token independently of
whether the client saves a copy.

## Controller compatibility

From 0.9.2, use `0xFFF2FC00` on endpoint 1. Purifier clients that targeted the old development ID `0xFFF20000` need the new ID. Purifiers keep the [legacy two-step read](LIFECYCLE_RECOVERY.md#authenticated-administration) on commands 5 and 6 with response 7. That operation reads an existing token only. It is independent of command 8. MJSTG1 exposes only the shared command 8 and response 9 in this cluster.
