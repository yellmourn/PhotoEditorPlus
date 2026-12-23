// Presets from other programs: File > Import > Presets from Photoshop, and preset files opened like pictures.
#include "MainWindow.h"

#include "OptionsBar.h"
#include "PsPresets.h"
#include "dialogs/ImportPresetsDialog.h"
#include "panels/BrushPanels.h"
#include "panels/LibraryPanels.h"

void MainWindow::importPresets(const QStringList& files, int only)
{
    if (!(files.isEmpty() ? ImportPresetsDialog::run(this, {}, only) : ImportPresetsDialog::importFiles(this, files)))
        return;
    for (PresetGridPanel* p : {m_gradientsPanel, m_patternsPanel, m_stylesPanel})
        if (p)
            p->reload();
    refreshShapeLists();
    m_brushSettings->refresh();
    m_optionsBar->refresh();
}
