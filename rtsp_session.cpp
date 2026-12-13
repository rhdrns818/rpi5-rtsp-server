#include "rtsp_session.h"

#include "config.h"
#include "net_util.h"
#include "rtp_relay.h"
#include "rtsp_message.h"
#include "stream.h"

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <random>
#include <sstream>

#include <poll.h>
#include <unistd.h>

#define BUFFER_SIZE 2048
// 서버가 지원하는 메서드 목록 (OPTIONS 응답과 501 응답에서 같이 사용)
#define PUBLIC_METHODS "OPTIONS, DESCRIBE, SETUP, PLAY, PAUSE, TEARDOWN, GET_PARAMETER"

using namespace std;

// 완성된 메시지가 생길 때까지 read를 반복한다. 연결이 끊겼거나 비정상 요청이면 false.
// SESSION_TIMEOUT_SEC 동안 클라이언트가 아무것도 보내지 않으면 timed_out = true로 false를 돌려준다.
// 그동안 이 세션의 시청자가 RTCP(수신 보고)를 보냈다면 살아 있는 것으로 보고 시간을 연장한다
static bool readNextMessage(int sock, string &buf, string &msg, const string &session_id, bool &timed_out) {
    timed_out = false;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(SESSION_TIMEOUT_SEC);
    while (true) {
        Extract r = extractMessage(buf, msg);
        if (r == Extract::Ok) return true;
        if (r == Extract::Bad || buf.size() > MAX_MESSAGE_SIZE) {
            string response = "RTSP/1.0 400 Bad Request\r\n\r\n";
            sendAll(sock, response);
            cout << ">> 비정상 메시지(크기 초과 또는 Content-Length 오류) -> 400 후 연결 종료" << endl;
            return false;
        }
        auto now = std::chrono::steady_clock::now();
        long remaining_ms = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        if (remaining_ms <= 0) {
            // RTSP 요청은 없었지만 RTCP가 왔다면, 마지막 RTCP를 기준으로 다시 기다린다
            auto last_rtcp = lastRtcpOf(session_id);
            if (last_rtcp > now - std::chrono::seconds(SESSION_TIMEOUT_SEC)) {
                deadline = last_rtcp + std::chrono::seconds(SESSION_TIMEOUT_SEC);
                continue;
            }
            timed_out = true;
            return false;
        }

        struct pollfd fds[1] = { { sock, POLLIN, 0 } };
        // 올림(+1): 1ms 미만이 남았을 때 0으로 잘려 쉬지 않고 도는 것을 막는다
        int pr = poll(fds, 1, (int)remaining_ms + 1);
        if (pr < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (pr == 0) continue;  // 시간 초과 -> 위에서 timed_out 처리

        if (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
            char chunk[BUFFER_SIZE];
            ssize_t n = read(sock, chunk, sizeof(chunk));
            if (n <= 0) return false;  // 연결 끊김
            buf.append(chunk, n);
        }
    }
}

// RTSP 세션 상태 (RFC 2326 Appendix A의 서버 상태 머신)
//   INIT --SETUP--> READY --PLAY--> PLAYING --PAUSE--> READY,  TEARDOWN이면 세션 종료
enum class SessionState { Init, Ready, Playing };

static const char *stateName(SessionState s) {
    switch (s) {
        case SessionState::Init:  return "INIT";
        case SessionState::Ready: return "READY";
        default:                  return "PLAYING";
    }
}

// 상태별로 받을 수 있는 메서드 (455 응답의 Allow 헤더에도 그대로 쓴다)
static string allowedMethods(SessionState s) {
    switch (s) {
        case SessionState::Init:  return "OPTIONS, DESCRIBE, SETUP, GET_PARAMETER";
        case SessionState::Ready: return "OPTIONS, DESCRIBE, SETUP, PLAY, TEARDOWN, GET_PARAMETER";
        default:                  return "OPTIONS, DESCRIBE, PLAY, PAUSE, TEARDOWN, GET_PARAMETER";
    }
}

// 지원하는 메서드인데 지금 상태에서 허용되지 않는 경우만 false (모르는 메서드는 뒤의 501 분기로 보낸다)
static bool methodAllowed(SessionState s, const string &method) {
    static const string known[] = {"OPTIONS", "DESCRIBE", "SETUP", "PLAY", "PAUSE", "TEARDOWN", "GET_PARAMETER"};
    bool is_known = false;
    for (const auto &k : known) if (k == method) is_known = true;
    if (!is_known) return true;
    string list = ", " + allowedMethods(s) + ",";
    return list.find(", " + method + ",") != string::npos;
}

// 추측하기 어려운 16자리 16진수 Session ID 발급
static string makeSessionId() {
    static thread_local std::mt19937_64 gen{std::random_device{}()};
    std::ostringstream os;
    os << std::hex << std::uppercase << std::setw(16) << std::setfill('0') << gen();
    return os.str();
}

// 클라이언트 연결 하나를 처리하는 스레드 함수 (연결마다 하나씩 실행된다)
void handleClient(int client_socket, string client_ip_str) {
    int client_rtp_port = 0;
    int client_rtcp_port = 0;

    cout << "\n[클라이언트 접속 성공] IP: " << client_ip_str << endl;

    string recv_buffer;  // 연결마다 하나: 아직 처리하지 않은 수신 바이트를 쌓아 둔다
    string content_base;                      // DESCRIBE에서 알려준 기준 URL (RTP-Info에도 사용)
    SessionState state = SessionState::Init;  // 연결마다 새 세션 상태
    string session_id;                        // SETUP에서 발급, 그 전에는 비어 있음

    while (true) {
        // 완성된 메시지 하나를 꺼낸다 (모자라면 read를 반복, 남는 바이트는 다음 차례로)
        string request;
        bool timed_out = false;
        if (!readNextMessage(client_socket, recv_buffer, request, session_id, timed_out)) {
            if (timed_out) {
                cout << "⏱️ [세션 타임아웃] " << SESSION_TIMEOUT_SEC << "초 동안 " << client_ip_str
                     << "에게서 요청도 RTCP도 없어 세션을 끝냅니다" << endl;
            }
            cout << "[클라이언트 세션 종료 - 제어 소켓을 닫습니다]" << endl;
            break;
        }

        cout << "클라이언트로부터 받은 요청:\n" << request << endl;

        // CSeq는 모든 요청에 필수 (RFC 2326) -> 없으면 무시하지 말고 400으로 알려준다
        // 헤더 이름은 대소문자를 구분하지 않으므로 getHeader로 찾는다 (cseq, CSEQ 모두 같은 헤더)
        string cseq_value = getHeader(request, "CSeq");
        if (cseq_value.empty()) {
            string response = "RTSP/1.0 400 Bad Request\r\n\r\n";
            sendAll(client_socket, response);
            cout << ">> CSeq 헤더 없음 -> 400 응답 전송" << endl;
            continue;
        }
        cout << ">> 파싱된 CSeq 번호: " << cseq_value << endl;

        // Request-Line 파싱: 첫 줄 "METHOD URI RTSP/1.0"만 보고 메서드를 정한다
        string method, uri, version;
        if (!parseRequestLine(request, method, uri, version)) {
            string response = "RTSP/1.0 400 Bad Request\r\nCSeq: " + cseq_value + "\r\n\r\n";
            sendAll(client_socket, response);
            cout << ">> Request-Line 형식 오류 -> 400 응답 전송" << endl;
            continue;
        }
        if (version != "RTSP/1.0") {
            string response = "RTSP/1.0 505 RTSP Version Not Supported\r\nCSeq: " + cseq_value + "\r\n\r\n";
            sendAll(client_socket, response);
            cout << ">> 지원하지 않는 버전(" << version << ") -> 505 응답 전송" << endl;
            continue;
        }
        cout << ">> 메서드: " << method << " / URI: " << uri << endl;

        // 상태 검사: 지금 상태에서 허용되지 않는 메서드는 455 + 허용 목록(Allow)
        if (!methodAllowed(state, method)) {
            string response = "RTSP/1.0 455 Method Not Valid in This State\r\n"
                              "CSeq: " + cseq_value + "\r\n"
                              "Allow: " + allowedMethods(state) + "\r\n"
                              "\r\n";
            sendAll(client_socket, response);
            cout << ">> [" << stateName(state) << "] 상태에서 " << method << " 불가 -> 455 응답 전송" << endl;
            continue;
        }

        // Session 검사: PLAY/PAUSE/TEARDOWN은 Session 헤더 필수, 다른 요청도 Session을 보냈다면 발급한 값과 같아야 한다
        string req_session = sessionIdOf(getHeader(request, "Session"));
        bool session_required = (method == "PLAY" || method == "PAUSE" || method == "TEARDOWN");
        if ((session_required || !req_session.empty()) && req_session != session_id) {
            string response = "RTSP/1.0 454 Session Not Found\r\nCSeq: " + cseq_value + "\r\n\r\n";
            sendAll(client_socket, response);
            cout << ">> Session 불일치(받음: '" << req_session << "', 발급: '" << session_id << "') -> 454 응답 전송" << endl;
            continue;
        }

        // 1. OPTIONS
        if (method == "OPTIONS") {
            string response = "RTSP/1.0 200 OK\r\nCSeq: " + cseq_value + "\r\nPublic: " PUBLIC_METHODS "\r\n\r\n";
            sendAll(client_socket, response);
            cout << ">> OPTIONS 응답 전송 완료" << endl;
        }
        
        // 2. DESCRIBE: SDP로 스트림 정보를 알려준다
        else if (method == "DESCRIBE") {
            // 상대 경로(a=control:trackID=0)를 풀 기준 URL. 클라이언트는 "기준 + trackID=0"으로 SETUP한다
            content_base = withSlash(uri);
            string server_ip = localIpOf(client_socket);  // 이 연결이 들어온 서버 쪽 IP (하드코딩 X)

            string sdp = "v=0\r\n"
                         "o=- " + to_string(time(nullptr)) + " 1 IN IP4 " + server_ip + "\r\n"  // 세션 ID, 버전, 서버 주소
                         "s=RTSP Session\r\n"
                         "c=IN IP4 0.0.0.0\r\n"     // 유니캐스트 RTSP에서는 실제 주소를 SETUP에서 정하므로 0.0.0.0
                         "t=0 0\r\n"
                         "a=control:*\r\n"          // 세션 전체(aggregate) 제어 URL = Content-Base
                         "m=video 0 RTP/AVP 96\r\n" // 포트는 SETUP에서 협상하므로 0
                         "a=rtpmap:96 H264/90000\r\n"
                         "a=fmtp:96 packetization-mode=1\r\n"  // rtph264pay는 FU-A 분할(mode 1)을 쓴다
                         "a=control:trackID=0\r\n"; // 이 비디오 트랙의 제어 URL (Content-Base 기준 상대 경로)

            string response = "RTSP/1.0 200 OK\r\n"
                              "CSeq: " + cseq_value + "\r\n"
                              "Content-Base: " + content_base + "\r\n"
                              "Content-Type: application/sdp\r\n"
                              "Content-Length: " + to_string(sdp.length()) + "\r\n"
                              "\r\n" + sdp; 

            sendAll(client_socket, response);
            cout << ">> DESCRIBE 응답 전송 완료" << endl;
        }
        
        // 3. SETUP
        else if (method == "SETUP") {
            int rtp_port = 0, rtcp_port = 0;
            if (!parseClientPorts(getHeader(request, "Transport"), rtp_port, rtcp_port)) {
                // client_port가 없거나(TCP interleaved 요청 등) 값이 잘못됨 -> 461로 거절
                string response = "RTSP/1.0 461 Unsupported Transport\r\n"
                                  "CSeq: " + cseq_value + "\r\n"
                                  "\r\n";
                sendAll(client_socket, response);
                cout << ">> [SETUP] Transport 헤더 해석 실패 -> 461 응답 전송" << endl;
                continue;
            }
            if (session_id.empty()) session_id = makeSessionId();  // 첫 SETUP에서 발급

            client_rtp_port = rtp_port;
            client_rtcp_port = rtcp_port;
            cout << ">> [SETUP] 클라이언트 대상 포트 획득 -> RTP: " << client_rtp_port << endl;

            state = SessionState::Ready;

            string response = "RTSP/1.0 200 OK\r\n"
                              "CSeq: " + cseq_value + "\r\n"
                              "Session: " + session_id + ";timeout=" + to_string(SESSION_TIMEOUT_SEC) + "\r\n"  // 발급한 ID + 세션 타임아웃(초)
                              "Transport: RTP/AVP;unicast;client_port=" + to_string(client_rtp_port) + "-" + to_string(client_rtcp_port) +
                              ";server_port=" + to_string(SERVER_RTP_PORT) + "-" + to_string(SERVER_RTCP_PORT) + "\r\n"
                              "\r\n";

            sendAll(client_socket, response);
            cout << ">> SETUP 응답 전송 완료" << endl;
        }

        // 4. PLAY
        else if (method == "PLAY") {
            // RTP-Info: 이 응답 다음에 받을 첫 RTP 패킷의 seq/timestamp. 처음에는 0, PAUSE 뒤에는 멈춘 곳의 다음 번호
            // Range: 그 패킷의 재생 시각(초). 멈춰 있던 시간은 세지 않는다
            RtpStart rtp = nextRtpOf(session_id);
            char npt[32];
            snprintf(npt, sizeof(npt), "%.3f", (double)rtp.timestamp / RTP_CLOCK_HZ);
            string track_url = (content_base.empty() ? withSlash(uri) : content_base) + "trackID=0";
            string response = "RTSP/1.0 200 OK\r\n"
                              "CSeq: " + cseq_value + "\r\n"
                              "Session: " + session_id + "\r\n"
                              "Range: npt=" + npt + "-\r\n"
                              "RTP-Info: url=" + track_url + ";seq=" + to_string(rtp.seq) +
                              ";rtptime=" + to_string(rtp.timestamp) + "\r\n"
                              "\r\n";

            // READY -> PLAYING에서만 시청을 시작한다. 이미 PLAYING이면 200만 보낸다
            bool starting = (state == SessionState::Ready);
            if (starting) {
                string error = acquireStream();   // 첫 시청자면 카메라를 켠다
                if (!error.empty()) {
                    string fail = "RTSP/1.0 503 Service Unavailable\r\n"
                                  "CSeq: " + cseq_value + "\r\n"
                                  "Session: " + session_id + "\r\n"
                                  "\r\n";
                    sendAll(client_socket, fail);
                    cout << ">> PLAY 실패 (503): " << error << endl;
                    continue;   // 세션은 READY 유지 -> 다시 PLAY할 수 있다
                }
                state = SessionState::Playing;
            }

            sendAll(client_socket, response);
            cout << ">> PLAY 응답 전송 완료" << endl;
            // 200 OK를 보낸 다음에 시청자 목록에 넣는다 (영상이 응답보다 먼저 도착하지 않게)
            if (starting) addViewer(session_id, client_ip_str, client_rtp_port, client_rtcp_port, localIpOf(client_socket));
        }

        // 5. PAUSE: 영상만 멈추고 세션은 유지한다 (PLAYING -> READY). 다시 PLAY하면 이어서 재생한다
        else if (method == "PAUSE") {
            pauseViewer(session_id);
            state = SessionState::Ready;
            string response = "RTSP/1.0 200 OK\r\n"
                              "CSeq: " + cseq_value + "\r\n"
                              "Session: " + session_id + "\r\n"
                              "\r\n";
            sendAll(client_socket, response);
            cout << ">> PAUSE 응답 전송 완료" << endl;
            // 카메라를 끄는 데 시간이 걸리므로 응답을 먼저 보낸다. 다른 시청자가 있으면 카메라는 계속 켜져 있다
            releaseStream();
        }

        // 6. TEARDOWN
        else if (method == "TEARDOWN") {
            string response = "RTSP/1.0 200 OK\r\nCSeq: " + cseq_value + "\r\n\r\n";
            sendAll(client_socket, response);
            cout << ">> TEARDOWN 응답 전송 완료" << endl;
            break;
        }

        // 7. GET_PARAMETER: 클라이언트(VLC, ffmpeg)가 세션 유지(keep-alive)용으로 주기적으로 보낸다
        else if (method == "GET_PARAMETER") {
            string response = "RTSP/1.0 200 OK\r\n"
                              "CSeq: " + cseq_value + "\r\n"
                              + (session_id.empty() ? string() : "Session: " + session_id + "\r\n") +
                              "Content-Length: 0\r\n"
                              "\r\n";
            sendAll(client_socket, response);
            cout << ">> GET_PARAMETER(keep-alive) 응답 전송 완료" << endl;
        }

        // 8. 그 밖의 메서드: 무응답 대신 501로 거절해야 클라이언트가 기다리다 끊기지 않는다
        else {
            string response = "RTSP/1.0 501 Not Implemented\r\n"
                              "CSeq: " + cseq_value + "\r\n"
                              "Public: " PUBLIC_METHODS "\r\n"
                              "\r\n";
            sendAll(client_socket, response);
            cout << ">> 지원하지 않는 메서드 -> 501 응답 전송" << endl;
        }
    }

    // TEARDOWN / 연결 끊김 어느 경로로 나와도 세션 자원을 정리한다
    removeViewer(session_id);   // PAUSE로 멈춰 있던 시청자도 목록에 남아 있으므로 상태와 관계없이 뺀다
    if (state == SessionState::Playing) releaseStream();   // 마지막 시청자였으면 카메라도 끈다
    close(client_socket);
    cout << "[클라이언트 연결 종료] IP: " << client_ip_str << "\n" << endl;
}
