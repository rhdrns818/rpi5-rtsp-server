// rtcp 단위 테스트: 소켓 대신 가짜 보내기 함수를 끼워 oRTP로 만든 RTCP를 확인한다 (make test)
#include "../rtcp.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <vector>

#include <unistd.h>

using namespace std;
using Bytes = vector<uint8_t>;

static int g_total = 0, g_failed = 0;
static void check(const string &name, bool ok) {
    g_total++;
    if (!ok) g_failed++;
    cout << (ok ? "[통과] " : "[실패] ") << name << endl;
}
static uint32_t get32(const Bytes &b, size_t i) { return (uint32_t)b[i] << 24 | b[i + 1] << 16 | b[i + 2] << 8 | b[i + 3]; }
static bool near(double a, double b, double e = 0.01) { return fabs(a - b) < e; }
static const uint32_t ME = 0x11223344;

// compound 안에서 종류가 type인 패킷을 찾는다. 없으면 빈 것
static Bytes find(const Bytes &b, int type) {
    for (size_t i = 0; i + 4 <= b.size();) {
        size_t len = ((b[i + 2] << 8 | b[i + 3]) + 1) * 4;
        if (b[i + 1] == type) return Bytes(b.begin() + i, b.begin() + i + len);
        i += len;
    }
    return {};
}
// 보고 블록이 하나 든 RR. 손실 25%, 지터 900(10ms)
static Bytes rr(uint32_t ssrc, uint32_t lost, uint32_t lsr = 0, uint32_t dlsr = 0) {
    Bytes p = { 0x81, 201, 0, 7, 9, 9, 9, 9 };
    for (uint32_t v : { ssrc, 0x40000000u | lost, 1000u, 900u, lsr, dlsr })
        for (int s = 24; s >= 0; s -= 8) p.push_back((uint8_t)(v >> s));
    return p;
}
static Bytes join(Bytes a, const Bytes &b) { a.insert(a.end(), b.begin(), b.end()); return a; }

