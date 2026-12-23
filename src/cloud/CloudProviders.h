// The three services behind CloudService: Google Drive (API v3), Dropbox (API v2), OneDrive (Microsoft Graph).
#pragma once

#include "cloud/CloudService.h"

QList<CloudService*> makeCloudServices(QObject* parent);

// Where Apple's iCloud for Windows keeps its files. `syncRoots` = what Windows has registered (name, folder),
// `chosen` = a folder the person pointed out. Empty = not found.
struct ICloudFolders {
    QString drive, photos;
    static ICloudFolders find(const QString& home, const QList<QPair<QString, QString>>& syncRoots, const QString& chosen);
    static ICloudFolders onThisPc();
    static void choose(const QString& folder);
};

constexpr quint16 kDropboxPort = 53682; // Dropbox wants the exact sign-in address registered beforehand
