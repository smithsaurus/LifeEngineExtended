#include "SoundscapePlayer.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <QAudioDevice>
#include <QAudioFormat>
#include <QAudioSink>
#include <QFile>
#include <QFileInfo>
#include <QIODevice>
#include <QMediaDevices>
#include <QThread>

namespace {

// Gentle limiter: unchanged below 0.8, then rounds peaks off smoothly towards 1.0
// instead of hard clipping (which crackles) when both tracks play loudly.
float soft_clip(float x) {
    const float a = std::abs(x);
    if (a <= 0.8f) { return x; }
    return std::copysign(0.8f + 0.2f * std::tanh((a - 0.8f) / 0.2f), x);
}

// A track decoded to stereo float samples at the output sample rate.
struct Track {
    std::vector<float> samples;        // interleaved L, R
    int64_t frames = 0;
    int64_t crossfade = 0;             // frames blended at the loop point
    int64_t pos = 0;
    bool looped = false;

    std::atomic<float> target{0.f};
    float gain = 0.f;                  // current level 0..1, ramps towards target

    // Next stereo frame, looping seamlessly: playback wraps early and the skipped tail is
    // faded out over the first `crossfade` frames of the next pass.
    void next(float & l, float & r) {
        const float * s = samples.data();
        l = s[pos * 2];
        r = s[pos * 2 + 1];
        if (looped && pos < crossfade) {
            const float a = float(pos) / float(crossfade);
            const int64_t tail = frames - crossfade + pos;
            l = l * a + s[tail * 2] * (1.f - a);
            r = r * a + s[tail * 2 + 1] * (1.f - a);
        }
        if (++pos >= frames - crossfade) { pos = 0; looped = true; }
    }
};

// Reads a PCM (16/24/32-bit) or float WAV into stereo floats, resampled to `out_rate`.
bool load_wav(const QString & path, int out_rate, Track & track, QString & error) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) { error = "Can't open " + QFileInfo(path).fileName(); return false; }
    const QByteArray bytes = file.readAll();
    const auto * d = reinterpret_cast<const uint8_t *>(bytes.constData());
    const int64_t size = bytes.size();
    auto u16 = [&](int64_t i) { return uint16_t(d[i] | d[i + 1] << 8); };
    auto u32 = [&](int64_t i) { return uint32_t(d[i] | d[i + 1] << 8 | d[i + 2] << 16 | uint32_t(d[i + 3]) << 24); };

    if (size < 12 || std::memcmp(d, "RIFF", 4) != 0 || std::memcmp(d + 8, "WAVE", 4) != 0) {
        error = QFileInfo(path).fileName() + " is not a WAV file"; return false;
    }

    int format = 0, channels = 0, rate = 0, bits = 0;
    int64_t data_start = -1, data_size = 0;
    for (int64_t i = 12; i + 8 <= size;) {
        const uint32_t chunk_size = u32(i + 4);
        if (std::memcmp(d + i, "fmt ", 4) == 0 && i + 24 <= size) {
            format = u16(i + 8);
            channels = u16(i + 10);
            rate = int(u32(i + 12));
            bits = u16(i + 22);
            if (format == 0xFFFE && i + 34 <= size) { format = u16(i + 32); }   // WAVE_FORMAT_EXTENSIBLE
        } else if (std::memcmp(d + i, "data", 4) == 0) {
            data_start = i + 8;
            data_size = std::min<int64_t>(chunk_size, size - data_start);
            break;
        }
        i += 8 + chunk_size + (chunk_size & 1);
    }

    const bool pcm = format == 1 && (bits == 16 || bits == 24 || bits == 32);
    const bool flt = format == 3 && bits == 32;
    if (data_start < 0 || channels < 1 || rate <= 0 || !(pcm || flt)) {
        error = QFileInfo(path).fileName() + ": unsupported WAV format"; return false;
    }

    const int bytes_per_sample = bits / 8;
    const int64_t in_frames = data_size / (bytes_per_sample * channels);
    auto sample = [&](int64_t frame, int ch) -> float {
        const int64_t i = data_start + (frame * channels + std::min(ch, channels - 1)) * bytes_per_sample;
        if (flt) { float f; std::memcpy(&f, d + i, 4); return f; }
        switch (bits) {
            case 16: return float(int16_t(u16(i))) / 32768.f;
            case 24: { int32_t v = int32_t(d[i] | d[i + 1] << 8 | d[i + 2] << 16); if (v & 0x800000) { v |= ~0xFFFFFF; } return float(v) / 8388608.f; }
            default: return float(int32_t(u32(i))) / 2147483648.f;
        }
    };

    // Convert to stereo at the output rate (linear interpolation if the rates differ).
    const double ratio = double(rate) / out_rate;
    const int64_t out_frames = int64_t(in_frames / ratio);
    track.samples.resize(out_frames * 2);
    for (int64_t f = 0; f < out_frames; f++) {
        const double src = f * ratio;
        const int64_t i0 = std::min<int64_t>(int64_t(src), in_frames - 1);
        const int64_t i1 = std::min<int64_t>(i0 + 1, in_frames - 1);
        const float a = float(src - i0);
        for (int ch = 0; ch < 2; ch++) {
            track.samples[f * 2 + ch] = sample(i0, ch) * (1.f - a) + sample(i1, ch) * a;
        }
    }
    track.frames = out_frames;
    track.crossfade = std::min<int64_t>(out_rate * 3, out_frames / 4);   // 3 s loop crossfade
    return out_frames > 0;
}

}

