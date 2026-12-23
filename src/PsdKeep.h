#pragma once

#include "Layer.h"

#include <QByteArray>
#include <QColor>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QRect>
#include <QSize>
#include <QString>
#include <QStringList>

#include <memory>
#include <vector>

// The parts of a PSD file kept exactly as they were, so that saving puts them back. Every layer read
// from a PSD has its own record; the root layer's record holds what belongs to the whole file. Never
// changed after loading (copies of the layer share it).
struct PsdKeep {
    struct Block {
        QByteArray key;
        QByteArray data;
    };

    // ---- per layer
    std::vector<Block> misc;   // blocks we don't interpret (always written back)
    // Blocks we do interpret, together with what they were read as: written back only while the layer
    // still holds the same thing, otherwise the layer's current contents are written instead.
    std::vector<Block> text;
    std::shared_ptr<const TextData> textAs;
    std::vector<Block> adjustment;
    std::shared_ptr<const AdjustmentData> adjustmentAs;
    std::vector<Block> fill;   // SoCo / GdFl / PtFl, and a shape's vscg, vstk
    std::shared_ptr<const FillData> fillAs;
    std::vector<Block> origin; // vogk (live shape settings)
    std::shared_ptr<const ShapeData> shapeAs;
    std::shared_ptr<const VectorMask> vmaskAs;
    std::vector<Block> smart;
    std::shared_ptr<const SmartObjectData> smartAs;
    std::vector<Block> style;
    std::shared_ptr<const LayerStyle> styleAs;
    QPoint styleAt; // where the layer was (patterns in effects are placed on the canvas)
    std::vector<Block> artboard;
    QRect artboardAs;
    QColor artboardColorAs;
    std::vector<Block> states; // shmd (layer comps, animation)
    QString smartUid;          // embedded file of a smart object we can't draw
    int psdId = 0;             // lyid
    QPoint offset;             // where the layer was
    QSize docSize;             // canvas size when it was read
    double dpi = 72;           // resolution when it was read
    QByteArray pixels;         // checksum of the pixels, for blocks that only make sense with them
    std::shared_ptr<const PsdKeep> file; // the record of the file it came from

    // ---- whole file (root layer)
    struct Resource {
        int id = 0;
        QByteArray name;
        QByteArray data;
    };
    std::vector<Resource> resources;           // image resources we don't write ourselves (camera data, author...)
    std::vector<Block> global;                 // global layer blocks
    QHash<QString, Block> linked;              // embedded / linked smart object files as stored (key = block), by id
    QHash<QString, QByteArray> patterns;       // pattern entries as stored, by id
    std::shared_ptr<const QJsonObject> animAs; // the frame animation read from it
    QStringList lost;                          // plain notes: what this file held that can't be kept

    static QByteArray checksum(const QImage& img);
};
