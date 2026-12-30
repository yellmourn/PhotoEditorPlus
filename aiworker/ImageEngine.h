// The second engine of the AI helper: stable-diffusion.cpp (ggml), for image models that are too big for ONNX Runtime on
// most graphics cards (Z-Image, Qwen Image Edit, FLUX.2 klein 9B). What doesn't fit on the card waits in main memory. It runs through
// Vulkan, so on any maker's card. The library comes with the program (ai/sdcpp) and is loaded when it is first needed.
#pragma once

#include <QImage>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>
#include <memory>

namespace AiCatalog {
struct Model;
}

namespace Ai {

class ImageEngine {
public:
    struct Shot {
        QString prompt;
        QSize size;            // sides are multiples of the model's "multiple"
        QList<QImage> refs;    // RGB888: pictures the sentence is about
        QImage keep, hole;     // RGB888 + Grayscale8 (white = new): the rest of `keep` stays. Both of `size`, or null
        double strength = 1;   // below 1 the hole starts from what `keep` has there, so its colors carry over
        qint64 seed = 0;
        int steps = 0;         // 0 = as the catalog says
        bool quick = false;    // with the settings in the catalog's "quick" (fewer steps, with the lora)
        int layers = 0;        // Split into Layers: how many it should draw (0 = an ordinary picture)
        std::function<void(double)> progress;
        std::atomic<bool>* cancelled = nullptr;
    };

    ImageEngine();
    ~ImageEngine();

    // Finds and opens the library. Quick when that was done before.
    bool load(QString* why);
    QString version() const;
    QStringList cards() const; // names of the graphics cards it can use
    // What the card has free, not counting the model that is open. 0 = not known.
    qint64 freeMemoryMB(int card) const;
    // Null + *why when it fails. The model stays open for the next picture.
    QImage run(const AiCatalog::Model& m, const Shot& shot, bool processor, int card, int threads, QString* why);
    // The same for a model that answers with several pictures (RGB888, or RGBA8888 when they have transparency).
    QList<QImage> runAll(const AiCatalog::Model& m, const Shot& shot, bool processor, int card, int threads, QString* why);
    void cancel();   // from another thread
    void unload();   // gives the memory back
    bool holdsModel() const;

private:
    struct Private;
    std::unique_ptr<Private> d;
};

} // namespace Ai
