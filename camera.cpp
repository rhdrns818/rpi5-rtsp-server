#include "camera.h"

#include "config.h"

#include <chrono>
#include <condition_variable>
#include <deque>
#include <iostream>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include <sys/mman.h>

#include <libcamera/libcamera.h>
#include <opencv2/opencv.hpp>

using namespace std;
using namespace libcamera;

static std::mutex               g_mtx;
static std::condition_variable  g_cv;
// 카메라가 채운 요청들. 송출 루프가 바쁜 사이에 여러 개가 완료돼도 하나도 잃지 않도록 큐로 받는다
static std::deque<Request *>    g_completedRequests;

static void requestCompleted(Request *request) {
    if (request->status() == Request::RequestCancelled) return;
    {
        std::lock_guard<std::mutex> lock(g_mtx);
        g_completedRequests.push_back(request);   // 덮어쓰지 않고 쌓는다
    }
    g_cv.notify_one();
}

static cv::Mat frameToBGR(const FrameBuffer *buffer, const StreamConfiguration &streamCfg) {
    const FrameBuffer::Plane &plane = buffer->planes()[0];
    void *mapped = mmap(nullptr, plane.length, PROT_READ, MAP_SHARED, plane.fd.get(), plane.offset);
    if (mapped == MAP_FAILED) return {};

    cv::Mat raw_frame(streamCfg.size.height, streamCfg.size.width, CV_8UC3, mapped, streamCfg.stride);
    cv::Mat bgr = raw_frame.clone();
    munmap(mapped, plane.length);
    
    return bgr;
}

