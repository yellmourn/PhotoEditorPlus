#pragma once

// Image work on the graphics card with compute shaders (resources/shaders/*.comp).
// Every function returns false when it couldn't run (no card, too little graphics memory,
// card turned off in Preferences): the caller then does the same work with the processor.
// layerops and the gpucheck tool compare each one with the processor result.

#include <QImage>
#include <QString>

#include <functional>
#include <memory>
#include <vector>

namespace GpuCompute {

// True when image work of this size should go to the graphics card: the card is on, it can run
// compute shaders, Preferences > Performance > Advanced > Drawing Mode isn't Basic, and the
// image is big enough to be worth the trip (PEP_GPU_FORCE=1 sends even small ones, for checks).
bool usable(qint64 pixels);
// Turns the GPU image work off or on for this run (processor-only reference results in checks).
void setDisabled(bool off);
// Name of the graphics system and card used, for check logs.
QString describe();
// Why the last graphics-card job failed (for check logs).
QString lastError();
// How many graphics-card jobs have finished in this run (checks use it to see the card did the work).
int jobsDone();

// Box blur (radius, passes) or Gaussian (sigma) of an 8-bit premultiplied image, the same
// maths as Filters::util::blurF (three box passes for sigma > 3).
bool blur(QImage& img, double sigma);
// Blur whose strength changes across the picture (Blur Gallery, Lens Blur...): same results as
// the processor's variableBlur. radius has one value per pixel.
bool variableBlur(QImage& img, double maxRadius, const std::vector<float>& radius, double bokeh, double bokehRange);
// Filter > Blur > Radial Blur: kind 0 spin, 1 zoom; amount, centre (image pixels), quality samples.
bool radialBlur(QImage& img, int kind, double amount, double cx, double cy, int samples);
// Filter > Blur > Surface Blur: radius, threshold (0..255 levels).
bool surfaceBlur(QImage& img, int radius, double threshold);

// Mesh warp (WarpMesh::warpImage): triangles of 12 floats each (output x,y of the three corners
// relative to `out`, then the source x,y of the three corners), drawn into `out`, which must be
// cleared (ARGB32 premultiplied, same size as wanted).
bool meshWarp(const QImage& src, const std::vector<float>& triangles, QImage& out);

// Layer compositing (Compositor::render) for trees of pixel layers, groups, masks and clipping:
// steps has 16 ints per step (see composite.comp); images/masks are indexed by the steps
// (field 3 / field 9) and are kept on the card between calls, so only changed layers are sent.
struct CompositeInput {
    std::vector<qint32> steps;
    std::vector<const QImage*> images; // ARGB32 premultiplied
    std::vector<const QImage*> masks;  // Grayscale8 (may be null images: mask default only)
    QRect area;                         // part of the document to render
};
bool composite(const CompositeInput& in, QImage& target);

// A compute job: storage buffers, dispatches, one read-back at the end.
class Job
{
public:
    Job();
    ~Job();
    bool ok() const;
    // New storage buffer (bytes), optionally filled; returns its number or -1.
    int buffer(qint64 bytes, const void* initial = nullptr);
    // How a shader uses a buffer: must match the shader (readonly / writeonly / both).
    struct Use { int buffer; char mode; }; // 'r', 'w' or 'b'
    // Runs shader (":/shaders/<name>.comp.qsb") with these buffers bound at 0, 1, ... and the
    // parameter block after them; groups of 64 threads (x) times groupsY.
    void run(const QString& name, const std::vector<Use>& buffers, const void* params, int paramBytes, int groupsX,
             int groupsY = 1);
    // Groups for one thread per item (64 per group, spread over y past 65535 groups).
    static void groupsFor(qint64 items, int& gx, int& gy);
    // Finishes the job and copies a buffer back.
    bool read(int buffer, void* dst, qint64 bytes);

    struct Impl;

private:
    std::unique_ptr<Impl> d;
    friend bool composite(const CompositeInput& in, QImage& target);
};

} // namespace GpuCompute
