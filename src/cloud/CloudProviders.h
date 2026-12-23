// The three services behind CloudService: Google Drive (API v3), Dropbox (API v2), OneDrive (Microsoft Graph).
#pragma once

#include "cloud/CloudService.h"

QList<CloudService*> makeCloudServices(QObject* parent);
constexpr quint16 kDropboxPort = 53682; // Dropbox wants the exact sign-in address registered beforehand
