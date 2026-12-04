/*
  적외선 리모컨 로그인 + LCD 게임 3종 (물리 버튼 2개)

  배선 (아두이노 우노 기준)
    적외선 수신기: 신호 출력 → 8번, 전원 → 5V, 접지 → GND
    LCD I2C 모듈: SDA → A4, SCL → A5, 전원 → 5V, 접지 → GND
    왼쪽 버튼: D7 ↔ 버튼 ↔ GND, 오른쪽 버튼: D10 ↔ 버튼 ↔ GND
    INPUT_PULLUP 사용: 별도 저항 불필요

  사용 순서
    1. 아래 비밀번호를 원하는 숫자 네 자리로 바꾼다.
    2. 시작하면 잠자는 대기 화면이 움직인다.
    3. 숫자 버튼으로 바로 입력하거나 100+ 버튼으로 빈 비밀번호 화면을 연다.
    4. 리모컨 숫자 버튼을 누를 때마다 별표가 한 칸씩 채워진다.
    5. 네 번째 숫자를 받으면 자동으로 비밀번호를 확인한다.
    6. 맞으면 로봇 동작을 허용하고, 틀리면 잠시 뒤 다시 입력받는다.
    7. 로그인 중 200+ 버튼을 누르면 즉시 로봇 동작을 잠그고 로그아웃한다.

  자료의 21버튼 명령표에서 가운데 100+는 0x19, 오른쪽 200+는 0x0D로 설정했다.
  실제 리모컨의 버튼 코드가 다르면 아래 KEY_LOGIN/KEY_LOGOUT 값을 변경한다.

  얼굴 연결: 게임 Uno와 얼굴 Uno를 USB로 연결하고 Amber Robot Face 테스터에서
  각 포트를 선택한다. 게임 Uno는 게임 표정이 바뀔 때 "Game n"을 115200으로 보낸다.

  LCD 화면 문구만 영문으로 작성했다. 일반 1602 LCD는 한글을 바로 표시하지 못한다.
  코드 설명 주석은 한글이고, 라이브러리 이름과 함수 이름은 컴파일을 위해 원문을 쓴다.
*/
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
// 이 리모컨은 NEC 방식이다. 우노의 기본 IR 버퍼 200바이트를 80바이트로 줄인다.
// NEC 신호에는 최소 68바이트가 필요하므로 80바이트로 여유를 둔다.
#define DECODE_NEC
#define RAW_BUFFER_LENGTH 80
#include <IRremote.hpp>  // IRremote 4.x 라이브러리 사용
#include <stdio.h>       // 게임 안내 문구의 숫자 표시
#include <avr/pgmspace.h>  // 고정 문구를 SRAM 대신 플래시에서 읽음

// LCD 출력과 IR 수신을 한곳에서 담당하는 로그인 모듈
class LoginPanel {
 public:
  // 메인 코드가 한 번씩 받아 처리할 로그인 결과
  enum Event : uint8_t { NONE, LOGIN_SUCCESS, LOGIN_FAILURE, LOGGED_OUT };

  // 비밀번호는 프로그램 실행 중 유지되는 숫자 4자리 문자열로 전달
  LoginPanel(uint8_t irPin, uint8_t lcdAddress, const char* password);
  void begin();
  void update();  // loop()마다 호출하며 delay()로 멈추지 않음

  bool isLoggedIn() const;
  Event takeEvent();  // 발생한 이벤트를 한 번만 전달
  bool takeGameCommand(uint16_t& command);  // 로그인 후 리모컨 입력 전달
  static int8_t toDigit(uint16_t command);  // 게임에서도 숫자 버튼 변환에 사용
  void logout();

  // 로그인 후 팀이 정한 로봇 상태를 각 줄에 최대 영문/숫자 16자로 표시
  // 성공 메시지가 표시되는 동안 호출하면 문구를 저장해 두었다가 나중에 표시
  void setRobotStatus(const char* firstLine, const char* secondLine);
  void setRobotStatus(const __FlashStringHelper* firstLine,
                      const __FlashStringHelper* secondLine);
  void setRobotStatus(const __FlashStringHelper* firstLine,
                      const char* secondLine);
  void setRobotStatus(const char* firstLine,
                      const __FlashStringHelper* secondLine);

