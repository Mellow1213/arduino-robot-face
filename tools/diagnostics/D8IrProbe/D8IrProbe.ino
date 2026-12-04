#define RAW_BUFFER_LENGTH 112
#include <IRremote.hpp>
#include <util/atomic.h>

constexpr uint8_t kIrPin = 8;
volatile uint16_t edgeCount;

ISR(PCINT0_vect) {
  ++edgeCount;
}

void printPin() {
  uint16_t count;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) { count = edgeCount; }
  Serial.print(F("D8 "));
  Serial.print(digitalRead(kIrPin));
  Serial.print(F(" EDGES "));
  Serial.println(count);
}

void setup() {
  Serial.begin(115200);
  IrReceiver.begin(kIrPin, DISABLE_LED_FEEDBACK);
  PCMSK0 = _BV(PCINT0);
  PCIFR = _BV(PCIF0);
  PCICR |= _BV(PCIE0);
  Serial.println(F("IR_DIAGNOSTIC_READY"));
  printPin();
}

void loop() {
  if (IrReceiver.decode()) {
    IrReceiver.printIRResultShort(&Serial);
    IrReceiver.resume();
  }

  if (Serial.available()) {
    switch (Serial.read()) {
      case 'p':
        printPin();
        break;
      case 'u':
        pinMode(kIrPin, INPUT_PULLUP);
        Serial.println(F("D8 PULLUP ON"));
        printPin();
        break;
      case 'i':
        pinMode(kIrPin, INPUT);
        Serial.println(F("D8 PULLUP OFF"));
        printPin();
        break;
    }
  }
}