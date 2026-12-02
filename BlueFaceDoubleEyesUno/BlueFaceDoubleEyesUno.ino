#include "FaceMedia.h"
#include "OpenDrainIli9341.h"

namespace {

constexpr uint16_t kNoEdge = 65535;
constexpr uint8_t kLineWidth = kStage * kEyeScale + 16;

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
  bool doubled = false;

  uint16_t next() const {
    if (!count) return kNoEdge;
    const uint8_t edge = pgm_read_byte(pending) >> 2;
    return x + (doubled ? edge * 2 : edge);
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
  bool doubled = false;
  Edges cached;

  Scanner() = default;

  Scanner(const Part &part, bool doubleSize) : doubled(doubleSize) {
    const GlyphEntry *entry = &kGlyphs[part.glyph];
    const uint8_t scale = doubled ? 2 : 1;
    top = part.y + pgm_read_byte(&entry->top) * scale;
    bottom = top + pgm_read_byte(&entry->height) * scale;
    pending = kGlyphData + pgm_read_word(&entry->offset);
    x = part.x;
  }

  Edges row(uint8_t y) {
    Edges edges;
    if (y >= top && y < bottom) {
      if (doubled && ((y - top) & 1)) return cached;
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
      edges.doubled = doubled;
      if (doubled) cached = edges;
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

void sendSpan(uint16_t left, uint16_t first, uint16_t end, uint8_t y, uint8_t rows, bool &newRow) {
  const uint8_t length = end - first;
  lcd.setRowSpan(first, y, length, newRow, rows);
  for (uint8_t i = 0; i < rows; ++i) lcd.writePixels(pixels + (first - left), length);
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
  // Each enlarged source row covers two LCD rows. If both poses align,
  // send the identical rows with one LCD address window.
  const uint8_t rows = after.doubled && (!before.pending || !((before.top ^ after.top) & 1)) ? 2 : 1;
  for (uint8_t y = top; y < bottom; y += rows) {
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
        sendSpan(left, first, lastDirty, y, rows, newRow);
        first = kNoEdge;
      }
      edge = next;
    }
    if (first != kNoEdge) sendSpan(left, first, lastDirty, y, rows, newRow);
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
  for (uint8_t i = 0; i < 3; ++i) {
    paintPart(Scanner(), Scanner(previous.parts[i], kEyeScale == 2 && i < 2));
  }
  lcd.endWrite();
  lcd.setDisplayEnabled(true);
  Serial.println(F("Blue face double eyes: 320x240 local animation ready"));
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
    const bool doubled = kEyeScale == 2 && i < 2;
    paintPart(Scanner(previous.parts[i], doubled), Scanner(current.parts[i], doubled));
    changed = true;
  }
  lcd.endWrite();
  previous = current;
  if (changed) ++updates;
  const uint32_t now = micros();
  if (now - start > peakDrawUs) peakDrawUs = now - start;
  if (static_cast<int32_t>(now - nextStep) >= 0) ++lateSteps;
  if (stepIndex == 0) {
    Serial.print(F("Blue face double eyes: updates="));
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
