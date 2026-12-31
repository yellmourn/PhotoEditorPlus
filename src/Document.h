#pragma once

#include "HistoryPixels.h"
#include "Layer.h"
#include "Pages.h"

#include <QImage>
#include <QObject>
#include <QJsonObject>
#include <QString>
#include <QTimer>

#include <map>
#include <vector>

// One open image: a tree of layers plus a cached composite of all of them.
// A guide line: vertical guides sit at an x position, horizontal ones at a y position.
struct Guide {
    bool vertical = true;
    double pos = 0;
};

struct Model3d;

class Document : public QObject
{
    Q_OBJECT
public:
    explicit Document(const QSize& size, QObject* parent = nullptr);
    explicit Document(const QImage& image, QObject* parent = nullptr); // single Background layer

    static Document* createBlank(int width, int height, const QColor& fill, double dpi,
                                 const QString& name, QObject* parent = nullptr);
    static Document* load(const QString& path, QString* errorMessage, QObject* parent = nullptr);

    // Saves layers for .psd, a flattened image for other formats.
    // The flattened 8-bit picture for saving (without the 32-bit preview exposure).
    QImage composite8() const;
    bool save(const QString& path, int jpegQuality, QString* errorMessage, bool asCopy = false);

    // Composite of all visible layers.
    const QImage& image() const { return m_composite; }
    int width() const { return m_size.width(); }
    int height() const { return m_size.height(); }
    QSize size() const { return m_size; }

    QString filePath() const { return m_filePath; }
    void setFilePath(const QString& path) { m_filePath = path; }
    QString displayName() const;
    void setUntitledName(const QString& name) { m_untitledName = name; }
    bool isUntitled() const { return m_filePath.isEmpty(); }
    bool isPsd() const;

    bool isModified() const { return m_modified; }
    void setModified(bool modified);

    // Paths panel contents live on the root layer (so undo covers them); this tells views to redraw.
    void notifyPathsChanged() { emit pathsChanged(); }
    // Alpha channels / colour mode live on the root layer too; views redraw on this.
    void notifyChannelsChanged();
    // Channels panel view state (not saved, not part of undo).
    int activeChannel() const { return m_activeChannel; } // Channels::kComposite, colour index, or kAlphaBase + i
    void setActiveChannel(int c);
    bool channelVisible(int c) const;   // colour index or kAlphaBase + i
    void setChannelVisible(int c, bool on);
    bool showsSingleChannels() const;   // some colour channel hidden, or an alpha channel shown alone
    int editingAlpha() const;           // alpha channel index being edited by paint tools, or -1
    // Document-wide extras saved in the PSD (layer comps, ...). Not part of undo.
    QJsonObject& meta() { return m_meta; }
    const QJsonObject& meta() const { return m_meta; }
    double dpi() const { return m_dpi; }
    void setDpi(double dpi) { m_dpi = dpi; }
    bool hasAlpha() const;
    QStringList& loadWarnings() { return m_loadWarnings; }
    // Plain notes about what the last save had to change (e.g. layers flattened for a .xcf file).
    QStringList& saveNotes() { return m_saveNotes; }

    QColor sampleColor(int x, int y, int radius = 0) const;

    // ---- layers
    Layer* root() const { return m_root.get(); }
    Layer* activeLayer() const { return m_active; }
    void setActiveLayer(Layer* layer);
    int layerCount() const;          // pixel layers + groups
    LayerPtr sharedLayer(Layer* layer) const;
    QString nextLayerName(const QString& base = "Layer") const;

    Layer* addLayer(const QString& name = {});
    Layer* addGroup(const QString& name = {});
    // Puts a ready-made layer above the active one without a history step (the caller commits).
    Layer* insertLayer(const LayerPtr& layer);
    Layer* findLayer(quint64 id) const;
    // Several selected layers (Ctrl/Shift-click in the Layers panel). The active layer is always one of
    // them. The list goes bottom to top. Changing the active layer some other way drops the others.
    std::vector<Layer*> selectedLayers() const;
    void setSelectedLayers(const std::vector<Layer*>& layers);
    bool isLayerSelected(const Layer* layer) const;
    // Operations on all selected layers.
    void deleteSelectedLayers();
    Layer* groupSelectedLayers();
    Layer* mergeSelectedLayers();
    // Selected layers without the ones inside a selected group, bottom to top.
    std::vector<Layer*> selectedTopLayers() const;
    void duplicateSelectedLayers();
    void setSelectedBlendMode(BlendMode mode);
    // Opacity (or Fill) of every selected layer, shown at once without a history step.
    void previewSelectedOpacity(int value255, bool fill);
    bool moveLayers(const std::vector<Layer*>& layers, Layer* newParent, int index);
    enum class Arrange { Forward, Backward, Front, Back };
    void arrangeSelected(Arrange how);
    void ungroupSelected();
    void setSelectedVisible(bool visible);
    void setSelectedLocks(int flags, bool on);
    void layerFromBackground(Layer* layer); // makes the Background a normal layer, "Layer 0"
    // True (and a notice says why) when the layer, or a group around it, is locked with "lock all".
    bool refusesEdit(const Layer* layer);
    // Changes to the whole document (turn, flip, crop, layer comps, updated linked files...) also reach locked
    // layers. Every other commit puts a fully locked layer back as it was: see keepLockedLayers().
    class WholeDocument
    {
    public:
        explicit WholeDocument(Document* doc) : m_doc(doc) { ++m_doc->m_wholeDocument; }
        ~WholeDocument() { --m_doc->m_wholeDocument; }
        WholeDocument(const WholeDocument&) = delete;
        WholeDocument& operator=(const WholeDocument&) = delete;

