// 동시 시청: GStreamer -> 127.0.0.1(중계 소켓) -> 중계 스레드 -> 재생 중인 시청자 모두
// 시청자 목록과 RTP/RTCP 소켓은 rtp_relay.cpp 안에만 있고, 밖에서는 아래 함수로만 다룬다
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>

// 시청자가 다음에 받을 RTP 패킷의 시퀀스 번호/타임스탬프. PLAY 응답의 RTP-Info로 알려준다
struct RtpStart {
    uint16_t seq = 0;
    uint32_t timestamp = 0;
};

// RTP/RTCP 소켓을 열고 RTCP 스레드를 시작한다. 서버를 켤 때 한 번만 부른다. 포트를 열 수 없으면 false
bool startRtp();

// 시청자를 목록에 넣는다. 다음 키프레임부터 영상을 받기 시작한다. 멈춰 있던 시청자면 멈춘 곳의 번호부터 이어서 보낸다
void addViewer(const std::string &session_id, const std::string &client_ip, int rtp_port, int rtcp_port, const std::string &server_ip);

// 시청자에게 영상 보내기를 멈춘다 (PAUSE). 다시 이어서 볼 수 있도록 목록에는 남겨 둔다
void pauseViewer(const std::string &session_id);

// 이 시청자가 다음에 받을 패킷 번호. 처음 보는 시청자면 0, 0
RtpStart nextRtpOf(const std::string &session_id);

// 시청자를 목록에서 뺀다. 목록에 없으면 아무 일도 하지 않는다
void removeViewer(const std::string &session_id);

// 이 세션의 시청자가 마지막으로 RTCP를 보낸 시각. 시청자가 아니면 아주 옛날
std::chrono::steady_clock::time_point lastRtcpOf(const std::string &session_id);

// [중계 스레드] relay_fd로 들어온 RTP 패킷을 시청자 모두에게 복사해서 보낸다. running이 false가 되면 끝난다
void relayWorker(int relay_fd, const std::atomic<bool> &running);
