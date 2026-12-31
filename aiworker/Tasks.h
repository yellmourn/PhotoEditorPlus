// The AI jobs the worker runs. Each takes pixels + parameters and returns pixels; the editor turns the
// result into a new layer or mask (never paints over the original).
#pragma once

#include "OrtRuntime.h"
#include "Tokenizer.h"

#include <QImage>
#include <QJsonObject>
#include <QRect>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

namespace AiCatalog {
struct Model;
}

namespace Ai {

struct Object3d; // Rotate Object's model (Object3d.cpp)
class ImageEngine;

struct Job {
    QString task;          // AiCatalog task name
    QString modelId;
    QJsonObject params;
    bool onProcessor = false; // the graphics card can't run this model on this PC
    int careful = 0;          // how often the graphics card stopped responding on this model: smaller pictures
    QImage image;          // RGBA8888 (unpremultiplied) or Grayscale8 for masks
    QImage mask;           // Grayscale8, same size, when the task uses one
    QList<QImage> extras;  // RGBA8888, any size: more pictures (a style, references)
    std::function<void(double)> progress;
    std::atomic<bool>* cancelled = nullptr;
};

struct Result {
    QImage image;          // RGBA8888 or Grayscale8 / Grayscale16
    QRect rect;            // where it goes in the input image (empty = whole image)
    QJsonObject info;
    QString error;
    bool cardLost = false; // the graphics card stopped responding: nothing runs on it again in this process
};

// The graphics card was reset, hung or taken away (Windows gives a card about 2 seconds to answer).
bool isCardLost(const QString& error);

class Worker {
public:
    explicit Worker(Runtime* rt);
    ~Worker();
    Result run(Job& job);
    void cancel();              // from another thread
    void unloadAll();           // idle: give the memory back
    int loadedCount() const { return int(m_sessions.size()); }

    // Opens (or reuses) a model file; at most one model stays loaded at a time.
    // processor: this one file runs there, whatever the others of the model do.
    Session* session(const QString& modelId, const QString& path, QString* why, bool processor = false);
    void dropSession(const QString& path); // gives one file's memory back while the model stays in use

private:
    Result runOnce(Job& job);
    Result subject(Job& job);
    Result object(Job& job);
    Result inpaint(Job& job);
    Result upscale(Job& job);
    Result depth(Job& job);
    Result scene(Job& job);
    Result generate(Job& job);
    // Flux.cpp
    Result edit(Job& job);
    Result fill(Job& job, const AiCatalog::Model& m);
    Result layers(Job& job);
    // One picture from the model's own engine: FLUX.2 here, the others with stable-diffusion.cpp.
    QImage picture(Job& job, const AiCatalog::Model& m, const QString& prompt, const QSize& size, const QList<QImage>& refs,
                   const QImage& keep, const QImage& hole, QString* why);
    void openImages();
    void makeRoom(const AiCatalog::Model& m); // after it ran out of memory
    int sideOnCard(const AiCatalog::Model& m, int side, int otherTokens); // second engine: the biggest size at which all of the model stays on the card
    QImage fluxRun(Job& job, const AiCatalog::Model& m, const QString& prompt, const QSize& size, const QList<QImage>& refs,
                   const QImage& keep, const QImage& hole, QString* why);
    // Neural.cpp
    Result harmonize(Job& job);
    Result colorize(Job& job);
    Result faces(Job& job);
    Result plates(Job& job);
    Result face(Job& job);
    Result restoreFace(Job& job);
    Result style(Job& job);
    Result names(Job& job);
    Result search(Job& job);
    // Find.cpp
    Result find(Job& job);
    // Reading.cpp
    Result read(Job& job);
    // Object3d.cpp
    Result object3d(Job& job);

    Runtime* m_rt;
    QString m_activeModel;
    bool m_activeOnProcessor = false, m_onProcessor = false;
    std::unordered_map<std::string, std::unique_ptr<Session>> m_sessions; // path -> session
    std::unordered_set<std::string> m_cardFailed; // models the graphics card couldn't run
    std::mutex m_mutex;
    Session* m_running = nullptr;
    // Object Selection, Select by Typing: what the encoder made of the last picture, so pointing at things is quick.
    QByteArray m_seenKey;
    std::vector<Tensor> m_seen;
    // Describe a Change: the last sentence, so more versions of it start sooner.
    QByteArray m_textKey;
    Tensor m_text;
    std::unique_ptr<GemmaTokenizer> m_searchWords;
    std::unique_ptr<Object3d> m_object;
    std::unique_ptr<ImageEngine> m_images;
};

namespace detail {
QRect contextRect(const QRect& r, const QRect& bounds, double grow, int minMargin);
QImage blurMask(const QImage& m, int radius);
QImage growMask(const QImage& m, int radius);
QRect maskBounds(const QImage& m, int threshold = 8);
float jnum(const QJsonObject& o, const char* key, float def);
QSize inputSize(const QJsonObject& input, QSize fallback);
} // namespace detail

// Image <-> tensor helpers shared by the tasks (exposed for the self-checks).
Tensor toTensor(const QImage& rgb, const QJsonObject& input); // NCHW float, normalised as "input" says
QImage maskFromTensor(const Tensor& t, int index, const QJsonObject& output, QSize size);

} // namespace Ai
