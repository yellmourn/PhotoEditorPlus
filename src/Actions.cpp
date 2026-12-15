#include "Actions.h"
#include "AtnImport.h"

#include "Adjustments.h"

#include <QFile>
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
