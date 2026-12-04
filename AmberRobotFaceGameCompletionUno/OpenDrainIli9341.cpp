#include "OpenDrainIli9341.h"

#include <Arduino.h>
#include <avr/io.h>

#if !defined(ARDUINO_AVR_UNO) || !defined(__AVR_ATmega328P__)
#error Select Arduino Uno (ATmega328P) for this wiring and sketch.
#endif

namespace {

constexpr uint8_t kChipSelect = 2;
constexpr uint8_t kReset = 3;
constexpr uint8_t kClock = 4;
constexpr uint8_t kMosi = 5;
constexpr uint8_t kDataCommand = 6;

// On the Uno R3, D4 and D5 are PD4 and PD5. The PORT bits stay at zero.
// DDR output pulls low; DDR input releases the line to its 3.3 V resistor.
constexpr uint8_t kClockMask = _BV(PD4);

constexpr uint8_t kColumnAddress = 0x2A;
constexpr uint8_t kRowAddress = 0x2B;
constexpr uint8_t kMemoryWrite = 0x2C;
constexpr uint8_t kMemoryAccess = 0x36;
constexpr uint8_t kPixelFormat = 0x3A;

void setReleased(uint8_t pin, bool released) {
  pinMode(pin, released ? INPUT : OUTPUT);
}

void setDataMode(bool data) {
  // D6 is PD6 on UNO. PORTD6 stays low, so releasing it leaves the 3.3 V
  // pull-up in charge exactly as it does for the clock and data lines.
  if (data) DDRD &= ~_BV(PD6);
  else DDRD |= _BV(PD6);
  delayMicroseconds(10);  // Allow the breadboard wiring and 10k pull-up to settle.
}

template <uint8_t Bit>
inline __attribute__((always_inline)) void writeBit(uint8_t pullLow, uint8_t &clockLow, uint8_t &clockHigh) {
  // Only change the MOSI direction in these two copies of DDRD. The
  // three-cycle delays at each clock edge match the known-working driver.
  asm volatile(
      "bst %[data], %[bit]\n\t"
      "bld %[low], %[mosi]\n\t"
      "bld %[high], %[mosi]\n\t"
      "out %[ddr], %[low]\n\t"
      "nop\n\tnop\n\tnop\n\t"
      "out %[ddr], %[high]\n\t"
      "nop\n\tnop\n\tnop"
      : [low] "+&r"(clockLow), [high] "+&r"(clockHigh)
      : [data] "r"(pullLow), [bit] "I"(Bit), [mosi] "I"(PD5), [ddr] "I"(_SFR_IO_ADDR(DDRD))
      : "cc", "memory");
}

void writeByte(uint8_t value) {
  uint8_t clockHigh = DDRD & ~kClockMask;
  uint8_t clockLow = clockHigh | kClockMask;
  const uint8_t pullLow = ~value;  // An output-low pin sends a zero.
  writeBit<7>(pullLow, clockLow, clockHigh);
  writeBit<6>(pullLow, clockLow, clockHigh);
  writeBit<5>(pullLow, clockLow, clockHigh);
  writeBit<4>(pullLow, clockLow, clockHigh);
  writeBit<3>(pullLow, clockLow, clockHigh);
  writeBit<2>(pullLow, clockLow, clockHigh);
  writeBit<1>(pullLow, clockLow, clockHigh);
  writeBit<0>(pullLow, clockLow, clockHigh);
  DDRD = clockLow;
}

void writeWord(uint16_t value) {
  writeByte(value >> 8);
  writeByte(value & 0xFF);
}

void writeCommandByte(uint8_t code) {
  setDataMode(false);
  writeByte(code);
  setDataMode(true);
}

}  // namespace

