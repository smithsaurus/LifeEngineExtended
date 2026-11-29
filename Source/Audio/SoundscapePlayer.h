// Looping ambient soundscape that reacts to how many people are in view.
//
// Plays any number of looping WAV tracks mixed together. Each track fades smoothly
// (per sample, so no clicks) towards a target level set from the UI thread. Loops are
// seamless: the end of a track is crossfaded into its beginning.
// Audio runs on its own thread so a busy simulation can't make it stutter.

#ifndef LIFEENGINEEXTENDED_SOUNDSCAPEPLAYER_H
#define LIFEENGINEEXTENDED_SOUNDSCAPEPLAYER_H

#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

#include <QObject>
#include <QString>
#include <QStringList>

class QThread;
class SoundscapeWorker;

class SoundscapePlayer {
public:
    SoundscapePlayer();
    ~SoundscapePlayer();

    // Loads the tracks and starts audio output (asynchronously). Track i is controlled by
    // set_target(i, ...). Call once.
    void start(const QStringList & wav_paths);

    // Target level 0..1 for a track; it fades there over fade_seconds.
    void set_target(int track, float level);

    std::atomic<float> master_volume{0.8f};
    std::atomic<float> fade_seconds{4.f};

    QString status();

private:
    QThread * thread = nullptr;
    SoundscapeWorker * worker = nullptr;
};

#endif //LIFEENGINEEXTENDED_SOUNDSCAPEPLAYER_H
