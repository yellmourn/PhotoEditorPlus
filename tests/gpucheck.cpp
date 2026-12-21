// Compares the graphics-card versions of image work with the processor versions, and times both.
// usage: gpucheck [api]   (api: d3d11, d3d12, vulkan, opengl; default Automatic)
// Prints one line per check and "GPU CHECK PASSED" / "GPU CHECK FAILED n" at the end.
// Exit code 0 also when no graphics card is usable (prints "GPU CHECK SKIPPED").

#include "CameraRaw.h"
#include "Compositor.h"
#include "Filters.h"
#include "Layer.h"
#include "WarpMesh.h"
#include "gpu/GpuCompute.h"
#include "gpu/GpuDevice.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>

#include <cmath>
#include <string>

namespace {
QTextStream out(stdout);
int failures = 0;

QImage testImage(int w, int h)
{
    QImage img(w, h, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < h; ++y) {
        QRgb* line = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < w; ++x) {
            const int a = (x / 37 + y / 23) % 5 == 0 ? 120 : 255;
            const int r = int(127 + 120 * std::sin(x * 0.05)), g = int(127 + 120 * std::cos(y * 0.031 + x * 0.01));
            const int b = (x * 3 + y * 5) % 256;
            line[x] = qPremultiply(qRgba(r, g, b, a));
        }
    }
    return img;
}

// True when a graphics-card job finished since `before` (otherwise the processor did the work).
bool ranOnCard(int before)
{
    if (GpuCompute::jobsDone() > before)
        return true;
    out << "     (the graphics card didn't do this one: " << GpuCompute::lastError() << ")\n";
    return false;
}

// Largest and mean channel difference.
void compare(const QImage& a, const QImage& b, int& maxDiff, double& mean)
{
    maxDiff = 0;
    double sum = 0;
    for (int y = 0; y < a.height(); ++y) {
        const QRgb* pa = reinterpret_cast<const QRgb*>(a.constScanLine(y));
        const QRgb* pb = reinterpret_cast<const QRgb*>(b.constScanLine(y));
        for (int x = 0; x < a.width(); ++x) {
            const int d[4] = {std::abs(qRed(pa[x]) - qRed(pb[x])), std::abs(qGreen(pa[x]) - qGreen(pb[x])),
                              std::abs(qBlue(pa[x]) - qBlue(pb[x])), std::abs(qAlpha(pa[x]) - qAlpha(pb[x]))};
            for (int c : d) {
                maxDiff = std::max(maxDiff, c);
                sum += c;
            }
        }
    }
    mean = sum / (4.0 * a.width() * a.height());
}

