// PhoneCam receiver: waits for the phone app, decodes its H.264 stream and feeds the frames
// to a DirectShow virtual camera (softcam), so Zoom / OBS / Teams see a webcam.
//
// Works on Windows 10 and 11. On other systems it builds with a stub camera, which is
// only useful for testing the network and decode path.
//
// The PC waits on TCP port 8555 and shows a QR code with its address. The iPhone app scans
// it (or the user types the IP) and connects over Wi-Fi.
//
// Network protocol (v1): the phone sends frames, each one as
//     [4 bytes: length N, big endian] [N bytes: one H.264 access unit, Annex-B]
// SPS/PPS come in front of every key frame.
//
// Smoothness: the network/decoder thread never talks to the camera directly. It puts decoded
// frames into a small queue, and a second thread hands the camera exactly `--fps` frames per
// second (repeating the last frame if the network stalled, dropping old frames if it ran
// ahead). Wi-Fi delivers frames in irregular bursts; this turns them into an even stream.
//
// Usage:
//   phonecam_receiver [--port 8555] [--size 1280x720] [--fps 30] [--fill] [--buffer 2]

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#endif

#include "net.h"
#include "qr_console.h"
#include "virtual_camera.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
#include <libavutil/imgutils.h>
}

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>
#endif

namespace {

using Clock = std::chrono::steady_clock;

struct Options {
    int port = 8555;
    int width = 1280;
    int height = 720;
    int fps = 30;
    int buffer = 3;      // frames of cushion kept before output (jitter buffer)
    bool fill = false;   // crop to fill the camera frame instead of black bars
    long maxFrames = 0;  // testing: exit after this many decoded frames (0 = run forever)
};

void usage() {
    std::fprintf(stderr,
                 "Usage: phonecam_receiver [--port N] [--size WxH] [--fps N] [--fill] [--buffer N]\n");
}

bool parseArgs(int argc, char** argv, Options& o) {
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--port" && i + 1 < argc) {
            o.port = std::atoi(argv[++i]);
        } else if (a == "--size" && i + 1 < argc) {
            if (std::sscanf(argv[++i], "%dx%d", &o.width, &o.height) != 2) return false;
        } else if (a == "--fps" && i + 1 < argc) {
            o.fps = std::atoi(argv[++i]);
        } else if (a == "--buffer" && i + 1 < argc) {
            o.buffer = std::atoi(argv[++i]);
        } else if (a == "--fill") {
            o.fill = true;
        } else if (a == "--max-frames" && i + 1 < argc) {
            o.maxFrames = std::atol(argv[++i]);
        } else {
            return false;
        }
    }
    // softcam needs both dimensions to be multiples of 4.
    o.width &= ~3;
    o.height &= ~3;
    o.fps = std::clamp(o.fps, 5, 60);
    o.buffer = std::clamp(o.buffer, 1, 6);
    return o.port > 0 && o.width > 0 && o.height > 0;
}

// Converts decoded frames to BGR24 at the camera size. Fit mode keeps the whole picture
// (black bars where needed); fill mode crops the picture to cover the camera frame.
class FrameConverter {
public:
    FrameConverter(int w, int h, bool fill)
        : w_(w), h_(h), fill_(fill), image_(size_t(w) * h * 3, 0) {}
    ~FrameConverter() { sws_freeContext(sws_); }

