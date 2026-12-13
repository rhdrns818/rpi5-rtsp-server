// 클라이언트 한 명과의 RTSP 대화 (요청 읽기, 상태 검사, 응답)
#pragma once

#include <string>

// 연결 하나를 처음부터 끝까지 처리하고 소켓을 닫는다. 연결마다 스레드 하나에서 실행한다
void handleClient(int client_socket, std::string client_ip_str);