 private:
  // 대기, 비밀번호 입력, 성공 안내, 실패 안내, 로봇 상태 표시 순서로 화면을 관리
  enum Screen : uint8_t { IDLE, ENTERING, SUCCESS_MESSAGE, FAILURE_MESSAGE,
                          LOGOUT_MESSAGE, ACTIVE };
  // 성공 또는 실패 안내 문구를 보여 주는 시간: 1.4초
  static const unsigned long MESSAGE_MS = 1400;
  // 로그아웃 인사를 2.2초 보여 준 뒤 0.4초간 소등
  static const unsigned long LOGOUT_DARK_MS = 2200;
  static const unsigned long LOGOUT_END_MS = 2600;
  LiquidCrystal_I2C lcd_;
  const uint8_t irPin_;
  char password_[5];
  char entered_[5];
  uint8_t count_;
  bool loggedIn_;
  bool passwordValid_;
  Screen screen_;
  Event pendingEvent_;
  bool gameCommandReady_;
  uint16_t gameCommand_;
  unsigned long messageAt_;
  bool logoutDark_;
  unsigned long lastSleepFrame_;
  uint8_t sleepFrame_;
  char statusFirst_[17];
  char statusSecond_[17];

  static void copyLine(char* output, const char* input);
  static void copyLine(char* output, const __FlashStringHelper* input);
  void commitStatus(const char* first, const char* second);
  void writeLine(uint8_t row, const char* text);
  void writeLine(uint8_t row, const __FlashStringHelper* text);
  void showIdle();
  void showSleepFrame();
  void startEntry();
  void showEntry();
  void showStatus();
  void acceptDigit(uint8_t digit);
};

LoginPanel::LoginPanel(uint8_t irPin, uint8_t lcdAddress, const char* password)
    : lcd_(lcdAddress, 16, 2), irPin_(irPin), count_(0), loggedIn_(false),
      passwordValid_(true), screen_(IDLE), pendingEvent_(NONE), gameCommandReady_(false), gameCommand_(0), messageAt_(0),
      logoutDark_(false),
      lastSleepFrame_(0), sleepFrame_(0) {
  // 숫자 네 자리인지 확인하고 내부 배열에 비밀번호를 복사
  for (uint8_t i = 0; i < 4; ++i) {
    if (password == nullptr || password[i] < '0' || password[i] > '9') {
      passwordValid_ = false;
      break;
    }
    password_[i] = password[i];
  }
  if (password == nullptr || !passwordValid_ || password[4] != '\0') {
    passwordValid_ = false;
  }
  password_[4] = '\0';
  entered_[0] = '\0';
  copyLine(statusFirst_, F("I'm ready! :)"));
  copyLine(statusSecond_, F("200+ to nap!"));
}

// LCD와 IR 수신기를 한 번만 초기화하고 대기 화면 출력
void LoginPanel::begin() {
  lcd_.init();
  lcd_.backlight();
  IrReceiver.begin(irPin_, DISABLE_LED_FEEDBACK);
  if (passwordValid_) {
    showIdle();
  } else {
    writeLine(0, F("PW CONFIG ERROR"));
    writeLine(1, F("Need 4 digits"));
  }
}

