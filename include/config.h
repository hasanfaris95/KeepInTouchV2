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

// ESP32-C3 SuperMini pin map. UART pins are assigned through the GPIO matrix.
// GPIO2 is a strapping pin; ensure the attached GPS TX line does not prevent boot.
// Verify the silkscreen on the exact SuperMini revision before connecting power.
namespace Pins {
  constexpr int GPS_RX = 2;       // ESP32 RX <- GPS TX (UART0)
  constexpr int GPS_TX = 3;       // ESP32 TX -> GPS RX (UART0)
  constexpr int LORA_RX = 20;     // ESP32 RX <- LoRa TX (UART1)
  constexpr int LORA_TX = 21;     // ESP32 TX -> LoRa RX (UART1)
  constexpr int LORA_M0 = 4;      // LoRa mode pin M0 (if used)
  constexpr int LORA_M1 = 5;      // LoRa mode pin M1 (if used)
  constexpr int OLED_SDA = 6;     // OLED I2C SDA
  constexpr int OLED_SCL = 7;     // OLED I2C SCL
}

namespace Settings {
  constexpr uint32_t USB_BAUD = 115200;
  constexpr uint32_t GPS_BAUD = 9600;
  constexpr uint32_t LORA_UART_BAUD = 9600; // Must match module UART setting; air data rate is configured separately.
  constexpr uint8_t OLED_ADDRESS = 0x3C;
  constexpr uint16_t OLED_WIDTH = 128;
  constexpr uint16_t OLED_HEIGHT = 64;
}
