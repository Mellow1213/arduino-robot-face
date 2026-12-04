# Arduino 로봇 얼굴

Arduino Uno R3 한 대에서 Amber 얼굴 화면, IR 리모컨 로그인, 1602 LCD 게임 3종을 함께 실행합니다. Windows 테스트 앱은 얼굴 상태 확인과 Codex 완료 알림에 사용합니다. 재빌드 명령, 디버깅 절차와 검증 기록은 [인수인계 안내](docs/HANDOFF.md)에 있습니다.

| 로그인 전 | 로그인 성공 | 로그인 실패 |
| --- | --- | --- |
| ![잠든 얼굴](First-Login-Sleep.png) | ![홍조가 있는 로그인 인사](Login-Greeting.png) | ![붉게 화난 얼굴](Login-Failed.png) |

## 다운로드

| 항목 | 파일 |
| --- | --- |
| **UNO R3 한 대 통합 스케치** | [스케치 ZIP](Amber-Robot-Face-Game-Completion-Uno.zip?raw=true) · [소스 폴더](AmberRobotFaceGameCompletionUno) · [전체 배선도](UNO-R3-Complete-Wiring.png) |
| **Amber Robot Face (Windows)** | [실행 파일 다운로드](AmberRobotFaceTester/AmberRobotFaceTester.exe?raw=true) · [C# 소스](AmberRobotFaceTester/AmberRobotFaceTester.cs) |
| 얼굴 화면 전용 스케치 | [스케치 ZIP 다운로드](Amber-Robot-Face-Uno.zip?raw=true) · [메인 스케치](AmberRobotFaceUno/AmberRobotFaceUno.ino) · [애니메이션 데이터](AmberRobotFaceUno/FaceMedia.h) · [화면 드라이버](AmberRobotFaceUno/OpenDrainIli9341.cpp) |
| IR 리모컨 · LCD 게임 전용 | [Uno 스케치](IR_LCD_3Games/IR_LCD_3Games.ino) · [배선도](IR_LCD_3Games/IR_LCD_3Games_배선도.svg) |

## UNO R3 한 대로 시작하기

1. USB를 뺀 상태에서 [전체 배선도](UNO-R3-Complete-Wiring.png)에 따라 연결합니다. [편집용 SVG](UNO-R3-Complete-Wiring.svg) · [IR·1602 모듈 단자 확대도](IR-LCD-Module-Terminals.png)
2. Arduino IDE 2에서 **Arduino AVR Boards 1.8.8**과 **IRremote 4.7.1**을 설치합니다.
3. [통합 스케치 ZIP](Amber-Robot-Face-Game-Completion-Uno.zip?raw=true)을 풀고 `AmberRobotFaceGameCompletionUno/AmberRobotFaceGameCompletionUno.ino`를 엽니다. **Arduino Uno**와 연결된 포트를 선택해 검증·업로드합니다.
4. 1602 LCD에 `Tap 0-9 or 100+`가 표시되면 리모컨 숫자로 시연용 비밀번호 `1234`를 입력합니다. `100+`로 입력을 시작할 수도 있어요.

| 부품 | UNO R3 연결 |
| --- | --- |
| THL-CD11 캐릭터 화면 | `CS → D2`, `RESET → D3`, `SCK → D4`, `SDI/MOSI → D5`, `DC/RS → D6`. 그림의 3.3V 풀업 저항을 사용합니다. |
| 1602 I²C LCD | `SDA → A4`, `SCL → A5`, `VCC → 5V`, `GND → GND`. 기본 주소는 `0x27`이고 `0x3F`도 감지합니다. |
| 5V 지원 IR 수신기 | `OUT/S → D8`, `VCC → 5V`, `GND → GND`. 기판의 단자 이름을 확인합니다. |
| 왼쪽·오른쪽 푸시버튼 | `D7 ↔ 왼쪽 버튼 ↔ GND`, `D10 ↔ 오른쪽 버튼 ↔ GND`. 스케치가 내부 풀업을 켭니다. |
| 피에조·B10K 음량 다이얼 | `D9 → 330Ω~2.2kΩ → 피에조 +`, 피에조 `− → GND`. 다이얼 가운데 핀은 `A0`, 양 끝은 `5V`와 `GND`에 연결합니다. |

화면 두 개, 수신기, 버튼과 음향 회로는 같은 UNO의 GND를 공유합니다. **THL-CD11의 3.3V 풀업 레일과 5V 전원 레일은 분리**합니다.

- 로그인 후 리모컨 `1`은 **Catch**, `2`는 **Add**, `3`은 **Charge**를 시작합니다. 리모컨 이전·다음 키나 왼쪽·오른쪽 버튼을 사용합니다. Add의 숫자 입력은 리모컨을 사용합니다.
- `100+`는 게임 중에 메뉴로 돌아갑니다. `200+`를 누르면 작별 표정을 바로 재생하고, 인사가 끝난 뒤 **5초 후** 잠듭니다.
- 로그인과 로그아웃에 각각 1초 멜로디가 있고, 로그인한 동안 기본 표정과 대기 표정의 홍조가 유지됩니다.

## 얼굴 화면 전용 스케치

1. 스케치 ZIP을 풀고 Arduino IDE 2에서 `AmberRobotFaceUno/AmberRobotFaceUno.ino`를 엽니다. 압축을 푼 폴더의 헤더와 드라이버도 함께 사용합니다.
2. 보드 매니저에서 **Arduino AVR Boards**를 설치하고 **도구 → 보드 → Arduino Uno**와 연결된 COM 포트를 선택합니다. **검증**을 누른 뒤 **업로드**합니다.

### 하드웨어 연결

![UNO R3와 THL-CD11 배선도](MochiFace-Uno-Pullup-Wiring.png)

| 부품 | Uno 배선 |
| --- | --- |
| ILI9341 신호 | `CS → D2`, `RST → D3`, `SCK → D4`, `MOSI → D5`, `DC → D6`. 각 신호에 `3.3V`로 가는 풀업 저항을 연결합니다. 화면 전원과 백라이트 전압은 모듈 사양에 맞춥니다. |
| B10K 음량 다이얼 | 양 끝은 `5V`와 `GND`, 가운데 다리는 `A0`에 연결합니다. |
| 2핀 패시브 피에조 | `D9 → 330Ω~2.2kΩ 직렬 저항 → 피에조 +`, `피에조 − → GND`로 연결합니다. |

화면, 다이얼, 피에조는 공통 `GND`를 사용합니다.

## Amber Robot Face 앱 사용 방법

Amber Robot Face는 Windows에서 Uno R3의 얼굴 애니메이션과 피에조 알림음을 시험하는 앱입니다. USB 시리얼로 명령을 보내고 보드가 응답한 상태를 화면에 표시합니다.

1. Uno에 스케치를 올리고 USB로 연결한 뒤 `AmberRobotFaceTester.exe`를 실행합니다.
2. **얼굴** 항목에서 Uno 포트를 선택하고 **연결**을 누릅니다. 포트가 목록에 뜨지 않으면 **새로 고침**을 누릅니다. 한 대 통합 구성에서는 이 포트 하나로 테스트 앱을 사용합니다.
3. 그래프에서 화살표를 선택하고 **전환 실행**을 눌러 로그인 흐름을 확인합니다. 노란색 노드와 **현재 애니메이션**은 Uno가 보고한 상태를 표시합니다. 화면 아래 **통신 기록**에서 보드 응답을 볼 수 있습니다.

| 동작 | 결과 |
| --- | --- |
| **입력 시작** | 잠든 얼굴이 눈을 뜨고 입력을 기다립니다. |
| **로그인 성공** | 홍조가 있는 인사를 재생합니다. 로그인 상태에서는 홍조를 유지하고, 6초마다 대기 동작 8개 중 하나를 재생합니다. |
| **로그인 실패** | 붉게 화난 표정을 한 번 재생한 뒤 같은 입력 대기 상태로 돌아갑니다. |
| **로그아웃** | 작별 표정을 재생하고 입력 대기 상태로 돌아갑니다. |
| **잠들기** | 한 대 통합 스케치는 입력 대기에서 5초 후 자동으로 눈을 감습니다. 얼굴 전용 스케치의 대기 시간은 15초입니다. |
| **완료 알림 테스트** | OpenAI 로고 페이드와 피에조 알림음을 재생합니다. 음량은 B10K 다이얼로 조절합니다. |

그래프에서 상태를 선택해 동작을 미리 보거나 **무작위**로 재생할 수 있습니다. **이름 편집**에서 바꾼 이름은 Windows 사용자별로 저장됩니다.

### 기존 구성별 스케치

[완료 로고 적용 전 1대 통합 스케치](AmberRobotFaceGameUno)는 이전 동작을 확인할 수 있도록 함께 보관합니다. 얼굴과 게임을 별도 Uno에 설치하려면 아래 두 대 구성을 사용합니다.

### Uno 두 대에서 IR 리모컨과 LCD 게임

게임용 Uno에는 [게임 스케치](IR_LCD_3Games/IR_LCD_3Games.ino)를 올립니다. Arduino IDE에서 IRremote 4.x와 LiquidCrystal_I2C 라이브러리를 설치합니다. 수신기 신호는 D8, 왼쪽·오른쪽 버튼은 D7과 D10, I²C LCD는 A4와 A5에 연결합니다. [UNO 핀 확대 배선도 (PNG)](IR-Receiver-UNO-R3.png) · [편집용 SVG](IR-Receiver-UNO-R3.svg)

얼굴용 Uno와 게임용 Uno를 USB로 연결하고 테스트 앱에서 각각의 COM 포트를 선택합니다. **게임 연결**을 누르면 게임의 진행 상황에 맞춰 얼굴 표정이 바뀝니다.

### 직접 시리얼 명령 보내기

직접 시리얼 명령을 보내려면 **115200 baud**와 줄바꿈을 선택합니다. 앱 연결을 끊은 뒤 시리얼 모니터를 열면 같은 포트를 사용할 수 있습니다.

| 명령 | 동작 |
| --- | --- |
| `typing` | 입력 시작 |
| `login success` 또는 `login` | 로그인 성공 |
| `login fail` 또는 `fail` | 로그인 실패 |
| `logout` | 로그인 세션을 끝내고 작별 표정을 재생 |
| `clips` / `play 15` / `play 16` | 애니메이션 개수 조회 / 화난 표정 / 작별 표정 |
| `done` | OpenAI 로고 페이드와 피에조 알림 |
| `blush off` / `blush on` | 홍조 끄기 / 켜기 |
| `game 0` / `game 1`~`game 9` | 일반 표정 복귀 / 게임 표정 선택 |
| `colors` / `face` | 왼쪽부터 검정·흰색·빨강·초록·파랑 색상 테스트 표시 / 얼굴 화면 복귀 |
| `lcd test` | 색상별 전체 화면을 순서대로 표시한 뒤 얼굴로 복귀 |

### Codex 작업 완료 알림

Codex 사용자 설정의 `notify`에 실제 앱 실행 경로와 `--notify-done`을 등록합니다. 앱을 실행해 Uno의 COM 포트에 연결해 두면, Codex 작업 한 턴이 끝나면 피에조 알림음이 울리고 OpenAI 매듭 로고가 1.95초 동안 두 번 밝아졌다 어두워집니다. 테두리는 켜진 채로 유지되고, 로고가 사라진 뒤 이전 모션을 이어갑니다. 색상 진단 화면에서는 알림음만 재생합니다. [미리보기](Codex-Completion-Preview.mp4) · [로고 출처](https://openai.com/brand/)

```toml
notify = ['C:\path\to\AmberRobotFaceTester.exe', '--notify-done']
```

## 애니메이션 영상

[전체 애니메이션 릴](Robot-Animation-Reel.mp4) · [표정 이미지와 상세 설명](애니메이션.md)

### 대기와 로그인

| 동작 | 영상 |
| --- | --- |
| 로그아웃 대기 | [기본 대기](Amber-Robot-Face-Preview.mp4) · [깜빡임 비교](Amber-Robot-Blink-Comparison.mp4) |
| 첫 로그인 | [잠든 얼굴 → 눈 뜨기 → 인사](First-Login-Preview.mp4) |
| 로그인 성공 | [전체 인사](Login-Idle-Preview.mp4) · [홍조 비교](Login-Greeting-Blush-Compare.mp4) |
| 로그인 인사 장면별 | [로그아웃 표정](Login-Idle/01-Logout-Face.mp4) · [와](Login-Idle/02-Surprise.mp4) · [홍조 미소](Login-Idle/03-Blush-Smile.mp4) · [기본 미소](Login-Idle/04-Settle.mp4) |
| 로그인 실패 | [붉게 화난 표정](Login-Failed-Preview.mp4) |
| 로그인 후 대기 모음 | [8개 이어보기](Login-Idle-Variations-Preview.mp4) · [무작위 재생](Login-Idle-Random-Preview.mp4) |
| 초기 로그인 대기 단계 | [기본 미소](Login-Idle/01-Base-Smile.mp4) · [미소 올리기](Login-Idle/02-Raise-Smile.mp4) · [깜빡임](Login-Idle/03-Blink.mp4) · [미소 내리기](Login-Idle/04-Lower-Smile.mp4) |

### 로그인 후 대기 동작 8개

- [느린 깜빡임](Login-Idle/Variations/Slow-Blink.mp4)
- [윙크](Login-Idle/Variations/Wink.mp4)
- [미소 번짐](Login-Idle/Variations/Smile.mp4)
- [고개 갸웃](Login-Idle/Variations/Head-Tilt.mp4)
- [좌우 살피기](Login-Idle/Variations/Side-Look.mp4)
- [가벼운 끄덕임](Login-Idle/Variations/Nod.mp4)
- [눈웃음](Login-Idle/Variations/Eye-Smile.mp4)
- [올려다보기](Login-Idle/Variations/Look-Up.mp4)

### 다른 표정과 시안

- Amber 표정 시안 [신남](Excited-Preview.mp4) · [궁금함](Curious-Preview.mp4) · [수줍음](Shy-Concept-Preview.mp4)
- Blue 얼굴 변형 [1.5배 눈](Blue-Face-1.5x-Eyes-Preview.mp4) · [큰 눈](Blue-Face-Big-Eyes-Preview.mp4) · [2배 눈](Blue-Face-Double-Eyes-Preview.mp4)
