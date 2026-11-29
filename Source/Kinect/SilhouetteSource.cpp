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
    set_people(0);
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

        // A figure walks in from the left, across, and out to the right; the view stays empty
        // for a few seconds, then the next one walks in. Every other pass a second, smaller
        // figure follows behind, so "two people" can be tested too.
        constexpr float SPEED = 30.f;
        constexpr float EMPTY_SECONDS = 4.f;
        constexpr float FOLLOW_GAP = 130.f;
        const float walk_seconds = (W + 160.f + FOLLOW_GAP) / SPEED;
        const float cycle_seconds = walk_seconds + EMPTY_SECONDS;
        const int cycle = int(t / cycle_seconds);
        const float phase = std::fmod(t, cycle_seconds);
        const float lead_x = -80.f + std::min(phase, walk_seconds) * SPEED;

        struct Figure { float cx; float scale; float time_offset; };
        std::vector<Figure> figures{{lead_x, 1.f, 0.f}};
        if (cycle % 2 == 1) { figures.push_back({lead_x - FOLLOW_GAP, 0.85f, 1.3f}); }

        std::fill(raw.begin(), raw.end(), 0);
        int people = 0;
        for (auto & f: figures) {
            if (f.cx < -60 || f.cx > W + 60) { continue; }   // fully out of view
            people++;

            const float s = f.scale;
            const float ft = t + f.time_offset;
            const float wave = std::sin(ft * 3.f);
            const float step = std::sin(ft * 2.f) * 12.f;
            const float cx = f.cx;
            const float base = 228;                           // feet stay on the floor
            auto Y = [&](float y) { return base - (base - y) * s; };

            struct Limb { float ax, ay, bx, by, r; };
            Limb limbs[] = {
                {cx, Y(72), cx, Y(140), 22 * s},                                   // torso
                {cx - 14 * s, Y(140), cx - (20 + step) * s, Y(228), 9 * s},        // left leg
                {cx + 14 * s, Y(140), cx + (20 + step) * s, Y(228), 9 * s},        // right leg
                {cx - 20 * s, Y(80), cx - 60 * s, Y(70 - wave * 45), 7 * s},       // left arm (waving)
                {cx + 20 * s, Y(80), cx + 55 * s, Y(130), 7 * s},                  // right arm
            };
            const float head_y = Y(45);

            for (int y = 0; y < H; y++) {
                for (int x = std::max(0, int(cx - 80)); x < std::min(W, int(cx + 80)); x++) {
                    bool inside = std::hypot(x - cx, y - head_y) < 20 * s;
                    for (auto & l: limbs) {
                        if (inside) { break; }
                        inside = dist_to_segment(x, y, l.ax, l.ay, l.bx, l.by) < l.r;
                    }
                    if (inside) { raw[x + y * W] = 1; }
                }
            }
        }

        set_people(people);
        publish_raw(raw, W, H);
        std::this_thread::sleep_for(std::chrono::milliseconds(33));
    }
}
