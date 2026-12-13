// 실제 클라이언트(ffmpeg 라이브러리)로 PAUSE를 확인한다: 3초 재생 -> PAUSE 3초 -> 3초 재생, 프레임을 실제로 디코딩
// gcc pause_ffmpeg.c -o /tmp/pause_ffmpeg $(pkg-config --cflags --libs libavformat libavcodec libavutil)
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/time.h>
#include <stdio.h>
static AVFormatContext *f; static AVCodecContext *d;
static void run(const char *name, double sec) {
    AVPacket *p = av_packet_alloc(); AVFrame *fr = av_frame_alloc();
    int n = 0, bad = 0; double first = -1, last = 0; int64_t end = av_gettime() + (int64_t)(sec * 1e6);
    while (av_gettime() < end && av_read_frame(f, p) >= 0) {
        if (p->pts != AV_NOPTS_VALUE) { last = p->pts * av_q2d(f->streams[0]->time_base); if (first < 0) first = last; }
        if (avcodec_send_packet(d, p) < 0) bad++;
        while (avcodec_receive_frame(d, fr) >= 0) { n++; if (fr->decode_error_flags) bad++; }
        av_packet_unref(p);
    }
    printf("%s: frames %d, errors %d, pts %.2f -> %.2f\n", name, n, bad, first, last); fflush(stdout);
}
int main(int c, char **v) {
    AVDictionary *o = NULL; av_dict_set(&o, "rtsp_transport", "udp", 0);
    if (avformat_open_input(&f, v[1], NULL, &o) < 0 || avformat_find_stream_info(f, NULL) < 0) return 1;
    const AVCodec *k = avcodec_find_decoder(f->streams[0]->codecpar->codec_id);
    d = avcodec_alloc_context3(k); avcodec_parameters_to_context(d, f->streams[0]->codecpar); d->thread_count = 1;
    avcodec_open2(d, k, NULL);
    run("play ", 3);
    printf("av_read_pause %d\n", av_read_pause(f)); av_usleep(3000000);
    printf("av_read_play %d\n", av_read_play(f));
    run("again", 3);
    avformat_close_input(&f); return 0;
}
