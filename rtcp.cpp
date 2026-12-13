#include "rtcp.h"

#include "config.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <deque>
#include <mutex>
#include <vector>

#include <sys/time.h>

#include <ortp/ortp.h>

using namespace std;

// 받은 RTCP를 oRTP에 넘기기 전에 검사해서, 우리가 쓰는 SR/RR/BYE만 골라낸다. 이상한 패킷이면 빈 것을 돌려준다.
// oRTP는 "보고가 몇 개 들었다"는 값을 실제 길이와 비교하지 않아서, 거짓으로 적힌 패킷이 오면 메모리 밖을 읽는다
static vector<uint8_t> keepSafeRtcp(const uint8_t *data, size_t size) {
    vector<uint8_t> safe;
    for (size_t pos = 0; pos < size;) {
        rtcp_common_header_t head;
        if (size - pos < sizeof(head)) return {};
        memcpy(&head, data + pos, sizeof(head));
        size_t len = (rtcp_common_header_get_length(&head) + 1) * 4;
        if (rtcp_common_header_get_version(&head) != 2 || len > size - pos) return {};

        int type = rtcp_common_header_get_packet_type(&head);
        size_t count = rtcp_common_header_get_rc(&head);
        size_t need = 0;                    // 적힌 개수대로라면 있어야 할 길이. 0이면 쓰지 않는 종류
        if (type == RTCP_SR) need = 8 + sizeof(sender_info_t) + count * sizeof(report_block_t);
        if (type == RTCP_RR) need = 8 + count * sizeof(report_block_t);
        if (type == RTCP_BYE) need = 4 + count * 4;
        if (pos == 0 && type != RTCP_SR && type != RTCP_RR) return {};   // 첫 패킷은 SR이나 RR이어야 한다
        if (need > len) return {};
        if (need > 0) safe.insert(safe.end(), data + pos, data + pos + len);
        pos += len;
    }
    return safe;
}

struct RtcpSession::Impl {
    // oRTP가 패킷을 보내고 받는 통로. 우리가 이미 연 소켓을 쓰도록 바꿔 끼운다
    struct Channel {
        Impl *owner;
        bool is_rtp;
    };

    Sender sender;
    uint32_t ssrc;
    RtpSession *session = nullptr;
    OrtpEvQueue *events = nullptr;          // oRTP가 RTCP를 받았을 때 알려 주는 곳
    uint32_t read_clock = 0;                // oRTP에게 읽기를 시킬 때 넘기는 시각 값
    Channel rtp{this, true}, rtcp{this, false};
    std::deque<std::vector<uint8_t>> inbox; // 받았지만 oRTP가 아직 읽지 않은 RTCP

    // --- oRTP가 부르는 함수들 ---
    static ortp_socket_t getSocket(RtpTransport *) { return -1; }   // 소켓은 rtp_relay가 관리한다

    static int onSend(RtpTransport *t, mblk_t *m, int, const struct sockaddr *, socklen_t) {
        Channel *c = (Channel *)t->data;
        msgpullup(m, -1);                   // 여러 조각이면 하나로 합친다
        size_t size = (size_t)(m->b_wptr - m->b_rptr);
        if (c->owner->sender(c->is_rtp, m->b_rptr, size)) return (int)size;
        errno = EWOULDBLOCK;
        return -1;
    }

    static int onReceive(RtpTransport *t, mblk_t *m, int, struct sockaddr *from, socklen_t *from_len) {
        Channel *c = (Channel *)t->data;
        if (c->is_rtp || c->owner->inbox.empty()) {
            errno = EWOULDBLOCK;            // 읽을 것이 없다
            return -1;
        }
        std::vector<uint8_t> packet = std::move(c->owner->inbox.front());
        c->owner->inbox.pop_front();
        size_t size = std::min(packet.size(), (size_t)RTCP_MAX_RECV_BUFSIZE);
        memcpy(m->b_wptr, packet.data(), size);
        gettimeofday(&m->timestamp, NULL);  // 받은 시각. oRTP가 왕복 시간을 계산할 때 쓴다
        if (from && from_len) memset(from, 0, *from_len);
        return (int)size;
    }

    static void onClose(RtpTransport *) {}
    static void onDestroy(RtpTransport *t) { ortp_free(t); }

    static RtpTransport *makeTransport(Channel *c) {
        RtpTransport *t = (RtpTransport *)ortp_malloc0(sizeof(RtpTransport));
        t->data = c;
        t->t_getsocket = getSocket;
        t->t_sendto = onSend;
        t->t_recvfrom = onReceive;
        t->t_close = onClose;
        t->t_destroy = onDestroy;
        return t;
    }

