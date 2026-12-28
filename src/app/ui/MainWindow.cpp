#include "MainWindow.h"

#include "AppSettings.h"
#include "ChromeHider.h"
#include "CollapsibleSection.h"
#include "CopySettingsDialog.h"
#include "CropOverlay.h"
#include "CropSpans.h"
#include "CullingActions.h"
#include "DebugDiagnostics.h"
#include "DebugLog.h"
#include "DebugWindow.h"
#include "DeleteSettingsDialog.h"
#include "DevelopPanel.h"
#include "DisplayImage.h"
#include "ExportDialog.h"
#include "ExternalToolRunDialog.h"
#include "ExternalToolsDialog.h"
#include "FilmStrip.h"
#include "FolderResult.h"
#include "HistogramPanel.h"
#include "HistoryModel.h"
#include "LensPickerDialog.h"
#include "MaskOverlay.h"
#include "MasksPanel.h"
#include "PhotoView.h"
#include "RenderDelay.h"
#include "RenderProgressPie.h"
#include "SettingPresentation.h"
#include "SettingsDeletion.h"
#include "SettingsDialog.h"
#include "SnapshotModel.h"
#include "SpotEditing.h"
#include "SpotOverlay.h"
#include "SpotPresentation.h"
#include "StatusLine.h"
#include "ThumbnailCache.h"
#include "ThumbnailWorker.h"
#include "TimingTrace.h"
#include "ViewTransform.h"

#include <ColorEncoding.h>
#include <Develop.h>
#include <DevelopedFrame.h>
#include <Diagnostics.h>
#include <Edits.h>
#include <ExportBatch.h>
#include <ExportNaming.h>
#include <ExternalToolRun.h>
#include <ExternalTools.h>
#include <ImageBuffer.h>
#include <ImageImport.h>
#include <LensResolution.h>
#include <LocalAdjustmentEdits.h>
#include <Photo.h>
#include <RenderDevice.h>
#include <Shot.h>
#include <Sidecar.h>
#include <SnapshotThumbnails.h>
#include <SpotEdits.h>
#include <WhiteBalance.h>

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QContextMenuEvent>
#include <QDateTime>
#include <QDesktopServices>
#include <QDockWidget>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QImage>
#include <QInputDialog>
#include <QItemSelectionModel>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QLocale>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMetaObject>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QScopeGuard>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStatusTipEvent>
#include <QString>
#include <QStringList>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTabBar>
#include <QTabWidget>
#include <QToolButton>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>
#include <QWindowStateChangeEvent>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iterator>
#include <map>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>

namespace arraw::app {

namespace {

/// Where the snapshot menu opens in the tree's viewport when no row is selected.
const QPoint kEmptyTreeMenuAnchor(8, 8);

/// Index of the Adjustments tab of the develop dock.
constexpr int adjustmentsTab = 0;
/// Index of the Masks tab of the develop dock.
constexpr int masksTab = 1;
/// Index of the Spots tab of the develop dock.
constexpr int spotsTab = 2;

/// @brief Log that passes everything on and notes whether a sidecar was unreadable.
class SidecarWatch final : public DiagnosticLog {
public:
    /// @brief Wraps the log everything is passed on to.
    /// @param next Log that receives every diagnostic; must outlive this one.
    explicit SidecarWatch(DiagnosticLog& next) : next_(next) {}

    void record(const Diagnostic& diagnostic) override {
        unreadable = unreadable || diagnostic.notice == Notice::SidecarUnreadable;
        next_.record(diagnostic);
    }

    /// @brief Whether a sidecar was reported unreadable.
    bool unreadable = false;

private:
    DiagnosticLog& next_;
};

/// @brief Tells whether a mask of the state is a brush.
bool isBrushMask(const DevelopState& state, LocalAdjustmentId id) {
    const LocalAdjustment* mask = findLocalAdjustment(state, id);
    return mask != nullptr && std::holds_alternative<BrushMask>(mask->shape);
}

/// @brief Converts a filesystem path to a Qt string, through UTF-16.
QString toQString(const std::filesystem::path& path) {
    return QString::fromStdU16String(path.u16string());
}

/// Key of the preset the export dialog last ended on.
const QString exportPresetKey = QStringLiteral("export/preset");

/// @brief Reads the name of the preset the export dialog last ended on.
std::optional<std::string> rememberedExportPreset(const QSettings& store) {
    const QString name = store.value(exportPresetKey).toString();
    if (name.isEmpty()) {
        return std::nullopt;
    }
    return name.toStdString();
}

/// @brief Stores the name of the preset the export dialog ended on, or forgets it.
void rememberExportPreset(const std::optional<std::string>& name, QSettings& store) {
    if (name) {
        store.setValue(exportPresetKey, QString::fromStdString(*name));
    } else {
        store.remove(exportPresetKey);
    }
}

/// @brief Reduces a state to what the crop mode shows (ADR 040, ADR 037).
///
/// The photograph keeps its turns and flips but is neither straightened nor
/// cropped, and the effects, which follow the crop, are left off.
DevelopState uncroppedState(DevelopState state) {
    state.settings.geometry.straighten = 0.0;
    state.settings.geometry.crop = {};
    state.settings.effects = {};
    return state;
}

} // namespace

MainWindow::MainWindow(DebugLog& debugLog, QWidget* parent, PhotoLoader::Decoder decoder,
                       LensDatabaseSource lensDatabase)
    : QMainWindow(parent), debugLog_(debugLog), runningSettings_([] {
          QSettings store;
          return restoreAppSettings(store);
      }()),
      lensSource_(lensDatabase ? std::move(lensDatabase) : systemLensDatabase()),
      previewRenderer_(
          [this](PreviewResult result) {
              // On the worker thread. Dropped if the window is gone by the time the
              // GUI thread would run it.
              QMetaObject::invokeMethod(
                  this, [this, result = std::move(result)] { showResult(result); },
                  Qt::QueuedConnection);
          },
          appDevicePolicy(runningSettings_, currentDeviceEnvironment()),
          [this](std::uint64_t request, const Progress& progress) {
              // On the worker thread, already thinned to about thirty a second.
              QMetaObject::invokeMethod(
                  this,
                  [this, request, progress] {
                      showRenderProgress(request, progress.fraction, progress.step);
                  },
                  Qt::QueuedConnection);
          },
          appDeviceFactory(runningSettings_), currentDeviceEnvironment()),
      histogramCounter_([this](HistogramCount count) {
          // On the counter thread. Dropped if the window is gone by the time the GUI thread
          // would run it.
          QMetaObject::invokeMethod(
              this, [this, count = std::move(count)] { showHistogram(count); },
              Qt::QueuedConnection);
      }),
      exportQueue_(
          [this](ExportResult result) {
              // On the worker thread, as the preview's.
              QMetaObject::invokeMethod(
                  this, [this, result = std::move(result)] { showExportResult(result); },
                  Qt::QueuedConnection);
          },
          appDevicePolicy(runningSettings_, currentDeviceEnvironment()),
          appDeviceFactory(runningSettings_), lensSource_, currentDeviceEnvironment(), {},
          [this](std::uint64_t id) {
              // On the worker thread, after the job's last result, which is queued first.
              QMetaObject::invokeMethod(
                  this, [this, id] { finishExport(id); }, Qt::QueuedConnection);
          }),
      externalToolQueue_(
          [this](std::uint64_t id, ExternalToolResult result) {
              // On the worker thread, as the preview's.
              QMetaObject::invokeMethod(
                  this,
                  [this, id, result = std::move(result)]() mutable {
                      finishExternalTool(id, std::move(result));
                  },
                  Qt::QueuedConnection);
          },
          appDevicePolicy(runningSettings_, currentDeviceEnvironment()),
          appDeviceFactory(runningSettings_),
          [this](std::uint64_t id, const ToolProgress& progress) {
              // On the worker thread; a report per frame or step, so no thinning.
              QMetaObject::invokeMethod(
                  this, [this, id, progress] { showExternalToolProgress(id, progress); },
                  Qt::QueuedConnection);
          }),
      photoLoader_(
          ThumbnailCache(ThumbnailCache::defaultRoot()),
          [this](DecodedPhoto result) {
              // On the decode thread, as the preview's.
              QMetaObject::invokeMethod(
                  this, [this, result = std::move(result)] { decodeLanded(result); },
                  Qt::QueuedConnection);
          },
          [this](CameraPreview preview) {
              QMetaObject::invokeMethod(
                  this, [this, preview = std::move(preview)] { cameraPreviewLanded(preview); },
                  Qt::QueuedConnection);
          },
          [this](std::uint64_t request, const Progress& progress) {
              // A decode reports a handful of times: no thinning needed.
              QMetaObject::invokeMethod(
                  this,
                  [this, request, progress] {
                      if (request == decodeRequest_ || request == redecodeRequest_) {
                          renderIndicator_->report(progress.fraction, progress.step);
                      }
                  },
                  Qt::QueuedConnection);
          },
          decoder ? std::move(decoder) : PhotoLoader::imageDecoder(&debugLog.diagnostics)),
      snapshotWriter_([this](SnapshotWriteResult result) {
          // On the writer thread. Dropped if the window is gone by the time the GUI thread would
          // run it.
          QMetaObject::invokeMethod(
              this, [this, result = std::move(result)] { snapshotWriteLanded(result); },
              Qt::QueuedConnection);
      }),
      pasteWriter_([this](PasteWriteResult result) {
          QMetaObject::invokeMethod(
              this, [this, result = std::move(result)] { pasteWriteLanded(result); },
              Qt::QueuedConnection);
      }) {
    try {
        exportPresets_.emplace(ExportPresetStore::standard());
    } catch (const std::exception& error) {
        DebugDiagnostics log(debugLog_.diagnostics);
        log.record({.notice = Notice::ExportPresetsUnreadable,
                    .severity = Severity::Warning,
                    .values = {std::string("no export presets directory: ") + error.what()}});
    }
    filmStrip_ = new FilmStrip(this, ThumbnailCache(ThumbnailCache::defaultRoot()), lensSource_);
    {
        QSettings store;
        filmStrip_->setIncludeSubfolders(restoreIncludeSubfolders(store));
        filmStrip_->setMaxWatchedFolders(restoreMaxWatchedFolders(store));
    }
    connect(filmStrip_, &FilmStrip::includeSubfoldersToggled, this, [](bool include) {
        QSettings store;
        saveIncludeSubfolders(include, store);
    });
    buildMenu();
    buildStatusBar();
    buildImageView();
    buildDevelopDock();
    buildHistoryDock();
    buildFilmStripDock();
    buildPanelActions();

    // After the docks' toggles: the strip's folder walked again, for what no watch reports.
    viewMenu_->addSeparator();
    refreshFolderAction_ = viewMenu_->addAction(tr("&Refresh Folder"));
    refreshFolderAction_->setObjectName("refreshFolderAction");
    // F5 everywhere, and the platform's Refresh keys besides (review R1).
    refreshFolderAction_->setShortcuts(refreshFolderKeys());
    refreshFolderAction_->setEnabled(false);
    connect(refreshFolderAction_, &QAction::triggered, filmStrip_, &FilmStrip::refreshFolder);
    connect(filmStrip_, &FilmStrip::folderChanged, this,
            [this] { refreshFolderAction_->setEnabled(!filmStrip_->folder().empty()); });
    // Also on the window, so the key outlives a hidden menu bar.
    addAction(refreshFolderAction_);

    // Last in the View menu.
    viewMenu_->addSeparator();
    QAction* debugAction = viewMenu_->addAction(tr("&Debug Log"));
    debugAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_D));
    connect(debugAction, &QAction::triggered, this, &MainWindow::showDebugWindow);
    // Also on the window, so the shortcut outlives a hidden menu bar.
    addAction(debugAction);
    keepMenuShortcutsOnWindow(menuBar());

    cancelPickShortcut_ = new QShortcut(Qt::Key_Escape, this);
    cancelPickShortcut_->setEnabled(false);
    connect(cancelPickShortcut_, &QShortcut::activated, this, [this] { setPicking(false); });

    // The crop mode's keys wherever the focus is, such as on a button the mouse just used;
    // the overlay claims them itself when it has the focus (ADR 040). Reject gives X up
    // while the mode is on, and the picker Esc, so no two shortcuts share a key.
    CropOverlay* crop = &photoView_->cropOverlay();
    const auto addCropShortcut = [this](QKeyCombination key, const std::function<void()>& act) {
        auto* shortcut = new QShortcut(QKeySequence(key), this);
        shortcut->setEnabled(false);
        connect(shortcut, &QShortcut::activated, this, act);
        cropShortcuts_.push_back(shortcut);
    };
    addCropShortcut(QKeyCombination(Qt::Key_Return), [crop] { crop->accept(); });
    addCropShortcut(QKeyCombination(Qt::KeypadModifier, Qt::Key_Enter), [crop] { crop->accept(); });
    addCropShortcut(QKeyCombination(Qt::Key_Escape), [crop] { crop->dismiss(); });
    addCropShortcut(QKeyCombination(Qt::Key_O), [crop] { crop->cycleGuide(); });
    addCropShortcut(QKeyCombination(Qt::Key_X), [crop] {
        crop->edit([](CropEditing& editing) { editing.swapOrientation(); });
    });

    // The mask mode's keys wherever the focus is, as the crop mode's; the overlay claims them
    // itself when it has the focus. Esc is the picker's and the crop mode's elsewhere, and
    // neither is on while this mode is.
    MaskOverlay* masks = &photoView_->maskOverlay();
    const auto addMaskShortcut = [this](QKeyCombination key, const std::function<void()>& act) {
        auto* shortcut = new QShortcut(QKeySequence(key), this);
        shortcut->setEnabled(false);
        connect(shortcut, &QShortcut::activated, this, act);
        maskShortcuts_.push_back(shortcut);
    };
    addMaskShortcut(QKeyCombination(Qt::Key_Escape), [masks] { masks->escape(); });
    addMaskShortcut(QKeyCombination(Qt::Key_O), [masks] { masks->toggleOverlay(); });
    addMaskShortcut(QKeyCombination(Qt::Key_Delete), [masks] { masks->deleteSelected(); });
    addMaskShortcut(QKeyCombination(Qt::Key_Backspace), [masks] { masks->deleteSelected(); });
    // The brush's keys, acting only while the tool paints. Shift+[ arrives as the brace on a US
    // layout, so the braces are registered as keys of their own (ADR 044).
    addMaskShortcut(QKeyCombination(Qt::Key_BracketLeft),
                    [this] { changeBrush(resized(brushSettings_, -1)); });
    addMaskShortcut(QKeyCombination(Qt::Key_BracketRight),
                    [this] { changeBrush(resized(brushSettings_, 1)); });
    addMaskShortcut(QKeyCombination(Qt::Key_BraceLeft),
                    [this] { changeBrush(hardened(brushSettings_, -1)); });
    addMaskShortcut(QKeyCombination(Qt::Key_BraceRight),
                    [this] { changeBrush(hardened(brushSettings_, 1)); });
    addMaskShortcut(QKeyCombination(Qt::Key_E), [this] {
        BrushSettings flipped = brushSettings_;
        flipped.erase = !flipped.erase;
        changeBrush(flipped);
    });

    // The spot mode's keys, as the mask mode's. Never on together with the mask ones: two
    // enabled shortcuts on one key fire neither.
    SpotOverlay* spots = &photoView_->spotOverlay();
    const auto addSpotShortcut = [this](QKeyCombination key, const std::function<void()>& act) {
        auto* shortcut = new QShortcut(QKeySequence(key), this);
        shortcut->setEnabled(false);
        connect(shortcut, &QShortcut::activated, this, act);
        spotShortcuts_.push_back(shortcut);
    };
    addSpotShortcut(QKeyCombination(Qt::Key_Escape), [spots] { spots->escape(); });
    addSpotShortcut(QKeyCombination(Qt::Key_O), [spots] { spots->toggleMarks(); });
    addSpotShortcut(QKeyCombination(Qt::Key_Delete), [spots] { spots->deleteSelected(); });
    addSpotShortcut(QKeyCombination(Qt::Key_Backspace), [spots] { spots->deleteSelected(); });
    addSpotShortcut(QKeyCombination(Qt::Key_BracketLeft), [this] { stepSpotRadius(-1); });
    addSpotShortcut(QKeyCombination(Qt::Key_BracketRight), [this] { stepSpotRadius(1); });

    // Long enough to coalesce the events of a drag, short enough to feel prompt.
    resizeTimer_.setSingleShot(true);
    resizeTimer_.setInterval(100);
    connect(&resizeTimer_, &QTimer::timeout, this, &MainWindow::requestRender);
    interactionTimer_.setSingleShot(true);
    interactionTimer_.setInterval(0);
    connect(&interactionTimer_, &QTimer::timeout, this, &MainWindow::requestRender);
    // A noise reduction drag waits for the hand to rest (ADR 039); the edit itself is not held.
    noiseReductionTimer_.setSingleShot(true);
    noiseReductionTimer_.setInterval(app::noiseReductionRenderDelay);
    connect(&noiseReductionTimer_, &QTimer::timeout, this, &MainWindow::requestRender);

    // No size to restore yet: two thirds of the screen, so the first photograph
    // is fitted to something worth looking at.
    if (const QScreen* screenOfWindow = screen()) {
        resize(screenOfWindow->availableGeometry().size() * 2 / 3);
    }

    // The database loads off this thread (ADR 043, ADR 050); the lens switches wait for it.
    lensLoader_ = std::jthread([this] {
        const LensDatabase* database = nullptr;
        try {
            database = &lensSource_();
        } catch (const std::exception&) {
            // A source that cannot give one is a database that is not there.
            static const LensDatabase none = LensDatabase::fromDirectory({});
            database = &none;
        }
        QMetaObject::invokeMethod(
            this, [this, database] { lensDatabaseLoaded(database); }, Qt::QueuedConnection);
    });
}

bool MainWindow::event(QEvent* event) {
    // QMainWindow would show a status tip in the QStatusBar, hiding the whole line.
    if (event->type() == QEvent::StatusTip) {
        statusLine_->showMessage(static_cast<QStatusTipEvent*>(event)->tip());
        event->accept();
        return true;
    }
    return QMainWindow::event(event);
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    if (watched == photoView_ && open_ &&
        (event->type() == QEvent::Resize || event->type() == QEvent::DevicePixelRatioChange)) {
        resizeTimer_.start();
    }
    if (snapshotTree_ != nullptr) {
        if (event->type() == QEvent::MouseButtonPress ||
            event->type() == QEvent::MouseButtonDblClick) {
            if (watched == snapshotTree_->viewport() &&
                static_cast<QMouseEvent*>(event)->button() == Qt::RightButton) {
                return true;
            }
        } else if (event->type() == QEvent::ContextMenu && watched == snapshotTree_ &&
                   static_cast<QContextMenuEvent*>(event)->reason() ==
                       QContextMenuEvent::Keyboard) {
            // The menu key: the selected row is the target, and the menu opens below it.
            const QModelIndexList rows = snapshotTree_->selectionModel()->selectedRows();
            QPoint where = kEmptyTreeMenuAnchor;
            std::optional<SnapshotId> id;
            if (!rows.isEmpty()) {
                id = snapshotModel_->idOf(rows.first());
                snapshotTree_->scrollTo(rows.first());
                where = snapshotTree_->visualRect(rows.first()).bottomLeft();
                const QRect inside = snapshotTree_->viewport()->rect();
                where = {std::clamp(where.x(), inside.left(), inside.right()),
                         std::clamp(where.y(), inside.top(), inside.bottom())};
            }
            showSnapshotContextMenu(snapshotTree_->viewport()->mapToGlobal(where), id);
            return true;
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::buildMenu() {
    QMenu* fileMenu = menuBar()->addMenu(tr("&File"));

    QAction* openAction = fileMenu->addAction(tr("&Open…"));
    openAction->setObjectName("openAction");
    openAction->setShortcut(QKeySequence::Open);
    connect(openAction, &QAction::triggered, this, &MainWindow::openFileWithDialog);

    QAction* openFolderAction = fileMenu->addAction(tr("Open &Folder…"));
    openFolderAction->setObjectName("openFolderAction");
    openFolderAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O));
    connect(openFolderAction, &QAction::triggered, this, &MainWindow::openFolderWithDialog);

    saveAction_ = fileMenu->addAction(tr("&Save Adjustments"));
    saveAction_->setObjectName("saveAction");
    saveAction_->setShortcut(QKeySequence::Save);
    saveAction_->setEnabled(false);
    connect(saveAction_, &QAction::triggered, this, [this] { saveAdjustments(); });

    exportAction_ = fileMenu->addAction(tr("&Export…"));
    exportAction_->setObjectName("exportAction");
    exportAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_E));
    exportAction_->setEnabled(false);
    connect(exportAction_, &QAction::triggered, this, &MainWindow::exportWithDialog);

    exportPresetMenu_ = fileMenu->addMenu(tr("Export with &Preset"));
    exportPresetMenu_->setObjectName("exportPresetMenu");
    exportPresetMenu_->menuAction()->setEnabled(false);
    connect(exportPresetMenu_, &QMenu::aboutToShow, this, [this] {
        fillExportPresetMenu(*exportPresetMenu_,
                             [this](const ExportSettings& settings) { exportPhotoWith(settings); });
    });

    mergeMenu_ = fileMenu->addMenu(tr("&Merge"));
    mergeMenu_->setObjectName("mergeMenu");
    connect(mergeMenu_, &QMenu::aboutToShow, this, [this] {
        QStringList primaries;
        for (const std::filesystem::path& shot : filmStrip_->targets()) {
            primaries << toQString(shot);
        }
        // The open photograph alone when the strip shows no folder around it.
        if (primaries.isEmpty() && open_) {
            primaries << toQString(open_->session.photo().path());
        }
        fillMergeMenu(*mergeMenu_, primaries);
    });

    fileMenu->addSeparator();
    QAction* quitAction = fileMenu->addAction(tr("&Quit"));
    quitAction->setObjectName("quitAction");
    quitAction->setShortcut(QKeySequence::Quit);
    connect(quitAction, &QAction::triggered, this, [this] { close(); });

    QMenu* editMenu = menuBar()->addMenu(tr("&Edit"));
    undoAction_ = editMenu->addAction(tr("&Undo"));
    undoAction_->setObjectName("undoAction");
    undoAction_->setShortcuts(QKeySequence::Undo);
    undoAction_->setEnabled(false);
    connect(undoAction_, &QAction::triggered, this, [this] {
        guarded([this] {
            developPanel_->finishPendingEdit();
            if (photoView_->isCropMode()) {
                // Back through the session's gestures, never past its start (ADR 040).
                photoView_->cropOverlay().undo();
                return;
            }
            // A drag under way stops being tracked; the session commits it and takes it back.
            abandonOverlayDrags();
            open_->session.undo();
            refreshPanel();
        });
    });
    redoAction_ = editMenu->addAction(tr("&Redo"));
    redoAction_->setObjectName("redoAction");
    // Every binding the platform has: Ctrl+Shift+Z as well as Ctrl+Y where both are usual.
    redoAction_->setShortcuts(QKeySequence::Redo);
    redoAction_->setEnabled(false);
    connect(redoAction_, &QAction::triggered, this, [this] {
        guarded([this] {
            developPanel_->finishPendingEdit();
            if (photoView_->isCropMode()) {
                photoView_->cropOverlay().redo();
                return;
            }
            abandonOverlayDrags();
            open_->session.redo();
            refreshPanel();
        });
    });

    editMenu->addSeparator();
    copyAction_ = editMenu->addAction(tr("&Copy Settings…"));
    copyAction_->setObjectName("copySettingsAction");
    copyAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_C));
    copyAction_->setEnabled(false);
    connect(copyAction_, &QAction::triggered, this, &MainWindow::copySettings);
    pasteAction_ = editMenu->addAction(tr("&Paste Settings"));
    pasteAction_->setObjectName("pasteSettingsAction");
    pasteAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_V));
    pasteAction_->setEnabled(false);
    connect(pasteAction_, &QAction::triggered, this, &MainWindow::pasteSettings);
    resetAllAction_ = editMenu->addAction(tr("&Reset All Settings…"));
    resetAllAction_->setObjectName("resetAllAction");
#ifndef Q_OS_MACOS
    // Shift+Cmd+R is Refresh Folder on macOS, and two actions on one key run neither.
    resetAllAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_R));
