#include <Arduino.h>
#include <avr/interrupt.h>
#include <string.h>
#include <util/atomic.h>
#include "GameLcd.h"
#define IR_RECEIVE_PIN 8
#include <TinyIRReceiver.hpp>

#include "FaceMedia.h"
#include "OpenDrainIli9341.h"

namespace {

constexpr uint16_t kNoEdge = 65535;
// Direct preview jumps can cross the full 22-pixel range of eye positions.
constexpr uint8_t kLineWidth = kStage * kEyeScaleTwice / 2 + 22;
constexpr uint32_t kIdleDelayMs = 6000;
constexpr uint32_t kSleepDelayMs = 15000;
constexpr uint8_t kPiezoPin = 9;  // Uno OC1A
constexpr uint8_t kVolumePin = A0;
constexpr uint8_t kCompletionClip = 1;
constexpr uint16_t kAlertSampleRate = 8000;
constexpr uint16_t alertPhaseIncrement(uint16_t hz) {
  return (hz * 65536UL + kAlertSampleRate / 2) / kAlertSampleRate;
}

constexpr uint16_t alertSamples(uint16_t ms) {
  return kAlertSampleRate * static_cast<uint32_t>(ms) / 1000;
}

struct AlertNote { uint16_t increment, samples; };
enum class AlertSound : uint8_t { LoginFailure, Completion };

const AlertNote kFailureSound[] PROGMEM = {
  {alertPhaseIncrement(1760), alertSamples(140)}
};

const AlertNote kCompletionSound[] PROGMEM = {
  {alertPhaseIncrement(1320), alertSamples(75)},
  {0, alertSamples(40)},
  {alertPhaseIncrement(1760), alertSamples(100)}
};
constexpr uint8_t kRampSamples = 32;
constexpr uint8_t kMinAlertAmplitude = 76;
constexpr uint8_t kMaxAlertAmplitude = 255;
constexpr uint16_t kBoostStart = 640;
constexpr uint16_t kMuteThreshold = 8;

const uint8_t kAlertWave[] PROGMEM = {
  128, 152, 176, 198, 218, 234, 245, 253, 255, 253, 245, 234, 218, 198, 176, 152,
  128, 103, 79, 57, 37, 21, 10, 2, 0, 2, 10, 21, 37, 57, 79, 103
};

const AlertNote * volatile nextAlertNote;
volatile uint8_t alertNotesLeft;
volatile uint16_t alertRemaining;
volatile uint16_t alertNoteLength;
volatile uint16_t alertIncrement;
volatile uint16_t alertPhase;
volatile uint8_t alertAmplitude;
volatile uint8_t alertSquareMix;
constexpr uint8_t kEventOrder[] = {0, 1, 0, 2};  // Blink, look left, blink, look right.
constexpr uint8_t kClipCount = sizeof(kClips) / sizeof(kClips[0]);
constexpr uint8_t kLoginClipCount = kClipCount - kLoginClipFirst;
constexpr uint8_t kFirstLoginMotionId = 4;
constexpr uint8_t kFirstTransitionId = kFirstLoginMotionId + kLoginClipCount;
constexpr uint8_t kSleepPlaybackId = kClipCount + 1;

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
uint32_t loggedOutAt;
uint32_t nextStepAt;
bool playing;
uint8_t activePlaybackId;
uint8_t reportedPlaybackId;
char reportedPlaybackKind;
uint8_t gamePose;
uint8_t shownGamePose;
enum class FaceState : uint8_t { Sleeping, PasswordEntry, LoginFailed, LoggedOut, LoggedIn, LoggingOut, FallingAsleep };
enum class LoginAction : uint8_t { None, Typing, Success, Failure };
FaceState faceState = FaceState::Sleeping;
bool modeTransition;
bool logoutPending;
LoginAction pendingAction;
bool blushEnabled = true;
uint8_t visibleBlush;
uint8_t previewClip;
uint8_t queuedPreview;
bool queuedAlert;
char serialCommand[sizeof("login success")];
uint8_t commandSize;
bool discardCommand;

uint8_t glyphRows[2][kMaximumGlyphLength];
uint8_t glyphScratch[kMaximumGlyphLength];

struct GlyphBits {
  const uint8_t *next;
  uint8_t buffer;
  uint8_t remaining;