    // Returns a BGR24 image of w x h, valid until the next call.
    const std::vector<uint8_t>* convert(const AVFrame* f) {
        if (f->width != srcW_ || f->height != srcH_ || f->format != srcFmt_) setup(f);
        if (!sws_) return nullptr;
        if (!fill_) {
            uint8_t* dst[4] = {image_.data() + (size_t(offY_) * w_ + offX_) * 3, nullptr, nullptr,
                               nullptr};
            int dstStride[4] = {w_ * 3, 0, 0, 0};
            sws_scale(sws_, f->data, f->linesize, 0, srcH_, dst, dstStride);
        } else {
            uint8_t* dst[4] = {tmp_.data(), nullptr, nullptr, nullptr};
            int dstStride[4] = {dstW_ * 3, 0, 0, 0};
            sws_scale(sws_, f->data, f->linesize, 0, srcH_, dst, dstStride);
            for (int y = 0; y < h_; ++y)
                std::memcpy(image_.data() + size_t(y) * w_ * 3,
                            tmp_.data() + (size_t(y + cropY_) * dstW_ + cropX_) * 3, size_t(w_) * 3);
        }
        return &image_;
    }

private:
    void setup(const AVFrame* f) {
        srcW_ = f->width;
        srcH_ = f->height;
        srcFmt_ = f->format;
        // Fit: largest size inside the camera frame. Fill: smallest size that covers it.
        double sx = double(w_) / srcW_, sy = double(h_) / srcH_;
        double scale = fill_ ? std::max(sx, sy) : std::min(sx, sy);
        dstW_ = std::max(2, int(srcW_ * scale + 0.5)) & ~1;
        dstH_ = std::max(2, int(srcH_ * scale + 0.5)) & ~1;
        if (fill_) {
            dstW_ = std::max(dstW_, w_);
            dstH_ = std::max(dstH_, h_);
            cropX_ = (dstW_ - w_) / 2;
            cropY_ = (dstH_ - h_) / 2;
            tmp_.assign(size_t(dstW_) * dstH_ * 3, 0);
        } else {
            offX_ = (w_ - dstW_) / 2;
            offY_ = (h_ - dstH_) / 2;
        }
        sws_freeContext(sws_);
        sws_ = sws_getContext(srcW_, srcH_, AVPixelFormat(srcFmt_), dstW_, dstH_, AV_PIX_FMT_BGR24,
                              SWS_BILINEAR, nullptr, nullptr, nullptr);
        std::fill(image_.begin(), image_.end(), 0);
        std::printf("Video from phone: %dx%d -> camera %dx%d (%s)\n", srcW_, srcH_, w_, h_,
                    fill_ ? "fill" : "fit");
    }

    int w_, h_;
    bool fill_;
    std::vector<uint8_t> image_, tmp_;
    SwsContext* sws_ = nullptr;
    int srcW_ = 0, srcH_ = 0, srcFmt_ = -1;
    int dstW_ = 0, dstH_ = 0, offX_ = 0, offY_ = 0, cropX_ = 0, cropY_ = 0;
};

// Hands the virtual camera an even `fps` frames per second.
class Pacer {
public:
    Pacer(VirtualCamera& cam, int w, int h, int fps, int target)
        : cam_(cam), bytes_(size_t(w) * h * 3), fps_(fps), target_(target) {
        last_.assign(bytes_, 40);  // dark grey until the phone sends something
        thread_ = std::thread([this] { loop(); });
    }
    ~Pacer() {
        running_ = false;
        thread_.join();
    }

    // Called from the decoder thread.
    void push(const std::vector<uint8_t>& bgr) {
        std::lock_guard<std::mutex> lk(m_);
        std::vector<uint8_t> copy;
        if (!pool_.empty()) { copy = std::move(pool_.back()); pool_.pop_back(); }
        copy.assign(bgr.begin(), bgr.end());
        queue_.push_back(std::move(copy));
        // Safety net: if the output ever falls behind, drop the oldest frames.
        while (queue_.size() > size_t(target_) + 3) { recycle(); ++dropped_; }
    }

    // Phone gone: forget buffered frames and show the idle picture.
    void showIdle() {
        std::lock_guard<std::mutex> lk(m_);
        while (!queue_.empty()) recycle();
        last_.assign(bytes_, 40);
        primed_ = false;
    }

private:
    void recycle() {
        pool_.push_back(std::move(queue_.front()));
        queue_.pop_front();
        if (pool_.size() > 8) pool_.pop_back();
    }

    void loop() {
        const auto period = std::chrono::nanoseconds(1000000000LL / fps_);
        auto next = Clock::now();
        auto statsStart = next;
        long sent = 0, repeated = 0, dropped0 = 0;
        while (running_) {
            next += period;
            std::this_thread::sleep_until(next);
            if (Clock::now() - next > period * 5) next = Clock::now();  // we were suspended

            bool fresh = false;
            {
                std::lock_guard<std::mutex> lk(m_);
                if (!primed_ && queue_.size() >= size_t(target_)) primed_ = true;
                if (primed_) {
                    if (queue_.empty()) {
                        // Ran dry. Repeat the last frame and keep playing; only rebuild the
                        // cushion if it stays empty for a while (a real stall, not the normal
                        // jitter you get when the phone sends at the same rate we play).
                        if (++starved_ > fps_ / 2) { primed_ = false; starved_ = 0; }
                    } else {
                        starved_ = 0;
                        // Too far ahead of the output: skip frames so latency stays low.
                        while (queue_.size() > size_t(target_) + 1) { recycle(); ++dropped_; }
                        last_.swap(queue_.front());
                        recycle();
                        fresh = true;
                    }
                }
            }
            cam_.sendFrame(last_.data());
            ++sent;
            if (!fresh) ++repeated;

            auto now = Clock::now();
            double secs = std::chrono::duration<double>(now - statsStart).count();
            if (secs >= 5.0) {
                long d;
                { std::lock_guard<std::mutex> lk(m_); d = dropped_; }
                std::printf("camera %.1f fps, repeated %ld, dropped %ld%s\n", sent / secs, repeated,
                            d - dropped0, cam_.isConnected() ? ", app is using the camera" : "");
                statsStart = now;
                sent = repeated = 0;
                dropped0 = d;
            }
        }
    }

