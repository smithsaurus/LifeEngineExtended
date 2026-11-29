// Settings for the post-processing effects (shaders) shown in the fullscreen display.
// Owned by MainWindow; read by ShaderDisplay every frame and edited by EffectsWindow.
// Everything here is used on the UI thread only.

#ifndef LIFEENGINEEXTENDED_EFFECTSSETTINGS_H
#define LIFEENGINEEXTENDED_EFFECTSSETTINGS_H

#include <QColor>

struct EffectsSettings {
    // Master switch.
    bool enabled = false;

    // Bloom: bright cells spill soft light around them.
    bool  bloom = true;
    float bloom_strength  = 1.2f;
    float bloom_radius    = 1.0f;   // blur spread multiplier
    float bloom_threshold = 0.30f;  // 0..1 brightness where glow starts

    // Trails: frames fade out slowly, so moving things leave light trails.
    bool  trails = true;
    float trail_seconds = 0.25f;    // time for a trail to fade to half brightness

    // Rim glow around the person's outline.
    bool   rim = true;
    float  rim_strength  = 1.0f;
    float  rim_thickness = 10.0f;   // pixels
    QColor rim_color{90, 200, 255};
    bool   rim_pulse = true;

    // Underwater shimmer: gentle moving ripple distortion.
    bool  shimmer = false;
    float shimmer_strength = 1.0f;
    float shimmer_speed    = 1.0f;

    // Finishing touches.
    bool  vignette = true;
    float vignette_strength = 0.6f;
    bool  grain = true;
    float grain_strength = 0.04f;
    bool  aberration = false;
    float aberration_strength = 1.0f;

    // Colours that mean "outside the body" (wall and the area around the world).
    // Set by MainWindow from the current wall/background colours; used for the rim glow.
    QColor outside_a{0, 0, 0};
    QColor outside_b{0, 0, 0};
};

#endif //LIFEENGINEEXTENDED_EFFECTSSETTINGS_H
