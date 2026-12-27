#include "Script.h"
#include "SafeFile.h"

#include "Adjustments.h"
#include "AtnImport.h"
#include "Channels.h"
#include "CrashLog.h"
#include "Document.h"
#include "HighBit.h"
#include "ImageOps.h"
#include "Layer.h"
#include "LayerTransform.h"
#include "Resample.h"
#include "SelectOps.h"
#include "SmartObject.h"
#include "TextEngine.h"
#include "VectorPath.h"
#include "tools/TextTool.h"
#include "tools/Tool.h"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QInputDialog>
#include <QJSEngine>
#include <QJSValueIterator>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QPointer>
#include <QMetaMethod>
#include <QPainter>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QThread>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
// Stops a script that runs too long while Esc is held (the window can't react by itself meanwhile).
class EscWatcher : public QThread
{
public:
    explicit EscWatcher(QJSEngine* e) : m_engine(e) { start(); }
    ~EscWatcher() override
    {
        m_quit = true;
        wait();
    }
    std::atomic<bool> hit{false};
    std::atomic<bool> paused{false}; // a window of the script is open: Esc closes that instead

protected:
    void run() override
    {
#ifdef Q_OS_WIN
        while (!m_quit) {
            DWORD pid = 0;
            GetWindowThreadProcessId(GetForegroundWindow(), &pid);
            if (!paused && pid == GetCurrentProcessId() && (GetAsyncKeyState(VK_ESCAPE) & 0x8000)) {
                hit = true;
                m_engine->setInterrupted(true);
                return;
            }
            msleep(60);
        }
#endif
    }

private:
    QJSEngine* m_engine;
    std::atomic<bool> m_quit{false};
};

const char* kindName(const Layer* l)
{
    if (l->text)
        return "TEXT";
    if (l->smart)
        return "SMARTOBJECT";
    if (l->shape)
        return "SOLIDFILL";
    if (l->fill)
        return l->fill->type == FillData::Solid ? "SOLIDFILL" : l->fill->type == FillData::Gradient ? "GRADIENTFILL" : "PATTERNFILL";
    if (l->adjustment)
        switch (l->adjustment->kind) {
        case AdjKind::BrightnessContrast: return "BRIGHTNESSCONTRAST";
        case AdjKind::Levels: return "LEVELS";
        case AdjKind::Curves: return "CURVES";
        case AdjKind::Exposure: return "EXPOSURE";
        case AdjKind::Vibrance: return "VIBRANCE";
        case AdjKind::HueSaturation: return "HUESATURATION";
        case AdjKind::ColorBalance: return "COLORBALANCE";
        case AdjKind::BlackWhite: return "BLACKANDWHITE";
        case AdjKind::PhotoFilter: return "PHOTOFILTER";
        case AdjKind::ChannelMixer: return "CHANNELMIXER";
        case AdjKind::Invert: return "INVERSION";
        case AdjKind::Posterize: return "POSTERIZE";
        case AdjKind::Threshold: return "THRESHOLD";
        case AdjKind::GradientMap: return "GRADIENTMAP";
        case AdjKind::SelectiveColor: return "SELECTIVECOLOR";
        case AdjKind::ColorLookup: return "COLORLOOKUP";
        default: return "NORMAL";
        }
    return "NORMAL";
}
} // namespace

// The functions dom.js calls. Problems become script errors the script can catch.
class ScriptHost : public QObject
{
    Q_OBJECT
public:
    ScriptHost(QJSEngine* engine, const Script::App& app, const QString& path, EscWatcher* esc)
        : m_engine(engine), m_app(app), m_path(path), m_esc(esc)
    {
        m_timer.start();
    }
    QString logText;
    mutable QString problem;
    int idFor(Document* d) { return idOf(d); }
    void finish(const QString& title, bool keep);

    // ---- pixels, for plug-ins (Bridge). A layer "" is the whole picture; places are pixels of the document.
    Q_INVOKABLE QVariant pixels(int doc, const QString& layer, const QVariantList& box);
    Q_INVOKABLE void setPixels(int doc, const QString& layer, const QImage& img, int x, int y);
    Q_INVOKABLE void paint(int doc, const QString& layer, const QImage& img, int x, int y, double opacity);
    Q_INVOKABLE QString addPixels(int doc, const QString& name, const QImage& img, int x, int y);
    Q_INVOKABLE QVariant selection(int doc);
    Q_INVOKABLE void setSelection(int doc, const QVariant& mask);
    Q_INVOKABLE QVariant mask(int doc, const QString& layer);
    Q_INVOKABLE void setMask(int doc, const QString& layer, const QVariant& mask);
    Q_INVOKABLE void hold(int doc);
    Q_INVOKABLE void letGo(int doc, const QString& title, bool keep);

    // ---- program
    Q_INVOKABLE QString version() const { return APP_VERSION; }
    Q_INVOKABLE QString scriptPath() const { return m_path; }
    Q_INVOKABLE void log(const QString& s, bool line) { logText += s + (line ? "\n" : ""); }
    Q_INVOKABLE void beep() { QApplication::beep(); }
    Q_INVOKABLE void breathe() { QApplication::processEvents(QEventLoop::ExcludeUserInputEvents); }
    Q_INVOKABLE void sleep(double ms) { QThread::msleep(static_cast<unsigned long>(std::clamp(ms, 0.0, 60000.0))); }
    Q_INVOKABLE double timer() { return double(m_timer.nsecsElapsed()) / 1000.0; }
    Q_INVOKABLE QString color(bool fg) { return m_app.color(fg).name().mid(1).toUpper(); }
    Q_INVOKABLE void setColor(bool fg, const QString& hex) { m_app.setColor(fg, QColor("#" + hex)); }
    Q_INVOKABLE void menu(const QString& id) { play({"menu", id, id.section('/', -1), {}, true, false}); }
    Q_INVOKABLE void playAction(const QString& set, const QString& action) { check(m_app.playAction(set, action)); }
    Q_INVOKABLE void event(const QString& name, const QVariantMap& settings);
    Q_INVOKABLE QVariantList fonts() const;

    // ---- questions
    Q_INVOKABLE void alert(const QString& text, const QString& title);
    Q_INVOKABLE bool confirm(const QString& text, bool noDefault, const QString& title);
    Q_INVOKABLE QVariant prompt(const QString& text, const QString& def, const QString& title);
    Q_INVOKABLE QVariantList askFiles(const QString& title, const QString& filter, bool several);
    Q_INVOKABLE QString askSave(const QString& title, const QString& start);
    Q_INVOKABLE QString askFolder(const QString& title, const QString& start);

    // ---- files
    Q_INVOKABLE QString fullPath(const QString& p) const;
    Q_INVOKABLE QVariantMap fileInfo(const QString& p) const;
    Q_INVOKABLE QVariant readFile(const QString& p) const;
    Q_INVOKABLE bool writeFile(const QString& p, const QString& text);
    Q_INVOKABLE bool removeFile(const QString& p) { return QFileInfo(p).isFile() && QFile::remove(p); }
    Q_INVOKABLE bool renameFile(const QString& a, const QString& b) { return QFile::rename(a, b); }
    Q_INVOKABLE bool copyFile(const QString& a, const QString& b);
    Q_INVOKABLE bool makeFolder(const QString& p) { return QDir().mkpath(p); }
    Q_INVOKABLE bool removeFolder(const QString& p) { return QDir().rmdir(p); } // only an empty one
    Q_INVOKABLE QVariantList listFolder(const QString& p) const;
    Q_INVOKABLE QString place(const QString& which) const;
    Q_INVOKABLE QString readScript(const QString& p);

    // ---- documents
    Q_INVOKABLE QVariantList documents();
    Q_INVOKABLE int active();
    Q_INVOKABLE void activate(int id);
    Q_INVOKABLE int open(const QString& path);
    Q_INVOKABLE int newDocument(const QVariantMap& a);
    Q_INVOKABLE QVariantMap doc(int id);
    Q_INVOKABLE QVariant docOp(int id, const QString& op, const QVariantMap& a);
    Q_INVOKABLE void selectionOp(int id, const QString& op, const QVariantMap& a);

