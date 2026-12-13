// 카메라 촬영과 H.264 압축. libcamera와 OpenCV는 camera.cpp에서만 쓴다
#pragma once

#include <atomic>
#include <future>
#include <string>

// [송출 스레드] 카메라 프레임을 H.264로 압축해 127.0.0.1의 중계 소켓으로 보낸다. running이 false가 되면 카메라를 끄고 끝난다
//   relay_port: 중계 스레드가 듣고 있는 127.0.0.1 포트
//   ready:      카메라 준비 결과를 알려 준다. 빈 문자열 = 성공, 그 밖 = 실패 이유
void videoStreamingWorker(int relay_port, const std::atomic<bool> &running, std::promise<std::string> ready);
