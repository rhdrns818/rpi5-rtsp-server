// 소켓 공통 함수. RTSP나 카메라를 전혀 모르는, 어디서든 쓸 수 있는 함수만 둔다
#pragma once

#include <cstdint>
#include <string>

// 연결된 소켓의 서버 쪽 IP (클라이언트가 접속해 온 주소). 실패하면 0.0.0.0
std::string localIpOf(int sock);

// addr:port에 묶인 UDP 소켓을 연다. 실패하면 -1
int openUdpSocket(uint32_t addr, int port);

// 응답 전체를 보낸다. 실패하면(상대가 끊음 등) false
bool sendAll(int sock, const std::string &data);