    private:
        Document* m_doc;
    };
    // Throws away changes made since the last history step.
    void revertToCurrentState();
    // Takes over another document's layers, size and settings as one history step (File > Revert).
    void replaceWith(const Document* other, const QString& historyName);
    Layer* groupLayers(Layer* layer);              // put the layer in a new group
    Layer* duplicateLayer(Layer* layer);
    void deleteLayer(Layer* layer);
    bool moveLayer(Layer* layer, Layer* newParent, int index);
    void raiseLayer(Layer* layer);
    void lowerLayer(Layer* layer);
    Layer* mergeDown(Layer* layer);
    void mergeVisible();
    void flatten();

    void setLayerVisible(Layer* layer, bool visible);
    void setLayerOpacity(Layer* layer, int opacity);
    void setLayerBlendMode(Layer* layer, BlendMode mode);
    void setLayerName(Layer* layer, const QString& name);
    void setLayerClipped(Layer* layer, bool clipped);

    // Re-render after layer pixels changed (rect in document coordinates).
    void refresh(const QRect& rect = QRect());
    // While imageChanged() is being sent by refresh(rect): the part that changed (null = all of it).
    QRect changedRect() const { return m_changedRect; }
    // Call after changing layers directly: re-renders, marks modified, records a history step.
    void commit(const QString& historyName) { structureChanged(historyName); }
    // Like commit() when only `rect` (document pixels) changed and the image is already redrawn there,
    // e.g. after a brush stroke: skips re-rendering the whole document.
    // With strokePixels (a stroke that began with beginStrokePixels), the step only stores the painted part.
    void commitRegion(const QString& historyName, const QRect& rect, bool strokePixels = false);
    // A brush stroke starts on this layer: returns its pixels as they are now. When the history already
    // holds its own copy of them, that one is returned and the layer can be painted without copying it.
    QImage beginStrokePixels(const Layer* layer);

    // ---- selection (Grayscale8 mask the size of the document; null = nothing selected)
    const QImage& selection() const { return m_selection; }
    bool hasSelection() const { return !m_selection.isNull(); }
    QRect selectionBounds() const;
    void setSelection(const QImage& mask, const QString& historyName = "Selection", bool record = true);
    void selectAll();
    void deselect();
    void reselect();
    void invertSelection();
    // ---- guides (View > Guides)
    const std::vector<Guide>& guides() const { return m_guides; }
    void addGuide(bool vertical, double pos) { m_guides.push_back({vertical, pos}); emit guidesChanged(); }
    void setGuides(const std::vector<Guide>& g) { m_guides = g; emit guidesChanged(); }

    // Layer mask editing: painting tools change the active layer's mask instead of its pixels.
    bool maskEditing() const;
    void setMaskEditing(bool on);
    // Show only the active layer's mask in black and white (Alt-click the mask thumbnail).
    bool maskView() const { return m_maskView; }
    void setMaskView(bool on);

    // Quick Mask: the selection is shown as a red overlay and painted with the brush.
    bool quickMask() const { return m_quickMask; }
    void setQuickMask(bool on);
    // Quick Mask painting: edit the selection pixels in place (no history step), then
    // call selectionPixelsEdited for the changed rectangle.
    QImage& editableSelection();
    void selectionPixelsEdited(const QRect& rect) { emit selectionPixelsChanged(rect); }
    uchar selectionAt(int x, int y) const
    {
        return m_selection.isNull() ? 255 : m_selection.constScanLine(y)[x];
    }

