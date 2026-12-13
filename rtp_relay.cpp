#include "rtp_relay.h"

#include "config.h"
#include "net_util.h"
#include "rtcp.h"

#include <cstdint>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <sstream>
#include <thread>

#include <arpa/inet.h>
#include <poll.h>
#include <sys/socket.h>

using namespace std;

static const size_t MAX_RTP_SIZE = 2048;

// 시청자 한 명의 정보. 이 파일 안에서만 쓴다
struct Viewer {
    struct sockaddr_in rtp_to;     // 영상을 보낼 곳 (클라이언트 IP : RTP 포트)
    int            rtcp_port;      // 클라이언트의 RTCP 포트 (RTCP를 누가 보냈는지 구분)
    struct in_addr source_ip;      // 클라이언트가 접속해 온 서버 주소 -> 영상도 이 주소에서 보낸다
    bool     paused = false;       // PAUSE로 멈춰 있는가
    bool     started = false;      // 첫 키프레임(SPS)을 만나 송출을 시작했는가
    uint16_t seq_base = 0;         // 이 시청자의 첫 패킷이 원본에서 가졌던 seq/timestamp
    uint32_t ts_base = 0;
    RtpStart start;                // 이번 재생의 첫 패킷이 가질 seq/timestamp (처음에는 0, PAUSE 뒤에는 멈춘 곳의 다음)
    RtpStart last;                 // 마지막으로 보낸 패킷의 seq/timestamp
    uint32_t ssrc = 0;             // 시청자마다 다른 스트림 번호
    unsigned long sent = 0;
    std::chrono::steady_clock::time_point last_rtcp;    // 마지막으로 RTCP를 받은 시각
    std::unique_ptr<RtcpSession> rtcp;                  // 이 시청자의 RTCP (oRTP 세션)
};

static std::mutex               g_viewers_mtx;
static std::map<string, Viewer> g_viewers;        // Session ID -> 시청자
static int g_rtp_fd = -1;                         // 모든 시청자에게 영상을 보내는 소켓 (60002)
static int g_rtcp_fd = -1;                        // 모든 시청자의 RTCP를 받는 소켓 (60003)

static uint32_t randomSsrc() {
    static thread_local std::mt19937 gen{std::random_device{}()};
    return gen();
}

static bool sendToViewer(int fd, const Viewer &v, int port, const unsigned char *data, size_t size);

void addViewer(const string &session_id, const string &client_ip, int rtp_port, int rtcp_port, const string &server_ip) {
    std::lock_guard<std::mutex> lock(g_viewers_mtx);
    Viewer &v = g_viewers[session_id];   // PAUSE 했던 시청자면 있던 것을 그대로 써서, 같은 스트림을 멈춘 곳의 번호부터 이어 간다
    bool is_new = !v.rtcp;
    memset(&v.rtp_to, 0, sizeof(v.rtp_to));
    v.rtp_to.sin_family = AF_INET;
    v.rtp_to.sin_port = htons(rtp_port);
    inet_pton(AF_INET, client_ip.c_str(), &v.rtp_to.sin_addr);
    inet_pton(AF_INET, server_ip.c_str(), &v.source_ip);
    v.rtcp_port = rtcp_port;
    v.paused = false;
    v.last_rtcp = std::chrono::steady_clock::now();
    if (is_new) {
        v.ssrc = randomSsrc();
        // oRTP가 완성한 패킷을 이 시청자에게 보낸다. map에 든 Viewer는 지울 때까지 자리가 바뀌지 않으므로 참조로 잡아도 된다
        v.rtcp = std::make_unique<RtcpSession>(v.ssrc, "rtsp_server@" + server_ip, RTCP_INTERVAL_SEC * 1000,
            [&v](bool is_rtp, const uint8_t *data, size_t size) {
                return is_rtp ? sendToViewer(g_rtp_fd, v, ntohs(v.rtp_to.sin_port), data, size)
                              : sendToViewer(g_rtcp_fd, v, v.rtcp_port, data, size);
            });
    }
    cout << "👀 [VIEWER] " << (is_new ? "추가" : "다시 재생") << ": " << server_ip << ":" << SERVER_RTP_PORT << " -> " << client_ip << ":" << rtp_port
         << " (현재 " << g_viewers.size() << "명)" << endl;
}

// 재생 중이면 마지막으로 보낸 패킷의 다음 번호, 아니면 다음 재생이 시작할 번호. (g_viewers_mtx를 잡은 상태에서 호출)
static RtpStart nextRtp(const Viewer &v) {
    if (!v.started) return v.start;
    RtpStart next;
    next.seq = v.last.seq + 1;
    next.timestamp = v.last.timestamp + RTP_CLOCK_HZ / CAMERA_FPS;   // 한 프레임 뒤
    return next;
}

