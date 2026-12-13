#include "net_util.h"

#include <cerrno>
#include <cstring>
#include <iostream>

#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>

using namespace std;

string localIpOf(int sock) {
    struct sockaddr_in local;
    socklen_t len = sizeof(local);
    if (getsockname(sock, (struct sockaddr*)&local, &len) < 0) return "0.0.0.0";
    char buf[INET_ADDRSTRLEN];
    return inet_ntop(AF_INET, &local.sin_addr, buf, sizeof(buf)) ? string(buf) : "0.0.0.0";
}

int openUdpSocket(uint32_t addr, int port) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(addr);
    a.sin_port = htons(port);
    if (::bind(fd, (struct sockaddr*)&a, sizeof(a)) < 0) {  // ::bind = 소켓 함수 (std::bind와 구분)
        close(fd);
        return -1;
    }
    return fd;
}

// write/send는 요청한 길이보다 적게 보내고 돌아올 수 있으므로(부분 전송) 다 보낼 때까지 반복한다.
// MSG_NOSIGNAL: 끊긴 소켓이어도 SIGPIPE 없이 에러(EPIPE)로 돌려받는다
bool sendAll(int sock, const string &data) {
    size_t sent = 0;
    while (sent < data.size()) {
        ssize_t n = send(sock, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;  // 시그널에 끊긴 것뿐이면 다시 시도
            cout << "⚠️ 응답 전송 실패: " << strerror(errno) << endl;
            return false;
        }
        sent += (size_t)n;
    }
    return true;
}