#endif
    resetAllAction_->setEnabled(false);
    connect(resetAllAction_, &QAction::triggered, this, &MainWindow::resetAllSettings);

    editMenu->addSeparator();
    QAction* settingsAction = editMenu->addAction(tr("&Settings…"));
    settingsAction->setObjectName("settingsAction");
    settingsAction->setMenuRole(QAction::PreferencesRole);
    settingsAction->setShortcut(QKeySequence::Preferences);
    connect(settingsAction, &QAction::triggered, this, &MainWindow::showSettings);

    photoMenu_ = menuBar()->addMenu(tr("&Photo"));
    cropAction_ = photoMenu_->addAction(tr("&Crop && Straighten"));
    cropAction_->setObjectName("cropAction");
    cropAction_->setShortcut(QKeySequence(Qt::Key_C));
    cropAction_->setCheckable(true);
    cropAction_->setEnabled(false);
    connect(cropAction_, &QAction::triggered, this, &MainWindow::setCropMode);
    maskAction_ = photoMenu_->addAction(tr("&Masks"));
    maskAction_->setObjectName("maskAction");
    maskAction_->setShortcut(QKeySequence(Qt::Key_M));
    maskAction_->setCheckable(true);
    maskAction_->setEnabled(false);
    connect(maskAction_, &QAction::triggered, this, &MainWindow::setMaskMode);
    spotAction_ = photoMenu_->addAction(tr("&Spots"));
    spotAction_->setObjectName("spotAction");
    spotAction_->setShortcut(QKeySequence(Qt::Key_Q));
    spotAction_->setCheckable(true);
    spotAction_->setEnabled(false);
    connect(spotAction_, &QAction::triggered, this, &MainWindow::setSpotMode);
    photoMenu_->addSeparator();
    const auto addGeometryAction = [this](const QString& name, const QString& text,
                                          const QKeySequence& shortcut, GeometryCommand command) {
        QAction* action = photoMenu_->addAction(text);
        action->setObjectName(name);
        if (!shortcut.isEmpty()) {
            action->setShortcut(shortcut);
        }
        action->setEnabled(false);
        connect(action, &QAction::triggered, this,
                [this, command = std::move(command)] { editGeometry(command); });
        geometryActions_.push_back(action);
    };
    addGeometryAction("rotateLeftAction", tr("Rotate &Left"),
                      QKeySequence(Qt::CTRL | Qt::Key_BracketLeft),
                      {[](CropEditing& editing) { editing.turn(false); },
                       [](const ImageMetadata& photo, DevelopState state) {
                           return turned(photo, std::move(state), false);
                       }});
    addGeometryAction("rotateRightAction", tr("Rotate &Right"),
                      QKeySequence(Qt::CTRL | Qt::Key_BracketRight),
                      {[](CropEditing& editing) { editing.turn(true); },
                       [](const ImageMetadata& photo, DevelopState state) {
                           return turned(photo, std::move(state), true);
                       }});
    addGeometryAction("flipHorizontalAction", tr("Flip &Horizontal"), {},
                      {[](CropEditing& editing) { editing.flip(true); },
                       [](const ImageMetadata& photo, DevelopState state) {
                           return flipped(photo, std::move(state), true);
                       }});
    addGeometryAction("flipVerticalAction", tr("Flip &Vertical"), {},
                      {[](CropEditing& editing) { editing.flip(false); },
                       [](const ImageMetadata& photo, DevelopState state) {
                           return flipped(photo, std::move(state), false);
                       }});

    // Rating, colour labels and stepping follow the geometry in the same menu, as in Lightroom.
    photoMenu_->addSeparator();
    culling_ = new CullingActions(*this, *filmStrip_, *photoMenu_);

    buildZoomControls();
}

MainWindow::~MainWindow() {
    // The panel is deleted by ~QWidget, after the members are gone, and hiding it emits
    // curveHistogramWantedChanged into a lambda that uses previewRenderer_.
    if (developPanel_ != nullptr) {
        developPanel_->disconnect(this);
    }
    // Hiding the dock while the window comes down must not reach the counter.
    if (developDock_ != nullptr) {
        developDock_->disconnect(this);
    }
    if (histogramSection_ != nullptr) {
        histogramSection_->disconnect(this);
    }
    // The tree's selection changes as its model goes, into lambdas that use the session.
    if (snapshotTree_ != nullptr) {
        snapshotTree_->selectionModel()->disconnect(this);
        snapshotTree_->disconnect(this);
    }
    if (photoView_ != nullptr) {
        // Hiding or deactivating the overlay while the window comes down must not reach it.
        photoView_->maskOverlay().disconnect(this);
        photoView_->spotOverlay().disconnect(this);
    }
}

void MainWindow::showSettings() {
    QSettings saved;
    SettingsDialog dialog(restoreAppSettings(saved), this);
    while (dialog.exec() == QDialog::Accepted) {
        QSettings store;
        saveAppSettings(dialog.settings(), store);
        store.sync();
        if (store.status() == QSettings::NoError) {
            statusLine_->showMessage(
                tr("Settings saved. Restart Arraw to apply processing changes."), 6000);
            return;
        }
        QMessageBox::warning(this, tr("Could not save settings"),
                             tr("Check that the application settings location is writable."));
    }
}

void MainWindow::buildZoomControls() {
    viewMenu_ = menuBar()->addMenu(tr("&View"));
    QMenu* zoomMenu = viewMenu_->addMenu(tr("&Zoom"));

    zoomInAction_ = zoomMenu->addAction(tr("Zoom &In"));
    zoomInAction_->setObjectName("zoomInAction");
    zoomInAction_->setShortcut(QKeySequence::ZoomIn);
    connect(zoomInAction_, &QAction::triggered, this, [this] { photoView_->zoomBy(2.0); });
    zoomOutAction_ = zoomMenu->addAction(tr("Zoom &Out"));
    zoomOutAction_->setObjectName("zoomOutAction");
    zoomOutAction_->setShortcut(QKeySequence::ZoomOut);
    connect(zoomOutAction_, &QAction::triggered, this, [this] { photoView_->zoomBy(0.5); });
    zoomMenu->addSeparator();

    // One list of actions, in the menu and in the button's dropdown alike.
    zoomGroup_ = new QActionGroup(this);
    zoomGroup_->setExclusive(true);
    auto* fitAction = new QAction(tr("&Fit"), this);
    fitAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_0));
    connect(fitAction, &QAction::triggered, this, [this] { photoView_->zoomToFit(); });
    fitAction->setObjectName("zoomFitAction");
    zoomActions_.push_back(fitAction);
    for (const double preset : zoomPresets) {
        auto* action = new QAction(zoomPercentLabel(preset), this);
        connect(action, &QAction::triggered, this, [this, preset] { photoView_->zoomTo(preset); });
        action->setObjectName(QString("zoom%1Action").arg(qRound(preset * 100)));
        zoomActions_.push_back(action);
    }
    auto* dropdown = new QMenu(this);
    for (QAction* action : zoomActions_) {
        action->setCheckable(true);
        zoomGroup_->addAction(action);
        zoomMenu->addAction(action);
        dropdown->addAction(action);
    }

    zoomButton_ = new QToolButton(this);
    zoomButton_->setPopupMode(QToolButton::InstantPopup);
    zoomButton_->setAutoRaise(true);
    zoomButton_->setMenu(dropdown);
    zoomButton_->setToolTip(tr("Zoom"));
}

void MainWindow::updateZoomControls() {
    // The crop mode always fits the whole photograph.
    const bool enabled = hasPixels() && !photoView_->isCropMode();
    zoomButton_->setEnabled(enabled);
    zoomInAction_->setEnabled(enabled);
    zoomOutAction_->setEnabled(enabled);
    for (QAction* action : zoomActions_) {
        action->setEnabled(enabled);
    }
    const bool fit = photoView_->isFit();
    const double zoom = photoView_->zoom();
    zoomButton_->setText(enabled ? zoomLabel(zoom, fit) : tr("Fit"));
    // The preset the zoom is, or none: a wheel zoom is between them.
    const int preset = fit ? -1 : matchingZoomPreset(zoom);
    for (std::size_t i = 0; i < zoomActions_.size(); ++i) {
        zoomActions_[i]->setChecked(enabled && (i == 0 ? fit : static_cast<int>(i) - 1 == preset));
    }
    if (!enabled || (!fit && preset < 0)) {
        // Exclusive groups keep one ticked; a zoom between presets ticks none.
        zoomGroup_->setExclusive(false);
        for (QAction* action : zoomActions_) {
            action->setChecked(false);
        }
        zoomGroup_->setExclusive(true);
    }
}

void MainWindow::buildDevelopDock() {
    developPanel_ = new DevelopPanel;
    // Each tab scrolls on its own. A click on a button that takes no focus would otherwise
    // give it to the scroll area, the nearest ancestor that takes it, and the photo view, or
    // the crop mode, would lose its keys (ADR 040). The tabs scroll with the wheel and their
    // scroll bars.
    const auto scrolling = [](QWidget* content) {
        auto* scroll = new QScrollArea;
        scroll->setWidget(content);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setFocusPolicy(Qt::NoFocus);
        return scroll;
    };
    auto* adjustments = scrolling(developPanel_);
    auto* masks = scrolling(developPanel_->masksPanel());
    auto* spots = scrolling(developPanel_->spotsPanel());

    // The tab follows the mask mode, and choosing one enters or leaves it (ADR 048). The tab
    // bar takes no focus, for the same reason as the scroll areas.
    developTabs_ = new QTabWidget;
    developTabs_->setObjectName("developTabs");
    developTabs_->setFocusPolicy(Qt::NoFocus);
    developTabs_->tabBar()->setFocusPolicy(Qt::NoFocus);
    developTabs_->setDocumentMode(true);
    developTabs_->addTab(adjustments, tr("Adjustments"));
    developTabs_->addTab(masks, tr("Masks"));
    developTabs_->addTab(spots, tr("Spots"));
    connect(developTabs_, &QTabWidget::currentChanged, this, [this](int index) {
        if (index == masksTab) {
            setMaskMode(true);
        } else if (index == spotsTab) {
            setSpotMode(true);
        } else {
            leaveMaskMode();
            leaveSpotMode();
        }
        // The tab widget has already hidden the Masks or Spots page and passed its focus on, to
        // the Adjustments controls or the tab bar; keys belong to the photograph.
        if (index == adjustmentsTab && developTabs_->isAncestorOf(QApplication::focusWidget())) {
            photoView_->setFocus();
        }
    });

    // Never narrower than the wider tab and a vertical scroll bar, so neither scrolls
    // sideways; it opens a little wider (DevelopPanel::defaultDockWidth()).
    developTabs_->setMinimumWidth(developPanel_->minimumDockWidth() +
                                  2 * adjustments->frameWidth());

    // The histogram on top, collapsible and remembered, then the tabs (ADR 055, section 7).
    histogramSection_ = new CollapsibleSection("histogram", tr("Histogram"));
    histogramPanel_ = new HistogramPanel;
    auto* histogramLayout = new QVBoxLayout(histogramSection_->body());
    histogramLayout->setContentsMargins(0, 0, 0, 0);
    histogramLayout->addWidget(histogramPanel_);
    auto* column = new QWidget;
    auto* columnLayout = new QVBoxLayout(column);
    columnLayout->setContentsMargins(0, 0, 0, 0);
    columnLayout->setSpacing(0);
    columnLayout->addWidget(histogramSection_);
    // Above the tabs, so that it shows on both (ADR 048).
    resetAllButton_ = new QPushButton(tr("Reset All"));
    resetAllButton_->setObjectName("resetAllButton");
    resetAllButton_->setToolTip(tr("Puts every setting of the photograph back to its default."));
    resetAllButton_->setEnabled(false);
    connect(resetAllButton_, &QPushButton::clicked, this, [this] { resetAllAction_->trigger(); });
    columnLayout->addWidget(resetAllButton_);
    columnLayout->addWidget(developTabs_, 1);
    connect(histogramSection_, &CollapsibleSection::toggled, this,
            [this] { histogramGateChanged(); });
    connect(photoView_, &PhotoView::pointerColourChanged, histogramPanel_,
            &HistogramPanel::setPointerColour);
    connect(&photoView_->cropOverlay(), &CropOverlay::pointerColourChanged, histogramPanel_,
            &HistogramPanel::setPointerColour);

    auto* dock = new QDockWidget(tr("Develop"), this);
    // Closable, and nothing else: QDockWidget offers a toggle action only to a closable dock.
    dock->setObjectName("DevelopDock");
    dock->setFeatures(QDockWidget::DockWidgetClosable);
    dock->setWidget(column);
    connect(dock, &QDockWidget::visibilityChanged, this, [this] { histogramGateChanged(); });
    dock->setEnabled(false);
    addDockWidget(Qt::RightDockWidgetArea, dock);
    resizeDocks({dock}, {developPanel_->defaultDockWidth()}, Qt::Horizontal);
    developDock_ = dock;

    // In the crop mode the whole session is one edit (ADR 040): a panel edit
    // joins it rather than opening and closing one of its own.
    connect(developPanel_, &DevelopPanel::editStarted, this, &MainWindow::beginEdit);
    connect(developPanel_, &DevelopPanel::stateEdited, this, &MainWindow::updateEdit);
    connect(developPanel_, &DevelopPanel::pickToggled, this, &MainWindow::setPicking);
    connect(developPanel_, &DevelopPanel::negativeChosen, this, &MainWindow::chooseNegative);
    connect(developPanel_, &DevelopPanel::negativeEdited, this, &MainWindow::updateNegativeEdit);
    connect(developPanel_, &DevelopPanel::chooseLensRequested, this, &MainWindow::chooseLens);
    connect(developPanel_, &DevelopPanel::resetLensRequested, this, &MainWindow::resetLens);

    // The Masks group and the overlay speak the same protocol, and share the slots above.
    connect(developPanel_, &DevelopPanel::maskSelected, this,
            [this](std::optional<LocalAdjustmentId> id) {
                selectMask(id);
                if (id) {
                    // Choosing a mask in the list is asking to work on it. Entering the mode
                    // moves the focus to the photograph; a keyboard user keeps the list.
                    QWidget* held = QApplication::focusWidget();
                    setMaskMode(true);
                    // A brush is painted on; another mask shows its handles instead.
                    if (isBrushMask(open_->session.photo().state(), *id)) {
                        setMaskTool(MaskTool::Brush);
                    } else if (photoView_->maskOverlay().painting()) {
                        setMaskTool(MaskTool::None);
                    }
                    if (held != nullptr && developDock_->isAncestorOf(held)) {
                        held->setFocus();
                    }
                }
            });
    // A click hands the keys to the photograph; moving in the list by keyboard keeps them.
    connect(developPanel_, &DevelopPanel::maskClicked, this, [this] {
        if (photoView_->isMaskMode()) {
            photoView_->maskOverlay().setFocus();
        }
    });
    connect(developPanel_, &DevelopPanel::maskToolChosen, this, &MainWindow::chooseMaskTool);
    {
        QSettings store;
        brushSettings_ = restoreBrushSettings(store);
    }
    developPanel_->setBrushSettings(brushSettings_);
    photoView_->maskOverlay().setBrushSettings(brushSettings_);
    connect(developPanel_, &DevelopPanel::brushSettingsChanged, this,
            [this](const BrushSettings& settings) {
                brushSettings_ = settings;
                photoView_->maskOverlay().setBrushSettings(settings);
                QSettings store;
                saveBrushSettings(settings, store);
            });
    connect(
        &photoView_->maskOverlay(), &MaskOverlay::brushRefused, this,
        [this](BrushRefusal, const QString& message) { statusLine_->showMessage(message, 6000); });
    connect(developPanel_, &DevelopPanel::overlayToggled, &photoView_->maskOverlay(),
            &MaskOverlay::setOverlayShown);
    MaskOverlay& overlay = photoView_->maskOverlay();
    connect(&overlay, &MaskOverlay::editStarted, this, &MainWindow::beginEdit);
    connect(&overlay, &MaskOverlay::stateEdited, this, &MainWindow::updateEdit);
    connect(&overlay, &MaskOverlay::editFinished, this, [this] { finishEdit(EditOrigin::Edit); });
    connect(&overlay, &MaskOverlay::editCancelled, this, &MainWindow::cancelEdit);
    connect(&overlay, &MaskOverlay::maskSelected, this, &MainWindow::selectMask);
    connect(&overlay, &MaskOverlay::toolChanged, this, &MainWindow::setMaskTool);
    connect(&overlay, &MaskOverlay::overlayToggled, developPanel_,
            &DevelopPanel::setMaskOverlayShown);
    connect(&overlay, &MaskOverlay::leaveRequested, this, &MainWindow::leaveMaskMode);

    // The Spots group and its overlay speak the same protocol.
    {
        QSettings store;
        spotStyle_ = restoreSpotStyle(store);
    }
    developPanel_->setSpotStyle(spotStyle_);
    photoView_->spotOverlay().setStyle(spotStyle_);
    developPanel_->setSpotResizer([this](const Spot& spot, float radius) {
        const auto map = photoView_->spotOverlay().mapping();
        if (map) {
            return resizedSpot(spot, radius, *map);
        }
        Spot out = spot;
        out.radius = radius;
        return out;
    });
    connect(developPanel_, &DevelopPanel::spotSelected, this, &MainWindow::selectSpot);
    connect(developPanel_, &DevelopPanel::spotClicked, this, [this] {
        if (photoView_->isSpotMode()) {
            photoView_->spotOverlay().setFocus();
        }
    });
    connect(developPanel_, &DevelopPanel::spotStyleChanged, this, &MainWindow::setSpotStyle);
    connect(developPanel_, &DevelopPanel::spotMarksToggled, &photoView_->spotOverlay(),
            &SpotOverlay::setMarksShown);
    SpotOverlay& spotOverlay = photoView_->spotOverlay();
    connect(&spotOverlay, &SpotOverlay::editStarted, this, &MainWindow::beginEdit);
    connect(&spotOverlay, &SpotOverlay::stateEdited, this, &MainWindow::updateEdit);
    connect(&spotOverlay, &SpotOverlay::editFinished, this,
            [this] { finishEdit(EditOrigin::Edit); });
    connect(&spotOverlay, &SpotOverlay::editCancelled, this, &MainWindow::cancelEdit);
    connect(&spotOverlay, &SpotOverlay::spotSelected, this, &MainWindow::selectSpot);
    connect(&spotOverlay, &SpotOverlay::marksToggled, developPanel_,
            &DevelopPanel::setSpotMarksShown);
    connect(&spotOverlay, &SpotOverlay::leaveRequested, this, &MainWindow::leaveSpotMode);
    connect(&spotOverlay, &SpotOverlay::refused, this,
            [this](const QString& message) { statusLine_->showMessage(message, 6000); });

    // The Crop group asks for what the menu and keys ask for; its button and the
    // action stay in step whoever flipped them.
    connect(developPanel_, &DevelopPanel::cropModeToggled, this, [this](bool cropping) {
        setCropMode(cropping);
        developPanel_->setCropMode(photoView_->isCropMode());
    });
    connect(cropAction_, &QAction::toggled, developPanel_, &DevelopPanel::setCropMode);
    connect(developPanel_, &DevelopPanel::straighteningToggled, this, [this](bool straightening) {
        setStraightening(straightening);
        developPanel_->setStraightening(photoView_->cropOverlay().isStraightening());
    });
    connect(&photoView_->cropOverlay(), &CropOverlay::straighteningChanged, developPanel_,
            &DevelopPanel::setStraightening);
    connect(developPanel_, &DevelopPanel::turned, this, [this](bool clockwise) {
        editGeometry({[clockwise](CropEditing& editing) { editing.turn(clockwise); },
                      [clockwise](const ImageMetadata& photo, DevelopState state) {
                          return turned(photo, std::move(state), clockwise);
                      }});
    });
    connect(developPanel_, &DevelopPanel::flipped, this, [this](bool horizontal) {
        editGeometry({[horizontal](CropEditing& editing) { editing.flip(horizontal); },
                      [horizontal](const ImageMetadata& photo, DevelopState state) {
                          return flipped(photo, std::move(state), horizontal);
                      }});
    });
    connect(developPanel_, &DevelopPanel::orientationSwapped, this, [this] {
        editGeometry({[](CropEditing& editing) { editing.swapOrientation(); },
                      [](const ImageMetadata& photo, DevelopState state) {
                          return withSwappedOrientation(photo, std::move(state));
                      }});
    });
    connect(developPanel_, &DevelopPanel::lockToggled, this, [this](bool locked) {
        editGeometry({[locked](CropEditing& editing) { editing.setLocked(locked); },
                      [locked](const ImageMetadata& photo, DevelopState state) {
                          return locked ? withLockedAspect(photo, std::move(state))
                                        : withAspect(photo, std::move(state), FreeCropAspect{});
                      }});
    });
    connect(developPanel_, &DevelopPanel::aspectChosen, this,
            [this](const CropAspect& aspect, bool matchOrientation) {
                // The menu's ratios are landscape; a portrait crop keeps its orientation.
                const auto chosenFor = [aspect, matchOrientation](const CropBox& crop) {
                    if (const auto* ratio = std::get_if<CropRatio>(&aspect);
                        ratio != nullptr && matchOrientation && crop.height > crop.width) {
                        return CropAspect{CropRatio{1.0 / ratio->widthOverHeight}};
                    }
                    return aspect;
                };
                editGeometry({[chosenFor](CropEditing& editing) {
                                  editing.setAspect(chosenFor(editing.crop()));
                              },
                              [chosenFor](const ImageMetadata& photo, DevelopState state) {
                                  const CropBox crop =
                                      cropFrameFor(shapeOf(photo), state.settings.geometry).crop;
                                  return withAspect(photo, std::move(state), chosenFor(crop));
                              }});
            });
    // The curve histogram costs a render (ADR 035): counted only while the editor shows.
    connect(developPanel_, &DevelopPanel::curveHistogramWantedChanged, this,
            [this](bool wanted) { previewRenderer_.setCurveHistogramWanted(wanted); });
    previewRenderer_.setCurveHistogramWanted(developPanel_->curveHistogramWanted());
    // Enter or Esc in a spin box ends the typing: the arrow keys are the window's again.
    connect(developPanel_, &DevelopPanel::focusReleased, photoView_,
            qOverload<>(&QWidget::setFocus));
    connect(developPanel_, &DevelopPanel::editFinished, this,
            [this] { finishEdit(developPanel_->editOrigin()); });
}

void MainWindow::beginEdit() {
    guarded([this] {
        if (photoView_->isCropMode()) {
            // One step of the crop session's history, however many changes it makes.
            photoView_->cropOverlay().beginStep();
        } else {
            open_->session.begin();
        }
    });
}

void MainWindow::updateEdit(const DevelopState& state) {
    guarded([this, &state] {
        // No edit is open after a failure cancelled one: the rest of that
        // drag is dropped, rather than failing again with every move.
        if (!open_->session.editing()) {
            // The session no longer has the stroke's edit: nothing may keep drawing it.
            if (photoView_->maskOverlay().stroking()) {
                photoView_->maskOverlay().abandonDrag();
            }
            return;
        }
        // Measured while painting: the whole handling of a stroke's update.
        std::optional<detail::TimingSpan> timing;
        if (photoView_->maskOverlay().stroking()) {
            timing.emplace("brush.update");
        }
        const DevelopState before = open_->session.photo().state();
        DevelopState next = state;
        next.settings.geometry = reconciledGeometry(state.settings.geometry);
        open_->session.update(next);
        refreshPanel(renderDelayFor(before, open_->session.photo().state(), previewOnGpu_));
        if (timing) {
            // The request that follows from this update, so that updates pair with results.
            timing->note("request=" + std::to_string(latestRequest_));
        }
    });
}

void MainWindow::updateNegativeEdit(const NegativeSettings& negative) {
    guarded([this, &negative] {
        // No edit is open after a failure cancelled it: the rest of that drag is dropped.
        if (!open_->session.editing()) {
            return;
        }
        // The session records no match on a move; lensView() scales the profile it holds.
        open_->session.updateNegative(negative);
        refreshPanel();
    });
}

void MainWindow::finishEdit(EditOrigin origin) {
    guarded([this, origin] {
        if (photoView_->isCropMode()) {
            photoView_->cropOverlay().endStep();
            return;
        }
        if (!open_->session.editing()) {
            if (photoView_->maskOverlay().stroking()) {
                photoView_->maskOverlay().abandonDrag();
            }
            return;
        }
        // The request of a stroke's commit is queued like the stroke's, but gets the thumbnail.
        committingStroke_ = photoView_->maskOverlay().stroking();
        try {
            open_->session.commit(origin);
            refreshPanel();
        } catch (...) {
            committingStroke_ = false;
            throw;
        }
        committingStroke_ = false;
    });
}

void MainWindow::cancelEdit() {
    guarded([this] {
        if (open_->session.editing()) {
            open_->session.cancel();
        }
        refreshPanel();
    });
}

void MainWindow::setMaskMode(bool masking) {
    if (!masking) {
        leaveMaskMode();
        return;
    }
    if (!editable() || photoView_->isMaskMode()) {
        showModes();
        return;
    }
    // Keeping the crop, as pressing C again does; the spot mode's keys go off first.
    leaveCropMode(true);
    leaveSpotMode();
    guarded([this] {
        developPanel_->finishPendingEdit();
        setPicking(false);
        photoView_->setMaskMode(true);
        for (QShortcut* shortcut : maskShortcuts_) {
            shortcut->setEnabled(true);
        }
        syncMasks();
    });
    showModes();
}

void MainWindow::setSpotMode(bool spotting) {
    if (!spotting) {
        leaveSpotMode();
        return;
    }
    if (!editable() || photoView_->isSpotMode()) {
        showModes();
        return;
    }
    // Keeping the crop; the mask mode's keys go off before the spot mode's come on.
    leaveCropMode(true);
    leaveMaskMode();
    guarded([this] {
        developPanel_->finishPendingEdit();
        setPicking(false);
        photoView_->setSpotMode(true);
        for (QShortcut* shortcut : spotShortcuts_) {
            shortcut->setEnabled(true);
        }
        photoView_->spotOverlay().setMarksShown(true);
        developPanel_->setSpotMarksShown(true);
        syncSpots();
    });
    showModes();
}

void MainWindow::leaveSpotMode() {
    if (!photoView_->isSpotMode()) {
        showModes();
        return;
    }
    // A gesture under way is dropped with its edit.
    photoView_->spotOverlay().cancelGesture();
    photoView_->setSpotMode(false);
    showModes();
    for (QShortcut* shortcut : spotShortcuts_) {
        shortcut->setEnabled(false);
    }
}

void MainWindow::selectSpot(std::optional<SpotId> id) {
    spotSelection_ =
        open_ ? reconciledSpotSelection(open_->session.photo().state(), id) : std::nullopt;
    photoView_->spotOverlay().setSelection(spotSelection_);
    developPanel_->setSelectedSpot(spotSelection_);
}

void MainWindow::setSpotStyle(const SpotStyle& style) {
    spotStyle_ = style;
    developPanel_->setSpotStyle(style);
    photoView_->spotOverlay().setStyle(style);
    QSettings store;
    saveSpotStyle(style, store);
}

void MainWindow::stepSpotRadius(int steps) {
    SpotOverlay& overlay = photoView_->spotOverlay();
    if (overlay.isDragging()) {
        return;
    }
    if (spotSelection_ && open_) {
        if (overlay.resizeSelected(steps)) {
            if (const Spot* spot = findSpot(open_->session.photo().state(), *spotSelection_)) {
                SpotStyle style = spotStyle_;
                style.radius = spot->radius;
                setSpotStyle(style);
            }
        }
        return;
    }
    SpotStyle style = spotStyle_;
    style.radius = steppedSpotRadius(style.radius, steps);
    setSpotStyle(style);
}