void pauseViewer(const string &session_id) {
    std::lock_guard<std::mutex> lock(g_viewers_mtx);
    auto it = g_viewers.find(session_id);
    if (it == g_viewers.end()) return;
    Viewer &v = it->second;
    v.start = nextRtp(v);   // 다시 재생할 때 이어 갈 번호를 기억해 둔다
    v.started = false;      // 다시 재생하면 키프레임부터 새로 시작한다
    v.paused = true;
    cout << "⏸️ [VIEWER] 일시정지: RTP " << v.sent << "개 보냄, 다음 seq " << v.start.seq << endl;
}

RtpStart nextRtpOf(const string &session_id) {
    std::lock_guard<std::mutex> lock(g_viewers_mtx);
    auto it = g_viewers.find(session_id);
    return it == g_viewers.end() ? RtpStart{} : nextRtp(it->second);
}

void removeViewer(const string &session_id) {
    std::lock_guard<std::mutex> lock(g_viewers_mtx);
    auto it = g_viewers.find(session_id);
    if (it == g_viewers.end()) return;
    unsigned long sent = it->second.sent;
    it->second.rtcp->sendBye();   // BYE: 영상이 끝났음을 알린다
    g_viewers.erase(it);
    cout << "👋 [VIEWER] 제거: RTP " << sent << "개 보냄 (현재 " << g_viewers.size() << "명)" << endl;
}

// 이 세션의 시청자가 마지막으로 RTCP를 보낸 시각. 시청자가 아니면 아주 옛날
std::chrono::steady_clock::time_point lastRtcpOf(const string &session_id) {
    std::lock_guard<std::mutex> lock(g_viewers_mtx);
    auto it = g_viewers.find(session_id);
    return it == g_viewers.end() ? std::chrono::steady_clock::time_point::min() : it->second.last_rtcp;
}

// SPS로 시작하는 RTP 패킷인가. 키프레임(IDR) 바로 앞에 SPS가 오므로, 여기서부터 보내면 바로 디코딩할 수 있다
static bool startsWithSps(const unsigned char *pkt, size_t n) {
    size_t payload = 12 + 4 * (pkt[0] & 0x0F);       // RTP 헤더 12바이트 + CSRC
    if (n <= payload) return false;
    int type = pkt[payload] & 0x1F;                  // H.264 NAL 종류
    if (type == 24 && n > payload + 3) type = pkt[payload + 3] & 0x1F;  // STAP-A면 그 안의 첫 NAL
    return type == 7;
}

// 시청자의 port로 UDP 패킷 하나를 보낸다 (RTP, RTCP 공통)
static bool sendToViewer(int fd, const Viewer &v, int port, const unsigned char *data, size_t size) {
    struct iovec iov = { (void *)data, size };
    struct sockaddr_in to = v.rtp_to;
    to.sin_port = htons(port);
    alignas(struct cmsghdr) char ctrl[CMSG_SPACE(sizeof(struct in_pktinfo))];
    memset(ctrl, 0, sizeof(ctrl));
    struct msghdr msg;
    memset(&msg, 0, sizeof(msg));
    msg.msg_name = &to;
    msg.msg_namelen = sizeof(to);
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = ctrl;
    msg.msg_controllen = sizeof(ctrl);
    // IP_PKTINFO: 소켓 하나로 보내면서 출발지 주소만 시청자마다 다르게 정한다
    struct cmsghdr *cm = CMSG_FIRSTHDR(&msg);
    cm->cmsg_level = IPPROTO_IP;
    cm->cmsg_type = IP_PKTINFO;
    cm->cmsg_len = CMSG_LEN(sizeof(struct in_pktinfo));
    struct in_pktinfo info;
    memset(&info, 0, sizeof(info));
    info.ipi_spec_dst = v.source_ip;
    memcpy(CMSG_DATA(cm), &info, sizeof(info));

    // MSG_DONTWAIT: 한 시청자에게 보내기가 막혀도 다른 시청자를 기다리게 하지 않는다
    return sendmsg(fd, &msg, MSG_DONTWAIT) >= 0;
}

