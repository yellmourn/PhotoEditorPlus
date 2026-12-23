#pragma once

#include "Versions.h"

#include <QDialog>

class MaskCanvas;
class QCheckBox;
class QComboBox;
class QLabel;
class QListWidget;
class QPushButton;

// File > Version History: every earlier save of a file with a preview; go back to one, open it beside the current
// file, give it a name, keep it for good or delete it.
class VersionsDialog : public QDialog
{
    Q_OBJECT
public:
    // `path` = the file shown first; `current` = how it looks now (null = not open).
    VersionsDialog(const QString& path, const QImage& current, QWidget* parent = nullptr);

    enum Choice { Nothing, GoBack, OpenCopy };
    Choice choice() const { return m_choice; }
    QString path() const { return m_path; }
    Versions::Version version() const;

private:
    void showFile(const QString& path);
    void refill();
    void showVersion();
    void showUse();
    void clean(const QPoint& at);
    void finish(Choice c);

    QString m_path, m_first;
    QImage m_current;
    std::vector<Versions::Version> m_versions;
    Choice m_choice = Nothing;
    QComboBox* m_files;
    QListWidget* m_list;
    MaskCanvas* m_canvas;
    QLabel *m_info, *m_use;
    QPushButton *m_back, *m_copy, *m_name, *m_delete, *m_compare;
    QCheckBox* m_keep;
};
