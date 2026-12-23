#pragma once

#include "Adjustments.h"

#include <QImage>
#include <QJsonObject>
#include <QWidget>

#include <functional>
#include <vector>

class QGridLayout;
class QComboBox;
class QVBoxLayout;
class CurveWidget;
class HistogramWidget;

// Settings for one kind of adjustment. Used by the Properties panel (adjustment
// layers) and by the Image > Adjustments dialogs.
class AdjustmentEditor : public QWidget
{
    Q_OBJECT
public:
    AdjustmentEditor(AdjKind kind, const QJsonObject& params, const QImage& histogramSource, QWidget* parent = nullptr);
    AdjKind kind() const { return m_kind; }
    const QJsonObject& params() const { return m_params; }
    AdjustmentData data() const { return {m_kind, m_params}; }
    void setParams(const QJsonObject& p);

signals:
    void changed();    // every change (for live preview)
    void committed();  // the user let go of a slider / finished typing

private:
    void build();
    void reload();
    void set(const QString& key, int index, double value);
    double get(const QString& key, int index, double def = 0) const;
    void emitChanged();
    // controls
    void slider(const QString& label, const QString& key, int index, double min, double max, int decimals = 0,
                const QString& keyFn = {});
    // A small number box for one value, for values that are dragged elsewhere (Levels).
    QWidget* number(const QString& key, int index, double min, double max, int decimals, const QString& tip);
    void gradientBar();
    void check(const QString& label, const QString& key);
    void color(const QString& label, const QString& key);
    void hueSlider(const QString& label, int index, double min, double max);
    const Adjustments::Processor* hueProcessor(); // the current Hue/Saturation settings, for the colour bars
    void channelCombo(const QStringList& names, const QStringList& keys);

    AdjKind m_kind;
    QJsonObject m_params;
    QImage m_histSource;
    QGridLayout* m_grid = nullptr;
    QVBoxLayout* m_top = nullptr;
    int m_row = 0;
    QString m_channelKey;        // current channel/range key for levels, curves, mixer, selective colour
    QStringList m_channelKeys;
    std::vector<std::function<void()>> m_loaders;
    CurveWidget* m_curve = nullptr;
    std::vector<QPointF> m_curvePoints;
    HistogramWidget* m_hist = nullptr;
    std::shared_ptr<const Adjustments::Processor> m_hueProc;
    QString m_shownRange;
    bool m_loading = false;
};
