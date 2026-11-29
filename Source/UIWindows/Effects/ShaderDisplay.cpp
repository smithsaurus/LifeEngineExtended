#include "ShaderDisplay.h"

#include <cmath>

#include <QSurfaceFormat>

#ifndef GL_BGRA
#define GL_BGRA 0x80E1
#endif
#ifndef GL_RGBA16F
#define GL_RGBA16F 0x881A
#endif

namespace {

// One big triangle covering the screen; uv runs 0..1 over the visible part.
const char * VERTEX_SHADER = R"(
#version 330 core
out vec2 uv;
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    uv = p;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

// Trails: keep the brighter of the new frame and the fading previous result.
const char * TRAILS_SHADER = R"(
#version 330 core
in vec2 uv;
out vec4 out_color;
uniform sampler2D frame;
uniform sampler2D previous;
uniform float decay;      // 0 = no trails
void main() {
    vec3 f = texture(frame, vec2(uv.x, 1.0 - uv.y)).rgb;   // QImage rows are top-down
    vec3 p = texture(previous, uv).rgb * decay;
    out_color = vec4(max(f, p), 1.0);
}
)";

// Bloom bright pass: keeps only bright parts, with a soft knee. 4 taps = smooth downsample.
const char * BRIGHT_SHADER = R"(
#version 330 core
in vec2 uv;
out vec4 out_color;
uniform sampler2D source;
uniform vec2 texel;       // 1 / source size
uniform float threshold;
void main() {
    vec3 c = 0.25 * (texture(source, uv + texel * vec2(-0.5, -0.5)).rgb +
                     texture(source, uv + texel * vec2( 0.5, -0.5)).rgb +
                     texture(source, uv + texel * vec2(-0.5,  0.5)).rgb +
                     texture(source, uv + texel * vec2( 0.5,  0.5)).rgb);
    float brightness = max(c.r, max(c.g, c.b));
    float w = smoothstep(threshold, threshold + 0.25, brightness);
    out_color = vec4(c * w, 1.0);
}
)";

// Separable Gaussian blur (9 taps folded into 5 using linear filtering).
const char * BLUR_SHADER = R"(
#version 330 core
in vec2 uv;
out vec4 out_color;
uniform sampler2D source;
uniform vec2 step_dir;    // texel size * direction * radius
void main() {
    vec3 c = texture(source, uv).rgb * 0.2270270270;
    c += texture(source, uv + step_dir * 1.3846153846).rgb * 0.3162162162;
    c += texture(source, uv - step_dir * 1.3846153846).rgb * 0.3162162162;
    c += texture(source, uv + step_dir * 3.2307692308).rgb * 0.0702702703;
    c += texture(source, uv - step_dir * 3.2307692308).rgb * 0.0702702703;
    out_color = vec4(c, 1.0);
}
)";

const char * COPY_SHADER = R"(
#version 330 core
in vec2 uv;
out vec4 out_color;
uniform sampler2D source;
void main() { out_color = vec4(texture(source, uv).rgb, 1.0); }
)";

const char * COMPOSITE_SHADER = R"(
#version 330 core
in vec2 uv;
out vec4 out_color;

uniform sampler2D scene;
uniform sampler2D frame;
uniform sampler2D bloom0;
uniform sampler2D bloom1;
uniform sampler2D bloom2;

uniform vec2  frame_size;
uniform float time;

uniform float bloom_strength;

uniform float rim_strength;
uniform float rim_thickness;
uniform vec3  rim_color;
uniform float rim_pulse;
uniform vec3  outside_a;
uniform vec3  outside_b;

uniform float shimmer_strength;
uniform float shimmer_speed;
uniform float aberration;
uniform float vignette;
uniform float grain;

// 1 where the current frame shows the body/world, 0 for wall or the area around the world.
float body_mask(vec2 p) {
    vec3 c = texture(frame, vec2(p.x, 1.0 - p.y)).rgb;
    float da = distance(c, outside_a);
    float db = distance(c, outside_b);
    return step(0.02, min(da, db));
}

float hash(vec2 p) {
    return fract(sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453);
}

