// Small settings window for the fullscreen display effects (shaders).
// Changes apply immediately to the shared EffectsSettings.

#ifndef LIFEENGINEEXTENDED_EFFECTSWINDOW_H
#define LIFEENGINEEXTENDED_EFFECTSWINDOW_H

#include <QWidget>

#include "EffectsSettings.h"

class QFormLayout;
class QCheckBox;

class EffectsWindow: public QWidget {
public:
    explicit EffectsWindow(EffectsSettings & settings, QWidget * parent = nullptr);

private:
    EffectsSettings & settings;

    QFormLayout * add_group(const QString & title, bool & enabled, const QString & tooltip);
    void add_number(QFormLayout * form, const QString & label, float & value,
                    double min, double max, double step, int decimals, const QString & tooltip);
};

#endif //LIFEENGINEEXTENDED_EFFECTSWINDOW_H
