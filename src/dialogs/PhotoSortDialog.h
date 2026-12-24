#pragma once

#include "PhotoSort.h"

#include <QAbstractScrollArea>
#include <QDialog>
#include <QHash>
#include <QPixmap>

#include <memory>
#include <atomic>

class QCheckBox;
class QLabel;
class QProgressBar;
class QPushButton;
class QSlider;
class QSpinBox;
class QThreadPool;

// The photos in rows, one row for each group of similar ones.
class ShootView : public QAbstractScrollArea
{
    Q_OBJECT
public:
    explicit ShootView(QWidget* parent = nullptr);
    void setShots(std::vector<PhotoSort::Shot>* shots) { m_shots = shots; layoutCells(); }
    void setPicture(const QString& path, const QImage& img);
    void layoutCells();
    int current() const { return m_current; }

signals:
    void currentChanged(int index);
    void verdictChanged();

protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override { layoutCells(); }
    void mousePressEvent(QMouseEvent* e) override;
    void mouseDoubleClickEvent(QMouseEvent* e) override { mousePressEvent(e); }
    void keyPressEvent(QKeyEvent* e) override;

private:
    int at(const QPoint& p) const;
    void select(int i);
    std::vector<PhotoSort::Shot>* m_shots = nullptr;
    std::vector<QRect> m_cells;   // content coordinates
    std::vector<QRect> m_rows;    // around groups of several
    QHash<QString, QPixmap> m_pictures;
    int m_current = -1;
};

// File > Automate > Sort a Photo Shoot.
class PhotoSortDialog : public QDialog
{
    Q_OBJECT
public:
    explicit PhotoSortDialog(QWidget* parent = nullptr);
    ~PhotoSortDialog() override;
    void setPhotos(const QStringList& files);
    QStringList chosen(int verdict) const;     // 1 keep, -1 leave out
    bool wantsOpen() const { return m_open; }  // after Accepted: open the ones to keep
    const std::vector<PhotoSort::Shot>& shots() const { return m_shots; }
    void waitForTest();

private:
    void judge();
    void next();                               // faces of the next photo
    void got(int round, PhotoSort::Shot s, const QImage& img);
    void count();
    void showCurrent(int i);
    void applyMarks();

    std::vector<PhotoSort::Shot> m_shots;
    QHash<QString, int> m_byHand;              // verdicts the person gave
    ShootView* m_view;
    QLabel *m_big, *m_text, *m_state;
    QSlider *m_blur, *m_alike;
    QSpinBox* m_keep;
    QCheckBox *m_eyes, *m_exposure, *m_similar;
    QProgressBar* m_progress;
    QPushButton *m_mark, *m_openBest;
    QThreadPool* m_pool;
    std::shared_ptr<std::atomic<int>> m_round;
    std::vector<std::pair<PhotoSort::Shot, QImage>> m_waiting; // for the face finder
    int m_total = 0, m_job = -1;
    bool m_faces = false, m_open = false;
};
