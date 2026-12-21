// Compares the graphics-card versions of image work with the processor versions, and times both.
// usage: gpucheck [api]   (api: d3d11, d3d12, vulkan, opengl; default Automatic)
// Prints one line per check and "GPU CHECK PASSED" / "GPU CHECK FAILED n" at the end.
// Exit code 0 also when no graphics card is usable (prints "GPU CHECK SKIPPED").

#include "Filters.h"
#include "gpu/GpuCompute.h"
#include "gpu/GpuDevice.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>

#include <cmath>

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
    t.start();
    Filters::run(id, gpu, params, ctx);
    const qint64 gpuMs = t.elapsed();
    int maxDiff;
    double mean;
    compare(cpu, gpu, maxDiff, mean);
    const bool ok = maxDiff <= tolMax && mean <= tolMean && cpu != src;
    if (!ok)
        ++failures;
    out << (ok ? "ok   " : "FAIL ") << id << " " << QString::fromUtf8(QJsonDocument(params).toJson(QJsonDocument::Compact))
        << ": max diff " << maxDiff << ", mean " << QString::number(mean, 'f', 3) << ", processor " << cpuMs
        << " ms, graphics card " << gpuMs << " ms\n";
    out.flush();
}
} // namespace

int main(int argc, char** argv)
{
    qputenv("PEP_GPU_FORCE", "1");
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
    check("gaussianBlur", {{"radius", 2.0}}, 2);
    check("gaussianBlur", {{"radius", 25.0}}, 2);
    check("radialBlur", {{"amount", 20.0}, {"method", 0}}, 3);
    check("radialBlur", {{"amount", 30.0}, {"method", 1}}, 3);
    check("surfaceBlur", {{"radius", 8.0}, {"threshold", 30.0}}, 3);
    check("fieldBlur", {}, 3);
    check("irisBlur", {}, 3);
    check("tiltShift", {}, 3);
    out << (failures ? QString("GPU CHECK FAILED %1\n").arg(failures) : QString("GPU CHECK PASSED\n"));
    return failures ? 1 : 0;
}
