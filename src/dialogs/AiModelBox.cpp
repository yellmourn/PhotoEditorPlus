#include "AiModelBox.h"

#include "ai/AiCatalog.h"
#include "ai/AiClient.h"

AiModelBox::AiModelBox(const QString& task, QWidget* parent) : QComboBox(parent), m_task(task)
{
    setObjectName("aiModel");
    const AiCatalog::Model* chosen = AiClient::chosenModel(task);
    for (const AiCatalog::Model* m : AiClient::modelChoices(task)) {
        addItem(AiCatalog::modelName(*m), m->id);
        setItemData(count() - 1, m->spec.value("hint").toString(), Qt::ToolTipRole);
        if (m == chosen)
            setCurrentIndex(count() - 1);
    }
    auto tip = [this] {
        const QString hint = currentData(Qt::ToolTipRole).toString();
        setToolTip((hint.isEmpty() ? QString() : hint + "\n") + "Models are added and removed in Edit > Preferences > Local Models.");
    };
    connect(this, &QComboBox::currentIndexChanged, this, tip);
    tip();
}

const AiCatalog::Model* AiModelBox::model() const
{
    return AiCatalog::findModel(currentData().toString());
}

void AiModelBox::remember() const
{
    AiClient::chooseModel(m_task, currentData().toString());
}