// 새 숫자 입력을 확인하고 결과 안내 시간이 지나면 다음 화면으로 전환
void LoginPanel::update() {
  const uint16_t KEY_LOGIN = 0x19;   // 100+ 버튼: 같은 자리에 EQ가 적힌 모델도 있음
  const uint16_t KEY_LOGOUT = 0x0D; // 200+ 버튼: 같은 자리에 ST/RPT가 적힌 모델도 있음
  // 안내 메시지 출력 중에도 수신 신호를 처리해 다음 입력을 받을 수 있게 함
  if (IrReceiver.decode()) {
    const IRData& data = IrReceiver.decodedIRData;
    // 버튼을 길게 누르면 생기는 반복 신호는 무시
    if (passwordValid_ && data.protocol == NEC &&
        !(data.flags & IRDATA_FLAGS_IS_REPEAT)) {
      if (loggedIn_ && data.command == KEY_LOGOUT) {
        logout();  // 성공 안내 화면에서도 즉시 로그아웃 가능
      } else if (loggedIn_) {
        gameCommand_ = data.command;
        gameCommandReady_ = true;
      } else if (!loggedIn_ && data.command == KEY_LOGIN) {
        startEntry();  // 100+를 다시 누르면 입력한 숫자도 처음부터 지움
      } else if (!loggedIn_ && (screen_ == IDLE || screen_ == ENTERING)) {
        const int8_t digit = toDigit(data.command);
        if (digit >= 0) acceptDigit(static_cast<uint8_t>(digit));
      }
    }
    IrReceiver.resume();  // 다음 버튼 신호를 받을 수 있도록 수신기 재개
  }

  // 화면에 안내 문구를 띄운 뒤 시간이 지나면 상태 화면 또는 대기 화면으로 전환
  if ((screen_ == SUCCESS_MESSAGE || screen_ == FAILURE_MESSAGE) &&
      millis() - messageAt_ >= MESSAGE_MS) {
    if (loggedIn_) {
      screen_ = ACTIVE;
      showStatus();
    } else {
      screen_ = IDLE;
      count_ = 0;
      entered_[0] = '\0';
      showIdle();
    }
  }

  // 로그아웃 문구 → 잠깐 어두워짐 → 잠자는 화면으로 복귀 (delay 없이 진행)
  if (screen_ == LOGOUT_MESSAGE) {
    const unsigned long elapsed = millis() - messageAt_;
    if (elapsed >= LOGOUT_END_MS) {
      lcd_.backlight();
      logoutDark_ = false;
      screen_ = IDLE;
      showIdle();
    } else if (elapsed >= LOGOUT_DARK_MS && !logoutDark_) {
      writeLine(0, F(""));
      writeLine(1, F(""));
      lcd_.noBacklight();
      logoutDark_ = true;
    }
  }

  // 대기 화면에서만 잠자는 표정과 떠오르는 Z를 0.7초마다 변경
  if (screen_ == IDLE && millis() - lastSleepFrame_ >= 700) {
    lastSleepFrame_ = millis();
    sleepFrame_ = (sleepFrame_ + 1) % 4;
    showSleepFrame();
  }
}

// 숫자를 한 자리씩 저장하고 네 자리 입력 시 비밀번호 비교
void LoginPanel::acceptDigit(uint8_t digit) {
  // 실제 숫자는 저장만 하고 LCD에는 별표만 표시
  entered_[count_++] = '0' + digit;
  entered_[count_] = '\0';
  if (count_ < 4) {
    screen_ = ENTERING;
    showEntry();
    return;
  }

  // 네 자리 모두 맞는지 확인
  bool matched = true;
  for (uint8_t i = 0; i < 4; ++i) {
    if (entered_[i] != password_[i]) matched = false;
  }
  entered_[0] = '\0';
  messageAt_ = millis();
  if (matched) {
    loggedIn_ = true;
    screen_ = SUCCESS_MESSAGE;
    pendingEvent_ = LOGIN_SUCCESS;
    writeLine(0, F("Yay! It's you!"));
    writeLine(1, F("Let's play! :)"));
  } else {
    screen_ = FAILURE_MESSAGE;
    pendingEvent_ = LOGIN_FAILURE;
    writeLine(0, F("Oh... wrong PW"));
    writeLine(1, F("Try again... :("));
  }
}

bool LoginPanel::isLoggedIn() const { return loggedIn_; }

bool LoginPanel::takeGameCommand(uint16_t& command) {
  if (!gameCommandReady_) return false;
  command = gameCommand_;
  gameCommandReady_ = false;
  return true;
}

LoginPanel::Event LoginPanel::takeEvent() {
  // 읽은 이벤트를 지워 같은 결과를 여러 번 처리하지 않음
  const Event result = pendingEvent_;
  pendingEvent_ = NONE;
  return result;
}

