#include "FaceMedia.h"
#include "OpenDrainIli9341.h"

namespace {

constexpr uint16_t kNoEdge = 65535;
constexpr uint8_t kLineWidth = kStage + 16;

OpenDrainIli9341 lcd;
uint16_t pixels[kLineWidth];
uint16_t palette[4];
Step previous;
uint16_t stepIndex;
uint16_t updates;
uint16_t lateSteps;
uint32_t cycleStarted;
uint32_t nextStep;
uint32_t peakDrawUs;

struct Edges {
  const uint8_t *pending = nullptr;
  uint8_t count = 0;
  uint8_t x = 0;
  uint8_t color = 0;

  uint16_t next() const {
    return count ? static_cast<uint16_t>(x) + (pgm_read_byte(pending) >> 2) : kNoEdge;
  }

  void advance() {
    color = pgm_read_byte(pending++) & 3;
    --count;
  }
};

struct Scanner {
  const uint8_t *pending = nullptr;
  uint8_t top = 255;
  uint8_t bottom = 0;
  uint8_t x = 0;

  Scanner() = default;

  explicit Scanner(const Part &part) {
    const GlyphEntry *entry = &kGlyphs[part.glyph];
    top = part.y + pgm_read_byte(&entry->top);
    bottom = top + pgm_read_byte(&entry->height);
    pending = kGlyphData + pgm_read_word(&entry->offset);
    x = part.x;
  }

  Edges row(uint8_t y) {
    Edges edges;
    if (y >= top && y < bottom) {
      const uint8_t marker = pgm_read_byte(pending++);
      if (marker >= kSharedRow) {
        const uint16_t offset = pgm_read_word(kFrequentRowOffsets + (marker - kSharedRow));
        const uint8_t *shared = kFrequentRows + offset;
        edges.count = pgm_read_byte(shared);
        edges.pending = shared + 1;
      } else {
        edges.count = marker;
        edges.pending = pending;
        pending += marker;
      }
      edges.x = x;
    }
    return edges;
  }
};

Step readStep(uint16_t index) {
  Step result;
  memcpy_P(&result, &kSteps[index], sizeof(result));
  return result;
}

bool samePart(const Part &a, const Part &b) {
  return a.glyph == b.glyph && a.x == b.x && a.y == b.y;
}

void sendSpan(uint16_t left, uint16_t first, uint16_t end, uint8_t y, bool &newRow) {
  const uint8_t length = end - first;
  lcd.setRowSpan(first, y, length, newRow);
  lcd.writePixels(pixels + (first - left), length);
  newRow = false;
}

void paintRange(uint16_t left, uint16_t first, uint16_t end, uint8_t color) {
  uint16_t *pixel = pixels + (first - left);
  const uint16_t value = palette[color];
  for (uint16_t x = first; x < end; ++x) *pixel++ = value;
}

void paintPart(Scanner before, Scanner after) {
  const uint16_t left = before.pending ? min(before.x, after.x) : after.x;
  const uint8_t top = min(before.top, after.top);
  const uint8_t bottom = max(before.bottom, after.bottom);
  for (uint8_t y = top; y < bottom; ++y) {
    Edges a = before.row(y);
    Edges b = after.row(y);
    uint16_t aEdge = a.next();
    uint16_t bEdge = b.next();
    uint16_t edge = min(aEdge, bEdge);
    uint16_t first = kNoEdge;
    uint16_t lastDirty = 0;
    bool newRow = true;
    while (edge != kNoEdge) {
      if (aEdge == edge) {
        a.advance();
        aEdge = a.next();
      }
      if (bEdge == edge) {
        b.advance();
        bEdge = b.next();
      }
      const uint16_t next = min(aEdge, bEdge);
      if (next == kNoEdge) break;

      if (a.color != b.color) {
        if (first == kNoEdge) first = edge;
        lastDirty = next;
        paintRange(left, edge, next, b.color);
      } else if (first != kNoEdge && next - lastDirty <= 4) {
        paintRange(left, edge, next, b.color);
      } else if (first != kNoEdge) {
        sendSpan(left, first, lastDirty, y, newRow);
        first = kNoEdge;
      }
      edge = next;
    }
    if (first != kNoEdge) sendSpan(left, first, lastDirty, y, newRow);
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
  memcpy_P(palette, kPalette, sizeof(palette));
  previous = readStep(0);
  lcd.begin();
  lcd.startWrite();
  lcd.setAddrWindow(0, 0, 320, 240);
  for (uint16_t i = 0; i < 1200; ++i) lcd.writePixels(pixels, 64);
  for (const Part &part : previous.parts) paintPart(Scanner(), Scanner(part));
  lcd.endWrite();
  lcd.setDisplayEnabled(true);
  Serial.println(F("Blue face big eyes: 320x240 local animation ready"));
  cycleStarted = micros();
  nextStep = cycleStarted + static_cast<uint32_t>(previous.ticks) * kFramePeriodUs;
}

void loop() {
  const uint32_t start = micros();
  if (static_cast<int32_t>(start - nextStep) < 0) return;
  if (++stepIndex == sizeof(kSteps) / sizeof(kSteps[0])) stepIndex = 0;
  const Step current = readStep(stepIndex);
  nextStep += static_cast<uint32_t>(current.ticks) * kFramePeriodUs;

  lcd.startWrite();
  bool changed = false;
  for (uint8_t i = 0; i < 3; ++i) {
    if (samePart(previous.parts[i], current.parts[i])) continue;
    paintPart(Scanner(previous.parts[i]), Scanner(current.parts[i]));
    changed = true;
  }
  lcd.endWrite();
  previous = current;
  if (changed) ++updates;
  const uint32_t now = micros();
  if (now - start > peakDrawUs) peakDrawUs = now - start;
  if (static_cast<int32_t>(now - nextStep) >= 0) ++lateSteps;
  if (stepIndex == 0) {
    Serial.print(F("Blue face big eyes: updates="));
    Serial.print(updates);
    Serial.print(F(" cycle_us="));
    Serial.print(now - cycleStarted);
    Serial.print(F(" peak_draw_us="));
    Serial.print(peakDrawUs);
    Serial.print(F(" late="));
    Serial.println(lateSteps);
    updates = lateSteps = 0;
    peakDrawUs = 0;
    cycleStarted = now;
  }
}
