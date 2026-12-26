#pragma once

#include "PyPlugins.h"
#include "tools/Tool.h"

#include <QElapsedTimer>
#include <QObject>
#include <QVariantList>

#include <memory>

// A tool made by a Python plug-in (PyPlugins). Every press, drag and release goes to the plug-in's process and is answered
// before the next one; a stroke becomes one history step. Which of them it is: PyPlugins::currentTool().
class PluginTool : public Tool
{
public:
    using Tool::Tool;
    ~PluginTool() override;

    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    void leave() override;
    bool key(QKeyEvent* e) override;
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override;
    bool hidesCursor() const override;
    void deactivate() override;
    bool isBusy() const override { return m_pressed; }

private:
    const PyPlugins::Item* item() const;
    bool send(const QString& kind, const ToolEvent& e, const QString& key = QString()); // false = not used, or it failed
    void flush();                    // hands over the last place the pointer was
    void end(bool keep);

    std::shared_ptr<PyPlugins::Host> m_host; // stays with the tool: what the plug-in remembers lives there
    std::unique_ptr<Script::Bridge> m_bridge;
    QString m_id, m_hash;            // what m_host was started for
    QVariantList m_overlay;
    QPointF m_start, m_last;
    ToolEvent m_next;                // waits for flush(): places in between are left out when the plug-in is slow
    bool m_waiting = false, m_pressed = false, m_running = false;
    bool m_failed = false;           // no more hovering until the next press
    QElapsedTimer m_click;           // since the last press
    QObject m_context;
};
