#include "EffectsWindow.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

EffectsWindow::EffectsWindow(EffectsSettings & settings, QWidget * parent):
        QWidget(parent, Qt::Window), settings(settings) {
    setObjectName("effects_window");
    setWindowTitle("Display effects");
    auto * layout = new QVBoxLayout(this);
    layout->addWidget(new QLabel("Shown in the fullscreen display while \"Shaders\" is on (G toggles it there)."));

    auto * bloom = add_group("Bloom", settings.bloom, "Bright cells spill soft light into the darkness around them.");
    add_number(bloom, "Strength", settings.bloom_strength, 0, 5, 0.1, 2, "How strong the glow is.");
    add_number(bloom, "Radius", settings.bloom_radius, 0.2, 4, 0.1, 2, "How far the glow spreads.");
    add_number(bloom, "Threshold", settings.bloom_threshold, 0, 1, 0.05, 2,
               "How bright a cell must be to glow. Lower = more things glow.");

    auto * trails = add_group("Trails", settings.trails, "Moving things leave fading light trails.");
    add_number(trails, "Length (s)", settings.trail_seconds, 0.02, 3, 0.05, 2,
               "Time for a trail to fade to half brightness.");

    auto * rim = add_group("Body rim glow", settings.rim, "A glowing line around the edge of the person's outline.");
    add_number(rim, "Strength", settings.rim_strength, 0, 4, 0.1, 2, "How bright the rim is.");
    add_number(rim, "Thickness (px)", settings.rim_thickness, 1, 40, 1, 0, "How wide the halo is.");
    auto * color_button = new QPushButton;
    auto show_color = [color_button, &settings] {
        color_button->setText(settings.rim_color.name());
        color_button->setStyleSheet(QString("background-color: %1; color: %2;")
                                    .arg(settings.rim_color.name(), settings.rim_color.lightness() > 128 ? "black" : "white"));
    };
    show_color();
    connect(color_button, &QPushButton::clicked, this, [this, &settings, show_color] {
        QColor c = QColorDialog::getColor(settings.rim_color, this, "Rim glow colour");
        if (c.isValid()) { settings.rim_color = c; show_color(); }
    });
    rim->addRow("Colour", color_button);
    auto * pulse = new QCheckBox;
    pulse->setChecked(settings.rim_pulse);
    connect(pulse, &QCheckBox::toggled, this, [&settings](bool s) { settings.rim_pulse = s; });
    rim->addRow("Pulse", pulse);

    auto * shimmer = add_group("Underwater shimmer", settings.shimmer, "A gentle moving ripple, like looking through water.");
    add_number(shimmer, "Strength", settings.shimmer_strength, 0, 5, 0.1, 2, "How much the image bends.");
    add_number(shimmer, "Speed", settings.shimmer_speed, 0, 5, 0.1, 2, "How fast the ripples move.");

    auto * vignette = add_group("Vignette", settings.vignette, "Darkens the corners to draw the eye inward.");
    add_number(vignette, "Strength", settings.vignette_strength, 0, 1, 0.05, 2, "How dark the corners get.");

    auto * grain = add_group("Film grain", settings.grain, "Subtle noise; makes flat black feel less digital.");
    add_number(grain, "Strength", settings.grain_strength, 0, 0.3, 0.01, 2, "How visible the grain is.");

    auto * aberration = add_group("Chromatic aberration", settings.aberration, "Slight colour fringing towards the edges.");
    add_number(aberration, "Strength", settings.aberration_strength, 0, 5, 0.1, 2, "How far the colours separate.");

    layout->addStretch();
}

QFormLayout * EffectsWindow::add_group(const QString & title, bool & enabled, const QString & tooltip) {
    auto * box = new QGroupBox(title);
    box->setCheckable(true);
    box->setChecked(enabled);
    box->setToolTip(tooltip);
    connect(box, &QGroupBox::toggled, this, [&enabled](bool s) { enabled = s; });
    layout()->addWidget(box);
    return new QFormLayout(box);
}

void EffectsWindow::add_number(QFormLayout * form, const QString & label, float & value,
                               double min, double max, double step, int decimals, const QString & tooltip) {
    auto * box = new QDoubleSpinBox;
    box->setRange(min, max);
    box->setSingleStep(step);
    box->setDecimals(decimals);
    box->setValue(value);
    box->setToolTip(tooltip);
    connect(box, &QDoubleSpinBox::valueChanged, this, [&value](double v) { value = float(v); });
    form->addRow(label, box);
}
