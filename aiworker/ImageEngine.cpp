#include "ImageEngine.h"

#include "../src/ai/AiCatalog.h"

#include "stable-diffusion.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <vector>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace Ai {

namespace {

// The functions we use, looked up by name: nothing links against the library, and a missing one is only a message.
#define PEP_SD_FUNCTIONS(X)                                                                                                   \
    X(sd_get_last_error) X(sd_tensor_create) X(sd_tensor_free) X(sd_tensor_type) X(sd_tensor_rank) X(sd_tensor_dim)           \
    X(sd_tensor_byte_size) X(sd_tensor_data) X(sd_ctx_opt_create) X(sd_img_gen_opt_create) X(sd_opt_free) X(sd_opt_set_bool)  \
    X(sd_opt_set_int) X(sd_opt_set_float) X(sd_opt_set_string) X(sd_opt_set_tensor) X(sd_opt_set_tensors) X(sd_opt_set_floats) \
    X(sd_opt_set_loras) X(sd_ctx_create) X(sd_ctx_free) X(sd_generate_image) X(sd_cancel_generation)                          \
    X(sd_result_get_image_count) X(sd_result_get_image) X(sd_result_free) X(sd_ctx_set_progress_callback)                     \
    X(sd_set_log_callback) X(sd_list_devices) X(sd_device_memory) X(sd_version)

struct Api {
#define X(name) decltype(&::name) name = nullptr;
    PEP_SD_FUNCTIONS(X)
#undef X
    bool loaded = false;
    QString problem;
};

#ifdef Q_OS_WIN
void* openLibrary(const QString& path, QString* why)
{
    // Its helpers sit beside it; Microsoft's runtime sits beside our program.
    const HMODULE h = LoadLibraryExW(reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(path).utf16()), nullptr,
                                     LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (!h)
        *why = QString("error %1").arg(GetLastError());
    return reinterpret_cast<void*>(h);
}
void* symbol(void* lib, const char* name)
{
    return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(lib), name));
}
const char* const kGgml = "ggml.dll";
const char* const kEngine = "stable-diffusion.dll";
#else
void* openLibrary(const QString& path, QString* why)
{
    void* h = dlopen(QFile::encodeName(path).constData(), RTLD_NOW | RTLD_GLOBAL);
    if (!h)
        *why = QString::fromLocal8Bit(dlerror());
    return h;
}
void* symbol(void* lib, const char* name)
{
    return dlsym(lib, name);
}
const char* const kGgml = "libggml.so";
const char* const kEngine = "libstable-diffusion.so";
#endif

std::mutex g_logMutex;
QString g_lastProblem; // what the library complained about last
// The driver reset the card or didn't take the work: the library says so in the middle, and ends with another message.
// The Windows build of the library is made without clean-up after errors (its makers' CMAKE_CXX_FLAGS='/bigobj' drops MSVC's
// /EHsc), so the lock around ggml-vulkan's submit() stays taken for good. Whatever touches the card after that waits forever or
// ends the program, sd_ctx_free() too (crash report of 0.1.216: "resource deadlock would occur" on closing the model).
// So this never goes back to false: the engine is left alone, and the editor starts a new helper.
std::atomic<bool> g_stuck{false};

void logged(sd_log_level_t level, const char* text, void*)
{
    static const bool show = qEnvironmentVariableIsSet("PEP_AI_TIMING");
    if (show)
        std::fputs(text, stderr);
    if (level != SD_LOG_ERROR)
        return;
    std::lock_guard<std::mutex> lock(g_logMutex);
    g_lastProblem = QString::fromUtf8(text).trimmed();
    for (const char* sign : {"DeviceLost", "device lost", "Queue::submit"})
        if (g_lastProblem.contains(QLatin1String(sign), Qt::CaseInsensitive))
            g_stuck = true;
}

