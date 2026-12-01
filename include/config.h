#pragma once

// Device identity is selected per PlatformIO environment without quoted command-line macros.
#ifndef KEEPINTOUCH_DEVICE_ID
  #if defined(KEEPINTOUCH_KIT002)
    #define KEEPINTOUCH_DEVICE_ID "KIT-002"
    #define KEEPINTOUCH_DEVICE_NUM 2
    #define KEEPINTOUCH_PEER_NUM 1
  #else
    #define KEEPINTOUCH_DEVICE_ID "KIT-001"
    #define KEEPINTOUCH_DEVICE_NUM 1
    #define KEEPINTOUCH_PEER_NUM 2
  #endif
#endif

// Pin map carried forward from the previous KeepInTouch starter.
// Verify these connections against your actual wiring before powering peripherals.
namespace Pins {
  constexpr int GPS_RX = 2;       // XIAO D0 <- GPS TX
  constexpr int GPS_TX = 3;       // XIAO D1 -> GPS RX
  constexpr int LORA_RX = 20;     // XIAO D7 <- LoRa TX
  constexpr int LORA_TX = 21;     // XIAO D6 -> LoRa RX
  constexpr int LORA_M0 = 4;      // XIAO D2
  constexpr int LORA_M1 = 5;      // XIAO D3
  constexpr int OLED_SDA = 6;     // XIAO D4
  constexpr int OLED_SCL = 7;     // XIAO D5
}

namespace Settings {
  constexpr uint32_t USB_BAUD = 115200;
  constexpr uint32_t GPS_BAUD = 9600;
  constexpr uint32_t LORA_UART_BAUD = 9600; // Must match module UART setting; air data rate is configured separately.
  constexpr uint8_t OLED_ADDRESS = 0x3C;
  constexpr uint16_t OLED_WIDTH = 128;
  constexpr uint16_t OLED_HEIGHT = 64;
}
