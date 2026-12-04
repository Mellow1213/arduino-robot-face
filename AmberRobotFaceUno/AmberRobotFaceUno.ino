#include <Arduino.h>
#include <avr/interrupt.h>
#include <string.h>
#include <util/atomic.h>

#include "FaceMedia.h"
#include "OpenDrainIli9341.h"
#include "OpenAILogo.h"

namespace {

constexpr uint16_t kNoEdge = 65535;
constexpr uint8_t kOpenAILogoX = (320 - kOpenAILogoSize) / 2;
constexpr uint8_t kOpenAILogoY = (240 - kOpenAILogoSize) / 2;
constexpr uint16_t kOpenAIFadeCycleMs = 975;
constexpr uint8_t kOpenAIFadeCount = 2;
const uint8_t kOpenAIFadeOpacity[] PROGMEM = {24, 82, 150, 218, 255, 232, 172, 102, 38, 0};
// Direct preview jumps can cross the full 22-pixel range of eye positions.
constexpr uint8_t kLineWidth = kStage * kEyeScaleTwice / 2 + 22;
constexpr uint32_t kIdleDelayMs = 6000;
constexpr uint8_t kPiezoPin = 9;  // Uno OC1A
constexpr uint8_t kVolumePin = A0;
constexpr uint8_t kCompletionClip = 1;
constexpr uint16_t kAlertHz = 1760;
constexpr uint16_t kAlertSampleRate = 8000;
constexpr uint16_t kAlertSamples = kAlertSampleRate * 140UL / 1000;
constexpr uint16_t kPhaseIncrement = (kAlertHz * 65536UL + kAlertSampleRate / 2) / kAlertSampleRate;
constexpr uint8_t kRampSamples = 32;
constexpr uint8_t kMinAlertAmplitude = 76;
constexpr uint8_t kMaxAlertAmplitude = 255;
constexpr uint16_t kBoostStart = 640;
constexpr uint16_t kMuteThreshold = 8;

const uint8_t kAlertWave[] PROGMEM = {
  128, 152, 176, 198, 218, 234, 245, 253, 255, 253, 245, 234, 218, 198, 176, 152,
  128, 103, 79, 57, 37, 21, 10, 2, 0, 2, 10, 21, 37, 57, 79, 103
};

volatile uint16_t alertRemaining;
volatile uint16_t alertPhase;
volatile uint8_t alertAmplitude;
volatile uint8_t alertSquareMix;
constexpr uint8_t kEventOrder[] = {0, 1, 0, 2};  // Blink, look left, blink, look right.
constexpr uint8_t kClipCount = sizeof(kClipOffsets) / sizeof(kClipOffsets[0]) - 1;
constexpr uint8_t kLoginClipCount = kClipCount - kLoginClipFirst;
constexpr uint8_t kFirstLoginMotionId = 4;
constexpr uint8_t kFirstTransitionId = kFirstLoginMotionId + kLoginClipCount;

uint8_t scaledEdge(uint8_t edge, bool enlarged) {
  return enlarged ? edge * kEyeScaleTwice / 2 : edge;
}

OpenDrainIli9341 lcd;
uint16_t pixels[kLineWidth];
uint16_t palette[4];
Step previous;
const uint8_t *stepCursor;
const uint8_t *clipEnd;
bool firstStepPending;
uint8_t nextEvent;
uint32_t idleStartedAt;
uint32_t nextStepAt;
bool playing;
enum class FaceState : uint8_t {
  Sleeping, PasswordEntry, LoginFailed, LoggedOut, LoggedIn, LogoutQueued, LoggingOut
};
enum class LoginResult : uint8_t { None, Success, Failure };
FaceState faceState = FaceState::Sleeping;
bool modeTransition;
LoginResult pendingResult;
bool typingAfterLogout;
bool blushEnabled = true;
uint8_t visibleBlush;
uint8_t previewClip;
uint8_t queuedPreview;
bool queuedAlert;
char serialCommand[sizeof("login success")];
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
  const uint8_t *afterSequence = nullptr;
  uint8_t sequenceEndRow = 0;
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
      uint8_t marker = pgm_read_byte(pending++);
      if (marker == kRowSequence) {
        const uint8_t id = pgm_read_byte(pending++);
        afterSequence = pending;
        pending = kRowSequences + pgm_read_word(&kRowSequenceOffsets[id]);
        sequenceEndRow = sourceRow + pgm_read_byte(pending++);
        marker = pgm_read_byte(pending++);
      }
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
      if (sourceRow == sequenceEndRow) pending = afterSequence;
    }
    return edges;
  }

  uint8_t nextRowBoundary(uint8_t y, uint8_t limit) const {
    if (y < top) return min(top, limit);
    return y < bottom ? rowEnd : limit;
  }
};

