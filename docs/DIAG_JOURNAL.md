# Diagnostic journal

A unit that is mounted in the purifier has no UART. The journal says what happened anyway:
it survives a software restart (a panic, a watchdog, a requested restart) and is read over
authenticated MIIO LAN. A power cut clears it.

It lives in RTC memory (`RTC_NOINIT_ATTR`, 2.6 KB, main/diag_journal.c) and holds:

- **Events, the last 48.** Each event records the start it happened in, counted since the power
  came, and its time in ms since that start. The events are:
  - a start, with the reset reason;
  - a restart asked by the MCU or by a miIO request (`miIO.reboot`, `boot.select_other`), or
    one into an update just installed over the LAN;
  - a commissioning window opened, basic or enhanced, or closed;
  - a commissioning session (PASE) started and ended: a PASE that failed, a wrong code for
    example, is a start and an end with no PASE session between;
  - a secure session established, PASE or CASE, with its transport;
  - a fail-safe expired;
  - commissioning complete;
  - a fabric removed;
  - the Cloud online, or its session ended;
  - the pairing code shown or hidden on the panel;
  - the network state sent to the MCU.
- **The last warning and error lines of the log, about 2 KB of them.** They are whole lines, cut to
  200 characters, oldest dropped first. A log hook (`esp_log_set_vprintf`) keeps every `E` or `W`
  line, the Wi-Fi library's two-part lines included. That includes:
  - the stack's own "Commissioning failed (attempt n): …" for a PASE that failed;
  - the Cloud's "OTS session ended: <reason>";
  - "Update failed: <reason>" for a LAN update of the application that did not install.

  Only what the image logs can be kept. The release image logs errors only and none of the
  Matter stack's lines, so there the log part holds this project's error lines; the events are the
  same in every image.

Nothing secret is ever logged, so nothing secret is in it: no code, passcode, token or key.

## Reading it

`diag.get` takes the LAN caller only, never the Cloud:

| Params | Answer |
|---|---|
| `{"part":"events"}` | `{"boots":n,"events":[[start, ms, code, arg], …]}`, oldest first |
| `{"part":"log","offset":n}` | `{"boots":n,"log":"…","used":total,"next":n2}`, at most 800 bytes from `offset` |

`tools/diag-journal.py --address <ip> --token <token>` reads both and prints them with the codes
spelled out:

```text
Starts since the power came: 2
  start   1       0.0 s  start (power-on reset)
  start   1      12.9 s  commissioning window open (enhanced: an admin's code)
  start   1      12.9 s  pairing code hidden on the panel
  ...
Last warnings and errors:
  E (73158) chip[SVR]: Commissioning failed (attempt 1): ...
```

## The pairing code on the panel

The panel shows the factory code only while a basic window is open: the one this unit opens
itself, at the first start or after its last fabric is removed. An enhanced window is an admin's
"turn on pairing mode", Apple Home's for one. Its passcode is drawn by the admin and shown on the
admin's screen; the unit does not know it. While such a window is open, the panel is told to hide
the pairing screen: with capability 32 the panel keeps its normal screen and shows only the time
left under a Matter mark (`91 20 "<s>"`, docs/MIIO_EXTENSIONS.md §4); without it, nothing.