    // ---- pages (Pages.h). Ordinary documents have none of this: hasPages() is false.
    bool hasPages() const { return bool(m_pages); }
    // Every page as it is now, the one being worked on included.
    PageSetPtr pages() const;
    // The same with master pages and page numbers up to date everywhere, e.g. for saving.
    PageSetPtr preparedPages() const;
    DocPagePtr preparedPage(quint64 id) const;     // one page
    // The page order and what is known without looking at the live page (its entry may be old).
    const PageSetPtr& pageList() const { return m_pages; }
    quint64 livePage() const { return m_livePage; } // the page being worked on
    void showPage(quint64 id);               // not a history step
    // One history step: other pages, in another order... `show` = the page to work on afterwards.
    void setPages(const PageSetPtr& set, quint64 show, const QString& historyName);
    // Changes of other pages that belong to the next commit(): only the entries of pages that aren't open count.
    void setOtherPages(const PageSetPtr& set) { m_pages = set; m_pagesFollowed = true; }
    // After opening a file: the open picture is page `live` of `set` (its entry there may be empty).
    void adoptPages(const PageSetPtr& set, quint64 live);
    // One page as a document of its own (also the current one); refresh() it before looking at image().
    std::unique_ptr<Document> pageDocument(const PageSet& set, const DocPagePtr& page) const;
    DocPage::Extras extrasOf(quint64 id) const; // guides and notes of a page
    // Guides, notes and pages' notes of the document this one is a copy of.
    void takeExtras(const Document& from);
    // What {page} and {pages} stand for in type.
    int pageNumber() const;
    int pageTotal() const;
    void setPageNumbers(int number, int total) { m_pageNumber = number; m_pageTotal = total; }

    // ---- the 3D model this document is the paint of (model/ModelDoc.h); null for pictures. Not part of undo.
    const std::shared_ptr<const Model3d>& model() const { return m_model; }
    void setModel(const std::shared_ptr<const Model3d>& model);

    // ---- canvas size changes (crop, resize); layers are adjusted by the caller
    void setCanvasSize(const QSize& size);

    // ---- history (undo / redo)
    struct HistoryEntry {
        QString name;
        LayerPtr root;
        std::vector<int> activePath;
        QSize size;
        QImage selection;
        double dpi;
        // Painted layers by id: their pixels are kept here (whole or as changed tiles) and their image in
        // `root` is empty. Use stateAt() / unpacked() to get a state with every pixel in place.
        std::map<quint64, HistoryPixels::Ptr> packed;
        // Documents with pages: `root` is page `page`, the others are in `pages` (whose entry for `page` is old).
        PageSetPtr pages;
        quint64 page = 1;
        quint64 changedOn = 1;      // where the change was made: undo and redo show that page
    };
    void resetHistory(const QString& firstStateName);
    void pushHistory(const QString& name);   // record the current state as a new step
    bool canUndo() const { return m_historyIndex > 0; }
    bool canRedo() const { return m_historyIndex + 1 < int(m_history.size()); }
    void undo();
    void redo();
    void jumpToHistory(int index);
    void joinHistorySince(int index, const QString& name); // everything after step `index` becomes one step
    // From holdHistory() on, commits change the document but add no steps; releaseHistory() makes one step of it all,
    // or takes everything back (keep = false). Calls can be nested: only the outermost pair counts.
    void holdHistory();
    void releaseHistory(const QString& name, bool keep = true);
    bool historyHeld() const { return m_hold > 0; }
    // While held: the pixels of a layer changed in `rect` (document coordinates). Draws just that part again.
    void touchHeld(const QRect& rect);
    int historyIndex() const { return m_historyIndex; }
    const std::vector<HistoryEntry>& history() const { return m_history; }
    static int historyLimit();
    // History Brush source state (the first state unless chosen in the History panel).
    int historySource() const { return m_historySource; }
    void setHistorySource(int index);
    // The layer with this id as it was in the source state (nullptr if it didn't exist).
    const Layer* historySourceLayer(quint64 id) const;

