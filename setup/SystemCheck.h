#pragma once

// What the installer learns about the PC (System check page), and the settings it recommends.

#include <QString>
#include <QJsonObject>
#include <QStringList>

namespace Setup {

struct SystemInfo {
    QString os;             // e.g. "Windows 11 (build 22631)"
    bool osOk = true;       // Windows 10 1809 or newer, 64-bit
    QString cpu;            // processor name
    int threads = 0;        // logical processors
    qint64 ramMB = 0;
    QString gpu;            // best graphics card
    qint64 vramMB = 0;      // its own memory (0 = shares main memory / unknown)
    bool softwareGpu = false;
    bool d3d11 = false, d3d12 = false, vulkan = false, opengl = false;
    qint64 diskFreeMB = -1; // on the install drive
};

// Fills everything except diskFreeMB (slow parts: the graphics probes take a second or two).
SystemInfo check();
qint64 diskFreeMB(const QString& folder);

// Graphics choice index as in Preferences (0 Automatic, 1 DX11, 2 DX12, 3 Vulkan, 4 OpenGL, 5 Off).
int recommendedGraphics(const SystemInfo& s);
QString graphicsReason(const SystemInfo& s);
// Percent of memory the app may use (Preferences > Performance).
int recommendedMemoryPercent(const SystemInfo& s);

// Offline AI tiers (from the Offline AI plan): 0 none, 1..4 = tiers T0..T3.
struct AiTier {
    QString name;
    QStringList tools, needs; // one point per line
    qint64 minVramMB = 0, minRamMB = 0;
    bool needsGpu = false;
    qint64 downloadMB = 0;  // all its packs together
    QStringList packs;      // catalog pack ids it installs (t0..tN)
};
const QList<AiTier>& aiTiers();  // index = tier (0 = T0 ... 3 = T3)
bool tierFits(const SystemInfo& s, const AiTier& t);
bool isNvidia(const SystemInfo& s);
// hardware_profile.json for the AI tools (engines = the AI helper's --probe answer, may be empty).
QJsonObject hardwareProfile(const SystemInfo& s, const QJsonObject& engines);

} // namespace Setup
