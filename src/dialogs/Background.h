#pragma once

#include <QString>

#include <atomic>
#include <functional>
#include <memory>

class QWidget;
struct Model3d;

namespace Background {

// Runs work in another thread while a window shows how far it is. False = the person pressed Cancel. The work may go on for a
// moment then, so it must only touch what it shares ownership of.
struct Progress {
    std::atomic<int> value{-1};
    std::atomic<bool> stop{false};
};
bool run(QWidget* parent, const QString& text, const std::function<void(const std::shared_ptr<Progress>&)>& work);

// A 3D model file, read while the window stays alive. Null = it can't be read, or the person stopped it.
std::shared_ptr<Model3d> readModel(QWidget* parent, const QString& path, QString* error, bool* stopped);

} // namespace Background