void OpenDrainIli9341::begin() {
  const uint8_t pins[] = {kChipSelect, kReset, kClock, kMosi, kDataCommand};
  for (uint8_t pin : pins) {
    pinMode(pin, INPUT);
    digitalWrite(pin, LOW);
  }
  delay(15);
  setReleased(kReset, false);
  delay(20);
  setReleased(kReset, true);
  delay(150);

  command(0x01);  // Software reset after the active-low hardware reset.
  delay(150);

  // Panel power settings cross-checked against the Adafruit ILI9341 driver.
  const uint8_t powerA[] = {0x39, 0x2C, 0x00, 0x34, 0x02};
  const uint8_t powerB[] = {0x00, 0xC1, 0x30};
  const uint8_t powerSequence[] = {0x64, 0x03, 0x12, 0x81};
  const uint8_t driverTimingA[] = {0x85, 0x00, 0x78};
  const uint8_t driverTimingB[] = {0x00, 0x00};
  const uint8_t vcom[] = {0x3E, 0x28};
  const uint8_t frameRate[] = {0x00, 0x18};
  const uint8_t displayFunction[] = {0x08, 0x82, 0x27};
  command(0xCB, powerA, sizeof(powerA));
  command(0xCF, powerB, sizeof(powerB));
  command(0xED, powerSequence, sizeof(powerSequence));
  command(0xE8, driverTimingA, sizeof(driverTimingA));
  command(0xEA, driverTimingB, sizeof(driverTimingB));
  command(0xF7, 0x20);
  command(0xC0, 0x23);                             // Power control 1
  command(0xC1, 0x10);                             // Power control 2
  command(0xC5, vcom, sizeof(vcom));                // VCOM control 1
  command(0xC7, 0x86);                             // VCOM control 2
  command(0xB1, frameRate, sizeof(frameRate));       // Frame rate
  command(0xB6, displayFunction, sizeof(displayFunction));
  command(kPixelFormat, 0x55);                     // RGB565 over SPI
  command(0xF2, uint8_t{0});                        // Disable 3-gamma control.
  command(0x26, 0x01);                             // Standard gamma curve
  command(0x11);                                   // Sleep out
  delay(150);
  command(kMemoryAccess, 0x28);  // 320 × 240 landscape, BGR panel order.
  command(0x21);                // The installed panel uses inverted drive.
}

void OpenDrainIli9341::setDisplayEnabled(bool enabled) {
  command(enabled ? 0x29 : 0x28);
}

void OpenDrainIli9341::startWrite() {
  lastSpanWidth_ = 0;
  setReleased(kClock, false);
  setReleased(kChipSelect, false);
  delayMicroseconds(2);
}

void OpenDrainIli9341::endWrite() {
  setReleased(kChipSelect, true);
  delayMicroseconds(10);
  setReleased(kClock, true);
  setReleased(kMosi, true);
}

void OpenDrainIli9341::command(uint8_t code, const uint8_t *args, uint8_t count) {
  startWrite();
  writeCommandByte(code);
  for (uint8_t i = 0; i < count; ++i) writeByte(args[i]);
  endWrite();
}

void OpenDrainIli9341::command(uint8_t code, uint8_t value) {
  command(code, &value, 1);
}

void OpenDrainIli9341::setAddrWindow(uint16_t x, uint16_t y, uint16_t w, uint16_t h) {
  lastSpanWidth_ = 0;
  writeCommandByte(kColumnAddress);
  writeWord(x);
  writeWord(x + w - 1);
  writeCommandByte(kRowAddress);
  writeWord(y);
  writeWord(y + h - 1);
  writeCommandByte(kMemoryWrite);
}

void OpenDrainIli9341::setRowSpan(uint16_t x, uint8_t y, uint8_t width, bool newRow, uint8_t rows) {
  if (lastSpanX_ != x || lastSpanWidth_ != width) {
    writeCommandByte(kColumnAddress);
    writeWord(x);
    writeWord(x + width - 1);
    lastSpanX_ = x;
    lastSpanWidth_ = width;
  }
  if (newRow) {
    writeCommandByte(kRowAddress);
    writeWord(y);
    writeWord(y + rows - 1);
  }
  writeCommandByte(kMemoryWrite);
}

void OpenDrainIli9341::writePixels(const uint16_t *pixels, uint16_t count) {
  while (count--) writeWord(*pixels++);
}