Api& api()
{
    static Api a = [] {
        Api r;
        QString dir = qEnvironmentVariable("PEP_AI_SDCPP"); // (checks: another library in its place)
        for (const QString& d : AiCatalog::engineDirs())
            if (dir.isEmpty() && QFileInfo::exists(d + "/sdcpp/" + kEngine)) {
                dir = d + "/sdcpp";
            }
        if (dir.isEmpty()) {
            r.problem = "The engine for this image model is missing. Installing PhotoEditorPlus again brings it back.";
            return r;
        }
        QString why;
        void* ggml = QFileInfo::exists(dir + "/" + kGgml) ? openLibrary(dir + "/" + kGgml, &why) : nullptr;
        void* lib = openLibrary(dir + "/" + kEngine, &why);
        if (!lib) {
#ifdef Q_OS_WIN
            const bool noVulkan = LoadLibraryW(L"vulkan-1.dll") == nullptr;
#else
            const bool noVulkan = false;
#endif
            r.problem = noVulkan ? QString("This image model needs a graphics driver with Vulkan. The newest driver from the maker of your "
                                           "graphics card (NVIDIA, AMD or Intel) has it.")
                                 : QString("The engine for this image model couldn't be opened (%1).").arg(why);
            return r;
        }
        QStringList missing;
#define X(name)                                                              \
    r.name = reinterpret_cast<decltype(&::name)>(symbol(lib, #name));        \
    if (!r.name)                                                             \
        missing << #name;
        PEP_SD_FUNCTIONS(X)
#undef X
        if (!missing.isEmpty()) {
            r.problem = QString("The engine for this image model has another version than expected (no %1).").arg(missing.first());
            return r;
        }
        // One library for each kind of processor and for the cards; it looks for them beside the program only.
        if (auto all = ggml ? reinterpret_cast<void (*)(const char*)>(symbol(ggml, "ggml_backend_load_all_from_path")) : nullptr)
            all(QDir::toNativeSeparators(dir).toUtf8().constData());
        r.sd_set_log_callback(logged, nullptr, false);
        r.loaded = true;
        return r;
    }();
    return a;
}

// Sets options and remembers the first one that wasn't taken.
struct Options {
    sd_opt_t* o;
    QString problem;
    explicit Options(sd_opt_t* opt) : o(opt)
    {
        if (!o)
            problem = "not enough memory";
    }
    ~Options() { api().sd_opt_free(o); }
    Options(const Options&) = delete;
    Options& operator=(const Options&) = delete;
    void check(sd_status_t s, const char* key)
    {
        if (s != SD_STATUS_OK && problem.isEmpty())
            problem = QString("%1: %2").arg(QLatin1String(key), QString::fromUtf8(api().sd_get_last_error()));
    }
    void set(const char* key, const QString& v) { check(api().sd_opt_set_string(o, key, v.toUtf8().constData()), key); }
    void set(const char* key, qint64 v) { check(api().sd_opt_set_int(o, key, v), key); }
    void set(const char* key, double v) { check(api().sd_opt_set_float(o, key, v), key); }
    void set(const char* key, bool v) { check(api().sd_opt_set_bool(o, key, v), key); }
};

struct TensorFree {
    void operator()(sd_tensor_t* t) const { api().sd_tensor_free(t); }
};
using TensorPtr = std::unique_ptr<sd_tensor_t, TensorFree>;

TensorPtr tensorOf(const QImage& img)
{
    const int channels = img.format() == QImage::Format_Grayscale8 ? 1 : 3;
    QByteArray px;
    px.reserve(qsizetype(img.width()) * img.height() * channels);
    for (int y = 0; y < img.height(); ++y)
        px.append(reinterpret_cast<const char*>(img.constScanLine(y)), qsizetype(img.width()) * channels);
    const int64_t shape[3] = {channels, img.width(), img.height()};
    return TensorPtr(api().sd_tensor_create(SD_TENSOR_U8, 3, shape, px.constData(), size_t(px.size())));
}

struct Watch {
    const ImageEngine::Shot* shot = nullptr;
    sd_ctx_t* ctx = nullptr;
    double shown = 0;
    void to(double v)
    {
        shown = std::max(shown, v);
        if (shot->progress)
            shot->progress(shown);
    }
};

void progressed(const sd_generation_progress_t* p, void* data)
{
    Watch& w = *static_cast<Watch*>(data);
    if (w.shot->cancelled && w.shot->cancelled->load()) // also when it was asked for before the engine was at work
        api().sd_cancel_generation(w.ctx, SD_CANCEL_ALL);
    const QLatin1String stage(p->stage ? p->stage : "");
    const double part = p->total > 0 ? std::clamp(double(p->completed) / double(p->total), 0.0, 1.0) : 0.0;
    if (stage == QLatin1String("sampling"))
        w.to(0.3 + 0.65 * part);
    else if (stage == QLatin1String("loading"))
        w.to(w.shown + (0.29 - w.shown) * part * 0.4); // several files, one after the other
}

} // namespace

struct ImageEngine::Private {
    std::mutex mutex; // guards ctx against cancel() while it is made or freed
    sd_ctx_t* ctx = nullptr;
    QString key;      // the model and the place it runs on
    qint64 freeMB = 0; // what the card had free before the model went there

    void drop()
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (ctx && !g_stuck) // (otherwise its memory comes back when this process ends, which is soon)
            api().sd_ctx_free(ctx);
        ctx = nullptr;
        key.clear();
    }
};

