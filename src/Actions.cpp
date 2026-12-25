#include "Actions.h"
#include "AtnImport.h"

#include "Adjustments.h"
#include "Channels.h"
#include "Document.h"
#include "ExtraFormats.h"
#include "Layer.h"
#include "formats/LayeredFiles.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSettings>

ActionManager& ActionManager::get()
{
    static ActionManager m;
    return m;
}

ActionManager::ActionManager()
{
    load();
    m_toolRecording = QSettings().value("actions/allowTools", false).toBool();
}

QJsonObject ActionManager::toJson(const ActionSet& s)
{
    QJsonArray acts;
    for (const ActionItem& a : s.actions) {
        QJsonArray steps;
        for (const ActionStep& st : a.steps)
            steps.append(QJsonObject{{"type", st.type}, {"id", st.id}, {"name", st.name}, {"params", st.params},
                                     {"enabled", st.enabled}, {"dialog", st.dialog}});
        acts.append(QJsonObject{{"name", a.name}, {"steps", steps}});
    }
    return QJsonObject{{"name", s.name}, {"actions", acts}, {"format", "PhotoEditorPlus actions 1"}};
}

ActionSet ActionManager::fromJson(const QJsonObject& o)
{
    ActionSet s;
    s.name = o.value("name").toString("Set");
    for (const QJsonValue& av : o.value("actions").toArray()) {
        const QJsonObject ao = av.toObject();
        ActionItem a;
        a.name = ao.value("name").toString("Action");
        for (const QJsonValue& sv : ao.value("steps").toArray()) {
            const QJsonObject so = sv.toObject();
            ActionStep st;
            st.type = so.value("type").toString();
            st.id = so.value("id").toString();
            st.name = so.value("name").toString(st.id);
            st.params = so.value("params").toObject();
            st.enabled = so.value("enabled").toBool(true);
            st.dialog = so.value("dialog").toBool(false);
            a.steps.push_back(st);
        }
        s.actions.push_back(a);
    }
    return s;
}

void ActionManager::load()
{
    QSettings st;
    const QJsonArray arr = QJsonDocument::fromJson(st.value("actions/sets").toByteArray()).array();
    sets.clear();
    for (const QJsonValue& v : arr)
        sets.push_back(fromJson(v.toObject()));
    if (sets.empty())
        resetToDefaults();
}

void ActionManager::save() const
{
    QJsonArray arr;
    for (const ActionSet& s : sets)
        arr.append(toJson(s));
    QSettings st;
    st.setValue("actions/sets", QJsonDocument(arr).toJson(QJsonDocument::Compact));
}

void ActionManager::resetToDefaults()
{
    auto adj = [](AdjKind k, const QJsonObject& extra = {}) {
        QJsonObject p = Adjustments::defaults(k);
        for (auto it = extra.begin(); it != extra.end(); ++it)
            p[it.key()] = it.value();
        return ActionStep{"adjust", QString::number(int(k)), Adjustments::name(k), p, true, false};
    };
    auto flt = [](const QString& id, const QString& name, const QJsonObject& p) { return ActionStep{"filter", id, name, p, true, false}; };
    ActionSet s;
    s.name = "Default Actions";
    s.actions.push_back({"Sepia Toning", {adj(AdjKind::BlackWhite), adj(AdjKind::PhotoFilter, {{"color", "#a8702c"}, {"density", 55}})}});
    s.actions.push_back({"Old Photo", {adj(AdjKind::BlackWhite), adj(AdjKind::PhotoFilter, {{"color", "#a8702c"}, {"density", 45}}),
                                       flt("addNoise", "Add Noise", {{"amount", 6}, {"distribution", 1}, {"mono", true}, {"seed", 1}}),
                                       flt("lensCorrection", "Lens Correction", {{"vignette", -70}, {"midpoint", 35}})}});
    s.actions.push_back({"Sharpen for Web", {flt("unsharpMask", "Unsharp Mask", {{"amount", 80}, {"radius", 0.6}, {"threshold", 2}})}});
    s.actions.push_back({"Soft Glow", {flt("diffuseGlow", "Diffuse Glow", {{"grain", 0}, {"glow", 6}, {"clear", 14}})}});
    s.actions.push_back({"Normal Map", {flt("normalMap", "Normal Map", {{"strength", 2}, {"blur", 1}, {"format", 0}})}});
    sets.clear();
    sets.push_back(s);
    save();
    emit changed();
}

