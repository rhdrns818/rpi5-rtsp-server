# Raspberry Pi 5 RTSP Server

라즈베리파이 5의 카메라 영상을 RTSP로 실시간 전송하는 C++ 서버입니다.

RTSP 제어부가 실제로 어떻게 통신하는지 이해하려고 **RTSP 라이브러리 없이 직접 구현**했습니다.
요청 해석, 세션 상태 관리, 포트 협상, RTP 전송, 동시 시청을 직접 만들었습니다.
영상 압축은 GStreamer(x264)에, RTCP는 oRTP에 맡겼습니다.

## 주요 기능

- **RTSP/1.0:** OPTIONS, DESCRIBE(SDP), SETUP, PLAY, PAUSE, TEARDOWN, GET_PARAMETER
- **세션 상태 관리:** INIT → READY → PLAYING. 상태에 맞지 않는 요청은 `455`, 잘못된 Session ID는 `454`로 응답
- **오류 응답:** `400`, `454`, `455`, `461`, `501`, `503`, `505`를 상황에 맞게 보냄
- **영상:** H.264, 1280x720, 30fps, 3000kbps를 RTP/UDP로 전송
- **동시 시청 최대 8명:** 압축은 한 번만 하고, RTP 패킷만 시청자마다 복사해서 보냄
- **PAUSE와 이어 보기:** 다시 PLAY하면 멈춘 곳의 다음 번호부터 이어서 보냄 (`RTP-Info`)
- **RTCP (oRTP):** SR 보내기, RR 받기, 손실률·지터·왕복 시간 기록, 끝날 때 BYE
- **세션 타임아웃:** 60초 동안 RTSP 요청도 RTCP도 없으면 세션을 정리
- **카메라는 필요할 때만:** 첫 시청자가 PLAY하면 켜고, 마지막 시청자가 나가거나 PAUSE하면 끔

## 전체 구조

```mermaid
flowchart LR
    C["클라이언트<br/>(VLC, ffmpeg)"]
    subgraph PI["Raspberry Pi 5: rtsp_server"]
        H["제어부<br/>연결마다 스레드 1개"]
        V[("시청자 목록")]
        CAM["카메라<br/>libcamera"]
        ENC["송출 스레드<br/>OpenCV → GStreamer<br/>x264 압축, RTP 패킷"]
        R["중계 스레드<br/>시청자마다 복사<br/>RTCP SR (oRTP)"]
        T["RTCP 스레드<br/>RR 받기 (oRTP)"]
    end
    C <-->|"RTSP, TCP 8554"| H
    H -->|"PLAY: 추가<br/>PAUSE: 멈춤"| V
    CAM --> ENC -->|"127.0.0.1 UDP"| R
    V --> R
    R -->|"RTP, UDP 60002<br/>RTCP SR, UDP 60003"| C
    C -->|"RTCP RR, UDP 60003"| T
    T -->|"수신 시각 기록"| V
```

### 접속부터 종료까지

```mermaid
sequenceDiagram
    participant C as 클라이언트
    participant S as 서버
    C->>S: OPTIONS
    S-->>C: 200 OK (지원 메서드)
    C->>S: DESCRIBE
    S-->>C: 200 OK + SDP (H.264, trackID=0)
    C->>S: SETUP (client_port)
    S-->>C: 200 OK + Session ID, server_port
    C->>S: PLAY
    S-->>C: 200 OK + RTP-Info
    S-->>C: RTP 영상, RTCP SR
    C->>S: RTCP RR, GET_PARAMETER (세션 유지)
    C->>S: PAUSE / PLAY (이어 보기)
    C->>S: TEARDOWN
    S-->>C: 200 OK, RTCP BYE
```

## 파일 구조

| 파일 | 하는 일 |
| --- | --- |
| `config.h` | 포트, 최대 인원, 타임아웃, 영상 크기, 비트레이트 같은 설정값 |
| `main.cpp` | 서버를 켜고 접속을 받는다 |
| `rtsp_session.*` | 클라이언트 한 명의 RTSP 요청을 읽고, 상태를 검사하고, 응답한다 |
| `rtsp_message.*` | 요청 문자열을 해석한다 (소켓, 카메라 없이 테스트 가능) |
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

## 기술 스택