void MainWindow::syncSpots() {
    if (!open_) {
        return;
    }
    const DevelopState& state = shownPhoto().state();
    spotSelection_ = reconciledSpotSelection(state, spotSelection_);
    std::optional<SourceShape> source;
    if (open_->decoded) {
        // The frame size was set by syncMasks.
        source = shapeOf(*open_->decoded);
    }
    SpotOverlay& overlay = photoView_->spotOverlay();
    overlay.setScene(state, source);
    overlay.setLens(lensView().correction);
    overlay.setSelection(spotSelection_);
    developPanel_->setSelectedSpot(spotSelection_);
}

void MainWindow::abandonOverlayDrags() {
    photoView_->maskOverlay().abandonDrag();
    photoView_->spotOverlay().abandonDrag();
}

void MainWindow::cancelOverlayGestures() {
    photoView_->maskOverlay().cancelGesture();
    photoView_->spotOverlay().cancelGesture();
}

bool MainWindow::inOverlayMode() const {
    return photoView_->isMaskMode() || photoView_->isSpotMode();
}

void MainWindow::showModes() {
    maskAction_->setChecked(photoView_->isMaskMode());
    spotAction_->setChecked(photoView_->isSpotMode());
    // The snapshot panel rests in the mask and spot modes, where Esc and Delete are the mode's.
    updateSnapshotPanel();
    if (developTabs_ == nullptr) {
        return;
    }
    // The tab shows what the mode is; moving it must not enter or leave the mode again.
    const QSignalBlocker blocker(developTabs_);
    // Hiding the Masks page would pass its focus on to the Adjustments controls, and keys would
    // stop reaching the photograph (ADR 040).
    QWidget* focus = QApplication::focusWidget();
    if ((!photoView_->isMaskMode() && developTabs_->widget(masksTab)->isAncestorOf(focus)) ||
        (!photoView_->isSpotMode() && developTabs_->widget(spotsTab)->isAncestorOf(focus))) {
        photoView_->setFocus();
    }
    developTabs_->setCurrentIndex(photoView_->isMaskMode()   ? masksTab
                                  : photoView_->isSpotMode() ? spotsTab
                                                             : adjustmentsTab);
}

void MainWindow::leaveMaskMode() {
    if (!photoView_->isMaskMode()) {
        showModes();
        return;
    }
    // A gesture under way is dropped with its edit.
    photoView_->maskOverlay().cancelGesture();
    photoView_->maskOverlay().setTool(MaskTool::None);
    developPanel_->setMaskTool(MaskTool::None);
    photoView_->setMaskMode(false);
    showModes();
    for (QShortcut* shortcut : maskShortcuts_) {
        shortcut->setEnabled(false);
    }
}

void MainWindow::selectMask(std::optional<LocalAdjustmentId> id) {
    maskSelection_ = open_ ? reconciledSelection(open_->session.photo().state(), id) : std::nullopt;
    photoView_->maskOverlay().setSelection(maskSelection_);
    developPanel_->setSelectedMask(maskSelection_);
}

void MainWindow::chooseMaskTool(MaskTool tool) {
    // The user's own choice ends a stroke under way; the program's disarming never does.
    photoView_->maskOverlay().cancelGesture();
    setMaskTool(tool);
}

void MainWindow::changeBrush(const BrushSettings& settings) {
    if (!photoView_->maskOverlay().painting()) {
        return;
    }
    brushSettings_ = settings;
    developPanel_->setBrushSettings(settings);
    photoView_->maskOverlay().setBrushSettings(settings);
    QSettings store;
    saveBrushSettings(settings, store);
}

void MainWindow::setMaskTool(MaskTool tool) {
    if (tool != MaskTool::None) {
        setMaskMode(true);
        if (!photoView_->isMaskMode()) {
            tool = MaskTool::None;
        }
    }
    photoView_->maskOverlay().setTool(tool);
    developPanel_->setMaskTool(tool);
    if (tool != MaskTool::None) {
        photoView_->maskOverlay().setFocus();
    }
}

void MainWindow::syncMasks() {
    if (!open_) {
        return;
    }
    const DevelopState& state = shownPhoto().state();
    maskSelection_ = reconciledSelection(state, maskSelection_);
    std::optional<SourceShape> source;
    if (open_->decoded) {
        source = shapeOf(*open_->decoded);
        if (!photoView_->isCropMode()) {
            // Before the overlay maps through the frame: the crop may have changed it, and a
            // render held back would set it only later.
            try {
                const ImageSize cropped =
                    croppedSize(open_->decoded->size(), open_->decoded->orientation(), state);
                photoView_->setFrameSize(
                    QSize(static_cast<int>(cropped.width), static_cast<int>(cropped.height)));
            } catch (const std::exception&) {
                // A state the renderer will report on.
            }
        }
    }
    MaskOverlay& overlay = photoView_->maskOverlay();
    overlay.setScene(state, source);
    overlay.setLens(lensView().correction);
    overlay.setSelection(maskSelection_);
    developPanel_->setSelectedMask(maskSelection_);
    if (overlay.tool() != MaskTool::None && !canAddLocalAdjustment(state) && !overlay.stroking()) {
        // Redo or a paste filled the list while a tool was armed: a press would do nothing, but
        // a brush can still paint on the brush that is selected.
        if (overlay.tool() != MaskTool::Brush || !maskSelection_ ||
            !isBrushMask(state, *maskSelection_)) {
            setMaskTool(MaskTool::None);
        }
    }
}

void MainWindow::setPicking(bool picking) {
    picking_ = picking && editable() && !photoView_->isCropMode();
    if (picking_) {
        leaveMaskMode();
        leaveSpotMode();
    }
    developPanel_->setPicking(picking_);
    cancelPickShortcut_->setEnabled(picking_);
    photoView_->setPicking(picking_);
}

void MainWindow::setCropMode(bool cropping) {
    if (!cropping) {
        leaveCropMode(true);
        return;
    }
    if (!editable() || photoView_->isCropMode()) {
        cropAction_->setChecked(photoView_->isCropMode());
        return;
    }
    // A mask or spot gesture under way is dropped, and the mode left (ADR 040, ADR 044).
    leaveMaskMode();
    leaveSpotMode();
    guarded([this] {
        developPanel_->finishPendingEdit();
        setPicking(false);
        CropEditing editing(open_->decoded->size(), open_->decoded->orientation(),
                            open_->session.photo().state().settings.geometry);
        open_->session.begin();
        photoView_->cropOverlay().start(std::move(editing));
        seedCropOverlay();
        photoView_->setCropMode(true);
        submitMeasured(); // A render of the mode kept from last time counts at once.
        cropFirstRequest_ = latestRequest_ + 1;
        lastCropRender_.reset();
        cropRequests_.clear();
        cropAction_->setChecked(true);
        culling_->setCropMode(true);
        developPanel_->setCropMode(true);
        for (QShortcut* shortcut : cropShortcuts_) {
            shortcut->setEnabled(true);
        }
        updateZoomControls();
        refreshPanel();
    });
    cropAction_->setChecked(photoView_->isCropMode());
}

void MainWindow::seedCropOverlay() {
    CropOverlay& crop = photoView_->cropOverlay();
    const GeometrySettings& geometry = crop.editing().geometry();
    DevelopState uncropped = uncroppedState(open_->session.photo().state());
    if (open_->lastCropImage && open_->lastCropImage->first == uncropped) {
        // Nothing the mode shows changed since it was last left: its render is exact.
        crop.setImage(open_->lastCropImage->second);
        return;
    }
    if (!open_->cameraPreview) {
        // Read off the GUI thread: a full-size JPEG preview takes about half a second
        // (ADR 043). The developed frame stands in alone until it lands.
        crop.setPlaceholder(QImage(), photoView_->wholeFrameImage());
        if (cameraPreviewRequest_ == 0) {
            cameraPreviewRequest_ = photoLoader_.readCameraPreview(open_->session.photo().path());
        }
        return;
    }
    // The camera's preview is upright, with none of the user's turns or flips.
    crop.setPlaceholder(reorientedImage(*open_->cameraPreview, GeometrySettings{}, geometry),
                        photoView_->wholeFrameImage());
}

void MainWindow::cameraPreviewLanded(const CameraPreview& preview) {
    if (preview.request != cameraPreviewRequest_) {
        return;
    }
    cameraPreviewRequest_ = 0;
    if (!open_ || open_->session.photo().path() != preview.path) {
        return;
    }
    open_->cameraPreview = preview.image;
    if (photoView_->isCropMode()) {
        CropOverlay& crop = photoView_->cropOverlay();
        crop.fillPlaceholder(
            reorientedImage(preview.image, GeometrySettings{}, crop.editing().geometry()));
    }
}

void MainWindow::updateHistoryActions() {
    updatePasteAction();
    updateHistoryDock();
    if (!open_) {
        undoAction_->setEnabled(false);
        redoAction_->setEnabled(false);
        return;
    }
    if (photoView_->isCropMode()) {
        undoAction_->setEnabled(photoView_->cropOverlay().canUndo());
        redoAction_->setEnabled(photoView_->cropOverlay().canRedo());
        return;
    }
    // A preview shows settings the history does not hold: nothing is taken back until it closes.
    undoAction_->setEnabled(!previewing() && open_->session.canUndo());
    redoAction_->setEnabled(!previewing() && open_->session.canRedo());
}

namespace {

/// Delegate that dims the steps the list shows as redoable, as a disabled control is.
class HistoryDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void initStyleOption(QStyleOptionViewItem* option, const QModelIndex& index) const override {
        QStyledItemDelegate::initStyleOption(option, index);
        if (index.data(HistoryModel::RedoableRole).toBool()) {
            option->palette.setColor(QPalette::Text,
                                     option->palette.color(QPalette::Disabled, QPalette::Text));
            option->palette.setColor(
                QPalette::HighlightedText,
                option->palette.color(QPalette::Disabled, QPalette::HighlightedText));
        }
    }
};

} // namespace

void MainWindow::buildHistoryDock() {
    historyModel_ = new HistoryModel(this);
    historyView_ = new QListView(this);
    historyView_->setObjectName("historyList");
    historyView_->setModel(historyModel_);
    historyView_->setItemDelegate(new HistoryDelegate(historyView_));
    historyView_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    historyView_->setSelectionMode(QAbstractItemView::SingleSelection);
    // A click or Enter goes to the step; moving the highlight alone does not.
    connect(historyView_, &QListView::clicked, this, &MainWindow::goToHistoryRow);
    connect(historyView_, &QListView::activated, this, &MainWindow::goToHistoryRow);

    // The snapshots above the history, with a handle between them (ADR 056, Gate 4).
    auto* splitter = new QSplitter(Qt::Vertical);
    splitter->setObjectName("historySplitter");
    splitter->setChildrenCollapsible(false);
    splitter->addWidget(buildSnapshotPanel());
    splitter->addWidget(historyView_);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 2);

    historyDock_ = new QDockWidget(tr("History"), this);
    historyDock_->setObjectName("HistoryDock");
    historyDock_->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    historyDock_->setWidget(splitter);
    historyDock_->setEnabled(false);
    addDockWidget(Qt::LeftDockWidgetArea, historyDock_);
    resizeDocks({historyDock_}, {200}, Qt::Horizontal);

    // Presets join this dock in a later step; the action already carries both names.
    QAction* toggle = historyDock_->toggleViewAction();
    toggle->setObjectName("presetsAndHistoryAction");
    toggle->setText(tr("&Snapshots and History"));
}

QWidget* MainWindow::buildSnapshotPanel() {
    snapshotModel_ = new SnapshotModel(this);

    const auto makeAction = [this](const char* name, const QString& text,
                                   const QKeySequence& key = {}) {
        auto* action = new QAction(text, this);
        action->setObjectName(name);
        if (!key.isEmpty()) {
            action->setShortcut(key);
        }
        action->setEnabled(false);
        return action;
    };
    createSnapshotAction_ = makeAction("createSnapshotAction", tr("New &Snapshot…"),
                                       QKeySequence(Qt::CTRL | Qt::Key_N));
    renameSnapshotAction_ = makeAction("renameSnapshotAction", tr("&Rename Snapshot…"));
    deleteSnapshotAction_ = makeAction("deleteSnapshotAction", tr("&Delete Snapshot…"));
    restoreSnapshotAction_ = makeAction("restoreSnapshotAction", tr("Re&store Snapshot"));
    discardUnreadableAction_ =
        makeAction("discardUnreadableAction", tr("Remove &Unreadable Entries…"));
    connect(createSnapshotAction_, &QAction::triggered, this, &MainWindow::createSnapshot);
    connect(renameSnapshotAction_, &QAction::triggered, this, &MainWindow::renameSelectedSnapshot);
    connect(deleteSnapshotAction_, &QAction::triggered, this, &MainWindow::deleteSelectedSnapshot);
    connect(restoreSnapshotAction_, &QAction::triggered, this, [this] {
        if (const auto id = selectedSnapshot()) {
            restoreSnapshot(*id);
        }
    });
    connect(discardUnreadableAction_, &QAction::triggered, this,
            &MainWindow::discardUnreadableSnapshots);
    // Last in the Photo menu; the window carries the key (keepMenuShortcutsOnWindow).
    photoMenu_->addSeparator();
    photoMenu_->addAction(createSnapshotAction_);

    snapshotPanel_ = new QWidget;
    snapshotPanel_->setObjectName("snapshotPanel");
    auto* column = new QVBoxLayout(snapshotPanel_);
    column->setContentsMargins(4, 4, 4, 0);
    column->setSpacing(4);

    // Buttons take no focus: keys belong to the photograph.
    auto* header = new QHBoxLayout;
    header->addWidget(new QLabel(tr("Snapshots")), 1);
    auto* plus = new QToolButton;
    plus->setObjectName("createSnapshotButton");
    plus->setText(QStringLiteral("+"));
    plus->setAutoRaise(true);
    plus->setFocusPolicy(Qt::NoFocus);
    plus->setToolTip(
        tr("New Snapshot (%1)")
            .arg(createSnapshotAction_->shortcut().toString(QKeySequence::NativeText)));
    plus->setEnabled(false);
    connect(plus, &QToolButton::clicked, createSnapshotAction_, &QAction::trigger);
    connect(createSnapshotAction_, &QAction::changed, plus,
            [this, plus] { plus->setEnabled(createSnapshotAction_->isEnabled()); });
    header->addWidget(plus);
    auto* more = new QToolButton;
    more->setObjectName("snapshotMenuButton");
    more->setText(QStringLiteral("\u22ef"));
    more->setAutoRaise(true);
    more->setFocusPolicy(Qt::NoFocus);
    more->setPopupMode(QToolButton::InstantPopup);
    more->setToolTip(tr("Snapshot actions"));
    auto* menu = new QMenu(more);
    menu->addAction(restoreSnapshotAction_);
    menu->addAction(renameSnapshotAction_);
    menu->addAction(deleteSnapshotAction_);
    menu->addSeparator();
    menu->addAction(discardUnreadableAction_);
    more->setMenu(menu);
    header->addWidget(more);
    column->addLayout(header);

    snapshotDamageNotice_ = new QWidget;
    snapshotDamageNotice_->setObjectName("snapshotDamageNotice");
    auto* damage = new QHBoxLayout(snapshotDamageNotice_);
    damage->setContentsMargins(0, 0, 0, 0);
    snapshotDamageLabel_ = new QLabel;
    snapshotDamageLabel_->setWordWrap(true);
    damage->addWidget(snapshotDamageLabel_, 1);
    auto* remove = new QPushButton(tr("Remove…"));
    remove->setObjectName("removeUnreadableButton");
    remove->setFocusPolicy(Qt::NoFocus);
    connect(remove, &QPushButton::clicked, discardUnreadableAction_, &QAction::trigger);
    damage->addWidget(remove);
    snapshotDamageNotice_->hide();
    column->addWidget(snapshotDamageNotice_);

    snapshotPreviewBanner_ = new QWidget;
    snapshotPreviewBanner_->setObjectName("snapshotPreviewBanner");
    auto* banner = new QHBoxLayout(snapshotPreviewBanner_);
    banner->setContentsMargins(0, 0, 0, 0);
    snapshotPreviewLabel_ = new QLabel;
    snapshotPreviewLabel_->setWordWrap(true);
    banner->addWidget(snapshotPreviewLabel_, 1);
    auto* restore = new QPushButton(tr("Restore"));
    restore->setObjectName("previewRestoreButton");
    restore->setFocusPolicy(Qt::NoFocus);
    connect(restore, &QPushButton::clicked, restoreSnapshotAction_, &QAction::trigger);
    banner->addWidget(restore);
    auto* close = new QPushButton(tr("Close"));
    close->setObjectName("previewCloseButton");
    close->setFocusPolicy(Qt::NoFocus);
    connect(close, &QPushButton::clicked, this, [this] { closePreview(); });
    banner->addWidget(close);
    snapshotPreviewBanner_->hide();
    column->addWidget(snapshotPreviewBanner_);

    snapshotTree_ = new QTreeView;
    snapshotTree_->setObjectName("snapshotTree");
    snapshotTree_->setModel(snapshotModel_);
    snapshotTree_->setHeaderHidden(true);
    snapshotTree_->setIconSize(QSize(64, 48));
    snapshotTree_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    snapshotTree_->setSelectionMode(QAbstractItemView::SingleSelection);
    snapshotTree_->setSelectionBehavior(QAbstractItemView::SelectRows);
    snapshotTree_->setUniformRowHeights(true);
    snapshotTree_->setExpandsOnDoubleClick(false);
    snapshotTree_->setMinimumHeight(80);
    connect(snapshotModel_, &QAbstractItemModel::modelReset, snapshotTree_, &QTreeView::expandAll);
    // Selecting a row previews it; clearing the selection ends the preview.
    connect(snapshotTree_->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] {
        if (syncingSnapshotSelection_) {
            return;
        }
        if (const auto id = selectedSnapshot()) {
            startPreview(*id);
        } else {
            closePreview();
        }
        updateSnapshotPanel();
    });
    // Double-click and Enter restore. Not `activated`: with single-click activation a click
    // would preview and restore at once.
    connect(snapshotTree_, &QTreeView::doubleClicked, this, [this](const QModelIndex& row) {
        if (const auto id = snapshotModel_->idOf(row)) {
            restoreSnapshot(*id);
        }
    });
    for (const Qt::Key key : {Qt::Key_Return, Qt::Key_Enter}) {
        auto* shortcut = new QShortcut(QKeySequence(key), snapshotTree_);
        shortcut->setContext(Qt::WidgetWithChildrenShortcut);
        connect(shortcut, &QShortcut::activated, this, [this] {
            if (const auto id = selectedSnapshot()) {
                restoreSnapshot(*id);
            }
        });
    }
    const auto addTreeKey = [this](Qt::Key key, void (MainWindow::*act)()) {
        auto* shortcut = new QShortcut(QKeySequence(key), snapshotTree_);
        shortcut->setContext(Qt::WidgetWithChildrenShortcut);
        connect(shortcut, &QShortcut::activated, this, act);
    };
    addTreeKey(Qt::Key_F2, &MainWindow::renameSelectedSnapshot);
    addTreeKey(Qt::Key_Delete, &MainWindow::deleteSelectedSnapshot);
    // The context menu reuses the actions above. A right-press must not select (= preview) the
    // row, so the viewport's filter swallows it; the menu acts on the row under the pointer.
    snapshotTree_->setContextMenuPolicy(Qt::CustomContextMenu);
    snapshotTree_->viewport()->installEventFilter(this);
    snapshotTree_->installEventFilter(this);
    connect(snapshotTree_, &QWidget::customContextMenuRequested, this, [this](const QPoint& where) {
        const auto id = snapshotModel_->idOf(snapshotTree_->indexAt(where));
        showSnapshotContextMenu(snapshotTree_->viewport()->mapToGlobal(where), id);
    });
    column->addWidget(snapshotTree_, 1);

    closePreviewShortcut_ = new QShortcut(Qt::Key_Escape, this);
    closePreviewShortcut_->setEnabled(false);
    connect(closePreviewShortcut_, &QShortcut::activated, this, [this] { closePreview(); });
    return snapshotPanel_;
}

void MainWindow::buildPanelActions() {
    // The docks' own toggles, in the View menu's order. Each is also added to the window,
    // so the key still works when lights-out has hidden the menu bar.
    const auto addToggle = [this](QAction* toggle, const QKeySequence& key) {
        toggle->setShortcut(key);
        viewMenu_->addAction(toggle);
        addAction(toggle);
    };
    addToggle(historyDock_->toggleViewAction(), Qt::Key_F7);

    QAction* develop = developDock_->toggleViewAction();
    develop->setObjectName("developPanelAction");
    develop->setText(tr("&Develop Panel"));
    addToggle(develop, Qt::Key_F8);

    addToggle(stripDock_->toggleViewAction(), Qt::Key_F9);
    panelToggles_ = {historyDock_->toggleViewAction(), develop, stripDock_->toggleViewAction()};

    viewMenu_->addSeparator();
    showClippingAction_ = viewMenu_->addAction(tr("Show &Clipping"));
    showClippingAction_->setObjectName("showClippingAction");
    showClippingAction_->setCheckable(true);
    showClippingAction_->setShortcut(Qt::Key_J);
    // Both on if either is off, else both off.
    connect(showClippingAction_, &QAction::triggered, this, [this] {
        const bool on = !(histogramPanel_->clippingShown(ClipKind::Shadows) &&
                          histogramPanel_->clippingShown(ClipKind::Highlights));
        setClipping(on, on);
    });
    addAction(showClippingAction_);
    connect(histogramPanel_, &HistogramPanel::clippingToggled, this, &MainWindow::setClipping);
    // Remembered between sessions (0 none, 1 shadows, 2 highlights, 3 both).
    const int remembered = QSettings().value("histogram/clipping", 0).toInt();
    setClipping((remembered & 1) != 0, (remembered & 2) != 0);

    viewMenu_->addSeparator();
    fullScreenAction_ = viewMenu_->addAction(tr("&Full Screen"));
    fullScreenAction_->setObjectName("fullScreenAction");
    fullScreenAction_->setCheckable(true);
    fullScreenAction_->setShortcut(Qt::Key_F11);
    connect(fullScreenAction_, &QAction::triggered, this, &MainWindow::toggleFullScreen);
    addAction(fullScreenAction_);

    panelHider_ = std::make_unique<ChromeHider>(
        std::vector<QWidget*>{developDock_, historyDock_, stripDock_, menuBar(), statusBar()});
    hidePanelsAction_ = viewMenu_->addAction(tr("&Hide Panels"));
    hidePanelsAction_->setObjectName("hidePanelsAction");
    hidePanelsAction_->setCheckable(true);
    hidePanelsAction_->setShortcut(Qt::Key_F12);
    connect(hidePanelsAction_, &QAction::triggered, this, &MainWindow::setPanelsHidden);
    addAction(hidePanelsAction_);
}

void MainWindow::keepMenuShortcutsOnWindow(QWidget* menu) {
    // Qt does not fire the shortcut of an action whose only widget is a hidden menu, which
    // is what Hide Panels makes of the menu bar. The window carries them all instead.
    for (QAction* action : menu->actions()) {
        if (action->menu() != nullptr) {
            keepMenuShortcutsOnWindow(action->menu());
        } else if (!action->shortcut().isEmpty() && !actions().contains(action)) {
            addAction(action);
        }
    }
}

void MainWindow::setClipping(bool shadows, bool highlights) {
    histogramPanel_->setClippingShown(shadows, highlights);
    photoView_->setClippingShown(shadows, highlights);
    showClippingAction_->setChecked(shadows || highlights);
    QSettings().setValue("histogram/clipping", (shadows ? 1 : 0) | (highlights ? 2 : 0));
}

void MainWindow::setPanelsHidden(bool hidden) {
    if (hidden) {
        panelHider_->hide();
    } else {
        panelHider_->restore();
    }
    // The dock toggles would show a panel the restore is about to hide again; they rest
    // while the panels are away, and F12 (or the menu's Hide Panels) brings them back.
    for (QAction* toggle : panelToggles_) {
        toggle->setEnabled(!hidden);
    }
    hidePanelsAction_->setChecked(panelHider_->hidden());
}

void MainWindow::toggleFullScreen() {
    // The state before full screen is noted in changeEvent(), which also sees full screen
    // entered from outside the program.
    if (isFullScreen()) {
        if (maximizedBeforeFullScreen_) {
            showMaximized();
        } else {
            showNormal();
        }
    } else {
        showFullScreen();
    }
}

void MainWindow::changeEvent(QEvent* event) {
    if (event->type() == QEvent::WindowStateChange) {
        const auto previous = static_cast<QWindowStateChangeEvent*>(event)->oldState();
        if (isFullScreen() && !previous.testFlag(Qt::WindowFullScreen)) {
            maximizedBeforeFullScreen_ = previous.testFlag(Qt::WindowMaximized);
        }
        if (fullScreenAction_ != nullptr) {
            fullScreenAction_->setChecked(isFullScreen());
        }
    }
    QMainWindow::changeEvent(event);
}

void MainWindow::updateHistoryDock() {
    if (!open_) {
        historyModel_->clear();
        historyDock_->setEnabled(false);
        snapshotModel_->clear();
        shownSnapshots_.reset();
        updateSnapshotPanel();
        return;
    }
    const bool cropping = photoView_->isCropMode();
    // The snapshots stay usable while one is previewed; the steps wait for the preview to close.
    historyDock_->setEnabled(hasPixels() && !cropping);
    historyView_->setEnabled(editable() && !cropping);
    refreshSnapshotModel(false);
    updateSnapshotPanel();
    // The list changes when an edit commits, not while one is open (a drag, the crop mode).
    if (open_->session.editing()) {
        return;
    }
    const EditSession& session = open_->session;
    historyModel_->setHistory(session.history(), session.position(), session.saved().state(),
                              session.saved().negative(), session.savedBaseSnapshot());
    const QModelIndex current = historyModel_->index(historyModel_->rowOfIndex(session.position()));
    historyView_->setCurrentIndex(current);
    historyView_->scrollTo(current);
}

