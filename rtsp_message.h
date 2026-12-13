// RTSP 요청 문자열 해석. 소켓도 카메라도 쓰지 않고, 문자열을 받아 결과만 돌려준다
#pragma once

#include <cstddef>
#include <string>

// 메시지 하나의 최대 크기. 이보다 커지도록 끝(\r\n\r\n)이 안 오면 비정상 요청으로 보고 연결을 끊는다
constexpr std::size_t MAX_MESSAGE_SIZE = 64 * 1024;

// extractMessage의 결과: 하나 꺼냄 / 아직 덜 왔음 / 잘못된 메시지
enum class Extract { Ok, NeedMore, Bad };

// buf 맨 앞에서 완성된 메시지 하나(헤더 + Content-Length만큼의 본문)를 잘라 msg에 담는다
Extract extractMessage(std::string &buf, std::string &msg);

// 요청의 첫 줄(Request-Line)을 "METHOD URI VERSION" 세 토큰으로 분리. 형식이 틀리면 false
bool parseRequestLine(const std::string &request, std::string &method, std::string &uri, std::string &version);

// 헤더 블록에서 이름이 name인 헤더의 값을 찾는다 (헤더 이름은 대소문자 구분 없음). 없으면 ""
std::string getHeader(const std::string &message, const std::string &name);

// Session 헤더 값에서 ID만 꺼낸다 ("ABC123;timeout=60" -> "ABC123")
std::string sessionIdOf(const std::string &header_value);

// Transport 헤더 값에서 client_port=RTP[-RTCP] 추출. 실패하면 false (예외를 던지지 않는다)
bool parseClientPorts(const std::string &transport, int &rtp, int &rtcp);

// URL 끝에 '/'를 보장 (Content-Base는 디렉터리처럼 '/'로 끝나야 상대 경로가 그 아래로 붙는다)
std::string withSlash(const std::string &url);
