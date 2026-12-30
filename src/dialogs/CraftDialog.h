#pragma once

#include "CraftPattern.h"
#include "dialogs/PreviewDialog.h"

#include <memory>
#include <mutex>

// File > Automate > Craft Pattern.
class CraftDialog : public PreviewDialog
{
    Q_OBJECT
public:
    // `folder`: where Save as PDF starts.
    CraftDialog(const QImage& picture, const QString& title, const QString& folder, QWidget* parent = nullptr);
    Craft::PatternPtr pattern(bool quick = false) const; // with the settings as they are now; quick = the one on screen
    bool wantsPrint() const { return m_print; }
    QString kindName() const;
    void showPage(int page);
    bool savePdf(const QString& path);

private:
    // What was worked out last, shared with the thread that does it.
    struct Last {
        std::mutex lock;
        QJsonObject settings;
        Craft::PatternPtr pattern;
    };
    static QJsonObject recipe(const QJsonObject& values, const QString& title);
    static Craft::PatternPtr patternFor(const std::shared_ptr<Last>& last, const QImage& picture, const QJsonObject& recipe);
    void showSections();
    void describe();
    QImage m_picture;
    QString m_title, m_folder;
    std::shared_ptr<Last> m_last = std::make_shared<Last>();
    QWidget *m_paint, *m_color, *m_stitch, *m_view, *m_pager;
    QLabel *m_pageLabel, *m_state;
    bool m_print = false;
};
