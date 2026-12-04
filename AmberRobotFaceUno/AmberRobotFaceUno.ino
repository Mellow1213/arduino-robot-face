#include <Arduino.h>
#include <string.h>

#include "FaceMedia.h"
#include "OpenDrainIli9341.h"

namespace {

constexpr uint16_t kNoEdge = 65535;
constexpr uint8_t kLineWidth = kStage * kEyeScaleTwice / 2 + 16;
constexpr uint32_t kIdleDelayMs = 6000;
constexpr uint8_t kEventOrder[] = {0, 1, 0, 2};  // Blink, look left, blink, look right.
constexpr uint8_t kLoginClipCount = sizeof(kClips) / sizeof(kClips[0]) - kLoginClipFirst;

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
enum class FaceState : uint8_t { Sleeping, PasswordEntry, LoggedOut, LoggedIn, LogoutQueued, LoggingOut };
FaceState faceState = FaceState::Sleeping;
enum class PendingEvent : uint8_t { None, Typing, Login, Failure };
PendingEvent pendingEvent = PendingEvent::None;
bool blushEnabled = true;
uint8_t visibleBlush;
char modeCommand[sizeof("blush off")];
uint8_t commandSize;
bool discardCommand;
bool colorTestActive;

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

void paintPart(Scanner before, Scanner after, bool recolor) {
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

      if (a.color != b.color || (recolor && b.color != 0)) {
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

void drawBlush(uint8_t shade) {
  static_assert(kBlushWidth <= kLineWidth, "Blush row must fit the pixel buffer");
  const uint16_t blush = pgm_read_word(&kBlushPalette[shade]);
  for (const auto &origin : kBlushX) {
    lcd.setAddrWindow(pgm_read_word(&origin), kBlushY, kBlushWidth, kBlushHeight);
    for (uint8_t row = 0; row < kBlushHeight; ++row) {
      uint32_t mask = pgm_read_dword(&kBlushRows[row]);
      for (uint8_t col = 0; col < kBlushWidth; ++col, mask >>= 1) {
        pixels[col] = (mask & 1) ? blush : palette[0];
      }
      lcd.writePixels(pixels, kBlushWidth);
    }
  }
}

void drawStep(const Step &current) {
  const bool recolor = current.tint != previous.tint;
  if (recolor) {
    const uint16_t *colors = current.tint ? &kFailurePalettes[(current.tint - 1) * 4] : kPalette;
    memcpy_P(palette, colors, sizeof(palette));
  }
  const uint8_t blush = blushEnabled ? current.blush : 0;
  if (colorTestActive) {
    visibleBlush = blush;
    previous = current;
    return;
  }
  bool changed = false;
  for (uint8_t i = 0; i < 3; ++i) {
    if (!recolor && samePart(previous.parts[i], current.parts[i])) continue;
    if (!changed) lcd.startWrite();
    paintPart(Scanner(previous.parts[i], i < 2), Scanner(current.parts[i], i < 2), recolor);
    changed = true;
  }
  if (visibleBlush != blush) {
    if (!changed) lcd.startWrite();
    drawBlush(blush);
    visibleBlush = blush;
    changed = true;
  }
  if (changed) lcd.endWrite();
  previous = current;
}

void drawFace() {
  lcd.startWrite();
  fillRect(0, 0, 320, 240, palette[0]);
  for (const auto &entry : kChrome) {
    ChromeRect rect;
    memcpy_P(&rect, &entry, sizeof(rect));
    fillRect(rect.x, rect.y, rect.width, rect.height, rect.color);
  }
  for (uint8_t i = 0; i < 3; ++i) {
    paintPart(Scanner(), Scanner(previous.parts[i], i < 2), false);
  }
  if (visibleBlush) drawBlush(visibleBlush);
  lcd.endWrite();
}

void showColorTest() {
  constexpr uint16_t colors[] = {0x0000, 0xFFFF, 0xF800, 0x07E0, 0x001F};
  constexpr uint8_t bandWidth = 64;
  colorTestActive = true;
  lcd.startWrite();
  uint16_t x = 0;
  for (uint16_t color : colors) {
    fillRect(x, 0, bandWidth, 240, color);
    x += bandWidth;
  }
  lcd.endWrite();
  Serial.println(F("LCD colors (left to right): black white red green blue"));
}

void setBlushEnabled(bool enabled) {
  if (blushEnabled == enabled) return;
  blushEnabled = enabled;
  drawStep(previous);
}

void startClip(uint8_t index) {
  const Clip clip = readClip(index);
  stepIndex = clip.first;
  clipEnd = clip.end;
  nextStepAt = micros();
  playing = true;
}

bool isSigningOut() {
  return faceState == FaceState::LogoutQueued || faceState == FaceState::LoggingOut;
}

void startLogoutFarewell() {
  faceState = FaceState::LoggingOut;
  startClip(kLogoutFarewellClip);
  Serial.println(F("Logout_Farewell"));
}

void enterLoggedOut() {
  faceState = FaceState::LoggedOut;
  playing = false;
  nextEvent = 0;
  drawStep(readStep(0));
  idleStartedAt = millis();
  Serial.println(F("Logout_Idle"));
}

void setLoginState(bool login) {
  if (login) {
    if (faceState == FaceState::LoggedIn) return;
    if (isSigningOut() || (faceState == FaceState::PasswordEntry && playing)) {
      pendingEvent = PendingEvent::Login;
      return;
    }
    const bool waking = faceState == FaceState::Sleeping;
    faceState = FaceState::LoggedIn;
    randomSeed(micros());
    startClip(waking ? kWakeGreetingClip : kLoginGreetingClip);
    Serial.println(F("Login_Idle"));
  } else if (faceState == FaceState::LoggedIn) {
    if (playing) faceState = FaceState::LogoutQueued;
    else startLogoutFarewell();
  } else if (faceState == FaceState::PasswordEntry) {
    pendingEvent = PendingEvent::None;
    enterLoggedOut();
  }
}

void showLoginFailure() {
  if (isSigningOut() && pendingEvent == PendingEvent::Typing) {
    pendingEvent = PendingEvent::Failure;
    return;
  }
  if (faceState != FaceState::PasswordEntry) return;
  if (playing) {
    pendingEvent = PendingEvent::Failure;
    return;
  }
  startClip(kLoginFailureClip);
  Serial.println(F("Login_Failed"));
}

void beginPasswordEntry() {
  if (isSigningOut()) {
    if (pendingEvent == PendingEvent::None) pendingEvent = PendingEvent::Typing;
    return;
  }
  if (faceState == FaceState::LoggedIn || faceState == FaceState::PasswordEntry) return;
  const bool waking = faceState == FaceState::Sleeping;
  faceState = FaceState::PasswordEntry;
  if (waking) {
    startClip(kPasswordWakeClip);
  } else {
    playing = false;
    drawStep(readStep(0));
  }
  Serial.println(F("PasswordEntry"));
}

void readModeCommand() {
  while (Serial.available()) {
    const char next = Serial.read();
    if (next == '\n' || next == '\r') {
      if (!discardCommand && commandSize) {
        modeCommand[commandSize] = '\0';
        if (strcmp(modeCommand, "login") == 0) setLoginState(true);
        else if (strcmp(modeCommand, "logout") == 0) setLoginState(false);
        else if (strcmp(modeCommand, "typing") == 0) beginPasswordEntry();
        else if (strcmp(modeCommand, "fail") == 0) showLoginFailure();
        else if (strcmp(modeCommand, "blush on") == 0) setBlushEnabled(true);
        else if (strcmp(modeCommand, "blush off") == 0) setBlushEnabled(false);
        else if (strcmp(modeCommand, "colors") == 0) showColorTest();
        else if (strcmp(modeCommand, "face") == 0 && colorTestActive) {
          colorTestActive = false;
          drawFace();
        }
      }
      commandSize = 0;
      discardCommand = false;
    } else if (commandSize < sizeof(modeCommand) - 1) {
      modeCommand[commandSize++] = next;
    } else {
      discardCommand = true;
    }
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
  memcpy_P(palette, kPalette, sizeof(palette));
  previous = readStep(readClip(kWakeGreetingClip).first);
  lcd.begin();
  drawFace();
  lcd.setDisplayEnabled(true);
  Serial.println(F("Sleeping"));
  idleStartedAt = millis();
}

void loop() {
  readModeCommand();
  if (!playing) {
    if (faceState == FaceState::Sleeping || faceState == FaceState::PasswordEntry) return;
    if (millis() - idleStartedAt < kIdleDelayMs) return;
    uint8_t clipIndex;
    if (faceState == FaceState::LoggedIn) {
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
    if (faceState == FaceState::LogoutQueued) {
      startLogoutFarewell();
      return;
    }
    if (faceState == FaceState::LoggingOut) enterLoggedOut();
    const PendingEvent event = pendingEvent;
    pendingEvent = PendingEvent::None;
    if (event == PendingEvent::Login) {
      setLoginState(true);
      return;
    }
    if (event == PendingEvent::Typing) {
      beginPasswordEntry();
      return;
    }
    if (event == PendingEvent::Failure) {
      if (faceState == FaceState::LoggedOut) beginPasswordEntry();
      showLoginFailure();
      return;
    }
    idleStartedAt = millis();
    return;
  }

  const Step current = readStep(stepIndex++);
  nextStepAt += static_cast<uint32_t>(current.ticks) * kFramePeriodUs;
  drawStep(current);
}
