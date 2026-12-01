# EventTag V1 prototype (RuuviTag B / nRF52832)

Do not use as the sole medication record until tested. The firmware retains normal Ruuvi advertising and sensor sampling; only periodic flash logging is disabled. A short B press records an event and enables the existing configuration connection. A long B press enters DFU without explicitly purging the EventTag file. The physical reset button remains unchanged.

## Android test
1. Build the ruuvitag_b application with the existing GitHub Actions workflow. Use only a compatible application DFU ZIP after confirming board and bootloader compatibility. Keep a known-good recovery package.
2. Open nRF Connect for Mobile. Press B briefly, connect to the tag, find Nordic UART Service (6E400001-B5A3-F393-E0A9-E50E24DCCA9E).
3. Enable notifications on TX (6E400003-B5A3-F393-E0A9-E50E24DCCA9E); write hex to RX (6E400002-B5A3-F393-E0A9-E50E24DCCA9E). Only a configuration-enabled connection accepts EventTag commands. A new B press can disconnect an existing connection; reconnect.
4. Send 45 54 01 01 followed by the current Unix UTC seconds as 4 bytes, little-endian. Example only: 1800000000 = 00 D2 49 6B. Do not use the example as the current time.
5. Send 45 54 01 02 for status; send 45 54 01 03 01 00 00 00 to read event 1. Read one event per request; wait for its notification before requesting the next. Ignore unrelated Ruuvi notifications.
6. Disconnect, press B several times, reconnect after a short press. Confirm history and timestamps. The press used to open configuration is itself recorded.

## Wire format
Request: 45 54 01 opcode [uint32 LE]. Reply: 45 54 01 opcode status [payload].
Status: 0 OK, 1 unauthorized, 2 malformed/invalid time, 3 event absent.
- 01 time set: uint32 UTC seconds in request.
- 02 status: reply newest sequence (4 B), oldest sequence (4 B), clock valid (1 B). Empty history has both sequences zero.
- 03 read: request sequence (4 B); reply sequence (4 B), UTC seconds (4 B), uptime seconds (4 B).
All integers little-endian. UTC zero = not synchronized at event time. No retroactive timestamps are fabricated after reset.

## Storage
Separate Nordic FDS file 0xE7, up to 1024 slots, 16 bytes per event plus FDS overhead. Each write is verified before advancing sequence. FDS availability, actual capacity, write latency, recovery after interrupted writes, and endurance require hardware validation. Clock validity is cleared on reset; previously synchronized timestamps remain. Normal DFU does not explicitly purge the file, but bootloader behavior and upstream flash recovery paths may erase it. No explicit factory-reset deletion command is provided in this prototype.

## Acceptance checks
- Record 100 short presses; verify exactly 100 entries and increasing sequence.
- Reject <30 ms and long DFU presses; test switch bounce and rapid presses.
- Synchronize time, disconnect, log events, reconnect and compare UTC against phone.
- Remove battery; verify history survives and subsequent UTC is zero until re-synchronized.
- Interrupt flash writes on sacrificial hardware; verify prior events remain.
- Fill 1024 slots and exercise ring rollover and flash GC.
- Confirm unauthorized connections cannot read or set time. Physical configuration gating is not encryption or authenticated pairing: use synthetic test data only.
- Measure sleep/advertising current and LED behavior. Power optimization and dedicated phone app are not implemented.