// 로그인 상태를 즉시 해제하고 로그아웃 안내를 잠시 표시
void LoginPanel::logout() {
  if (!loggedIn_) return;
  loggedIn_ = false;
  count_ = 0;
  entered_[0] = '\0';
  screen_ = LOGOUT_MESSAGE;
  messageAt_ = millis();
  logoutDark_ = false;
  pendingEvent_ = LOGGED_OUT;
  gameCommandReady_ = false;
  writeLine(0, F("Oh... bye. :("));
  writeLine(1, F("I'll miss you..."));
}

void LoginPanel::setRobotStatus(const char* firstLine, const char* secondLine) {
  // 팀원이 만든 동적 문구는 SRAM에서 읽는다.
  char newFirst[17], newSecond[17];
  copyLine(newFirst, firstLine);
  copyLine(newSecond, secondLine);
  commitStatus(newFirst, newSecond);
}

void LoginPanel::setRobotStatus(const __FlashStringHelper* firstLine,
                                 const __FlashStringHelper* secondLine) {
  // F()로 넘긴 고정 문구는 플래시에서 한 글자씩 읽는다.
  char newFirst[17], newSecond[17];
  copyLine(newFirst, firstLine);
  copyLine(newSecond, secondLine);
  commitStatus(newFirst, newSecond);
}

void LoginPanel::setRobotStatus(const __FlashStringHelper* firstLine,
                                 const char* secondLine) {
  char newFirst[17], newSecond[17];
  copyLine(newFirst, firstLine);
  copyLine(newSecond, secondLine);
  commitStatus(newFirst, newSecond);
}

void LoginPanel::setRobotStatus(const char* firstLine,
                                 const __FlashStringHelper* secondLine) {
  char newFirst[17], newSecond[17];
  copyLine(newFirst, firstLine);
  copyLine(newSecond, secondLine);
  commitStatus(newFirst, newSecond);
}

void LoginPanel::commitStatus(const char* first, const char* second) {
  bool changed = false;
  for (uint8_t i = 0; i < 17; ++i) {
    if (first[i] != statusFirst_[i] || second[i] != statusSecond_[i]) changed = true;
    statusFirst_[i] = first[i];
    statusSecond_[i] = second[i];
  }
  if (changed && screen_ == ACTIVE) showStatus();
}

void LoginPanel::showIdle() {
  sleepFrame_ = 0;
  lastSleepFrame_ = millis();
  showSleepFrame();
  writeLine(1, F("Tap 0-9 or 100+"));
}

// 첫 줄만 바꾸어 잠자는 표정의 Z가 떠오르는 것처럼 표시
void LoginPanel::showSleepFrame() {
  switch (sleepFrame_) {
    case 0: writeLine(0, F("(-_-) z"));      break;
    case 1: writeLine(0, F("(-_-)  zZ"));    break;
    case 2: writeLine(0, F("(-_-)   zZz"));  break;
    default: writeLine(0, F("(-_-)      .")); break;
  }
}

// 100+ 버튼으로 빈 비밀번호 입력 화면을 열거나 처음부터 다시 입력
void LoginPanel::startEntry() {
  // 꺼지는 연출 중에도 100+를 누르면 즉시 다시 켜고 입력을 시작
  lcd_.backlight();
  logoutDark_ = false;
  count_ = 0;
  entered_[0] = '\0';
  screen_ = ENTERING;
  showEntry();
}

// 입력한 숫자는 화면에 노출하지 않고 별표로 표시
void LoginPanel::showEntry() {
  char line[17] = {'P', 'W', ' ', ':', ' ', '_', ' ', '_', ' ', '_', ' ', '_', '\0'};
  for (uint8_t i = 0; i < count_; ++i) line[5 + i * 2] = '*';
  writeLine(0, line);
  writeLine(1, F("4 nums, please!"));
}

void LoginPanel::showStatus() {
  writeLine(0, statusFirst_);
  writeLine(1, statusSecond_);
}

void LoginPanel::writeLine(uint8_t row, const char* text) {
  // 한 줄을 채워 쓸 때 이전 문구가 뒤에 남지 않도록 공백까지 출력
  lcd_.setCursor(0, row);
  uint8_t i = 0;
  if (text != nullptr) {
    while (i < 16 && text[i] != '\0') lcd_.print(text[i++]);
  }
  while (i++ < 16) lcd_.print(' ');  // 이전 문구의 남은 글자를 공백으로 덮어 화면 깜빡임 방지
}

