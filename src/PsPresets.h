#pragma once

#include "Actions.h"
#include "BrushLibrary.h"
#include "GradientDef.h"
#include "PsdFormat.h"
#include "StyleLibrary.h"

#include <QString>
#include <QStringList>

#include <functional>
#include <utility>
#include <vector>

// Brings presets made for Photoshop into this program: brushes (.abr), patterns (.pat), layer styles (.asl),
// gradients (.grd), custom shapes (.csh), swatches (.aco) and actions (.atn), as files or straight from the
// settings of a Photoshop installed on this PC (its "... .psp" files hold the same data).
namespace PsPresets {

enum Kind { Brushes = 1, PatternTiles = 2, Styles = 4, Gradients = 8, CustomShapes = 16, Swatches = 32, ActionSets = 64, All = 127 };

// What kind of presets a file holds, by its contents or name; 0 = none we know.
int kindOf(const QString& file);
QString kindName(int kind); // "Brushes"
QString fileFilter();       // for file windows

// The settings of an installed Photoshop.
struct Installed {
    QString title;                              // "Photoshop 2023"
    std::vector<std::pair<int, QString>> files; // kind, path
};
std::vector<Installed> installed();
std::vector<Installed> installedIn(const QString& roamingFolder); // for checks

struct Loaded {
    std::vector<BrushPreset> brushes;
    std::vector<Psd::PatternTile> patterns;
    std::vector<StylePreset> styles;
    std::vector<std::pair<QString, GradientDef>> gradients;
    std::vector<ActionSet> actions;
    QStringList shapeFiles, swatchFiles;
    int unsupportedSteps = 0;
    QStringList problems; // "file: what went wrong"
};
using Progress = std::function<bool(double, const QString&)>; // 0..1 and what is happening; false = stop

// Reads the files; may run on any thread. Brush tips go to the user's brush folder right away.
Loaded read(const QStringList& files, const Progress& progress = {});
// Puts what was read into the program's libraries (main thread), leaving out what is there already.
// Returns what was added, in words.
QString add(const Loaded& l);

std::vector<BrushPreset> readBrushes(const QString& file, std::vector<Psd::PatternTile>* patterns, QString* why,
                                     const Progress& progress = {});
std::vector<Psd::PatternTile> readPatterns(const QByteArray& data, QString* why);
std::vector<StylePreset> readStyles(const QByteArray& data, std::vector<Psd::PatternTile>* patterns, QString* why);
std::vector<std::pair<QString, GradientDef>> readGradients(const QByteArray& data, QString* why);

// Photoshop's own presets carry translated names: "$$$/Presets/Brushes/Chalk=Chalk".
QString plainName(const QString& name);

} // namespace PsPresets