    // ---- snapshots: named states kept at the top of the History panel (not limited by the step count)
    struct Snapshot {
        QString name;
        HistoryEntry state;
    };
    const std::vector<Snapshot>& snapshots() const { return m_snapshots; }
    int newSnapshot(const QString& name, int fromStep = -1, bool mergedOnly = false);
    void restoreSnapshot(int index);     // the document becomes that snapshot (a new history step follows)
    void deleteSnapshot(int index);
    void renameSnapshot(int index, const QString& name);
    int activeSnapshot() const { return m_activeSnapshot; } // -1 = a history step is current
    QString nextSnapshotName() const;
    // History Brush source can also be a snapshot (-1 = use historySource()).
    int historySourceSnapshot() const { return m_sourceSnapshot; }
    void setHistorySourceSnapshot(int index);
    // Deletes the chosen step (and, in linear history, every step after it).
    void deleteHistoryStep(int index);
    void clearHistory();                 // keeps only the current state
    // State of a step or snapshot, e.g. for "New Document from Current State".
    // The pointer is valid until the history changes or another step is asked for.
    const HistoryEntry* stateAt(int step, int snapshot) const;
    static HistoryEntry unpacked(const HistoryEntry& e);
    // A new document holding a copy of a history state.
    static Document* fromState(const HistoryEntry& e, const QString& name, QObject* parent, bool render = true);
    HistoryEntry currentState() const { return captureState(QString()); }

signals:
    void notice(const QString& message);   // why something wasn't done (shown in the status bar)
    void modifiedChanged(bool modified);
    void imageChanged();
    void layersChanged();
    void activeLayerChanged(Layer* layer);
    void layerSelectionChanged();
    void pathsChanged();
    void channelsChanged();
    void selectionChanged();
    void selectionPixelsChanged(const QRect& rect);
    void quickMaskChanged(bool on);
    void maskEditingChanged(bool on);
    void guidesChanged();
    void sizeChanged();
    void pagesChanged();       // pages added, moved, renamed..., or another one is shown
    void historyChanged();
    void modelChanged();       // another 3D model, or none any more
    void annotationsChanged(); // samplers, notes, counts, ruler, measurement log (Annotations)

private:
    std::vector<quint64> m_extraSelected;
    quint64 m_extraFor = 0;
    void structureChanged(const QString& historyName);
    void followMaterials(const QString& historyName); // the same material on the other pages (model/MaterialLayers.h)
    bool m_pagesFollowed = false;
    bool keepLockedLayers(); // true when something had to be put back
    int m_wholeDocument = 0;
    int m_hold = 0;               // holdHistory() without its releaseHistory()
    bool m_heldChange = false;
    bool m_heldWasModified = false;
    HistoryEntry captureState(const QString& name) const;
    void restoreState(const HistoryEntry& e);
    HistoryEntry onPage(const HistoryEntry& e, quint64 id) const; // the same state while showing another page
    void switchExtras(quint64 to, const PageSetPtr& set);
    PageSetPtr withLivePage(const PageSetPtr& set, const HistoryEntry& live, bool changed) const;
    mutable PageSetPtr m_pages;            // (preparedPage() brings entries up to date)
    mutable QString m_liveRev;             // rev of the live page, when it is a master page that was changed
    quint64 m_livePage = 1;
    bool m_pageChanged = false;    // the live page is newer than its entry in m_pages
    std::map<quint64, DocPage::Extras> m_pageExtras; // pages that aren't shown right now
    int m_pageNumber = 1, m_pageTotal = 1;           // when this document is one page of another (pageDocument)
    Layer* findBelow(Layer* layer) const;

    QSize m_size;
    LayerPtr m_root;
    Layer* m_active = nullptr;
    QImage m_composite;
    QRect m_changedRect;
    QString m_filePath;
    QString m_untitledName;
    QStringList m_loadWarnings;
    QStringList m_saveNotes;
    bool m_modified = false;
    double m_dpi = 72.0;
    QJsonObject m_meta;
    std::shared_ptr<const Model3d> m_model;
    QImage m_selection;
    QImage m_lastSelection;
    bool m_quickMask = false;
    bool m_maskEditing = false;
    bool m_maskView = false;
    int m_activeChannel = -1;
    std::vector<int> m_hiddenColor;   // hidden colour channels
    std::vector<int> m_shownAlpha;    // alpha channels with their eye on
    int m_historySource = 0;
    std::vector<Guide> m_guides;
    std::vector<HistoryEntry> m_history;
    int m_historyIndex = -1;
    // The stroke being painted: which layer, on top of which history step, and (at its end) where.
    struct StrokeRegion {
        const Layer* historyRoot = nullptr;
        quint64 layerId = 0;
        QRect rect;
    };
    StrokeRegion m_stroke;
    QTimer m_liveTimer; // draws slow live filters again after a pause in painting
    void packHistory(size_t prev, const StrokeRegion& stroke);
    void joinHistory();
    mutable HistoryEntry m_unpacked;                 // last packed step asked for with stateAt()
    mutable std::weak_ptr<Layer> m_unpackedFor;
    mutable quint64 m_unpackedPage = 0;
    std::vector<Snapshot> m_snapshots;
    int m_activeSnapshot = -1;
    int m_sourceSnapshot = -1;
};