    // 보고 블록 하나의 값을 꺼낸다
    ReceptionReport readReport(const report_block_t *block) const {
        ReceptionReport r;
        r.lost_percent = report_block_get_fraction_lost(block) * 100.0 / 256;
        r.lost_total = report_block_get_cum_packet_lost(block);
        // 누적 손실이 음수면 실제로는 잃어버린 것이 없다. VLC는 이때 손실률 칸에 음수를 적어 보내서 99%처럼 보이므로 0으로 본다
        if (r.lost_total < 0) r.lost_percent = 0;
        r.jitter_ms = report_block_get_interarrival_jitter(block) * 1000.0 / RTP_CLOCK_HZ;
        if (report_block_get_last_SR_time(block) != 0) r.rtt_ms = rtp_session_get_round_trip_propagation(session) * 1000.0;
        return r;
    }

    // oRTP가 받은 RTCP 하나를 읽는다. 여러 개가 한 패킷에 붙어 올 수 있다(compound)
    void readPacket(mblk_t *m, RtcpInfo &info) const {
        info.valid = true;
        do {
            bool rr = rtcp_is_RR(m), sr = rtcp_is_SR(m);
            if (rtcp_is_BYE(m)) info.bye = true;
            if (!rr && !sr) continue;
            int count = rtcp_common_header_get_rc(rtcp_get_common_header(m));
            for (int i = 0; i < count; i++) {
                const report_block_t *block = rr ? rtcp_RR_get_report_block(m, i) : rtcp_SR_get_report_block(m, i);
                if (!block || report_block_get_ssrc(block) != ssrc) continue;   // 다른 스트림에 대한 보고
                info.has_report = true;
                info.report = readReport(block);
            }
        } while (rtcp_next_packet(m));
    }

    RtcpInfo readEvents() {
        RtcpInfo info;
        while (OrtpEvent *e = ortp_ev_queue_get(events)) {
            OrtpEventData *d = ortp_event_get_data(e);
            if (ortp_event_get_type(e) == ORTP_EVENT_RTCP_PACKET_RECEIVED && d->packet) readPacket(d->packet, info);
            ortp_event_destroy(e);
        }
        return info;
    }
};

RtcpSession::RtcpSession(uint32_t ssrc, const string &cname, int interval_ms, Sender sender) : impl(new Impl) {
    static std::once_flag once;
    std::call_once(once, [] {
        ortp_init();
        ortp_set_log_level_mask(NULL, ORTP_FATAL);   // 이상한 패킷이 오거나 시청자에게 못 보낼 때마다 로그가 찍히지 않게 한다
    });

    impl->sender = std::move(sender);
    impl->ssrc = ssrc;
    RtpSession *s = impl->session = rtp_session_new(RTP_SESSION_SENDONLY);
    RtpTransport *rtp = nullptr, *rtcp = nullptr;
    rtp_session_get_transports(s, &rtp, &rtcp);
    meta_rtp_transport_set_endpoint(rtp, Impl::makeTransport(&impl->rtp));
    meta_rtp_transport_set_endpoint(rtcp, Impl::makeTransport(&impl->rtcp));
    rtp_session_set_ssrc(s, ssrc);
    rtp_session_set_source_description(s, cname.c_str(), NULL, NULL, NULL, NULL, "rtsp_server", NULL);
    rtp_session_set_rtcp_report_interval(s, interval_ms);
    impl->events = ortp_ev_queue_new();
    rtp_session_register_event_queue(s, impl->events);
}

RtcpSession::~RtcpSession() {
    rtp_session_unregister_event_queue(impl->session, impl->events);
    ortp_ev_queue_destroy(impl->events);
    rtp_session_destroy(impl->session);
}

bool RtcpSession::sendRtp(const uint8_t *packet, size_t size, uint32_t timestamp) {
    mblk_t *m = rtp_session_create_packet_raw(packet, size);
    // oRTP는 보내기 직전에 헤더를 네트워크 바이트 순서로 바꾼다. 이미 바뀐 패킷을 받았으므로 되돌려 놓는다
    rtp_header_t *h = (rtp_header_t *)m->b_rptr;
    h->seq_number = ntohs(h->seq_number);
    h->timestamp = ntohl(h->timestamp);
    h->ssrc = ntohl(h->ssrc);
    return rtp_session_sendm_with_ts(impl->session, m, timestamp) >= 0;
}

void RtcpSession::sendReportIfDue() {
    rtp_session_rtcp_process_send(impl->session);
}

void RtcpSession::sendBye() {
    rtp_session_bye(impl->session, NULL);
}

RtcpInfo RtcpSession::receive(const uint8_t *data, size_t size) {
    vector<uint8_t> packet = keepSafeRtcp(data, size);
    if (packet.empty()) return RtcpInfo{};
    impl->inbox.push_back(std::move(packet));
    // oRTP에게 받은 것을 읽게 한다. oRTP는 시각 값이 커져야 새로 읽고, 맨 처음에는 준비만 하고 읽지 않으므로 다 읽을 때까지 부른다
    for (int i = 0; i < 3 && !impl->inbox.empty(); i++) {
        if (mblk_t *m = rtp_session_recvm_with_ts(impl->session, ++impl->read_clock)) freemsg(m);   // 클라이언트는 영상을 보내지 않으므로 버린다
    }
    impl->inbox.clear();
    return impl->readEvents();
}
