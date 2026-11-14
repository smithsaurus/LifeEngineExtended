#include "SilhouetteSource.h"

#include <algorithm>
#include <chrono>
#include <cmath>

void SilhouetteSource::start() {
    if (running) { return; }
    running = true;
    thread = std::thread([this] { run(); });
}

void SilhouetteSource::stop() {
    running = false;
    if (thread.joinable()) { thread.join(); }
    set_status("Stopped");
}

std::string SilhouetteSource::status() {
    std::lock_guard<std::mutex> lock(status_mutex);
    return status_text;
}

void SilhouetteSource::set_status(const std::string & text) {
    std::lock_guard<std::mutex> lock(status_mutex);
    status_text = text;
}

namespace {
// 3x3 dilation (grow = true) or erosion (grow = false). Pixels past the edge count as outside.
void morph(const std::vector<uint8_t> & in, std::vector<uint8_t> & out, int w, int h, bool grow) {
    out.assign(in.size(), 0);
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            bool any = false;
            bool all = true;
            for (int dy = -1; dy <= 1; dy++) {
                for (int dx = -1; dx <= 1; dx++) {
                    int nx = x + dx;
                    int ny = y + dy;
                    bool v = nx >= 0 && ny >= 0 && nx < w && ny < h && in[nx + ny * w];
                    any |= v;
                    all &= v;
                }
            }
            out[x + y * w] = grow ? any : all;
        }
    }
}
}

void SilhouetteSource::publish_raw(const std::vector<uint8_t> & raw, int w, int h) {
    std::vector<uint8_t> mask(raw.size());
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            int src_x = mirror ? (w - 1 - x) : x;
            mask[x + y * w] = raw[src_x + y * w] ? 1 : 0;
        }
    }

    // "Closing": fills pinholes and small gaps in the depth outline.
    std::vector<uint8_t> tmp;
    morph(mask, tmp, w, h, true);
    morph(tmp, mask, w, h, false);

    feed.publish(std::move(mask), w, h);
}

// ---------------------------------------------------------------------------------------------
// Animated test figure: a stick person that keeps walking across the view, waving.

namespace {
float dist_to_segment(float px, float py, float ax, float ay, float bx, float by) {
    float vx = bx - ax, vy = by - ay;
    float wx = px - ax, wy = py - ay;
    float t = std::clamp((wx * vx + wy * vy) / (vx * vx + vy * vy), 0.f, 1.f);
    float dx = wx - t * vx, dy = wy - t * vy;
    return std::sqrt(dx * dx + dy * dy);
}
}

void FakeSilhouetteSource::run() {
    constexpr int W = 320;
    constexpr int H = 240;
    set_status("Test figure running");

    auto start = std::chrono::steady_clock::now();
    std::vector<uint8_t> raw(W * H);

    while (running) {
        float t = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();

        // Walks in from the left, across, and out to the right; then the next one walks in.
        float cx = -80.f + std::fmod(t * 30.f, W + 160.f);
        float wave = std::sin(t * 3.f);
        float step = std::sin(t * 2.f) * 12.f;

        struct Limb { float ax, ay, bx, by, r; };
        Limb limbs[] = {
            {cx, 72, cx, 140, 22},                                   // torso
            {cx - 14, 140, cx - 20 - step, 228, 9},                  // left leg
            {cx + 14, 140, cx + 20 + step, 228, 9},                  // right leg
            {cx - 20, 80, cx - 60, 70 - wave * 45, 7},               // left arm (waving)
            {cx + 20, 80, cx + 55, 130, 7},                          // right arm
        };
        float head_y = 45;

        for (int y = 0; y < H; y++) {
            for (int x = 0; x < W; x++) {
                bool inside = std::hypot(x - cx, y - head_y) < 20;
                for (auto & l: limbs) {
                    if (inside) { break; }
                    inside = dist_to_segment(x, y, l.ax, l.ay, l.bx, l.by) < l.r;
                }
                raw[x + y * W] = inside;
            }
        }

        publish_raw(raw, W, H);
        std::this_thread::sleep_for(std::chrono::milliseconds(33));
    }
}