ImageEngine::ImageEngine() : d(new Private) {}

ImageEngine::~ImageEngine()
{
    unload();
}

bool ImageEngine::load(QString* why)
{
    const Api& a = api();
    if (!a.loaded && why)
        *why = a.problem;
    return a.loaded;
}

QString ImageEngine::version() const
{
    return api().loaded ? QString::fromUtf8(api().sd_version()) : QString();
}

QStringList ImageEngine::cards() const
{
    if (!api().loaded)
        return {};
    QByteArray text(qsizetype(api().sd_list_devices(nullptr, 0)) + 1, '\0');
    api().sd_list_devices(text.data(), size_t(text.size()));
    QStringList out;
    for (const QString& line : QString::fromUtf8(text.constData()).split('\n', Qt::SkipEmptyParts)) {
        const QString name = line.section('\t', 0, 0).trimmed();
        if (!name.startsWith("CPU", Qt::CaseInsensitive))
            out << name;
    }
    return out;
}

qint64 ImageEngine::freeMemoryMB(int card) const
{
    if (d->ctx)
        return d->freeMB;
    const QStringList all = cards();
    qint64 most = 0;
    for (int i = 0; i < all.size(); ++i) { // card 0 = "the best one", as in run()
        size_t free = 0, total = 0;
        if ((card <= 0 || card >= all.size() || i == card) && api().sd_device_memory(all[i].toUtf8().constData(), &free, &total))
            most = std::max(most, qint64(free / (1024 * 1024)));
    }
    return most;
}

void ImageEngine::cancel()
{
    std::lock_guard<std::mutex> lock(d->mutex);
    if (d->ctx)
        api().sd_cancel_generation(d->ctx, SD_CANCEL_ALL);
}

void ImageEngine::unload()
{
    if (d->ctx)
        d->drop();
}

bool ImageEngine::holdsModel() const
{
    return d->ctx != nullptr;
}

QImage ImageEngine::run(const AiCatalog::Model& m, const Shot& shot, bool processor, int card, int threads, QString* why)
{
    const QList<QImage> all = runAll(m, shot, processor, card, threads, why);
    return all.isEmpty() ? QImage() : all.first().convertToFormat(QImage::Format_RGB888);
}