void MainWindow::goToHistoryRow(const QModelIndex& row) {
    if (!row.isValid() || !open_ || photoView_->isCropMode()) {
        return;
    }
    guarded([this, row] {
        // What the click meant, read before a pending edit changes the list under it.
        const std::size_t step = historyModel_->indexOfRow(row.row());
        const std::size_t steps = open_->session.history().size();
        developPanel_->finishPendingEdit();
        // An edit that was still open added or dropped steps (and showed the new list): the old
        // row no longer says which step was clicked.
        if (open_->session.history().size() != steps || step == open_->session.position()) {
            return;
        }
        abandonOverlayDrags();
        open_->session.goTo(step);
        refreshPanel();
    });
}

std::optional<SnapshotId> MainWindow::selectedSnapshot() const {
    if (contextSnapshot_) {
        // The lend holds only for the session it was made in and while the row still exists.
        const bool valid = open_ && open_->serial == contextSerial_ &&
                           open_->session.snapshots().find(*contextSnapshot_) != nullptr;
        return valid ? contextSnapshot_ : std::nullopt;
    }
    if (snapshotTree_ == nullptr) {
        return std::nullopt;
    }
    const QModelIndexList rows = snapshotTree_->selectionModel()->selectedRows();
    return rows.isEmpty() ? std::nullopt : snapshotModel_->idOf(rows.first());
}

void MainWindow::showSnapshotContextMenu(const QPoint& globalPosition,
                                         std::optional<SnapshotId> target) {
    if (!open_ || !snapshotPanel_->isEnabled() || contextMenu_ != nullptr) {
        return;
    }
    // The actions read their row from selectedSnapshot(); the menu lends them its target
    // without selecting it, which would start a preview.
    const QPointer<MainWindow> self(this);
    const QString restoreText = restoreSnapshotAction_->text();
    contextSnapshot_ = target;
    contextSerial_ = open_->serial;
    if (target) {
        // A right-click selects nothing, so the entry names the settings it restores.
        const Snapshot* snapshot = open_->session.snapshots().find(*target);
        if (snapshot != nullptr) {
            restoreSnapshotAction_->setText(
                tr("Re&store “%1”").arg(QString::fromStdString(snapshot->name)));
        }
    }
    const QScopeGuard end([self, restoreText] {
        if (self) {
            self->contextSnapshot_.reset();
            self->contextMenu_.clear();
            self->restoreSnapshotAction_->setText(restoreText);
            self->updateSnapshotPanel();
        }
    });
    updateSnapshotPanel();
    const QPointer<QMenu> menu(new QMenu(this));
    contextMenu_ = menu;
    if (target) {
        menu->addAction(restoreSnapshotAction_);
        menu->addAction(renameSnapshotAction_);
        menu->addAction(deleteSnapshotAction_);
        menu->addSeparator();
    }
    menu->addAction(createSnapshotAction_);
    if (open_->session.unreadableSnapshots() > 0) {
        menu->addAction(discardUnreadableAction_);
    }
    menu->exec(globalPosition);
    if (menu) {
        menu->deleteLater();
    }
}

