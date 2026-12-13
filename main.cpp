#include "config.h"
#include "net_util.h"
#include "rtp_relay.h"
#include "rtsp_session.h"

#include <atomic>
#include <csignal>
#include <iostream>
#include <string>
#include <thread>

#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>

using namespace std;

static std::atomic<int> g_client_count(0);   // 지금 접속해 있는 클라이언트 수

int main() {
    int server_fd, client_socket;
    struct sockaddr_in address;

    // 끊긴 소켓에 write하면 SIGPIPE로 프로세스 전체가 죽는다 -> 무시하고 write의 에러로 처리
    signal(SIGPIPE, SIG_IGN);

    if ((server_fd = socket(AF_INET, SOCK_STREAM, 0)) < 0) {  // 실패하면 -1 (0은 정상적인 fd 번호)
        cerr << "소켓 생성 실패" << endl;
        return -1;
    }

    int opt = 1;
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons(PORT);

    if (::bind(server_fd, (struct sockaddr*)&address, sizeof(address)) < 0) {
        cerr << "바인딩 실패" << endl;
        return -1;
    }

    if (listen(server_fd, 3) < 0) {
        cerr << "리스닝 실패" << endl;
        return -1;
    }

    // RTP/RTCP 소켓은 시청자 모두가 공유한다
    if (!startRtp()) {
        cerr << "RTP/RTCP 포트(" << SERVER_RTP_PORT << ", " << SERVER_RTCP_PORT << ") 열기 실패" << endl;
        return -1;
    }

    cout << "RTSP 서버가 포트 " << PORT << "에서 대기 중입니다..." << endl;

    while (true) {
        socklen_t addrlen = sizeof(address);  // accept가 값을 고쳐 쓰므로 호출할 때마다 다시 채운다
        if ((client_socket = accept(server_fd, (struct sockaddr*)&address, &addrlen)) < 0) {
            cerr << "클라이언트 접속 수락 실패" << endl;
            continue;
        }
        char ip_buf[INET_ADDRSTRLEN];  // inet_ntoa는 내부 정적 버퍼를 써서 스레드 안전하지 않다 -> inet_ntop
        string client_ip_str = inet_ntop(AF_INET, &address.sin_addr, ip_buf, sizeof(ip_buf)) ? ip_buf : "?";

        if (g_client_count >= MAX_CLIENTS) {
            string response = "RTSP/1.0 503 Service Unavailable\r\n\r\n";
            sendAll(client_socket, response);
            close(client_socket);
            cout << "[접속 거절] 동시 접속 " << MAX_CLIENTS << "명 초과: " << client_ip_str << endl;
            continue;
        }

        // 연결마다 스레드 하나: 한 클라이언트가 수신 대기 중이어도 다른 클라이언트를 바로 받는다
        g_client_count++;
        std::thread([client_socket, client_ip_str] {
            handleClient(client_socket, client_ip_str);
            g_client_count--;
        }).detach();
    }
    close(server_fd);
    return 0;
}
