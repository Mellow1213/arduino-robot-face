# Arduino 로봇 얼굴

Arduino Uno R3에서 로봇 얼굴을 그리는 스케치와 표정 애니메이션입니다.

## 배선도

![UNO R3와 THL-CD11 배선도](MochiFace-Uno-Pullup-Wiring.png)

## 컴파일

1. Arduino IDE 2의 보드 매니저에서 **Arduino AVR Boards**를 설치합니다.
2. [AmberRobotFaceUno.ino](AmberRobotFaceUno/AmberRobotFaceUno.ino)를 열고 **도구 → 보드 → Arduino AVR Boards → Arduino Uno**를 선택합니다.
3. **검증(Verify)**을 누릅니다. 스케치와 같은 폴더에 있는 헤더와 드라이버 소스가 함께 컴파일됩니다.

## 애니메이션

표정 이미지와 영상은 [애니메이션.md](애니메이션.md)에 있습니다. 보드에 업로드한 뒤 시리얼 모니터를 **115200 baud**와 줄바꿈으로 설정하면 `login`과 `logout`으로 표정을 바꿀 수 있습니다.

로그인 상태에서 `logout`을 보내면 작별 표정을 한 번 재생한 뒤 `Logout_Idle`로 넘어갑니다.

비밀번호 입력을 시작할 때 `typing`, 성공하면 `login`, 실패하면 `fail`을 보냅니다. 실패하면 한 번 붉게 화난 표정을 짓고 무표정으로 돌아옵니다. 눈을 뜨는 중에 결과가 들어오면 눈을 뜬 뒤에 재생합니다. UNO에는 이 신호만 보냅니다.

로그인 인사의 홍조는 기본으로 켜집니다. `blush off`로 끄고 `blush on`으로 다시 켤 수 있습니다.
