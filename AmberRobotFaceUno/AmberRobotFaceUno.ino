#include <Arduino.h>
#include <string.h>

#include "FaceMedia.h"
#include "OpenDrainIli9341.h"

namespace {

constexpr uint16_t kNoEdge = 65535;
// Preview can jump between the widest-separated eye positions of any two clips.
constexpr uint8_t kLineWidth = kStage * kEyeScaleTwice / 2 + 22;
constexpr uint32_t kIdleDelayMs = 6000;
constexpr uint8_t kPiezoPin = 8;
constexpr uint8_t kCompletionClip = 1;
constexpr uint8_t kEventOrder[] = {0, 1, 0, 2};  // Blink, look left, blink, look right.
constexpr uint8_t kClipCount = sizeof(kClips) / sizeof(kClips[0]);
constexpr uint8_t kLoginClipCount = kClipCount - kLoginClipFirst;

uint8_t scaledEdge(uint8_t edge, bool enlarged) {
  return enlarged ? edge * kEyeScaleTwice / 2 : edge;
}

OpenDrainIli9341 lcd;
uint16_t pixels[kLineWidth];
uint16_t palette[4];
Step previous;
uint16_t stepIndex;
uint16_t clipEnd;
uint8_t nextEvent;
uint32_t idleStartedAt;
uint32_t nextStepAt;
bool playing;
bool loggedIn;
uint8_t previewClip;  // One-based clip ID, or zero during normal playback.
char serialCommand[sizeof("play 255")];
uint8_t commandSize;
bool discardCommand;

struct Edges {
  const uint8_t *pending = nullptr;
  uint8_t count = 0;
  uint8_t x = 0;
  uint8_t color = 0;
  bool enlarged = false;