    // ---- layers
    Q_INVOKABLE QVariantList children(int doc, const QString& group);
    Q_INVOKABLE QString addLayer(int doc, const QString& group, bool asGroup);
    Q_INVOKABLE QVariantMap layer(int doc, const QString& id);
    Q_INVOKABLE void setLayer(int doc, const QString& id, const QString& key, const QVariant& v);
    Q_INVOKABLE QString layerOp(int doc, const QString& id, const QString& op, const QVariantMap& a);

private:
    void fail(const QString& why) const
    {
        if (m_engine)
            m_engine->throwError(why);
        else if (problem.isEmpty())
            problem = why; // for Bridge::call
    }
    void check(const QString& why) const
    {
        if (!why.isEmpty())
            fail(why);
    }
    int idOf(Document* d);
    Document* find(int id);
    Layer* findLayer(Document* d, const QString& id) const;
    static QString key(const Layer* l) { return l ? QString::number(l->id()) : QString(); }
    void focus(Document* d, Layer* l = nullptr);
    void play(const ActionStep& s) { check(m_app.play(s)); }
    bool paintable(Layer* l, bool emptyToo = false);
    void setText(Document* d, Layer* l, const QString& key, const QVariant& v);

    QJSEngine* m_engine;
    const Script::App& m_app;
    QString m_path;
    EscWatcher* m_esc;
    QElapsedTimer m_timer;
    QHash<int, QPointer<Document>> m_docs;
    int m_nextDoc = 1;
    struct Suspended {
        int index = 0;
        QString name;
    };
    QHash<int, Suspended> m_suspended;
    QSet<int> m_held; // documents whose changes become one step

    struct Pause { // Esc belongs to the window that is open
        explicit Pause(EscWatcher* e) : w(e) { if (w) w->paused = true; QApplication::setOverrideCursor(Qt::ArrowCursor); }
        ~Pause() { if (w) w->paused = false; QApplication::restoreOverrideCursor(); }
        EscWatcher* w;
    };
};

// ------------------------------------------------------------------ program

void ScriptHost::event(const QString& name, const QVariantMap& settings)
{
    ActionStep st;
    if (name.isEmpty() || !Atn::mapEvent(name, settings, st)) {
        fail(QString("The recorded command \"%1\" isn't available in PhotoEditorPlus scripts.").arg(name));
        return;
    }
    if (st.type == "adjust") {
        Document* d = m_app.active();
        if (d && d->activeLayer())
            layerOp(idOf(d), key(d->activeLayer()), "adjust", {{"number", st.id.toInt()}, {"params", st.params.toVariantMap()}});
        else
            fail("No document is open.");
        return;
    }
    st.dialog = false;
    play(st);
}

QVariantList ScriptHost::fonts() const
{
    QVariantList out;
    for (const QString& f : QFontDatabase::families())
        for (const QString& s : QFontDatabase::styles(f))
            out << QVariantMap{{"name", QString(f).remove(' ') + (s == "Regular" || s == "Normal" ? QString() : "-" + QString(s).remove(' '))}, {"family", f}, {"style", s}};
    return out;
}

void ScriptHost::alert(const QString& text, const QString& title)
{
    if (m_app.alert) {
        m_app.alert(text);
        return;
    }
    Pause p(m_esc);
    QMessageBox::information(m_app.window, title.isEmpty() ? "Script" : title, text);
}

bool ScriptHost::confirm(const QString& text, bool noDefault, const QString& title)
{
    Pause p(m_esc);
    return QMessageBox::question(m_app.window, title.isEmpty() ? "Script" : title, text, QMessageBox::Yes | QMessageBox::No,
                                 noDefault ? QMessageBox::No : QMessageBox::Yes) == QMessageBox::Yes;
}

QVariant ScriptHost::prompt(const QString& text, const QString& def, const QString& title)
{
    Pause p(m_esc);
    bool ok = false;
    const QString s = QInputDialog::getText(m_app.window, title.isEmpty() ? "Script" : title, text, QLineEdit::Normal, def, &ok);
    return ok ? QVariant(s) : QVariant();
}

QVariantList ScriptHost::askFiles(const QString& title, const QString& filter, bool several)
{
    Pause p(m_esc);
    // "Images:*.psd;*.png,All files:*.*"
    QStringList f;
    for (const QString& part : filter.split(',', Qt::SkipEmptyParts))
        if (part.contains(':'))
            f << part.section(':', 0, 0).trimmed() + " (" + part.section(':', 1).trimmed().replace(';', ' ') + ")";
    if (f.isEmpty())
        f << "All files (*)";
    QStringList r;
    if (several)
        r = QFileDialog::getOpenFileNames(m_app.window, title, {}, f.join(";;"));
    else if (const QString one = QFileDialog::getOpenFileName(m_app.window, title, {}, f.join(";;")); !one.isEmpty())
        r << one;
    QVariantList out;
    for (const QString& s : r)
        out << s;
    return out;
}

QString ScriptHost::askSave(const QString& title, const QString& start)
{
    Pause p(m_esc);
    return QFileDialog::getSaveFileName(m_app.window, title, start);
}

QString ScriptHost::askFolder(const QString& title, const QString& start)
{
    Pause p(m_esc);
    return QFileDialog::getExistingDirectory(m_app.window, title, start);
}

// ------------------------------------------------------------------ files

QString ScriptHost::fullPath(const QString& p) const
{
    QString s = QDir::fromNativeSeparators(p);
    if (s == "~" || s.startsWith("~/"))
        s = QDir::homePath() + s.mid(1);
#ifdef Q_OS_WIN
    // "/c/folder" is how scripts write "C:/folder".
    static const QRegularExpression drive("^/([a-zA-Z])(/|$)");
    if (const auto m = drive.match(s); m.hasMatch())
        s = m.captured(1).toUpper() + ":/" + s.mid(m.capturedLength());
#endif
    if (QDir::isRelativePath(s))
        s = QDir(m_path.isEmpty() ? QDir::homePath() : QFileInfo(m_path).absolutePath()).filePath(s);
    return QDir::cleanPath(s);
}

QVariantMap ScriptHost::fileInfo(const QString& p) const
{
    const QFileInfo i(p);
    return {{"native", QDir::toNativeSeparators(p)}, {"name", i.fileName()}, {"folder", i.path()}, {"isFile", i.isFile()},
            {"isFolder", i.isDir()}, {"size", double(i.size())}, {"time", double(i.lastModified().toMSecsSinceEpoch())}};
}

QVariant ScriptHost::readFile(const QString& p) const
{
    QFile f(p);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(f.readAll()).remove(QChar(0xfeff));
}

bool ScriptHost::writeFile(const QString& p, const QString& text)
{
    return SafeFile::write(p, text.toUtf8());
}

bool ScriptHost::copyFile(const QString& a, const QString& b)
{
    if (QFileInfo(a) == QFileInfo(b) || !QFileInfo(a).isFile())
        return false;
    QFile::remove(b);
    return QFile::copy(a, b);
}

