#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

#include <memory>
#include <vector>

class Document;

// Sound on the video timeline. Audio clips live in the video timeline data (root layer's
// animation object, "video" > "audio"), so undo covers them and they are saved with our PSD data:
//   {"id":"a1","name":"song","path":"C:/music/song.mp3","s":0,"ip":0,"d":0,"vol":1,"fi":0,"fo":0,
//    "mute":false,"link":"<video layer id>"}
// Files are decoded by the bundled FFmpeg (WAV files also without it) to 48 kHz stereo floats and
// kept in memory while they are used. Playback uses the Windows sound output (other systems: silent).
namespace Audio {

constexpr int kRate = 48000; // samples per second (stereo)

struct Samples {
    std::vector<float> data;  // interleaved left / right, -1..1
    std::vector<float> peaks; // loudest value per 1/100 s (for the waveform)
    double seconds() const { return double(data.size()) / 2.0 / kRate; }
};
using SamplesPtr = std::shared_ptr<const Samples>;

// Decodes (or returns the cached decode of) a sound or video file; null when it has no sound.
SamplesPtr load(const QString& path, QString* error = nullptr);
bool hasSound(const QString& path); // a video file with a sound track, or a sound file
QStringList readableSuffixes();
QString fileFilter();

struct Clip {
    QString id;
    QString name;
    QString path;
    double start = 0;   // seconds on the timeline
    double inPoint = 0; // seconds skipped at the start of the file
    double length = 0;  // seconds; 0 = to the end of the file
    double volume = 1;  // 0..2
    double fadeIn = 0, fadeOut = 0;
    bool mute = false;
    quint64 link = 0;   // video layer whose sound this is (moves with it)
};

std::vector<Clip> clips(const Document* doc);
// Each of these is one undo step (unless `history` is empty).
void setClips(Document* doc, const std::vector<Clip>& list, const QString& history);
// Adds a file at `start`; makes the timeline longer if needed. Returns false when it has no sound.
bool add(Document* doc, const QString& path, double start, quint64 link, QString* error, bool record = true);
double clipLength(const Document* doc, const Clip& c); // seconds the clip plays
QString resolvePath(const Document* doc, const QString& path); // finds a moved file beside the document

// The sound of the timeline from `t0` for `seconds`, stereo at kRate.
std::vector<float> mix(const Document* doc, double t0, double seconds);
bool writeWav(const QString& path, const std::vector<float>& stereo, QString* error);
// Reads a PCM / float WAV file into 48 kHz stereo (used when FFmpeg is missing, and by the checks).
bool decodeWav(const QByteArray& file, Samples* out);

// Plays a mix through the sound card. One player at a time per panel.
class Player : public QObject
{
    Q_OBJECT
public:
    explicit Player(QObject* parent = nullptr);
    ~Player() override;
    static bool supported();
    void play(const std::vector<float>& stereo);
    void stop();
    bool playing() const { return m_handle != nullptr; }

private:
    void* m_handle = nullptr; // HWAVEOUT
    void* m_header = nullptr; // WAVEHDR
    std::vector<qint16> m_pcm;
};

} // namespace Audio
