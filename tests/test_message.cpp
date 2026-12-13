// rtsp_message 단위 테스트: 서버도 카메라도 켜지 않고 함수만 직접 불러 확인한다 (make test)
#include "../rtsp_message.h"

#include <iostream>

using namespace std;

static int g_total = 0, g_failed = 0;

static void check(const string &name, bool ok) {
    g_total++;
    if (!ok) g_failed++;
    cout << (ok ? "[통과] " : "[실패] ") << name << endl;
}

// 성공하면 "RTP-RTCP", 실패하면 "실패"
static string ports(const string &transport) {
    int rtp = 0, rtcp = 0;
    return parseClientPorts(transport, rtp, rtcp) ? to_string(rtp) + "-" + to_string(rtcp) : "실패";
}

static bool lineOk(const string &request) {
    string m, u, v;
    return parseRequestLine(request, m, u, v);
}

int main() {
    // --- parseRequestLine ---
    string m, u, v;
    check("요청 줄: 세 토큰으로 나눈다", parseRequestLine("PLAY rtsp://a/ RTSP/1.0\r\nCSeq: 1\r\n\r\n", m, u, v)
                                          && m == "PLAY" && u == "rtsp://a/" && v == "RTSP/1.0");
    check("요청 줄: 토큰이 모자라면 실패", !lineOk("HELLO\r\n\r\n"));
    check("요청 줄: 토큰이 많으면 실패", !lineOk("PLAY rtsp://a/ RTSP/1.0 X\r\n\r\n"));
    check("요청 줄: RTSP가 아니면 실패", !lineOk("GET / HTTP/1.1\r\n\r\n"));

    // --- getHeader ---
    string req = "SETUP rtsp://a/ RTSP/1.0\r\ncseq: 5\r\nX-CSeq: 9\r\nTransport:  RTP/AVP \r\nEmpty:\r\n\r\nBody: 1";
    check("헤더: 대소문자를 구분하지 않는다", getHeader(req, "CSeq") == "5");
    check("헤더: 값 앞뒤 공백을 뺀다", getHeader(req, "Transport") == "RTP/AVP");
    check("헤더: 값이 비어 있으면 빈 문자열", getHeader(req, "Empty") == "");
    check("헤더: 없으면 빈 문자열", getHeader(req, "Session") == "");
    check("헤더: 본문은 보지 않는다", getHeader(req, "Body") == "");

    // --- extractMessage ---
    string buf = "A b RTSP/1.0\r\nCS", msg;
    check("메시지: 덜 왔으면 NeedMore", extractMessage(buf, msg) == Extract::NeedMore);
    buf += "eq: 1\r\n\r\nB c RTSP/1.0\r\n\r\n";
    check("메시지: 나머지가 오면 첫 번째를 꺼낸다", extractMessage(buf, msg) == Extract::Ok && msg == "A b RTSP/1.0\r\nCSeq: 1\r\n\r\n");
    check("메시지: 붙어 온 두 번째도 꺼낸다", extractMessage(buf, msg) == Extract::Ok && msg == "B c RTSP/1.0\r\n\r\n" && buf.empty());
    buf = "\r\n\r\nA b RTSP/1.0\r\n\r\n";
    check("메시지: 앞의 빈 줄은 건너뛴다", extractMessage(buf, msg) == Extract::Ok && msg == "A b RTSP/1.0\r\n\r\n");
    buf = "A b RTSP/1.0\r\nContent-Length: 5\r\n\r\nhel";
    check("메시지: 본문이 덜 왔으면 NeedMore", extractMessage(buf, msg) == Extract::NeedMore);
    buf += "loNEXT";
    check("메시지: 본문까지 꺼내고 나머지는 남긴다", extractMessage(buf, msg) == Extract::Ok && buf == "NEXT");
    buf = "A b RTSP/1.0\r\nContent-Length: abc\r\n\r\n";
    check("메시지: Content-Length가 숫자가 아니면 Bad", extractMessage(buf, msg) == Extract::Bad);
    buf = "A b RTSP/1.0\r\nContent-Length: 70000\r\n\r\n";
    check("메시지: 본문이 64KB를 넘으면 Bad", extractMessage(buf, msg) == Extract::Bad);

    // --- parseClientPorts ---
    check("포트: 두 개", ports("RTP/AVP;unicast;client_port=50000-50001") == "50000-50001");
    check("포트: 뒤에 다른 값이 있어도 된다", ports("RTP/AVP;client_port=50000-50001;mode=play") == "50000-50001");
    check("포트: 하나면 RTCP는 +1", ports("RTP/AVP;client_port=50000") == "50000-50001");
    check("포트: 글자면 실패", ports("client_port=abc-def") == "실패");
    check("포트: 너무 큰 수여도 죽지 않고 실패", ports("client_port=99999999999-1") == "실패");
    check("포트: 0은 실패", ports("client_port=0-1") == "실패");
    check("포트: 65535 초과는 실패", ports("client_port=70000-70001") == "실패");
    check("포트: 65535 하나면 RTCP 자리가 없어 실패", ports("client_port=65535") == "실패");
    check("포트: client_port가 없으면 실패", ports("RTP/AVP/TCP;interleaved=0-1") == "실패");
    check("포트: 빈 값이면 실패", ports("") == "실패");

    // --- sessionIdOf, withSlash ---
    check("세션: timeout을 뗀다", sessionIdOf("ABC123;timeout=60") == "ABC123");
    check("세션: 뒤 공백을 뗀다", sessionIdOf("ABC123 ") == "ABC123");
    check("세션: 빈 값", sessionIdOf("") == "");
    check("URL: 끝에 /를 붙인다", withSlash("rtsp://a") == "rtsp://a/");
    check("URL: 이미 있으면 그대로", withSlash("rtsp://a/") == "rtsp://a/");

    cout << "\n" << g_total << "개 중 " << (g_total - g_failed) << "개 통과" << endl;
    return g_failed ? 1 : 0;
}