bool ActionManager::importFile(const QString& path, QString* why)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        *why = f.errorString();
        return false;
    }
    const QByteArray data = f.readAll();
    if (data.startsWith(QByteArray("\x00\x00\x00\x10", 4)) || path.endsWith(".atn", Qt::CaseInsensitive)) {
        ActionSet set;
        int unsupported = 0;
        QString note;
        if (!Atn::read(data, &set, &note, &unsupported)) {
            *why = note;
            return false;
        }
        sets.push_back(set);
        notifyChanged();
        // Not an error: tell what was left out.
        if (unsupported > 0 || !note.isEmpty())
            *why = QString("Loaded \"%1\".%2%3").arg(set.name,
                unsupported ? QString(" %1 step(s) use commands this program doesn't have; they are kept but switched off.").arg(unsupported) : QString(),
                note.isEmpty() ? QString() : " " + note);
        return true;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(data);
    if (!doc.isObject() || !doc.object().contains("actions")) {
        *why = "This isn't a PhotoEditorPlus actions file.";
        return false;
    }
    sets.push_back(fromJson(doc.object()));
    notifyChanged();
    return true;
}

bool ActionManager::exportSet(int set, const QString& path, QString* why) const
{
    if (set < 0 || set >= int(sets.size()))
        return false;
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        *why = f.errorString();
        return false;
    }
    f.write(QJsonDocument(toJson(sets[size_t(set)])).toJson());
    return true;
}

void ActionManager::startRecording(int set, int action)
{
    m_recSet = set;
    m_recAction = action;
    m_recording = set >= 0 && action >= 0;
    emit recordingChanged(m_recording);
}

void ActionManager::stopRecording()
{
    m_recording = false;
    emit recordingChanged(false);
    notifyChanged();
}

void ActionManager::record(const ActionStep& step)
{
    if (!m_recording || m_playing || m_recSet < 0 || m_recSet >= int(sets.size()))
        return;
    auto& acts = sets[size_t(m_recSet)].actions;
    if (m_recAction < 0 || m_recAction >= int(acts.size()))
        return;
    ActionStep st = step;
    if (st.type == "menu" && !m_pending.isEmpty()) {
        st.params = m_pending; // settings chosen in the command's window
        st.dialog = false;
    }
    m_pending = {};
    acts[size_t(m_recAction)].steps.push_back(st);
    notifyChanged();
}

void ActionManager::setToolRecording(bool on)
{
    m_toolRecording = on;
    QSettings().setValue("actions/allowTools", on);
}

// ------------------------------------------------------------------ conditions