// RTP 패킷 하나를 시청자 한 명에게 보낸다. seq/timestamp/SSRC는 그 시청자 기준으로 바꿔 쓴다
static void sendRtpTo(Viewer &v, const unsigned char *pkt, size_t n) {
    if (v.paused) return;

    uint16_t seq;
    uint32_t ts;
    memcpy(&seq, pkt + 2, 2);
    memcpy(&ts, pkt + 4, 4);
    seq = ntohs(seq);
    ts = ntohl(ts);

    bool first = !v.started;
    if (first) {
        if (!startsWithSps(pkt, n)) return;          // 키프레임이 올 때까지 기다린다
        v.started = true;
        v.seq_base = seq;
        v.ts_base = ts;
    }

    // 첫 패킷이 RTP-Info로 알려준 값(v.start)이 되도록 맞춘다
    v.last.seq = seq - v.seq_base + v.start.seq;
    uint32_t new_ts = ts - v.ts_base + v.start.timestamp;
    bool new_frame = first || new_ts != v.last.timestamp;
    v.last.timestamp = new_ts;
    unsigned char out[MAX_RTP_SIZE];
    memcpy(out, pkt, n);
    uint16_t out_seq = htons(v.last.seq);
    uint32_t out_ts = htonl(v.last.timestamp);
    uint32_t out_ssrc = htonl(v.ssrc);
    memcpy(out + 2, &out_seq, 2);
    memcpy(out + 4, &out_ts, 4);
    memcpy(out + 8, &out_ssrc, 4);
    if (v.rtcp->sendRtp(out, n, v.last.timestamp)) v.sent++;

    // SR에는 "지금 시각"과 "마지막 영상의 timestamp"가 함께 적히므로, 둘이 맞도록 새 프레임을 막 보낸 이때 보낸다
    if (new_frame) v.rtcp->sendReportIfDue();
}

// [중계 스레드] GStreamer가 내부 소켓으로 보낸 RTP 패킷을 재생 중인 시청자 모두에게 복사해서 보낸다
void relayWorker(int relay_fd, const std::atomic<bool> &running) {
    unsigned char pkt[MAX_RTP_SIZE];
    while (running) {
        struct pollfd p = { relay_fd, POLLIN, 0 };
        if (poll(&p, 1, 100) <= 0) continue;         // 100ms마다 종료 여부 확인
        ssize_t n = recv(relay_fd, pkt, sizeof(pkt), MSG_DONTWAIT);
        if (n <= 12) continue;
        std::lock_guard<std::mutex> lock(g_viewers_mtx);
        for (auto &entry : g_viewers) sendRtpTo(entry.second, pkt, (size_t)n);
    }
}

// 시청자가 보낸 RTCP 하나를 처리한다. 같은 IP에서 여러 명이 볼 수 있으므로 IP와 RTCP 포트를 모두 비교한다
static void handleRtcp(const unsigned char *pkt, size_t n, const struct sockaddr_in &from) {
    std::lock_guard<std::mutex> lock(g_viewers_mtx);
    for (auto &entry : g_viewers) {
        Viewer &v = entry.second;
        if (v.rtp_to.sin_addr.s_addr != from.sin_addr.s_addr || v.rtcp_port != ntohs(from.sin_port)) continue;

        RtcpInfo info = v.rtcp->receive(pkt, n);
        if (!info.valid) continue;
        if (!info.bye) v.last_rtcp = std::chrono::steady_clock::now();   // 살아 있음 (세션 타임아웃 연장)
        if (info.has_report) {
            const ReceptionReport &r = info.report;
            std::ostringstream log;   // 다른 스레드의 로그와 섞이지 않도록 한 줄을 다 만들어 한 번에 찍는다
            log << std::fixed << std::setprecision(1) << "📶 [RTCP] 포트 " << v.rtcp_port << ": 손실 " << r.lost_percent
                << "% (누적 " << r.lost_total << "개), 지터 " << r.jitter_ms << "ms, 왕복 ";
            if (r.rtt_ms < 0) log << "측정 전\n";
            else log << r.rtt_ms << "ms\n";
            cout << log.str() << std::flush;
        }
    }
}

// [RTCP 스레드] 시청자가 보낸 RTCP를 받는다. 보내는 것은 중계 스레드가 영상을 보내면서 함께 한다
static void rtcpWorker() {
    unsigned char pkt[1500];
    while (true) {
        struct sockaddr_in from;
        socklen_t len = sizeof(from);
        ssize_t n = recvfrom(g_rtcp_fd, pkt, sizeof(pkt), 0, (struct sockaddr*)&from, &len);
        if (n > 0) handleRtcp(pkt, (size_t)n, from);
    }
}

bool startRtp() {
    g_rtp_fd = openUdpSocket(INADDR_ANY, SERVER_RTP_PORT);
    g_rtcp_fd = openUdpSocket(INADDR_ANY, SERVER_RTCP_PORT);
    if (g_rtp_fd < 0 || g_rtcp_fd < 0) return false;
    std::thread(rtcpWorker).detach();
    return true;
}
