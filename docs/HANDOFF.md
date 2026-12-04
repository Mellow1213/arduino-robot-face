# 인수인계 안내

## 기준 구성

시연·개발 기준은 ATmega328P 기반 **Arduino Uno R3 한 대**와 [통합 스케치](../AmberRobotFaceGameCompletionUno)입니다. 보드와 OS에 따라 COM 포트 번호는 달라집니다. [전체 배선도](../UNO-R3-Complete-Wiring.png)에서 얼굴 TFT의 3.3V 풀업과 모듈 전원을 구분합니다.

| 경로 | 역할 |
| --- | --- |
| [AmberRobotFaceGameCompletionUno](../AmberRobotFaceGameCompletionUno) | 권장 펌웨어. THL-CD11, 1602 LCD, NEC IR 로그인·게임, 좌우 버튼, 피에조, 완료 로고를 한 대에서 제어합니다. |
| [AmberRobotFaceGameUno](../AmberRobotFaceGameUno) | 완료 로고 적용 전 1대 통합판. 당시 연결과 동작을 재현하는 용도입니다. |
| [AmberRobotFaceUno](../AmberRobotFaceUno) | 캐릭터 화면만 사용하는 별도 Uno용 펌웨어. |
| [IR_LCD_3Games](../IR_LCD_3Games) | IR 로그인과 1602 LCD 게임만 사용하는 별도 Uno용 펌웨어. |
| [AmberRobotFaceTester](../AmberRobotFaceTester) | Windows 테스트 앱과 완료 알림 연결. 한 대 구성에서는 얼굴 포트만 연결합니다. |

## 다시 빌드하고 올리기

Arduino IDE 2에서는 **Arduino AVR Boards 1.8.8**, **IRremote 4.7.1**을 설치하고 [통합 스케치](../AmberRobotFaceGameCompletionUno/AmberRobotFaceGameCompletionUno.ino)를 엽니다. Arduino CLI에서 진행하려면 저장소 루트에서 아래 명령을 사용합니다.

```powershell
arduino-cli core update-index
arduino-cli core install arduino:avr@1.8.8
arduino-cli lib install 'IRremote@4.7.1'
arduino-cli compile --fqbn arduino:avr:uno AmberRobotFaceGameCompletionUno
arduino-cli board list
arduino-cli upload --fqbn arduino:avr:uno --port COM3 --verify AmberRobotFaceGameCompletionUno
```

`COM3`는 `board list`에 표시되는 포트로 바꿉니다. 업로드나 시리얼 모니터 사용 전에는 해당 포트를 잡고 있는 Windows 앱을 연결 해제합니다. 게임 전용 스케치 `IR_LCD_3Games`에는 `LiquidCrystal I2C@1.1.2`도 설치합니다.

Windows 앱은 .NET Framework C# 컴파일러로 빌드합니다. 아래 명령을 저장소 루트에서 실행하면 배포용 실행 파일을 갱신할 수 있습니다.

```powershell
$csc = Join-Path $env:WINDIR 'Microsoft.NET\Framework64\v4.0.30319\csc.exe'
& $csc /nologo /target:winexe /optimize+ /codepage:65001 `
  '/reference:System.Drawing.dll,System.Windows.Forms.dll' `
  '/out:AmberRobotFaceTester\AmberRobotFaceTester.exe' `
  'AmberRobotFaceTester\AmberRobotFaceTester.cs'
