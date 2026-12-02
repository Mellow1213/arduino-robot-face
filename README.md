# Arduino 로봇 얼굴

Arduino Uno R3에서 로봇 얼굴을 그리는 스케치와 표정 애니메이션입니다.

## 컴파일

1. Arduino IDE 2의 보드 매니저에서 **Arduino AVR Boards**를 설치합니다.
2. [AmberRobotFaceUno.ino](AmberRobotFaceUno/AmberRobotFaceUno.ino)를 열고 **도구 → 보드 → Arduino AVR Boards → Arduino Uno**를 선택합니다.
3. **검증(Verify)**을 누릅니다. 스케치와 같은 폴더에 있는 헤더와 드라이버 소스가 함께 컴파일됩니다.

## 애니메이션

표정 이미지와 영상은 [애니메이션.md](애니메이션.md)에 있습니다. 보드에 업로드한 뒤 시리얼 모니터를 **115200 baud**와 줄바꿈으로 설정하면 `login`과 `logout`으로 표정을 바꿀 수 있습니다.

비밀번호 입력을 시작하는 쪽에서 `typing`을 보내면 잠든 얼굴이 눈을 뜨고 무표정으로 대기합니다. 로그인에 성공했을 때 `login`을 보냅니다. 눈을 뜨는 중이면 동작을 마친 뒤 인사합니다. 비밀번호 자체는 UNO로 보낼 필요가 없습니다.

로그인 인사의 홍조는 기본으로 켜집니다. `blush off`로 끄고 `blush on`으로 다시 켤 수 있습니다.
