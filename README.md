# KeepInTouch V2

Two-device off-grid messenger for Seeed XIAO ESP32-C3 + DX-LR32 transparent UART LoRa modules.

## Current V2 baseline

- Preserves the existing white interface, navigation, cards, and spacing.
- Local HTTPS app served by each device access point.
- Text frames use CRC validation, acknowledgements, duplicate suppression, and bounded retries.
- Radio graphs show actual RX/TX frames per second over a rolling 60-second window. Byte counters measure UART bytes, not RF throughput.
- ACK and CRC counters are separate.
- Radio boot leaves the module in its existing transparent mode; firmware does not send `+++` or alter channel/air-rate settings automatically.
- Location links open Apple Maps on iOS and the default geo handler on Android. Offline use in those map apps requires their offline map region to be downloaded first.

## Hardware

- Seeed XIAO ESP32-C3
- DX-LR32 transparent UART LoRa module
- GPS UART module
- SSD1306 OLED

Check `include/config.h` against the actual wiring before powering the board. Keep both radio modules' UART baud, air-rate, and channel settings matched. This firmware does not guess or silently change radio settings.

## One-time setup

From the repository root:

```bash
chmod +x tools/prepare.sh
./tools/prepare.sh
```

This creates ignored local files:
- `include/local_config.h` from the example
- `include/server_credentials.h` and a local self-signed HTTPS certificate/key

Change the AP password in `include/local_config.h` before deploying. The generated certificate is not automatically trusted by phones; Safari may show a certificate warning until the certificate is installed and trusted.

## Build and flash

```bash
pio run -e kit001
pio run -e kit001 -t upload
pio run -e kit002
pio run -e kit002 -t upload
```

Flash KIT-001 and KIT-002 separately. Connect the correct board/USB port before each upload. Monitor at 115200 baud:

```bash
pio device monitor -b 115200
```

A successful build is not a successful flash. Confirm the serial log reports the correct device ID and `[READY]`.

## Radio performance notes

The firmware uses a 1.4-second text ACK timeout with up to three attempts and less frequent heartbeats to leave more airtime for messages. These are firmware scheduling changes only. Actual throughput depends on the DX-LR32 air-rate, UART configuration, channel, antenna, regulatory limits, and link quality.

The transparent UART frame stream does not currently provide RSSI/SNR. Those values are not fabricated in the graphs. Adding them requires a documented RSSI output/pin or telemetry mode for the exact module revision.

## Offline maps

The firmware can send coordinates to the phone's map app using native map links. Download the relevant region in Apple Maps/Google Maps ahead of time for offline viewing. This version does not yet package offline map tiles inside the KeepInTouch web app; that requires a phone-side offline map package and an appropriate tile source/licence.
