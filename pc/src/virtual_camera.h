#pragma once
// Thin wrapper over the virtual camera backend.
//  - Windows: softcam (DirectShow filter, works on Windows 10 and 11).
//  - Elsewhere: a stub that only counts frames, for testing the pipeline.

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <vector>

#ifdef _WIN32
#include <softcam/softcam.h>

class VirtualCamera {
public:
    ~VirtualCamera() { if (cam_) scDeleteCamera(cam_); }
    bool create(int w, int h) {
        // framerate 0: deliver each frame as soon as it arrives (live source).
        cam_ = scCreateCamera(w, h, 0.0f);
        return cam_ != nullptr;
    }
    // image: BGR24, top-down rows, width*height*3 bytes.
    void sendFrame(const uint8_t* image) { scSendFrame(cam_, image); }
    bool isConnected() const { return scIsConnected(cam_); }

private:
    scCamera cam_ = nullptr;
};

#else

class VirtualCamera {
public:
    // The stub reports how evenly frames are delivered (what Zoom would see as smoothness).
    ~VirtualCamera() {
        if (times_.size() < 3) return;
        std::vector<double> d;
        for (size_t i = 1; i < times_.size(); ++i)
            d.push_back(std::chrono::duration<double, std::milli>(times_[i] - times_[i - 1]).count());
        std::vector<double> sorted = d;
        std::sort(sorted.begin(), sorted.end());
        double total = std::chrono::duration<double>(times_.back() - times_.front()).count();
        int late = 0;
        for (double x : d) late += x > 50.0;
        std::printf("[stub camera] %zu frames in %.1fs (%.1f fps); gap ms: median %.1f, p95 %.1f, max %.1f; "
                    "gaps >50ms: %d\n",
                    times_.size(), total, times_.size() / total, sorted[sorted.size() / 2],
                    sorted[size_t(sorted.size() * 0.95)], sorted.back(), late);
    }
    bool create(int w, int h) { w_ = w; h_ = h; return true; }
    void sendFrame(const uint8_t* image) {
        times_.push_back(std::chrono::steady_clock::now());
        // Save the 30th frame so a test can look at it.
        if (++count_ == 30) {
            if (FILE* f = std::fopen("frame30.ppm", "wb")) {
                std::fprintf(f, "P6\n%d %d\n255\n", w_, h_);
                for (int i = 0; i < w_ * h_; ++i) {
                    const uint8_t* p = image + i * 3;
                    uint8_t rgb[3] = {p[2], p[1], p[0]};
                    std::fwrite(rgb, 1, 3, f);
                }
                std::fclose(f);
            }
        }
    }
    bool isConnected() const { return false; }

private:
    int w_ = 0, h_ = 0;
    long count_ = 0;
    std::vector<std::chrono::steady_clock::time_point> times_;
};

#endif