| 분야 | 사용한 것 | 고른 이유 |
| --- | --- | --- |
| 언어 | C++17 | 소켓과 스레드를 직접 다루기 위해 |
| RTSP | 직접 구현 | 제어부가 어떻게 통신하는지 이해하려고 |
| 카메라 | libcamera | 라즈베리파이 공식 방식이고 ISP로 화질이 좋음 (V4L2로 직접 만들어 보고 비교함) |
| 압축, RTP 패킷 | GStreamer (x264) | 파이프라인으로 간단히 만들 수 있음. 라즈베리파이 5에는 H.264 하드웨어 인코더가 없음 |
| 프레임 전달 | OpenCV | `VideoWriter`로 GStreamer에 프레임을 쉽게 넘김 |
| RTCP | oRTP | 처음에는 직접 구현했고, 이후 검증된 라이브러리로 교체 |

## 빌드와 실행

Raspberry Pi OS (Debian 12), 라즈베리파이 5, 카메라 모듈 v2 (IMX219)에서 확인했습니다.

```bash
sudo apt install libcamera-dev libopencv-dev libortp-dev \
    gstreamer1.0-plugins-good gstreamer1.0-plugins-bad gstreamer1.0-plugins-ugly
make
./rtsp_server
```

VLC나 ffplay로 `rtsp://<라즈베리파이 IP>:8554/`에 접속합니다.

지연을 줄이려면 플레이어의 버퍼를 줄여서 봅니다.

```bash
vlc --network-caching=200 rtsp://<라즈베리파이 IP>:8554/
ffplay -fflags nobuffer -flags low_delay -rtsp_transport udp rtsp://<라즈베리파이 IP>:8554/
```

## 테스트

```bash
make test   # 단위 테스트: 요청 해석 32개, RTCP 24개 (카메라 없이 실행)
```

- RTCP 테스트는 AddressSanitizer와 UndefinedBehaviorSanitizer를 켜고 실행합니다.
- `tests/rtsp_*.py`는 실행 중인 서버에 접속해 응답 코드, 상태 전이, PAUSE, 동시 시청 8명, 세션 타임아웃, RTCP를 확인합니다. 스크립트 안의 서버 주소(`H`, `U`)를 자신의 환경에 맞게 바꿔서 실행합니다.

## 측정 결과

720p, 30fps, 3000kbps에서 측정했습니다. 서버 CPU는 코어 1개를 100%로 본 값입니다.

| 시청자 | 서버 CPU | 파이 전체 CPU (4코어) | 메모리 | 온도 |
| --- | --- | --- | --- | --- |
| 1명 | 69% | 17% | 122MB | 54℃ |
| 4명 | 70% | 18% | 122MB | 54℃ |
| 8명 | 72% | 20% | 122MB | 55℃ |

- CPU의 대부분은 x264 압축에 쓰입니다. 압축을 한 번만 하므로 시청자가 늘어도 거의 늘지 않습니다.
- 30fps를 유지했고, 밀려서 건너뛴 프레임과 성능 제한(throttling)은 없었습니다.

## 해결한 문제

| 문제 | 원인 | 해결 |
| --- | --- | --- |
| 중간에 들어온 시청자 화면이 깨짐 | 키프레임 전부터 받음 | 시청자마다 SPS가 든 패킷부터 보내기 시작 |
| 키프레임이 여러 조각으로 나뉨 | `rtph264pay config-interval=-1`이 슬라이스마다 SPS를 끼움 | SPS는 `h264parse`에서 키프레임마다 한 번만 붙임 |
| 어두운 곳에서 지연이 쌓임 | 자동 노출이 프레임레이트를 떨어뜨리는데, 타임스탬프는 1/30초씩 늘어남 | `FrameDurationLimits`로 30fps 고정 |
| 카메라를 다시 켤 때 오류 | 카메라 포인터가 남은 채 `CameraManager`를 멈춤 | 정리 순서를 지켜서 해제 |
| oRTP가 메모리 밖을 읽음 (ASan으로 발견) | 받은 RTCP의 보고 개수를 실제 길이와 비교하지 않음 | oRTP에 넘기기 전에 길이를 직접 검사 |
| 끊긴 클라이언트에 쓰면 서버가 종료됨 | `SIGPIPE` | `SIGPIPE`를 무시하고 `write`의 오류로 처리 |

## 라이선스

이 저장소는 GPL 라이선스인 oRTP를 링크합니다. 배포할 때는 GPL 조건을 확인해야 합니다.