  uint8_t read(uint8_t count) {
    uint8_t value = 0;
    do {
      if (remaining == 0) {
        buffer = pgm_read_byte(next++);
        remaining = 8;
      }
      value = (value << 1) | (buffer >> 7);
      buffer <<= 1;
      --remaining;
    } while (--count);
    return value;
  }
};

const uint8_t *glyphStart(uint8_t index) {
  return kGlyphData + (index < sizeof(kGlyphs) / sizeof(kGlyphs[0])
      ? pgm_read_word(&kGlyphs[index].offset) : sizeof(kGlyphData));
}

void loadGlyph(uint8_t index, uint8_t *output) {
  uint8_t chain[kMaximumGlyphDepth];
  uint8_t depth = 0;
  while (pgm_read_byte(kGlyphBase + index) != 255) {
    chain[depth++] = index;
    index = pgm_read_byte(kGlyphBase + index);
  }
  const uint8_t *start = glyphStart(index);
  uint8_t length = glyphStart(index + 1) - start;
  memcpy_P(output, start, length);

  uint8_t *base = output;
  uint8_t *target = glyphScratch;
  while (depth != 0) {
    index = chain[--depth];
    const uint8_t *end = glyphStart(index + 1);
    GlyphBits bits = {glyphStart(index), 0, 0};
    length = 0;
    while (bits.next != end || bits.buffer != 0) {
      const uint8_t kind = !bits.read(1) ? 0 : !bits.read(1) ? 1 : !bits.read(1) ? 2 : 3;
      uint8_t run = bits.read(3);
      if (run == 7) run += bits.read(6);
      run += kind < 2 ? 1 : 2;
      if (kind == 0) {
        for (uint8_t i = 0; i < run; ++i) target[length + i] = bits.read(8);
      } else {
        uint8_t offset = length;
        if (kind == 2) {
          const uint8_t delta = bits.read(3);
          offset += delta - (delta >= 4 ? 3 : 4);
        } else if (kind == 3) {
          offset = bits.read(7);
        }
        memcpy(target + length, base + offset, run);
      }
      length += run;
    }
    uint8_t *previous = base;
    base = target;
    target = previous;
  }
  if (base != output) memcpy(output, base, length);
}

struct Edges {
  const uint8_t *pending = nullptr;
  uint8_t count = 0;
  uint8_t x = 0;
  uint8_t color = 0;
  bool enlarged = false;
  bool inFlash = false;

  uint8_t current() const {
    return inFlash ? pgm_read_byte(pending) : *pending;
  }

  uint16_t next() const {
    if (!count) return kNoEdge;
    const uint8_t edge = current() >> 2;
    return x + scaledEdge(edge, enlarged);
  }