void LoginPanel::writeLine(uint8_t row, const __FlashStringHelper* text) {
  lcd_.setCursor(0, row);
  uint8_t i = 0;
  if (text != nullptr) {
    const char* flash = reinterpret_cast<const char*>(text);
    char letter;
    while (i < 16 && (letter = pgm_read_byte(flash + i)) != '\0') {
      lcd_.print(letter);
      ++i;
    }
  }
  while (i++ < 16) lcd_.print(' ');
}

void LoginPanel::copyLine(char* output, const char* input) {
  uint8_t i = 0;
  if (input != nullptr) {
    while (i < 16 && input[i] != '\0') {
      output[i] = input[i];
      ++i;
    }
  }
  output[i] = '\0';
  // 남은 공간을 초기화해 이전 상태 문구와 정확하게 비교
  while (++i < 17) output[i] = '\0';
}

void LoginPanel::copyLine(char* output, const __FlashStringHelper* input) {
  uint8_t i = 0;
  if (input != nullptr) {
    const char* flash = reinterpret_cast<const char*>(input);
    char letter;
    while (i < 16 && (letter = pgm_read_byte(flash + i)) != '\0') {
      output[i++] = letter;
    }
  }
  output[i] = '\0';
  while (++i < 17) output[i] = '\0';
}

// 자료의 21버튼 리모컨 명령 값을 실제 숫자 0~9로 변환
int8_t LoginPanel::toDigit(uint16_t command) {
  switch (command) {
    case 0x16: return 0;
    case 0x0C: return 1;
    case 0x18: return 2;
    case 0x5E: return 3;
    case 0x08: return 4;
    case 0x1C: return 5;
    case 0x5A: return 6;
    case 0x42: return 7;
    case 0x52: return 8;
    case 0x4A: return 9;
    default: return -1;
  }
}


// ── 로그인 후 게임 ──────────────────────────────────────────────────────
// 리모컨 1/2/3: 게임 선택, 100+: 메뉴, 200+: 로그아웃
// 버튼은 입력 핀과 GND 사이에 연결한다. INPUT_PULLUP이므로 눌림=LOW.
const uint8_t LEFT_BUTTON_PIN = 7;
const uint8_t RIGHT_BUTTON_PIN = 10;

struct PushButton {
  uint8_t pin;
  bool raw;
  bool stable;
  unsigned long changedAt;

  void begin(uint8_t assignedPin) {
    pin = assignedPin;
    pinMode(pin, INPUT_PULLUP);
    raw = stable = digitalRead(pin);
    changedAt = millis();
  }

  // 흔들리는 접점을 30ms 확인한 후 눌린 순간만 한 번 반환
  bool pressed(unsigned long now) {
    const bool current = digitalRead(pin);
    if (current != raw) {
      raw = current;
      changedAt = now;
    }
    if (now - changedAt < 30 || stable == raw) return false;
    stable = raw;
    return !stable;
  }
};

class MiniGames {
 public:
  // 얼굴 Uno와 테스터가 같은 번호를 사용한다.
  enum FacePose : uint8_t {
    FACE_MENU, REACTION_WAIT, REACTION_GO, MATH_NUMBER, MATH_ANSWER,
    CHARGE_EMPTY, CHARGE_HALF, CHARGE_FULL, GAME_WIN, GAME_LOSE
  };

  explicit MiniGames(LoginPanel& panel) : panel_(panel) {}
  void reset();
  void update(unsigned long now, bool left, bool right,
              bool hasRemote, uint16_t remoteCommand);
  FacePose facePose() const { return facePose_; }

 private:
  enum Mode : uint8_t { MENU, REACTION, MATH, CHARGE };
  enum Phase : uint8_t { WAITING, PLAYING, SHOWING, GAP, HINT, RESULT };
  LoginPanel& panel_;
  Mode mode_ = MENU;
  Phase phase_ = WAITING;
  FacePose facePose_ = FACE_MENU;
  unsigned long nextAt_ = 0;
  unsigned long goAt_ = 0;
  bool targetRight_ = false;
  uint8_t numbers_[5] = {0, 0, 0, 0, 0};
  uint8_t total_ = 0;
  uint8_t flashIndex_ = 0;
  uint8_t digits_[2] = {0, 0};
  uint8_t digitCount_ = 0;
  uint8_t questionIndex_ = 0;
  uint8_t score_ = 0;
  unsigned long chargeStartedAt_ = 0;
  uint8_t chargeCount_ = 0;
  uint8_t lastSecondsShown_ = 255;
  bool expectRight_ = false;
  char text_[17];

