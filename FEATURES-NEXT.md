# KeepInTouch V2 — Map, PTT, and Nearby Features

Development branch: `feature/map-ptt-proximity`

Protected texting baseline: `baseline/texting-working-2026-12-03`

## Preservation rule

Do not modify the protected baseline. Keep the existing text-message packet format, CRC validation, ACK/retry flow, delivery/read receipts, heartbeat discovery, and current UI intact while implementing new features on this branch. Do not change the DX-LR32 transparent-mode configuration, UART baud, air rate, channel, wiring, or local configuration as part of feature work.

## Current remote implementation verified

- Two-device target: Seeed XIAO ESP32-C3 + DX-LR32 transparent UART LoRa.
- Existing text messaging with CRC-protected frames, ACKs, retries, and read receipts.
- Existing heartbeat peer discovery and online/offline state.
- GPS receiver parsing and coordinate sharing over LoRa.
- Existing Location screen is a stylized GPS-position panel, not a live street-map tile view.
- The README states offline map tiles are not bundled in the web app.
- Current radio telemetry does not expose RSSI/SNR in transparent UART mode; do not invent signal strength or distance.

## Feature A — Map tracking

Goal:
- Display the local device position and the last received peer position on an interactive map.
- Show coordinate accuracy/fix age and last update time.
- Keep location sharing user-triggered initially; do not silently stream GPS.
- Reuse existing GPS parsing and location packet handling where possible.
- Keep a clear fallback when no map tiles are available.

Offline constraint:
- The ESP32 access point has no internet uplink by default. A map library alone does not provide offline streets.
- A true offline street map requires an explicitly prepared, licensed tile package on the phone or another local tile source. Do not make the UI imply that online OSM tiles will work while fully offline.
- First implementation can support an online tile layer when internet is available and a coordinate/compass fallback when it is not. Offline tile packaging is a separate milestone.

## Feature B — Push-to-talk voice (experimental)

Target data path:
- Phone microphone -> phone-side Codec2 encoder -> local HTTPS/WebSocket transport -> ESP32-C3 -> DX-LR32 transparent UART -> peer DX-LR32 -> peer ESP32-C3 -> peer phone -> Codec2 decoder -> phone speaker.
- Do not run Codec2 encoding/decoding on the ESP32-C3 as the initial design.
- Add explicit half-duplex channel ownership: request, grant/deny, audio packet stream, release, and timeout recovery.
- Include sequence numbers, packet batching, bounded jitter buffering, stale-packet discard, and clear link-loss behavior.
- Pause or defer text/location transmissions while voice owns the radio; resume them afterward.
- Measure the actual configured DX-LR32 throughput and packet timing before choosing Codec2 mode or frame batch size.
- Treat PTT as experimental until two physical kits demonstrate intelligible two-way audio. Do not claim it works from a successful compile alone.
- Browser microphone access requires HTTPS and user permission. Background playback/recording behavior varies by phone/browser.

## Feature C — Nearby device alert

- Use the existing heartbeat peer-online state as the first reliable signal that the other kit is reachable.
- Show a Nearby/Out of range state based on recent valid peer heartbeats, with a configurable timeout and cooldown to prevent repeated buzzing.
- Offer an optional browser vibration/notification alert after the user enables it.
- Do not label this as distance or proximity in meters: transparent mode currently provides no verified RSSI/SNR measurement.
- Browser vibration and notifications are permission- and platform-dependent, especially in iOS background tabs. The UI must show when alerts are unavailable or disabled.
- Do not add a buzzer or change hardware wiring unless the user confirms the hardware has one.

## Suggested implementation order

1. Preserve and verify the existing text flow unchanged.
2. Add peer GPS position storage and map UI with graceful no-tile fallback.
3. Add Nearby state using existing heartbeat telemetry and optional haptic/notification feedback.
4. Research and implement PTT control/packet transport behind an experimental feature gate.
5. Build both KIT-001 and KIT-002, then test two physical devices. Test texting again after each feature milestone.

## Acceptance checks

- Existing text send, ACK/retry, receive, and read-receipt behavior remains unchanged.
- Local and peer coordinates are clearly distinguished and stale fixes are indicated.
- Map UI does not pretend to have offline street tiles unless a tile package is actually available.
- Nearby alerts trigger only on real heartbeat transitions and respect cooldown/permissions.
- PTT never transmits unless the sender has channel grant; release/timeout returns the radio to normal text/heartbeat operation.
- No feature reports RSSI, range, audio quality, or delivery success unless measured from actual hardware.
