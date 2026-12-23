// The AI jobs the worker runs. Each takes pixels + parameters and returns pixels; the editor turns the
// result into a new layer or mask (never paints over the original).
#pragma once

#include "OrtRuntime.h"

#include <QImage>
#include <QJsonObject>
#include <QRect>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace Ai {

struct Job {
    QString task;          // AiCatalog task name
    QString modelId;
    QJsonObject params;
    QImage image;          // RGBA8888 (unpremultiplied) or Grayscale8 for masks
    QImage mask;           // Grayscale8, same size, when the task uses one
    std::function<void(double)> progress;
    std::atomic<bool>* cancelled = nullptr;
};

struct Result {
    QImage image;          // RGBA8888 or Grayscale8 / Grayscale16
    QRect rect;            // where it goes in the input image (empty = whole image)
    QJsonObject info;
    QString error;
};

class Worker {
public:
    explicit Worker(Runtime* rt) : m_rt(rt) {}
    Result run(Job& job);
    void cancel();              // from another thread
    void unloadAll();           // idle: give the memory back
    int loadedCount() const { return int(m_sessions.size()); }

    // Opens (or reuses) a model file; at most one model stays loaded at a time.
    Session* session(const QString& modelId, const QString& path, QString* why);

private:
    Result subject(Job& job);
    Result object(Job& job);
    Result inpaint(Job& job);
    Result upscale(Job& job);
    Result depth(Job& job);
    Result scene(Job& job);
    Result generate(Job& job);

    Runtime* m_rt;
    QString m_activeModel;
    std::unordered_map<std::string, std::unique_ptr<Session>> m_sessions; // path -> session
    std::mutex m_mutex;
    Session* m_running = nullptr;
    // Object Selection: what the encoder made of the last picture, so pointing at things is quick.
    QByteArray m_seenKey;
    std::vector<Tensor> m_seen;
};

namespace detail {
QRect contextRect(const QRect& r, const QRect& bounds, double grow, int minMargin);
QImage blurMask(const QImage& m, int radius);
QImage growMask(const QImage& m, int radius);
QRect maskBounds(const QImage& m, int threshold = 8);
} // namespace detail

// Image <-> tensor helpers shared by the tasks (exposed for the self-checks).
Tensor toTensor(const QImage& rgb, const QJsonObject& input); // NCHW float, normalised as "input" says
QImage maskFromTensor(const Tensor& t, int index, const QJsonObject& output, QSize size);

} // namespace Ai