QVariantList ScriptHost::listFolder(const QString& p) const
{
    QVariantList out;
    for (const QFileInfo& i : QDir(p).entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
        out << QVariantMap{{"name", i.fileName()}, {"path", i.absoluteFilePath()}, {"isFolder", i.isDir()}};
    return out;
}

QString ScriptHost::place(const QString& which) const
{
    using S = QStandardPaths;
    if (which == "desktop")
        return S::writableLocation(S::DesktopLocation);
    if (which == "myDocuments")
        return S::writableLocation(S::DocumentsLocation);
    if (which == "temp")
        return QDir::tempPath();
    if (which == "userData")
        return S::writableLocation(S::GenericDataLocation);
    if (which == "startup")
        return QCoreApplication::applicationDirPath();
    return m_path.isEmpty() ? QDir::homePath() : QFileInfo(m_path).absolutePath();
}

QString ScriptHost::readScript(const QString& p)
{
    QFile f(p);
    if (!f.open(QIODevice::ReadOnly)) {
        fail("The script file can't be read: " + p);
        return {};
    }
    QString why;
    const QString code = Script::prepare(QString::fromUtf8(f.readAll()), QFileInfo(p).absolutePath(), &why);
    check(why);
    return code;
}

// ------------------------------------------------------------------ documents

int ScriptHost::idOf(Document* d)
{
    if (!d)
        return 0;
    for (auto it = m_docs.begin(); it != m_docs.end(); ++it)
        if (it.value() == d)
            return it.key();
    m_docs.insert(m_nextDoc, d);
    return m_nextDoc++;
}

Document* ScriptHost::find(int id)
{
    Document* d = m_docs.value(id);
    if (!d)
        fail("This document is closed.");
    return d;
}

QVariantList ScriptHost::documents()
{
    QVariantList out;
    for (Document* d : m_app.documents())
        out << idOf(d);
    return out;
}

int ScriptHost::active() { return idOf(m_app.active()); }

void ScriptHost::activate(int id)
{
    if (Document* d = find(id))
        m_app.activate(d);
}

int ScriptHost::open(const QString& path)
{
    QString why;
    Document* d = m_app.open(path, &why);
    if (!d)
        fail("Can't open " + QDir::toNativeSeparators(path) + (why.isEmpty() ? QString() : ": " + why));
    return idOf(d);
}

int ScriptHost::newDocument(const QVariantMap& a)
{
    const int w = a["w"].toInt(), h = a["h"].toInt();
    if (w < 1 || h < 1 || w > 300000 || h > 300000 || double(w) * h > 2e9) {
        fail("A document can't have that size.");
        return 0;
    }
    const int fill = a["fill"].toInt();
    Document* d = Document::createBlank(w, h, fill == 0 ? QColor(Qt::white) : fill == 1 ? m_app.color(false) : QColor(Qt::transparent),
                                        a["dpi"].toDouble(), a["name"].toString().isEmpty() ? QString("Untitled") : a["name"].toString());
    m_app.add(d);
    const int id = idOf(d);
    if (const int bits = a["bits"].toInt(); bits == 16 || bits == 32) {
        HighBit::convert(d, bits);
        d->commit("New");
    }
    if (const int mode = a["mode"].toInt(); mode != int(ColorMode::RGB))
        docOp(id, "mode", {{"mode", mode}});
    return id;
}

QVariantMap ScriptHost::doc(int id)
{
    Document* d = m_docs.value(id);
    if (!d)
        return {{"ok", false}};
    QVariantList guides, history, sel;
    for (const Guide& g : d->guides())
        guides << QVariant(QVariantList{g.vertical, g.pos});
    for (const auto& h : d->history())
        history << h.name;
    if (d->hasSelection()) {
        const QRect r = d->selectionBounds();
        sel = {r.left(), r.top(), r.left() + r.width(), r.top() + r.height()};
    }
    const ColorSetup cs = Channels::setup(d);
    return {{"ok", true}, {"name", d->displayName()}, {"path", d->filePath()}, {"saved", !d->isModified()}, {"width", d->width()},
            {"height", d->height()}, {"dpi", d->dpi()}, {"mode", int(cs.mode)}, {"bits", cs.depth}, {"active", key(d->activeLayer())},
            {"guides", guides}, {"history", history}, {"historyIndex", d->historyIndex()}, {"selection", sel}};
}

void ScriptHost::focus(Document* d, Layer* l)
{
    if (m_app.active() != d)
        m_app.activate(d);
    m_app.settle(d);
    if (l && d->activeLayer() != l)
        d->setActiveLayer(l);
}

QVariant ScriptHost::docOp(int id, const QString& op, const QVariantMap& a)
{
    Document* d = find(id);
    if (!d)
        return {};
    m_app.settle(d);
    const QColor bg = m_app.color(false);
    if (op == "activeLayer") {
        if (Layer* l = findLayer(d, a["id"].toString()))
            d->setActiveLayer(l);
    } else if (op == "saved") {
        d->setModified(!a["on"].toBool());
    } else if (op == "bits") {
        HighBit::convert(d, a["bits"].toInt());
        d->commit(QString("%1 Bits/Channel").arg(a["bits"].toInt()));
    } else if (op == "mode") {
        const ColorMode to = ColorMode(a["mode"].toInt());
        if (to == ColorMode::Bitmap || to == ColorMode::Indexed || to == ColorMode::Duotone) {
            fail("Scripts can change to Grayscale, RGB, CMYK and Lab only.");
        } else if (Channels::setup(d).mode != to) {
            QString why;
            if (!Channels::convertMode(d, to, nullptr, &why))
                fail(why.isEmpty() ? QString("The mode can't be changed.") : why);
        }
    } else if (op == "guide") {
        d->addGuide(a["vertical"].toBool(), a["at"].toDouble());
    } else if (op == "history") {
        d->jumpToHistory(a["index"].toInt());
    } else if (op == "save" || op == "saveAs") {
        const QString path = op == "save" ? d->filePath() : a["path"].toString();
        if (path.isEmpty()) {
            fail("The document has no file yet. Use saveAs.");
            return {};
        }
        QString why;
        // Only a layered file that isn't a copy becomes the document's own file.
        const bool copy = op == "saveAs" && a["copy"].toBool();
        if (!d->save(path, op == "save" ? 92 : a["quality"].toInt(), &why, copy))
            fail("Can't save " + QDir::toNativeSeparators(path) + ": " + why);
    } else if (op == "close") {
        m_docs.remove(id);
        m_app.close(d, a["how"].toInt());
    } else if (op == "duplicate") {
        Document* copy = Document::fromState(d->currentState(), a["name"].toString().isEmpty() ? d->displayName() + " copy" : a["name"].toString(), nullptr);
        if (d->hasPages())
            copy->takeExtras(*d);
        if (a["merged"].toBool())
            copy->flatten();
        m_app.add(copy);
        return idOf(copy);
    } else if (op == "flatten") {
        d->flatten();
    } else if (op == "mergeVisible") {
        d->mergeVisible();
    } else if (op == "imageSize") {
        const QSize s(a["w"].toInt(), a["h"].toInt());
        const int method = a["method"].toInt();
        if (s.width() < 1 || s.height() < 1 || s.width() > 300000 || s.height() > 300000) {
            fail("The image can't have that size.");
            return {};
        }
        if (method == 0 || s == d->size()) {
            if (a["dpi"].toDouble() > 0)
                ImageOps::changeResolution(d, a["dpi"].toDouble());
            return {};
        }
        using namespace Resample;
        static const int methods[] = {Automatic, Nearest, Bilinear, Bicubic, BicubicSharper, BicubicSmoother, Automatic, Automatic, PreserveDetails, PreserveDetails};
        ImageOps::ResizeOptions o;
        o.method = methods[std::clamp(method, 0, 9)];
        o.dpi = a["dpi"].toDouble();
        ImageOps::resizeImage(d, s, o);
    } else if (op == "canvasSize") {
        const int an = std::clamp(a["anchor"].toInt(), 0, 8);
        const QSize s(std::clamp(a["w"].toInt(), 1, 300000), std::clamp(a["h"].toInt(), 1, 300000));
        const int dx = s.width() - d->width(), dy = s.height() - d->height();
        ImageOps::crop(d, QRect(QPoint(-(dx * (an % 3)) / 2, -(dy * (an / 3)) / 2), s), true, bg, "Canvas Size");
    } else if (op == "crop") {
        const QRect r = QRect(QPoint(int(std::lround(a["l"].toDouble())), int(std::lround(a["t"].toDouble()))),
                              QPoint(int(std::lround(a["r"].toDouble())) - 1, int(std::lround(a["b"].toDouble())) - 1));
        if (r.width() < 1 || r.height() < 1) {
            fail("The crop area is empty.");
            return {};
        }
        if (const double angle = a["angle"].toDouble(); std::fabs(angle) > 1e-6) {
            QTransform t;
            const QPointF c = QRectF(r).center();
            t.translate(c.x(), c.y());
            t.rotate(angle);
            t.translate(-c.x(), -c.y());
            const QRectF f(r);
            ImageOps::perspectiveCrop(d, t.map(QPolygonF({f.topLeft(), f.topRight(), f.bottomRight(), f.bottomLeft()})), r.size(), "Crop");
        } else {
            ImageOps::crop(d, r, true, bg);
        }
    } else if (op == "trim") {
        const QImage img = d->composite8().convertToFormat(QImage::Format_ARGB32);
        const int type = a["type"].toInt();
        const QRgb ref = type == 1 ? img.pixel(0, 0) : img.pixel(img.width() - 1, img.height() - 1);
        QRect keep;
        for (int y = 0; y < img.height(); ++y) {
            const QRgb* s = reinterpret_cast<const QRgb*>(img.constScanLine(y));
            int x0 = 0, x1 = img.width() - 1;
            auto empty = [&](QRgb p) { return type == 0 ? qAlpha(p) == 0 : p == ref; };
            while (x0 <= x1 && empty(s[x0]))
                ++x0;
            while (x1 > x0 && empty(s[x1]))
                --x1;
            if (x0 <= x1)
                keep |= QRect(QPoint(x0, y), QPoint(x1, y));
        }
        if (keep.isEmpty())
            return {};
        QRect r = img.rect();
        if (a["top"].toBool())
            r.setTop(keep.top());
        if (a["bottom"].toBool())
            r.setBottom(keep.bottom());
        if (a["left"].toBool())
            r.setLeft(keep.left());
        if (a["right"].toBool())
            r.setRight(keep.right());
        if (r != img.rect())
            ImageOps::crop(d, r, false, bg, "Trim");
    } else if (op == "revealAll") {
        QRect all(QPoint(0, 0), d->size());
        ImageOps::forEachLayer(d->root(), [&](Layer* l) {
            if (!l->isGroup && !l->isSpecial())
                all |= l->bounds();
        });
        if (all.size() != d->size())
            ImageOps::crop(d, all, false, bg, "Reveal All");
    } else if (op == "rotate") {
        const double v = std::fmod(a["angle"].toDouble(), 360.0);
        const double n = v > 180 ? v - 360 : v <= -180 ? v + 360 : v;
        if (std::fabs(n) < 1e-9)
            return {};
        if (std::fabs(std::fabs(n) - 90) < 1e-9 || std::fabs(n - 180) < 1e-9)
            ImageOps::rotateCanvas(d, int(std::lround(n)));
        else
            ImageOps::rotateCanvasArbitrary(d, n, false, bg);
    } else if (op == "flip") {
        ImageOps::flipCanvas(d, a["horizontal"].toBool());
    } else if (op == "paste") {
        focus(d);
        if (QApplication::clipboard()->image().isNull()) {
            fail("There is no picture on the clipboard.");
            return {};
        }
        play({"menu", a["into"].toBool() && d->hasSelection() ? "Edit/Paste Special/Paste Into" : "Edit/Paste", "Paste", {}, true, false});
        return key(d->activeLayer());
    } else if (op == "suspend") {
        m_suspended[id] = {d->historyIndex(), a["name"].toString()};
    } else if (op == "resume") {
        // Everything since suspend becomes one step.
        const Suspended s = m_suspended.take(id);
        if (int(d->history().size()) < Document::historyLimit()) // (else the oldest steps are already gone)
            d->joinHistorySince(s.index, s.name);
    } else {
        fail("document." + op);
    }
    return {};
}

void ScriptHost::selectionOp(int id, const QString& op, const QVariantMap& a)
{
    Document* d = find(id);
    if (!d)
        return;
    focus(d);
    const QImage sel = d->selection();
    if (op == "polygon") {
        QPainterPath path;
        QPolygonF poly;
        for (const QVariant& v : a["points"].toList()) {
            const QVariantList p = v.toList();
            poly << QPointF(p.value(0).toDouble(), p.value(1).toDouble());
        }
        path.addPolygon(poly);
        path.closeSubpath();
        QImage mask = Shapes::toSelection(path, d->size(), a["antiAlias"].toBool());
        if (a["feather"].toDouble() > 0)
            mask = SelectOps::feather(mask, a["feather"].toDouble());
        static const SelectionMode modes[] = {SelectionMode::New, SelectionMode::Add, SelectionMode::Subtract, SelectionMode::Intersect};
        d->setSelection(ToolUtil::combineSelection(sel, mask, modes[std::clamp(a["mode"].toInt(), 0, 3)]), "Selection");
        return;
    }
    if (op == "all") {
        d->selectAll();
        return;
    }
    if (op == "none") {
        d->deselect();
        return;
    }
    if (op == "copy" || op == "cut") {
        play({"menu", op == "cut" ? "Edit/Cut" : a["merged"].toBool() ? "Edit/Copy Merged" : "Edit/Copy", op, {}, true, false});
        return;
    }
    Layer* l = d->activeLayer();
    if (op == "fill" || op == "stroke" || op == "clear") {
        if (!paintable(l))
            return;
        if (op == "clear") {
            ImageOps::clearSelection(d, m_app.color(false));
            return;
        }
        QImage mask = sel;
        if (mask.isNull()) {
            mask = QImage(d->size(), QImage::Format_Grayscale8);
            mask.fill(255);
        }
        if (op == "stroke") {
            const int w = std::max(1, int(std::lround(a["width"].toDouble()))), where = a["where"].toInt();
            const int out = where == 0 ? 0 : where == 2 ? w : w / 2, in = w - out;
            const QImage big = out ? SelectOps::expand(mask, out) : mask, inner = in ? SelectOps::contract(mask, in) : mask;
            mask = big.copy();
            for (int y = 0; y < mask.height(); ++y) {
                uchar* m = mask.scanLine(y);
                const uchar* s = inner.constScanLine(y);
                for (int x = 0; x < mask.width(); ++x)
                    m[x] = uchar(std::max(0, m[x] - s[x]));
            }
            if (d->hasSelection()) { // the band may lie outside the selection
                d->setSelection(QImage(), {}, false);
            }
        }
        ToolUtil::ensureCoversCanvas(l, d->size());
        const QRgb c = QColor("#" + a["color"].toString()).rgb();
        ImageOps::fillLayerWith(l, mask, [c](int, int) { return c; }, a["opacity"].toDouble() / 100, a["mode"].toInt(), d);
        HighBit::adopt(l);
        if (op == "stroke" && !sel.isNull())
            d->setSelection(sel, {}, false);
        d->commit(op == "fill" ? "Fill" : "Stroke");
        return;
    }
    if (sel.isNull()) {
        fail("Nothing is selected.");
        return;
    }
    const double by = a["by"].toDouble();
    const int n = std::max(1, int(std::lround(by)));
    QImage out;
    if (op == "invert") {
        d->invertSelection();
        return;
    } else if (op == "expand") {
        out = SelectOps::expand(sel, n);
    } else if (op == "contract") {
        out = SelectOps::contract(sel, n);
    } else if (op == "feather") {
        out = SelectOps::feather(sel, by);
    } else if (op == "smooth") {
        out = SelectOps::smooth(sel, n);
    } else if (op == "border") {
        out = SelectOps::border(sel, n);
    } else if (op == "grow" || op == "similar") {
        out = SelectOps::growSimilar(SelectOps::samplingImage(d, false), sel, a["tolerance"].toInt(), op == "grow");
    } else if (op == "shift") {
        const QPoint s(int(std::lround(a["x"].toDouble())), int(std::lround(a["y"].toDouble())));
        out = sel.copy(QRect(-s, sel.size())); // (outside parts are black)
    } else {
        fail("selection." + op);
        return;
    }
    d->setSelection(out, "Selection");
}

// ------------------------------------------------------------------ layers

Layer* ScriptHost::findLayer(Document* d, const QString& id) const
{
    if (id.isEmpty())
        return d->root();
    Layer* l = d->findLayer(id.toULongLong());
    if (!l)
        fail("This layer is gone.");
    return l;
}

QVariantList ScriptHost::children(int doc, const QString& group)
{
    QVariantList out;
    if (Document* d = find(doc))
        if (Layer* g = findLayer(d, group))
            for (auto it = g->children.rbegin(); it != g->children.rend(); ++it) // scripts count from the top
                out << key(it->get());
    return out;
}

QString ScriptHost::addLayer(int doc, const QString& group, bool asGroup)
{
    Document* d = find(doc);
    Layer* g = d ? findLayer(d, group) : nullptr;
    if (!g)
        return {};
    m_app.settle(d);
    LayerPtr l;
    if (asGroup) {
        l = Layer::createGroup(d->nextLayerName("Group"));
    } else {
        QImage img(d->size(), QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        l = Layer::createPixelLayer(d->nextLayerName(), img, QPoint());
    }
    // Above the active layer when that one is in the same place, else on top.
    const Layer* act = d->activeLayer();
    g->addChild(l, act && act->parent == g ? act->indexInParent() + 1 : -1);
    d->setActiveLayer(l.get());
    d->commit(asGroup ? "New Group" : "New Layer");
    return key(l.get());
}

QVariantMap ScriptHost::layer(int doc, const QString& id)
{
    Document* d = find(doc);
    Layer* l = d ? findLayer(d, id) : nullptr;
    if (!l)
        return {};
    QRect r = l->contentBounds();
    if (!l->isGroup && !l->isSpecial() && !l->image.isNull() && !l->isBackground) {
        // Only what shows counts, not the layer's whole box.
        const QImage img = l->image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QRect used;
        for (int y = 0; y < img.height(); ++y) {
            const QRgb* s = reinterpret_cast<const QRgb*>(img.constScanLine(y));
            int x0 = 0, x1 = img.width() - 1;
            while (x0 <= x1 && !qAlpha(s[x0]))
                ++x0;
            while (x1 > x0 && !qAlpha(s[x1]))
                --x1;
            if (x0 <= x1)
                used |= QRect(QPoint(x0, y), QPoint(x1, y));
        }
        r = used.translated(l->offset);
    }
    QVariantMap m{{"name", l->name}, {"group", l->isGroup}, {"opacity", l->opacity * 100.0 / 255}, {"fillOpacity", l->fillOpacity * 100.0 / 255},
                  {"visible", l->visible}, {"locked", l->locks != 0}, {"clipped", l->clipped}, {"background", l->isBackground},
                  {"blend", int(l->blend)}, {"kind", kindName(l)}, {"parent", l->parent && l->parent != d->root() ? key(l->parent) : QString()},
                  {"index", l->indexInParent()},
                  {"bounds", r.isEmpty() ? QVariantList{0, 0, 0, 0} : QVariantList{r.left(), r.top(), r.left() + r.width(), r.top() + r.height()}}};
    if (l->text) {
        const TextData t = TextTool::currentData(l);
        const CharStyle c = t.styleAt(t.text.isEmpty() ? 0 : 1);
        const QPointF at = t.transform.map(QPointF(0, 0));
        m["text"] = QVariantMap{{"contents", t.text}, {"size", c.size}, {"font", QString(c.family).remove(' ') + (c.style == "Regular" ? QString() : "-" + QString(c.style).remove(' '))},
                                {"color", c.color.name().mid(1).toUpper()}, {"tracking", c.tracking}, {"leading", c.leading > 0 ? c.leading : c.size * 1.2},
                                {"useAutoLeading", c.leading <= 0}, {"fauxBold", c.fauxBold}, {"fauxItalic", c.fauxItalic}, {"horizontalScale", c.hScale},
                                {"verticalScale", c.vScale}, {"justification", t.paras.empty() ? 0 : t.para(0).align}, {"position", QVariantList{at.x(), at.y()}},
                                {"kind", t.boxText}, {"width", t.box.width()}, {"height", t.box.height()}, {"direction", t.vertical},
                                {"capitalization", c.allCaps ? 1 : c.smallCaps ? 2 : 0}};
    }
    return m;
}

void ScriptHost::setLayer(int doc, const QString& id, const QString& k, const QVariant& v)
{
    Document* d = find(doc);
    Layer* l = d ? findLayer(d, id) : nullptr;
    if (!l)
        return;
    m_app.settle(d);
    auto to255 = [&] { return int(std::lround(std::clamp(v.toDouble(), 0.0, 100.0) * 255 / 100)); };
    if (k == "name") {
        d->setLayerName(l, v.toString());
    } else if (k == "opacity") {
        d->setLayerOpacity(l, to255());
    } else if (k == "fillOpacity") {
        l->fillOpacity = decltype(l->fillOpacity)(to255());
        d->commit("Fill Opacity");
    } else if (k == "visible") {
        d->setLayerVisible(l, v.toBool());
    } else if (k == "locked") {
        l->locks = v.toBool() ? decltype(l->locks)(Layer::LockAll) : decltype(l->locks)(0);
        d->commit("Lock Layer");
    } else if (k == "clipped") {
        d->setLayerClipped(l, v.toBool());
    } else if (k == "blend") {
        d->setLayerBlendMode(l, BlendMode(std::clamp(v.toInt(), l->isGroup ? 0 : 1, int(BlendMode::Luminosity))));
    } else if (k == "background") {
        if (l->isBackground && !v.toBool()) {
            l->isBackground = false;
            if (l->name == "Background")
                l->name = "Layer 0";
            d->commit("Layer From Background");
        } else if (!l->isBackground && v.toBool()) {
            fail("A layer can't be made the Background by a script. Use flatten.");
        }
    }
}

bool ScriptHost::paintable(Layer* l, bool emptyToo)
{
    if (!l || l->isGroup || l->isSpecial() || (l->image.isNull() && !emptyToo))
        fail("This layer has no pixels of its own to change.");
    else if (l->text || l->shape || l->smart)
        fail(QString("\"%1\" is a type, shape or smart object layer. Call rasterize() on it first.").arg(l->name));
    else if (l->isLocked(Layer::LockPixels))
        fail(QString("\"%1\" is locked.").arg(l->name));
    else
        return true;
    return false;
}

void ScriptHost::setText(Document* d, Layer* l, const QString& k, const QVariant& v)
{
    if (!l->text) {
        fail("\"" + l->name + "\" is not a type layer.");
        return;
    }
    TextTool::modifyLayer(d, l, [&](TextData& t) {
        auto chars = [&](const std::function<void(CharStyle&)>& f) {
            f(t.typingStyle);
            t.applyChar(0, int(t.text.size()), f);
        };
        if (k == "contents") {
            t.replace(0, int(t.text.size()), v.toString());
            t.normalize();
        } else if (k == "size") {
            chars([&](CharStyle& c) { c.size = std::clamp(v.toDouble(), 0.1, 5000.0); });
        } else if (k == "color") {
            chars([&](CharStyle& c) { c.color = QColor("#" + v.toString()); });
        } else if (k == "font") {
            // A PostScript name ("Arial-BoldMT") or a family name.
            const QString want = QString(v.toString()).remove(' ').toLower();
            QString fam, sty;
            int best = 0;
            for (const QString& f : QFontDatabase::families()) {
                const QString ff = QString(f).remove(' ').toLower();
                if (!want.startsWith(ff))
                    continue;
                for (const QString& s : QFontDatabase::styles(f)) {
                    const QString rest = want.mid(ff.size()).remove('-').remove("mt").remove("ps"), ss = QString(s).remove(' ').toLower();
                    const bool plain = ss == "regular" || ss == "normal" || ss == "book" || ss == "roman";
                    const int score = int(ff.size()) * 10 + (rest == ss || (rest.isEmpty() && plain) ? 5 : plain ? 1 : 0);
                    if (score > best) {
                        best = score;
                        fam = f;
                        sty = s;
                    }
                }
            }
            if (fam.isEmpty()) { // kept by name, as Photoshop does with fonts that aren't there
                fam = v.toString().section('-', 0, 0);
                sty = "Regular";
            }
            chars([&](CharStyle& c) { c.family = fam; c.style = sty; c.psName.clear(); });
        } else if (k == "tracking") {
            chars([&](CharStyle& c) { c.tracking = v.toInt(); });
        } else if (k == "leading") {
            chars([&](CharStyle& c) { c.leading = v.toDouble(); });
        } else if (k == "useAutoLeading") {
            chars([&](CharStyle& c) { c.leading = v.toBool() ? 0 : c.leading > 0 ? c.leading : c.size * 1.2; });
        } else if (k == "fauxBold") {
            chars([&](CharStyle& c) { c.fauxBold = v.toBool(); });
        } else if (k == "fauxItalic") {
            chars([&](CharStyle& c) { c.fauxItalic = v.toBool(); });
        } else if (k == "horizontalScale") {
            chars([&](CharStyle& c) { c.hScale = v.toDouble(); });
        } else if (k == "verticalScale") {
            chars([&](CharStyle& c) { c.vScale = v.toDouble(); });
        } else if (k == "capitalization") {
            chars([&](CharStyle& c) { c.allCaps = v.toInt() == 1; c.smallCaps = v.toInt() == 2; });
        } else if (k == "justification") {
            t.applyPara(0, int(t.text.size()), [&](ParaStyle& p) { p.align = std::clamp(v.toInt(), 0, 6); });
        } else if (k == "position") {
            const QPointF now = t.transform.map(QPointF(0, 0)), to(v.toList().value(0).toDouble(), v.toList().value(1).toDouble());
            t.transform = t.transform * QTransform::fromTranslate(to.x() - now.x(), to.y() - now.y());
        } else if (k == "direction") {
            t.vertical = v.toBool();
        } else if (k == "kind") {
            if (v.toBool() && !t.boxText)
                t.box = QSizeF(std::max(100.0, d->width() * 0.5), std::max(60.0, d->height() * 0.5));
            t.boxText = v.toBool();
        } else if (k == "width" || k == "height") {
            t.boxText = true;
            t.box = k == "width" ? QSizeF(std::max(1.0, v.toDouble()), std::max(10.0, t.box.height())) : QSizeF(std::max(10.0, t.box.width()), std::max(1.0, v.toDouble()));
        }
    }, "Edit Type");
}

QString ScriptHost::layerOp(int docId, const QString& id, const QString& op, const QVariantMap& a)
{
    Document* d = find(docId);
    Layer* l = d ? findLayer(d, id) : nullptr;
    if (!l)
        return {};
    m_app.settle(d);
    if (op == "remove") {
        if (d->root()->children.size() == 1 && l->parent == d->root())
            fail("The last layer can't be deleted.");
        else
            d->deleteLayer(l);
    } else if (op == "duplicate") {
        Document* to = find(a["toDoc"].toInt());
        if (!to)
            return {};
        if (to == d)
            return key(d->duplicateLayer(l));
        LayerPtr copy = l->clone();
        copy->isBackground = false;
        if (copy->name == "Background")
            copy->name = to->nextLayerName();
        to->insertLayer(copy);
        to->commit("Duplicate Layer");
        return key(copy.get());
    } else if (op == "move") {
        Layer* to = findLayer(d, a["to"].toString());
        const QString where = a["where"].toString();
        if (!to || to == l)
            return {};
        Layer* parent = to;
        int index = int(to->children.size()); // on top
        if (where == "PLACEATEND" && (to->isGroup || to == d->root())) {
            index = to == d->root() && !to->children.empty() && to->children.front()->isBackground ? 1 : 0;
        } else if (to != d->root() && (where == "PLACEBEFORE" || where == "PLACEAFTER" || !to->isGroup)) {
            parent = to->parent;
            index = to->indexInParent() + (where == "PLACEAFTER" ? 0 : 1);
        }
        if (l->isBackground || l->isAncestorOf(parent) || parent == l)
            fail("The layer can't be moved there.");
        else
            d->moveLayer(l, parent, index);
    } else if (op == "translate" || op == "resize" || op == "rotate") {
        if (l->isBackground || l->isLocked(Layer::LockPosition)) {
            fail(QString("\"%1\" is locked in place.").arg(l->name));
            return {};
        }
        QTransform t;
        if (op == "translate") {
            t = QTransform::fromTranslate(std::lround(a["x"].toDouble()), std::lround(a["y"].toDouble()));
        } else {
            const QVariantList b = layer(docId, id)["bounds"].toList();
            const int an = std::clamp(a["anchor"].toInt(), 0, 8);
            const double x = b[0].toDouble() + (b[2].toDouble() - b[0].toDouble()) * (an % 3) / 2, y = b[1].toDouble() + (b[3].toDouble() - b[1].toDouble()) * (an / 3) / 2;
            t.translate(x, y);
            if (op == "resize") {
                if (a["w"].toDouble() == 0 || a["h"].toDouble() == 0) {
                    fail("The size can't be 0 %.");
                    return {};
                }
                t.scale(a["w"].toDouble() / 100, a["h"].toDouble() / 100);
            } else {
                t.rotate(a["angle"].toDouble());
            }
            t.translate(-x, -y);
        }
        LayerTransform::applyAll(d, LayerTransform::collect({l}), t, false);
        d->commit(op == "translate" ? "Move" : op == "resize" ? "Scale" : "Rotate");
    } else if (op == "merge") {
        focus(d, l);
        if (l->isGroup) {
            d->setSelectedLayers({l});
            return key(d->mergeSelectedLayers());
        }
        if (Layer* m = d->mergeDown(l))
            return key(m);
        fail("There is no layer below to merge with.");
    } else if (op == "rasterize") {
        focus(d, l);
        play({"menu", l->text ? "Layer/Rasterize/Type" : "Layer/Rasterize/Layer", "Rasterize", {}, true, false});
    } else if (op == "copy" || op == "cut") {
        focus(d, l);
        play({"menu", op == "cut" ? "Edit/Cut" : a["merged"].toBool() ? "Edit/Copy Merged" : "Edit/Copy", op, {}, true, false});
    } else if (op == "clear") {
        if (paintable(l)) {
            focus(d, l);
            ImageOps::clearSelection(d, m_app.color(false));
        }
    } else if (op == "auto") {
        focus(d, l);
        static const char* names[] = {"Image/Auto Tone", "Image/Auto Contrast", "Image/Auto Color"};
        play({"menu", names[std::clamp(a["which"].toInt(), 0, 2)], "Auto", {}, true, false});
    } else if (op == "adjust") {
        if (!paintable(l))
            return {};
        static const QHash<QString, AdjKind> kinds{
            {"invert", AdjKind::Invert}, {"desaturate", AdjKind::Desaturate}, {"equalize", AdjKind::Equalize}, {"posterize", AdjKind::Posterize},
            {"threshold", AdjKind::Threshold}, {"brightnessContrast", AdjKind::BrightnessContrast}, {"levels", AdjKind::Levels},
            {"curves", AdjKind::Curves}, {"colorBalance", AdjKind::ColorBalance}, {"photoFilter", AdjKind::PhotoFilter}, {"channelMixer", AdjKind::ChannelMixer}};
        const AdjKind k = a.contains("number") ? AdjKind(a["number"].toInt()) : kinds.value(a["kind"].toString(), AdjKind::Invert);
        QJsonObject p = Adjustments::defaults(k);
        const QJsonObject given = QJsonObject::fromVariantMap(a["params"].toMap());
        for (auto it = given.begin(); it != given.end(); ++it)
            p[it.key()] = it.value();
        l->image = Adjustments::apply(l->image, AdjustmentData{k, p}, l, d);
        HighBit::adopt(l);
        d->commit(Adjustments::name(k));
    } else if (op == "filter") {
        focus(d, l);
        play({"filter", a["id"].toString(), a["id"].toString(), QJsonObject::fromVariantMap(a["params"].toMap()), true, false});
    } else if (op == "makeText") {
        if (l->text)
            return {};
        TextData t;
        t.typingStyle.color = m_app.color(true);
        t.paras.resize(1);
        t.transform = QTransform::fromTranslate(d->width() / 4.0, d->height() / 2.0);
        l->hi = QImage();
        TextTool::renderInto(d, l, t);
        l->text = std::make_shared<TextData>(t);
        d->commit("Type Layer");
    } else if (op == "text") {
        setText(d, l, a["key"].toString(), a["value"]);
    } else {
        fail("layer." + op);
    }
    return {};
}

// ------------------------------------------------------------------ pixels

QVariant ScriptHost::pixels(int docId, const QString& id, const QVariantList& box)
{
    Document* d = find(docId);
    Layer* l = d ? findLayer(d, id) : nullptr;
    if (!l)
        return {};
    const QRect r = box.size() == 4 ? QRect(box[0].toInt(), box[1].toInt(), box[2].toInt(), box[3].toInt()) : QRect(QPoint(), d->size());
    if (r.width() < 1 || r.height() < 1 || qint64(r.width()) * r.height() > 500000000) {
        fail("A picture can't have that size.");
        return {};
    }
    m_app.settle(d);
    const bool deep = HighBit::depth(d) > 8 && l != d->root() && HighBit::has(*l);
    QImage from;
    QPoint at;
    if (l == d->root()) {
        from = d->composite8();
    } else if (l->isGroup) {
        fail(QString("\"%1\" is a group: ask for the pixels of its layers.").arg(l->name));
        return {};
    } else {
        from = deep ? HighBit::mergedFloat(*l, l->image) : l->image;
        at = l->offset;
    }
    QImage out(r.size(), deep ? QImage::Format_RGBA32FPx4_Premultiplied : QImage::Format_ARGB32_Premultiplied);
    if (out.isNull()) {
        fail("There isn't enough memory for that.");
        return {};
    }
    out.fill(Qt::transparent);
    const QRect part = r & QRect(at, from.size());
    const qsizetype px = out.depth() / 8;
    if (!from.isNull() && !part.isEmpty()) {
        from = from.convertToFormat(out.format());
        for (int y = part.top(); y <= part.bottom(); ++y) // by hand: values above 1.0 stay
            std::memcpy(out.scanLine(y - r.top()) + (part.left() - r.left()) * px,
                        from.constScanLine(y - at.y()) + (part.left() - at.x()) * px, size_t(part.width() * px));
    }
    return out.convertToFormat(deep ? QImage::Format_RGBA32FPx4 : QImage::Format_RGBA8888);
}

void ScriptHost::setPixels(int docId, const QString& id, const QImage& img, int x, int y)
{
    Document* d = find(docId);
    Layer* l = d ? findLayer(d, id) : nullptr;
    if (!l || !paintable(l, true) || img.isNull())
        return;
    m_app.settle(d);
    // The layer grows to hold what is put on it; the Background is always as large as the canvas.
    QRect r(QPoint(x, y), img.size());
    if (l->isBackground)
        r &= QRect(QPoint(), d->size());
    if (r.isEmpty())
        return;
    const bool keepsEdges = !l->isBackground && l->isLocked(Layer::LockTransparency);
    const QImage before = keepsEdges ? l->image : QImage(); // (another reference would mean copying the layer)
    const QPoint beforeAt = l->offset;
    const int bits = HighBit::depth(d);
    const bool deep = bits > 8;
    const QRect full = QRect(l->offset, l->image.size()) | r;
    const QImage::Format format = deep ? QImage::Format_RGBA32FPx4_Premultiplied : QImage::Format_ARGB32_Premultiplied;
    const qsizetype px = deep ? 16 : 4;
    QImage all;
    if (deep || full != QRect(l->offset, l->image.size())) {
        const QImage old = deep ? HighBit::has(*l) ? HighBit::mergedFloat(*l, l->image) : l->image.convertToFormat(format) : l->image.convertToFormat(format);
        all = QImage(full.size(), format);
        all.fill(Qt::transparent);
        const QPoint o = l->offset - full.topLeft();
        for (int row = 0; row < old.height(); ++row)
            std::memcpy(all.scanLine(row + o.y()) + o.x() * px, old.constScanLine(row), size_t(old.width() * px));
        l->hi = QImage();
    } else {
        all = std::move(l->image);
        l->image = QImage();
        if (all.format() != format)
            all = all.convertToFormat(format);
    }
    const QImage in = img.convertToFormat(format);
    for (int row = r.top(); row <= r.bottom(); ++row)
        std::memcpy(all.scanLine(row - full.top()) + (r.left() - full.left()) * px, in.constScanLine(row - y) + (r.left() - x) * px, size_t(r.width() * px));
    if (l->isBackground) { // it has no see-through parts: white shows there
        for (int row = r.top(); row <= r.bottom(); ++row) {
            uchar* line = all.scanLine(row - full.top()) + (r.left() - full.left()) * px;
            if (deep) {
                float* f = reinterpret_cast<float*>(line);
                for (int i = 0; i < r.width(); ++i, f += 4)
                    for (int c = 3; c >= 0; --c)
                        f[c] += 1.f - f[3];
            } else {
                QRgb* q = reinterpret_cast<QRgb*>(line);
                for (int i = 0; i < r.width(); ++i)
                    if (const int a = 255 - qAlpha(q[i]))
                        q[i] = qRgb(qRed(q[i]) + a, qGreen(q[i]) + a, qBlue(q[i]) + a);
            }
        }
    }
    l->offset = full.topLeft();
    l->image = deep ? all.convertToFormat(QImage::Format_ARGB32_Premultiplied) : all;
    if (keepsEdges)
        ImageOps::restoreTransparency(l->image, l->offset, before, beforeAt);
    if (deep)
        HighBit::setHi(l, all, bits);
    if (d->historyHeld())
        d->touchHeld(r);
    else
        d->commit("Pixels");
}

void ScriptHost::paint(int docId, const QString& id, const QImage& img, int x, int y, double opacity)
{
    Document* d = find(docId);
    Layer* l = d ? findLayer(d, id) : nullptr;
    if (!l || !paintable(l, true) || img.isNull())
        return;
    // A selection keeps the paint inside, as for every brush.
    const QRect r = QRect(QPoint(x, y), img.size()) & QRect(QPoint(), d->size());
    if (r.isEmpty())
        return;
    const QImage under = pixels(docId, id, {r.x(), r.y(), r.width(), r.height()}).value<QImage>();
    if (under.isNull())
        return;
    const bool deep = under.format() == QImage::Format_RGBA32FPx4;
    QImage out = under.convertToFormat(QImage::Format_RGBA32FPx4_Premultiplied);
    const QImage in = img.copy(r.translated(-x, -y)).convertToFormat(QImage::Format_RGBA32FPx4_Premultiplied);
    for (int row = 0; row < r.height(); ++row) {
        float* o = reinterpret_cast<float*>(out.scanLine(row));
        const float* s = reinterpret_cast<const float*>(in.constScanLine(row));
        for (int i = 0; i < r.width(); ++i, o += 4, s += 4) {
            const float k = float(opacity) * d->selectionAt(r.x() + i, r.y() + row) / 255.f, rest = 1.f - s[3] * k;
            for (int c = 0; c < 4; ++c)
                o[c] = s[c] * k + o[c] * rest;
        }
    }
    setPixels(docId, id, out.convertToFormat(deep ? QImage::Format_RGBA32FPx4 : QImage::Format_RGBA8888), r.x(), r.y());
}

QString ScriptHost::addPixels(int docId, const QString& name, const QImage& img, int x, int y)
{
    Document* d = find(docId);
    if (!d || img.isNull())
        return {};
    m_app.settle(d);
    const int bits = HighBit::depth(d);
    LayerPtr l = Layer::createPixelLayer(name.isEmpty() ? d->nextLayerName() : name, img.convertToFormat(QImage::Format_ARGB32_Premultiplied), QPoint(x, y));
    if (bits > 8)
        HighBit::setHi(l.get(), img.convertToFormat(QImage::Format_RGBA32FPx4_Premultiplied), bits);
    d->insertLayer(l);
    d->commit("New Layer");
    return key(l.get());
}

QVariant ScriptHost::selection(int docId)
{
    Document* d = find(docId);
    return d && d->hasSelection() ? QVariant(d->selection().convertToFormat(QImage::Format_Grayscale8)) : QVariant();
}

void ScriptHost::setSelection(int docId, const QVariant& mask)
{
    Document* d = find(docId);
    if (!d)
        return;
    m_app.settle(d);
    const QImage m = mask.value<QImage>();
    if (m.isNull()) {
        if (d->hasSelection())
            d->deselect();
    } else if (m.size() != d->size()) {
        fail("The selection doesn't have the size of the picture.");
    } else {
        d->setSelection(m.convertToFormat(QImage::Format_Grayscale8), "Selection");
    }
}

QVariant ScriptHost::mask(int docId, const QString& id)
{
    Document* d = find(docId);
    Layer* l = d ? findLayer(d, id) : nullptr;
    if (!l || l->mask.isNull())
        return {};
    return ToolUtil::maskToGray(l, d->size()).convertToFormat(QImage::Format_Grayscale8);
}

void ScriptHost::setMask(int docId, const QString& id, const QVariant& mask)
{
    Document* d = find(docId);
    Layer* l = d ? findLayer(d, id) : nullptr;
    if (!l)
        return;
    m_app.settle(d);
    if (l == d->root() || l->isBackground) {
        fail("The Background can't have a mask. Set is_background = False on it first.");
        return;
    }
    if (l->isLocked(Layer::LockPixels)) {
        fail(QString("\"%1\" is locked.").arg(l->name));
        return;
    }
    const QImage m = mask.value<QImage>();
    if (!m.isNull() && m.size() != d->size()) {
        fail("The mask doesn't have the size of the picture.");
        return;
    }
    l->mask = LayerMask();
    if (!m.isNull())
        l->mask.image = m.convertToFormat(QImage::Format_Grayscale8).copy();
    d->commit(m.isNull() ? "Delete Layer Mask" : "Layer Mask");
}

void ScriptHost::hold(int docId)
{
    Document* d = find(docId);
    if (!d || m_held.contains(docId))
        return;
    m_app.settle(d);
    m_held.insert(docId);
    d->holdHistory();
}

void ScriptHost::letGo(int docId, const QString& title, bool keep)
{
    if (!m_held.remove(docId))
        return;
    if (Document* d = m_docs.value(docId))
        d->releaseHistory(title, keep);
}

void ScriptHost::finish(const QString& title, bool keep)
{
    for (int id : QSet<int>(m_held))
        letGo(id, title, keep);
}

// ------------------------------------------------------------------ for plug-ins

namespace Script {

Bridge::Bridge(const App& app) : m_app(app)
{
    m_host = std::make_unique<ScriptHost>(nullptr, m_app, QString(), nullptr);
}

Bridge::~Bridge() { finish("Plug-in", true); }

int Bridge::idOf(Document* d) { return m_host->idFor(d); }

void Bridge::finish(const QString& title, bool keep) { m_host->finish(title, keep); }

QVariant Bridge::call(const QString& name, const QVariantList& args, QString* error)
{
    // (Files are the plug-in's own business: Python writes them itself, watched by pyhost/host.py.)
    static const QSet<QString> known{"version", "color", "setColor", "menu", "playAction", "fonts", "alert", "confirm", "prompt", "askFiles",
        "askSave", "askFolder", "documents", "active", "activate", "open", "newDocument", "doc", "docOp", "children", "addLayer", "layer",
        "setLayer", "layerOp", "pixels", "setPixels", "paint", "addPixels", "selection", "setSelection", "mask", "setMask", "hold", "letGo"};
    m_host->problem.clear();
    const QMetaObject* mo = m_host->metaObject();
    for (int i = mo->methodOffset(); i < mo->methodCount(); ++i) {
        const QMetaMethod m = mo->method(i);
        if (!known.contains(name) || m.name() != name.toUtf8() || m.parameterCount() != args.size())
            continue;
        QVariantList values = args;
        QList<QByteArray> types = m.parameterTypes();
        QGenericArgument a[6];
        for (int k = 0; k < args.size() && k < 6; ++k) {
            const QMetaType t = m.parameterMetaType(k);
            if (t == QMetaType::fromType<QVariant>()) {
                a[k] = QGenericArgument("QVariant", &values[k]);
                continue;
            }
            if (!values[k].convert(t)) {
                *error = QString("%1 was given something it can't use.").arg(name);
                return {};
            }
            a[k] = QGenericArgument(types[k].constData(), values[k].constData());
        }
        QVariant back;
        const QMetaType rt = m.returnMetaType();
        QGenericReturnArgument r;
        if (rt == QMetaType::fromType<QVariant>()) {
            r = QGenericReturnArgument("QVariant", &back);
        } else if (rt.id() != QMetaType::Void) {
            back = QVariant(rt);
            r = QGenericReturnArgument(m.typeName(), back.data());
        }
        m.invoke(m_host.get(), Qt::DirectConnection, r, a[0], a[1], a[2], a[3], a[4], a[5]);
        *error = m_host->problem;
        return error->isEmpty() ? back : QVariant();
    }
    *error = "The program has no function " + name + ".";
    return {};
}

} // namespace Script

// ------------------------------------------------------------------ running

namespace Script {

QString prepare(const QString& code, const QString& folder, QString* why, int depth)
{
    static const QRegularExpression directive("^\\s*(?://\\s*@|#)\\s*(\\w+)\\s*(.*?)\\s*;?\\s*$");
    QStringList out;
    for (QString line : QString(code).remove(QChar(0xfeff)).replace("\r\n", "\n").replace('\r', '\n').split('\n')) {
        const QRegularExpressionMatch m = directive.match(line);
        if (m.hasMatch()) {
            const QString what = m.captured(1);
            if (what == "include" && depth < 20) {
                QString file = m.captured(2);
                if (file.size() > 1 && (file.startsWith('"') || file.startsWith('\'')))
                    file = file.mid(1, file.size() - 2);
                const QString path = QDir(folder).filePath(QDir::fromNativeSeparators(file));
                QFile f(path);
                if (!f.open(QIODevice::ReadOnly)) {
                    if (why && why->isEmpty())
                        *why = "The script needs another file that isn't there: " + QDir::toNativeSeparators(path);
                    line = "";
                } else { // on one line, so error messages keep their line numbers
                    QString inner = prepare(QString::fromUtf8(f.readAll()), QFileInfo(path).absolutePath(), why, depth + 1);
                    // (const belongs to the whole script in the old language, not just to the included part)
                    inner.replace(QRegularExpression("^(\\s*)const\\s", QRegularExpression::MultilineOption), "\\1var ");
                    line = "(0, eval)(" + QString::fromUtf8(QJsonDocument(QJsonArray{inner}).toJson(QJsonDocument::Compact)).mid(1).chopped(1) + ");";
                }
            } else if (line.trimmed().startsWith('#')) {
                line = "";
            }
        }
        out << line;
    }
    return out.join('\n');
}

Result run(const QString& code, const QString& path, const App& app)
{
    Result r;
    const QString ready = prepare(code, path.isEmpty() ? QDir::homePath() : QFileInfo(path).absolutePath(), &r.error);
    if (!r.error.isEmpty()) {
        r.ok = false;
        return r;
    }
    CrashLog::note("Script: " + QFileInfo(path).fileName());
    QJSEngine engine;
    EscWatcher esc(&engine);
    ScriptHost host(&engine, app, path, &esc);
    QJSEngine::setObjectOwnership(&host, QJSEngine::CppOwnership);
    engine.globalObject().setProperty("__host", engine.newQObject(&host));
    QFile dom(":/scripts/dom.js");
    dom.open(QIODevice::ReadOnly);
    QJSValue v = engine.evaluate(QString::fromUtf8(dom.readAll()), "dom.js");
    if (!v.isError())
        v = engine.evaluate(ready, path);
    r.log = host.logText;
    r.stopped = esc.hit;
    if (r.stopped) {
        r.ok = false;
        r.error = "The script was stopped with Esc.";
    } else if (v.isError()) {
        r.ok = false;
        r.error = v.property("message").toString();
        if (r.error.isEmpty())
            r.error = v.toString();
        // The script's own line, also when the problem showed inside our functions.
        int line = v.property("fileName").toString().endsWith("dom.js") ? 0 : v.property("lineNumber").toInt();
        for (const QString& s : v.property("stack").toString().split('\n'))
            if (!line && !s.contains("dom.js")) {
                static const QRegularExpression at(":(-?\\d+)(?::-?\\d+)?$");
                if (const auto m = at.match(s.trimmed()); m.hasMatch())
                    line = std::abs(m.captured(1).toInt());
            }
        if (line > 0)
            r.error += QString("\n\nLine %1: %2").arg(line).arg(ready.split('\n').value(line - 1).trimmed().left(200));
    }
    return r;
}

} // namespace Script

#include "Script.moc"