void MainWindow::syncSnapshotSelection() {
    QItemSelectionModel* selection = snapshotTree_->selectionModel();
    const QModelIndex shown =
        previewing() ? snapshotModel_->indexOfId(*open_->previewed) : QModelIndex();
    syncingSnapshotSelection_ = true;
    if (shown.isValid()) {
        selection->setCurrentIndex(shown,
                                   QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        snapshotTree_->scrollTo(shown);
    } else {
        selection->clear();
    }
    syncingSnapshotSelection_ = false;
}

void MainWindow::refreshSnapshotModel(bool force) {
    if (!open_) {
        snapshotModel_->clear();
        shownSnapshots_.reset();
        return;
    }
    const EditSession& session = open_->session;
    const SnapshotCollection& collection = session.snapshots();
    const ShownSnapshots now{open_->serial, collection.revision, collection.entries.size(),
                             session.baseSnapshot(), session.savedBaseSnapshot()};
    if (!force && shownSnapshots_ && shownSnapshots_->serial == now.serial &&
        shownSnapshots_->revision == now.revision && shownSnapshots_->count == now.count &&
        shownSnapshots_->base == now.base && shownSnapshots_->savedBase == now.savedBase) {
        return;
    }
    shownSnapshots_ = now;
    snapshotModel_->setSnapshots(collection, now.base, now.savedBase);
    syncSnapshotSelection();
}

void MainWindow::updateSnapshotPanel() {
    if (snapshotPanel_ == nullptr) {
        return;
    }
    const bool pixels = hasPixels();
    // The mask mode and the crop mode have Esc and Delete of their own.
    const bool quiet = pixels && !photoView_->isCropMode() && !inOverlayMode();
    snapshotPanel_->setEnabled(quiet);
    const bool busy = open_ && open_->structuralTicket.has_value();
    const std::size_t unreadable = open_ ? open_->session.unreadableSnapshots() : 0;
    const bool selected = selectedSnapshot().has_value();
    createSnapshotAction_->setEnabled(quiet && !previewing() && !busy);
    renameSnapshotAction_->setEnabled(quiet && selected && !busy);
    deleteSnapshotAction_->setEnabled(quiet && selected && !busy);
    restoreSnapshotAction_->setEnabled(quiet && selected);
    discardUnreadableAction_->setEnabled(quiet && unreadable > 0 && !busy);
    snapshotDamageNotice_->setVisible(open_ && unreadable > 0);
    snapshotDamageLabel_->setText(tr("%n snapshot entries in the sidecar cannot be read.", nullptr,
                                     static_cast<int>(unreadable)));
    snapshotDamageNotice_->setEnabled(!busy);
    snapshotPreviewBanner_->setVisible(previewing());
    if (previewing()) {
        const Snapshot* snapshot = open_->session.snapshots().find(*open_->previewed);
        snapshotPreviewLabel_->setText(
            tr("Previewing “%1”")
                .arg(snapshot != nullptr ? QString::fromStdString(snapshot->name) : QString()));
    }
    closePreviewShortcut_->setEnabled(previewing());
}

void MainWindow::startPreview(SnapshotId id) {
    if (!hasPixels() || photoView_->isCropMode() || inOverlayMode()) {
        syncSnapshotSelection();
        return;
    }
    if (open_->previewed == id) {
        return;
    }
    const Snapshot* snapshot = open_->session.snapshots().find(id);
    if (snapshot == nullptr) {
        syncSnapshotSelection();
        return;
    }
    const QString name = QString::fromStdString(snapshot->name);
    // Esc is the picker's while it is armed, and the preview's from now on.
    setPicking(false);
    try {
        // A slider still being dragged becomes a step; the preview leaves the session alone.
        developPanel_->finishPendingEdit();
        if (open_->session.editing()) {
            throw std::logic_error("an edit is still open");
        }
        open_->previewPhoto = open_->session.photo().with(snapshot->negative).with(snapshot->state);
        open_->previewed = id;
    } catch (const std::exception& error) {
        // A preview that was open ends properly: the view, the actions and the panel follow.
        closePreview();
        open_->previewPhoto.reset();
        open_->previewed.reset();
        statusLine_->showMessage(
            tr("Cannot preview “%1”: %2").arg(name, QString::fromUtf8(error.what())), 8000);
        syncSnapshotSelection();
        updateSnapshotPanel();
        return;
    }
    updateEditingActions();
    refreshPanel();
}

void MainWindow::closePreview(bool refresh) {
    if (!open_ || !open_->previewed) {
        return;
    }
    open_->previewed.reset();
    open_->previewPhoto.reset();
    updateEditingActions();
    syncSnapshotSelection();
    if (refresh) {
        refreshPanel();
    } else {
        updateSnapshotPanel();
    }
}

void MainWindow::restoreSnapshot(SnapshotId id) {
    if (!hasPixels() || photoView_->isCropMode() || inOverlayMode()) {
        return;
    }
    closePreview(false);
    guarded([this, id] {
        developPanel_->finishPendingEdit();
        abandonOverlayDrags();
        open_->session.restoreSnapshot(id);
        refreshPanel();
    });
}

void MainWindow::refreshSnapshotUi() {
    if (!open_) {
        return;
    }
    const bool closed =
        previewing() && open_->session.snapshots().find(*open_->previewed) == nullptr;
    if (closed) {
        closePreview(false);
    }
    refreshSnapshotModel(true);
    updateHistoryActions();
    saveAction_->setEnabled(!previewing() && open_->session.hasUnsavedChanges());
    updateTitle();
    if (closed) {
        refreshPanel();
    }
}

std::optional<std::string> MainWindow::askSnapshotName(const QString& title,
                                                       const QString& initial) {
    QString shown = initial;
    for (;;) {
        bool accepted = false;
        const QString entered =
            QInputDialog::getText(this, title, tr("Name:"), QLineEdit::Normal, shown, &accepted);
        if (!accepted) {
            return std::nullopt;
        }
        shown = entered;
        QString name = entered.trimmed();
        if (name.isEmpty()) {
            name = initial;
        }
        if (static_cast<std::size_t>(name.toUtf8().size()) > maximumSnapshotNameBytes) {
            QMessageBox::warning(this, title,
                                 tr("The name is too long: at most %1 bytes of UTF-8.")
                                     .arg(maximumSnapshotNameBytes));
            continue;
        }
        return name.toStdString();
    }
}

void MainWindow::submitSnapshotWrite(SnapshotWrite write, bool structural) {
    const std::uint64_t ticket = snapshotWriter_.submit(std::move(write), open_->serial);
    if (structural) {
        open_->structuralTicket = ticket;
        updateSnapshotPanel();
    }
}

namespace {

/// @brief Tells whether a snapshot action may start: a session with pixels, no write in flight,
/// and none of the modes that have keys of their own.
bool mayChangeSnapshots(bool pixels, bool busy, bool cropping, bool masking) {
    return pixels && !busy && !cropping && !masking;
}

} // namespace

void MainWindow::createSnapshot() {
    if (!open_ ||
        !mayChangeSnapshots(hasPixels(), open_->structuralTicket.has_value(),
                            photoView_->isCropMode(), inOverlayMode()) ||
        previewing()) {
        return;
    }
    const QString title = tr("Cannot Create Snapshot");
    const std::uint64_t serial = open_->serial;
    try {
        developPanel_->finishPendingEdit();
    } catch (const std::exception& error) {
        QMessageBox::warning(this, title, QString::fromUtf8(error.what()));
        return;
    }
    const std::size_t listed = open_->session.snapshots().entries.size();
    const std::size_t unreadable = open_->session.unreadableSnapshots();
    if (listed + unreadable >= maximumSnapshots) {
        QMessageBox::warning(
            this, title,
            tr("This photograph has %1 snapshots and %2 unreadable entries; at most %3 are kept. "
               "Delete a snapshot, or remove the unreadable entries, first.")
                .arg(listed)
                .arg(unreadable)
                .arg(maximumSnapshots));
        return;
    }
    const std::optional<std::string> name = askSnapshotName(
        tr("New Snapshot"), QLocale().toString(QDateTime::currentDateTime(), QLocale::ShortFormat));
    // The dialog ran an event loop: the photograph may have changed meanwhile.
    if (!name || !open_ || open_->serial != serial || previewing() ||
        open_->structuralTicket.has_value()) {
        return;
    }
    try {
        submitSnapshotWrite(open_->session.prepareCreateSnapshot(*name), true);
    } catch (const std::exception& error) {
        QMessageBox::warning(this, title, QString::fromUtf8(error.what()));
    }
}

void MainWindow::renameSelectedSnapshot() {
    const auto id = selectedSnapshot();
    if (!id || !open_ ||
        !mayChangeSnapshots(hasPixels(), open_->structuralTicket.has_value(),
                            photoView_->isCropMode(), inOverlayMode())) {
        return;
    }
    const Snapshot* snapshot = open_->session.snapshots().find(*id);
    if (snapshot == nullptr) {
        return;
    }
    const std::uint64_t serial = open_->serial;
    const std::string current = snapshot->name;
    const std::optional<std::string> name =
        askSnapshotName(tr("Rename Snapshot"), QString::fromStdString(current));
    if (!name || *name == current || !open_ || open_->serial != serial ||
        open_->structuralTicket.has_value()) {
        return;
    }
    try {
        submitSnapshotWrite(open_->session.prepareRenameSnapshot(*id, *name), true);
    } catch (const std::exception& error) {
        QMessageBox::warning(this, tr("Cannot Rename Snapshot"), QString::fromUtf8(error.what()));
    }
}

void MainWindow::deleteSelectedSnapshot() {
    const auto id = selectedSnapshot();
    if (!id || !open_ ||
        !mayChangeSnapshots(hasPixels(), open_->structuralTicket.has_value(),
                            photoView_->isCropMode(), inOverlayMode())) {
        return;
    }
    const SnapshotCollection& collection = open_->session.snapshots();
    const Snapshot* snapshot = collection.find(*id);
    if (snapshot == nullptr) {
        return;
    }
    const std::uint64_t serial = open_->serial;
    const auto children = std::ranges::count_if(
        collection.entries, [&](const Snapshot& each) { return each.parent == *id; });
    QStringList details;
    if (children > 0) {
        details << tr("Its %n snapshot(s) move to its parent and keep their looks.", nullptr,
                      static_cast<int>(children));
    }
    if (open_->session.baseSnapshot() == *id) {
        details << tr("The current settings are kept and will be based on its parent.");
    }
    details << tr("This cannot be undone.");
    QMessageBox box(QMessageBox::Question, tr("Delete Snapshot"),
                    tr("Delete snapshot “%1”?").arg(QString::fromStdString(snapshot->name)),
                    QMessageBox::NoButton, this);
    box.setInformativeText(details.join(QLatin1Char(' ')));
    QPushButton* remove = box.addButton(tr("Delete"), QMessageBox::DestructiveRole);
    QPushButton* cancel = box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(cancel);
    box.setEscapeButton(cancel);
    box.exec();
    if (box.clickedButton() != remove || !open_ || open_->serial != serial ||
        open_->structuralTicket.has_value()) {
        return;
    }
    try {
        submitSnapshotWrite(open_->session.prepareDeleteSnapshot(*id), true);
    } catch (const std::exception& error) {
        QMessageBox::warning(this, tr("Cannot Delete Snapshot"), QString::fromUtf8(error.what()));
    }
}

void MainWindow::discardUnreadableSnapshots() {
    if (!open_ || open_->session.unreadableSnapshots() == 0 ||
        !mayChangeSnapshots(hasPixels(), open_->structuralTicket.has_value(),
                            photoView_->isCropMode(), inOverlayMode())) {
        return;
    }
    const std::uint64_t serial = open_->serial;
    const std::size_t count = open_->session.unreadableSnapshots();
    QMessageBox box(
        QMessageBox::Question, tr("Remove Unreadable Entries"),
        tr("Remove %n unreadable snapshot entries from %1?", nullptr, static_cast<int>(count))
            .arg(toQString(sidecarPath(open_->session.photo().path()).filename())),
        QMessageBox::NoButton, this);
    box.setInformativeText(
        tr("They are damaged or were written by another program or a newer arraw, and cannot be "
           "shown. The snapshots listed here are kept. This cannot be undone."));
    QPushButton* remove = box.addButton(tr("Remove"), QMessageBox::DestructiveRole);
    QPushButton* cancel = box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(cancel);
    box.setEscapeButton(cancel);
    box.exec();
    if (box.clickedButton() != remove || !open_ || open_->serial != serial ||
        open_->structuralTicket.has_value()) {
        return;
    }
    try {
        submitSnapshotWrite(open_->session.prepareDiscardUnreadableSnapshots(), true);
    } catch (const std::exception& error) {
        QMessageBox::warning(this, tr("Cannot Remove Unreadable Snapshot Entries"),
                             QString::fromUtf8(error.what()));
    }
}

void MainWindow::snapshotWriteLanded(const SnapshotWriteResult& result) {
    const bool thumbnail = std::holds_alternative<SnapshotThumbnailPatch>(result.write.change);
    const bool failed = result.failure != SnapshotWriteResult::Failure::None;
    if (open_ && open_->structuralTicket == result.ticket) {
        open_->structuralTicket.reset();
    }
    // The write happened whether or not the session it was for is still open.
    if (result.stamp) {
        filmStrip_->noteOwnWrite(result.write.photo, *result.stamp);
    }
    const QString file = toQString(result.write.photo.filename());
    QString title;
    if (std::holds_alternative<SnapshotCreate>(result.write.change)) {
        title = tr("Cannot Create Snapshot");
    } else if (std::holds_alternative<SnapshotRename>(result.write.change)) {
        title = tr("Cannot Rename Snapshot");
    } else if (std::holds_alternative<SnapshotDelete>(result.write.change)) {
        title = tr("Cannot Delete Snapshot");
    } else {
        title = tr("Cannot Remove Unreadable Snapshot Entries");
    }
    const QString reason = QString::fromStdString(result.error);
    if (open_ && result.owner != open_->serial &&
        open_->session.photo().path() == result.write.photo && !thumbnail) {
        // The same photograph, reopened since: the session that asked is gone, but the write
        // changed the file this one is a view of.
        if (const SnapshotUpdate* update =
                result.outcome.update ? &*result.outcome.update : nullptr;
            update != nullptr && !failed) {
            open_->session.adoptSnapshots(update->collection, update->unreadable);
            refreshSnapshotUi();
            requestSnapshotThumbnails();
        } else if (result.failure == SnapshotWriteResult::Failure::Conflict && result.fresh) {
            open_->session.adoptSnapshots(result.fresh->collection, result.fresh->unreadable);
            refreshSnapshotUi();
            requestSnapshotThumbnails();
        }
        return;
    }
    if (!open_ || result.owner != open_->serial ||
        open_->session.photo().path() != result.write.photo) {
        if (failed && !thumbnail && result.failure != SnapshotWriteResult::Failure::Conflict) {
            statusLine_->showMessage(tr("%1 (%2): %3").arg(title, file, reason), 10000);
        }
        return;
    }
    EditSession& session = open_->session;
    switch (result.failure) {
    case SnapshotWriteResult::Failure::None: {
        bool anchored = true;
        try {
            anchored = session.finishSnapshotWrite(result.write, result.outcome);
            if (!thumbnail && open_->thumbnailWritesFailed) {
                // The file is writable again: ask for the pictures that were not stored.
                open_->thumbnailWritesFailed = false;
                beginSnapshotThumbnails();
            }
        } catch (const std::exception& error) {
            QMessageBox::warning(this, title,
                                 tr("%1\n\n%2").arg(file, QString::fromUtf8(error.what())));
            break;
        }
        if (const auto* create = std::get_if<SnapshotCreate>(&result.write.change)) {
            QString message =
                tr("Created snapshot “%1”.").arg(QString::fromStdString(create->draft.name));
            if (!anchored) {
                message +=
                    QLatin1Char(' ') +
                    tr("The settings changed while it was written, so the current settings are "
                       "not based on it.");
            }
            statusLine_->showMessage(message, 8000);
        }
        break;
    }
    case SnapshotWriteResult::Failure::Conflict:
        if (result.fresh) {
            session.adoptSnapshots(result.fresh->collection, result.fresh->unreadable);
        }
        statusLine_->showMessage(
            tr("The snapshots of %1 were changed by another program. The list is refreshed; "
               "nothing was changed.")
                .arg(file),
            10000);
        break;
    default:
        if (thumbnail) {
            qWarning().noquote() << "Cannot store a snapshot thumbnail in" << file << ":" << reason;
            // A stuck lock would make the writer wait for it once per snapshot; pictures are still
            // rendered and shown, only their storing stops.
            if (result.failure != SnapshotWriteResult::Failure::Refused) {
                open_->thumbnailWritesFailed = true;
            }
        } else {
            updateSnapshotPanel();
            QMessageBox::warning(this, title, tr("%1\n\n%2").arg(file, reason));
        }
        break;
    }
    if (!open_ || open_->session.photo().path() != result.write.photo) {
        return; // The message box ran an event loop in which the photograph was left.
    }
    if (thumbnail) {
        if (!failed && result.outcome.written) {
            refreshSnapshotModel(true);
        }
        return;
    }
    refreshSnapshotUi();
    requestSnapshotThumbnails();
}

void MainWindow::snapshotThumbnailLanded(const SnapshotThumbnailResult& result) {
    if (!open_ || result.generation != open_->snapshotGeneration ||
        result.primary != open_->session.photo().path()) {
        return;
    }
    QImage picture;
    picture.loadFromData(reinterpret_cast<const uchar*>(result.thumbnail.jpeg.data()),
                         static_cast<int>(result.thumbnail.jpeg.size()), "JPEG");
    snapshotModel_->setRendered(result.id, picture);
    if (open_->thumbnailWritesFailed) {
        return;
    }
    try {
        if (auto write = open_->session.prepareSnapshotThumbnail(result.id, result.thumbnail)) {
            open_->requestedKeys[result.id.value] = result.thumbnail.renderKey;
            submitSnapshotWrite(std::move(*write), false);
        }
    } catch (const std::exception& error) {
        qWarning().noquote() << "Cannot prepare a snapshot thumbnail:" << error.what();
    }
}

void MainWindow::requestSnapshotThumbnails() {
    if (!open_) {
        return;
    }
    const std::filesystem::path path = open_->session.photo().path();
    for (const Snapshot& snapshot : open_->session.snapshots().entries) {
        const std::string key = snapshot.thumbnail ? snapshot.thumbnail->renderKey : std::string();
        const auto known = open_->requestedKeys.find(snapshot.id.value);
        if (known != open_->requestedKeys.end() && known->second == key) {
            continue;
        }
        open_->requestedKeys[snapshot.id.value] = key;
        // The worker works out the render key and drops the job when the stored one is current.
        filmStrip_->requestSnapshotThumbnail(path, recipeOf(snapshot), open_->snapshotGeneration,
                                             key);
    }
}

void MainWindow::beginSnapshotThumbnails() {
    if (!open_) {
        return;
    }
    open_->snapshotGeneration = filmStrip_->beginSnapshots();
    open_->requestedKeys.clear();
    requestSnapshotThumbnails();
}

void MainWindow::updatePasteAction() {
    pasteAction_->setEnabled(clipboard_ && editable() && !photoView_->isCropMode());
    filmStrip_->setPasteEnabled(clipboard_.has_value());
    updateResetAllAction();
}

namespace {

/// @brief Gives the negative a photograph returns to on Reset All.
///
/// The defaults, with the lens recorded for the photograph kept, as the corrections being off
/// keeps it (and as pasting settings does).
/// @param photo Photograph to reset.
/// @return The negative settings.
NegativeSettings resetNegative(const Photo& photo) {
    NegativeSettings result = defaultNegativeFor(photo.metadata());
    result.lens = withCorrectionsOf(photo.negative().lens, result.lens);
    return result;
}

} // namespace

void MainWindow::updateResetAllAction() {
    bool enabled = editable() && !photoView_->isCropMode();
    if (enabled) {
        const Photo& photo = open_->session.photo();
        enabled = photo.state() != resetState(photo.state(), photo.metadata().encoding) ||
                  photo.negative() != resetNegative(photo);
    }
    resetAllAction_->setEnabled(enabled);
    resetAllButton_->setEnabled(enabled);
}

void MainWindow::resetAllSettings() {
    if (!editable() || photoView_->isCropMode()) {
        return;
    }
    guarded([this] {
        developPanel_->finishPendingEdit();
        // A stroke under way is committed now, so that the reset is its own step and Cancel
        // leaves nothing open.
        abandonOverlayDrags();
        if (open_->session.editing()) {
            open_->session.commit();
            refreshPanel();
        }
        const Photo& photo = open_->session.photo();
        if (photo.state() == resetState(photo.state(), photo.metadata().encoding) &&
            photo.negative() == resetNegative(photo)) {
            return;
        }
        const QString file = toQString(photo.path().filename());
        const std::size_t masks = photo.state().localAdjustments.size();
        const std::size_t spots = photo.state().spots.size();
        const bool lens = photo.negative().lens.any();
        bool confirmed = false;
        if (resetPrompts_.confirm) {
            confirmed = resetPrompts_.confirm(file, masks, spots, lens);
        } else {
            QString text = tr("Reset all settings of %1?").arg(file);
            if (masks > 0 && lens) {
                text += " " + tr("This also removes its %n mask(s) and turns off lens corrections.",
                                 nullptr, static_cast<int>(masks));
            } else if (masks > 0) {
                text +=
                    " " + tr("This also removes its %n mask(s).", nullptr, static_cast<int>(masks));
            } else if (lens) {
                text += " " + tr("This also turns off lens corrections.");
            }
            if (spots > 0) {
                text +=
                    " " + tr("This also removes its %n spot(s).", nullptr, static_cast<int>(spots));
            }
            QMessageBox box(QMessageBox::Question, tr("Reset All Settings"), text,
                            QMessageBox::NoButton, this);
            box.setInformativeText(tr("You can undo it from the History."));
            QPushButton* reset = box.addButton(tr("Reset"), QMessageBox::DestructiveRole);
            QPushButton* cancel = box.addButton(QMessageBox::Cancel);
            box.setDefaultButton(reset);
            box.setEscapeButton(cancel);
            box.exec();
            confirmed = box.clickedButton() == reset;
        }
        // The photograph may have changed under the question.
        if (!confirmed || !editable() || photoView_->isCropMode()) {
            return;
        }
        const Photo& current = open_->session.photo();
        // Both parts in one step; refreshPanel() re-decodes when the negative changed.
        open_->session.setState(resetNegative(current),
                                resetState(current.state(), current.metadata().encoding),
                                EditOrigin::Reset, std::string(resetAllDetail));
        refreshPanel();
    });
}

namespace {

/// @brief Counts a shot that left sections out, and adds them to the tally's list.
void noteSkipped(PasteTally& tally, const std::vector<CopySection>& skipped) {
    if (skipped.empty()) {
        return;
    }
    ++tally.partial;
    for (const CopySection section : skipped) {
        if (std::ranges::find(tally.skipped, section) == tally.skipped.end()) {
            tally.skipped.push_back(section);
        }
    }
    std::ranges::sort(tally.skipped);
}

} // namespace

void MainWindow::copySettings() {
    if (!editable()) {
        return;
    }
    guarded([this] {
        // A drag still on the slider counts.
        developPanel_->finishPendingEdit();
        chooseCopy(copiedSettingsOf(open_->session.photo()));
    });
}

void MainWindow::chooseCopy(const CopiedSettings& copiedSettings) {
    QSettings saved;
    CopySettingsDialog dialog(restoreCopySections(saved), copiedSettings.fromRaw, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    QSettings store;
    saveCopySections(dialog.remembered(), store);
    clipboard_ = SettingsClipboard{copiedSettings, dialog.sections()};
    updatePasteAction();
}

void MainWindow::copySettingsFromShot(const QString& primary) {
    const std::filesystem::path path(primary.toStdU16String());
    if (open_ && open_->session.photo().path() == path) {
        if (editable()) {
            copySettings();
        } else {
            // No pixels yet, so no edit is pending.
            guarded([this] { chooseCopy(copiedSettingsOf(open_->session.photo())); });
        }
        return;
    }
    std::optional<CopiedSettings> copiedSettings;
    try {
        DebugDiagnostics log(debugLog_.diagnostics);
        copiedSettings = copiedSettingsOf(openPhoto(path, log));
    } catch (const std::exception& error) {
        statusLine_->showMessage(
            tr("Cannot read the settings of %1: %2")
                .arg(toQString(path.filename()), QString::fromUtf8(error.what())),
            8000);
        return;
    }
    chooseCopy(*copiedSettings);
}

MainWindow::SessionPaste MainWindow::pasteIntoSession() {
    developPanel_->finishPendingEdit();
    // A stroke under way is committed by the session, then the paste is its own step.
    abandonOverlayDrags();
    const Photo& photo = open_->session.photo();
    AppliedCopiedSettings applied =
        withCopiedSettings(photo, clipboard_->copiedSettings, clipboard_->sections);
    SessionPaste result;
    result.skipped = applied.skipped;
    if (lensDatabase_ == nullptr && applied.negative.lens.any() && !applied.negative.lens.lens &&
        applied.negative != photo.negative()) {
        // The lens this photograph is matched to is recorded with the paste (ADR 050, section
        // 6), and the database that finds it is still loading.
        return result;
    }
    // The session records the target's own lens when the paste turns a correction on (ADR 050,
    // section 6); the one copied from is never carried.
    result.done = true;
    result.changed = applied.state != photo.state() || applied.negative != photo.negative();
    const bool geometryChanged = applied.state.settings.geometry != photo.state().settings.geometry;
    // Both parts in one step; refreshPanel() re-decodes when the negative changed.
    open_->session.setState(applied.negative, applied.state, EditOrigin::Paste);
    refreshPanel();
    if (geometryChanged && open_->decoded) {
        // A crop drawn on another frame may not fit this one.
        open_->cropSnapNoticed = false;
        noteCropSnap(shapeOf(*open_->decoded));
    }
    return result;
}

void MainWindow::pasteSettings() {
    if (!clipboard_ || !editable() || photoView_->isCropMode()) {
        return;
    }
    guarded([this] {
        const SessionPaste result = pasteIntoSession();
        if (!result.done) {
            statusLine_->showMessage(tr("The lens database is still loading; paste again once "
                                        "it has."),
                                     6000);
            return;
        }
        const QString skipped = skippedMessage(result.skipped);
        if (!skipped.isEmpty()) {
            statusLine_->showMessage(skipped, 8000);
        } else if (!result.changed) {
            statusLine_->showMessage(tr("Nothing to paste."), 4000);
        }
    });
}

void MainWindow::pasteSettingsOntoShots(const QStringList& primaries) {
    if (!clipboard_ || primaries.isEmpty()) {
        return;
    }
    const auto isOpen = [this](const std::filesystem::path& path) {
        return open_ && open_->session.photo().path() == path;
    };
    bool openTarget = false;
    std::vector<std::filesystem::path> others;
    for (const QString& primary : primaries) {
        std::filesystem::path path(primary.toStdU16String());
        if (isOpen(path)) {
            openTarget = true;
        } else {
            others.push_back(std::move(path));
        }
    }
    const auto refuseOpen = [this] {
        statusLine_->showMessage(
            tr("Settings cannot be pasted onto %1 now: it is loading, cropped or showing a "
               "snapshot.")
                .arg(toQString(open_->session.photo().path().filename())),
            6000);
    };
    if (openTarget && (!editable() || photoView_->isCropMode())) {
        refuseOpen();
        return;
    }
    if (others.empty()) {
        pasteSettings();
        return;
    }
    if (lensDatabase_ == nullptr && clipboard_->copiedSettings.fromRaw &&
        std::ranges::find(clipboard_->sections, CopySection::Lens) != clipboard_->sections.end() &&
        clipboard_->copiedSettings.negative.lens.any()) {
        statusLine_->showMessage(tr("The lens database is still loading; paste again once it has."),
                                 6000);
        return;
    }
    const std::filesystem::path openPath =
        openTarget ? open_->session.photo().path() : std::filesystem::path();
    const QString openName = openTarget ? toQString(openPath.filename()) : QString();
    bool confirmed = false;
    if (pastePrompts_.confirm) {
        confirmed = pastePrompts_.confirm(others.size(), openName);
    } else {
        const int total = static_cast<int>(others.size()) + (openTarget ? 1 : 0);
        QMessageBox box(QMessageBox::Question, tr("Paste Settings"),
                        tr("Paste settings onto %n shot(s)?", nullptr, total),
                        QMessageBox::NoButton, this);
        QString detail = tr("This overwrites the saved settings of %n shot(s) in the copied "
                            "sections and cannot be undone.",
                            nullptr, static_cast<int>(others.size()));
        if (openTarget) {
            detail += " " + tr("%1 is open: it takes them as an edit you can undo.").arg(openName);
        }
        box.setInformativeText(detail);
        QPushButton* paste = box.addButton(tr("Paste"), QMessageBox::AcceptRole);
        QPushButton* cancel = box.addButton(QMessageBox::Cancel);
        // Cancel is the default: the paste cannot be undone, so Enter must not confirm it.
        box.setDefaultButton(cancel);
        box.setEscapeButton(cancel);
        box.exec();
        confirmed = box.clickedButton() == paste;
    }
    // The window may have changed under the question.
    if (!confirmed || !clipboard_) {
        return;
    }
    if (openTarget && (!open_ || open_->session.photo().path() != openPath || !editable() ||
                       photoView_->isCropMode())) {
        statusLine_->showMessage(tr("Settings cannot be pasted onto %1 now: it is loading, "
                                    "cropped or showing a snapshot.")
                                     .arg(openName),
                                 6000);
        return;
    }
    const SettingsClipboard copy = *clipboard_;
    PasteBatch batch;
    batch.tally.total = others.size() + (openTarget ? 1 : 0);
    const auto addSkipped = [&batch](const std::vector<CopySection>& skipped) {
        noteSkipped(batch.tally, skipped);
    };
    if (openTarget) {
        bool carried = false;
        guarded([&] {
            const SessionPaste result = pasteIntoSession();
            carried = true;
            if (!result.done) {
                // Not expected from the window (an open shot whose corrections await the database
                // is not editable, and the whole paste waits for it above), but the contract of
                // pasteIntoSession allows it, and a silent skip would hide it.
                ++batch.tally.failed;
                batch.details << tr("%1: the lens database had not loaded").arg(openName);
                return;
            }
            if (result.changed) {
                ++batch.tally.pasted;
                batch.tally.openName = openName;
            } else {
                ++batch.tally.unchanged;
            }
            addSkipped(result.skipped);
        });
        if (!carried) {
            ++batch.tally.failed;
            batch.details << tr("%1: the settings could not be pasted").arg(openName);
        }
    }
    batch.owed = others.size();
    const std::size_t count = others.size();
    // Stored before submitting: a result may land on the GUI thread only after this returns, but
    // the number is needed as the key.
    const std::uint64_t number = pasteWriter_.submit(
        std::move(others), PasteJob{copy.copiedSettings, copy.sections, lensDatabase_});
    pasteBatches_.emplace(number, std::move(batch));
    statusLine_->showMessage(
        tr("Pasting settings onto %n shot(s)…", nullptr, static_cast<int>(count)));
}

void MainWindow::deleteSettingsOnShots(const QStringList& primaries) {
    if (primaries.isEmpty()) {
        return;
    }
    std::vector<std::filesystem::path> others;
    std::optional<std::filesystem::path> openPath;
    for (const QString& primary : primaries) {
        std::filesystem::path path(primary.toStdU16String());
        if (open_ && open_->session.photo().path() == path) {
            openPath = std::move(path);
        } else {
            others.push_back(std::move(path));
        }
    }
    const auto refuseOpen = [this](const QString& name) {
        statusLine_->showMessage(
            tr("Settings cannot be deleted from %1 now: it is loading, cropped, saving a "
               "snapshot or showing one.")
                .arg(name),
            6000);
    };
    const QString openName = openPath ? toQString(openPath->filename()) : QString();
    if (openPath &&
        (!editable() || photoView_->isCropMode() || open_->structuralTicket.has_value())) {
        refuseOpen(openName);
        return;
    }
    const std::size_t total = others.size() + (openPath ? 1 : 0);
    const QString firstName =
        toQString(openPath && others.empty() ? openPath->filename() : others.front().filename());
    const bool discards = openPath && open_->session.hasUnsavedChanges();
    std::optional<SettingsDeletion> scope;
    if (deletePrompts_.choose) {
        scope = deletePrompts_.choose(total, firstName, openPath ? openName : QString());
    } else {
        DeleteSettingsDialog dialog(total, firstName, openPath ? openName : QString(), this);
        if (dialog.exec() == QDialog::Accepted) {
            scope = dialog.scope();
        }
    }
    // The window may have changed under the question.
    if (!scope) {
        return;
    }
    if (openPath && (!open_ || open_->session.photo().path() != *openPath || !editable() ||
                     photoView_->isCropMode() || open_->structuralTicket.has_value())) {
        refuseOpen(openName);
        return;
    }
    PasteBatch batch;
    batch.deletion = true;
    batch.tally.total = total;
    if (openPath) {
        // Not through the writer: the session must not save, or take another step, between the
        // deletion and the reload, and it is one file.
        bool carried = false;
        guarded([&] {
            developPanel_->finishPendingEdit();
            cancelOverlayGestures();
            ShotDeletion deleted = ShotDeletion::NothingToDelete;
            try {
                deleted = deleteShotSettings(*openPath, *scope);
            } catch (const std::exception& error) {
                ++batch.tally.failed;
                batch.details << QStringLiteral("%1: %2").arg(openName,
                                                              QString::fromUtf8(error.what()));
                carried = true;
                return;
            }
            carried = true;
            filmStrip_->noteOwnWrite(*openPath);
            filmStrip_->noteSettingsSaved(*openPath);
            // What the sidecar holds now becomes the session, edits and history included.
            try {
                DebugDiagnostics debug(debugLog_.diagnostics);
                SidecarWatch log(debug);
                OpenDocument document = openDocument(*openPath, log);
                adoptReadDocument(std::move(document), log.unreadable);
            } catch (const std::exception& error) {
                ++batch.tally.failed;
                batch.details << tr("%1: cannot reload the sidecar: %2")
                                     .arg(openName, QString::fromUtf8(error.what()));
                return;
            }
            if (deleted == ShotDeletion::Deleted || discards) {
                ++batch.tally.pasted;
            } else {
                ++batch.tally.unchanged;
            }
        });
        if (!carried) {
            ++batch.tally.failed;
            batch.details << tr("%1: the settings could not be deleted").arg(openName);
        }
    }
    if (others.empty()) {
        statusLine_->showMessage(deletionSummary(batch.tally),
                                 batch.tally.failed > 0 ? 12000 : 8000, batch.details.join('\n'));
        return;
    }
    batch.owed = others.size();
    const std::size_t count = others.size();
    PasteJob job;
    job.deletion = *scope;
    const std::uint64_t number = pasteWriter_.submit(std::move(others), std::move(job));
    pasteBatches_.emplace(number, std::move(batch));
    statusLine_->showMessage(
        tr("Deleting settings of %n shot(s)…", nullptr, static_cast<int>(count)));
}

void MainWindow::pasteWriteLanded(const PasteWriteResult& result) {
    const auto found = pasteBatches_.find(result.batch);
    if (found == pasteBatches_.end()) {
        return;
    }
    PasteBatch& batch = found->second;
    const QString file = toQString(result.photo.filename());
    if (!result.outcome) {
        ++batch.tally.failed;
        batch.details << QStringLiteral("%1: %2").arg(file, QString::fromStdString(result.error));
    } else {
        switch (result.outcome->status) {
        case SidecarPasteStatus::LensDatabaseNeeded:
            ++batch.tally.failed;
            batch.details << tr("%1: the lens database had not loaded").arg(file);
            break;
        case SidecarPasteStatus::Written:
            ++batch.tally.pasted;
            if (result.stamp) {
                filmStrip_->noteOwnWrite(result.photo, *result.stamp);
            } else {
                filmStrip_->noteOwnWrite(result.photo);
            }
            filmStrip_->noteSettingsSaved(result.photo);
            // Opened after the question: the external-change path keeps unsaved edits.
            if (open_ && open_->session.photo().path() == result.photo) {
                sidecarChangedOnDisk(toQString(result.photo));
            }
            break;
        case SidecarPasteStatus::Unchanged:
            ++batch.tally.unchanged;
            break;
        }
        noteSkipped(batch.tally, result.outcome->skipped);
    }
    if (batch.owed > 0) {
        --batch.owed;
    }
    if (batch.owed == 0) {
        showPasteSummary(result.batch);
    }
}

void MainWindow::showPasteSummary(std::uint64_t batch) {
    const auto found = pasteBatches_.find(batch);
    if (found == pasteBatches_.end()) {
        return;
    }
    const PasteBatch& done = found->second;
    QStringList lines = done.details;
    constexpr qsizetype shown = 8;
    if (lines.size() > shown) {
        const qsizetype rest = lines.size() - shown;
        lines = lines.first(shown);
        lines << tr("… and %n more", nullptr, static_cast<int>(rest));
    }
    statusLine_->showMessage(done.deletion ? deletionSummary(done.tally) : pasteSummary(done.tally),
                             done.tally.failed > 0 ? 12000 : 8000, lines.join('\n'));
    pasteBatches_.erase(found);
}

void MainWindow::closeCropOverlay() {
    photoView_->cropOverlay().stop();
    photoView_->setCropMode(false);
    cropAction_->setChecked(false);
    culling_->setCropMode(false);
    developPanel_->setCropMode(false);
    for (QShortcut* shortcut : cropShortcuts_) {
        shortcut->setEnabled(false);
    }
    lastCropRender_.reset();
    cropRequests_.clear();
    submitMeasured(); // The developed picture again.
}

void MainWindow::leaveCropMode(bool accept) {
    if (!photoView_->isCropMode()) {
        return;
    }
    closeCropOverlay();
    // Renders of the crop mode still on their way are not of the cropped frame.
    firstRequest_ = latestRequest_ + 1;
    updateZoomControls();
    guarded([this, accept] {
        if (open_->session.editing()) {
            if (accept) {
                open_->session.commit(EditOrigin::Crop);
            } else {
                open_->session.cancel();
            }
        }
        refreshPanel();
    });
}

void MainWindow::editGeometry(const GeometryCommand& command) {
    if (!editable()) {
        return;
    }
    if (photoView_->isCropMode()) {
        photoView_->cropOverlay().edit(command.crop);
        return;
    }
    guarded([this, &command] {
        developPanel_->finishPendingEdit();
        // A stroke under way is committed by the session, then the turn is its own step.
        abandonOverlayDrags();
        const Photo& photo = open_->session.photo();
        open_->session.setState(command.state(photo.metadata(), photo.state()));
        refreshPanel();
    });
}

void MainWindow::setStraightening(bool straightening) {
    if (straightening && !photoView_->isCropMode()) {
        setCropMode(true);
    }
    if (photoView_->isCropMode()) {
        photoView_->cropOverlay().setStraightening(straightening);
    }
}

GeometrySettings MainWindow::reconciledGeometry(const GeometrySettings& geometry) {
    // Outside the crop mode the panel's state already follows the rules (core's Edits.h).
    if (!photoView_->isCropMode() || !open_->decoded ||
        geometry == open_->session.photo().state().settings.geometry) {
        return geometry;
    }
    photoView_->cropOverlay().adopt(geometry);
    submitMeasured();
    return photoView_->cropOverlay().editing().geometry();
}

void MainWindow::pickNeutralAt(const QPointF& point) {
    if (!editable()) {
        return;
    }
    const double x = point.x();
    const double y = point.y();

    setPicking(false);
    guarded([this, x, y] {
        developPanel_->finishPendingEdit();
        // The preview is of a reduced copy, but its frame is the developed
        // frame, so normalised coordinates hold against the full source.
        const DevelopState& current = open_->session.photo().state();
        const ColourTemperature light = neutralTemperatureAt(*open_->decoded, current, x, y);
        DevelopState next = current;
        DevelopSettings source;
        source.color = {WhiteBalanceMode::Custom, light.kelvin, light.tint};
        constexpr std::array<std::string_view, 3> keys{"whiteBalance", "temperature", "tint"};
        next = withValues(open_->session.photo().metadata(), std::move(next), keys, source);
        open_->session.begin();
        open_->session.update(next);
        open_->session.commit();
        refreshPanel();
    });
}

void MainWindow::guarded(const std::function<void()>& action) {
    if (!open_) {
        return;
    }
    try {
        action();
    } catch (const std::exception& error) {
        const QString message = QString::fromUtf8(error.what());
        // The edit is about to be cancelled, whatever the overlay was tracking.
        abandonOverlayDrags();
        if (photoView_->isCropMode()) {
            // The crop on screen can no longer be kept in step with the session.
            closeCropOverlay();
            firstRequest_ = latestRequest_ + 1;
            updateZoomControls();
        }
        try {
            if (open_->session.editing()) {
                open_->session.cancel();
            }
            refreshPanel();
        } catch (const std::exception&) {
            // Nothing more can be done; the message below still tells the user.
        }
        QMessageBox::warning(this, tr("Cannot Edit Photograph"), message);
    }
}

void MainWindow::showPanel() {
    const Photo& photo = shownPhoto();
    const bool raw = !std::holds_alternative<NamedEncoding>(photo.metadata().encoding);
    PanelContext context{raw,
                         std::nullopt,
                         defaultStateFor(photo.metadata().encoding).settings,
                         photo.metadata(),
                         photo.negative(),
                         lensView().status};
    if (const auto* camera = std::get_if<CameraNative>(&photo.metadata().encoding)) {
        try {
            // The light the pixels went through, which is also what development
            // keeps for whichever of Temp and Tint is not named. For a file that
            // recorded its neutral this is the camera's reading; for one that
            // did not, the decode's substitute (ADR 007), and showing that keeps
            // a row from jumping when only the other one moves.
            context.asShot = temperatureForGains(*camera, camera->appliedMultipliers);
        } catch (const std::invalid_argument&) {
            // A calibration that gives no reading: the rows fall back to a fixed one.
        }
    }
    developPanel_->showState(photo.state(), context);
}

void MainWindow::refreshPanel(std::chrono::milliseconds renderDelay) {
    if (!open_) {
        return;
    }
    const detail::TimingSpan timing("window.panel");
    showPanel();
    syncMasks();
    syncSpots();
    updateHistoryActions();
    // A preview shows settings the save would not store: it waits for the preview to close.
    saveAction_->setEnabled(!previewing() && open_->session.hasUnsavedChanges());
    updateTitle();
    syncDecode();
    if (renderDelay.count() > 0) {
        noiseReductionTimer_.start(renderDelay);
    } else {
        requestRender();
    }
}

void MainWindow::updateTitle() {
    if (!open_) {
        setWindowTitle(tr("arraw"));
        return;
    }
    setWindowTitle(
        tr("%1[*] \u2014 arraw").arg(toQString(open_->session.photo().path().filename())));
    setWindowModified(open_->session.hasUnsavedChanges());
}

void MainWindow::showDebugWindow() {
    if (!debugWindow_) {
        debugWindow_ = new DebugWindow(debugLog_, this);
    }
    debugWindow_->show();
    debugWindow_->raise();
    debugWindow_->activateWindow();
}

void MainWindow::buildImageView() {
    photoView_ = new PhotoView(this);
    photoView_->installEventFilter(this);
    connect(photoView_, &PhotoView::picked, this, &MainWindow::pickNeutralAt);
    connect(photoView_, &PhotoView::zoomChanged, this, &MainWindow::updateZoomControls);
    // A drag or a wheel burst makes many events; they ask for one render per turn.
    connect(photoView_, &PhotoView::viewChanged, this, [this] {
        if (open_) {
            interactionTimer_.start();
        }
    });
    CropOverlay& crop = photoView_->cropOverlay();
    connect(&crop, &CropOverlay::geometryEdited, this, [this](const GeometrySettings& geometry) {
        guarded([this, &geometry] {
            if (!open_->session.editing()) {
                return;
            }
            DevelopState next = open_->session.photo().state();
            next.settings.geometry = geometry;
            open_->session.update(next);
            refreshPanel();
            // The crop being drawn changes the count without a render.
            submitMeasured();
        });
    });
    connect(&crop, &CropOverlay::finished, this, [this](bool accepted) {
        // The overlay has stopped itself and is still shown; the window leaves the mode.
        leaveCropMode(accepted);
    });
    connect(&crop, &CropOverlay::historyChanged, this, &MainWindow::updateHistoryActions);
    connect(&crop, &CropOverlay::renderWanted, this, [this] {
        if (open_) {
            interactionTimer_.start();
        }
    });
    setCentralWidget(photoView_);
    renderIndicator_ = new RenderIndicator(this);
    connect(renderIndicator_, &RenderIndicator::changed, renderProgress_,
            &RenderProgressPie::setDisplay);
    updateZoomControls();
}

void MainWindow::showRenderProgress(std::uint64_t request, double fraction, ProgressStep step) {
    if (request == latestRequest_ && request >= firstRequest_) {
        renderIndicator_->report(fraction, step);
    }
}

void MainWindow::buildStatusBar() {
    // Our own line, so that the pie stays beside a message instead of being hidden by it.
    statusLine_ = new StatusLine(zoomButton_, this);
    statusBar()->addWidget(statusLine_, 1);
    renderProgress_ = statusLine_->pie();
    renderProgress_->setPhotoOpen(false);
    deviceLabel_ = statusLine_->deviceLabel();
    // Stops the merge the line shows, the oldest.
    connect(statusLine_->cancelButton(), &QToolButton::clicked, this, [this] {
        if (!externalToolRuns_.empty()) {
            auto& [id, run] = *externalToolRuns_.begin();
            run.cancelling = true;
            (void)externalToolQueue_.cancel(id);
            showExternalToolStatus();
        }
    });
}

void MainWindow::showDevice(const PreviewResult& result) {
    previewOnGpu_ = result.onGpu;
    QString text = result.onGpu
                       ? tr("Preview: GPU \u2014 %1").arg(QString::fromStdString(result.deviceName))
                       : tr("Preview: CPU");
    if (result.level > 0) {
        // A reduced copy of the photograph was developed: 1/2^level of its linear size.
        text += tr(" \u00b7 1/%1").arg(1ULL << result.level);
    }
    deviceLabel_->setText(text);
    deviceLabel_->setToolTip(QString::fromStdString(result.fallbackReason));
}

namespace {

/// @brief Tells whether a listing of a folder brings a file.
///
/// The file lies in the folder itself or, when subfolders are listed, below it in folders that
/// the listing enters (::arraw::isListedFolder), however deep.
/// @param root Folder listed.
/// @param recursive Whether its subfolders are listed.
/// @param file File to look for.
bool listingReaches(const std::filesystem::path& root, bool recursive,
                    const std::filesystem::path& file) {
    const std::filesystem::path folder = withoutTrailingSeparator(root).lexically_normal();
    const std::filesystem::path parent = file.parent_path().lexically_normal();
    if (parent == folder) {
        return true;
    }
    if (!recursive) {
        return false;
    }
    const std::filesystem::path relative = parent.lexically_relative(folder);
    if (relative.empty() || *relative.begin() == "..") {
        return false;
    }
    std::filesystem::path at = folder;
    for (const std::filesystem::path& part : relative) {
        at /= part;
        std::error_code error;
        const std::filesystem::directory_entry entry(at, error);
        if (error || !isListedFolder(entry)) {
            return false;
        }
    }
    return true;
}

/// @brief Builds the open dialog's name filters from the extensions arraw opens.
///
/// All images first, then one group each for RAW, JPEG, PNG and TIFF, so the
/// dialog cannot offer what ::arraw::loadImage would not decode, nor leave out
/// what it would.
QString openFileFilter() {
    QStringList all;
    QStringList raw;
    for (const std::string_view extension : supportedImageExtensions()) {
        const QString pattern =
            QStringLiteral("*.") +
            QString::fromUtf8(extension.data(), static_cast<qsizetype>(extension.size()));
        all << pattern;
        if (extension != "jpg" && extension != "jpeg" && extension != "png" && extension != "tif" &&
            extension != "tiff") {
            raw << pattern;
        }
    }
    return MainWindow::tr("All Images (%1);;RAW Images (%2);;JPEG Images (*.jpg *.jpeg);;"
                          "PNG Images (*.png);;TIFF Images (*.tif *.tiff);;All Files (*)")
        .arg(all.join(' '), raw.join(' '));
}

} // namespace

void MainWindow::openFileWithDialog() {
    const QString filter = openFileFilter();
    const QString fileName =
        QFileDialog::getOpenFileName(this, tr("Open Photograph"), dialogFolder(), filter);
    if (fileName.isEmpty()) {
        return; // Cancelled.
    }
    // Through UTF-16, not toStdString(): on Windows a path built from a narrow
    // string is read in the ANSI code page, which mangles non-ASCII names.
    openFile(std::filesystem::path(fileName.toStdU16String()));
}

void MainWindow::openInitialPath(const std::optional<std::filesystem::path>& path) {
    QSettings store;
    const auto selected = path ? path : restoreOpenPath(store);
    if (!selected) {
        return;
    }
    const std::filesystem::path absolute(
        QFileInfo(toQString(*selected)).absoluteFilePath().toStdU16String());
    std::error_code error;
    if (std::filesystem::is_directory(absolute, error)) {
        openFolder(absolute);
    } else {
        // A photograph restored from below the strip's remembered folder: list that folder
        // first, so that the strip is what it was.
        if (!path && filmStrip_->includeSubfolders()) {
            const std::filesystem::path root(store.value("lastFolder").toString().toStdU16String());
            if (!root.empty() &&
                root.lexically_normal() != absolute.parent_path().lexically_normal()) {
                try {
                    filmStrip_->setFolder(root);
                } catch (const std::exception&) {
                    // openFile lists the photograph's own folder instead.
                }
            }
        }
        openFile(absolute);
    }
}

void MainWindow::openFile(const std::filesystem::path& path) {
    // The one place that can tell the user: an exception must not leave a
    // function Qt's event loop called, which ends in std::terminate. The pixels are
    // decoded afterwards, on the loader's thread, and a failure there is reported
    // by decodeLanded.
    const detail::TimingSpan timing("window.openFile");
    try {
        DebugDiagnostics debug(debugLog_.diagnostics);
        SidecarWatch log(debug);
        OpenDocument document = [&] {
            const detail::TimingSpan metadataTiming("window.open.metadata");
            return openDocument(path, log);
        }();
        // Asked once the file is known to open, so that cancelling the dialog
        // or choosing a bad file leaves the current photograph and its edits.
        if (!confirmLeavingPhoto()) {
            return;
        }
        const std::filesystem::path folder = path.parent_path();
        // Asked of the strip's own listing: a path under a folder it skips (a symbolic link,
        // a hidden folder) or has not refreshed yet is not listed, however it is spelled. One
        // that the listing under way is still to bring stays where it is, and waits for it.
        const bool listed = filmStrip_->shotContaining(path).has_value();
        const bool coming =
            !listed && filmStrip_->isListing() &&
            listingReaches(filmStrip_->folder(), filmStrip_->includeSubfolders(), path);
        // A file chosen now wins over the first shot of a folder opened before.
        activateFirstListed_ = false;
        if (!listed && !coming) {
            try {
                const detail::TimingSpan folderTiming("window.folder.scan");
                filmStrip_->setFolder(folder, path);
            } catch (const std::exception& error) {
                // The photograph itself opened; only the strip cannot show its folder.
                statusLine_->showMessage(
                    tr("Cannot list %1: %2")
                        .arg(toQString(folder), QString::fromUtf8(error.what())),
                    8000);
            }
        }
        showPhoto(std::move(document), log.unreadable);
        // The shot that holds the file, as its primary or as a companion; the file the user
        // chose stays the one developed. While the strip is listed, it becomes active when it
        // arrives.
        if (const auto shot = filmStrip_->shotContaining(path)) {
            filmStrip_->setActive(*shot);
        } else if (filmStrip_->isListing()) {
            filmStrip_->setActive(path);
        } else {
            filmStrip_->clearActive();
        }
    } catch (const std::exception& error) {
        QMessageBox::warning(this, tr("Cannot Open Photograph"),
                             tr("%1\n\n%2").arg(toQString(path), QString::fromUtf8(error.what())));
    }
}

void MainWindow::openFolderWithDialog() {
    const QString folder = QFileDialog::getExistingDirectory(
        this, tr("Open Folder"), dialogFolder(), QFileDialog::ShowDirsOnly);
    if (!folder.isEmpty()) {
        openFolder(std::filesystem::path(folder.toStdU16String()));
    }
}

void MainWindow::openFolder(const std::filesystem::path& folder) {
    if (!confirmLeavingPhoto()) {
        return;
    }
    try {
        const detail::TimingSpan folderTiming("window.folder.scan");
        filmStrip_->setFolder(folder);
    } catch (const std::exception& error) {
        QMessageBox::warning(
            this, tr("Cannot Open Folder"),
            tr("%1\n\n%2").arg(toQString(folder), QString::fromUtf8(error.what())));
        return;
    }
    rememberFolder(filmStrip_->folder());
    QSettings().remove("lastFile");
    // The first shot the strip shows opens once the listing brings it (firstShotListed).
    armFirstListed();
}

void MainWindow::armFirstListed() {
    activateFirstListed_ = true;
    cleanWhenArmed_ = !open_ || !open_->session.hasUnsavedChanges();
}

bool MainWindow::editedSinceAsked() {
    if (!cleanWhenArmed_ || !open_) {
        return false;
    }
    try {
        developPanel_->finishPendingEdit();
    } catch (const std::exception&) {
        // The edit stays open, and counts as unsaved below.
    }
    return open_->session.hasUnsavedChanges();
}

void MainWindow::activateShot(const QString& primary) {
    const std::filesystem::path path(primary.toStdU16String());
    const detail::TimingSpan timing("window.activateShot");
    try {
        DebugDiagnostics debug(debugLog_.diagnostics);
        SidecarWatch log(debug);
        OpenDocument document = [&] {
            const detail::TimingSpan metadataTiming("window.open.metadata");
            return openDocument(path, log);
        }();
        if (!confirmLeavingPhoto()) {
            return; // The strip keeps its active shot and selection.
        }
        showPhoto(std::move(document), log.unreadable);
        filmStrip_->setActive(path);
    } catch (const std::exception& error) {
        QMessageBox::warning(this, tr("Cannot Open Photograph"),
                             tr("%1\n\n%2").arg(toQString(path), QString::fromUtf8(error.what())));
    }
}

QString MainWindow::dialogFolder() const {
    const QString remembered = QSettings().value("lastFolder").toString();
    return remembered.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::PicturesLocation)
                                : remembered;
}

void MainWindow::rememberFolder(const std::filesystem::path& folder) {
    QSettings().setValue("lastFolder", QFileInfo(toQString(folder)).absoluteFilePath());
}

void MainWindow::buildFilmStripDock() {
    stripDock_ = new QDockWidget(tr("Film Strip"), this);
    stripDock_->setObjectName("FilmStripDock");
    stripDock_->setAllowedAreas(Qt::TopDockWidgetArea | Qt::BottomDockWidgetArea);
    // Closable for the View menu's toggle; the strip's own title bar has no close button.
    stripDock_->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable |
                            QDockWidget::DockWidgetClosable);
    filmStrip_->setMinimumHeight(80);
    stripDock_->setWidget(filmStrip_);
    stripDock_->setTitleBarWidget(filmStrip_->titleBar());
    addDockWidget(Qt::BottomDockWidgetArea, stripDock_);
    resizeDocks({stripDock_}, {132}, Qt::Vertical);

    QAction* toggle = stripDock_->toggleViewAction();
    toggle->setObjectName("filmStripAction");
    toggle->setText(tr("&Film Strip"));

    filmStrip_->setMarksWriter([this](const std::filesystem::path& primary,
                                      const PhotoMarks& marks) { writeMarks(primary, marks); });
    connect(filmStrip_, &FilmStrip::activationRequested, this, &MainWindow::activateShot);
    // Dropping the subfolders may take the open photograph out of the strip: ask about its
    // unsaved edits first, and move on to the first shot that is left.
    filmStrip_->setSubfoldersLeaveGuard([this] { return confirmLeavingPhoto(); });
    connect(filmStrip_, &FilmStrip::includeSubfoldersToggled, this, [this](bool include) {
        // The open photograph is active again if the new listing brings it, before the first
        // shot is announced; if it does not, the first shot opens. An empty listing leaves the
        // photograph open, without an active shot.
        if (!include && open_) {
            armFirstListed();
        }
    });
    connect(filmStrip_, &FilmStrip::firstShotListed, this, [this](const QString& primary) {
        // Not when the user, or a file opened since, has made a shot active already. Nor when
        // the open photograph was edited while the listing was on its way: leaving it was asked
        // about before (openFolder, or the subfolders' guard), and is not asked twice.
        if (std::exchange(activateFirstListed_, false) && !filmStrip_->activePrimary() &&
            !editedSinceAsked()) {
            activateShot(primary);
        }
    });
    // A listing that brought no shot opens nothing, now or at a later listing.
    connect(filmStrip_, &FilmStrip::listingEnded, this, [this] { activateFirstListed_ = false; });
    connect(filmStrip_, &FilmStrip::folderRequested, this, &MainWindow::openFolderWithDialog);
    connect(filmStrip_, &FilmStrip::exportRequested, this, &MainWindow::exportShots);
    connect(filmStrip_, &FilmStrip::copySettingsRequested, this, &MainWindow::copySettingsFromShot);
    connect(filmStrip_, &FilmStrip::pasteSettingsRequested, this,
            &MainWindow::pasteSettingsOntoShots);
    connect(filmStrip_, &FilmStrip::deleteSettingsRequested, this,
            &MainWindow::deleteSettingsOnShots);
    filmStrip_->setExportPresetMenuFiller([this](QMenu& menu, const QStringList& primaries) {
        fillExportPresetMenu(menu, [this, primaries](const ExportSettings& settings) {
            exportShotsWith(primaries, settings);
        });
    });
    filmStrip_->setMergeMenuFiller(
        [this](QMenu& menu, const QStringList& primaries) { fillMergeMenu(menu, primaries); });
    connect(filmStrip_, &FilmStrip::sidecarChangedExternally, this,
            &MainWindow::sidecarChangedOnDisk);
    connect(filmStrip_, &FilmStrip::snapshotThumbnailReady, this,
            &MainWindow::snapshotThumbnailLanded);
}

