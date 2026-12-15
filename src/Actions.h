#pragma once

#include <QJsonObject>
#include <QObject>
#include <QString>

#include <vector>

// Recorded actions (Window > Actions): sets of actions, each a list of steps that can be
// played back on any document, or on a whole folder with File > Automate > Batch.
struct ActionStep {
    QString type;        // "filter" (id = filter id), "adjust" (id = adjustment kind number), "menu" (id = menu path)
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
    int m_recSet = -1, m_recAction = -1;
};
