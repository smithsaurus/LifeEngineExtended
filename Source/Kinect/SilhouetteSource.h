// Sources of a body outline (silhouette) that run on their own thread and publish
// cleaned-up masks into a SilhouetteFeed.
//
//  - FakeSilhouetteSource:   an animated test figure, for working without a Kinect.
//  - KinectSilhouetteSource: an Xbox 360 Kinect via Kinect for Windows SDK v1.8
//                            (only available when built with __KINECT__).
//  - Kinect2SilhouetteSource: a Kinect v2 (Xbox One Kinect); loads the Kinect v2 runtime at
//                            run time, so it is always built on Windows.

#ifndef LIFEENGINEEXTENDED_SILHOUETTESOURCE_H
#define LIFEENGINEEXTENDED_SILHOUETTESOURCE_H

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "SilhouetteFeed.h"

class SilhouetteSource {
public:
    explicit SilhouetteSource(SilhouetteFeed & feed): feed(feed) {}
    virtual ~SilhouetteSource() = default;

    SilhouetteSource(const SilhouetteSource &) = delete;
    SilhouetteSource & operator=(const SilhouetteSource &) = delete;

    void start();
    // Stops and joins the thread. Derived classes must call this in their destructor.
    void stop();

    std::string status();

    // Flip left-right so the outline moves like a mirror image of the person.
    std::atomic<bool> mirror{true};

protected:
    // Runs on the source thread; must return soon after `running` becomes false.
    virtual void run() = 0;

    // Mirrors and cleans up a raw mask, then hands it to the feed.
    void publish_raw(const std::vector<uint8_t> & raw, int w, int h);
    void set_status(const std::string & text);
    void set_people(int count) { feed.people = count; }

    std::atomic<bool> running{false};

private:
    SilhouetteFeed & feed;
    std::thread thread;
    std::mutex status_mutex;
    std::string status_text = "Stopped";
};

class FakeSilhouetteSource: public SilhouetteSource {
public:
    using SilhouetteSource::SilhouetteSource;
    ~FakeSilhouetteSource() override { stop(); }
protected:
    void run() override;
};

#ifdef __KINECT__
class KinectSilhouetteSource: public SilhouetteSource {
public:
    using SilhouetteSource::SilhouetteSource;
    ~KinectSilhouetteSource() override { stop(); }
protected:
    void run() override;
};
#endif

#ifdef _WIN32
class Kinect2SilhouetteSource: public SilhouetteSource {
public:
    using SilhouetteSource::SilhouetteSource;
    ~Kinect2SilhouetteSource() override { stop(); }
protected:
    void run() override;
};
#endif

#endif //LIFEENGINEEXTENDED_SILHOUETTESOURCE_H