// Mixes all tracks on demand for the audio sink (pull mode).
class MixerDevice: public QIODevice {
public:
    MixerDevice(std::vector<std::unique_ptr<Track>> & tracks, QAudioFormat format,
                std::atomic<float> & master, std::atomic<float> & fade_seconds):
            tracks(tracks), format(format), master(master), fade_seconds(fade_seconds) {}

    bool isSequential() const override { return true; }
    qint64 bytesAvailable() const override { return 1 << 20; }

protected:
    qint64 writeData(const char *, qint64) override { return -1; }

    qint64 readData(char * data, qint64 max_size) override {
        const int channels = format.channelCount();
        const int bytes_per_frame = format.bytesPerFrame();
        const int64_t frames = max_size / bytes_per_frame;
        if (frames <= 0) { return 0; }

        // Linear ramp per sample; squared for a more natural-sounding loudness curve.
        const float step = 1.f / std::max(0.05f, fade_seconds.load()) / float(format.sampleRate());
        const float master_volume = master.load();

        for (int64_t f = 0; f < frames; f++) {
            float l = 0, r = 0;
            for (auto & t: tracks) {
                const float target = t->target.load(std::memory_order_relaxed);
                if (t->gain < target) { t->gain = std::min(target, t->gain + step); }
                else if (t->gain > target) { t->gain = std::max(target, t->gain - step); }
                if (t->gain <= 0.f) { continue; }   // silent tracks don't advance

                float tl, tr;
                t->next(tl, tr);
                const float g = t->gain * t->gain;
                l += tl * g;
                r += tr * g;
            }
            l = soft_clip(l * master_volume);
            r = soft_clip(r * master_volume);

            char * out = data + f * bytes_per_frame;
            for (int ch = 0; ch < channels; ch++) {
                const float v = ch == 0 ? l : (ch == 1 ? r : 0.5f * (l + r));
                switch (format.sampleFormat()) {
                    case QAudioFormat::Float: { std::memcpy(out + ch * 4, &v, 4); } break;
                    case QAudioFormat::Int32: { int32_t s = int32_t(v * 2147483647.f); std::memcpy(out + ch * 4, &s, 4); } break;
                    case QAudioFormat::Int16: { int16_t s = int16_t(v * 32767.f); std::memcpy(out + ch * 2, &s, 2); } break;
                    default: { out[ch] = char(uint8_t(v * 127.f + 128.f)); } break;
                }
            }
        }
        return frames * bytes_per_frame;
    }

private:
    std::vector<std::unique_ptr<Track>> & tracks;
    QAudioFormat format;
    std::atomic<float> & master;
    std::atomic<float> & fade_seconds;
};

