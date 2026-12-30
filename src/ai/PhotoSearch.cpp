#include "ai/PhotoSearch.h"

#include "PhotoLibrary.h"
#include "ai/AiCatalog.h"
#include "ai/AiClient.h"

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QPainter>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <QtConcurrent>
#include <QtEndian>

#include <algorithm>
#include <cmath>

namespace {
// The file: a head of 64 bytes (mark, bytes in a row, model), then for each photo its key and its row. New ones go at the end.
constexpr int kHead = 64, kKey = 20;
const QByteArray kMark = "PEPFIND1";
constexpr int kBatch = 8;               // photos in one go: what an AI tool waits at most when it wants the helper
constexpr int kMostKept = 150000;       // about 230 MB; beyond that the oldest half goes
constexpr int kQuietMs = 20000;         // after another AI tool was used, so that it doesn't have to open its model again

const AiCatalog::Model* searchModel() { return AiClient::chosenModel(AiCatalog::kSearch); }

QByteArray headOf(const QString& model, int size)
{
    QByteArray h = kMark;
    char n[4];
    qToLittleEndian<qint32>(size, n);
    h.append(n, 4).append(model.toUtf8().left(kHead - h.size()));
    return h.append(QByteArray(kHead - h.size(), 0));
}

// Both rows are 16-bit numbers, `size` bytes long.
double product(const char* a, const char* b, int size)
{
    qint64 sum = 0;
    for (int i = 0; i + 1 < size; i += 2)
        sum += int(qFromLittleEndian<qint16>(a + i)) * int(qFromLittleEndian<qint16>(b + i));
    return double(sum);
}

float lengthOf(const char* row, int size) { return float(std::sqrt(std::max(1.0, product(row, row, size)))); }

QImage onWhite(const QImage& img)
{
    if (img.isNull() || !img.hasAlphaChannel())
        return img;
    QImage out(img.size(), QImage::Format_RGB32);
    out.fill(Qt::white);
    QPainter p(&out);
    p.drawImage(0, 0, img);
    return out;
}
} // namespace

PhotoSearch& PhotoSearch::get()
{
    static auto* s = new PhotoSearch; // (never deleted: answers of the helper can still come in at the end)
    return *s;
}

PhotoSearch::PhotoSearch()
{
    m_pool.setMaxThreadCount(std::clamp(QThread::idealThreadCount() / 2, 1, 4));
    m_file = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/PhotoSearch/photos.bin";
}

bool PhotoSearch::available()
{
    return AiClient::hasTask(AiCatalog::kSearch);
}

QByteArray PhotoSearch::keyOf(const QString& name, qint64 bytes, qint64 changedMs)
{
    return QCryptographicHash::hash(QString("%1|%2|%3").arg(name.toLower()).arg(bytes).arg(changedMs).toUtf8(), QCryptographicHash::Sha1);
}

void PhotoSearch::setFile(const QString& file)
{
    m_file = file;
    m_model.clear();
    m_index.clear();
    m_rows.clear();
    m_lengths.clear();
    m_size = 0;
}

// Reads what is known already. With another model than the one that wrote the file it starts from nothing.
void PhotoSearch::load()
{
    const AiCatalog::Model* m = searchModel();
    if (!m || m->id == m_model)
        return;
    const QString file = m_file;
    setFile(file);
    m_model = m->id;
    m_words.clear();
    m_hopeless.clear();
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly))
        return;
    const QByteArray head = f.read(kHead);
    const int size = head.size() == kHead ? qFromLittleEndian<qint32>(head.constData() + kMark.size()) : 0;
    if (size <= 0 || size > 8192 || head != headOf(m_model, size))
        return;
    const qint64 record = kKey + size;
    qint64 count = (f.size() - kHead) / record, skip = 0; // (a last one that was cut off by a crash doesn't count)
    if (count > kMostKept)
        skip = count - kMostKept / 2;
    f.seek(kHead + skip * record);
    const QByteArray all = f.read((count - skip) * record);
    count = all.size() / record;
    m_size = size;
    m_rows.reserve(count * size);
    m_index.reserve(count);
    for (qint64 i = 0; i < count; ++i) {
        const char* p = all.constData() + i * record;
        m_index.insert(QByteArray(p, kKey), int(i));
        m_rows.append(p + kKey, size);
        m_lengths.push_back(lengthOf(p + kKey, size));
    }
    f.close();
    if (skip) {
        QSaveFile out(file);
        if (out.open(QIODevice::WriteOnly) && out.write(headOf(m_model, size)) == kHead && out.write(all) == all.size())
            out.commit();
    } else {
        QFile::resize(file, kHead + count * record);
    }
}

