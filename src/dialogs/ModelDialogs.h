#pragma once

#include "../model/Model3d.h"
#include "../model/ModelDoc.h"
#include "../model/ModelRender.h"

#include <QColor>
#include <QDialog>
#include <QFont>
#include <QImage>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;

// Opening a 3D model: how big the textures get, which way is up, what to do about the texture layout.
class ModelOpenDialog : public QDialog {
    Q_OBJECT
public:
    // `program`: "blender" or "3dsmax" when that program is here and could work out more than we can; otherwise empty.
    ModelOpenDialog(const std::shared_ptr<Model3d>& model, const QString& fileName, const QString& program, QWidget* parent = nullptr);

    enum Layout { Keep, Missing, All }; // new layouts for: nothing, materials that need one, everything
    struct Choice {
        ModelDoc::Options options;
        int layout = Missing;
        bool tiles = false;
        int turn = 0; // 0 = as it is, 1 = Z points up in the file, 2 = the other way round
    };
    Choice choice() const;
    bool wantsProgram() const { return m_wantsProgram; }
    static Choice defaults(const Model3d& model); // for opening without asking
    static void turnModel(Model3d& model, int turn);

private:
    std::shared_ptr<Model3d> m_model;
    QLabel *m_picture, *m_memory;
    QComboBox *m_size, *m_up, *m_layout;
    QCheckBox *m_own, *m_tiles = nullptr;
    bool m_wantsProgram = false;
    ModelRender m_render;
    void updatePicture();
    void updateMemory();
};

// Writing the painted textures as files.
class ModelTexturesDialog : public QDialog {
    Q_OBJECT
public:
    ModelTexturesDialog(const QString& folder, int pictures, bool bump, bool packable, QWidget* parent = nullptr);
    QString folder() const;
    QString format() const; // "png", "jpg", "tga", "tif"
    int shrink() const; // 1, 2, 4
    bool normals() const; // a normal map from the bump map
    bool packed() const; // roughness and metal together in one picture

private:
    QLineEdit* m_folder;
    QComboBox *m_format, *m_size;
    QCheckBox *m_normals, *m_packed;
};

// Lettering for the model: gives a see-through picture of it.
class ModelTextDialog : public QDialog {
    Q_OBJECT
public:
    explicit ModelTextDialog(const QColor& color, QWidget* parent = nullptr);
    QImage picture() const;
    QString text() const;
    static QImage draw(const QString& text, QFont font, const QColor& color, int pixels = 220); // `pixels` = height of a line

protected:
    void resizeEvent(QResizeEvent* e) override;

private:
    class QPlainTextEdit* m_text;
    class QFontComboBox* m_font;
    QCheckBox *m_bold, *m_italic;
    class QPushButton* m_ink;
    QLabel* m_preview;
    QColor m_color;
    void update();
};