  void startReaction(unsigned long now);
  void startMath(unsigned long now);
  void newMathQuestion(unsigned long now);
  void beginMathFlash(unsigned long now);
  void startCharge(unsigned long now);
  void showCharge(unsigned long now);
  void finish(const __FlashStringHelper* first,
              const __FlashStringHelper* second, bool won, unsigned long now);
  void finish(const __FlashStringHelper* first,
              const char* second, bool won, unsigned long now);
  void showMath();
};

void MiniGames::reset() {
  mode_ = MENU;
  phase_ = WAITING;
  facePose_ = FACE_MENU;
  digitCount_ = 0;
  panel_.setRobotStatus(F("1:Catch 2:Add"), F("3:Charge 200+Off"));
}

void MiniGames::startReaction(unsigned long now) {
  mode_ = REACTION;
  phase_ = WAITING;
  targetRight_ = random(2) == 1;
  goAt_ = now + random(1500, 3500);
  facePose_ = REACTION_WAIT;
  panel_.setRobotStatus(F("Ready, buddy?"), F("Wait for GO! :)"));
}

void MiniGames::startMath(unsigned long now) {
  mode_ = MATH;
  questionIndex_ = 0;
  score_ = 0;
  newMathQuestion(now);
}

// 매 문제마다 1~9 중 숫자 5개를 새로 뽑는다.
void MiniGames::newMathQuestion(unsigned long now) {
  facePose_ = MATH_NUMBER;
  total_ = 0;
  for (uint8_t i = 0; i < 5; ++i) {
    numbers_[i] = random(1, 10);
    total_ += numbers_[i];
  }
  flashIndex_ = 0;
  digitCount_ = 0;
  phase_ = WAITING;
  nextAt_ = now + 800;
  panel_.setRobotStatus(F("Help me add! :)"), F("Watch 5 numbers"));
}

// 숫자 하나를 1초간 표시한 뒤 0.25초간 빈 화면을 띄운다.
void MiniGames::beginMathFlash(unsigned long now) {
  phase_ = SHOWING;
  nextAt_ = now + 1000;
  char position[17];
  snprintf_P(position, sizeof(position), PSTR("My number %u/5"), flashIndex_ + 1);
  snprintf_P(text_, sizeof(text_), PSTR("    %u"), numbers_[flashIndex_]);
  panel_.setRobotStatus(position, text_);
}

void MiniGames::showMath() {
  facePose_ = MATH_ANSWER;
  char prompt[17];
  char answer[3] = {'_', '_', '\0'};
  for (uint8_t i = 0; i < digitCount_; ++i) answer[i] = '0' + digits_[i];
  snprintf_P(prompt, sizeof(prompt), PSTR("Q%u/3 My sum?"), questionIndex_ + 1);
  snprintf_P(text_, sizeof(text_), PSTR("Ans: %s L:X R:OK"), answer);
  panel_.setRobotStatus(prompt, text_);
}

// 좌우 버튼을 번갈아 눌러 8초 안에 로봇의 에너지를 10칸 채운다.
void MiniGames::startCharge(unsigned long now) {
  mode_ = CHARGE;
  phase_ = WAITING;
  nextAt_ = now + 700;
  chargeCount_ = 0;
  expectRight_ = false;  // 첫 입력은 왼쪽 버튼
  facePose_ = CHARGE_EMPTY;
  panel_.setRobotStatus(F("Psst... help me!"), F("Tap L-R-L-R! :)"));
}