bool PhotoSearch::startFile(int size)
{
    m_size = size;
    QDir().mkpath(QFileInfo(m_file).absolutePath());
    QFile f(m_file);
    return f.open(QIODevice::WriteOnly) && f.write(headOf(m_model, size)) == kHead;
}

bool PhotoSearch::keep(const std::vector<Photo>& photos, const QJsonArray& vectors)
{
    if (vectors.size() != qsizetype(photos.size()))
        return false;
    QByteArray add;
    for (size_t i = 0; i < photos.size(); ++i) {
        const QByteArray row = QByteArray::fromBase64(vectors[qsizetype(i)].toString().toLatin1());
        if (row.isEmpty() || (m_size && row.size() != m_size))
            return false;
        if (!m_size)
            startFile(int(row.size())); // (without a file it still works until the program is closed)
        if (m_index.contains(photos[i].key))
            continue;
        m_index.insert(photos[i].key, int(m_lengths.size()));
        m_rows.append(row);
        m_lengths.push_back(lengthOf(row.constData(), m_size));
        add += photos[i].key + row;
    }
    QFile f(m_file);
    if (!add.isEmpty() && f.open(QIODevice::ReadWrite)) {
        // Always whole records, also after a full disk or with a second window of the program writing here.
        const qint64 record = kKey + m_size;
        f.seek(kHead + std::max<qint64>(0, f.size() - kHead) / record * record);
        f.write(add);
    }
    return true;
}

void PhotoSearch::setPace(Pace p)
{
    if (p == m_pace)
        return;
    m_pace = p;
    if (p != Stopped)
        next();
}

void PhotoSearch::prepare(const std::vector<Photo>& photos)
{
    m_queue.clear();
    m_at = 0;
    m_failed = 0;
    m_problem.clear();
    if (available()) {
        load();
        for (const Photo& p : photos)
            if (!m_index.contains(p.key) && !m_hopeless.contains(p.key))
                m_queue.push_back(p);
    }
    emit progressed();
    next();
}

void PhotoSearch::later(int ms)
{
    if (m_waiting)
        return;
    m_waiting = true;
    QTimer::singleShot(ms, this, [this] {
        m_waiting = false;
        next();
    });
}

