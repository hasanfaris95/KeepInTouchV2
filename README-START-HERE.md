# KeepInTouch — quick start

KeepInTouch is a two-device messenger built around ESP32-C3 SuperMini boards (firmware also supports the original Seeed XIAO ESP32-C3 pin configuration) and DX-LR32 UART LoRa modules.

- Local HTTPS web app at `https://192.168.4.1` on each device AP.
- CRC-protected LoRa text frames with ACKs and retries.
- Heartbeat discovery and radio diagnostics.
- GPS coordinates shared over LoRa.

See `platformio.ini` for KIT-001 and KIT-002 build environments. See `include/config.h` for the ESP32-C3 SuperMini pin mapping. Verify wiring and module voltage before powering hardware.

Build: `pio run -e kit001` / `pio run -e kit002`. Flash: `pio run -e kit001 -t upload` / `pio run -e kit002 -t upload`.
