# Raspberry Pi 5 RTSP 서버 (C++)

라즈베리파이 5의 카메라 영상을 RTSP로 실시간 전송하는 서버입니다.
RTSP 제어부가 어떻게 통신하는지 이해하려고 RTSP 라이브러리 없이 직접 구현했습니다.

## 기능

- RTSP/1.0 메서드: OPTIONS, DESCRIBE, SETUP, PLAY, PAUSE, TEARDOWN, GET_PARAMETER
- 세션 상태 관리 (INIT → READY → PLAYING), 상태에 맞지 않는 요청은 455로 응답
- H.264 영상 (1280x720, 30fps, 3000kbps)을 RTP/UDP로 전송
- 최대 8명 동시 시청: 압축은 한 번만 하고 RTP 패킷을 시청자마다 복사해서 보냄
- RTCP (oRTP): SR 보내기, RR 받기, 손실률·지터·왕복 시간 확인
- 세션 타임아웃: 60초 동안 RTSP 요청도 RTCP도 없으면 세션 종료

## 구조

```
카메라 (libcamera) → OpenCV → GStreamer (x264 압축, RTP 패킷) → 중계 스레드 → 시청자들
                                                         ↑
클라이언트 ──TCP 8554── RTSP 제어부 ──시청자 목록──────────┘
```

| 파일 | 하는 일 |
| --- | --- |
| `config.h` | 포트, 최대 인원, 타임아웃, 영상 크기 같은 설정값 |
| `main.cpp` | 서버를 켜고 접속을 받는다 |
| `rtsp_session.*` | 클라이언트 한 명의 RTSP 요청을 읽고 응답한다 |
| `rtsp_message.*` | 요청 문자열을 해석한다 |
| `stream.*` | 첫 시청자가 오면 카메라를 켜고, 마지막이 나가면 끈다 |
| `camera.*` | libcamera로 촬영하고 GStreamer로 H.264 압축한다 |
| `rtp_relay.*` | 시청자 목록을 관리하고 RTP와 RTCP를 주고받는다 |
| `rtcp.*` | oRTP로 RTCP를 만들고 해석한다 |
| `net_util.*` | 소켓 공통 함수 |
| `tests/` | 단위 테스트(C++)와 서버 테스트 스크립트(Python) |

| 포트 | 프로토콜 | 용도 |
| --- | --- | --- |
| 8554 | TCP | RTSP 요청과 응답 |
| 60002 | UDP | RTP 영상 |
| 60003 | UDP | RTCP |

## 빌드와 실행

Raspberry Pi OS (Bookworm), 라즈베리파이 5, 카메라 모듈 (IMX219)에서 확인했습니다.

```bash
sudo apt install libcamera-dev libopencv-dev libortp-dev \
    gstreamer1.0-plugins-good gstreamer1.0-plugins-bad gstreamer1.0-plugins-ugly
make
./rtsp_server
```

VLC나 ffplay로 `rtsp://<라즈베리파이 IP>:8554/`에 접속합니다.

## 테스트

```bash
make test   # 요청 해석 32개, RTCP 24개 단위 테스트 (카메라 없이 실행)
```

`tests/rtsp_*.py`는 실행 중인 서버에 접속해 응답과 영상을 확인하는 스크립트입니다.
스크립트 안의 서버 주소(`H`, `U`)를 자신의 환경에 맞게 바꿔서 실행합니다.

## 측정 결과 (720p, 30fps)

| 시청자 | 서버 CPU (코어 1개 기준) | 파이 전체 CPU |
| --- | --- | --- |
| 1명 | 69% | 17% |
| 8명 | 72% | 20% |

CPU의 대부분은 x264 압축에 쓰이고, 시청자가 늘어도 거의 늘지 않습니다.