```

## 수정할 위치

| 항목 | 위치 |
| --- | --- |
| 리모컨 입력, 시연용 비밀번호, 로그인, 게임 규칙, D7·D10 | [GameControls.h](../AmberRobotFaceGameCompletionUno/GameControls.h) |
| 1602 I²C 전송, `0x27`·`0x3F` 감지, 2초마다 재연결 | [GameLcd.h](../AmberRobotFaceGameCompletionUno/GameLcd.h) |
| 얼굴 상태, 5초 취침, 작별 표정 우선 전환, 피에조 효과음, 완료 로고 타이밍 | [AmberRobotFaceGameCompletionUno.ino](../AmberRobotFaceGameCompletionUno/AmberRobotFaceGameCompletionUno.ino) |
| 표정 데이터와 로고 데이터 | [FaceMedia.h](../AmberRobotFaceGameCompletionUno/FaceMedia.h) · [OpenAILogo.h](../AmberRobotFaceGameCompletionUno/OpenAILogo.h) |
| THL-CD11 화면 핀과 통신 구현 | [OpenDrainIli9341.cpp](../AmberRobotFaceGameCompletionUno/OpenDrainIli9341.cpp) |

각 스케치에는 해당 형식으로 저장한 화면 데이터가 들어 있습니다. 빌드할 때 데이터 헤더를 다시 만들 필요는 없습니다. 화면 데이터 형식과 디코더는 짝을 이루므로, 다른 스케치의 `FaceMedia.h`를 그대로 복사하면 안 됩니다. [pack_face.py](../tools/pack_face.py)는 표정 미리보기와 원본 펌웨어용 데이터 작업에 쓰는 기존 도구입니다.

## 동작 확인

1. **부팅** — 1602에 `Tap 0-9 or 100+`가 나타나고 TFT에서 감은 눈을 볼 수 있습니다. 포트 모니터는 115200 baud이며, LCD가 연결되면 `LCD ACK 0x27` 또는 `LCD ACK 0x3F`가 표시됩니다.
2. **로그인** — 리모컨 `100+` 또는 숫자로 깨우고, 시연용 번호 `1234`를 입력합니다. `Login_Idle` 로그와 홍조가 있는 얼굴을 확인합니다. 로그인 성공음은 도–미–솔–높은 도가 총 1초 동안 재생됩니다.
3. **게임** — `1` Catch는 화면의 방향 버튼을 누릅니다. `2` Add는 리모컨 숫자로 답을 입력하고 왼쪽 버튼으로 지우거나 오른쪽 버튼으로 제출합니다. `3` Charge는 왼쪽부터 좌우 버튼을 번갈아 누릅니다. 리모컨 이전·다음 키로도 좌우를 조작할 수 있습니다.
4. **로그아웃** — `200+` 또는 Windows 앱의 로그아웃을 실행합니다. `Logout_Farewell`과 `Logout_Idle` 로그 사이에 작별 표정이 재생됩니다. 작별 뒤 5초 후 잠들고, 로그아웃 때 높은 도–솔–미–낮은 도가 총 1초 동안 재생됩니다.
5. **완료 알림** — Windows 앱에서 완료 알림을 시험하거나 시리얼로 `done`을 보냅니다. 피에조 알림과 TFT의 OpenAI 로고 페이드가 재생됩니다.

실제 UNO에서 1602 I²C `0x27` 응답과 표시, D8의 NEC 수신을 확인했습니다. 버튼 코드 주입 시험으로 Catch·Add·Charge 조작, 완료 로고 도중 로그아웃, 앱에서 게임 중 로그아웃을 확인했습니다. 입력 대기와 작별 직후부터 잠들기 시작하기까지 각각 약 5.01초로 측정했습니다. 오디오와 완료 알림은 보드의 시리얼 이벤트를 확인하는 방식으로 검증했습니다.

## 문제가 생기면

- **`LCD no ACK (0x27/0x3F)`** — LCD 뒤 I²C 보드의 `SDA → A4`, `SCL → A5`, `VCC → 5V`, `GND → GND`를 확인합니다. [LCD 진단 스케치](../tools/diagnostics/LcdSignalTest)는 표준 I²C 스캔과 A4·A5 방향 검사를 실행합니다.
- **리모컨 무응답** — 수신 모듈의 단자 인쇄를 보고 `OUT/S → D8`, `VCC`, `GND`를 확인합니다. [IR 진단 스케치](../tools/diagnostics/D8IrProbe)는 D8의 신호 변화 횟수와 수신한 프로토콜·버튼 코드를 출력합니다. 검증한 리모컨에서 `1`은 `0x0C`, `100+`는 `0x19`입니다. 다른 리모컨은 코드가 다를 수 있습니다.
- **윈도우에 COM 포트가 사용 중으로 나옴** — 포트를 잡고 있는 앱이나 시리얼 모니터에서 연결을 끊습니다. 진단 스케치를 올렸다면 검사가 끝난 뒤 위의 통합 스케치를 다시 업로드합니다.

`1234`는 시연용입니다. 실제 인증이 필요한 장치에는 별도의 인증 방식이 필요합니다.