namespace ActionConditions {

const std::vector<Condition>& all()
{
    static const std::vector<Condition> list = {
        {"landscape", "Document is landscape (wider than tall)"},
        {"portrait", "Document is portrait (taller than wide)"},
        {"square", "Document is square"},
        {"unsaved", "Document has unsaved changes"},
        {"selection", "There is a selection"},
        {"alpha", "Document has alpha channels"},
        {"layers", "Document has more than one layer"},
        {"guides", "Document has guides"},
        {"rgb", "Mode is RGB"},
        {"cmyk", "Mode is CMYK"},
        {"gray", "Mode is Grayscale"},
        {"lab", "Mode is Lab"},
        {"bits8", "Document has 8 bits per channel"},
        {"bits16", "Document has 16 bits per channel"},
        {"bits32", "Document has 32 bits per channel"},
        {"background", "Active layer is the Background"},
        {"pixels", "Active layer is a pixel layer"},
        {"type", "Active layer is a type layer"},
        {"shape", "Active layer is a shape"},
        {"smart", "Active layer is a smart object"},
        {"adjustment", "Active layer is an adjustment or fill layer"},
        {"group", "Active layer is a group"},
        {"mask", "Active layer has a layer mask"},
        {"vectormask", "Active layer has a vector mask"},
        {"effects", "Active layer has effects"},
        {"clipped", "Active layer is clipped"},
        {"locked", "Active layer is locked"},
        {"visible", "Active layer is visible"},
    };
    return list;
}

bool holds(const QString& id, const Document* d)
{
    if (!d)
        return false;
    const Layer* l = d->activeLayer();
    const ColorSetup& c = Channels::setup(d);
    if (id == "landscape")
        return d->width() > d->height();
    if (id == "portrait")
        return d->width() < d->height();
    if (id == "square")
        return d->width() == d->height();
    if (id == "unsaved")
        return d->isModified();
    if (id == "selection")
        return d->hasSelection();
    if (id == "alpha")
        return !Channels::list(d).list.empty();
    if (id == "layers")
        return d->root()->children.size() > 1 || (!d->root()->children.empty() && d->root()->children.front()->children.size() > 1);
    if (id == "guides")
        return !d->guides().empty();
    if (id == "rgb")
        return c.mode == ColorMode::RGB;
    if (id == "cmyk")
        return c.mode == ColorMode::CMYK;
    if (id == "gray")
        return c.mode == ColorMode::Grayscale;
    if (id == "lab")
        return c.mode == ColorMode::Lab;
    if (id.startsWith("bits"))
        return c.depth == id.mid(4).toInt();
    if (!l)
        return false;
    if (id == "background")
        return l->isBackground;
    if (id == "pixels")
        return !l->isGroup && !l->isSpecial() && !l->text && !l->shape && !l->smart;
    if (id == "type")
        return l->text != nullptr;
    if (id == "shape")
        return l->shape != nullptr;
    if (id == "smart")
        return l->smart != nullptr;
    if (id == "adjustment")
        return l->adjustment != nullptr || l->fill != nullptr;
    if (id == "group")
        return l->isGroup;
    if (id == "mask")
        return !l->mask.isNull();
    if (id == "vectormask")
        return l->vmask != nullptr;
    if (id == "effects")
        return l->style != nullptr;
    if (id == "clipped")
        return l->clipped;
    if (id == "locked")
        return l->locks != 0;
    if (id == "visible")
        return l->visible;
    return false;
}

} // namespace ActionConditions

// ------------------------------------------------------------------ batch jobs

QJsonObject BatchJob::toJson() const
{
    return {{"format", "PhotoEditorPlus droplet 1"}, {"set", ActionManager::toJson(set)}, {"action", action}, {"destination", destination},
            {"folder", folder}, {"saveAs", format}, {"quality", quality}, {"suffix", suffix}, {"subfolders", subfolders}, {"stopOnError", stopOnError}};
}

BatchJob BatchJob::fromJson(const QJsonObject& o)
{
    BatchJob j;
    j.set = ActionManager::fromJson(o["set"].toObject());
    j.action = o["action"].toString();
    j.destination = qBound(0, o["destination"].toInt(), 2);
    j.folder = o["folder"].toString();
    j.format = qBound(0, o["saveAs"].toInt(), 5);
    j.quality = qBound(1, o["quality"].toInt(90), 100);
    j.suffix = o["suffix"].toString();
    j.subfolders = o["subfolders"].toBool();
    j.stopOnError = o["stopOnError"].toBool(true);
    return j;
}

int BatchJob::actionIndex() const
{
    for (size_t i = 0; i < set.actions.size(); ++i)
        if (set.actions[i].name == action)
            return int(i);
    return -1;
}

QString BatchJob::target(const QString& file) const
{
    if (destination == SaveAndClose)
        return file;
    static const char* exts[] = {"", "psd", "png", "jpg", "tif", "webp"};
    const QFileInfo fi(file);
    return QDir(folder).filePath(fi.completeBaseName() + suffix + "." + (format == 0 ? fi.suffix() : QString(exts[format])));
}

QStringList BatchJob::collect(const QStringList& paths, bool subfolders)
{
    QStringList filters = {"*.psd", "*.psb", "*.png", "*.jpg", "*.jpeg", "*.bmp", "*.gif", "*.tif", "*.tiff", "*.webp"};
    for (const QString& e : ExtraFormats::readableSuffixes() + LayeredFiles::suffixes())
        filters << "*." + e;
    QStringList files;
    for (const QString& p : paths) {
        if (QFileInfo(p).isFile()) {
            files << QFileInfo(p).absoluteFilePath();
            continue;
        }
        QStringList inside;
        QDirIterator it(p, filters, QDir::Files, subfolders ? QDirIterator::Subdirectories : QDirIterator::NoIteratorFlags);
        while (it.hasNext())
            inside << it.next();
        inside.sort();
        files += inside;
    }
    files.removeDuplicates();
    return files;
}