const uint8_t *clipData(uint8_t index) {
  return kStepData + pgm_read_word(&kClipOffsets[index]);
}

Step firstPose(uint8_t clip) {
  static_assert(sizeof(Step) == 12, "Packed steps require twelve byte-sized fields");
  Step result;
  memcpy_P(&result, clipData(clip), sizeof(result));
  return result;
}

Step readNextStep() {
  Step result;
  if (firstStepPending) {
    memcpy_P(&result, stepCursor, sizeof(result));
    stepCursor += sizeof(result);
    firstStepPending = false;
    return result;
  }
  result = previous;
  const uint16_t record = pgm_read_word(stepCursor);
  stepCursor += 2;
  result.ticks = record >> 11;
  if (result.ticks == 0) result.ticks = pgm_read_byte(stepCursor++);
  uint8_t *fields = reinterpret_cast<uint8_t *>(&result);
  for (uint16_t mask = record & 0x07FF; mask; mask >>= 1) {
    ++fields;
    if (mask & 1) *fields = pgm_read_byte(stepCursor++);
  }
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
  const uint16_t left = before.pending && after.pending ? min(before.x, after.x)
                                                        : before.pending ? before.x : after.x;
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

uint16_t blendLogoColor(uint16_t base, uint16_t ink, uint8_t opacity) {
  const uint8_t remaining = 255 - opacity;
  const uint16_t r = ((base >> 11) * remaining + (ink >> 11) * opacity + 127) / 255;
  const uint16_t g = (((base >> 5) & 63) * remaining + ((ink >> 5) & 63) * opacity + 127) / 255;
  const uint16_t b = ((base & 31) * remaining + (ink & 31) * opacity + 127) / 255;
  return (r << 11) | (g << 5) | b;
}

void drawOpenAILogo(uint8_t opacity) {
  static_assert(kOpenAILogoMaxSpan <= kLineWidth, "Logo span must fit the pixel buffer");
  const uint16_t base = palette[0];
  const uint16_t shades[] = {base, blendLogoColor(base, 0x5AAA, opacity),
                            blendLogoColor(base, 0xAD55, opacity),
                            blendLogoColor(base, 0xFFFF, opacity)};
  const uint8_t *source = kOpenAILogoRuns;
  for (uint8_t row = 0; row < kOpenAILogoSize; ++row) {
    const uint8_t spans = pgm_read_byte(source++);
    for (uint8_t span = 0; span < spans; ++span) {
      const uint8_t x = pgm_read_byte(source++);
      uint8_t width = 0;
      uint8_t run;
      do {
        run = pgm_read_byte(source++);
        const uint8_t end = width + ((run >> 2) & 31) + 1;
        const uint16_t color = shades[run & 3];
        while (width < end) pixels[width++] = color;
      } while (!(run & 0x80));
      lcd.setRowSpan(kOpenAILogoX + x, kOpenAILogoY + row, width, span == 0, 1);
      lcd.writePixels(pixels, width);
    }
  }
}

void fadeCodexCompletion() {
  const uint32_t pausedUs = micros();
  const uint32_t pausedMs = millis();
  lcd.startWrite();
  for (uint8_t part = 0; part < 3; ++part) {
    paintPart(Scanner(previous.parts[part], part < 2), Scanner(), false);
  }
  if (visibleBlush) drawBlush(0);
  lcd.endWrite();

  // Repaint only the logo and keep frame deadlines independent of LCD transfer time.
  const uint32_t fadeStartedAt = millis();
  constexpr uint8_t framesPerCycle = sizeof(kOpenAIFadeOpacity);
  constexpr uint8_t frames = framesPerCycle * kOpenAIFadeCount;
  for (uint8_t frame = 0; frame <= frames; ++frame) {
    const uint16_t due = frame * kOpenAIFadeCycleMs / framesPerCycle;
    const uint32_t elapsed = millis() - fadeStartedAt;
    if (elapsed < due) delay(due - elapsed);
    if (frame == frames) break;
    const uint8_t opacity = pgm_read_byte(&kOpenAIFadeOpacity[frame % framesPerCycle]);
    if (opacity && elapsed >= (frame + 1) * kOpenAIFadeCycleMs / framesPerCycle) continue;
    lcd.startWrite();
    drawOpenAILogo(opacity);
    lcd.endWrite();
  }

  lcd.startWrite();
  for (uint8_t part = 0; part < 3; ++part) {
    paintPart(Scanner(), Scanner(previous.parts[part], part < 2), false);
  }
  if (visibleBlush) drawBlush(visibleBlush);
  lcd.endWrite();

  if (playing) nextStepAt += micros() - pausedUs;
  else idleStartedAt += millis() - pausedMs;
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
  stepCursor = clipData(index);
  clipEnd = clipData(index + 1);
  firstStepPending = true;
  nextStepAt = micros();
  playing = true;
}

void drawIdleFace() {
  uint8_t clip = 0;
  if (faceState == FaceState::Sleeping) clip = kWakeGreetingClip;
  else if (faceState == FaceState::LoggedIn) clip = kLoginClipFirst;
  drawStep(firstPose(clip));
}

void setupAlertAudio() {
  pinMode(kPiezoPin, OUTPUT);
  digitalWrite(kPiezoPin, LOW);
  pinMode(kVolumePin, INPUT);

  // Timer1 produces a 62.5 kHz PWM carrier on D9.
  TCCR1B = 0;
  TCCR1A = _BV(WGM10);
  OCR1A = 0;
  TCCR1B = _BV(WGM12) | _BV(CS10);

  // Timer2 updates the PWM duty at the audio sample rate.
  TCCR2B = 0;
  TCCR2A = _BV(WGM21);
  OCR2A = F_CPU / 8 / kAlertSampleRate - 1;
  TCCR2B = _BV(CS21);
}

void renderAlertSample() {
  const uint16_t remaining = alertRemaining;
  const uint16_t elapsed = kAlertSamples - remaining;
  const uint16_t ramp = min(min(elapsed, remaining - 1U), static_cast<uint16_t>(kRampSamples));
  const uint8_t level = (static_cast<uint16_t>(alertAmplitude) * ramp) / kRampSamples;
  const uint8_t sine = pgm_read_byte(kAlertWave + (alertPhase >> 11));
  const uint8_t square = (alertPhase & 0x8000U) == 0 ? 255 : 0;
  const uint8_t mix = alertSquareMix;
  const uint16_t mixed = static_cast<uint16_t>(sine) * (255 - mix) +
      static_cast<uint16_t>(square) * mix;
  const uint8_t wave = (mixed + 127) / 255;
  OCR1A = (static_cast<uint16_t>(level) * wave) >> 8;
  alertPhase += kPhaseIncrement;

  if (--alertRemaining == 0) {
    TIMSK2 &= ~_BV(OCIE2A);
    TCCR1A &= ~_BV(COM1A1);
  }
}

void playCompletionSound() {
  uint16_t total = 0;
  for (uint8_t i = 0; i < 4; ++i) total += analogRead(kVolumePin);
  const uint16_t knob = (total + 2) / 4;
  // Keep mute at the end stop, then start at a usable low amplitude.
  const uint8_t amplitude = knob <= kMuteThreshold ? 0 :
      map(knob, kMuteThreshold + 1, 1023, kMinAlertAmplitude, kMaxAlertAmplitude);
  // Blend toward a square wave near the top of the dial to raise the fundamental.
  const uint8_t squareMix = knob > kBoostStart ? map(knob, kBoostStart, 1023, 0, 255) : 0;

  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    TIMSK2 &= ~_BV(OCIE2A);
    TCCR1A &= ~_BV(COM1A1);
    OCR1A = 0;
    alertPhase = 0;
    alertAmplitude = amplitude;
    alertSquareMix = squareMix;
    alertRemaining = amplitude == 0 ? 0 : kAlertSamples;
    if (alertRemaining != 0) {
      TCCR1A |= _BV(COM1A1);
      TCNT2 = 0;
      TIFR2 = _BV(OCF2A);
      TIMSK2 |= _BV(OCIE2A);
    }
  }

  const uint8_t percent = (static_cast<uint16_t>(amplitude) * 100 + kMaxAlertAmplitude / 2) /
      kMaxAlertAmplitude;
  Serial.print(F("Alert D9 "));
  Serial.print(percent);
  Serial.print(F("% A0="));
  Serial.println(knob);
}

