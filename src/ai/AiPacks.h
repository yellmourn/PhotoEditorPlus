// Installs offline AI packs: downloads each file from the model maker (Hugging Face, NVIDIA, NuGet),
// checks its size and SHA-256 while it arrives, and only then moves it into place. Also imports packs
// from a folder (no internet needed) and removes them. Used by setup and by Preferences > Local Models.
#pragma once

#include <QObject>
#include <QStringList>

#include <memory>

class QNetworkAccessManager;
class QNetworkReply;
class QFile;
class QCryptographicHash;

namespace AiCatalog {
struct Pack;
struct PackFile;
}

class AiPackInstaller : public QObject
{
    Q_OBJECT
public:
    explicit AiPackInstaller(QObject* parent = nullptr);
    ~AiPackInstaller() override;

    // Downloads the packs one after another (files already in place and correct are skipped).
    void install(const QStringList& packIds);
    void cancel();
    bool busy() const { return m_busy; }
    qint64 bytesToDownload(const QStringList& packIds) const; // what's still missing

    // Copies every pack file found in `folder` (also in <folder>/<pack id>/ or <folder>/packs/<pack id>/)
    // after checking it. Returns the packs that are now complete; *why lists problems.
    // Packs whose license wasn't agreed to yet are left out and named in *askFirst.
    static QStringList importFolder(const QString& folder, QString* why, QStringList* askFirst = nullptr);
    // Some models have a license of their own that has to be agreed to (Pack::terms). Without that nothing is installed.
    static bool termsAgreed(const AiCatalog::Pack& p);
    static void agreeToTerms(const AiCatalog::Pack& p);
    static bool removePack(const QString& id, QString* why);
    // A file already in place with the right size + checksum; for an archive: everything wanted from it is unpacked.
    static bool fileReady(const AiCatalog::Pack& p, const AiCatalog::PackFile& f);

signals:
    // done/total = bytes over all the packs of this install.
    void progress(const QString& packId, const QString& file, qint64 done, qint64 total);
    void packDone(const QString& packId);
    void finished(bool ok, const QString& error);

private:
    void next();
    void startFile();
    void fileFinished();
    void fail(const QString& error);
    bool placeFile(const QString& staged, QString* why); // move (or unpack an archive) into the pack folder

    std::unique_ptr<QNetworkAccessManager> m_net;
    QNetworkReply* m_reply = nullptr;
    std::unique_ptr<QFile> m_out;
    std::unique_ptr<QCryptographicHash> m_hash;
    QStringList m_queue;    // pack ids still to do
    QString m_pack;         // pack being installed
    int m_fileIndex = -1;
    qint64 m_total = 0, m_doneBefore = 0, m_fileDone = 0;
    bool m_busy = false, m_cancelled = false;
};
