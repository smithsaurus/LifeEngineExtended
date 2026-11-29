// GPU post-processing layer for the fullscreen display.
//
// Takes each finished simulation frame (a QImage) and draws it with effects:
// trails -> bloom -> composite (rim glow, shimmer, chromatic aberration, vignette, grain).
// It sits on top of the simulation view and lets mouse events pass through to it.

#ifndef LIFEENGINEEXTENDED_SHADERDISPLAY_H
#define LIFEENGINEEXTENDED_SHADERDISPLAY_H

#include <memory>
#include <array>

#include <QElapsedTimer>
#include <QImage>
#include <QOpenGLExtraFunctions>
#include <QOpenGLFramebufferObject>
#include <QOpenGLShaderProgram>
#include <QOpenGLVertexArrayObject>
#include <QOpenGLWidget>
#include <QTimer>

#include "EffectsSettings.h"

class ShaderDisplay: public QOpenGLWidget, protected QOpenGLExtraFunctions {
    Q_OBJECT
public:
    ShaderDisplay(const EffectsSettings & settings, QWidget * parent = nullptr);
    ~ShaderDisplay() override;

    // Newest simulation frame (Format_RGB32). Cheap: QImage is implicitly shared.
    void set_frame(const QImage & image);

signals:
    // Shaders couldn't be set up (e.g. OpenGL 3.3 not available).
    void failed(const QString & reason);

protected:
    void initializeGL() override;
    void paintGL() override;

private:
    using FBO = std::unique_ptr<QOpenGLFramebufferObject>;

    const EffectsSettings & settings;

    QImage frame;
    bool frame_changed = false;
    QSize frame_texture_size;
    GLuint frame_texture = 0;

    QOpenGLVertexArrayObject vao;
    QOpenGLShaderProgram trails_program;
    QOpenGLShaderProgram bright_program;
    QOpenGLShaderProgram blur_program;
    QOpenGLShaderProgram copy_program;
    QOpenGLShaderProgram composite_program;
    bool ready = false;

    QSize buffers_size;
    std::array<FBO, 2> scene;        // trails ping-pong
    int scene_index = 0;
    std::array<FBO, 3> bloom_a;      // 1/2, 1/4, 1/8 resolution
    std::array<FBO, 3> bloom_b;      // blur scratch buffers

    QElapsedTimer clock;
    qint64 last_paint_ms = 0;
    QTimer animation_timer;

    bool build_program(QOpenGLShaderProgram & program, const char * fragment_source);
    void ensure_buffers(QSize size);
    FBO make_fbo(QSize size);
    void bind_texture(int unit, GLuint texture);
    void draw_into(QOpenGLFramebufferObject * target);
};

#endif //LIFEENGINEEXTENDED_SHADERDISPLAY_H