void check(const QString& id, const QJsonObject& params, int tolMax, double tolMean = 0.25)
{
    const QImage src = testImage(1500, 1000);
    const Filters::Context ctx{src.size(), QPoint(), Qt::black, Qt::white};
    QImage cpu = src.copy(), gpu = src.copy();
    QElapsedTimer t;
    GpuCompute::setDisabled(true);
    t.start();
    Filters::run(id, cpu, params, ctx);
    const qint64 cpuMs = t.elapsed();
    GpuCompute::setDisabled(false);
    const int jobs = GpuCompute::jobsDone();
    t.start();
    Filters::run(id, gpu, params, ctx);
    const qint64 gpuMs = t.elapsed();
    int maxDiff;
    double mean;
    compare(cpu, gpu, maxDiff, mean);
    const bool ok = maxDiff <= tolMax && mean <= tolMean && cpu != src && ranOnCard(jobs);
    if (!ok)
        ++failures;
    out << (ok ? "ok   " : "FAIL ") << id << " " << QString::fromUtf8(QJsonDocument(params).toJson(QJsonDocument::Compact))
        << ": max diff " << maxDiff << ", mean " << QString::number(mean, 'f', 3) << ", processor " << cpuMs
        << " ms, graphics card " << gpuMs << " ms\n";
    out.flush();
}
// Layer stacks: every blend mode, masks, clipping, groups (isolated and pass-through), Dissolve.
void checkComposite()
{
    const int W = 1200, H = 900;
    for (int round = 0; round < 3; ++round) {
        LayerPtr root = Layer::createGroup("root");
        root->children.push_back(Layer::createPixelLayer("bg", testImage(W, H)));
        const int modes = 28;
        for (int m = 1; m < modes; ++m) {
            if ((m + round) % 3 != 0 && round < 2)
                continue;
            QImage img = testImage(500, 400);
            img = img.mirrored(m % 2 == 1, m % 3 == 1);
            LayerPtr l = Layer::createPixelLayer(QString("L%1").arg(m), img, QPoint((m * 37) % (W - 400), (m * 53) % (H - 300)));
            l->blend = BlendMode(m);
            l->opacity = 140 + (m * 17) % 115;
            l->fillOpacity = m % 4 == 0 ? 180 : 255;
            if (m % 5 == 0) {
                QImage mask(300, 200, QImage::Format_Grayscale8);
                for (int y = 0; y < mask.height(); ++y)
                    for (int x = 0; x < mask.width(); ++x)
                        mask.scanLine(y)[x] = uchar((x + y) % 256);
                l->mask.image = mask;
                l->mask.offset = l->offset + QPoint(50, 40);
                l->mask.defaultColor = m % 2 ? 0 : 255;
            }
            if (m % 7 == 3)
                l->clipped = true;
            if (m % 6 == 2 && round == 1) {
                // Put it in a group: isolated (with opacity) or pass-through.
                LayerPtr g = Layer::createGroup("G");
                g->blend = m % 4 == 2 ? BlendMode::PassThrough : BlendMode::Screen;
                g->opacity = m % 4 == 2 ? 255 : 200;
                LayerPtr inner = Layer::createPixelLayer("in", testImage(300, 300).mirrored(true, true), l->offset + QPoint(30, 30));
                inner->blend = BlendMode::Multiply;
                g->children.push_back(l);
                g->children.push_back(inner);
                root->children.push_back(g);
                continue;
            }
            root->children.push_back(l);
        }
        QImage cpu(W, H, QImage::Format_ARGB32_Premultiplied), gpu = cpu;
        cpu.fill(Qt::transparent);
        gpu.fill(Qt::transparent);
        QElapsedTimer t;
        GpuCompute::setDisabled(true);
        t.start();
        Compositor::render(*root, cpu, cpu.rect());
        const qint64 cpuMs = t.elapsed();
        GpuCompute::setDisabled(false);
        const int jobs = GpuCompute::jobsDone();
        Compositor::render(*root, gpu, gpu.rect()); // first: sends the layers
        t.start();
        Compositor::render(*root, gpu, gpu.rect()); // again: layers already on the card
        const qint64 gpuMs = t.elapsed();
        int maxDiff;
        double mean;
        compare(cpu, gpu, maxDiff, mean);
        const bool ok = maxDiff <= 2 && mean <= 0.05 && ranOnCard(jobs);
        if (!ok)
            ++failures;
        out << (ok ? "ok   " : "FAIL ") << "composite round " << round << " (" << root->children.size() << " layers): max diff "
            << maxDiff << ", mean " << QString::number(mean, 'f', 4) << ", processor " << cpuMs << " ms, graphics card " << gpuMs
            << " ms\n";
        out.flush();
    }
}

// Mesh warp: a bent grid, including a fold where the picture overlaps itself.
void checkWarp(const QString& name, bool fold)
{
    const QImage src = testImage(2400, 1600);
    WarpMesh::Grid g = WarpMesh::fromQuad(QPolygonF({QPointF(100, 80), QPointF(2300, 40), QPointF(2350, 1700), QPointF(60, 1580)}));
    g[5] += QPointF(300, 200);
    g[6] += QPointF(-150, 260);
    g[9] += QPointF(120, -180);
    if (fold)
        g[10] += QPointF(-1400, -900);
    QElapsedTimer t;
    QPoint oc, og;
    GpuCompute::setDisabled(true);
    t.start();
    const QImage cpu = WarpMesh::render(src, g, QRect(), &oc);
    const qint64 cpuMs = t.elapsed();
    GpuCompute::setDisabled(false);
    const int jobs = GpuCompute::jobsDone();
    t.start();
    const QImage gpu = WarpMesh::render(src, g, QRect(), &og);
    const qint64 gpuMs = t.elapsed();
    int maxDiff = 999;
    double mean = 99;
    if (cpu.size() == gpu.size() && oc == og)
        compare(cpu, gpu, maxDiff, mean);
    // (Overlapping pixels can pick a different but equally opaque triangle: allow a few.)
    const bool ok = (fold ? mean <= 0.05 : maxDiff <= 2 && mean <= 0.01) && ranOnCard(jobs);
    if (!ok)
        ++failures;
    out << (ok ? "ok   " : "FAIL ") << "mesh warp " << name << ": max diff " << maxDiff << ", mean " << QString::number(mean, 'f', 4)
        << ", processor " << cpuMs << " ms, graphics card " << gpuMs << " ms\n";
    out.flush();
}

// Camera Raw develop: several setting groups, preview scale and offsets.
void checkRaw(const QString& name, const QJsonObject& params, double scale = 1.0, QPoint off = {}, int tolMax = 3)
{
    const QImage src = testImage(1500, 1000);
    const QSize doc(int(1500 / scale), int(1000 / scale));
    QElapsedTimer t;
    GpuCompute::setDisabled(true);
    t.start();
    const QImage cpu = CameraRaw::develop(src, params, scale, off, doc);
    const qint64 cpuMs = t.elapsed();
    GpuCompute::setDisabled(false);
    t.start();
    const QImage gpu = CameraRaw::developOnGpu(src, params, scale, off, doc);
    const qint64 gpuMs = t.elapsed();
    int maxDiff = 999;
    double mean = 99;
    if (!gpu.isNull())
        compare(cpu, gpu, maxDiff, mean);
    else
        out << "     (graphics card didn't run it: " << GpuCompute::lastError() << ")\n";
    const bool ok = maxDiff <= tolMax && mean <= 0.3;
    if (!ok)
        ++failures;
    out << (ok ? "ok   " : "FAIL ") << "cameraRaw " << name << ": max diff " << maxDiff << ", mean "
        << QString::number(mean, 'f', 3) << ", processor " << cpuMs << " ms, graphics card " << gpuMs << " ms\n";
    out.flush();
}
} // namespace