    VirtualCamera& cam_;
    const size_t bytes_;
    const int fps_, target_;
    std::mutex m_;
    std::deque<std::vector<uint8_t>> queue_;
    std::vector<std::vector<uint8_t>> pool_;
    std::vector<uint8_t> last_;
    bool primed_ = false;
    int starved_ = 0;
    long dropped_ = 0;
    std::atomic<bool> running_{true};
    std::thread thread_;
};

// Reads frames until the connection drops. Returns the number of decoded frames.
long runSession(Socket& sock, Pacer& pacer, const Options& o, long framesSoFar) {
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
    AVPacket* pkt = av_packet_alloc();
    AVFrame* frame = av_frame_alloc();
    FrameConverter conv(o.width, o.height, o.fill);

    constexpr uint32_t kMaxFrameBytes = 16u << 20;
    long decoded = 0;
    while (true) {
        uint8_t header[4];
        if (!sock.recvAll(header, 4)) break;
        uint32_t len = uint32_t(header[0]) << 24 | uint32_t(header[1]) << 16 |
                       uint32_t(header[2]) << 8 | header[3];
        if (len == 0 || len > kMaxFrameBytes) {
            std::fprintf(stderr, "Bad frame length %u, dropping connection\n", len);
            break;
        }
        if (av_new_packet(pkt, int(len)) < 0) break;
        if (!sock.recvAll(pkt->data, len)) { av_packet_unref(pkt); break; }

        int rc = avcodec_send_packet(ctx, pkt);
        av_packet_unref(pkt);
        if (rc < 0) continue;  // corrupt data: skip, the next key frame recovers
        while (avcodec_receive_frame(ctx, frame) == 0) {
            if (const auto* img = conv.convert(frame)) pacer.push(*img);
            ++decoded;
        }
        if (o.maxFrames > 0 && framesSoFar + decoded >= o.maxFrames) break;
    }

    av_frame_free(&frame);
    av_packet_free(&pkt);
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
#ifdef _WIN32
    timeBeginPeriod(1);  // 1 ms timer resolution, so frame pacing is accurate
#endif

    VirtualCamera cam;
    if (!cam.create(o.width, o.height)) {
        std::fprintf(stderr,
                     "Cannot create the virtual camera. Is softcam.dll registered "
                     "(RegisterSoftcam.bat) and no other receiver running?\n");
        return 1;
    }
    std::printf("Virtual camera ready (%dx%d, %d fps).\n", o.width, o.height, o.fps);

    Listener listener;
    if (!listener.listen(o.port)) {
        std::fprintf(stderr, "Cannot open TCP port %d (another receiver running?)\n", o.port);
        return 1;
    }
    enableConsoleColorsAndUtf8();

    long total = 0;
    {
        Pacer pacer(cam, o.width, o.height, o.fps, o.buffer);
        while (o.maxFrames == 0 || total < o.maxFrames) {
            const std::string ip = primaryLanIp();
            const std::string url =
                "phonecam://" + (ip.empty() ? "?" : ip) + ":" + std::to_string(o.port);
            std::printf("\nMo app PhoneCam tren iPhone va quet ma QR nay (cung mang Wi-Fi):\n\n");
            if (!ip.empty()) printQr(url);
            std::printf("\nHoac nhap tay tren iPhone:  %s   cong %d\n",
                        ip.empty() ? "(khong tim thay IP)" : ip.c_str(), o.port);
            std::printf("Dang cho iPhone ket noi...\n");

            std::string peer;
            socket_t c = listener.accept(peer);
            if (c == kBadSocket) continue;
            Socket sock(c);
            std::printf("iPhone da ket noi: %s\n", peer.c_str());
            total += runSession(sock, pacer, o, total);
            std::printf("Mat ket noi.\n");
            pacer.showIdle();
            if (o.maxFrames > 0) break;
        }
    }
    std::printf("Decoded %ld frames in total.\n", total);
    return 0;
}
