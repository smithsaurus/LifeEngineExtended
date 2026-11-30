// Kinect v2 (Xbox One Kinect / Kinect for Windows v2) body outline.
//
// The "body index" stream labels every pixel of the 512x424 depth image with the person (0-5) it
// belongs to, or 255 for background. Any pixel that is not 255 is inside the outline.
//
// The Kinect v2 runtime (Kinect20.dll, installed with the sensor's driver) is loaded while the
// program runs, so building needs no Kinect SDK and the program still starts on PCs without it.
// The few interfaces used are declared below in the same order as in the SDK's Kinect.h; only
// the methods that are called have real parameter types, the rest just keep the slots in order.
//
// Kept in its own file so <windows.h> doesn't leak into Qt code.

#ifdef _WIN32

#include "SilhouetteSource.h"

#include <windows.h>
#include <unknwn.h>

#include <chrono>
#include <cstdio>

// Not in an anonymous namespace on purpose: GCC would then assume nothing implements these
// interfaces (the real objects come from Kinect20.dll) and turn every call into a crash stub.
namespace kinect2 {

using WAITABLE_HANDLE = INT_PTR;
#define K2_METHOD(name, ...) virtual HRESULT STDMETHODCALLTYPE name(__VA_ARGS__) = 0

struct IFrameDescription: IUnknown {
    K2_METHOD(get_Width, int * width);
    K2_METHOD(get_Height, int * height);
    K2_METHOD(get_HorizontalFieldOfView, float *);
    K2_METHOD(get_VerticalFieldOfView, float *);
    K2_METHOD(get_DiagonalFieldOfView, float *);
    K2_METHOD(get_LengthInPixels, UINT * length);
    K2_METHOD(get_BytesPerPixel, UINT * bytes);
};

struct IBodyIndexFrameSource;

struct IBodyIndexFrame: IUnknown {
    K2_METHOD(CopyFrameDataToArray, UINT capacity, BYTE * buffer);
    K2_METHOD(AccessUnderlyingBuffer, UINT * capacity, BYTE ** buffer);
    K2_METHOD(get_FrameDescription, IFrameDescription ** description);
    K2_METHOD(get_RelativeTime, INT64 *);
    K2_METHOD(get_BodyIndexFrameSource, IBodyIndexFrameSource **);
};

struct IBodyIndexFrameReader: IUnknown {
    K2_METHOD(SubscribeFrameArrived, WAITABLE_HANDLE *);
    K2_METHOD(UnsubscribeFrameArrived, WAITABLE_HANDLE);
    K2_METHOD(GetFrameArrivedEventData, WAITABLE_HANDLE, void **);
    K2_METHOD(AcquireLatestFrame, IBodyIndexFrame ** frame);
    K2_METHOD(get_IsPaused, BOOLEAN *);
    K2_METHOD(put_IsPaused, BOOLEAN);
    K2_METHOD(get_BodyIndexFrameSource, IBodyIndexFrameSource **);
};

struct IBodyIndexFrameSource: IUnknown {
    K2_METHOD(SubscribeFrameCaptured, WAITABLE_HANDLE *);
    K2_METHOD(UnsubscribeFrameCaptured, WAITABLE_HANDLE);
    K2_METHOD(GetFrameCapturedEventData, WAITABLE_HANDLE, void **);
    K2_METHOD(get_IsActive, BOOLEAN *);
    K2_METHOD(OpenReader, IBodyIndexFrameReader ** reader);
    K2_METHOD(get_FrameDescription, IFrameDescription ** description);
    K2_METHOD(get_KinectSensor, void **);
};

struct IKinectSensor: IUnknown {
    K2_METHOD(SubscribeIsAvailableChanged, WAITABLE_HANDLE *);
    K2_METHOD(UnsubscribeIsAvailableChanged, WAITABLE_HANDLE);
    K2_METHOD(GetIsAvailableChangedEventData, WAITABLE_HANDLE, void **);
    K2_METHOD(Open);
    K2_METHOD(Close);
    K2_METHOD(get_IsOpen, BOOLEAN * is_open);
    K2_METHOD(get_IsAvailable, BOOLEAN * is_available);
    K2_METHOD(get_ColorFrameSource, void **);
    K2_METHOD(get_DepthFrameSource, void **);
    K2_METHOD(get_BodyFrameSource, void **);
    K2_METHOD(get_BodyIndexFrameSource, IBodyIndexFrameSource ** source);
};

#undef K2_METHOD

}

namespace {
using namespace kinect2;

using GetDefaultKinectSensorFn = HRESULT (WINAPI *)(IKinectSensor **);

template<class T> void release(T *& p) { if (p) { p->Release(); p = nullptr; } }

std::string hr_text(const char * what, HRESULT hr) {
    char buf[128];
    std::snprintf(buf, sizeof(buf), "%s (error 0x%08lx)", what, static_cast<unsigned long>(hr));
    return buf;
}

}

