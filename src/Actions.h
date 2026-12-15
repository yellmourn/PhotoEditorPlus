#pragma once

#include <QJsonObject>
#include <QObject>
#include <QString>

#include <vector>

// Recorded actions (Window > Actions): sets of actions, each a list of steps that can be
// played back on any document, or on a whole folder with File > Automate > Batch.
struct ActionStep {
    QString type;        // "filter" (id = filter id), "adjust" (id = adjustment kind number), "menu" (id = menu path),
                         // "tool" (id = tool number, params = settings + pointer events), "unsupported" (from .atn)
    QString id;
    QString name;        // shown in the panel
    QJsonObject params;
    bool enabled = true;
    bool dialog = false; // show the settings window when played
};

struct ActionItem {
    QString name;
    std::vector<ActionStep> steps;
};

struct ActionSet {
    QString name;
    std::vector<ActionItem> actions;
};

class ActionManager : public QObject
{
    Q_OBJECT
public:
    static ActionManager& get();

    std::vector<ActionSet> sets;

    void save() const;
    void resetToDefaults();
    bool importFile(const QString& path, QString* why);   // .json action sets
    bool exportSet(int set, const QString& path, QString* why) const;

    // Recording into sets[recSet].actions[recAction].
    bool recording() const { return m_recording; }
    void startRecording(int set, int action);
    void stopRecording();
    int recordingSet() const { return m_recSet; }
    int recordingAction() const { return m_recAction; }
    void record(const ActionStep& step);  // ignored unless recording (and not playing)

    bool playing() const { return m_playing; }
    void setPlaying(bool on) { m_playing = on; }

    // Record painting and other tool use (Actions panel menu > Allow Tool Recording).
    bool toolRecording() const { return m_toolRecording; }
    void setToolRecording(bool on);

    // Menu commands with a settings window: while recording they leave their settings here and
    // the menu step picks them up; while playing a step whose window is switched off they take
    // the recorded settings instead of asking.
    void setPendingParams(const QJsonObject& p) { if (m_recording && !m_playing) m_pending = p; }
    void setPlayback(const QJsonObject& params, bool dialog) { m_playParams = params; m_playDialog = dialog; m_playArmed = true; }
    void clearPlayback() { m_playArmed = false; m_playParams = {}; }
    // For a dialog about to open: true (with the settings) when it should be skipped.
    bool takePlayback(QJsonObject* params)
    {
        if (!m_playing || !m_playArmed || m_playDialog || m_playParams.isEmpty())
            return false;
        *params = m_playParams;
        m_playArmed = false;
        return true;
    }

    void notifyChanged() { save(); emit changed(); }

    static QJsonObject toJson(const ActionSet& s);
    static ActionSet fromJson(const QJsonObject& o);

signals:
    void changed();
    void recordingChanged(bool on);

private:
    ActionManager();
    void load();
    bool m_recording = false;
    bool m_playing = false;
    bool m_toolRecording = false;
    QJsonObject m_pending, m_playParams;
    bool m_playDialog = true, m_playArmed = false;
    int m_recSet = -1, m_recAction = -1;
};
