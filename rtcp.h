// 시청자 한 명의 RTCP. 만들기, 보낼 시각 정하기, 해석, 왕복 시간 계산을 모두 oRTP 라이브러리에 맡긴다.
// oRTP는 rtcp.cpp에서만 쓴다
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

// 클라이언트의 수신 보고(RR) 내용
struct ReceptionReport {
    double  lost_percent = 0;   // 지난번 보고 뒤의 손실률(%)
    int32_t lost_total = 0;     // 지금까지 잃어버린 패킷 수
    double  jitter_ms = 0;      // 패킷 도착 간격의 흔들림(ms)
    double  rtt_ms = -1;        // 왕복 시간(ms). 클라이언트가 아직 SR을 받지 못했으면 -1
};

struct RtcpInfo {
    bool valid = false;         // 올바른 RTCP인가
    bool bye = false;           // BYE가 들어 있는가
    bool has_report = false;    // 내 스트림에 대한 수신 보고가 들어 있는가
    ReceptionReport report;
};

// 여러 스레드에서 쓸 때는 부르는 쪽에서 잠가야 한다 (rtp_relay의 g_viewers_mtx)
class RtcpSession {
public:
    // 완성된 패킷을 실제로 내보내는 함수. is_rtp가 true면 영상(RTP), false면 RTCP
    using Sender = std::function<bool(bool is_rtp, const uint8_t *data, std::size_t size)>;

    // interval_ms: RTCP를 보내는 평균 간격
    RtcpSession(uint32_t ssrc, const std::string &cname, int interval_ms, Sender sender);
    ~RtcpSession();

    // 영상 패킷 하나를 보낸다. SR에 적을 패킷 수와 바이트 수를 oRTP가 여기서 센다
    bool sendRtp(const uint8_t *packet, std::size_t size, uint32_t timestamp);

    // 보낼 때가 됐으면 SR과 SDES를 보낸다. SR에는 마지막 영상의 timestamp가 적히므로 새 프레임을 보낸 직후에 부르는 것이 정확하다
    void sendReportIfDue();

    // 이 스트림이 끝났음을 알린다
    void sendBye();

    // 받은 RTCP를 해석한다
    RtcpInfo receive(const uint8_t *data, std::size_t size);

private:
    struct Impl;                  // oRTP를 쓰는 부분은 rtcp.cpp에 숨긴다
    std::unique_ptr<Impl> impl;
};
