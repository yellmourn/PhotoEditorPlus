#pragma once

// The graphics card, shared by every canvas and by the GPU image work (blurs, blending...).
// Drawing goes through Qt's RHI, which talks to Direct3D 11, Direct3D 12, Vulkan, OpenGL or (on a Mac) Metal.
// Preferences > Performance picks one (Automatic tries them in a safe order) or turns the card off.
// Builds made with Qt older than 6.6 have no RHI: everything then reports "not available".

#include <QObject>
#include <QString>
#include <QStringList>

class QRhi;
class QWindow;

namespace Gpu {

enum class Api { Automatic = 0, D3D11 = 1, D3D12 = 2, Vulkan = 3, OpenGL = 4, Off = 5, Metal = 6 };

QString apiName(Api api);           // "DirectX 11"...
bool compiledIn();                  // false when built without RHI
// Graphics systems this PC offers (each probed once by really starting it).
bool apiAvailable(Api api);
// The setting from Preferences (Automatic, a named one, or Off).
Api requestedApi();
// What is used now: the requested one if it works, else the first that works in the
// Automatic order (Windows: DirectX 11, DirectX 12, Vulkan, OpenGL; others: Vulkan, OpenGL).
// Off when the card is turned off or nothing works.
Api activeApi();
// The shared device (nullptr when Off). Created on first use.
QRhi* rhi();
// Sets a new window up for the active graphics system (surface type, Vulkan instance, GL format).
void prepareWindow(QWindow* window);
// Graphics card name and driver details from the active device ("" when none).
QString deviceDescription();
// Every user of the device lets go of its resources (Notifier::aboutToReset), then it is rebuilt
// on next use. Called when the setting changes or the device is lost (driver reset, card removed).
void reset();
// The device stopped working: drop it and stop using that graphics system until the app restarts.
void deviceLost(const QString& why);
// Startup safety: set while the graphics card is being set up for the first frame. If the app
// stops before frameShown(), the next start leaves that graphics system out.
void frameShown();

class Notifier : public QObject
{
    Q_OBJECT
public:
    static Notifier* instance();
signals:
    void aboutToReset(); // release every QRhi resource now
    void changed();      // a different graphics system (or none) is in use: rebuild
};

} // namespace Gpu
