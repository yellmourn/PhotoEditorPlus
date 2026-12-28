// "AI model:" in the windows of the generative tools: which of the installed image models does the work.
#pragma once

#include <QComboBox>

namespace AiCatalog {
struct Model;
}

class AiModelBox : public QComboBox
{
    Q_OBJECT
public:
    AiModelBox(const QString& task, QWidget* parent);
    const AiCatalog::Model* model() const; // null when none is installed
    void remember() const;                 // the task uses this one from now on, also in other windows

private:
    QString m_task;
};
