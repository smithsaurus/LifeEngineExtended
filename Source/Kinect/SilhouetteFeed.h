// Thread-safe hand-off of the latest body outline from a SilhouetteSource (its own thread)
// to the simulation engine (engine thread).
//
// A mask is a w*h grid, row-major, where 1 = inside a person and 0 = outside.

#ifndef LIFEENGINEEXTENDED_SILHOUETTEFEED_H
#define LIFEENGINEEXTENDED_SILHOUETTEFEED_H

#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

class SilhouetteFeed {
public:
    // When false the engine removes every wall it placed for the outline.
    std::atomic<bool> enabled{false};

    // How many separate people the source currently sees (used for the soundscape).
    std::atomic<int> people{0};

    // Spawning creatures into body area that newly appears (e.g. a new person walking in).
    std::atomic<bool> spawn_in_new_area{true};
    // Spawn once the new area is at least this % of the world (ignores small edge wobble).
    std::atomic<int> spawn_threshold_percent{3};
    // How many new cells per spawned creature.
    std::atomic<int> spawn_cells_per_creature{80};

    // Gentle edges, so arm movements and outline jitter don't wipe out creatures:
    // a cell must stay outside the outline this long before it turns into wall.
    std::atomic<int> edge_delay_ms{300};
    // Organisms in the way of a new wall are pushed up to this many cells to a free spot.
    std::atomic<int> push_distance{6};
    // If there is no room to push: move to a random free spot in the body (true) or die (false).
    std::atomic<bool> relocate_when_stuck{false};

    // How the camera image is mapped onto a world of a different shape.
    enum FitMode { Fit = 0, Fill = 1, Stretch = 2 };
    // Fit: whole image visible, unused strips at the sides (or top/bottom) stay wall.
    // Fill: image covers the whole world, the overhanging top/bottom (or sides) is cropped.
    // Stretch: image covers the whole world exactly; people look wider or narrower.
    std::atomic<int> fit_mode{Fill};

    void publish(std::vector<uint8_t> && new_mask, int w, int h) {
        std::lock_guard<std::mutex> lock(mutex);
        mask.swap(new_mask);
        width = w;
        height = h;
        version++;
    }

    void clear() {
        people = 0;
        std::lock_guard<std::mutex> lock(mutex);
        mask.clear();
        width = 0;
        height = 0;
        version++;
    }

    // Copies the newest mask into `out` if it is newer than `last_version`.
    bool read_if_newer(uint64_t & last_version, std::vector<uint8_t> & out, int & w, int & h) {
        std::lock_guard<std::mutex> lock(mutex);
        if (version == last_version) { return false; }
        last_version = version;
        out = mask;
        w = width;
        h = height;
        return true;
    }

private:
    std::mutex mutex;
    std::vector<uint8_t> mask;
    int width = 0;
    int height = 0;
    uint64_t version = 0;
};

#endif //LIFEENGINEEXTENDED_SILHOUETTEFEED_H