int main() {
    vector<Bytes> rtp, rtcp;
    bool send_ok = true;
    RtcpSession s(ME, "me@1.2.3.4", 500, [&](bool is_rtp, const uint8_t *d, size_t n) {
        (is_rtp ? rtp : rtcp).emplace_back(d, d + n);
        return send_ok;
    });
    auto receive = [&](const Bytes &b) { return s.receive(b.data(), b.size()); };

    Bytes pkt(112, 7);
    const uint8_t head[12] = { 0x80, 0xE0, 0x12, 0x34, 0, 0, 0, 0, 0x11, 0x22, 0x33, 0x44 };
    copy(head, head + 12, pkt.begin());
    check("영상: 보내기에 성공하면 true", s.sendRtp(pkt.data(), pkt.size(), 0));
    check("영상: 번호와 내용이 바뀌지 않는다", rtp.size() == 1 && rtp[0] == pkt);
    for (int i = 1; i < 30 || rtcp.empty(); i++) {
        s.sendRtp(pkt.data(), pkt.size(), i * 3000);
        s.sendReportIfDue();
        usleep(33000);
        if (i > 100) break;
    }
    check("SR: 때가 되면 저절로 보낸다", !rtcp.empty());
    if (rtcp.empty()) return 1;
    Bytes sr = find(rtcp[0], 200), sdes = find(rtcp[0], 202);
    check("SR: 내 SSRC가 적혀 있다", sr.size() >= 28 && get32(sr, 4) == ME);
    check("SR: 패킷 수와 바이트 수가 맞다", get32(sr, 24) == get32(sr, 20) * 100 && get32(sr, 20) > 0 && get32(sr, 20) <= rtp.size());
    check("SR: 마지막 영상의 timestamp가 적혀 있다", get32(sr, 16) == (get32(sr, 20) - 1) * 3000);
    check("SR: NTP 시각이 2020년 이후다", get32(sr, 8) > 2208988800u + 1577836800u);
    check("SDES: 이름이 들어 있다", string(sdes.begin(), sdes.end()).find("me@1.2.3.4") != string::npos);

    RtcpInfo i = receive(rr(ME, 100));
    check("RR: 올바른 RTCP로 읽는다", i.valid && i.has_report && !i.bye);
    check("RR: 손실률 25%, 누적 100개", near(i.report.lost_percent, 25) && i.report.lost_total == 100);
    check("RR: 지터 10ms", near(i.report.jitter_ms, 10));
    check("RR: SR을 받은 적이 없으면 왕복 시간은 -1", i.report.rtt_ms == -1);
    i = receive(rr(ME, 0xFFFFFF));
    check("RR: 누적 손실이 음수면 손실률은 0", i.report.lost_total == -1 && i.report.lost_percent == 0);
    i = receive(rr(0x99999999, 5));
    check("RR: 다른 스트림의 보고는 쓰지 않는다", i.valid && !i.has_report);

    // 왕복 시간: 새 SR을 하나 받고 200ms 뒤에(보내기 반복의 33ms 포함), 그중 100ms는 쥐고 있었다고 답한다 -> 100ms
    size_t n = rtcp.size();
    for (int k = 0; k < 100 && rtcp.size() == n; k++) { s.sendRtp(pkt.data(), pkt.size(), 300000 + k * 3000); s.sendReportIfDue(); usleep(33000); }
    sr = find(rtcp.back(), 200);
    uint32_t lsr = get32(sr, 8) << 16 | get32(sr, 12) >> 16;
    usleep(167000);
    i = receive(rr(ME, 0, lsr, 6554));
    check("RR: 왕복 시간이 100ms 정도다", near(i.report.rtt_ms, 100, 15));

    i = receive(join(rr(ME, 1), { 0x81, 203, 0, 1, 9, 9, 9, 9 }));
    check("여러 개가 붙어 와도 모두 읽는다", i.valid && i.has_report && i.bye);
    check("버전이 다르면 잘못됨", !receive({ 0x40, 201, 0, 1, 0, 0, 0, 9 }).valid);
    check("너무 짧으면 잘못됨", !receive({ 0x80, 201 }).valid);
    check("첫 패킷이 BYE면 잘못됨", !receive({ 0x81, 203, 0, 1, 0, 0, 0, 9 }).valid);
    check("적힌 길이가 실제보다 길면 잘못됨", !receive({ 0x80, 201, 0xFF, 0xFF, 0, 0, 0, 9 }).valid);
    check("보고 개수가 실제보다 많으면 보고를 읽지 않는다", !receive({ 0x9F, 201, 0, 1, 0, 0, 0, 9 }).has_report);
    srand(1);
    for (int k = 0; k < 50000; k++) {   // make test는 -fsanitize로 메모리 오류를 검사한다
        Bytes b(rand() % 200);
        for (auto &c : b) c = (uint8_t)rand();
        if (b.size() > 3) {
            b[0] = 0x80 | (b[0] & 0x1F); b[1] = 200 + rand() % 8;
            if (rand() % 2) { b[2] = 0; b[3] = (uint8_t)(b.size() / 4 - 1); }
        }
        receive(b);
    }
    check("이상한 RTCP 5만 개를 받아도 죽지 않는다", receive(rr(ME, 3)).report.lost_total == 3);

    send_ok = false;
    check("영상: 보내기에 실패하면 false", !s.sendRtp(pkt.data(), pkt.size(), 900000));
    send_ok = true;
    s.sendBye();
    Bytes bye = find(rtcp.back(), 203);
    check("BYE: 내 SSRC로 보낸다", bye.size() >= 8 && get32(bye, 4) == ME);

    cout << "\n" << g_total << "개 중 " << (g_total - g_failed) << "개 통과" << endl;
    return g_failed ? 1 : 0;
}
