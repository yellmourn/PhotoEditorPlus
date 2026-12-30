#pragma once

#include "TextEngine.h"
#include "tools/Tool.h"

#include <QElapsedTimer>
#include <QCursor>
#include <QPointF>
#include <QRectF>

#include <memory>
#include <optional>
#include <vector>

class QTimer;

// Horizontal / Vertical Type tools and the Type Mask tools.
// Click to type point text, drag to make a text box; click an existing type layer to edit it.
// While typing: Ctrl+Enter or Esc commits, Ctrl-drag moves the text, box handles resize the box.
class TextTool : public Tool
{
public:
    TextTool(CanvasView* view, ToolSettings* settings);
    ~TextTool() override;

    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    bool key(QKeyEvent* e) override;
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override;
    void deactivate() override { commit(); }
    bool isBusy() const override { return m_drag != Drag::None; }
    bool capturesKeyboard() const override { return m_editing; }

    bool isEditing() const { return m_editing; }
    void commit();
    void cancel();
    void startEditing(Layer* layer, int cursorPos = -1);

    // Character / Paragraph panel changes while typing: the selection, or the next typed text.
    CharStyle currentCharStyle() const;
    ParaStyle currentParaStyle() const;
    void applyChar(CharField f, const QVariant& v);
    void applyPara(ParaField f, const QVariant& v);
    // Whole-text changes while typing (orientation, anti-aliasing, warp).
    const TextData& data() const { return m_data; }
    quint64 editingLayer() const { return m_layerId; }
    int cursorPos() const { return std::min(m_cursor, m_anchor); }
    int anchorPos() const { return std::max(m_cursor, m_anchor); }
    void selectRange(int from, int to);  // while typing: selects a stretch of the text
    void insertText(const QString& s); // at the cursor (Glyphs panel too)
    void modifyData(const std::function<void(TextData&)>& f);

    // Changes a type layer that isn't being edited, re-renders it and records a history step.
    static void modifyLayer(Document* doc, Layer* layer, const std::function<void(TextData&)>& f,
                            const QString& historyName);
    // The type layer's data with any move by the Move tool applied.
    static TextData currentData(const Layer* layer);
    static TextData drawnData(const Document* doc, const Layer* layer); // as drawn: {date} and the like filled in
    static void renderInto(Document* doc, Layer* layer, TextData& data);
    Layer* textLayerAt(const QPointF& docPos) const; // the one in front

private:
    enum class Drag { None, Create, Select, Move, Resize };
    struct Snapshot {
        TextData data;
        int cursor, anchor;
    };

    Layer* layer() const;
    bool isMask() const;
    void beginNew(const QPointF& docPos, const QSizeF& box);
    bool beginOnPath(const QPointF& docPos); // type on a path when clicked on one
    bool beginInShape(const QPointF& docPos); // type inside a closed path or shape when clicked inside it
    int pathHit(const QPointF& docPos) const; // 0 nothing, 1 on a path's line, 2 inside a closed path
    void relayout();
    void render();
    void edited();
    void pushUndo(bool typing);
    void deleteSelection();
    bool hasSelection() const { return m_cursor != m_anchor; }
    void moveCursor(int pos, bool extend);
    int wordStart(int pos) const;
    int wordEnd(int pos) const;
    QPointF toText(const QPointF& docPos) const;
    QTransform textToView() const;
    int handleAt(const QPointF& docPos) const;
    void stateChanged();

    mutable QCursor m_shapeCursor, m_pathCursor;
    int m_hoverKind = 0;         // pathHit() under the pointer
    bool m_editing = false;
    bool m_isNew = false;
    bool m_changed = false;
    bool m_maskMode = false;
    quint64 m_layerId = 0;
    QString m_autoName;
    TextData m_data;
    std::unique_ptr<TextLayout> m_layout;
    int m_cursor = 0, m_anchor = 0;
    std::optional<CharStyle> m_typingOverride;
    std::vector<Snapshot> m_undo, m_redo;
    bool m_lastWasTyping = false;

    Drag m_drag = Drag::None;
    QPointF m_dragStart, m_dragCur;
    int m_dragHandle = -1;
    QSizeF m_boxBefore;
    QTransform m_xfBefore;
    QElapsedTimer m_clickTimer;
    QPointF m_lastClick;
    int m_clickCount = 0;

    QTimer* m_caretTimer = nullptr;
    bool m_caretOn = true;
    QImage m_maskPreview;
    QPoint m_maskOffset;
};
