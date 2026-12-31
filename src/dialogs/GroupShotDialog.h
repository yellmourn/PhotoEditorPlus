#pragma once

#include "GroupShot.h"

#include <QAbstractScrollArea>
#include <QDialog>
#include <QFutureWatcher>
#include <QPixmap>

#include <functional>
#include <map>
#include <set>
#include <tuple>
#include <vector>

class MaskCanvas;
class QCheckBox;
class QLabel;
class QPushButton;
class QSlider;

// The faces: a row for every person, a column for every photo.
class FaceTable : public QAbstractScrollArea
{
    Q_OBJECT
public:
    struct Cell {
        QPixmap picture;        // null = not in this photo
        QString words, tip;
        bool best = false, warn = false, bad = false;
    };
    explicit FaceTable(QWidget* parent = nullptr);
    void setPhotos(const std::vector<QPixmap>& photos, const QStringList& names, int mainPhoto);
    void setRows(std::vector<std::vector<Cell>> rows, const std::vector<int>& chosen);
    void setCurrent(int person);
    int current() const { return m_current; }
    QRect cellRect(int person, int photo) const; // in the viewport
    QRect headRect(int photo) const;
    static int widthFor(int photos);

signals:
    void picked(int person, int photo);
    void currentChanged(int person);
    void mainPicked(int photo);
    void leaveOut(int photo);

protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override { ranges(); }
    void mousePressEvent(QMouseEvent* e) override;
    void contextMenuEvent(QContextMenuEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;
    bool viewportEvent(QEvent* e) override;

private:
    void ranges();
    bool at(const QPoint& p, int* person, int* photo) const; // person -1 = the photos at the top
    std::vector<QPixmap> m_photos;
    QStringList m_names;
    std::vector<std::vector<Cell>> m_rows;
    std::vector<int> m_chosen;
    int m_main = 0, m_current = -1;
};

// File > Automate > Best Faces for Group Photo: several shots of the same people, and the best face of each in one photo.
class GroupShotDialog : public QDialog
{
    Q_OBJECT
public:
    struct Photo {
        QString path, name;
        QImage image;           // ARGB32 premultiplied
    };
    // `find`: where the faces of a photo are; empty = this has to be done by hand. *why says what went wrong.
    using Finder = std::function<std::vector<GroupShot::Face>(const Photo& photo, QString* why)>;
    using Loader = std::function<Photo(const QString& path, QString* why)>;
    GroupShotDialog(const Loader& load, const Finder& find, QWidget* parent = nullptr);
    ~GroupShotDialog() override;

    // Opens photos and looks for the faces in them, with a progress window. False when fewer than two are there afterwards.
    bool addPhotos(const QStringList& files);
    void pickBest();                        // for everybody
    void pick(int person, int photo);
    void setMain(int photo);
    void markFace(const QRectF& box);       // in the main photo
    void waitForTest();

    struct Part {
        QString name;
        GroupShot::Swap swap;
    };
    int mainPhoto() const { return m_main; }
    const std::vector<Photo>& photos() const { return m_photos; }
    std::vector<Part> parts();              // the faces that come from other photos
    int people() const { return int(m_people.size()); }
    int chosen(int person) const { return m_chosen[size_t(person)]; }
    FaceTable* table() const { return m_table; }
    MaskCanvas* canvas() const { return m_canvas; }
    static constexpr int kMostPhotos = 12;

private:
    using Key = std::tuple<int, int, int, int, bool>; // person, photo, main photo, area, colors
    struct Job {
        Key key;
        QImage main, other;
        GroupShot::Face face, there;
        std::vector<GroupShot::Face> others, othersThere;
        QTransform camera;
        GroupShot::Options options;
    };
    Key key(int person, int photo) const;
    bool possible(int person, int photo) const;
    Job job(int person, int photo) const;
    static GroupShot::Swap work(const Job& j);
    void leaveOut(int photo);
    void again();       // the people and the camera's movements anew
    void newMain();
    void startWork();   // the next face that is chosen but not worked out yet
    void showResult();
    void fillTable();
    void select(int person);
    void updateState();
    void paintCanvas(QPainter& p);
    const GroupShot::Face* faceOf(int person, int photo) const;

    Loader m_load;
    Finder m_find;
    std::vector<Photo> m_photos;
    std::vector<GroupShot::Shot> m_shots;
    std::vector<GroupShot::Person> m_people;
    std::vector<QTransform> m_camera;       // from each photo to the main one
    std::vector<int> m_chosen, m_area;      // for each person
    std::map<Key, GroupShot::Swap> m_done;
    QFutureWatcher<GroupShot::Swap> m_watch;
    Key m_working;
    int m_main = 0;
    bool m_marking = false, m_filling = false;
    QPointF m_from, m_to;
    bool m_drawing = false;

    FaceTable* m_table;
    MaskCanvas* m_canvas;
    QLabel *m_state, *m_who;
    QSlider* m_around;
    QCheckBox* m_colors;
    QPushButton *m_ok, *m_mark, *m_bestButton, *m_compare, *m_back;
};
