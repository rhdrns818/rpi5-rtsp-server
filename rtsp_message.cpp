#include "rtsp_message.h"

#include <sstream>
#include <strings.h>   // strncasecmp

using namespace std;

// buf 맨 앞에서 완성된 메시지 하나(헤더 + Content-Length만큼의 본문)를 잘라 msg에 담는다
Extract extractMessage(string &buf, string &msg) {
    // 메시지 사이의 빈 줄(CRLF)은 무시한다 (RFC 2326)
    size_t first = buf.find_first_not_of("\r\n");
    if (first == string::npos) { buf.clear(); return Extract::NeedMore; }
    buf.erase(0, first);

    size_t hdr_end = buf.find("\r\n\r\n");
    if (hdr_end == string::npos) return Extract::NeedMore;  // 헤더가 아직 덜 왔다
    size_t body_start = hdr_end + 4;

    size_t body_len = 0;
    string len = getHeader(buf.substr(0, body_start), "Content-Length");
    if (!len.empty()) {
        if (len.size() > 6 || len.find_first_not_of("0123456789") != string::npos) return Extract::Bad;
        body_len = stoul(len);
        if (body_len > MAX_MESSAGE_SIZE) return Extract::Bad;
    }
    if (buf.size() < body_start + body_len) return Extract::NeedMore;  // 본문이 아직 덜 왔다

    msg = buf.substr(0, body_start + body_len);
    buf.erase(0, body_start + body_len);  // 뒤에 붙어 온 다음 메시지는 buf에 남긴다
    return Extract::Ok;
}

// 요청의 첫 줄(Request-Line)을 "METHOD URI VERSION" 세 토큰으로 분리. 형식이 틀리면 false
bool parseRequestLine(const string &request, string &method, string &uri, string &version) {
    size_t eol = request.find_first_of("\r\n");
    istringstream line(request.substr(0, eol));
    string extra;
    if (!(line >> method >> uri >> version) || (line >> extra)) return false;  // 정확히 3개여야 한다
    return version.rfind("RTSP/", 0) == 0;  // 세 번째 토큰은 "RTSP/x.y" 형식
}

// 헤더 블록에서 이름이 name인 헤더의 값을 찾는다 (헤더 이름은 대소문자 구분 없음). 없으면 ""
string getHeader(const string &message, const string &name) {
    size_t hdr_end = message.find("\r\n\r\n");
    string headers = message.substr(0, hdr_end);
    size_t pos = headers.find("\r\n");  // 첫 줄(Request-Line)은 건너뛴다
    while (pos != string::npos) {
        size_t line_start = pos + 2;
        size_t line_end = headers.find("\r\n", line_start);
        string line = headers.substr(line_start, line_end == string::npos ? string::npos : line_end - line_start);
        size_t colon = line.find(':');
        if (colon != string::npos && colon == name.size() &&
            strncasecmp(line.c_str(), name.c_str(), name.size()) == 0) {
            size_t v1 = line.find_first_not_of(" \t", colon + 1);
            size_t v2 = line.find_last_not_of(" \t");
            return v1 == string::npos ? "" : line.substr(v1, v2 - v1 + 1);
        }
        pos = line_end;
    }
    return "";
}

// Session 헤더 값에서 ID만 꺼낸다 ("ABC123;timeout=60" -> "ABC123")
string sessionIdOf(const string &header_value) {
    string id = header_value.substr(0, header_value.find(';'));
    size_t last = id.find_last_not_of(" \t");
    return last == string::npos ? "" : id.substr(0, last + 1);
}

// 포트 문자열 하나를 검사하며 변환: 숫자로만 이루어지고 1~65535 범위일 때만 성공
static bool parsePort(const string &s, int &out) {
    if (s.empty() || s.size() > 5) return false;
    for (char c : s) if (c < '0' || c > '9') return false;
    int v = stoi(s);  // 숫자 5자리 이하로 검증했으므로 예외가 날 수 없다
    if (v < 1 || v > 65535) return false;
    out = v;
    return true;
}

// Transport 헤더 값에서 client_port=RTP[-RTCP] 추출. 실패하면 false (예외를 던지지 않는다)
//   transport: getHeader(request, "Transport")의 결과 (요청 전체가 아니라 Transport 헤더 값만 본다)
bool parseClientPorts(const string &transport, int &rtp, int &rtcp) {
    size_t pos = transport.find("client_port=");
    if (pos == string::npos) return false;
    pos += 12;

    // 값의 끝은 다음 파라미터(;) 또는 줄 끝 -> 이 범위 밖은 절대 보지 않는다
    size_t end = transport.find_first_of(";\r\n", pos);
    string range = transport.substr(pos, end == string::npos ? string::npos : end - pos);

    size_t hyphen = range.find('-');
    if (hyphen == string::npos) {
        // RFC 2326: 포트 하나만 오면 RTCP는 RTP + 1
        if (!parsePort(range, rtp) || rtp == 65535) return false;
        rtcp = rtp + 1;
        return true;
    }
    return parsePort(range.substr(0, hyphen), rtp) &&
           parsePort(range.substr(hyphen + 1), rtcp);
}

// URL 끝에 '/'를 보장 (Content-Base는 디렉터리처럼 '/'로 끝나야 상대 경로가 그 아래로 붙는다)
string withSlash(const string &url) {
    return (!url.empty() && url.back() == '/') ? url : url + "/";
}