uint8_t clipIndexForPreview(uint8_t id) {
  // Preserve the playback IDs used by existing saved animation names.
  if (id < kFirstLoginMotionId) return id - 1;
  if (id < kFirstTransitionId) return kLoginClipFirst + id - kFirstLoginMotionId;
  return kLoginGreetingClip + id - kFirstTransitionId;
}

void cancelPreview() {
  const uint8_t cancelled = previewClip != 0 ? previewClip : queuedPreview;
  if (cancelled != 0) {
    Serial.print(F("Cancelled "));
    Serial.println(cancelled);
  }
  previewClip = 0;
  queuedPreview = 0;
  queuedAlert = false;
}

void playPreview(uint8_t id, bool alert) {
  Serial.print(F("Playing "));
  Serial.println(id);
  if (alert) {
    playCompletionSound();
    if (!colorTestActive) fadeCodexCompletion();
    Serial.print(F("Played "));
    Serial.println(id);
  } else {
    previewClip = id;
    startClip(clipIndexForPreview(id));
  }
}

void requestPreview(uint8_t id, bool alert) {
  cancelPreview();
  if (modeTransition) {
    queuedPreview = id;
    queuedAlert = alert;
    Serial.print(F("Queued "));
    Serial.println(id);
  } else {
    playPreview(id, alert);
  }
}

