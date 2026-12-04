#pragma once

#include <Arduino.h>
#include <string.h>
#include <util/twi.h>

// PCF8574 backpack with RS on P0, E on P2, backlight on P3 and D4–D7 on P4–P7.
// Only master writes are needed. Polling TWI keeps the IR pin interrupt available.
class GameLcd {
 public:
  explicit GameLcd(uint8_t address) : preferredAddress_(address), address_(address) {}

  void begin() {
    memset(screen_, ' ', sizeof(screen_));
    pinMode(A4, INPUT_PULLUP);
    pinMode(A5, INPUT_PULLUP);
    TWSR = 0;
    TWBR = (F_CPU / 100000UL - 16) / 2;
    TWCR = _BV(TWEN);
    connect();
    lastCheckAt_ = millis();
  }

  void service() {
    const uint32_t now = millis();
    if (now - lastCheckAt_ < 2000) return;
    lastCheckAt_ = now;
    if (ready_) ready_ = probe();
    if (!ready_) connect();
  }

  uint8_t connectedAddress() const { return ready_ ? address_ : 0; }

  void setCursor(uint8_t col, uint8_t row) {
    if (row >= 2 || col >= 16) return;
    row_ = row;
    column_ = col;
    moveCursor(col, row);
  }

  void write(uint8_t character) {
    if (column_ >= 16) return;
    screen_[row_][column_++] = character;
    send(character, 1);
  }

  void backlight() { setBacklight(0x08); }
  void noBacklight() { setBacklight(0); }

 private:
  const uint8_t preferredAddress_;
  uint8_t address_;
  bool ready_ = false;
  uint8_t backlight_ = 0x08;
  uint8_t row_ = 0;
  uint8_t column_ = 0;
  uint8_t screen_[2][16];
  uint32_t lastCheckAt_ = 0;

  bool probe() {
    const bool acknowledged = startWrite();
    return stopWrite() && acknowledged;
  }

  void connect() {
    address_ = preferredAddress_;
    if (!probe()) {
      address_ = preferredAddress_ == 0x3f ? 0x27 : 0x3f;
      if (!probe()) return;
    }

    delay(50);  // Allow the LCD controller to settle after power comes up.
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

    // Preserve the menu or game text across an interruption on the I²C bus.
    for (uint8_t row = 0; row < 2 && ready_; ++row) {
      moveCursor(0, row);
      for (uint8_t character : screen_[row]) send(character, 1);
    }
    if (column_ < 16) moveCursor(column_, row_);
  }

  void moveCursor(uint8_t col, uint8_t row) {
    send(0x80 | (row ? 0x40 : 0) | col, 0);
  }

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