// 🚀 [실시간 비전 가속 인코딩 및 다이렉트 UDP 송출 엔진]
// relay_port: 중계 스레드가 듣고 있는 127.0.0.1 포트. 여기로 한 번만 보내면 중계 스레드가 시청자 모두에게 나눠 보낸다
// ready: 카메라·파이프라인 준비 결과를 PLAY 처리 쪽에 알려 준다. 빈 문자열 = 성공, 그 밖 = 실패 이유
void videoStreamingWorker(int relay_port, const std::atomic<bool> &running, std::promise<string> ready) {
    cout << "⚙️ [MEDIA THREAD] 비디오 가속 송출 엔진 가동. 내부 중계 포트 " << relay_port << endl;

    auto cm = std::make_unique<CameraManager>();
    std::shared_ptr<Camera> camera;
    std::unique_ptr<CameraConfiguration> config;
    std::unique_ptr<FrameBufferAllocator> allocator;
    std::vector<std::unique_ptr<Request>> requests;
    Stream *stream = nullptr;
    cv::VideoWriter rtsp_encoder;

    // 어디까지 성공했는지 기록해 두고, 정리할 때 그 단계까지만 되돌린다
    bool cm_started = false, acquired = false, allocated = false, cam_started = false;
    string error;

    do {
        if (cm->start() < 0) { error = "CameraManager 시작 실패"; break; }
        cm_started = true;

        if (cm->cameras().empty()) { error = "카메라를 찾을 수 없음 (연결 상태 확인)"; break; }
        camera = cm->cameras()[0];

        if (camera->acquire() < 0) { error = "카메라를 다른 프로세스가 사용 중"; break; }
        acquired = true;

        config = camera->generateConfiguration({ StreamRole::Viewfinder });
        if (!config) { error = "카메라 설정 생성 실패"; break; }
        StreamConfiguration &cfg = config->at(0);
        cfg.size = { VIDEO_WIDTH, VIDEO_HEIGHT };
        cfg.pixelFormat = formats::RGB888;
        if (config->validate() == CameraConfiguration::Invalid) { error = to_string(VIDEO_WIDTH) + "x" + to_string(VIDEO_HEIGHT) + " RGB888 설정을 카메라가 지원하지 않음"; break; }
        // validate()가 크기를 바꿨으면 인코더에 넘길 크기와 달라지므로 멈춘다
        if (cfg.size.width != VIDEO_WIDTH || cfg.size.height != VIDEO_HEIGHT) { error = "카메라가 요청한 크기 대신 " + cfg.size.toString() + "을 제안함"; break; }
        if (camera->configure(config.get()) < 0) { error = "카메라 설정 적용 실패"; break; }

        stream = cfg.stream();
        allocator = std::make_unique<FrameBufferAllocator>(camera);
        if (allocator->allocate(stream) < 0) { error = "프레임 버퍼 할당 실패"; break; }
        allocated = true;

        for (const auto &buf : allocator->buffers(stream)) {
            auto req = camera->createRequest();
            if (!req || req->addBuffer(stream, buf.get()) < 0) { error = "캡처 요청 생성 실패"; break; }
            requests.push_back(std::move(req));
        }
        if (!error.empty()) break;

        // 인코딩은 한 번만 하고 내부 중계 소켓으로 보낸다. h264parse config-interval=-1: 키프레임마다 SPS/PPS를 한 번 붙인다.
        // rtph264pay에 -1을 주면 키프레임의 슬라이스마다 SPS가 끼어들어 프레임이 쪼개지므로 0으로 끈다
        // (중간에 들어온 시청자도 다음 키프레임부터 바로 디코딩할 수 있어야 한다)
        // 카메라를 켜기 전에 먼저 열어 본다: 파이프라인이 실패하면 카메라를 켤 필요가 없다
        std::string rtsp_pipeline =
            "appsrc ! videoconvert ! video/x-raw, format=I420 ! "
            "x264enc speed-preset=ultrafast tune=zerolatency bitrate=" + to_string(VIDEO_BITRATE_KBPS) +
            " key-int-max=" + to_string(KEYFRAME_INTERVAL) + " ! "
            "video/x-h264, profile=baseline, stream-format=byte-stream ! h264parse config-interval=-1 ! "
            "rtph264pay config-interval=0 pt=96 mtu=1200 ! "
            "udpsink host=127.0.0.1 port=" + to_string(relay_port) + " sync=false";
        rtsp_encoder.open(rtsp_pipeline, cv::CAP_GSTREAMER, 0, CAMERA_FPS, cv::Size(VIDEO_WIDTH, VIDEO_HEIGHT), true);
        if (!rtsp_encoder.isOpened()) { error = "GStreamer 파이프라인 열기 실패"; break; }

        // 이전 세션이 남긴 요청 포인터가 있으면 이미 해제된 메모리다 -> 시작 전에 반드시 비운다
        { std::lock_guard<std::mutex> lock(g_mtx); g_completedRequests.clear(); }

        camera->requestCompleted.connect(requestCompleted);
        // 프레임 간격을 1/CAMERA_FPS로 고정한다. 고정하지 않으면 어두울 때 자동 노출이 노출 시간을 늘리면서
        // 프레임레이트가 떨어진다. VideoWriter는 프레임마다 1/CAMERA_FPS씩 타임스탬프를 매기므로
        // 실제 프레임레이트가 다르면 영상 시간이 실제보다 느리게 흘러 지연이 쌓인다
        ControlList start_controls(controls::controls);
        int64_t frame_duration_us = 1000000 / CAMERA_FPS;
        int64_t frame_duration_limits[2] = { frame_duration_us, frame_duration_us };
        start_controls.set(controls::FrameDurationLimits, Span<const int64_t, 2>(frame_duration_limits));
        if (camera->start(&start_controls) < 0) { error = "카메라 시작 실패"; break; }
        cam_started = true;

        for (auto &req : requests) {
            if (camera->queueRequest(req.get()) < 0) { error = "캡처 요청 등록 실패"; break; }
        }
    } while (false);

    if (error.empty()) {
        cout << "✅ [SUCCESS] 카메라와 송출 파이프라인 준비 완료" << endl;
        ready.set_value("");

        int frame_count = 0;    // 모니터링용 카운터
        int skipped_count = 0;  // 송출이 밀려서 건너뛴 오래된 프레임 수
        StreamConfiguration &streamCfg = config->at(0);

        while (running) {
            std::unique_lock<std::mutex> lock(g_mtx);
            if (!g_cv.wait_for(lock, std::chrono::milliseconds(100), [] { return !g_completedRequests.empty(); })) {
                continue;
            }
            std::deque<Request *> done;
            done.swap(g_completedRequests);   // 쌓인 요청을 한꺼번에 가져온다
            lock.unlock();

            // 실시간 영상이므로 가장 최근 프레임만 보낸다.
            // 나머지 오래된 프레임은 보내지 않지만, 버퍼는 반드시 카메라에 돌려줘야 한다 (안 돌려주면 버퍼가 줄어든다)
            Request *req = done.back();
            done.pop_back();
            for (Request *old : done) {
                old->reuse(Request::ReuseBuffers);
                camera->queueRequest(old);
                skipped_count++;
            }

            FrameBuffer *buffer = req->buffers().at(stream);
            cv::Mat image = frameToBGR(buffer, streamCfg);

            if (!image.empty() && running) {
                rtsp_encoder.write(image); // 비디오 파이프라인으로 프레임 밀어넣기
                frame_count++;
            } else {
                cout << "⚠️ 카메라 빈 프레임 감지!" << endl;
            }

            req->reuse(Request::ReuseBuffers);
            camera->queueRequest(req);
        }
        cout << "📊 [MEDIA THREAD] 송출 " << frame_count << "프레임, 밀려서 건너뛴 프레임 " << skipped_count << "개" << endl;
    } else {
        cout << "🚨 [MEDIA THREAD] 송출 준비 실패: " << error << endl;
        ready.set_value(error);
    }

    // 성공한 단계까지만 거꾸로 되돌린다
    cout << "♻️ [MEDIA THREAD] 자원을 안전하게 해제합니다." << endl;
    if (rtsp_encoder.isOpened()) rtsp_encoder.release();
    if (cam_started) {
        camera->stop();
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    if (camera) camera->requestCompleted.disconnect(requestCompleted);
    // 루프가 끝난 뒤 camera->stop() 전에 완료된 요청이 남아 있을 수 있다.
    // 바로 아래에서 requests를 해제하므로, 포인터를 남겨 두면 다음 세션이 해제된 메모리를 쓰게 된다
    { std::lock_guard<std::mutex> lock(g_mtx); g_completedRequests.clear(); }
    requests.clear();
    if (allocated) allocator->free(stream);
    allocator.reset();
    if (acquired) camera->release();
    // CameraManager를 멈추기 전에 카메라를 가리키는 shared_ptr를 모두 놓는다.
    // 남아 있으면 cm->stop()이 아직 쓰이는 미디어 장치를 지우게 된다 ("Removing media device ... while still in use")
    config.reset();
    camera.reset();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    if (cm_started) cm->stop();
    cout << "♻️ [MEDIA THREAD] 하드웨어 디바이스 노드 반납 완료." << endl;
}