void startLoginGreeting() {
  const bool waking = faceState == FaceState::Sleeping;
  faceState = FaceState::LoggedIn;
  randomSeed(micros());
  modeTransition = true;
  startClip(waking ? kWakeGreetingClip : kLoginGreetingClip);
  Serial.println(F("Login_Idle"));
}

void startLoginResult(LoginResult result) {
  if (result == LoginResult::Success) {
    startLoginGreeting();
  } else {
    faceState = FaceState::LoginFailed;
    modeTransition = true;
    startClip(kLoginFailureClip);
    Serial.println(F("Login_Failed"));
  }
}

bool isSigningOut() {
  return faceState == FaceState::LogoutQueued || faceState == FaceState::LoggingOut;
}

void startLogoutFarewell() {
  faceState = FaceState::LoggingOut;
  modeTransition = true;
  startClip(kLogoutFarewellClip);
  Serial.println(F("Logout_Farewell"));
}

void enterLoggedOut() {
  faceState = FaceState::LoggedOut;
  playing = false;
  modeTransition = false;
  nextEvent = 0;
  drawIdleFace();
  idleStartedAt = millis();
  Serial.println(F("Logout_Idle"));
}

void logout() {
  if (faceState == FaceState::LoggedOut || isSigningOut()) return;
  pendingResult = LoginResult::None;
  if (faceState == FaceState::LoggedIn) {
    if (playing) {
      faceState = FaceState::LogoutQueued;
      modeTransition = true;
    } else {
      startLogoutFarewell();
    }
    return;
  }
  cancelPreview();
  enterLoggedOut();
}

void beginPasswordEntry() {
  if (isSigningOut()) {
    if (pendingResult == LoginResult::None) typingAfterLogout = true;
    return;
  }
  if (faceState == FaceState::LoggedIn || faceState == FaceState::PasswordEntry) return;
  pendingResult = LoginResult::None;
  cancelPreview();
  const bool waking = faceState == FaceState::Sleeping;
  faceState = FaceState::PasswordEntry;
  modeTransition = waking;
  if (waking) {
    startClip(kPasswordWakeClip);
  } else {
    playing = false;
    drawIdleFace();
  }
  Serial.println(F("PasswordEntry"));
}