QList<QImage> ImageEngine::runAll(const AiCatalog::Model& m, const Shot& shot, bool processor, int card, int threads, QString* why)
{
    if (!load(why))
        return {};
    const Api& a = api();
    if (g_stuck) { // by a job that was cancelled at that moment
        *why = "The graphics card stopped responding (device lost).";
        return {};
    }
    QString place = "cpu";
    if (!processor) {
        const QStringList all = cards();
        if (all.isEmpty()) {
            *why = "This image model needs a graphics card with Vulkan, and none was found. A newer graphics driver often helps.";
            return {};
        }
        // Card 0 is "the best one": the engine takes a card with memory of its own before one built into the processor.
        place = card > 0 && card < all.size() ? all[card] : QString();
    }
    {
        std::lock_guard<std::mutex> lock(g_logMutex);
        g_lastProblem.clear();
    }
    auto failed = [&](const QString& what) {
        QString text = QString::fromUtf8(a.sd_get_last_error());
        std::lock_guard<std::mutex> lock(g_logMutex);
        if (text.isEmpty())
            text = g_lastProblem;
        *why = text.isEmpty() ? what : what + " " + text;
        if (g_stuck && !why->contains("device lost", Qt::CaseInsensitive))
            *why += " (device lost)"; // Worker::run looks for these words: a new helper is needed
    };

    const QString key = m.id + "|" + m.spec.value("files").toObject().value("diffusion").toString() + "|" + place;
    if (!d->ctx || d->key != key) {
        d->drop();
        Options o(a.sd_ctx_opt_create());
        auto file = [&](const char* option, const char* name) {
            const QString path = AiCatalog::modelFile(m, name);
            if (!path.isEmpty())
                o.set(option, QDir::toNativeSeparators(path));
        };
        file("diffusion_model_path", "diffusion");
        file("llm_path", "text");
        file("llm_vision_path", "vision");
        file("vae_path", "vae");
        if (const QString args = m.spec.value("modelArgs").toString(); !args.isEmpty())
            o.set("model_args", args);
        if (!place.isEmpty())
            o.set("backend", place);
        if (threads > 0)
            o.set("n_threads", qint64(threads));
        o.set("diffusion_flash_attn", true);
        if (!processor)
            o.set("max_vram", QString::number(-std::max(1, m.spec.value("spareGB").toInt(1)))); // all that is free but 1 GB; the rest of the model waits in main memory
        if (const QString cap = qEnvironmentVariable("PEP_AI_MAX_RAM"); !cap.isEmpty())
            o.set("max_ram", cap); // GB of main memory for the model, to try it on a small machine (otherwise it asks Windows)
        const qint64 freeMB = processor ? 0 : freeMemoryMB(card);
        sd_ctx_t* made = nullptr;
        if (!o.problem.isEmpty()) {
            *why = "The image model's settings weren't accepted (" + o.problem + ").";
            return {};
        }
        if (a.sd_ctx_create(o.o, &made) != SD_STATUS_OK || !made) {
            failed("The image model couldn't be opened.");
            return {};
        }
        std::lock_guard<std::mutex> lock(d->mutex);
        d->ctx = made;
        d->key = key;
        d->freeMB = freeMB;
    }

    const QJsonObject quick = shot.quick ? m.spec.value("quick").toObject() : QJsonObject();
    Options o(a.sd_img_gen_opt_create());
    o.set("prompt", shot.prompt);
    o.set("width", qint64(shot.size.width()));
    o.set("height", qint64(shot.size.height()));
    o.set("seed", shot.seed);
    o.set("sample.method", QString("euler"));
    // Without a text both passes are the same, so the second would only take time (tried: no difference one can see).
    o.set("sample.guidance.txt_cfg", shot.prompt.trimmed().isEmpty() ? 1.0 : (quick.contains("cfg") ? quick : m.spec).value("cfg").toDouble(1.0)); // 1 = made for few steps, without a "what not to show" pass
    if (const double shift = m.spec.value("flowShift").toDouble(); shift > 0)
        o.set("sample.flow_shift", shift);
    if (shot.layers > 0)
        o.set("qwen_image_layers", qint64(shot.layers));
    const QJsonArray levels = m.spec.value("sigmas").toArray();
    const int steps = shot.steps > 0 ? shot.steps : (quick.contains("steps") ? quick : m.spec).value("steps").toInt(8);
    if (!levels.isEmpty() && (shot.steps <= 0 || shot.steps == levels.size() - 1)) {
        std::vector<float> s;
        for (const QJsonValue& v : levels)
            s.push_back(float(v.toDouble()));
        o.check(a.sd_opt_set_floats(o.o, "sample.sigmas", s.data(), s.size()), "sample.sigmas");
        o.set("sample.steps", qint64(s.size()) - 1);
    } else {
        o.set("sample.steps", qint64(steps));
    }
    if (const QByteArray lora = QDir::toNativeSeparators(AiCatalog::modelFile(m, "lora")).toUtf8(); !lora.isEmpty() && lora != "." && (shot.quick || !m.spec.contains("quick"))) {
        const sd_lora_t l{false, 1.f, lora.constData()};
        o.check(a.sd_opt_set_loras(o.o, "loras", &l, 1), "loras");
    }
    if (!shot.refs.isEmpty()) {
        std::vector<TensorPtr> hold;
        std::vector<const sd_tensor_t*> refs;
        for (const QImage& r : shot.refs) {
            hold.push_back(tensorOf(r.convertToFormat(QImage::Format_RGB888)));
            refs.push_back(hold.back().get());
        }
        o.check(a.sd_opt_set_tensors(o.o, "ref_images", refs.data(), refs.size()), "ref_images");
    }
    if (!shot.hole.isNull() && !shot.keep.isNull()) {
        const TensorPtr keep = tensorOf(shot.keep.convertToFormat(QImage::Format_RGB888));
        const TensorPtr hole = tensorOf(shot.hole.convertToFormat(QImage::Format_Grayscale8));
        o.check(a.sd_opt_set_tensor(o.o, "init_image", keep.get()), "init_image");
        o.check(a.sd_opt_set_tensor(o.o, "mask_image", hole.get()), "mask_image");
        o.set("strength", shot.strength);
    }
    // From pixels to the model's numbers and back takes about 4 GB for a picture of 1024 x 1024, beside the model that is still on the
    // card. Windows doesn't refuse that: it puts the memory outside the card, one job then takes over 2 seconds, and Windows resets the
    // card (seen on an RTX 4070 Ti, also at 768). In pieces it needs far less, and every job is short.
    if ((!processor || qEnvironmentVariableIsSet("PEP_AI_PIECES")) && qint64(shot.size.width()) * shot.size.height() > 640 * 640) {
        o.set("vae_tiling.enabled", true);
        o.set("vae_tiling.tile_size_w", qint64(512));
        o.set("vae_tiling.tile_size_h", qint64(512));
        o.set("vae_tiling.target_overlap", 0.25);
    }
    if (!o.problem.isEmpty()) {
        *why = "The image model's settings weren't accepted (" + o.problem + ").";
        return {};
    }

    auto stopped = [&shot] { return shot.cancelled && shot.cancelled->load(); };
    Watch watch{&shot, d->ctx};
    a.sd_ctx_set_progress_callback(d->ctx, progressed, &watch, nullptr);
    watch.to(0.02);
    sd_result_t* result = nullptr;
    const sd_status_t status = stopped() ? SD_STATUS_CANCELLED : a.sd_generate_image(d->ctx, o.o, &result);
    if (status != SD_STATUS_OK)
        failed(status == SD_STATUS_OUT_OF_MEMORY ? "The graphics card ran out of memory." : "The image model stopped.");
    a.sd_ctx_set_progress_callback(d->ctx, nullptr, nullptr, nullptr);
    if (status == SD_STATUS_CANCELLED || stopped()) {
        a.sd_result_free(result);
        *why = "Cancelled.";
        return {};
    }
    if (status != SD_STATUS_OK) {
        a.sd_result_free(result);
        d->drop(); // nothing is known about the state it is in
        return {};
    }
    QList<QImage> out;
    for (size_t i = 0; i < a.sd_result_get_image_count(result); ++i) {
        const sd_tensor_t* t = a.sd_result_get_image(result, i);
        if (!t || a.sd_tensor_type(t) != SD_TENSOR_U8 || a.sd_tensor_rank(t) < 3)
            continue;
        const int64_t channels = a.sd_tensor_dim(t, 0), w = a.sd_tensor_dim(t, 1), h = a.sd_tensor_dim(t, 2);
        if ((channels == 3 || channels == 4) && w > 0 && h > 0 && a.sd_tensor_byte_size(t) >= size_t(w) * size_t(h) * size_t(channels))
            out << QImage(static_cast<const uchar*>(a.sd_tensor_data(t)), int(w), int(h), qsizetype(w * channels),
                          channels == 4 ? QImage::Format_RGBA8888 : QImage::Format_RGB888).copy();
    }
    a.sd_result_free(result);
    if (out.isEmpty())
        *why = "The image model's answer has an unexpected shape.";
    return out;
}

} // namespace Ai