void MainWindow::writeMarks(const std::filesystem::path& primary, const PhotoMarks& marks) {
    // The marks of a shot live in its primary's sidecar. The session writes them for the
    // photograph it holds; a companion open in the develop view has a sidecar of its own, and
    // the shot's marks are not in it.
    if (open_ && open_->session.photo().path() == primary) {
        setMarksForCurrent(marks);
    } else {
        writeSidecarMarks(primary, marks);
    }
}

void MainWindow::adoptReadDocument(OpenDocument&& document, bool sidecarUnreadable) {
    // The pixels are the same file's; only the settings and marks are read again, and the view
    // stays where it is.
    auto decoded = open_->decoded;
    const DecodeOptions decodedOptions = open_->decodedOptions;
    auto cameraPreview = std::move(open_->cameraPreview);
    auto lastCropImage = std::move(open_->lastCropImage);
    const auto ticket = open_->structuralTicket;
    open_.emplace(OpenPhoto{EditSession(std::move(document), lensDatabase_), std::move(decoded),
                            decodedOptions, std::move(cameraPreview), std::move(lastCropImage)});
    // A new session: results of the old one are dropped, and any preview is over.
    open_->serial = ++sessionSerial_;
    // A structural write still in flight keeps the actions off until its result is dropped.
    open_->structuralTicket = ticket;
    open_->sidecarUnreadable = sidecarUnreadable;
    snapshotModel_->clear();
    shownSnapshots_.reset();
    updateEditingActions(); // The preview, if any, is over.
    refreshPanel();         // Re-decodes if the sidecar's negative is not the shown pixels'.
    beginSnapshotThumbnails();
}

void MainWindow::sidecarChangedOnDisk(const QString& primary) {
    const std::filesystem::path path(primary.toStdU16String());
    if (!open_ || open_->session.photo().path() != path) {
        return; // The strip has refreshed the marks; nothing else is open on it.
    }
    const QString name = toQString(path.filename());
    // Read first: a change that leaves the session's view of the disk intact interrupts nothing.
    std::optional<OpenDocument> read;
    bool unreadable = false;
    try {
        DebugDiagnostics debug(debugLog_.diagnostics);
        SidecarWatch log(debug);
        read.emplace(openDocument(path, log));
        unreadable = log.unreadable;
    } catch (const std::exception& error) {
        statusLine_->showMessage(
            tr("Cannot reload the sidecar of %1: %2").arg(name, QString::fromUtf8(error.what())),
            10000);
        return;
    }
    OpenDocument& document = *read;
    const auto adoptDiskSnapshots = [&] {
        if (document.snapshots != open_->session.snapshots() ||
            document.unreadableSnapshots != open_->session.unreadableSnapshots()) {
            open_->session.adoptSnapshots(document.snapshots, document.unreadableSnapshots);
            refreshSnapshotUi();
            requestSnapshotThumbnails();
        }
    };
    {
        const Photo& photo = document.photo;
        const Photo& saved = open_->session.saved();
        if (photo.state() == saved.state() && photo.negative() == saved.negative() &&
            photo.marks() == saved.marks()) {
            // Own writes, a touch and snapshot-only changes end up here, whatever the dirty state.
            // A readable sidecar that matches the session clears the block on its export. A
            // damaged one, read as the default photograph, changes nothing: the session already
            // holds what was saved.
            if (!unreadable) {
                open_->sidecarUnreadable = false;
            }
            adoptDiskSnapshots();
            if (document.savedBase == open_->session.savedBaseSnapshot()) {
                return;
            }
        }
    }
    // The active settings or the saved base changed elsewhere.
    leaveCropMode(true);
    // A gesture under way belongs to the state being replaced.
    cancelOverlayGestures();
    try {
        developPanel_->finishPendingEdit();
    } catch (const std::exception&) {
        // The edit stays open, and counts as unsaved below.
    }
    if (open_->session.hasUnsavedChanges()) {
        // Snapshots are durable whatever the dirty state is.
        adoptDiskSnapshots();
        statusLine_->showMessage(
            tr("The sidecar of %1 changed on disk; your unsaved edits are kept.").arg(name), 10000);
        return;
    }
    try {
        adoptReadDocument(std::move(document), unreadable);
        const QString reloaded = tr("Reloaded %1: its sidecar changed on disk.").arg(name);
        statusLine_->showMessage(reloaded, 5000);
        if (open_->decoded) {
            // Without pixels, the decode landing checks it.
            noteCropSnap(shapeOf(*open_->decoded), reloaded);
        }
    } catch (const std::exception& error) {
        statusLine_->showMessage(
            tr("Cannot reload the sidecar of %1: %2").arg(name, QString::fromUtf8(error.what())),
            10000);
    }
}

namespace {

/// @brief Describes a format for the save dialog's filter.
QString nameFilterFor(ImageFileFormat format) {
    switch (format) {
    case ImageFileFormat::Jpeg:
        return QObject::tr("JPEG Images (*.jpg *.jpeg)");
    case ImageFileFormat::Png:
        return QObject::tr("PNG Images (*.png)");
    case ImageFileFormat::Tiff:
        return QObject::tr("TIFF Images (*.tif *.tiff)");
    case ImageFileFormat::Dng:
        return QObject::tr("DNG Images (*.dng)");
    }
    return {};
}

} // namespace

void MainWindow::exportWithDialog() {
    exportPhotoImpl(std::nullopt);
}

void MainWindow::exportPhotoWith(const ExportSettings& settings) {
    exportPhotoImpl(settings);
}

void MainWindow::exportPhotoImpl(const std::optional<ExportSettings>& given) {
    if (!open_) {
        return;
    }
    if (!open_->decoded) {
        statusLine_->showMessage(tr("%1 is still being decoded.")
                                     .arg(toQString(open_->session.photo().path().filename())),
                                 5000);
        return;
    }
    // The end of a pending edit may change what is exported.
    developPanel_->finishPendingEdit();
    try {
        const Photo& photo = open_->session.photo();
        // The photograph opened without the edits saved in its sidecar; its export fails, as every
        // export of a photograph whose sidecar cannot be read does. As of the opening: the disk is
        // not read again here.
        if (open_->sidecarUnreadable) {
            QMessageBox::warning(this, tr("Cannot Export Photograph"),
                                 tr("%1\n\nIts sidecar could not be read when it was opened, so "
                                    "its saved edits are missing. Fix or remove the sidecar, "
                                    "then open the photograph again.")
                                     .arg(toQString(photo.path())));
            return;
        }
        const ImageSize frame =
            croppedSize(open_->decoded->size(), open_->decoded->orientation(), photo.state());

        QSettings store;
        ExportSettings settings;
        if (given) {
            settings = *given;
        } else {
            ExportDialog dialog(restoreExportSettings(store), frame, exportPresetStore(),
                                rememberedExportPreset(store), this);
            DebugDiagnostics log(debugLog_.diagnostics);
            dialog.setDiagnostics(&log);
            if (dialog.exec() != QDialog::Accepted) {
                return;
            }
            settings = dialog.settings();
            saveExportSettings(settings, store);
            rememberExportPreset(dialog.chosenPreset(), store);
        }

        // Starts in the folder of the last export, of one photograph or of several.
        std::filesystem::path suggested = suggestedExportPath(photo.path(), settings.format);
        const std::filesystem::path lastFolder(
            store.value(QStringLiteral("export/lastFolder")).toString().toStdU16String());
        std::error_code lastError;
        if (!lastFolder.empty() && std::filesystem::is_directory(lastFolder, lastError)) {
            suggested = suggestedExportPath(lastFolder / photo.path().filename(), settings.format);
        }
        std::filesystem::path typed;
        std::filesystem::path path;
        for (;;) {
            const QString chosen = QFileDialog::getSaveFileName(
                this, tr("Export Image"), toQString(suggested), nameFilterFor(settings.format));
            if (chosen.isEmpty()) {
                return; // Cancelled.
            }
            typed = std::filesystem::path(chosen.toStdU16String());
            path = withSuffix(typed, settings.format);
            const auto moved = sidecarMovedBy(path);
            if (!moved) {
                break;
            }
            // Never renumbered silently: the name is the user's.
            QMessageBox box(QMessageBox::Warning, tr("Export Image"),
                            tr("%1\n\nA file of this name would change the settings file "
                               "name of %2, which would lose its edits. Choose another name.")
                                .arg(toQString(path), toQString(moved->filename())),
                            QMessageBox::NoButton, this);
            const auto* another = box.addButton(tr("Choose Another Name"), QMessageBox::AcceptRole);
            box.addButton(QMessageBox::Cancel);
            box.exec();
            if (box.clickedButton() != another) {
                return;
            }
            suggested = suggestedExportPath(path, settings.format);
        }
        store.setValue(QStringLiteral("export/lastFolder"), toQString(path.parent_path()));
        if (isSameFile(path, photo.path())) {
            QMessageBox::warning(this, tr("Cannot Export Photograph"),
                                 tr("%1\n\nThis is the photograph itself; the export would "
                                    "overwrite it. Choose another name.")
                                     .arg(toQString(path)));
            return;
        }
        std::error_code ignored;
        if (path != typed && std::filesystem::exists(path, ignored) &&
            QMessageBox::question(this, tr("Export Image"),
                                  tr("%1 already exists. Replace it?").arg(toQString(path))) !=
                QMessageBox::Yes) {
            return; // The file dialog only asked about the name as typed.
        }

        // A batch of one: the photograph as it is now, whose lens corrections the export thread
        // resolves against the database, by the same code as everything else. The window's
        // pixels are used only when they were decoded as the export decodes; else the export
        // thread decodes for itself.
        auto spec = std::make_shared<ExportSpec>(exportSpecOf(settings));
        spec->collisions = CollisionPolicy::Overwrite; // The user agreed to replace it.
        ExportItem item{.input = photo.path(),
                        .document = OpenDocument{.photo = photo,
                                                 .snapshots = {},
                                                 .savedBase = std::nullopt,
                                                 .unreadableSnapshots = 0},
                        .pixels = SharedPixels{open_->decoded, open_->decodedOptions},
                        .destination = path,
                        .companions = {}};
        ExportJob job;
        job.items.push_back(std::move(item));
        job.spec = std::move(spec);
        const std::uint64_t id = exportQueue_.enqueue(std::move(job));
        unfinishedExports_.insert(id);
        exportNames_.emplace(std::pair{id, std::size_t{0}}, toQString(path.filename()));
        showExportProgress();
    } catch (const std::exception& error) {
        QMessageBox::warning(this, tr("Cannot Export Photograph"), QString::fromUtf8(error.what()));
    }
}

void MainWindow::exportShots(const QStringList& primaries) {
    exportShotsImpl(primaries, std::nullopt);
}

void MainWindow::exportShotsWith(const QStringList& primaries, const ExportSettings& settings) {
    exportShotsImpl(primaries, settings);
}

void MainWindow::fillExportPresetMenu(QMenu& menu,
                                      std::function<void(const ExportSettings&)> chosen) {
    menu.clear();
    menu.setToolTipsVisible(true);
    ExportPresetCatalog catalog;
    if (exportPresets_) {
        try {
            DebugDiagnostics log(debugLog_.diagnostics);
            catalog = exportPresets_->read(log);
        } catch (const std::exception& error) {
            statusLine_->showMessage(
                tr("Cannot read the export presets: %1").arg(QString::fromUtf8(error.what())),
                8000);
        }
    }
    const auto add = [&](const std::string& name, bool usable, const QString& reason,
                         const ExportSettings& settings) {
        // An ampersand would make a mnemonic.
        QString text = QString::fromStdString(name);
        text.replace(QLatin1Char('&'), QStringLiteral("&&"));
        QAction* action = menu.addAction(text.isEmpty() ? tr("(unnamed)") : text);
        action->setEnabled(usable);
        if (!usable) {
            action->setToolTip(reason);
        }
        if (usable) {
            connect(action, &QAction::triggered, this, [chosen, settings] { chosen(settings); });
        }
    };
    bool any = false;
    for (const ExportPreset& preset : catalog.presets) {
        add(preset.name, !preset.shadowed, tr("Hidden by the built-in preset of the same name."),
            preset.settings);
        any = true;
    }
    for (const UnusableExportPreset& preset : catalog.unusable) {
        add(preset.name, false, QString::fromStdString(preset.reason), {});
        any = true;
    }
    if (!any) {
        menu.addAction(tr("No presets"))->setEnabled(false);
    }
}

void MainWindow::exportShotsImpl(const QStringList& primaries,
                                 const std::optional<ExportSettings>& given) {
    if (primaries.isEmpty()) {
        return;
    }
    try {
        std::vector<std::filesystem::path> sources;
        for (const QString& primary : primaries) {
            sources.emplace_back(primary.toStdU16String());
        }
        // The jobs use the saved state of every shot, the open one included; say so if that
        // leaves something out.
        QString note;
        if (open_) {
            developPanel_->finishPendingEdit();
            const auto& photo = open_->session.photo();
            if (open_->session.hasUnsavedChanges() &&
                std::ranges::any_of(
                    sources, [&](const auto& each) { return isSameFile(each, photo.path()); })) {
                note = tr("exported the saved settings of %1; its unsaved edits are not included")
                           .arg(toQString(photo.path().filename()));
            }
        }

        QSettings store;
        const ExportSettings initial = restoreExportSettings(store);
        // The custom size starts at the stored box; there is no one frame to start it at.
        const ImageSize frame = initial.width > 0 && initial.height > 0
                                    ? ImageSize{initial.width, initial.height}
                                    : ImageSize{3840, 2160};
        std::optional<ExportSettings> chosen = given;
        if (given) {
            // A preset's settings: asked for nothing, and the last used ones stay.
        } else if (exportPrompts_.settings) {
            chosen = exportPrompts_.settings(initial, frame);
        } else {
            ExportDialog dialog(initial, frame, exportPresetStore(), rememberedExportPreset(store),
                                this);
            DebugDiagnostics log(debugLog_.diagnostics);
            dialog.setDiagnostics(&log);
            if (dialog.exec() == QDialog::Accepted) {
                chosen = dialog.settings();
                rememberExportPreset(dialog.chosenPreset(), store);
            }
        }
        if (!chosen) {
            return;
        }
        const ExportSettings settings = *chosen;
        if (!given) {
            saveExportSettings(settings, store);
        }

        const QString lastKey = QStringLiteral("export/lastFolder");
        std::filesystem::path start(store.value(lastKey).toString().toStdU16String());
        std::error_code ignored;
        if (start.empty() || !std::filesystem::is_directory(start, ignored)) {
            start = sources.front().parent_path();
        }
        std::filesystem::path folder;
        if (exportPrompts_.folder) {
            folder = exportPrompts_.folder(start);
        } else {
            folder = std::filesystem::path(
                QFileDialog::getExistingDirectory(this, tr("Export To"), toQString(start))
                    .toStdU16String());
        }
        if (folder.empty()) {
            return;
        }
        store.setValue(lastKey, toQString(folder));

        std::vector<ExportItem> items;
        for (const auto& source : sources) {
            ExportItem item;
            item.input = source;
            item.companions = filmStrip_->companionsOf(source);
            items.push_back(std::move(item));
        }
        const std::vector<PreflightEntry> entries =
            preflightExports(items, ExportNaming{.folder = folder,
                                                 .format = settings.format,
                                                 .duplicates = DuplicateNames::Number});
        std::vector<std::filesystem::path> targets;
        for (const auto& entry : entries) {
            targets.push_back(entry.destination);
        }
        ExportTally tally;
        std::vector<std::size_t> wanted;
        std::size_t existing = 0;
        for (const auto& entry : entries) {
            // A photograph, or a file beside it, is never a destination; this also catches links
            // and letter case. The batch numbers repeats, so a Duplicate is a bug: skip it too.
            if (entry.state == PreflightState::IsInput ||
                entry.state == PreflightState::Duplicate) {
                const bool duplicate = entry.state == PreflightState::Duplicate;
                ++tally.skipped;
                tally.details
                    << (duplicate
                            ? tr("%1 skipped: another photograph of the batch has the same name")
                            : tr("%1 skipped: the export would overwrite a photograph"))
                           .arg(toQString(entry.destination));
                continue;
            }
            if (entry.state == PreflightState::Exists) {
                ++existing;
            }
            wanted.push_back(entry.index);
        }
        bool skipExisting = false;
        if (existing > 0) {
            ExistingChoice choice = ExistingChoice::Cancel;
            if (exportPrompts_.existing) {
                choice = exportPrompts_.existing(existing);
            } else {
                QMessageBox box(
                    QMessageBox::Question, tr("Export Images"),
                    tr("%n file(s) already exist.", nullptr, static_cast<int>(existing)),
                    QMessageBox::NoButton, this);
                QPushButton* replace = box.addButton(tr("Replace all"), QMessageBox::AcceptRole);
                QPushButton* skip = box.addButton(tr("Skip existing"), QMessageBox::AcceptRole);
                box.addButton(QMessageBox::Cancel);
                box.setDefaultButton(skip);
                box.exec();
                if (box.clickedButton() == replace) {
                    choice = ExistingChoice::ReplaceAll;
                } else if (box.clickedButton() == skip) {
                    choice = ExistingChoice::SkipExisting;
                }
            }
            if (choice == ExistingChoice::Cancel) {
                return;
            }
            skipExisting = choice == ExistingChoice::SkipExisting;
        }

        tally.note = note;
        // The job opens each shot from its saved settings, on the export thread. Under Skip
        // existing, a file that appears before its turn is skipped as well.
        auto spec = std::make_shared<ExportSpec>(exportSpecOf(settings));
        spec->collisions = skipExisting ? CollisionPolicy::Skip : CollisionPolicy::Overwrite;
        ExportJob job;
        job.spec = std::move(spec);
        std::vector<QString> names;
        for (const std::size_t i : wanted) {
            if (skipExisting && std::filesystem::exists(targets[i], ignored)) {
                ++tally.skipped;
                continue;
            }
            // Named by the preflight: the job writes exactly the files the user was asked about.
            items[i].destination = targets[i];
            job.items.push_back(std::move(items[i]));
            names.push_back(toQString(targets[i].filename()));
        }
        if (job.items.empty()) {
            statusLine_->showMessage(tr("Nothing to export: %n file(s) skipped.", nullptr,
                                        static_cast<int>(tally.skipped)),
                                     8000, tally.details.join(QLatin1Char('\n')));
            return;
        }
        const std::uint64_t id = exportQueue_.enqueue(std::move(job));
        unfinishedExports_.insert(id);
        exportTallies_.emplace(id, std::move(tally));
        for (std::size_t index = 0; index < names.size(); ++index) {
            exportNames_.emplace(std::pair{id, index}, names[index]);
        }
        showExportProgress();
    } catch (const std::exception& error) {
        QMessageBox::warning(this, tr("Cannot Export Photographs"),
                             QString::fromUtf8(error.what()));
    }
}