void requestLoginResult(LoginResult result) {
  if (isSigningOut()) {
    if (result == LoginResult::Success) {
      typingAfterLogout = false;
      pendingResult = result;
    } else if (typingAfterLogout && pendingResult == LoginResult::None) {
      pendingResult = result;
    }
    return;
  }
  if (faceState == FaceState::LoggedIn) return;
  if (result == LoginResult::Failure && faceState == FaceState::Sleeping) {
    beginPasswordEntry();
  }
  if (modeTransition) {
    pendingResult = result;
    return;
  }
  cancelPreview();
  startLoginResult(result);
}

void handleSerialCommand(const char *command) {
  if (strcmp(command, "login") == 0 || strcmp(command, "login success") == 0) {
    requestLoginResult(LoginResult::Success);
  } else if (strcmp(command, "login fail") == 0 || strcmp(command, "fail") == 0) {
    requestLoginResult(LoginResult::Failure);
  } else if (strcmp(command, "logout") == 0) {
    logout();
  } else if (strcmp(command, "typing") == 0) {
    beginPasswordEntry();
  } else if (strcmp(command, "blush on") == 0) {
    setBlushEnabled(true);
  } else if (strcmp(command, "blush off") == 0) {
    setBlushEnabled(false);
  } else if (strcmp(command, "colors") == 0) {
    showColorTest();
  } else if (strcmp(command, "face") == 0 && colorTestActive) {
    colorTestActive = false;
    drawFace();
  } else if (strcmp(command, "clips") == 0) {
    Serial.print(F("Clips "));
    Serial.println(kClipCount);
    Serial.println(F("LoginResults"));
  } else if (strcmp(command, "done") == 0) {
    requestPreview(kCompletionClip, true);
  } else if (strncmp(command, "play ", 5) == 0) {
    char *end;
    const unsigned long requested = strtoul(command + 5, &end, 10);
    if (*end != '\0' || requested == 0 || requested > kClipCount) {
      Serial.println(F("Error invalid clip"));
      return;
    }
    requestPreview(requested, false);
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

void finishPlayback() {
  playing = false;
  if (previewClip != 0) {
    if (faceState != FaceState::LogoutQueued) drawIdleFace();
    Serial.print(F("Played "));
    Serial.println(previewClip);
    previewClip = 0;
  }
  if (faceState == FaceState::LogoutQueued) {
    startLogoutFarewell();
    return;
  }
  if (modeTransition) {
    modeTransition = false;
    const LoginResult result = pendingResult;
    pendingResult = LoginResult::None;
    if (faceState == FaceState::LoggingOut) {
      enterLoggedOut();
      if (typingAfterLogout) beginPasswordEntry();
      typingAfterLogout = false;
    }
    if (result != LoginResult::None) {
      startLoginResult(result);
      return;
    }
    drawIdleFace();
    if (queuedPreview != 0) {
      const uint8_t id = queuedPreview;
      const bool alert = queuedAlert;
      queuedPreview = 0;
      queuedAlert = false;
      idleStartedAt = millis();
      playPreview(id, alert);
      return;
    }
  }
  idleStartedAt = millis();
}

}  // namespace

ISR(TIMER2_COMPA_vect) {
  renderAlertSample();
}

void setup() {
  Serial.begin(115200);
  setupAlertAudio();
  memcpy_P(palette, kPalette, sizeof(palette));
  previous = firstPose(kWakeGreetingClip);
  lcd.begin();
  drawFace();
  lcd.setDisplayEnabled(true);
  Serial.println(F("Sleeping"));
  idleStartedAt = millis();
}

void loop() {
  readSerialCommands();
  if (!playing) {
    if (faceState != FaceState::LoggedOut && faceState != FaceState::LoggedIn) return;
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
  if (stepCursor == clipEnd) {
    finishPlayback();
    return;
  }

  const Step current = readNextStep();
  nextStepAt += static_cast<uint32_t>(current.ticks) * kFramePeriodUs;
  drawStep(current);
}
