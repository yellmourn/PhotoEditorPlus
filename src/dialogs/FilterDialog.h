#pragma once

#include "Filters.h"

#include <QDialog>
#include <QJsonObject>

#include <functional>
#include <vector>

class QCheckBox;
class QTimer;

// The settings rows (slider + number, choice, check box, randomize) of one filter.
class FilterParamPanel : public QWidget
{
    Q_OBJECT
public:
    FilterParamPanel(const Filters::Def& def, const QJsonObject& start, QWidget* parent);
    QJsonObject params() const { return m_params; }
    void reset();

signals:
    void changed(); // immediately, on every change

private:
    class QGridLayout* m_kernelGrid = nullptr;
    void set(const QString& key, const QJsonValue& v);
    void buildRow(class QGridLayout* grid, int row, const Filters::Param& p);

    const Filters::Def& m_def;
    QJsonObject m_params;
    std::vector<std::function<void()>> m_resetters;
};

// Settings window for one filter, built from the filter's parameter list. The canvas shows a
// live preview (the caller listens to changed()); OK keeps the result, Cancel puts things back.
class FilterDialog : public QDialog
{
    Q_OBJECT
public:
    FilterDialog(const Filters::Def& def, const QJsonObject& start, QWidget* parent);
    QJsonObject params() const { return m_panel->params(); }
    bool previewOn() const;
    // For previews that are worked out in the background.
    void setBusy(bool on);
    void setProblem(const QString& text); // "" = none

signals:
    void changed(); // debounced

private:
    FilterParamPanel* m_panel;
    QTimer* m_timer;
    QCheckBox* m_preview;
    class QLabel* m_state;
};