void Kinect2SilhouetteSource::run() {
    using clock = std::chrono::steady_clock;
    using namespace std::chrono_literals;

    HMODULE dll = LoadLibraryW(L"Kinect20.dll");
    auto get_default_sensor = dll ? reinterpret_cast<GetDefaultKinectSensorFn>(
            reinterpret_cast<void *>(GetProcAddress(dll, "GetDefaultKinectSensor"))) : nullptr;
    if (!get_default_sensor) {
        set_status("Kinect v2 runtime not installed (install Kinect for Windows SDK 2.0 or Runtime 2.0)");
        if (dll) { FreeLibrary(dll); }
        while (running) { std::this_thread::sleep_for(200ms); }
        return;
    }
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    IKinectSensor * sensor = nullptr;
    IBodyIndexFrameSource * source = nullptr;
    IFrameDescription * description = nullptr;
    IBodyIndexFrameReader * reader = nullptr;
    int W = 0, H = 0;

    HRESULT hr = get_default_sensor(&sensor);
    if (SUCCEEDED(hr) && sensor) { hr = sensor->Open(); }
    if (SUCCEEDED(hr)) { hr = sensor->get_BodyIndexFrameSource(&source); }
    if (SUCCEEDED(hr)) { hr = source->get_FrameDescription(&description); }
    if (SUCCEEDED(hr)) { description->get_Width(&W); description->get_Height(&H); }
    if (SUCCEEDED(hr)) { hr = source->OpenReader(&reader); }

    if (FAILED(hr) || !reader) {
        set_status(hr_text("Could not start Kinect v2", hr));
    } else if (W != 512 || H != 424) {
        set_status("Kinect v2 runtime gave an unexpected image size");   // interface mismatch guard
    } else {
        std::vector<uint8_t> raw(W * H);
        auto last_frame = clock::now();
        auto last_check = clock::time_point{};
        bool have_frames = false;     // received at least one frame since the last dropout
        bool showing = false;         // an outline is currently published
        bool was_available = false;
        int dropouts = 0;

        set_status("Kinect v2 waiting for sensor...");
        while (running) {
            IBodyIndexFrame * frame = nullptr;
            if (SUCCEEDED(reader->AcquireLatestFrame(&frame)) && frame) {
                UINT size = 0;
                BYTE * buffer = nullptr;
                int body_pixels[6] = {};
                if (SUCCEEDED(frame->AccessUnderlyingBuffer(&size, &buffer)) && buffer && size == UINT(W * H)) {
                    for (int i = 0; i < W * H; i++) {
                        const BYTE body = buffer[i];
                        raw[i] = body < 6;
                        if (body < 6) { body_pixels[body]++; }
                    }
                    release(frame);

                    // Ignore tiny fragments (a hand at the edge of view, noise).
                    int people = 0;
                    for (int count: body_pixels) { if (count >= 800) { people++; } }
                    set_people(people);
                    publish_raw(raw, W, H);
                    showing = true;

                    last_frame = clock::now();
                    if (!have_frames) {
                        have_frames = true;
                        set_status(dropouts == 0 ? "Kinect v2 running"
                                                 : "Kinect v2 running (" + std::to_string(dropouts) + " dropouts so far)");
                    }
                    continue;
                }
                release(frame);
            }

            std::this_thread::sleep_for(5ms);
            const auto now = clock::now();

            // The Kinect v2 sometimes drops out for a moment. Keep the last outline through short
            // gaps (a common Kinect v2 fault cycles ~7 s on, ~5 s off) so the world doesn't jump;
            // clear it if the sensor stays away longer.
            if (showing && now - last_frame > 8s) {
                set_people(0);
                publish_raw(std::vector<uint8_t>(W * H, 0), W, H);
                showing = false;
            }

            if (now - last_check > 250ms) {
                last_check = now;
                BOOLEAN available = FALSE;
                sensor->get_IsAvailable(&available);
                if (!available && was_available) { dropouts++; }
                if (!available) {
                    have_frames = false;
                    set_status(dropouts == 0 ? "Kinect v2 not available - check power and USB 3"
                                             : "Kinect v2 dropped out, reconnecting... (" + std::to_string(dropouts) + " dropouts)");
                } else if (now - last_frame > 1s) {
                    have_frames = false;
                    set_status("Kinect v2 connected, waiting for frames...");
                }
                was_available = available;
            }
        }
    }

    release(reader);
    release(description);
    release(source);
    if (sensor) { sensor->Close(); }
    release(sensor);
    CoUninitialize();
    FreeLibrary(dll);
}

#endif