void MainWindow::showExportProgress() {
    if (exportNames_.empty()) {
        return;
    }
    QString text = tr("Exporting %1…").arg(exportNames_.begin()->second);
    if (exportNames_.size() > 1) {
        text += tr(" (%1 more)").arg(exportNames_.size() - 1);
    }
    statusLine_->showMessage(text);
}

void MainWindow::showExportResult(const ExportResult& result) {
    const std::pair key{result.id, result.index};
    const bool written = result.status == ExportStatus::Written;
    const bool failed = result.status == ExportStatus::Failed;
    // A file of exportShots reports into its job's tally: one summary when the job finishes, no
    // box per file.
    if (const auto tallyIt = exportTallies_.find(result.id); tallyIt != exportTallies_.end()) {
        ExportTally& tally = tallyIt->second;
        exportNames_.erase(key);
        if (written) {
            ++tally.written;
            for (const auto& notice : result.lensNotices) {
                tally.details << QString::fromStdString(notice);
            }
            for (const auto& warning : result.warnings) {
                tally.details << QString::fromStdString(warning);
            }
        } else if (failed) {
            ++tally.failed;
            tally.details.prepend(tr("%1: %2").arg(toQString(result.path.filename()),
                                                   QString::fromStdString(result.error)));
        } else if (result.status == ExportStatus::Cancelled) {
            ++tally.cancelled;
        } else {
            ++tally.skipped;
        }
        showExportProgress();
        return;
    }
    // A result names its file.
    if (const auto found = exportNames_.find(key); found != exportNames_.end()) {
        const QString name = found->second;
        exportNames_.erase(found);
        if (written) {
            if (!result.lensNotices.empty()) {
                // The export went ahead without the corrections that could not be applied.
                QStringList details;
                for (const auto& notice : result.lensNotices) {
                    details << QString::fromStdString(notice);
                }
                statusLine_->showMessage(
                    tr("Exported %1 without lens corrections: %2").arg(name, details.first()),
                    10000, details.join(QLatin1Char('\n')));
            } else if (result.warnings.empty()) {
                statusLine_->showMessage(tr("Exported %1").arg(name), 5000);
            } else {
                QStringList details;
                for (const auto& warning : result.warnings) {
                    details << QString::fromStdString(warning);
                }
                statusLine_->showMessage(tr("Exported %1 without some metadata").arg(name), 8000,
                                         details.join(QLatin1Char('\n')));
            }
        } else {
            statusLine_->clearMessage();
        }
    }
    if (failed) {
        QMessageBox::warning(
            this, tr("Cannot Export Photograph"),
            tr("%1\n\n%2").arg(toQString(result.path), QString::fromStdString(result.error)));
    }
    showExportProgress();
}

void MainWindow::finishExport(std::uint64_t id) {
    // Files that never reported, such as a photograph listed twice, which is exported once.
    const auto unreported =
        std::erase_if(exportNames_, [id](const auto& entry) { return entry.first.first == id; });
    if (const auto tallyIt = exportTallies_.find(id); tallyIt == exportTallies_.end()) {
        // A single export that ended without a result leaves no "Exporting" line behind; one
        // that reported keeps the line its result showed.
        if (unreported > 0) {
            if (exportNames_.empty()) {
                statusLine_->clearMessage();
            } else {
                showExportProgress();
            }
        }
    } else {
        const ExportTally& tally = tallyIt->second;
        constexpr qsizetype maxDetails = 8;
        // Files skipped at their turn count as skipped, not among the files exported.
        QString text =
            tr("Exported %1 of %2 files").arg(tally.written).arg(tally.written + tally.failed);
        if (tally.failed > 0) {
            text += tr(", %1 failed").arg(tally.failed);
        }
        if (tally.skipped > 0) {
            text += tr(", %1 skipped").arg(tally.skipped);
        }
        if (tally.cancelled > 0) {
            text += tr(", %1 cancelled").arg(tally.cancelled);
        }
        if (!tally.note.isEmpty()) {
            text += tr("; %1").arg(tally.note);
        }
        QStringList shown = tally.details.mid(0, maxDetails);
        if (tally.details.size() > maxDetails) {
            shown << tr("…and %1 more").arg(tally.details.size() - maxDetails);
        }
        statusLine_->showMessage(text, tally.failed > 0 ? 20000 : 8000,
                                 shown.join(QLatin1Char('\n')));
        exportTallies_.erase(tallyIt);
    }
    unfinishedExports_.erase(id);
    if (unfinishedExports_.empty() && externalToolRuns_.empty() && closeWhenIdle_) {
        close();
    }
}

bool MainWindow::saveAdjustments() {
    if (!open_) {
        return true;
    }
    const detail::TimingSpan timing("window.save");
    try {
        leaveCropMode(true);
        developPanel_->finishPendingEdit();
        open_->session.save();
        filmStrip_->noteOwnWrite(open_->session.photo().path());
        // The cache gets the thumbnail of what was saved, rendered by the strip's worker: the
        // preview may show a zoomed part of the frame, or a size the cache does not want.
        filmStrip_->noteSettingsSaved(open_->session.photo().path());
        refreshPanel();
        return true;
    } catch (const std::exception& error) {
        // Nothing changed: the edits are still there, unsaved.
        QMessageBox::warning(
            this, tr("Cannot Save Adjustments"),
            tr("%1\n\n%2")
                .arg(toQString(open_->session.photo().path()), QString::fromUtf8(error.what())));
        return false;
    }
}

bool MainWindow::confirmLeavingPhoto() {
    if (!open_) {
        return true;
    }
    leaveCropMode(true);
    cancelOverlayGestures();
    try {
        developPanel_->finishPendingEdit();
    } catch (const std::exception&) {
        // The edit stays open, and counts as unsaved below.
    }
    if (!open_->session.hasUnsavedChanges()) {
        return true;
    }
    const EditSession& session = open_->session;
    // The adjustments are in the sidecar already; only the snapshot the settings are based on
    // differs.
    const bool baseOnly = session.photo().state() == session.saved().state() &&
                          session.photo().negative() == session.saved().negative();
    QMessageBox box(QMessageBox::Question, tr("Unsaved Changes"),
                    tr("Save changes to %1?").arg(toQString(session.photo().path().filename())),
                    QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, this);
    if (baseOnly) {
        const Snapshot* base =
            session.baseSnapshot() ? session.snapshots().find(*session.baseSnapshot()) : nullptr;
        box.setInformativeText(
            tr("The adjustments are already saved. Only the snapshot the current settings are "
               "based on "
               "has changed (now %1). Save to remember it; Discard to keep the previous one. "
               "Snapshots are kept either way.")
                .arg(base != nullptr
                         ? QStringLiteral("\u201c%1\u201d").arg(QString::fromStdString(base->name))
                         : tr("none")));
    } else {
        QString text = tr("Your adjustments will be lost if you do not save them.");
        if (!session.snapshots().entries.empty()) {
            text += QLatin1Char(' ') + tr("Snapshots are already stored and are kept either way.");
        }
        box.setInformativeText(text);
    }
    box.setDefaultButton(QMessageBox::Save);
    box.setEscapeButton(QMessageBox::Cancel);
    switch (box.exec()) {
    case QMessageBox::Save:
        return saveAdjustments();
    case QMessageBox::Discard:
        open_->session.discardChanges();
        // The window may stay open (a cancelled close), and then shows the saved state.
        refreshPanel();
        return true;
    default:
        return false;
    }
}

void MainWindow::setMarksForCurrent(PhotoMarks marks) {
    if (!open_) {
        return;
    }
    // Marks are no develop edit and not part of what the panel shows, so no refresh.
    open_->session.setMarks(marks);
}

void MainWindow::closeEvent(QCloseEvent* event) {
    closeWhenIdle_ = false;
    // Unsaved changes first: they are the user's work, whereas running exports
    // are asked about only once the window is certain to go.
    if (!confirmLeavingPhoto()) {
        event->ignore();
        return;
    }
    if (unfinishedExports_.empty()) {
        stopMergesThenClose(event);
        return;
    }
    QMessageBox box(QMessageBox::Question, tr("Exports Running"), tr("Exports are still running."),
                    QMessageBox::NoButton, this);
    box.setInformativeText(tr("Wait for them to finish, or cancel the ones that have not started? "
                              "The one in progress finishes either way."));
    QPushButton* wait = box.addButton(tr("Wait"), QMessageBox::AcceptRole);
    QPushButton* cancel = box.addButton(tr("Cancel Exports"), QMessageBox::DestructiveRole);
    box.setDefaultButton(wait);
    box.setEscapeButton(wait);
    box.exec();
    if (box.clickedButton() == cancel) {
        // The queue's oldest job is the one in progress, or about to start: its file in
        // progress finishes and the rest report as cancelled. The other jobs are dropped without
        // a result. Each says it finished, which forgets it.
        (void)exportQueue_.cancelQueued();
        stopMergesThenClose(event);
        return;
    }
    // Only the exports are waited for; merges are always stopped on close.
    cancelExternalTools();
    closeWhenIdle_ = true;
    event->ignore();
}

void MainWindow::stopMergesThenClose(QCloseEvent* event) {
    if (externalToolRuns_.empty()) {
        QMainWindow::closeEvent(event);
        return;
    }
    // The window stays, saying "stopping", until the runs have ended: the queue's destructor
    // would wait for the tools as well, but without a word.
    cancelExternalTools();
    closeWhenIdle_ = true;
    event->ignore();
}

void MainWindow::requestRender() {
    // Nothing to render until the pixels land; decodeLanded asks then.
    if (!hasPixels()) {
        return;
    }
    // Any pending resize or interaction is covered by this request.
    resizeTimer_.stop();
    interactionTimer_.stop();
    noiseReductionTimer_.stop();
    const LensView& lens = lensView();
    if (lens.status.loading && shownPhoto().negative().lens.any()) {
        // The photograph asks for corrections the database has to resolve; a picture without them
        // would be a wrong one. lensDatabaseLoaded asks again.
        return;
    }
    const DevelopState& state = shownPhoto().state();
    const qreal ratio = photoView_->devicePixelRatioF();
    if (photoView_->isCropMode()) {
        // The photograph turned and flipped, neither straightened nor cropped:
        // the overlay straightens it on screen (ADR 040). The effects follow the
        // crop (ADR 037), so they wait for it. One geometry for the whole
        // session, so the renderer's checkpoints serve every crop edit, and an
        // edit that changes nothing here asks for nothing.
        DevelopState uncropped = uncroppedState(state);
        const QSize size = photoView_->cropOverlay().renderSize().expandedTo({1, 1});
        if (lastCropRender_ && lastCropRender_->first == uncropped &&
            lastCropRender_->second == size) {
            return;
        }
        lastCropRender_.emplace(uncropped, size);
        renderIndicator_->begin();
        latestRequest_ = previewRenderer_.request(uncropped, lens.correction,
                                                  PreviewView::wholeFrame(size, ratio));
        cropRequests_.emplace_back(latestRequest_, std::move(uncropped));
        return;
    }
    // A stroke under way renders one request after another rather than cancelling each; the
    // strip follows once, with the commit's request (ADR 044).
    const bool stroking = photoView_->maskOverlay().stroking();
    PreviewView view{.region = std::nullopt,
                     .outputSize = photoView_->devicePixels(),
                     .devicePixelRatio = ratio,
                     // No thumbnail of a preview: the strip shows the working settings.
                     .thumbnailEdge = (stroking && !committingStroke_) || previewing()
                                          ? 0
                                          : ThumbnailCache::maxEdge,
                     .reduced = false};
    try {
        // The crop may have changed the frame; the view keeps its zoom and centre.
        const ImageSize cropped =
            croppedSize(open_->decoded->size(), open_->decoded->orientation(), state);
        photoView_->setFrameSize(
            QSize(static_cast<int>(cropped.width), static_cast<int>(cropped.height)));
        const ViewTransform transform = photoView_->transform();
        const QRect visible = transform.visiblePixels();
        // A quarter-view margin on each side covers short pans immediately.
        const int marginX = (visible.width() + 3) / 4;
        const int marginY = (visible.height() + 3) / 4;
        const QRect region = visible.adjusted(-marginX, -marginY, marginX, marginY)
                                 .intersected(QRect(QPoint(0, 0), transform.frame().toSize()));
        view.region = region;
        view.outputSize =
            (QSizeF(region.size()) * std::min(transform.zoom(), 1.0)).toSize().expandedTo({1, 1});
    } catch (const std::exception&) {
        // Left to the renderer, which reports what is wrong with the state.
    }
    // The renderer picks a coarser level while painting, drawn into the same region; the
    // commit brings the full one (ADR 044).
    view.reduced = stroking && !committingStroke_;
    renderIndicator_->begin();
    latestRequest_ = previewRenderer_.request(state, lens.correction, std::move(view),
                                              stroking ? Supersede::Queue : Supersede::Cancel);
}

bool MainWindow::histogramWanted() const {
    return open_ && histogramSection_ != nullptr && histogramSection_->isOpen() &&
           developDock_->isVisible();
}

QImage MainWindow::measuredPicture(std::vector<RowSpan>& spans) const {
    spans.clear();
    if (photoView_->isCropMode()) {
        // The mode's render, uncropped and unstraightened: the crop being drawn is what counts.
        // Until the first render lands the histogram keeps its last count.
        const CropOverlay& crop = photoView_->cropOverlay();
        if (!crop.isActive() || !crop.hasRender()) {
            return {};
        }
        spans = cropSpans(crop.image().size(), crop.cropQuadInImage());
        return crop.image();
    }
    return photoView_->wholeFrameImage();
}

void MainWindow::submitMeasured() {
    if (!histogramWanted()) {
        return;
    }
    std::vector<RowSpan> spans;
    QImage picture = measuredPicture(spans);
    if (picture.isNull()) {
        return;
    }
    if (lastMeasured_ && lastMeasured_->first == picture.cacheKey() &&
        lastMeasured_->second == spans) {
        return;
    }
    lastMeasured_.emplace(picture.cacheKey(), spans);
    ++histogramSubmitCount_;
    // The display images are converted to sRGB on the render worker (DisplayImage.h).
    histogramCounter_.submit(std::move(picture), std::move(spans), NamedEncoding::Srgb);
}

void MainWindow::resetHistogram() {
    histogramCounter_.clear();
    lastMeasured_.reset();
    histogramPanel_->clear();
}

void MainWindow::showHistogram(const HistogramCount& count) {
    if (count.generation != histogramCounter_.generation() ||
        count.serial < histogramShownSerial_) {
        return;
    }
    histogramShownSerial_ = count.serial;
    histogramPanel_->showHistogram(count.histogram);
}

void MainWindow::histogramGateChanged() {
    if (histogramWanted()) {
        submitMeasured();
        return;
    }
    // Nothing counts while the panel is out of sight; it is emptied, and recounted on return.
    histogramCounter_.clear();
    lastMeasured_.reset();
    histogramPanel_->clear();
}

void MainWindow::showResult(const PreviewResult& result) {
    const detail::TimingSpan timing("window.result", result.request);
    // The newest request's render, delivered or failed, ends the busy period; a recount of
    // the histogram or a refreshed fallback follows a render, and is not one. Before the
    // filter below, so that a render no longer wanted (a photograph was opened, the crop
    // mode left) still ends it when no request follows.
    // While a decode is awaited the busy period is the decode's.
    // A coarser stand-in does not end it: the render of the request's own level follows.
    if (decodeRequest_ == 0 && redecodeRequest_ == 0 && result.request >= latestRequest_ &&
        !result.provisional && (result.image || !result.error.empty())) {
        renderIndicator_->finish(result.image.has_value() && result.request >= firstRequest_);
    }
    if (result.request < firstRequest_) {
        return;
    }
    if (photoView_->isCropMode() && result.provisional) {
        return; // The crop overlay takes the render of the request's own level.
    }
    if (photoView_->isCropMode() && result.request >= cropFirstRequest_) {
        // The state the render shows, and the requests older than it, which will not be shown.
        std::optional<DevelopState> renderedFor;
        while (!cropRequests_.empty() && cropRequests_.front().first <= result.request) {
            if (cropRequests_.front().first == result.request) {
                renderedFor = cropRequests_.front().second;
            }
            cropRequests_.pop_front();
        }
        if (result.image && result.request > latestShown_ && renderedFor) {
            latestShown_ = result.request;
            latestShownProvisional_ = false;
            // Turned and flipped to the geometry now, should a turn have happened since.
            photoView_->cropOverlay().setImage(*result.image, renderedFor->settings.geometry);
            submitMeasured();
            if (result.request > open_->cropImageFloor) {
                open_->lastCropImage.emplace(*renderedFor, *result.image);
            }
            renderProgress_->setOpened(); // A render shown in the crop mode counts too.
            showDevice(result);
            return;
        }
        if (result.image || result.background || result.curveHistogram) {
            return; // Of the uncropped frame: no thumbnail, background or histogram of the photo.
        }
    }
    // A recounted curve histogram comes once requests pause, for the newest
    // state rendered, and on a result of its own.
    if (result.curveHistogram) {
        developPanel_->showCurveHistogram(*result.curveHistogram);
        return;
    }
    // A refreshed fallback follows the render it belongs to, so it is never
    // older than what is shown.
    if (!result.image && result.background) {
        photoView_->setBackground(*result.background);
        submitMeasured();
        return;
    }
    // The render of a request's own level follows its stand-in, and is shown after it.
    if (result.request < latestShown_ ||
        (result.request == latestShown_ && !(latestShownProvisional_ && !result.provisional))) {
        return;
    }
    if (result.image) {
        latestShown_ = result.request;
        latestShownProvisional_ = result.provisional;
        renderProgress_->setOpened(); // Ends the opening and any failure.
        photoView_->setImage(*result.image, result.region, result.background.value_or(QImage{}));
        submitMeasured();
        showDevice(result);
        if (!result.provisional) {
            followWithThumbnail(result);
        }
        return;
    }
    // A newer request is on its way and may well succeed: say nothing yet.
    if (result.request != latestRequest_) {
        return;
    }
    latestShown_ = result.request;
    latestShownProvisional_ = false;
    // The message box runs a nested event loop, in which further results can
    // arrive: one box at a time.
    if (reportingFailure_) {
        return;
    }
    reportingFailure_ = true;
    renderProgress_->setFailed(QString::fromStdString(result.error));
    QMessageBox::warning(this, tr("Cannot Render Photograph"),
                         QString::fromStdString(result.error));
    reportingFailure_ = false;
}

void MainWindow::followWithThumbnail(const PreviewResult& result) {
    if (!open_ || previewing()) {
        return;
    }
    // Reduced on the worker (ADR 043), and only for a render of the whole frame: a zoomed
    // view shows a part of it, which is no thumbnail of the photograph.
    if (!result.thumbnail) {
        return;
    }
    // The strip's cell is the photograph's primary; a companion has a sidecar, and a thumbnail,
    // of its own that the strip does not show.
    const std::filesystem::path path = open_->session.photo().path();
    if (filmStrip_->shotContaining(path) != path) {
        return;
    }
    filmStrip_->setLiveThumbnail(path, *result.thumbnail);
}

void MainWindow::showPhoto(OpenDocument document, bool sidecarUnreadable) {
    const detail::TimingSpan timing("window.showPhoto");
    if (photoView_->isCropMode()) {
        // Only when nothing asked first; the edit belongs to the session being replaced.
        closeCropOverlay();
    }
    // The mode and the selection belong to the photograph being left; a gesture under way
    // leaves no step.
    leaveMaskMode();
    leaveSpotMode();
    maskSelection_.reset();
    spotSelection_.reset();
    developPanel_->setSelectedSpot(std::nullopt);
    setPicking(false);
    // The shot just left shows its saved settings again, not the edits that were abandoned.
    filmStrip_->releaseLiveThumbnail();
    const std::filesystem::path path = document.photo.path();
    const DecodeOptions decodeOptions = decodeOptionsFor(document.photo, false);
    open_.emplace(OpenPhoto{EditSession(std::move(document), lensDatabase_), nullptr, decodeOptions,
                            std::nullopt, std::nullopt});
    open_->serial = ++sessionSerial_;
    open_->sidecarUnreadable = sidecarUnreadable;
    // Another photograph's pictures must not carry over to snapshots of the same numbers.
    snapshotModel_->clear();
    shownSnapshots_.reset();
    redecodeRequest_ = 0;
    failedOptions_.reset();
    renderProgress_->setPhotoOpen(true);
    renderProgress_->setOpening(toQString(path.filename()));
    // The previous photograph's pixels go, and with them whatever the renderer was doing.
    previewRenderer_.setSource(nullptr);
    // Results of the previous photograph are still on their way, or in progress.
    firstRequest_ = latestRequest_ + 1;
    // The previous photograph's histogram is no histogram of this one.
    developPanel_->clearCurveHistogram();
    resetHistogram();
    cameraPreviewRequest_ = 0;
    showStandIn();
    // Cancels the decode of a photograph opened before this one (ADR 042).
    decodeRequest_ = photoLoader_.decode(path, decodeOptions);
    renderIndicator_->begin();
    // A render of the previous photograph may still hold the bar: its step is not this one's.
    renderIndicator_->report(0.0, ProgressStep::Decode);
    updateEditingActions();
    refreshPanel(); // The sidecar's state at once; the render waits for the pixels.
    // The worker serves the snapshots behind the visible shots' developed thumbnails.
    beginSnapshotThumbnails();
    // The strip's folder, not the photograph's: with subfolders it may lie below it.
    if (!filmStrip_->folder().empty()) {
        rememberFolder(filmStrip_->folder());
    }
    QSettings().setValue("lastFile", QFileInfo(toQString(path)).absoluteFilePath());
}

void MainWindow::noteCropSnap(SourceShape shape, const QString& preface) {
    if (!open_ || open_->cropSnapNoticed || shape.size.empty()) {
        return;
    }
    const Photo& photo = open_->session.photo();
    const GeometrySettings& geometry = photo.state().settings.geometry;
    std::optional<CropSnap> snap;
    try {
        snap = cropSnapFor(shape, geometry);
    } catch (const std::exception&) {
        return; // Geometry the renderer will report on.
    }
    if (!snap) {
        return;
    }
    open_->cropSnapNoticed = true;
    DebugDiagnostics log(debugLog_.diagnostics);
    log.record({.notice = Notice::CropSnapped,
                .severity = Severity::Warning,
                .subject = photo.path(),
                .values = {snap->stored, snap->locked}});
    const QString aspect =
        std::holds_alternative<OriginalCropAspect>(geometry.crop.aspect)
            ? tr("original aspect")
            : tr("%1 aspect").arg(QString::fromStdString(aspectName(snap->locked)));
    const QString warning =
        tr("Crop narrowed to its %1; it no longer matched this photo's frame.").arg(aspect);
    statusLine_->showMessage(preface.isEmpty() ? warning : preface + QLatin1Char(' ') + warning,
                             10000);
}

