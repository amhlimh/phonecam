// PhoneCam receiver: connects to the phone app, decodes its H.264 stream and feeds the
// frames to a DirectShow virtual camera (softcam), so Zoom / OBS / Teams see a webcam.
//
// Works on Windows 10 and 11. On other systems it builds with a stub camera, which is
// only useful for testing the network and decode path.
//
// Usage:
//   phonecam_receiver <phone-ip> [--port 8555] [--size 1280x720]
//   phonecam_receiver --usb      [--port 8555] [--size 1280x720]
//
// --usb runs `adb forward tcp:PORT tcp:PORT` and connects to 127.0.0.1.

#include "net.h"
#include "virtual_camera.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
#include <libavutil/imgutils.h>
}

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace {

struct Options {
    std::string host;
    int port = 8555;
    int width = 1280;
    int height = 720;
    bool usb = false;
    long maxFrames = 0;  // testing: exit after this many decoded frames (0 = run forever)
};

void usage() {
    std::fprintf(stderr,
                 "Usage: phonecam_receiver <phone-ip> | --usb  [--port N] [--size WxH]\n");
}

bool parseArgs(int argc, char** argv, Options& o) {
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--usb") {
            o.usb = true;
        } else if (a == "--port" && i + 1 < argc) {
            o.port = std::atoi(argv[++i]);
        } else if (a == "--size" && i + 1 < argc) {
            if (std::sscanf(argv[++i], "%dx%d", &o.width, &o.height) != 2) return false;
        } else if (a == "--max-frames" && i + 1 < argc) {
            o.maxFrames = std::atol(argv[++i]);
        } else if (!a.empty() && a[0] != '-') {
            o.host = a;
        } else {
            return false;
        }
    }
    if (o.usb) o.host = "127.0.0.1";
    // softcam needs both dimensions to be multiples of 4.
    o.width &= ~3;
    o.height &= ~3;
    return !o.host.empty() && o.port > 0 && o.width > 0 && o.height > 0;
}

// Converts decoded frames to BGR24 at the camera size, keeping the aspect ratio
// (black bars where needed).
class FrameConverter {
public:
    FrameConverter(int w, int h) : w_(w), h_(h), image_(size_t(w) * h * 3, 0) {}
    ~FrameConverter() { sws_freeContext(sws_); }

    const uint8_t* convert(const AVFrame* f) {
        if (f->width != srcW_ || f->height != srcH_ || f->format != srcFmt_) {
            srcW_ = f->width;
            srcH_ = f->height;
            srcFmt_ = f->format;
            // Fit inside the camera frame.
            dstW_ = w_;
            dstH_ = int(int64_t(srcH_) * w_ / srcW_);
            if (dstH_ > h_) {
                dstH_ = h_;
                dstW_ = int(int64_t(srcW_) * h_ / srcH_);
            }
            dstW_ &= ~1;
            dstH_ &= ~1;
            offX_ = (w_ - dstW_) / 2;
            offY_ = (h_ - dstH_) / 2;
            sws_freeContext(sws_);
            sws_ = sws_getContext(srcW_, srcH_, AVPixelFormat(srcFmt_), dstW_, dstH_,
                                  AV_PIX_FMT_BGR24, SWS_BILINEAR, nullptr, nullptr, nullptr);
            std::fill(image_.begin(), image_.end(), 0);
            std::printf("Video from phone: %dx%d -> camera %dx%d\n", srcW_, srcH_, w_, h_);
        }
        if (!sws_) return nullptr;
        uint8_t* dst[4] = {image_.data() + (size_t(offY_) * w_ + offX_) * 3, nullptr, nullptr,
                           nullptr};
        int dstStride[4] = {w_ * 3, 0, 0, 0};
        sws_scale(sws_, f->data, f->linesize, 0, srcH_, dst, dstStride);
        return image_.data();
    }

private:
    int w_, h_;
    std::vector<uint8_t> image_;
    SwsContext* sws_ = nullptr;
    int srcW_ = 0, srcH_ = 0, srcFmt_ = -1;
    int dstW_ = 0, dstH_ = 0, offX_ = 0, offY_ = 0;
};

// Dark grey frame shown while the phone is not connected.
std::vector<uint8_t> makeIdleFrame(int w, int h) {
    return std::vector<uint8_t>(size_t(w) * h * 3, 40);
}