void main() {
    vec2 p = uv;

    // Underwater shimmer: slow, layered sine ripples.
    if (shimmer_strength > 0.0) {
        float t = time * shimmer_speed;
        p += shimmer_strength * 0.0025 * vec2(
            sin(uv.y * 23.0 + t * 1.7) + 0.6 * sin(uv.y * 7.0 - t * 0.9),
            cos(uv.x * 19.0 + t * 1.3) + 0.6 * cos(uv.x * 8.0 + t * 0.7));
    }

    // Chromatic aberration: red and blue shifted apart towards the edges.
    vec3 col;
    if (aberration > 0.0) {
        vec2 shift = (p - 0.5) * aberration * 0.006;
        col.r = texture(scene, p + shift).r;
        col.g = texture(scene, p).g;
        col.b = texture(scene, p - shift).b;
    } else {
        col = texture(scene, p).rgb;
    }

    // Bloom: three blur sizes added together for a soft, wide glow.
    if (bloom_strength > 0.0) {
        vec3 b = texture(bloom0, p).rgb * 1.0 + texture(bloom1, p).rgb * 0.9 + texture(bloom2, p).rgb * 0.8;
        col += b * bloom_strength;
    }

    // Rim glow: a halo just outside the body's edge (and a faint line just inside).
    if (rim_strength > 0.0) {
        float center = body_mask(p);
        float sum = 0.0;
        const int DIRS = 12;
        for (int i = 0; i < DIRS; i++) {
            float a = 6.2831853 * float(i) / float(DIRS);
            vec2 dir = vec2(cos(a), sin(a)) / frame_size;
            sum += body_mask(p + dir * rim_thickness * 0.35);
            sum += body_mask(p + dir * rim_thickness * 0.7);
            sum += body_mask(p + dir * rim_thickness);
        }
        float around = sum / float(DIRS * 3);
        float halo = around * (1.0 - center) + (1.0 - around) * center * 0.35;
        float pulse = mix(1.0, 0.7 + 0.3 * sin(time * 2.2), rim_pulse);
        col += rim_color * halo * rim_strength * pulse;
    }

    // Vignette: darken towards the corners.
    if (vignette > 0.0) {
        float d = length(uv - 0.5) * 1.414;
        col *= mix(1.0, smoothstep(1.05, 0.35, d), vignette);
    }

    // Film grain.
    if (grain > 0.0) {
        col += (hash(uv * frame_size + fract(time) * 917.0) - 0.5) * grain;
    }

    out_color = vec4(col, 1.0);
}
)";

}

ShaderDisplay::ShaderDisplay(const EffectsSettings & settings, QWidget * parent):
        QOpenGLWidget(parent), settings(settings) {
    QSurfaceFormat format;
    format.setVersion(3, 3);
    format.setProfile(QSurfaceFormat::CoreProfile);
    setFormat(format);

    // Purely a display layer: clicks and keys go to the simulation view underneath.
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setFocusPolicy(Qt::NoFocus);

    // Keep animating (trails fading, shimmer, grain) even when the simulation is paused.
    connect(&animation_timer, &QTimer::timeout, this, [this] { update(); });
    animation_timer.start(16);
    clock.start();
}

ShaderDisplay::~ShaderDisplay() {
    makeCurrent();
    scene = {};
    bloom_a = {};
    bloom_b = {};
    if (frame_texture) { glDeleteTextures(1, &frame_texture); }
    vao.destroy();
    doneCurrent();
}

void ShaderDisplay::set_frame(const QImage & image) {
    frame = image;
    frame_changed = true;
    update();
}

bool ShaderDisplay::build_program(QOpenGLShaderProgram & program, const char * fragment_source) {
    if (!program.addShaderFromSourceCode(QOpenGLShader::Vertex, VERTEX_SHADER) ||
        !program.addShaderFromSourceCode(QOpenGLShader::Fragment, fragment_source) ||
        !program.link()) {
        emit failed(program.log());
        return false;
    }
    return true;
}

void ShaderDisplay::initializeGL() {
    initializeOpenGLFunctions();

    auto version = context()->format().version();
    if (version < qMakePair(3, 3)) {
        emit failed(QString("OpenGL 3.3 is needed, but only %1.%2 is available.").arg(version.first).arg(version.second));
        return;
    }

    vao.create();
    ready = build_program(trails_program, TRAILS_SHADER) &&
            build_program(bright_program, BRIGHT_SHADER) &&
            build_program(blur_program, BLUR_SHADER) &&
            build_program(copy_program, COPY_SHADER) &&
            build_program(composite_program, COMPOSITE_SHADER);
}

ShaderDisplay::FBO ShaderDisplay::make_fbo(QSize size) {
    QOpenGLFramebufferObjectFormat format;
    format.setInternalTextureFormat(GL_RGBA16F);   // float, so trails fade smoothly to black
    auto fbo = std::make_unique<QOpenGLFramebufferObject>(size.expandedTo(QSize(1, 1)), format);

    glBindTexture(GL_TEXTURE_2D, fbo->texture());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    fbo->bind();
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    return fbo;
}

void ShaderDisplay::ensure_buffers(QSize size) {
    if (size == buffers_size) { return; }
    buffers_size = size;

    for (auto & s: scene) { s = make_fbo(size); }
    for (int i = 0; i < 3; i++) {
        QSize level_size(size.width() >> (i + 1), size.height() >> (i + 1));
        bloom_a[i] = make_fbo(level_size);
        bloom_b[i] = make_fbo(level_size);
    }
}

void ShaderDisplay::bind_texture(int unit, GLuint texture) {
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, texture);
}

