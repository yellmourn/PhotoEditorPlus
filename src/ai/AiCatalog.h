// Offline AI: the model catalog (models.json), installed packs, engines and the hardware profile.
// Qt Core only: the AI worker compiles this file too.
#pragma once

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

namespace AiCatalog {

struct PackFile {
    QString name;   // file name inside the pack folder
    QString url;    // where setup / Local Models downloads it from
    QString sha256; // lower-case hex
    qint64 size = 0;
    QStringList keep; // an archive (zip / nupkg): only these files (wildcards) are kept, without folders
};

struct Pack {
    QString id;          // "t0", "t1", "t2", "t3", "cuda"...
    int tier = 0;        // 0..3 (-1 = engine pack)
    QString name, description, license;
    int minVramMB = 0;   // dedicated VRAM the tier wants (0 = runs on the processor)
    int minRamMB = 0;
    QList<PackFile> files;
    QString target;      // empty = a model pack; "engine:cuda" = an ONNX Runtime engine folder
    QString os;          // empty = any; "windows" = Windows only
    bool bundled = false; // small, comes with the program: never downloaded or listed
    bool old = false;     // a better pack took its place: setup doesn't install it any more
    bool extra = false;   // offered by itself (one tool only, or another image model), not part of a tier
    QString choice;       // an image model people choose between ("Z-Image Turbo"); versions of one model share the name
    QStringList outdated; // files of an earlier version of this pack: deleted when it is installed
    QString terms;        // a license that has to be agreed to before the download: its text in :/licenses. Such a pack is only in Local Models, not in setup
    QString replaces;     // setup leaves this lower-tier pack out when this one is installed
    qint64 totalSize() const;
    bool isEngine() const { return target.startsWith("engine:"); }
    bool forThisOs() const;
};

struct Model {
    QString id, pack, task, label, license;
    int quality = 0;     // the best installed model for a task wins
    int vramMB = 0;
    QJsonObject spec;    // task-specific settings (files, input size, normalisation, outputs)
};

// Tasks the editor asks for.
inline const char* kSubject = "subject";       // mask of the main subject
inline const char* kMatting = "matting";       // fine alpha (hair) for a subject mask
inline const char* kObject = "object";         // mask of the object in a box / at points
inline const char* kInpaint = "inpaint";       // remove: fill the masked area
inline const char* kUpscale = "upscale";       // 2x/4x super resolution
inline const char* kDepth = "depth";           // depth map (relight)
inline const char* kScene = "scene";           // everything in the picture: people, cars, sky... (a map + names)
inline const char* kFind = "find";             // everything that fits a few words ("red car"): a mask of each
inline const char* kDenoise = "denoise";       // noise removal, same size
inline const char* kGenerate = "generate";     // generative fill / expand with a prompt

inline const char* kEdit = "edit";             // change a picture from a sentence
inline const char* kHarmonize = "harmonize";   // match a pasted thing's colour and light to the picture around it
inline const char* kColorize = "colorize";     // colour for black and white pictures
inline const char* kFaces = "faces";           // where the faces are
inline const char* kPlates = "plates";         // where license plates are
inline const char* kFace = "face";             // expression, gaze and head direction
inline const char* kRestoreFace = "restoreface"; // blurred or damaged faces made clear
inline const char* kJpeg = "jpeg";             // JPEG blocks and rings removed, same size
inline const char* kStyle = "style";           // the look of one picture on another
inline const char* kLayers = "layers";         // a flat picture as several layers with transparency
inline const char* kNames = "names";           // what a picture shows, in a word or two
inline const char* kSearch = "search";         // what photos and a few words mean, as numbers that can be compared
inline const char* kRead = "read";             // the lines of text in a picture: where they are and what they say
inline const char* kObject3d = "object3d";     // a flat object as a 3D model, seen from any side

const QList<Pack>& packs();
const QList<Model>& models();
const Pack* findPack(const QString& id);
const Model* findModel(const QString& id);
void reload(); // after installs or imports

// Folders. Packs are looked up in the user folder first, then beside the program.
QString userModelsDir();                 // <AppLocalData>/Models
QStringList packDirs(const QString& id); // existing pack folders
QString packDir(const QString& id);      // where a pack is (or will be) installed in the user folder
bool packInstalled(const QString& id);   // every file present (sizes match)
QString modelFile(const Model& m, const QString& key); // absolute path of spec["files"][key]
bool modelInstalled(const Model& m);
// Installed models for a task, the best first. Packs that were added by themselves count whatever the tier is.
QList<const Model*> installedModels(const QString& task, int maxTier = 3);
const Model* bestModel(const QString& task, int maxTier = 3);
// The same for a person to choose from: one version of each.
QList<const Model*> modelChoices(const QString& task, int maxTier = 3);
QString modelName(const Model& m); // as people know it

// The worker program and the engine folders (each holds onnxruntime + its helpers).
QString workerPath();
QStringList engineDirs(); // folders that may contain dml/, cuda/, cpu/
bool engineInstalled(const QString& engine); // "dml", "cuda", "cpu": complete, with every file its pack in the catalog names
bool engineIncomplete(const QString& engine); // some of its files are there, others missing: it can't start, a download completes it
bool archiveUnpacked(const QString& dir, const PackFile& f); // every file wanted from the archive is in `dir`
QString engineUserDir(const QString& engine); // <AppLocalData>/AI/<engine> (downloaded engines go there)
QString packTargetDir(const Pack& p);         // where install/import puts a pack's files
bool runtimeInstalled(); // worker + at least one engine
bool aiAvailable();      // runtime + at least one installed model (the small built-in ones don't count)
QStringList tierPacks(int tier); // what setup installs for a tier
QStringList imageModelPacks(int tier); // the image models setup offers with that tier, its own one first

// hardware_profile.json (written by setup's system check or "Re-detect Hardware").
QString hardwareProfilePath();
QJsonObject hardwareProfile();
bool writeHardwareProfile(const QJsonObject& o);
int recommendedTier(int dedicatedVramMB, int ramMB, bool hasDirectX12); // -1 = No Offline AI

// Verifies a downloaded/imported file. Returns an empty string when it matches.
QString checkFile(const QString& path, const PackFile& f);
QString sha256Of(const QString& path);

} // namespace AiCatalog
