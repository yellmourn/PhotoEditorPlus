#pragma once

#include "SpriteSheet.h"
#include "TextureSet.h"
#include "dialogs/PreviewDialog.h"

#include <QMutex>

// Filter > 3D > Texture Set: one photo of a surface becomes every picture a game or 3D program needs.
class TextureSetDialog : public PreviewDialog
{
    Q_OBJECT
public:
    explicit TextureSetDialog(const QImage& photo, QWidget* parent = nullptr);
    TextureSet::Maps result() const; // full size
    QString program() const { return text("program"); }
    bool wantsFiles() const { return num("goal") == 0; } // otherwise a new document with a layer for each

private:
    QImage m_photo, m_small;
    QLabel* m_note = nullptr;
    struct Kept {
        QMutex lock;
        QJsonObject key;
        TextureSet::Maps maps;
    };
    std::shared_ptr<Kept> m_kept = std::make_shared<Kept>();
};

// File > Automate > Sprite Sheet: many pictures on one sheet, with a list of where each one is.
class SpritePackDialog : public PreviewDialog
{
    Q_OBJECT
public:
    // What there is to choose from ("Layers", "Animation frames"...); files can always be added.
    using Source = std::pair<QString, std::vector<SpriteSheet::Sprite>>;
    explicit SpritePackDialog(const std::vector<Source>& sources, QWidget* parent = nullptr);
    void addFiles(const QStringList& files);
    SpriteSheet::Sheet result() const;
    QString listFormat() const { return text("list") == "none" ? QString() : text("list"); }
    bool wantsFile() const { return num("goal") == 0; }

private:
    static bool withAnimations(const std::vector<Source>& sources);
    const std::vector<SpriteSheet::Sprite>& sprites() const;
    std::vector<Source> m_sources;
    QWidget *m_columns = nullptr, *m_trim = nullptr;
    QLabel* m_note = nullptr;
};

// File > Automate > Split Sprite Sheet: every picture of a sheet on its own again.
class SpriteSplitDialog : public PreviewDialog
{
    Q_OBJECT
public:
    explicit SpriteSplitDialog(const QImage& sheet, QWidget* parent = nullptr);
    std::vector<QImage> result() const;
    std::vector<std::vector<QImage>> animations() const; // for Sprites: the pictures of each one
    enum Goal { Layers, Frames, Files, Sprites };
    Goal goal() const { return Goal(int(num("goal"))); }
    double frameTime() const { return 1.0 / std::max(1.0, num("speed")); }

private:
    static std::vector<QRect> parts(const QImage& sheet, const QJsonObject& s);
    QImage picture() const;
    QImage m_sheet, m_clear; // as it is, and without its background color
    QWidget *m_grid = nullptr, *m_size = nullptr, *m_number = nullptr, *m_auto = nullptr, *m_anim = nullptr, *m_rows = nullptr;
    QLabel* m_note = nullptr;
};
