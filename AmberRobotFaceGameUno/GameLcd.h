#pragma once

#include <util/twi.h>

// PCF8574 backpack with RS on P0, E on P2, backlight on P3 and D4–D7 on P4–P7.
// Only master writes are needed. Polling TWI keeps the IR pin interrupt available.
class GameLcd {
 public:
  explicit GameLcd(uint8_t address) : address_(address) {}

  bool init() {
    pinMode(A4, INPUT_PULLUP);
    pinMode(A5, INPUT_PULLUP);
    TWSR = 0;
    TWBR = (F_CPU / 100000UL - 16) / 2;
    TWCR = _BV(TWEN);

    delay(50);
    ready_ = transfer(0x30, 0, false);
    delay(5);
    if (ready_) ready_ = transfer(0x30, 0, false);
    delayMicroseconds(150);
    if (ready_) ready_ = transfer(0x30, 0, false) && transfer(0x20, 0, false);
    send(0x28, 0);  // Four-bit data, two lines.
    send(0x08, 0);  // Display off during initialization.
    send(0x01, 0);  // Clear the display.
    delay(2);
    send(0x06, 0);  // Advance the cursor after each character.
    send(0x0c, 0);  // Display on, cursor off.
    return ready_;
  }

  void setCursor(uint8_t col, uint8_t row) {
    send(0x80 | (row ? 0x40 : 0) | col, 0);
  }

  void write(uint8_t character) { send(character, 1); }
  void backlight() { setBacklight(0x08); }
  void noBacklight() { setBacklight(0); }

 private:
  uint8_t address_;
  bool ready_ = false;
  uint8_t backlight_ = 0x08;

  static bool waitFor(uint8_t mask, uint8_t expected) {
    const uint16_t start = micros();
    while ((TWCR & mask) != expected) {
      if (static_cast<uint16_t>(micros() - start) >= 2500) return false;
    }
    return true;
  }

  static bool writeByte(uint8_t value, uint8_t status) {
    TWDR = value;
    TWCR = _BV(TWINT) | _BV(TWEN);
    return waitFor(_BV(TWINT), _BV(TWINT)) && TW_STATUS == status;
  }

  bool pulse(uint8_t value) {
    const uint8_t pins = value | backlight_;
    return writeByte(pins, TW_MT_DATA_ACK) && writeByte(pins | 0x04, TW_MT_DATA_ACK) &&
        writeByte(pins, TW_MT_DATA_ACK);
  }

  bool startWrite() {
    TWCR = _BV(TWINT) | _BV(TWSTA) | _BV(TWEN);
    return waitFor(_BV(TWINT), _BV(TWINT)) && TW_STATUS == TW_START &&
        writeByte(address_ << 1, TW_MT_SLA_ACK);
  }

  static bool stopWrite() {
    TWCR = _BV(TWINT) | _BV(TWSTO) | _BV(TWEN);
    if (waitFor(_BV(TWSTO), 0)) return true;
    TWCR = 0;
    TWCR = _BV(TWEN);
    return false;
  }

  bool transfer(uint8_t high, uint8_t low, bool twoNibbles) {
    const bool ok = startWrite() && pulse(high) && (!twoNibbles || pulse(low));
    return stopWrite() && ok;
  }

  void setBacklight(uint8_t mask) {
    if (backlight_ == mask) return;
    backlight_ = mask;
    if (!ready_) return;
    const bool ok = startWrite() && writeByte(backlight_, TW_MT_DATA_ACK);
    ready_ = stopWrite() && ok;
  }

  void send(uint8_t value, uint8_t flags) {
    if (ready_) ready_ = transfer((value & 0xf0) | flags, (value << 4) | flags, true);
  }
};
