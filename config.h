// 여러 파일이 함께 쓰는 설정값
#pragma once

constexpr int PORT = 8554;               // RTSP 요청을 받는 TCP 포트
constexpr int SERVER_RTP_PORT = 60002;   // 영상(RTP)을 보내는 UDP 포트
constexpr int SERVER_RTCP_PORT = 60003;  // RTCP를 받는 UDP 포트

// 동시 접속 제한: 연결마다 스레드가 하나씩 생기므로 무한정 받지 않는다
constexpr int MAX_CLIENTS = 8;

// 세션 타임아웃(초): 이 시간 동안 클라이언트에게서 RTSP 요청도 RTCP도 오지 않으면 세션을 끝낸다.
// SETUP 응답의 "Session: ID;timeout=60"으로 클라이언트에게도 알려 준다
constexpr int SESSION_TIMEOUT_SEC = 60;

// 카메라 프레임레이트. 카메라 프레임 간격(FrameDurationLimits)과 인코더 타임스탬프가 모두 이 값을 쓴다
constexpr int CAMERA_FPS = 30;

// 영상 크기와 압축 비트레이트(kbps). 크기를 키우면 비트레이트도 함께 올려야 화질이 좋아진다
constexpr int VIDEO_WIDTH = 1280;
constexpr int VIDEO_HEIGHT = 720;
constexpr int VIDEO_BITRATE_KBPS = 3000;

// 키프레임 간격(프레임 수). 짧을수록 새 시청자가 화면을 빨리 보지만, 키프레임은 크므로 같은 비트레이트에서 화질이 떨어진다
constexpr int KEYFRAME_INTERVAL = 30;

// RTP 타임스탬프의 1초. SDP의 "H264/90000"과 같은 값이어야 한다
constexpr int RTP_CLOCK_HZ = 90000;

// 시청자마다 RTCP를 보내는 평균 간격(초). RFC 3550의 기본값
constexpr int RTCP_INTERVAL_SEC = 5;