// Lives on the audio thread: loads tracks and owns the audio sink.
class SoundscapeWorker: public QObject {
public:
    std::vector<std::unique_ptr<Track>> tracks;
    std::unique_ptr<MixerDevice> mixer;
    std::unique_ptr<QAudioSink> sink;

    std::mutex status_mutex;
    QString status_text = "Loading sounds...";
    std::atomic<float> * master = nullptr;
    std::atomic<float> * fade = nullptr;

    void set_status(const QString & text) { std::lock_guard<std::mutex> lock(status_mutex); status_text = text; }

    void begin(const QStringList & paths, const std::vector<float> & initial_targets) {
        const QAudioDevice device = QMediaDevices::defaultAudioOutput();
        if (device.isNull()) { set_status("No audio output device"); return; }

        // Prefer 44.1 kHz stereo float; otherwise use what the device likes.
        QAudioFormat format;
        format.setSampleRate(44100);
        format.setChannelCount(2);
        format.setSampleFormat(QAudioFormat::Float);
        if (!device.isFormatSupported(format)) {
            format.setSampleFormat(QAudioFormat::Int16);
            if (!device.isFormatSupported(format)) { format = device.preferredFormat(); }
        }

        // Load into a local list first; the UI thread may read `tracks` (set_target) meanwhile.
        std::vector<std::unique_ptr<Track>> loaded;
        for (int i = 0; i < paths.size(); i++) {
            auto track = std::make_unique<Track>();
            QString error;
            if (!load_wav(paths[i], format.sampleRate(), *track, error)) { set_status(error); return; }
            track->target = i < int(initial_targets.size()) ? initial_targets[i] : 0.f;
            loaded.push_back(std::move(track));
        }
        {
            std::lock_guard<std::mutex> lock(status_mutex);
            tracks.swap(loaded);
        }

        mixer = std::make_unique<MixerDevice>(tracks, format, *master, *fade);
        mixer->open(QIODevice::ReadOnly);
        sink = std::make_unique<QAudioSink>(device, format);
        sink->setBufferSize(format.bytesForDuration(150000));   // 150 ms
        sink->start(mixer.get());
        set_status(sink->error() == QAudio::NoError ? "Sound ready" : "Audio output error");
    }

    void end() {
        if (sink) { sink->stop(); }
        sink.reset();
        mixer.reset();
    }
};

SoundscapePlayer::SoundscapePlayer() = default;

SoundscapePlayer::~SoundscapePlayer() {
    if (!thread) { return; }
    QMetaObject::invokeMethod(worker, [w = worker] { w->end(); }, Qt::BlockingQueuedConnection);
    thread->quit();
    thread->wait();
    delete worker;
    delete thread;
}

void SoundscapePlayer::start(const QStringList & wav_paths) {
    if (thread) { return; }
    thread = new QThread;
    worker = new SoundscapeWorker;
    worker->master = &master_volume;
    worker->fade = &fade_seconds;
    worker->moveToThread(thread);
    thread->start();

    std::vector<float> initial(wav_paths.size(), 0.f);
    QMetaObject::invokeMethod(worker, [w = worker, wav_paths, initial] { w->begin(wav_paths, initial); });
}

void SoundscapePlayer::set_target(int track, float level) {
    if (!worker) { return; }
    // Tracks are created on the audio thread; until loaded, targets are simply not applied yet.
    // (Status says "Loading sounds..." meanwhile; the UI keeps re-sending targets.)
    std::lock_guard<std::mutex> lock(worker->status_mutex);
    if (track >= 0 && track < int(worker->tracks.size())) { worker->tracks[track]->target = level; }
}

QString SoundscapePlayer::status() {
    if (!worker) { return "Sound off"; }
    std::lock_guard<std::mutex> lock(worker->status_mutex);
    return worker->status_text;
}