  uint16_t next() const {
    if (!count) return kNoEdge;
    const uint8_t edge = pgm_read_byte(pending) >> 2;
    return x + scaledEdge(edge, enlarged);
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
  bool enlarged = false;
  uint8_t originY = 0;
  uint8_t sourceRow = 0;
  uint8_t rowEnd = 0;
  Edges cached;

  Scanner() = default;

  Scanner(const Part &part, bool scale) : enlarged(scale), originY(part.y) {
    const GlyphEntry *entry = &kGlyphs[part.glyph];
    sourceRow = pgm_read_byte(&entry->top);
    top = originY + scaledEdge(sourceRow, enlarged);
    bottom = originY + scaledEdge(sourceRow + pgm_read_byte(&entry->height), enlarged);
    rowEnd = top;
    pending = kGlyphData + pgm_read_word(&entry->offset);
    x = part.x;
  }

  Edges row(uint8_t y) {
    Edges edges;
    if (y >= top && y < bottom) {
      if (y < rowEnd) return cached;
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
      edges.enlarged = enlarged;
      cached = edges;
      rowEnd = originY + scaledEdge(++sourceRow, enlarged);
    }
    return edges;
  }

  uint8_t nextRowBoundary(uint8_t y, uint8_t limit) const {
    if (y < top) return min(top, limit);
    return y < bottom ? rowEnd : limit;
  }
};

Step readStep(uint16_t index) {
  Step result;
  memcpy_P(&result, &kSteps[index], sizeof(result));
  return result;
}

Clip readClip(uint8_t index) {
  Clip result;
  memcpy_P(&result, &kClips[index], sizeof(result));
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
  for (uint8_t y = top; y < bottom;) {
    Edges a = before.row(y);
    Edges b = after.row(y);
    // Until either source row changes, the entire band has the same pixels.
    const uint8_t nextRow = min(before.nextRowBoundary(y, bottom), after.nextRowBoundary(y, bottom));
    const uint8_t rows = nextRow - y;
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
    y = nextRow;
  }
}

void fillRect(uint16_t x, uint8_t y, uint16_t width, uint8_t height, uint16_t color) {
  constexpr uint8_t kChunk = 64;
  for (uint8_t i = 0; i < kChunk; ++i) pixels[i] = color;
  lcd.setAddrWindow(x, y, width, height);
  uint32_t remaining = static_cast<uint32_t>(width) * height;
  while (remaining >= kChunk) {
    lcd.writePixels(pixels, kChunk);
    remaining -= kChunk;
  }
  if (remaining) lcd.writePixels(pixels, remaining);
}

void drawStep(const Step &current) {
  bool changed = false;
  for (uint8_t i = 0; i < 3; ++i) {
    if (samePart(previous.parts[i], current.parts[i])) continue;
    if (!changed) lcd.startWrite();
    paintPart(Scanner(previous.parts[i], i < 2), Scanner(current.parts[i], i < 2));
    changed = true;
  }
  if (changed) lcd.endWrite();
  previous = current;
}

void startClip(uint8_t index) {
  const Clip clip = readClip(index);
  stepIndex = clip.first;
  clipEnd = clip.end;
  nextStepAt = micros();
  playing = true;
}

void drawIdleFace() {
  const uint8_t idleClip = loggedIn ? kLoginClipFirst : 0;
  drawStep(readStep(readClip(idleClip).first));
}

void cancelPreview() {
  if (previewClip == 0) return;
  Serial.print(F("Cancelled "));
  Serial.println(previewClip);
  previewClip = 0;
}

void playPreview(uint8_t clip) {
  cancelPreview();
  previewClip = clip;
  startClip(clip - 1);
  Serial.print(F("Playing "));
  Serial.println(clip);
}

void setLoginState(bool login) {
  if (login == loggedIn) return;
  cancelPreview();
  loggedIn = login;
  playing = false;
  if (login) randomSeed(micros());
  else nextEvent = 0;
  drawIdleFace();
  idleStartedAt = millis();
  Serial.println(login ? F("Login_Idle") : F("Logout_Idle"));
}

void handleSerialCommand(const char *command) {
  if (strcmp(command, "login") == 0) {
    setLoginState(true);
  } else if (strcmp(command, "logout") == 0) {
    setLoginState(false);
  } else if (strcmp(command, "clips") == 0) {
    Serial.print(F("Clips "));
    Serial.println(kClipCount);
  } else if (strcmp(command, "done") == 0) {
    playPreview(kCompletionClip);
    tone(kPiezoPin, 880, 80);
    Serial.println(F("Alert D8"));
  } else if (strncmp(command, "play ", 5) == 0) {
    char *end;
    const unsigned long requested = strtoul(command + 5, &end, 10);
    if (*end != '\0' || requested == 0 || requested > kClipCount) {
      Serial.println(F("Error invalid clip"));
      return;
    }

    playPreview(requested);
  }
}

void readSerialCommands() {
  while (Serial.available()) {
    const char next = Serial.read();
    if (next == '\n' || next == '\r') {
      if (!discardCommand && commandSize) {
        serialCommand[commandSize] = '\0';
        handleSerialCommand(serialCommand);
      }
      commandSize = 0;
      discardCommand = false;
    } else if (commandSize < sizeof(serialCommand) - 1) {
      serialCommand[commandSize++] = next;
    } else {
      discardCommand = true;
    }
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
  pinMode(kPiezoPin, OUTPUT);
  digitalWrite(kPiezoPin, LOW);
  memcpy_P(palette, kPalette, sizeof(palette));
  previous = readStep(0);
  lcd.begin();
  lcd.startWrite();
  fillRect(0, 0, 320, 240, palette[0]);
  for (const auto &entry : kChrome) {
    ChromeRect rect;
    memcpy_P(&rect, &entry, sizeof(rect));
    fillRect(rect.x, rect.y, rect.width, rect.height, rect.color);
  }
  for (uint8_t i = 0; i < 3; ++i) {
    paintPart(Scanner(), Scanner(previous.parts[i], i < 2));
  }
  lcd.endWrite();
  lcd.setDisplayEnabled(true);
  Serial.println(F("Logout_Idle"));
  idleStartedAt = millis();
}

void loop() {
  readSerialCommands();
  if (!playing) {
    if (millis() - idleStartedAt < kIdleDelayMs) return;
    uint8_t clipIndex;
    if (loggedIn) {
      clipIndex = kLoginClipFirst + random(kLoginClipCount);
    } else {
      clipIndex = kEventOrder[nextEvent];
      nextEvent = (nextEvent + 1) % sizeof(kEventOrder);
    }
    startClip(clipIndex);
  }

  const uint32_t now = micros();
  if (static_cast<int32_t>(now - nextStepAt) < 0) return;
  if (stepIndex == clipEnd) {
    playing = false;
    if (previewClip != 0) {
      drawIdleFace();
      Serial.print(F("Played "));
      Serial.println(previewClip);
      previewClip = 0;
    }
    idleStartedAt = millis();
    return;
  }

  const Step current = readStep(stepIndex++);
  nextStepAt += static_cast<uint32_t>(current.ticks) * kFramePeriodUs;
  drawStep(current);
}