void MiniGames::showCharge(unsigned long now) {
  const uint8_t secondsLeft = 8 - (now - chargeStartedAt_) / 1000;
  lastSecondsShown_ = secondsLeft;
  char first[17];
  snprintf_P(first, sizeof(first), PSTR("Charge me! %us"), secondsLeft);
  snprintf_P(text_, sizeof(text_), PSTR("Power %u/10  %c"), chargeCount_,
           expectRight_ ? 'R' : 'L');
  panel_.setRobotStatus(first, text_);
}

void MiniGames::finish(const __FlashStringHelper* first,
                       const __FlashStringHelper* second,
                       bool won, unsigned long now) {
  phase_ = RESULT;
  nextAt_ = now + 2200;
  facePose_ = won ? GAME_WIN : GAME_LOSE;
  panel_.setRobotStatus(first, second);
}

void MiniGames::finish(const __FlashStringHelper* first,
                       const char* second, bool won, unsigned long now) {
  phase_ = RESULT;
  nextAt_ = now + 2200;
  facePose_ = won ? GAME_WIN : GAME_LOSE;
  panel_.setRobotStatus(first, second);
}

void MiniGames::update(unsigned long now, bool left, bool right,
                       bool hasRemote, uint16_t command) {
  // 로그인 상태에서 100+는 언제든 게임을 중단하고 선택 화면으로 복귀
  if (hasRemote && command == 0x19) {
    reset();
    return;
  }
  if (mode_ == MENU) {
    if (hasRemote && command == 0x0C) startReaction(now);  // 1
    else if (hasRemote && command == 0x18) startMath(now); // 2
    else if (hasRemote && command == 0x5E) startCharge(now); // 3
    return;
  }

  if (phase_ == RESULT) {
    if (static_cast<long>(now - nextAt_) >= 0) reset();
    else if (facePose_ == CHARGE_FULL && static_cast<long>(now - nextAt_) >= -1500) facePose_ = GAME_WIN;
    return;
  }

  if (mode_ == REACTION) {
    if (phase_ == WAITING) {
      if (left || right) {
        finish(F("Too early! :("), F("I wasn't ready!"), false, now);
      } else if (static_cast<long>(now - goAt_) >= 0) {
        phase_ = PLAYING;
        goAt_ = now;
        facePose_ = REACTION_GO;
        panel_.setRobotStatus(targetRight_ ? F("GO! RIGHT >") : F("GO! < LEFT"),
                              F("Catch me! :)"));
      }
    } else if (phase_ == PLAYING) {
      if (left || right) {
        if ((targetRight_ && right && !left) ||
            (!targetRight_ && left && !right)) {
          snprintf_P(text_, sizeof(text_), PSTR("Speed: %lums"), now - goAt_);
          finish(F("Yay! You got me!"), text_, true, now);
        } else {
          finish(F("Oops, wrong side"), F("Try again, pal!"), false, now);
        }
      } else if (now - goAt_ >= 3000) {
        finish(F("Where'd you go?"), F("Try again! :)"), false, now);
      }
    }
    return;
  }

  if (mode_ == MATH) {
    if (phase_ == WAITING && static_cast<long>(now - nextAt_) >= 0) {
      beginMathFlash(now);
      return;
    }
    if (phase_ == SHOWING && static_cast<long>(now - nextAt_) >= 0) {
      phase_ = GAP;
      nextAt_ = now + 250;
      panel_.setRobotStatus(F("Keep adding..."), F(""));
      return;
    }
    if (phase_ == GAP && static_cast<long>(now - nextAt_) >= 0) {
      ++flashIndex_;
      if (flashIndex_ < 5) beginMathFlash(now);
      else { phase_ = PLAYING; showMath(); }
      return;
    }
    if (phase_ == HINT) {
      if (static_cast<long>(now - nextAt_) >= 0) {
        if (questionIndex_ == 3) {
          snprintf_P(text_, sizeof(text_), PSTR("Score: %u / 3"), score_);
          finish(score_ >= 2 ? F("We did it! :)") : F("Let's try again"), text_,
                 score_ >= 2, now);
        } else {
          newMathQuestion(now);
        }
      }
      return;
    }
    if (phase_ != PLAYING) return;  // 숫자를 보여 주는 동안 답 입력은 받지 않음
    if (left) {  // 왼쪽 버튼은 숫자 입력 취소
      digitCount_ = 0;
      showMath();
    }
    if (hasRemote && digitCount_ < 2) {
      const int8_t digit = LoginPanel::toDigit(command);
      if (digit >= 0) {
        digits_[digitCount_++] = digit;
        showMath();
      }
    }
    if (right && digitCount_ > 0) {  // 오른쪽 버튼은 답 제출
      const uint8_t answer = digitCount_ == 1 ? digits_[0] : digits_[0] * 10 + digits_[1];
      digitCount_ = 0;
      ++questionIndex_;
      phase_ = HINT;
      nextAt_ = now + 1200;
      if (answer == total_) {
        ++score_;
        facePose_ = GAME_WIN;
        panel_.setRobotStatus(F("Yay! You helped!"), F("I feel smart! :)"));
      } else {
        facePose_ = GAME_LOSE;
        snprintf_P(text_, sizeof(text_), PSTR("Sum was %u"), total_);
        panel_.setRobotStatus(F("Oh no... :("), text_);
      }
    }
    return;
  }

  if (mode_ == CHARGE) {
    if (phase_ == WAITING && static_cast<long>(now - nextAt_) >= 0) {
      phase_ = PLAYING;
      chargeStartedAt_ = now;
      showCharge(now);
    } else if (phase_ == PLAYING) {
      if (now - chargeStartedAt_ >= 8000) {
        finish(F("Still sleepy..."), F("Try again? :("), false, now);
      } else if (left != right && (right == expectRight_)) {
        ++chargeCount_;
        expectRight_ = !expectRight_;
        if (chargeCount_ >= 10) {
          finish(F("I'm awake! ^_^"), F("Thanks, buddy!"), true, now);
          facePose_ = CHARGE_FULL;
        } else {
          if (chargeCount_ == 5) facePose_ = CHARGE_HALF;
          showCharge(now);
        }
      } else {
        const uint8_t currentSeconds = 8 - (now - chargeStartedAt_) / 1000;
        if (currentSeconds != lastSecondsShown_) showCharge(now);
      }
    }
    return;
  }

}

