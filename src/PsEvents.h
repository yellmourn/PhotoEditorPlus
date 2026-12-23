#pragma once

#include "Actions.h"

#include <QColor>
#include <QString>
#include <QVariantMap>

#include <functional>

class Document;

// Plays recorded Photoshop commands that are more than a filter or a menu entry: selecting and making layers and
// channels, selections by position, fills, transforms, layer settings... Used by imported actions (step type "event",
// id = the command, params = its settings) and by executeAction() in scripts.
//
// Names come as 4-letter codes ("setd", "Lyr ") or long names ("set", "layer"); both are understood.
namespace PsEvents {

struct Host {
    Document* doc = nullptr;
    std::function<QColor(bool foreground)> color;
    std::function<void(bool foreground, const QColor&)> setColor;
    std::function<QString(const ActionStep&)> play;                                    // filter / menu / adjust steps
    std::function<QString(const QString& set, const QString& action)> playAction;
    std::function<void(Document*)> add;                                                // shows a new document
};

// True when play() knows what to do with it.
bool knows(const QString& event, const QVariantMap& settings);
// Plays it; the answer is empty, or what went wrong in plain words.
QString play(const QString& event, const QVariantMap& settings, const Host& host);

// A filter of the Filter menu (gallery effects, Wave, Offset...) recorded with its settings.
bool filterStep(const QString& event, const QVariantMap& settings, ActionStep& out);
// Levels, Curves, Hue/Saturation... : the settings as one of our adjustments (AdjKind), or -1.
int adjustment(const QString& eventOrClass, const QVariantMap& settings, QJsonObject* params);

// Long names turned into 4-letter codes, all the way down.
QVariantMap shortNames(const QVariantMap& settings);
QString shortName(const QString& name);

} // namespace PsEvents
