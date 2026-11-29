// Xbox 360 Kinect body outline via Kinect for Windows SDK v1.8.
//
// The depth stream "with player index" labels every depth pixel with the person (1-6) it
// belongs to, or 0 for background. Any non-zero pixel is inside the outline.
// Kept in its own file so <windows.h> and the Kinect headers don't leak into Qt code.

#ifdef __KINECT__

#include "SilhouetteSource.h"

#include <windows.h>
#include <ole2.h>
#include <NuiApi.h>

#include <chrono>
#include <cstdio>

namespace {
std::string hr_text(const char * what, HRESULT hr) {
    char buf[128];
    std::snprintf(buf, sizeof(buf), "%s (error 0x%08lx)", what, static_cast<unsigned long>(hr));
    return buf;
}
}

void KinectSilhouetteSource::run() {
    constexpr int W = 320;
    constexpr int H = 240;
    std::vector<uint8_t> raw(W * H);

    // Outer loop: (re)connect, so the Kinect can be plugged in or replugged while running.
    while (running) {
        int count = 0;
        if (FAILED(NuiGetSensorCount(&count)) || count == 0) {
            set_status("No Kinect found - check its power adapter and USB");
            std::this_thread::sleep_for(std::chrono::seconds(1));
            continue;
        }

        INuiSensor * sensor = nullptr;
        HRESULT hr = NuiCreateSensorByIndex(0, &sensor);
        if (FAILED(hr) || !sensor) {
            set_status(hr_text("Could not open Kinect", hr));
            std::this_thread::sleep_for(std::chrono::seconds(1));
            continue;
        }

        hr = sensor->NuiStatus();
        if (hr != S_OK) {
            set_status(hr_text("Kinect not ready - is the power adapter plugged in?", hr));
            sensor->Release();
            std::this_thread::sleep_for(std::chrono::seconds(1));
            continue;
        }

        // Player index only works with skeleton tracking switched on.
        hr = sensor->NuiInitialize(NUI_INITIALIZE_FLAG_USES_DEPTH_AND_PLAYER_INDEX | NUI_INITIALIZE_FLAG_USES_SKELETON);
        if (SUCCEEDED(hr)) { hr = sensor->NuiSkeletonTrackingEnable(nullptr, 0); }

        HANDLE frame_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        HANDLE stream = nullptr;
        if (SUCCEEDED(hr)) {
            hr = sensor->NuiImageStreamOpen(NUI_IMAGE_TYPE_DEPTH_AND_PLAYER_INDEX, NUI_IMAGE_RESOLUTION_320x240,
                                            0, 2, frame_event, &stream);
        }

        if (FAILED(hr)) {
            set_status(hr_text("Could not start Kinect depth stream", hr));
        } else {
            set_status("Kinect running");
            while (running) {
                if (WaitForSingleObject(frame_event, 250) != WAIT_OBJECT_0) {
                    if (sensor->NuiStatus() != S_OK) { set_status("Kinect disconnected"); break; }
                    continue;
                }

                NUI_IMAGE_FRAME frame;
                if (FAILED(sensor->NuiImageStreamGetNextFrame(stream, 0, &frame))) { continue; }

                NUI_LOCKED_RECT rect;
                frame.pFrameTexture->LockRect(0, &rect, nullptr, 0);
                // Pixels per player label (1-6); used to count how many people are in view.
                int player_pixels[8] = {};
                if (rect.Pitch != 0) {
                    for (int y = 0; y < H; y++) {
                        auto * row = reinterpret_cast<const USHORT *>(rect.pBits + y * rect.Pitch);
                        for (int x = 0; x < W; x++) {
                            const int player = row[x] & NUI_IMAGE_PLAYER_INDEX_MASK;
                            raw[x + y * W] = player != 0;
                            player_pixels[player]++;
                        }
                    }
                }
                frame.pFrameTexture->UnlockRect(0);
                sensor->NuiImageStreamReleaseFrame(stream, &frame);

                if (rect.Pitch != 0) {
                    // Ignore tiny fragments (a hand at the edge of view, noise).
                    int people = 0;
                    for (int i = 1; i < 8; i++) { if (player_pixels[i] >= 300) { people++; } }
                    set_people(people);
                    publish_raw(raw, W, H);
                }
            }
        }

        sensor->NuiShutdown();
        sensor->Release();
        CloseHandle(frame_event);

        if (running) { std::this_thread::sleep_for(std::chrono::seconds(1)); }
    }
}

#endif