void MainWindow::showStandIn() {
    const Photo& photo = open_->session.photo();
    QSize frame;
    try {
        const ImageSize cropped =
            croppedSize(photo.metadata().size, photo.metadata().orientation, photo.state());
        frame = QSize(static_cast<int>(cropped.width), static_cast<int>(cropped.height));
    } catch (const std::exception&) {
        // A state the renderer will report on; no frame to fit until then.
    }
    QImage standIn;
    if (filmStrip_->shotContaining(photo.path()) == photo.path()) {
        standIn = filmStrip_->thumbnail(photo.path());
    }
    // A thumbnail of another shape is of another frame: a camera preview of a turned or
    // cropped photograph. Within the rounding of a small thumbnail it is this frame.
    constexpr double tolerance = 0.03;
    if (!standIn.isNull() && !frame.isEmpty()) {
        const double frameAspect = static_cast<double>(frame.width()) / frame.height();
        const double standInAspect = static_cast<double>(standIn.width()) / standIn.height();
        if (std::abs(standInAspect / frameAspect - 1.0) > tolerance) {
            standIn = {};
        }
    }
    photoView_->setFrameSize(frame);
    photoView_->resetView();
    photoView_->setStandIn(standIn);
}

void MainWindow::decodeLanded(const DecodedPhoto& result) {
    if (result.request != 0 && result.request == redecodeRequest_) {
        redecodeRequest_ = 0;
        if (!open_ || !open_->decoded) {
            return;
        }
        statusLine_->clearMessage();
        if (!result.decoded) {
            // The old pixels stay, and so does the step: undo takes it back.
            failedOptions_ = redecodeOptions_;
            renderIndicator_->finish(false);
            statusLine_->showMessage(
                tr("Cannot decode with %1: %2 The photograph is still shown as decoded with %3.")
                    .arg(demosaicDisplayName(redecodeOptions_.demosaic),
                         QString::fromStdString(result.error),
                         demosaicDisplayName(open_->decodedOptions.demosaic)),
                15000);
            return;
        }
        const detail::TimingSpan timing("window.redecodeLanded");
        open_->decoded = result.decoded;
        open_->decodedOptions = result.options;
        // Made from the old pixels.
        open_->lastCropImage.reset();
        open_->cropImageFloor = latestRequest_; // A queued render of the old pixels may still land.
        previewRenderer_.setSource(result.decoded);
        refreshPanel(); // Requests the render, and checks the negative once more.
        return;
    }
    if (result.request != decodeRequest_) {
        return; // Of a photograph left since.
    }
    decodeRequest_ = 0;
    if (!open_) {
        return;
    }
    if (!result.decoded) {
        renderIndicator_->finish(false);
        const std::filesystem::path path = open_->session.photo().path();
        closePhoto();
        QMessageBox::warning(
            this, tr("Cannot Open Photograph"),
            tr("%1\n\n%2").arg(toQString(path), QString::fromStdString(result.error)));
        return;
    }
    const detail::TimingSpan timing("window.decodeLanded");
    open_->decoded = result.decoded;
    open_->decodedOptions = result.options;
    previewRenderer_.setSource(result.decoded);
    noteCropSnap(shapeOf(*result.decoded));
    updateEditingActions();
    refreshPanel(); // Requests the first render, and re-decodes if the negative changed since.
}

void MainWindow::chooseNegative(const NegativeSettings& negative) {
    if (!editable() || photoView_->isCropMode()) {
        refreshPanel();
        return;
    }
    guarded([this, &negative] {
        developPanel_->finishPendingEdit();
        abandonOverlayDrags();
        // A correction turned on records the lens it was matched to in the same step; the session
        // does that.
        open_->session.setNegative(negative);
        refreshPanel();
    });
}

void MainWindow::lensDatabaseLoaded(const LensDatabase* database) {
    lensDatabase_ = database;
    if (!open_) {
        return;
    }
    // A photograph opened before the database loaded records at its next lens step.
    open_->session.setLensDatabase(database);
    if (!hasPixels() || !shownPhoto().negative().lens.any()) {
        // Nothing shown depends on it but the lens rows (and a decode still to come asks for its
        // own render).
        showPanel();
        return;
    }
    // The renders held back for it, and the crop mode's, were made without it.
    lastCropRender_.reset();
    refreshPanel();
}

const LensView& MainWindow::lensView() {
    OpenPhoto& open = *open_;
    const Photo& photo = shownPhoto();
    // The profile is resolved at 0 or 100, whatever the amount in between, so that a drag of the
    // amount scales the held profile and never asks lensfun again.
    const float amount = photo.negative().lens.vignettingAmount;
    LensSettings key = photo.negative().lens;
    key.vignettingAmount = amount > 0.0F ? profileVignettingAmount : minimumVignettingAmount;
    const bool cached =
        open.lensKey && open.lensKey->first == key && open.lensKey->second == lensDatabase_;
    if (cached && open.lensAmount == amount) {
        return open.lensView;
    }
    const detail::TimingSpan timing("window.lens");
    // Lets a test tell a drag that only rescales the held profile from a resolution by lensfun.
    timing.note(cached ? "scaled" : "resolved");
    LensView resolved;
    if (cached) {
        resolved = open.lensView;
    } else {
        try {
            NegativeSettings negative = photo.negative();
            negative.lens = key;
            resolved = resolveLensView(photo.with(std::move(negative)), lensDatabase_);
        } catch (const std::exception& error) {
            resolved.status.applicable = true;
            resolved.status.text = tr("No profile: %1").arg(QString::fromUtf8(error.what()));
        }
        resolved.profile = resolved.correction;
    }
    resolved.correction = withVignettingAmount(resolved.profile, amount);
    if (!(resolved.correction == open.lensView.correction)) {
        // What the crop mode drew, and renders on their way, were made with the other correction.
        open.lastCropImage.reset();
        open.cropImageFloor = latestRequest_;
        lastCropRender_.reset();
    }
    open.lensView = std::move(resolved);
    open.lensKey.emplace(key, lensDatabase_);
    open.lensAmount = amount;
    return open.lensView;
}

void MainWindow::chooseLens() {
    if (!editable() || photoView_->isCropMode() || lensDatabase_ == nullptr ||
        !lensDatabase_->loaded()) {
        return;
    }
    guarded([this] {
        developPanel_->finishPendingEdit();
        const Photo& photo = open_->session.photo();
        const LensFacts& facts = photo.metadata().lens;
        LensPickerDialog dialog(*lensDatabase_,
                                lensDatabase_->mountOf(facts.cameraMaker, facts.cameraModel),
                                lensView().status.candidates, this);
        if (dialog.exec() != QDialog::Accepted) {
            return;
        }
        const std::optional<LensIdentity> chosen = dialog.chosen();
        if (!chosen) {
            return;
        }
        const std::optional<Photo> recorded = withChosenLens(photo, *chosen, *lensDatabase_);
        if (!recorded) {
            statusLine_->showMessage(tr("The lens database does not list that lens."), 6000);
            return;
        }
        chooseNegative(recorded->negative());
    });
}

void MainWindow::resetLens() {
    if (!editable() || photoView_->isCropMode()) {
        return;
    }
    guarded([this] {
        developPanel_->finishPendingEdit();
        // Clearing the record lets the session match again if a correction is on.
        NegativeSettings negative = open_->session.photo().negative();
        negative.lens.lens.reset();
        chooseNegative(negative);
    });
}

void MainWindow::syncDecode() {
    // Until the first pixels land, decodeLanded() compares the negative itself.
    if (!open_ || !open_->decoded) {
        return;
    }
    const Photo& photo = shownPhoto();
    const DecodeOptions wanted = decodeOptionsFor(photo, false);
    if (wanted == open_->decodedOptions) {
        // Back on the shown pixels: a failure of another choice is not this one's.
        failedOptions_.reset();
        if (redecodeRequest_ != 0) {
            // Back to the shown pixels' negative: nothing left to wait for.
            photoLoader_.cancelDecode();
            redecodeRequest_ = 0;
            statusLine_->clearMessage();
            renderIndicator_->finish(true);
        }
        return;
    }
    if ((redecodeRequest_ != 0 && wanted == redecodeOptions_) || wanted == failedOptions_) {
        return;
    }
    failedOptions_.reset();
    redecodeOptions_ = wanted;
    // Cancels the one in flight, if any: the newest choice wins (ADR 042).
    redecodeRequest_ = photoLoader_.decode(photo.path(), wanted);
    statusLine_->showMessage(tr("Decoding with %1…").arg(demosaicDisplayName(wanted.demosaic)));
    renderIndicator_->begin();
    renderIndicator_->report(0.0, ProgressStep::Decode);
}

void MainWindow::closePhoto() {
    if (photoView_->isCropMode()) {
        closeCropOverlay();
    }
    leaveMaskMode();
    leaveSpotMode();
    maskSelection_.reset();
    spotSelection_.reset();
    developPanel_->setSelectedMask(std::nullopt);
    developPanel_->setSelectedSpot(std::nullopt);
    setPicking(false);
    filmStrip_->releaseLiveThumbnail();
    filmStrip_->clearActive();
    // The snapshot thumbnails still queued are of the photograph being left.
    filmStrip_->beginSnapshots();
    open_.reset();
    shownSnapshots_.reset();
    renderProgress_->setPhotoOpen(false);
    photoLoader_.cancelDecode();
    decodeRequest_ = 0;
    redecodeRequest_ = 0;
    failedOptions_.reset();
    cameraPreviewRequest_ = 0;
    previewRenderer_.setSource(nullptr);
    firstRequest_ = latestRequest_ + 1;
    developPanel_->clearCurveHistogram();
    photoView_->setFrameSize({});
    photoView_->resetView();
    resetHistogram();
    updateEditingActions();
    updateHistoryActions();
    saveAction_->setEnabled(false);
    updateTitle();
    QSettings().remove("lastFile");
}

void MainWindow::updateEditingActions() {
    const bool ready = editable();
    developDock_->setEnabled(ready);
    // An export writes the working settings, not the one on screen during a preview.
    exportAction_->setEnabled(hasPixels() && !previewing());
    exportPresetMenu_->menuAction()->setEnabled(hasPixels() && !previewing());
    cropAction_->setEnabled(ready);
    maskAction_->setEnabled(ready);
    spotAction_->setEnabled(ready);
    copyAction_->setEnabled(ready);
    updatePasteAction();
    for (QAction* action : geometryActions_) {
        action->setEnabled(ready);
    }
    updateZoomControls();
    updateSnapshotPanel();
}

namespace {

/// @brief Names the programs a tool needs that were not found.
QStringList missingProgramsOf(const std::vector<ProgramLocation>& programs) {
    QStringList missing;
    for (const ProgramLocation& program : programs) {
        if (!program.found()) {
            missing << QString::fromStdString(program.program);
        }
    }
    return missing;
}

/// @brief Says why a frame cannot go to a tool, as a phrase.
QString reasonOf(FrameProblemReason reason) {
    switch (reason) {
    case FrameProblemReason::SidecarUnreadable:
        return QObject::tr("its settings file cannot be read, so its edits would be lost");
    case FrameProblemReason::NotRaw:
        return QObject::tr("it is not a RAW, so it has no camera space");
    case FrameProblemReason::DifferentCamera:
        return QObject::tr("its camera colour differs from the reference's");
    case FrameProblemReason::MissingCapture:
        return QObject::tr("it lacks a capture setting that the other shots record");
    case FrameProblemReason::ExposureSpread:
        return QObject::tr("it is too far in brightness from the darkest shot");
    case FrameProblemReason::SizeMismatch:
        return QObject::tr("its size differs from the reference's");
    }
    return {};
}

/// @brief Gives the token of the reason a frame cannot go, as the CLI logs it.
std::string_view tokenOf(FrameProblemReason reason) {
    switch (reason) {
    case FrameProblemReason::SidecarUnreadable:
        return "sidecar-unreadable";
    case FrameProblemReason::NotRaw:
        return "not-raw";
    case FrameProblemReason::DifferentCamera:
        return "different-camera";
    case FrameProblemReason::MissingCapture:
        return "missing-capture";
    case FrameProblemReason::ExposureSpread:
        return "exposure-spread";
    case FrameProblemReason::SizeMismatch:
        return "size-mismatch";
    }
    return "unknown";
}

/// @brief Escapes the ampersands of a name that goes into an action's text.
QString menuTextOf(const std::string& name) {
    QString text = QString::fromStdString(name);
    text.replace(QLatin1Char('&'), QStringLiteral("&&"));
    return text.isEmpty() ? QObject::tr("(unnamed)") : text;
}

} // namespace

void MainWindow::fillMergeMenu(QMenu& menu, const QStringList& primaries) {
    menu.clear();
    menu.setToolTipsVisible(true);
    auto catalog = std::make_shared<ExternalToolCatalog>();
    std::optional<ExternalToolStore> store;
    try {
        store.emplace(ExternalToolStore::standard());
        DebugDiagnostics log(debugLog_.diagnostics);
        *catalog = store->read(log);
    } catch (const std::exception& error) {
        catalog->tools = builtInExternalTools();
        statusLine_->showMessage(
            tr("Cannot read the tools file: %1").arg(QString::fromUtf8(error.what())), 8000);
    }
    for (std::size_t index = 0; index < catalog->tools.size(); ++index) {
        const ExternalTool& tool = catalog->tools[index];
        QAction* action = menu.addAction(menuTextOf(tool.name));
        const QStringList missing = missingProgramsOf(findPrograms(tool, catalog->searchPaths));
        const auto needed = static_cast<qsizetype>(minimumFrames(tool.kind));
        if (tool.shadowed) {
            action->setEnabled(false);
            action->setToolTip(tr("Hidden by the built-in tool of the same name."));
        } else if (!missing.isEmpty()) {
            action->setEnabled(false);
            action->setToolTip(tr("Needs %1, which cannot be found.").arg(missing.join(", ")));
        } else if (primaries.size() < needed) {
            action->setEnabled(false);
            action->setToolTip(
                tr("Needs at least %n shot(s) selected.", nullptr, static_cast<int>(needed)));
        } else {
            connect(action, &QAction::triggered, this, [this, catalog, index, primaries] {
                runExternalTool(catalog->tools[index], primaries, catalog->searchPaths,
                                catalog->workRoot.value_or(std::filesystem::path{}));
            });
        }
    }
    for (const UnusableExternalTool& tool : catalog->unusable) {
        QAction* action = menu.addAction(menuTextOf(tool.name));
        action->setEnabled(false);
        action->setToolTip(QString::fromStdString(tool.reason));
    }
    if (catalog->state == ExportPresetFileState::Unreadable) {
        QAction* action = menu.addAction(tr("The tools file cannot be read"));
        action->setEnabled(false);
        action->setToolTip(QString::fromStdString(catalog->problem));
    }
    menu.addSeparator();
    QAction* manage = menu.addAction(tr("Manage Tools…"));
    manage->setObjectName(QStringLiteral("manageToolsAction"));
    connect(manage, &QAction::triggered, this, [this] {
        try {
            auto* dialog = new ExternalToolsDialog(ExternalToolStore::standard(), this);
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            dialog->open();
        } catch (const std::exception& error) {
            statusLine_->showMessage(QString::fromUtf8(error.what()), 8000);
        }
    });
    QAction* edit = menu.addAction(tr("Edit Tools File…"));
    edit->setObjectName(QStringLiteral("editToolsFileAction"));
    connect(edit, &QAction::triggered, this, [this] {
        try {
            const std::filesystem::path file = ExternalToolStore::standard().file();
            std::error_code ignored;
            if (std::filesystem::exists(file, ignored)) {
                QDesktopServices::openUrl(QUrl::fromLocalFile(toQString(file)));
            } else {
                statusLine_->showMessage(tr("There is no tools file yet: %1").arg(toQString(file)),
                                         8000);
            }
        } catch (const std::exception& error) {
            statusLine_->showMessage(QString::fromUtf8(error.what()), 8000);
        }
    });
}

void MainWindow::runExternalTool(const ExternalTool& tool, const QStringList& primaries,
                                 const std::vector<std::filesystem::path>& searchPaths,
                                 const std::filesystem::path& workRoot) {
    if (closeWhenIdle_) {
        statusLine_->showMessage(tr("The window is closing."), 8000);
        return;
    }
    if (primaries.size() < static_cast<qsizetype>(minimumFrames(tool.kind))) {
        statusLine_->showMessage(
            tr("%1 needs at least %n shot(s).", nullptr, minimumFrames(tool.kind))
                .arg(QString::fromStdString(tool.name)),
            8000);
        return;
    }
    try {
        ExternalToolJob job;
        job.tool = tool;
        job.programs = findPrograms(tool, searchPaths);
        if (const QStringList missing = missingProgramsOf(job.programs); !missing.isEmpty()) {
            QMessageBox::warning(this, tr("Cannot Merge"),
                                 tr("%1 needs %2, which cannot be found.")
                                     .arg(QString::fromStdString(tool.name), missing.join(", ")));
            return;
        }
        job.workRoot = workRoot;
        for (const QString& primary : primaries) {
            job.frames.emplace_back(primary.toStdU16String());
        }
        // The end of a pending edit may change what the shot is rendered with.
        std::optional<std::size_t> open;
        if (open_) {
            developPanel_->finishPendingEdit();
            const Photo& photo = open_->session.photo();
            for (std::size_t i = 0; i < job.frames.size(); ++i) {
                if (isSameFile(job.frames[i], photo.path())) {
                    open = i;
                    break;
                }
            }
            if (open) {
                // Its edits as they are now, saved or not; the modes that apply settings use them.
                job.document = OpenDocument{.photo = photo,
                                            .snapshots = {},
                                            .savedBase = std::nullopt,
                                            .unreadableSnapshots = 0};
            }
        }
        job.reference = open.value_or(0);

        QStringList names;
        for (const std::filesystem::path& frame : job.frames) {
            names << toQString(frame.filename());
        }
        if (tool.modes.size() > 1) {
            std::optional<ExternalToolChoice> choice;
            if (externalToolPrompts_.choose) {
                choice = externalToolPrompts_.choose(tool, names, job.reference);
            } else {
                ExternalToolRunDialog dialog(tool, names, job.reference, this);
                if (dialog.exec() == QDialog::Accepted) {
                    choice = ExternalToolChoice{dialog.mode(), dialog.reference()};
                }
            }
            if (!choice) {
                return;
            }
            job.mode = choice->mode;
            job.reference = choice->reference;
        }

        std::vector<std::filesystem::path> paths = job.frames;
        const std::uint64_t id = externalToolQueue_.enqueue(std::move(job));
        const auto count = static_cast<int>(primaries.size());
        const QString name = QString::fromStdString(tool.name);
        externalToolRuns_.emplace(
            id,
            ToolRunStatus{.text = count == 1 ? tr("Merging 1 shot with %1").arg(name)
                                             : tr("Merging %1 shots with %2").arg(count).arg(name),
                          .step = {},
                          .frames = names,
                          .paths = std::move(paths),
                          .cancelling = false});
        showExternalToolStatus();
    } catch (const std::exception& error) {
        QMessageBox::warning(this, tr("Cannot Merge"), QString::fromUtf8(error.what()));
    }
}

void MainWindow::showExternalToolStatus() {
    QToolButton* cancel = statusLine_->cancelButton();
    if (externalToolRuns_.empty()) {
        cancel->hide();
        return;
    }
    const ToolRunStatus& first = externalToolRuns_.begin()->second;
    QString text = first.text;
    if (first.cancelling) {
        text += tr(": stopping…");
    } else if (!first.step.isEmpty()) {
        text += QStringLiteral(": ") + first.step;
    } else {
        text += QStringLiteral("…");
    }
    if (externalToolRuns_.size() > 1) {
        text += tr(" (%1 more)").arg(externalToolRuns_.size() - 1);
    }
    statusLine_->showMessage(text);
    cancel->setEnabled(!first.cancelling);
    cancel->show();
}

void MainWindow::showExternalToolProgress(std::uint64_t id, const ToolProgress& progress) {
    const auto found = externalToolRuns_.find(id);
    if (found == externalToolRuns_.end()) {
        return;
    }
    const QString label = QString::fromStdString(progress.label);
    switch (progress.phase) {
    case ToolPhase::HandingOver:
        found->second.step =
            tr("preparing %1 (%2 of %3)").arg(label).arg(progress.index + 1).arg(progress.count);
        break;
    case ToolPhase::Running:
        found->second.step =
            tr("running %1 (%2 of %3)").arg(label).arg(progress.index + 1).arg(progress.count);
        break;
    case ToolPhase::Importing:
        found->second.step = tr("saving %1").arg(label);
        break;
    }
    showExternalToolStatus();
}

void MainWindow::cancelExternalTools() {
    for (auto& [id, run] : externalToolRuns_) {
        run.cancelling = true;
        (void)externalToolQueue_.cancel(id);
    }
    showExternalToolStatus();
}

void MainWindow::finishExternalTool(std::uint64_t id, ExternalToolResult result) {
    const auto found = externalToolRuns_.find(id);
    if (found == externalToolRuns_.end()) {
        return;
    }
    const QString what = found->second.text;
    const QStringList frames = found->second.frames;
    const std::vector<std::filesystem::path> paths = std::move(found->second.paths);
    externalToolRuns_.erase(found);
    showExternalToolStatus();
    if (externalToolRuns_.empty()) {
        statusLine_->clearMessage();
    }
    // The window waited for the runs to stop; once nothing else holds it, it goes.
    const auto closeIfWaiting = qScopeGuard([this] {
        if (closeWhenIdle_ && externalToolRuns_.empty() && unfinishedExports_.empty()) {
            close();
        }
    });
    DebugDiagnostics log(debugLog_.diagnostics);
    QStringList notices;
    for (const std::string& warning : result.warnings) {
        notices << QString::fromStdString(warning);
        log.record({.notice = Notice::ExternalToolWarning,
                    .severity = Severity::Warning,
                    .values = {warning}});
    }
    // The notices follow a refusal or a failure in the same message.
    const QString noticeText =
        notices.isEmpty() ? QString() : tr("\n\nNotices:\n%1").arg(notices.join(QLatin1Char('\n')));
    if (!result.workdir.empty()) {
        log.record({.notice = Notice::ExternalToolWorkdirKept,
                    .severity = Severity::Info,
                    .subject = result.workdir});
    }

    if (result.succeeded()) {
        const QString file = toQString(result.result.filename());
        QString text = tr("Merged: %1").arg(file);
        if (!notices.isEmpty()) {
            text += tr(" (%n notice(s))", nullptr, static_cast<int>(notices.size()));
        }
        statusLine_->showMessage(text, notices.isEmpty() ? 8000 : 15000,
                                 notices.join(QLatin1Char('\n')));
        // The strip selects the result once the folder lists it; the open photograph stays, so
        // that no question about its edits comes at the end of a long run.
        filmStrip_->selectWhenListed(result.result);
        if (!notices.isEmpty()) {
            const QString body =
                tr("%1 was written.\n\nNotices:\n%2").arg(file, notices.join(QLatin1Char('\n')));
            if (externalToolPrompts_.notices) {
                externalToolPrompts_.notices(body);
            } else {
                QMessageBox::information(this, tr("Merged with Notices"), body);
            }
        }
        return;
    }
    if (result.cancelled) {
        Diagnostic cancelled{
            .notice = Notice::ExternalToolFailed,
            .severity = Severity::Error,
            .values = {result.failedStep ? std::to_string(*result.failedStep + 1) : std::string(),
                       std::string("cancelled")}};
        if (!result.log.empty()) {
            cancelled.subject = result.log;
        }
        log.record(cancelled);
        statusLine_->showMessage(tr("Merge cancelled."), 8000);
        return;
    }
    if (!result.problems.empty()) {
        QStringList lines;
        for (const FrameProblem& problem : result.problems) {
            lines << tr("%1: %2").arg(problem.frame < static_cast<std::size_t>(frames.size())
                                          ? frames[problem.frame]
                                          : tr("shot %1").arg(problem.frame + 1),
                                      reasonOf(problem.reason));
            if (!problem.detail.empty()) {
                lines.last() += QStringLiteral(" (%1)").arg(QString::fromStdString(problem.detail));
            }
            log.record({.notice = Notice::ExternalToolFrameRejected,
                        .severity = Severity::Error,
                        .subject = problem.frame < paths.size()
                                       ? std::optional(paths[problem.frame])
                                       : std::nullopt,
                        .values = {std::string(tokenOf(problem.reason)), problem.detail}});
        }
        const QString text = tr("%1 was not run: some shots cannot be given to the tool.\n\n%2")
                                 .arg(what, lines.join(QLatin1Char('\n'))) +
                             noticeText;
        statusLine_->showMessage(tr("Merge refused."), 8000);
        if (externalToolPrompts_.refused) {
            externalToolPrompts_.refused(text);
        } else {
            QMessageBox::warning(this, tr("Cannot Merge"), text);
        }
        return;
    }
    QString text = tr("%1 failed.\n\n%2").arg(what, QString::fromStdString(result.error));
    if (!result.workdir.empty()) {
        text += tr("\n\nThe working folder was kept: %1").arg(toQString(result.workdir));
    }
    text += noticeText;
    log.record(
        {.notice = Notice::ExternalToolFailed,
         .severity = Severity::Error,
         .subject = result.log.empty() ? std::nullopt : std::optional(result.log),
         .values = {result.failedStep ? std::to_string(*result.failedStep + 1) : std::string(),
                    result.error}});
    statusLine_->showMessage(tr("Merge failed."), 8000);
    if (externalToolPrompts_.failed) {
        externalToolPrompts_.failed(text, result.log);
        return;
    }
    QMessageBox box(QMessageBox::Warning, tr("Merge Failed"), text, QMessageBox::Ok, this);
    QPushButton* showLog = nullptr;
    if (!result.log.empty()) {
        showLog = box.addButton(tr("Show Log"), QMessageBox::ActionRole);
    }
    box.exec();
    if (showLog != nullptr && box.clickedButton() == showLog) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(toQString(result.log)));
    }
}

} // namespace arraw::app