int main(int argc, char** argv)
{
    qputenv("PEP_GPU_FORCE", "1");
    if (qEnvironmentVariableIsSet("PEP_TIME_RAW")) {
        QApplication app(argc, argv);
        for (QSize sz : {QSize(1500, 1000), QSize(6000, 4000)}) {
            const QImage img = testImage(sz.width(), sz.height());
            const QJsonObject basic{{"exposure", 0.5}, {"contrast", 20}, {"highlights", -30}, {"shadows", 30}, {"vibrance", 20}};
            QJsonObject full = basic;
            for (auto kv : {std::pair<const char*, double>{"clarity", 25}, {"texture", 10}, {"dehaze", 10}, {"noise", 20},
                            {"sharpen", 40}, {"vignette", -20}, {"grain", 10}})
                full[kv.first] = kv.second;
            for (const QJsonObject& p : {basic, full}) {
                QElapsedTimer t;
                t.start();
                CameraRaw::develop(img, p);
                out << sz.width() << "x" << sz.height() << (p.size() > 5 ? " full " : " basic ") << t.elapsed() << " ms\n";
                out.flush();
            }
        }
        return 0;
    }
    if (argc > 1)
        qputenv("PEP_GPU_API", argv[1]);
    QApplication app(argc, argv);
    if (!GpuCompute::usable(1)) {
        out << "GPU CHECK SKIPPED: no graphics card usable for image work (" << Gpu::apiName(Gpu::activeApi()) << ")\n";
        return 0;
    }
    out << "Graphics: " << GpuCompute::describe() << "\n";
    // Warm-up (shader set-up isn't part of the timings).
    {
        QImage w = testImage(64, 64);
        GpuCompute::blur(w, 5);
    }
    checkComposite();
    check("gaussianBlur", {{"radius", 2.0}}, 2);
    check("gaussianBlur", {{"radius", 25.0}}, 2, 0.35); // (half-float rounding differs a little on Direct3D)
    check("radialBlur", {{"amount", 20.0}, {"method", 0}}, 3);
    check("radialBlur", {{"amount", 30.0}, {"method", 1}}, 3);
    check("surfaceBlur", {{"radius", 8.0}, {"threshold", 30.0}}, 3);
    check("fieldBlur", {}, 3);
    check("irisBlur", {}, 3);
    check("tiltShift", {}, 3);
    checkWarp("bent", false);
    checkWarp("folded", true);
    for (const char* k : {"temp", "exposure", "contrast", "vibrance", "dehaze", "lensVignette", "distortion"})
        checkRaw(QString("only ") + k, {{k, std::string(k) == "exposure" ? 0.6 : 30.0}});
    checkRaw("basic", {{"temp", 20}, {"tint", -10}, {"exposure", 0.5}, {"contrast", 20}, {"highlights", -30}, {"shadows", 30},
                       {"whites", 10}, {"blacks", -10}, {"vibrance", 20}, {"saturation", 10}});
    checkRaw("curve+mixer+grading", {{"curveHighlights", 30}, {"curveDarks", -20}, {"hue_red", 40}, {"sat_blue", -50},
                                     {"lum_green", 30}, {"sat_orange", 20}, {"gradeShadowHue", 220}, {"gradeShadowSat", 40},
                                     {"gradeHighHue", 40}, {"gradeHighSat", 30}, {"gradeMidLum", 10}, {"gradeBalance", 20}});
    checkRaw("clarity+dehaze+texture", {{"clarity", 40}, {"texture", 30}, {"dehaze", 25}});
    checkRaw("noise+sharpen", {{"noise", 40}, {"colorNoise", 50}, {"sharpen", 60}, {"sharpenMasking", 30}, {"sharpenDetail", 40}});
    checkRaw("optics+effects", {{"distortion", 30}, {"lensVignette", -40}, {"vignette", -30}, {"grain", 30}, {"grainSize", 40}});
    checkRaw("preview scale", {{"clarity", 30}, {"noise", 20}, {"sharpen", 40}, {"vignette", 25}, {"grain", 20}}, 0.37,
             QPoint(120, 80));
    out << (failures ? QString("GPU CHECK FAILED %1\n").arg(failures) : QString("GPU CHECK PASSED\n"));
    return failures ? 1 : 0;
}
