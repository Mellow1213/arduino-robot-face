#pragma once

#include <stdint.h>

// UNO R3 (ATmega328P) only. Each signal requires an external pull-up to 3.3 V.
class OpenDrainIli9341 {
 public:
  void begin();
  void setDisplayEnabled(bool enabled);
  void startWrite();
  void endWrite();
  void setAddrWindow(uint16_t x, uint16_t y, uint16_t w, uint16_t h);
  void setRowSpan(uint16_t x, uint8_t y, uint8_t width, bool newRow, uint8_t rows);
  void writePixels(const uint16_t *pixels, uint16_t count);

 private:
  uint16_t lastSpanX_ = 0;
  uint8_t lastSpanWidth_ = 0;
  void command(uint8_t code, const uint8_t *args = nullptr, uint8_t count = 0);
  void command(uint8_t code, uint8_t value);
};
