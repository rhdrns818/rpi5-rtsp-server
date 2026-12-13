#include "stream.h"

#include "camera.h"
#include "net_util.h"
#include "rtp_relay.h"

#include <atomic>
#include <functional>   // std::cref
#include <future>
#include <iostream>
#include <mutex>
#include <thread>

#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>

using namespace std;

static std::mutex  g_stream_mtx;
static int         g_stream_users = 0;
static std::atomic<bool> g_is_streaming(false);   // false가 되면 송출·중계 스레드가 멈춘다
static std::thread g_video_thread;
static std::thread g_relay_thread;
static int         g_relay_fd = -1;

// 송출·중계 스레드를 멈추고 정리한다 (g_stream_mtx를 잡은 상태에서 호출)
static void stopStreaming() {
    g_is_streaming = false;
    if (g_video_thread.joinable()) g_video_thread.join();
    if (g_relay_thread.joinable()) g_relay_thread.join();
    if (g_relay_fd != -1) close(g_relay_fd);
    g_relay_fd = -1;
    cout << ">> [CLEANUP] 송출·중계 스레드 정리 완료." << endl;
}

// 시청자 한 명이 스트림을 쓰기 시작한다. 첫 시청자면 카메라를 켠다. 빈 문자열 = 성공, 그 밖 = 실패 이유
string acquireStream() {
    std::lock_guard<std::mutex> lock(g_stream_mtx);
    if (g_stream_users > 0) {   // 이미 켜져 있으면 같이 쓴다
        g_stream_users++;
        return "";
    }

    g_relay_fd = openUdpSocket(INADDR_LOOPBACK, 0);   // 포트 0: 비어 있는 포트를 운영체제가 고른다
    if (g_relay_fd < 0) return "내부 중계 소켓 열기 실패";
    struct sockaddr_in a;
    socklen_t len = sizeof(a);
    getsockname(g_relay_fd, (struct sockaddr*)&a, &len);
    int rcvbuf = 1024 * 1024;   // 키프레임처럼 패킷이 몰려도 잃지 않도록 넉넉하게
    setsockopt(g_relay_fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));

    g_is_streaming = true;
    g_relay_thread = std::thread(relayWorker, g_relay_fd, std::cref(g_is_streaming));
    std::promise<string> ready;
    std::future<string> result = ready.get_future();
    g_video_thread = std::thread(videoStreamingWorker, (int)ntohs(a.sin_port), std::cref(g_is_streaming), std::move(ready));

    string error = result.get();   // 카메라·파이프라인이 준비될 때까지 대기
    if (!error.empty()) {
        stopStreaming();
        return error;
    }
    g_stream_users = 1;
    return "";
}

// 시청자 한 명이 스트림을 다 썼다. 마지막 시청자였으면 카메라를 끈다
void releaseStream() {
    std::lock_guard<std::mutex> lock(g_stream_mtx);
    if (--g_stream_users == 0) stopStreaming();
}
