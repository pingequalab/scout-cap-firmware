#pragma once
#include <stdint.h>

// No-op stub for Scout Cap hardware:
// Scout Cap has no WS2812 LED and leaves ESP32-C5 GPIO27 (strapping pin) untouched.
#define NEO_GRB 0x06
#define NEO_KHZ800 0x0000

class Adafruit_NeoPixel {
public:
  Adafruit_NeoPixel(uint16_t, int16_t, uint16_t) {}
  void begin() {}
  void setBrightness(uint8_t) {}
  void setPixelColor(uint16_t, uint32_t) {}
  void show() {}
  static uint32_t Color(uint8_t r, uint8_t g, uint8_t b) {
    return (static_cast<uint32_t>(r) << 16) |
           (static_cast<uint32_t>(g) << 8) |
           static_cast<uint32_t>(b);
  }
};
