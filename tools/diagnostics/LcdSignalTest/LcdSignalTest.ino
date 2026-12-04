#include <Wire.h>

void releaseLine(uint8_t pin) {
  pinMode(pin, INPUT_PULLUP);
}

void pullLow(uint8_t pin) {
  digitalWrite(pin, LOW);
  pinMode(pin, OUTPUT);
}

bool raiseClock(uint8_t pin) {
  releaseLine(pin);
  const uint32_t before = micros();
  while (!digitalRead(pin)) {
    if (micros() - before >= 1200) return false;
  }
  return true;
}

void finishProbe(uint8_t sda, uint8_t scl) {
  pullLow(scl);
  pullLow(sda);
  delayMicroseconds(6);
  const bool clockReleased = raiseClock(scl);
  delayMicroseconds(6);
  releaseLine(sda);
  if (!clockReleased) releaseLine(scl);
}

bool probeAddress(uint8_t sda, uint8_t scl, uint8_t address) {
  releaseLine(sda);
  if (!raiseClock(scl) || !digitalRead(sda)) return false;

  delayMicroseconds(6);
  pullLow(sda);
  delayMicroseconds(6);
  pullLow(scl);
  uint8_t value = address << 1;
  for (uint8_t bit = 0; bit < 8; ++bit) {
    if (value & 0x80) releaseLine(sda);
    else pullLow(sda);
    delayMicroseconds(6);
    if (!raiseClock(scl)) {
      finishProbe(sda, scl);
      return false;
    }
    delayMicroseconds(6);
    pullLow(scl);
    value <<= 1;
  }

  releaseLine(sda);
  delayMicroseconds(6);
  const bool clockReleased = raiseClock(scl);
  delayMicroseconds(6);
  const bool acknowledged = clockReleased && !digitalRead(sda);
  finishProbe(sda, scl);
  return acknowledged;
}

void scanPins(const __FlashStringHelper *label, uint8_t sda, uint8_t scl) {
  releaseLine(sda);
  releaseLine(scl);
  uint8_t found = 0;
  for (uint8_t address = 8; address <= 0x77; ++address) {
    if (probeAddress(sda, scl, address)) {
      ++found;
      Serial.print(label);
      Serial.print(F(" ACK 0x"));
      Serial.println(address, HEX);
    }
  }
  Serial.print(label);
  Serial.print(F(" total "));
  Serial.println(found);
}

void setup() {
  Serial.begin(115200);
}

void loop() {
  Serial.println(F("LCD_SIGNAL_TEST_START"));
  releaseLine(A4);
  releaseLine(A5);
  delayMicroseconds(30);
  Serial.print(F("IDLE A4="));
  Serial.print(digitalRead(A4));
  Serial.print(F(" A5="));
  Serial.println(digitalRead(A5));
  pullLow(A4);
  delayMicroseconds(15);
  Serial.print(F("A5 with A4 low="));
  Serial.println(digitalRead(A5));
  releaseLine(A4);
  pullLow(A5);
  delayMicroseconds(15);
  Serial.print(F("A4 with A5 low="));
  Serial.println(digitalRead(A4));
  releaseLine(A5);

  Wire.begin();
  Wire.setWireTimeout(25000, true);
  uint8_t found = 0;
  for (uint8_t address = 8; address <= 0x77; ++address) {
    Wire.beginTransmission(address);
    if (Wire.endTransmission() == 0) {
      ++found;
      Serial.print(F("WIRE ACK 0x"));
      Serial.println(address, HEX);
    }
    if (Wire.getWireTimeoutFlag()) {
      Serial.println(F("WIRE TIMEOUT"));
      Wire.clearWireTimeoutFlag();
      break;
    }
  }
  Serial.print(F("WIRE total "));
  Serial.println(found);
  Wire.end();

  scanPins(F("A4-SDA A5-SCL"), A4, A5);
  scanPins(F("A5-SDA A4-SCL"), A5, A4);
  Serial.println(F("LCD_SIGNAL_TEST_END"));
  delay(3000);
}