void PhotoSearch::next()
{
    if (m_working || m_waiting || m_pace == Stopped || left() <= 0 || !m_problem.isEmpty())
        return;
    if (!AiClient::instance()->isQuiet(kQuietMs, AiCatalog::kSearch)) { // the tools the person works with go first
        later(1000);
        return;
    }
    if (!available())
        return;
    load();
    std::vector<Photo> batch(m_queue.begin() + m_at, m_queue.begin() + std::min<size_t>(m_queue.size(), size_t(m_at) + kBatch));
    m_working = true;
    QElapsedTimer clock;
    clock.start();
    // Small pictures first (in other threads), then the helper, then the next ones.
    QtConcurrent::run([this, batch] {
        return QtConcurrent::blockingMapped<QList<QImage>>(&m_pool, batch, [](const Photo& p) { return onWhite(PhotoLibrary::thumbnail(p.path)); });
    }).then(this, [this, batch, clock](const QList<QImage>& pictures) {
        std::vector<Photo> good;
        QList<QImage> images;
        for (size_t i = 0; i < batch.size(); ++i) {
            if (pictures[qsizetype(i)].isNull()) {
                m_hopeless.insert(batch[i].key);
            } else {
                good.push_back(batch[i]);
                images << pictures[qsizetype(i)];
            }
        }
        // (prepare() may have been called meanwhile: then these aren't the first ones of the queue any more, and next() passes over them)
        auto done = [this, batch, clock] {
            m_working = false;
            while (m_at < int(m_queue.size()) && (m_index.contains(m_queue[size_t(m_at)].key) || m_hopeless.contains(m_queue[size_t(m_at)].key)))
                ++m_at;
            emit progressed();
            later(m_pace == Gentle ? int(std::min<qint64>(5000, clock.elapsed() * 3)) : 0);
        };
        if (images.isEmpty()) {
            done();
            return;
        }
        const QImage first = images.takeFirst();
        AiClient::instance()->run(AiCatalog::kSearch, first, {}, {}, [this, good, done](const AiResult& r) {
            if (r.ok && keep(good, r.info.value("vectors").toArray())) {
                m_failed = 0;
                done();
                return;
            }
            m_working = false;
            // Ended on purpose (another engine was chosen, a hanging tool was cancelled): goes on by itself. Otherwise one more try.
            if (r.error != "Cancelled." && ++m_failed > 1) {
                m_problem = r.error.isEmpty() ? QString("The AI gave no result.") : r.error;
                emit progressed();
                return;
            }
            later(5000);
        }, m_model, images);
    });
}

void PhotoSearch::find(const QString& text)
{
    m_wanted = plain(text);
    if (m_wanted.isEmpty() || !available())
        return;
    load();
    if (m_words.contains(m_wanted)) {
        emit found();
        return;
    }
    sendWords();
}

void PhotoSearch::sendWords()
{
    if (m_asking) // what is typed next goes when this answer is there
        return;
    m_asking = true;
    const QString text = m_wanted;
    QImage nothing(1, 1, QImage::Format_Grayscale8);
    nothing.fill(0);
    AiClient::instance()->run(AiCatalog::kSearch, nothing, {}, {{"text", text}}, [this, text](const AiResult& r) {
        m_asking = false;
        const QJsonArray v = r.info.value("vectors").toArray();
        if (r.ok && v.size() == 1) {
            m_words.insert(text, QByteArray::fromBase64(v[0].toString().toLatin1()));
            m_problem.clear();
        } else if (r.error != "Cancelled.")
            m_problem = r.error.isEmpty() ? QString("The AI gave no result.") : r.error;
        if (m_wanted != text && !m_wanted.isEmpty() && !m_words.contains(m_wanted) && r.ok) {
            sendWords();
            return;
        }
        emit found();
    }, m_model);
}

std::vector<float> PhotoSearch::scores(const QString& text, const std::vector<QByteArray>& keys) const
{
    std::vector<float> out(keys.size(), 0.f);
    const QByteArray words = m_words.value(plain(text));
    const AiCatalog::Model* m = AiCatalog::findModel(m_model);
    if (!m || words.isEmpty() || words.size() != m_size)
        return out;
    const float own = lengthOf(words.constData(), m_size);
    float best = 0;
    for (size_t i = 0; i < keys.size(); ++i) {
        const int row = m_index.value(keys[i], -1);
        if (row < 0)
            continue;
        out[i] = float(product(m_rows.constData() + qsizetype(row) * m_size, words.constData(), m_size) / (double(own) * m_lengths[size_t(row)]));
        best = std::max(best, out[i]);
    }
    const float least = std::max(float(m->spec.value("minScore").toDouble(0.07)), best * float(m->spec.value("nearBest").toDouble(0.65)));
    for (float& s : out)
        if (s < least)
            s = 0;
    return out;
}