void ShaderDisplay::draw_into(QOpenGLFramebufferObject * target) {
    if (target) {
        target->bind();
        glViewport(0, 0, target->width(), target->height());
    } else {
        glBindFramebuffer(GL_FRAMEBUFFER, defaultFramebufferObject());
        const qreal dpr = devicePixelRatio();
        glViewport(0, 0, int(width() * dpr), int(height() * dpr));
    }
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

void ShaderDisplay::paintGL() {
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    if (!ready || frame.isNull()) { return; }

    const qint64 now_ms = clock.elapsed();
    const float dt = std::max(0.001f, float(now_ms - last_paint_ms) / 1000.f);
    last_paint_ms = now_ms;
    const float time = float(now_ms) / 1000.f;

    // Upload the newest frame. Format_RGB32 is stored as B,G,R,A bytes.
    if (frame_changed) {
        if (!frame_texture) {
            glGenTextures(1, &frame_texture);
            glBindTexture(GL_TEXTURE_2D, frame_texture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        glBindTexture(GL_TEXTURE_2D, frame_texture);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, frame.bytesPerLine() / 4);
        if (frame.size() != frame_texture_size) {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, frame.width(), frame.height(), 0, GL_BGRA, GL_UNSIGNED_BYTE, frame.constBits());
            frame_texture_size = frame.size();
        } else {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, frame.width(), frame.height(), GL_BGRA, GL_UNSIGNED_BYTE, frame.constBits());
        }
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        frame_changed = false;
    }

    ensure_buffers(frame_texture_size);
    vao.bind();

    // 1. Trails: blend the new frame with the fading previous result.
    float decay = 0;
    if (settings.trails && settings.trail_seconds > 0.001f) {
        decay = std::pow(0.5f, dt / settings.trail_seconds);   // frame-rate independent
    }
    auto & previous = scene[scene_index];
    scene_index = 1 - scene_index;
    auto & current = scene[scene_index];

    trails_program.bind();
    bind_texture(0, frame_texture);
    bind_texture(1, previous->texture());
    trails_program.setUniformValue("frame", 0);
    trails_program.setUniformValue("previous", 1);
    trails_program.setUniformValue("decay", decay);
    draw_into(current.get());

    // 2. Bloom: bright pass at 1/2 size, then blur at 1/2, 1/4 and 1/8 size.
    const bool bloom = settings.bloom && settings.bloom_strength > 0;
    if (bloom) {
        bright_program.bind();
        bind_texture(0, current->texture());
        bright_program.setUniformValue("source", 0);
        bright_program.setUniformValue("texel", QVector2D(1.f / current->width(), 1.f / current->height()));
        bright_program.setUniformValue("threshold", settings.bloom_threshold);
        draw_into(bloom_a[0].get());

        for (int level = 0; level < 3; level++) {
            if (level > 0) {
                copy_program.bind();
                bind_texture(0, bloom_a[level - 1]->texture());
                copy_program.setUniformValue("source", 0);
                draw_into(bloom_a[level].get());
            }
            const QSize s = bloom_a[level]->size();
            const float r = settings.bloom_radius;
            blur_program.bind();
            blur_program.setUniformValue("source", 0);

            bind_texture(0, bloom_a[level]->texture());
            blur_program.setUniformValue("step_dir", QVector2D(r / s.width(), 0));
            draw_into(bloom_b[level].get());

            bind_texture(0, bloom_b[level]->texture());
            blur_program.setUniformValue("step_dir", QVector2D(0, r / s.height()));
            draw_into(bloom_a[level].get());
        }
    }

    // 3. Composite to the screen.
    auto & p = composite_program;
    p.bind();
    bind_texture(0, current->texture());
    bind_texture(1, frame_texture);
    bind_texture(2, bloom_a[0]->texture());
    bind_texture(3, bloom_a[1]->texture());
    bind_texture(4, bloom_a[2]->texture());
    p.setUniformValue("scene", 0);
    p.setUniformValue("frame", 1);
    p.setUniformValue("bloom0", 2);
    p.setUniformValue("bloom1", 3);
    p.setUniformValue("bloom2", 4);

    p.setUniformValue("frame_size", QVector2D(frame_texture_size.width(), frame_texture_size.height()));
    p.setUniformValue("time", time);

    p.setUniformValue("bloom_strength", bloom ? settings.bloom_strength : 0.f);

    p.setUniformValue("rim_strength", settings.rim ? settings.rim_strength : 0.f);
    p.setUniformValue("rim_thickness", settings.rim_thickness);
    p.setUniformValue("rim_color", QVector3D(settings.rim_color.redF(), settings.rim_color.greenF(), settings.rim_color.blueF()));
    p.setUniformValue("rim_pulse", settings.rim_pulse ? 1.f : 0.f);
    p.setUniformValue("outside_a", QVector3D(settings.outside_a.redF(), settings.outside_a.greenF(), settings.outside_a.blueF()));
    p.setUniformValue("outside_b", QVector3D(settings.outside_b.redF(), settings.outside_b.greenF(), settings.outside_b.blueF()));

    p.setUniformValue("shimmer_strength", settings.shimmer ? settings.shimmer_strength : 0.f);
    p.setUniformValue("shimmer_speed", settings.shimmer_speed);
    p.setUniformValue("aberration", settings.aberration ? settings.aberration_strength : 0.f);
    p.setUniformValue("vignette", settings.vignette ? settings.vignette_strength : 0.f);
    p.setUniformValue("grain", settings.grain ? settings.grain_strength : 0.f);
    draw_into(nullptr);

    vao.release();
    glActiveTexture(GL_TEXTURE0);
}