// Reads the stream until the connection drops. Returns the number of decoded frames.
long runSession(Socket& sock, VirtualCamera& cam, const Options& o, long framesSoFar) {
    const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_H264);
    AVCodecContext* ctx = avcodec_alloc_context3(codec);
    ctx->flags |= AV_CODEC_FLAG_LOW_DELAY;
    ctx->flags2 |= AV_CODEC_FLAG2_FAST;
    // Frame threading adds a frame of latency per thread; slice threading does not.
    ctx->thread_type = FF_THREAD_SLICE;
    ctx->thread_count = 0;
    if (avcodec_open2(ctx, codec, nullptr) < 0) {
        std::fprintf(stderr, "Cannot open H.264 decoder\n");
        avcodec_free_context(&ctx);
        return 0;
    }
    AVCodecParserContext* parser = av_parser_init(AV_CODEC_ID_H264);
    parser->flags |= PARSER_FLAG_COMPLETE_FRAMES;
    AVPacket* pkt = av_packet_alloc();
    AVFrame* frame = av_frame_alloc();
    FrameConverter conv(o.width, o.height);

    std::vector<uint8_t> buf(256 * 1024 + AV_INPUT_BUFFER_PADDING_SIZE);
    long decoded = 0;
    auto statsStart = std::chrono::steady_clock::now();
    long statsFrames = 0;
    bool done = false;

    auto decodePacket = [&](AVPacket* p) {
        if (avcodec_send_packet(ctx, p) < 0) return;  // corrupt data: skip, next IDR recovers
        while (avcodec_receive_frame(ctx, frame) == 0) {
            if (const uint8_t* img = conv.convert(frame)) cam.sendFrame(img);
            ++decoded;
            ++statsFrames;
            auto now = std::chrono::steady_clock::now();
            double secs = std::chrono::duration<double>(now - statsStart).count();
            if (secs >= 5.0) {
                std::printf("%.1f fps%s\n", statsFrames / secs,
                            cam.isConnected() ? ", app is using the camera" : "");
                statsStart = now;
                statsFrames = 0;
            }
            if (o.maxFrames > 0 && framesSoFar + decoded >= o.maxFrames) done = true;
        }
    };

    while (!done) {
        int n = sock.recv(buf.data(), 256 * 1024);
        if (n <= 0) break;
        const uint8_t* data = buf.data();
        while (n > 0) {
            int used = av_parser_parse2(parser, ctx, &pkt->data, &pkt->size, data, n,
                                        AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
            if (used < 0) break;
            data += used;
            n -= used;
            if (pkt->size > 0) decodePacket(pkt);
        }
    }
    // Flush whatever the parser still holds.
    if (!done) {
        av_parser_parse2(parser, ctx, &pkt->data, &pkt->size, nullptr, 0, AV_NOPTS_VALUE,
                         AV_NOPTS_VALUE, 0);
        if (pkt->size > 0) decodePacket(pkt);
    }

    av_frame_free(&frame);
    av_packet_free(&pkt);
    av_parser_close(parser);
    avcodec_free_context(&ctx);
    return decoded;
}

}  // namespace

int main(int argc, char** argv) {
    Options o;
    if (!parseArgs(argc, argv, o)) {
        usage();
        return 2;
    }
    NetInit netInit;

    VirtualCamera cam;
    if (!cam.create(o.width, o.height)) {
        std::fprintf(stderr,
                     "Cannot create the virtual camera. Is softcam.dll registered "
                     "(RegisterSoftcam.bat) and no other receiver running?\n");
        return 1;
    }
    std::printf("Virtual camera ready (%dx%d).\n", o.width, o.height);
    const auto idle = makeIdleFrame(o.width, o.height);
    cam.sendFrame(idle.data());

    long total = 0;
    while (o.maxFrames == 0 || total < o.maxFrames) {
        if (o.usb) {
            std::string cmd = "adb forward tcp:" + std::to_string(o.port) +
                              " tcp:" + std::to_string(o.port);
            if (std::system(cmd.c_str()) != 0)
                std::fprintf(stderr, "adb forward failed (is the phone plugged in with USB "
                                     "debugging on?)\n");
        }
        std::printf("Connecting to %s:%d ...\n", o.host.c_str(), o.port);
        Socket sock;
        if (!sock.connect(o.host, o.port)) {
            cam.sendFrame(idle.data());
            std::this_thread::sleep_for(std::chrono::seconds(1));
            continue;
        }
        std::printf("Connected.\n");
        total += runSession(sock, cam, o, total);
        std::printf("Disconnected.\n");
        cam.sendFrame(idle.data());
        if (o.maxFrames == 0) std::this_thread::sleep_for(std::chrono::seconds(1));
        else break;
    }
    std::printf("Decoded %ld frames in total.\n", total);
    return 0;
}
