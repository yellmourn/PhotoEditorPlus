#pragma once

#include "LayerStyle.h"

#include <QDialog>

#include <functional>
#include <memory>
#include <vector>

class Document;
class QFormLayout;
class QListWidget;
class QStackedWidget;
class QTimer;

// Layer > Layer Style: blending options and effects, previewed live on the canvas.
class LayerStyleDialog : public QDialog
{
    Q_OBJECT
public:
    // page: 0 Blending Options, then the effects in list order.
    LayerStyleDialog(Document* doc, int page, QWidget* parent);
    static QStringList pageNames();

protected:
    void done(int result) override;

private:
    QFormLayout* addPage(const QString& name, bool* toggle);
    void intRow(QFormLayout* f, const QString& label, int* v, int min, int max, const QString& suffix = {});
    void doubleRow(QFormLayout* f, const QString& label, double* v, double min, double max, const QString& suffix = {});
    void blendRow(QFormLayout* f, BlendMode* v);
    void colorRow(QFormLayout* f, const QString& label, QColor* v);
    void checkRow(QFormLayout* f, const QString& label, bool* v);
    void comboRow(QFormLayout* f, const QString& label, int* v, const QStringList& items);
    void gradientRows(QFormLayout* f, FillData* fill);
    void patternRows(QFormLayout* f, FillData* fill);
    void changed();
    void preview();
    void reload();

    Document* m_doc;
    quint64 m_layerId;
    LayerStyle m_style;
    std::shared_ptr<const LayerStyle> m_original;
    int m_opacity, m_fill, m_origOpacity, m_origFill;
    BlendMode m_blend, m_origBlend;
    QListWidget* m_list;
    QStackedWidget* m_pages;
    QTimer* m_timer;
    std::vector<std::function<void()>> m_loaders;
    std::vector<bool*> m_toggles;
    bool m_loading = false;
};
