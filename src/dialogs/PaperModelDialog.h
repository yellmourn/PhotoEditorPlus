#pragma once

#include "PaperModel.h"
#include "dialogs/PreviewDialog.h"

#include <memory>
#include <mutex>

class PaperChecks;

// 3D > Paper Model: the model in flat parts to print, cut out and glue.
class PaperModelDialog : public PreviewDialog
{
    Q_OBJECT
public:
    // `folder`: where the file windows start.
    PaperModelDialog(const PaperModel::SourcePtr& model, const QString& title, const QString& folder, QWidget* parent = nullptr);
    PaperModel::PlanPtr plan() const; // as it is on screen
    bool wantsPrint() const { return m_print; }
    void showPage(int page);
    bool savePdf(const QString& path);
    QStringList saveCuts(const QString& path, QString* why); // one file for each page; what was written
    // Cuts or joins the parts at this place of the page that is shown (in mm).
    void change(const QPointF& at);
    bool changedByHand() const { return !m_hand.isEmpty(); }

private:
    friend class PaperChecks; // tests/PaperChecks.cpp
    struct Last { // what was worked out last, shared with the thread that does it
        std::mutex lock;
        QJsonObject settings;
        PaperModel::PlanPtr plan;
    };
    QJsonObject recipe(const QJsonObject& values) const;
    void describe();
    QPointF onPaper(const QPointF& at) const;
    bool pagesShown() const { return num("show") == 0; }
    PaperModel::SourcePtr m_model;
    QString m_title, m_folder;
    std::shared_ptr<Last> m_last = std::make_shared<Last>();
    QJsonObject m_hand; // joins and cuts made by hand
    std::vector<QJsonObject> m_before; // for Undo
    QWidget *m_pager, *m_tab, *m_handRow;
    QLabel *m_pageLabel, *m_state, *m_hint;
    double m_yaw = 28, m_pitch = 16;
    QPointF m_pressed, m_moved;
    bool m_drag = false, m_print = false;
    int m_edge = -1; // under the pointer
    bool m_tried = false; // the last change was a click on an edge
    int m_refused = 0;
    QString m_notice;
};