// 게임과 로그인은 동일한 UNO에서 IR을 한 번만 읽는다.
const uint8_t IR_RECEIVE_PIN = 8;
const uint8_t LCD_I2C_ADDRESS = 0x27;
const char LOGIN_PASSWORD[] = "1234";  // 시연용, 팀의 4자리 비밀번호로 수정
LoginPanel login(IR_RECEIVE_PIN, LCD_I2C_ADDRESS, LOGIN_PASSWORD);
PushButton leftButton, rightButton;
MiniGames games(login);
bool wasLoggedIn = false;
uint8_t lastFacePose = 255;

void publishFacePose(MiniGames::FacePose pose) {
  while (Serial.available()) {
    if (Serial.read() == '?') lastFacePose = 255;  // 테스터가 연결될 때 현재 상태 재전송
  }
  if (lastFacePose == pose) return;
  lastFacePose = pose;
  Serial.print(F("Game "));
  Serial.println(lastFacePose);
}

void setup() {
  Serial.begin(115200);
  login.begin();
  leftButton.begin(LEFT_BUTTON_PIN);
  rightButton.begin(RIGHT_BUTTON_PIN);
}

void loop() {
  const unsigned long now = millis();
  const bool left = leftButton.pressed(now);
  const bool right = rightButton.pressed(now);
  login.update();

  const LoginPanel::Event event = login.takeEvent();
  if (event == LoginPanel::LOGIN_SUCCESS) {
    randomSeed(micros());  // 리모컨 입력 시점으로 게임 난수를 초기화한다.
    games.reset();
    wasLoggedIn = true;
  } else if (event == LoginPanel::LOGGED_OUT) {
    wasLoggedIn = false;
  }

  if (!login.isLoggedIn()) {
    uint16_t ignored;
    login.takeGameCommand(ignored);
    publishFacePose(MiniGames::FACE_MENU);
    return;
  }
  if (!wasLoggedIn) { games.reset(); wasLoggedIn = true; }

  uint16_t command = 0;
  const bool hasRemote = login.takeGameCommand(command);
  games.update(now, left, right, hasRemote, command);
  publishFacePose(games.facePose());
}