  void advance() {
    color = current() & 3;
    ++pending;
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

  Scanner(const Part &part, bool scale, uint8_t *rows) : enlarged(scale), originY(part.y) {
    const GlyphEntry *entry = &kGlyphs[part.glyph];
    sourceRow = pgm_read_byte(&entry->top);
    top = originY + scaledEdge(sourceRow, enlarged);
    bottom = originY + scaledEdge(sourceRow + pgm_read_byte(&entry->height), enlarged);
    rowEnd = top;
    loadGlyph(part.glyph, rows);
    pending = rows;
    x = part.x;
  }

  Edges row(uint8_t y) {
    Edges edges;
    if (y >= top && y < bottom) {
      if (y < rowEnd) return cached;
      const uint8_t marker = *pending++;
      if (marker >= kSharedRow) {
        const uint16_t offset = pgm_read_word(kFrequentRowOffsets + (marker - kSharedRow));
        const uint8_t *shared = kFrequentRows + offset;
        edges.count = pgm_read_byte(shared);
        edges.pending = shared + 1;
        edges.inFlash = true;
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
  static_assert(sizeof(Step) == 11, "Packed frame layout");
  Step result;
  uint8_t *frame = reinterpret_cast<uint8_t *>(&result);
  const uint8_t *delta = kFrameDeltas + pgm_read_word(&kFrameBlockOffsets[index / 16]);
  memcpy_P(frame, delta, sizeof(result));
  delta += sizeof(result);
  for (uint8_t remaining = index % 16; remaining != 0; --remaining) {
    uint16_t mask = pgm_read_byte(delta++);
    if (mask & 128) mask = (mask & 127) | (static_cast<uint16_t>(pgm_read_byte(delta++)) << 7);
    for (uint8_t field = 0; mask != 0; ++field, mask >>= 1) {
      if (mask & 1) frame[field] = pgm_read_byte(delta++);
    }
  }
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
  bool changed = false;
  for (uint8_t i = 0; i < 3; ++i) {
    if (!recolor && samePart(previous.parts[i], current.parts[i])) continue;
    if (!changed) lcd.startWrite();
    paintPart(Scanner(previous.parts[i], i < 2, glyphRows[0]),
              Scanner(current.parts[i], i < 2, glyphRows[1]), recolor);
    changed = true;
  }
  const uint8_t idleBlush = faceState == FaceState::LoggedIn ? 1 : 0;
  const uint8_t blush = blushEnabled ? max(current.blush, idleBlush) : 0;
  if (visibleBlush != blush) {
    if (!changed) lcd.startWrite();
    drawBlush(blush);
    visibleBlush = blush;
    changed = true;
  }
  if (changed) lcd.endWrite();
  previous = current;
}

void setBlushEnabled(bool enabled) {
  if (blushEnabled == enabled) return;
  blushEnabled = enabled;
  drawStep(previous);
}

uint8_t playbackIdForClip(uint8_t index) {
  if (index < kLoginGreetingClip) return index + 1;
  if (index < kLoginClipFirst) return kFirstTransitionId + index - kLoginGreetingClip;
  return kFirstLoginMotionId + index - kLoginClipFirst;
}

void startClip(uint8_t index) {
  const Clip clip = readClip(index);
  shownGamePose = 0;
  activePlaybackId = playbackIdForClip(index);
  stepIndex = clip.first;
  clipEnd = clip.end;
  nextStepAt = micros();
  playing = true;
}

// B: base pose, I: idle, T: transition, P: preview, G: game pose.
void reportPlayback() {
  const uint8_t id = playing ? activePlaybackId : shownGamePose;
  char kind = shownGamePose ? 'G' : 'B';
  if (playing) {
    if (previewClip != 0) kind = 'P';
    else if (modeTransition) kind = 'T';
    else kind = 'I';
  }
  if (kind == reportedPlaybackKind && id == reportedPlaybackId) return;

  reportedPlaybackKind = kind;
  reportedPlaybackId = id;
  Serial.print(F("Playback "));
  Serial.print(kind);
  Serial.print(' ');
  Serial.println(id);
}

void drawIdleFace() {
  uint16_t step = 0;
  if (faceState == FaceState::Sleeping) step = readClip(kWakeGreetingClip).first;
  else if (faceState == FaceState::LoggedIn) step = readClip(kLoginClipFirst).first;
  drawStep(readStep(step));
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

void loadNextAlertNote() {
  const AlertNote *note = nextAlertNote++;
  --alertNotesLeft;
  alertIncrement = pgm_read_word(&note->increment);
  alertNoteLength = pgm_read_word(&note->samples);
  alertRemaining = alertNoteLength;
  alertPhase = 0;
  OCR1A = 0;
  if (alertIncrement != 0) TCCR1A |= _BV(COM1A1);
  else TCCR1A &= ~_BV(COM1A1);
}

void renderAlertSample() {
  const uint16_t remaining = alertRemaining;
  if (alertIncrement != 0) {
    const uint16_t elapsed = alertNoteLength - remaining;
    const uint16_t ramp = min(min(elapsed, remaining - 1U), static_cast<uint16_t>(kRampSamples));
    const uint8_t level = (static_cast<uint16_t>(alertAmplitude) * ramp) / kRampSamples;
    const uint8_t sine = pgm_read_byte(kAlertWave + (alertPhase >> 11));
    const uint8_t square = (alertPhase & 0x8000U) == 0 ? 255 : 0;
    const uint8_t mix = alertSquareMix;
    const uint16_t mixed = static_cast<uint16_t>(sine) * (255 - mix) +
        static_cast<uint16_t>(square) * mix;
    const uint8_t wave = (mixed + 127) / 255;
    OCR1A = (static_cast<uint16_t>(level) * wave) >> 8;
    alertPhase += alertIncrement;
  }

  if (--alertRemaining == 0) {
    if (alertNotesLeft != 0) {
      loadNextAlertNote();
    } else {
      TIMSK2 &= ~_BV(OCIE2A);
      TCCR1A &= ~_BV(COM1A1);
    }
  }
}

void playAlertSound(AlertSound sound) {
  uint16_t total = 0;
  for (uint8_t i = 0; i < 4; ++i) total += analogRead(kVolumePin);
  const uint16_t knob = (total + 2) / 4;
  // Keep mute at the end stop, then start at a usable low amplitude.
  const uint8_t amplitude = knob <= kMuteThreshold ? 0 :
      map(knob, kMuteThreshold + 1, 1023, kMinAlertAmplitude, kMaxAlertAmplitude);
  // Blend toward a square wave near the top of the dial to raise the fundamental.
  const uint8_t squareMix = knob > kBoostStart ? map(knob, kBoostStart, 1023, 0, 255) : 0;
  const bool completion = sound == AlertSound::Completion;

  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    TIMSK2 &= ~_BV(OCIE2A);
    TCCR1A &= ~_BV(COM1A1);
    OCR1A = 0;
    alertAmplitude = amplitude;
    alertSquareMix = squareMix;
    if (amplitude != 0) {
      nextAlertNote = completion ? kCompletionSound : kFailureSound;
      alertNotesLeft = completion ? sizeof(kCompletionSound) / sizeof(AlertNote)
                                  : sizeof(kFailureSound) / sizeof(AlertNote);
      loadNextAlertNote();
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
  Serial.print(knob);
  Serial.println(completion ? F(" sound=completion") : F(" sound=failure"));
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
  previewClip = id;
  startClip(clipIndexForPreview(id));
  Serial.print(F("Playing "));
  Serial.println(id);
  if (alert) playAlertSound(AlertSound::Completion);
}

void requestPreview(uint8_t id, bool alert) {
  cancelPreview();
  if (modeTransition || logoutPending) {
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

void startLoginResult(LoginAction result) {
  if (result == LoginAction::Success) {
    startLoginGreeting();
  } else {
    faceState = FaceState::LoginFailed;
    modeTransition = true;
    startClip(kLoginFailureClip);
    Serial.println(F("Login_Failed"));
    playAlertSound(AlertSound::LoginFailure);
  }
}

bool isSigningOut() {
  return logoutPending || faceState == FaceState::LoggingOut ||
      faceState == FaceState::FallingAsleep;
}

void enterLoggedOut() {
  faceState = FaceState::LoggedOut;
  playing = false;
  modeTransition = false;
  nextEvent = 0;
  drawIdleFace();
  loggedOutAt = idleStartedAt = millis();
  Serial.println(F("Logout_Idle"));
}

void startLogoutFarewell() {
  faceState = FaceState::LoggingOut;
  modeTransition = true;
  startClip(kLogoutFarewellClip);
  Serial.println(F("Logout_Farewell"));
}

void logout() {
  if (isSigningOut() || faceState == FaceState::LoggedOut) return;
  pendingAction = LoginAction::None;
  if (faceState == FaceState::LoggedIn) {
    if (playing && previewClip == 0) {
      logoutPending = true;
      Serial.println(F("Logout_Queued"));
    } else {
      cancelPreview();
      startLogoutFarewell();
    }
    return;
  }
  cancelPreview();
  enterLoggedOut();
}

void startPasswordEntry() {
  const bool waking = faceState == FaceState::Sleeping;
  faceState = FaceState::PasswordEntry;
  modeTransition = waking;
  if (waking) {
    startClip(kPasswordWakeClip);
  } else {
    playing = false;
    drawIdleFace();
  }
  idleStartedAt = millis();
  Serial.println(F("PasswordEntry"));
}

void beginPasswordEntry() {
  if (isSigningOut()) {
    if (pendingAction == LoginAction::None) pendingAction = LoginAction::Typing;
    return;
  }
  if (faceState == FaceState::PasswordEntry) {
    idleStartedAt = millis();
    return;
  }
  if (faceState == FaceState::LoggedIn) return;
  pendingAction = LoginAction::None;
  cancelPreview();
  startPasswordEntry();
}

void requestLoginResult(LoginAction result) {
  if (isSigningOut()) {
    pendingAction = result;
    return;
  }
  if (faceState == FaceState::LoggedIn) return;
  if (result == LoginAction::Failure && faceState == FaceState::Sleeping) {
    beginPasswordEntry();
  }
  if (modeTransition) {
    pendingAction = result;
    return;
  }
  cancelPreview();
  startLoginResult(result);
}

void drawFullFace() {
  lcd.startWrite();
  fillRect(0, 0, 320, 240, palette[0]);
  for (const auto &entry : kChrome) {
    ChromeRect rect;
    memcpy_P(&rect, &entry, sizeof(rect));
    fillRect(rect.x, rect.y, rect.width, rect.height, rect.color);
  }
  for (uint8_t i = 0; i < 3; ++i) {
    paintPart(Scanner(), Scanner(previous.parts[i], i < 2, glyphRows[1]), false);
  }
  if (visibleBlush != 0) drawBlush(visibleBlush);
  lcd.endWrite();
}

void showLcdTestColor(uint16_t color, const __FlashStringHelper *label) {
  Serial.println(label);
  lcd.startWrite();
  fillRect(0, 0, 320, 240, color);
  lcd.endWrite();
  delay(1500);
}

void runLcdColorTest() {
  const uint32_t started = micros();
  showLcdTestColor(0x0000, F("LCD BLACK"));
  showLcdTestColor(0xFFFF, F("LCD WHITE"));
  showLcdTestColor(0xF800, F("LCD RED"));
  showLcdTestColor(0x07E0, F("LCD GREEN"));
  showLcdTestColor(0x001F, F("LCD BLUE"));
  showLcdTestColor(0x0000, F("LCD BLACK"));
  drawFullFace();
  if (playing) {
    nextStepAt += micros() - started;
  } else {
    idleStartedAt = millis();
  }
  Serial.println(F("LCD TEST DONE"));
}

void handleSerialCommand(const char *command) {
  if (strcmp(command, "login") == 0 || strcmp(command, "login success") == 0) {
    requestLoginResult(LoginAction::Success);
  } else if (strcmp(command, "login fail") == 0 || strcmp(command, "fail") == 0) {
    requestLoginResult(LoginAction::Failure);
  } else if (strcmp(command, "logout") == 0) {
    logout();
  } else if (strcmp(command, "typing") == 0) {
    beginPasswordEntry();
  } else if (strcmp(command, "blush on") == 0) {
    setBlushEnabled(true);
  } else if (strcmp(command, "blush off") == 0) {
    setBlushEnabled(false);
  } else if (strcmp(command, "lcd test") == 0) {
    runLcdColorTest();
  } else if (strncmp(command, "game ", 5) == 0) {
    const uint8_t id = command[5] - '0';
    if (id <= sizeof(kGamePoseSteps) / sizeof(kGamePoseSteps[0]) && command[6] == '\0') {
      gamePose = id;
    }
  } else if (strcmp(command, "clips") == 0) {
    Serial.print(F("Clips "));
    Serial.println(kClipCount);
    Serial.println(F("LoginResults"));
    Serial.println(F("GamePoses"));
    reportedPlaybackKind = 0;  // Send the current playback after the next render.
  } else if (strcmp(command, "done") == 0) {
    requestPreview(kCompletionClip, true);
  } else if (strncmp(command, "play ", 5) == 0) {
    const char *digit = command + 5;
    while (*digit == ' ' || *digit == '\t') ++digit;
    if (*digit == '+') ++digit;
    uint8_t requested = 0;
    while (*digit >= '0' && *digit <= '9' && requested <= kClipCount) {
      requested = requested * 10 + (*digit++ - '0');
    }
    if (*digit != '\0' || requested == 0 || requested > kClipCount) {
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
    drawIdleFace();
    Serial.print(F("Played "));
    Serial.println(previewClip);
    previewClip = 0;
  }
  if (logoutPending) {
    logoutPending = false;
    startLogoutFarewell();
    return;
  }
  if (modeTransition) {
    modeTransition = false;
    const bool finishedFarewell = faceState == FaceState::LoggingOut;
    if (finishedFarewell) enterLoggedOut();
    if (faceState == FaceState::FallingAsleep) {
      faceState = FaceState::Sleeping;
      Serial.println(F("Sleeping"));
    }

    const LoginAction action = pendingAction;
    pendingAction = LoginAction::None;
    if (action == LoginAction::Typing) {
      startPasswordEntry();
    } else if (action != LoginAction::None) {
      startLoginResult(action);
      return;
    } else if (!finishedFarewell) {
      drawIdleFace();
    }

    if (queuedPreview != 0) {
      const uint8_t id = queuedPreview;
      const bool alert = queuedAlert;
      queuedPreview = 0;
      queuedAlert = false;
      playPreview(id, alert);
      return;
    }
  }
  idleStartedAt = millis();
}

void advancePlayback() {
  if (!modeTransition && !logoutPending && (gamePose || shownGamePose)) {
    if (gamePose != shownGamePose) {
      shownGamePose = gamePose;
      if (gamePose) {
        cancelPreview();
        playing = false;
        Step pose = readStep(pgm_read_word(&kGamePoseSteps[gamePose - 1]));
        pose.tint = 0;
        drawStep(pose);
      } else {
        drawIdleFace();
        idleStartedAt = millis();
        if (faceState == FaceState::LoggedOut) loggedOutAt = idleStartedAt;
      }
    }
    if (gamePose) return;
  }

  const bool waitingAfterLogout = faceState == FaceState::LoggedOut;
  if ((waitingAfterLogout || faceState == FaceState::PasswordEntry ||
       faceState == FaceState::LoginFailed) &&
      !modeTransition && previewClip == 0 &&
      millis() - (waitingAfterLogout ? loggedOutAt : idleStartedAt) >= kSleepDelayMs) {
    faceState = FaceState::FallingAsleep;
    modeTransition = true;
    startClip(kPasswordWakeClip);
    activePlaybackId = kSleepPlaybackId;
    // Read the eyes-opening clip from its last frame to its first.
    const uint16_t first = stepIndex;
    stepIndex = clipEnd;
    clipEnd = first;
  }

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
  if (stepIndex == clipEnd) {
    finishPlayback();
    if (!playing) return;
  }

  const Step current = readStep(
      faceState == FaceState::FallingAsleep ? --stepIndex : stepIndex++);
  nextStepAt += static_cast<uint32_t>(current.ticks) * kFramePeriodUs;
  drawStep(current);
}

#include "GameControls.h"

}  // namespace

ISR(TIMER2_COMPA_vect) {
  renderAlertSample();
}

void setup() {
  Serial.begin(115200);
  setupAlertAudio();
  memcpy_P(palette, kPalette, sizeof(palette));
  previous = readStep(readClip(kWakeGreetingClip).first);
  lcd.begin();
  drawFullFace();
  lcd.setDisplayEnabled(true);
  Serial.println(F("Sleeping"));
  idleStartedAt = millis();
  setupGameControls();
}

void loop() {
  readSerialCommands();
  updateGameControls();
  advancePlayback();
  reportPlayback();
}
