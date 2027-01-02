// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/diagnostics/diagnostics.h"
#include "app/session/preferences.h"
#include "app/shell/startup_options.h"
#include "app/sketch/sketch_editor.h"

#include "core/feature.h"
#include "core/project.h"
#include "core/shape_store.h"
#include "core/snapshot_cache.h"
#include "render/grid_overlay.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QMainWindow>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

class QAction;
class QActionGroup;
class QDockWidget;
class QFrame;
class QLabel;
class QMenu;
class QProgressBar;
class QTimer;
class QToolBar;
class QToolButton;

namespace kalve137::viewer {
class OcctViewWidget;
}

namespace kalve137::render {
class Viewport;
}

namespace kalve137::app::agent {
class Server;
}

namespace kalve137::app {

class Autosave;
class BrowserPanel;
class CameraCommands;
class CommandSearch;
class DesignLoader;
class DesignSession;
class FeaturePanel;
class FindingCapture;
class MeasurePanel;
class ViewportPicker;
class ParametersDialog;
class PickSource;
class ProjectPanel;
class Scene;
class SketchPalette;
class TimelineWidget;
class ViewControls;
class ViewProjection;
class LoadProgress;
struct FindingState;
struct HeldPicks;
struct ImportedStep;
struct LoadedDesign;
struct Pick;
struct Recovery;

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(const StartupOptions& options = {}, QWidget* parent = nullptr);
    ~MainWindow() override;

    void openDesignAt(const std::filesystem::path& path);
    void openDesignWhenShown(const std::filesystem::path& path);
    bool isOpening() const { return m_opening.has_value(); }
    QString busyReason() const;
    HeldPicks heldPicks() const;
    bool waitUntilOpened();
    void addImport(const std::filesystem::path& path, ImportedStep imported);
    viewer::OcctViewWidget* oldView() const { return m_view; }
    render::Viewport* viewport() const { return m_viewport; }
    CameraCommands* cameraCommands() const { return m_cameraCommands; }
    PickSource* picks() const { return m_picks; }
    Scene* scene() const { return m_scene.get(); }
    FindingCapture* findingCapture() const { return m_findingCapture; }
    void beginSketch(core::FeatureId id);

signals:
    void openingFinished(bool opened);

protected:
    bool event(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    void createActions();
    void createMenus();
    void createToolBars();
    void createDocks();
    void createOverlays();
    void updateActions();
    void updateTitle();
    void updateStatus();
    void refreshScene();
    void refreshVisibility(const std::vector<core::BodyKey>& keys, bool visible);
    void showViewportScene(snapshot::Scene scene);
    void showPickModeOpacity();

    void startCreateSketch();
    void stopPickingPlane();
    void updatePickMode();
    void leaveModes();
    std::optional<core::SketchFeature> sketchOn(const Pick& pick) const;
    QString pickPlaneHint() const;
    void setPickingPlane(bool picking);
    void createSketch(core::SketchFeature sketch);
    bool sceneIsEmpty() const;
    void finishSketch();
    void editFeature(core::FeatureId id);
    void escape();
    void onViewSelection();
    void onViewHover();

    struct Opening {
        QString name;
        QString failureTitle;
        QString doneMessage;
        std::function<void(LoadedDesign&)> adopt;
        std::filesystem::path design;
        std::uint64_t serial = 0;
        bool adopted = false;
    };

    void restoreSession();
    void offerRecoveries();
    void offerNextRecovery();
    bool wantsRecovery(const Recovery& recovery);
    void recover(const std::shared_ptr<Recovery>& recovery);
    void startOpening(Opening opening, std::function<std::unique_ptr<LoadedDesign>(LoadProgress&)> job);
    void adoptOpened(const std::shared_ptr<LoadedDesign>& design);
    void failOpening(const QString& message);
    bool cancelOpening();
    void endOpening(bool opened);
    void showOpeningState();
    void showVersionHistory();
    bool maybeSave();
    bool save();
    bool saveAs();
    bool replaceChangedFile(const std::filesystem::path& path, bool leaving);
    bool replaceDamagedFile(const std::filesystem::path& path);
    bool askToReplace(const std::filesystem::path& path, const QString& question, const QString& note, bool leaving);
    bool writeDesign(const std::filesystem::path& path);
    QStringList importsWithoutShapes() const;
    QString withLostShapes(const QString& message) const;
    void newDesign();
    void showUntitled(core::Document document);
    void openDesign();
    void announceOpening(const std::filesystem::path& path);
    void openStepAt(const std::filesystem::path& path);
    void openWhenFree(const std::filesystem::path& path);
    void openRequestedDesign();
    void openSample();
    void newProject();
    void openProject();
    void openProjectAt(const std::filesystem::path& folder);
    void setProject(std::optional<core::Project> project);
    void updateRecentProjects();
    void importStep();
    std::optional<ImportedStep> readStep(const std::filesystem::path& path);
    void showSurfaceParts(int count, bool anySolid);
    void hideSurfaceParts();
    void showDevice();
    void updateSoftwareNotice();
    void showAgentReading(bool reading);
    void exportStep();
    void exportStl();
    bool mayDropTool(const QString& question, const QString& action);
    std::filesystem::path exportPath(const QString& extension, const QString& filter);

    void trackCommand(QAction* action);
    QAction* repeatableCommand() const;
    void repeatLastCommand();
    void updateRepeatAction();
    void showMarkingMenu(QPoint center);
    QString idleSelectionSummary() const;

    void createHelpMenu();
    void offerCrashReport();
    void showProblemReport(std::optional<diagnostics::Crash> crash = std::nullopt);
    void createFindingCapture(ViewKind view);
    FindingState findingState(ViewKind view) const;
    QString activeCommand() const;

    void showAbout();
    void showPreferences();
    void showParameters();
    void showGridSettings();
    void savePreferences();
    void applyPreferences();
    void fitMinimumToScreen();
    void applyViewportTheme();
    void applyViewportStyle();
    void showGrid(const render::GridSettings& grid);
    void lookAtSketch();

    static constexpr int kMessageTimeoutMs = 5000;
    static constexpr int kOpenProgressSteps = 1000;
    static constexpr int kOpenPollMs = 50;

    Preferences m_preferences;
    Preferences m_savedPreferences;
    DesignSession* m_session = nullptr;
    Autosave* m_autosave = nullptr;
    agent::Server* m_agents = nullptr;
    viewer::OcctViewWidget* m_view = nullptr;
    render::Viewport* m_viewport = nullptr;
    std::unique_ptr<render::Viewport> m_unshownViewport;
    render::GridSettings m_grid{.visible = true};
    CameraCommands* m_cameraCommands = nullptr;
    std::unique_ptr<Scene> m_scene;
    PickSource* m_picks = nullptr;
    ViewportPicker* m_viewportPicker = nullptr;
    ViewProjection* m_viewProjection = nullptr;
    SketchEditor* m_sketchEditor = nullptr;
    FeaturePanel* m_featurePanel = nullptr;
    TimelineWidget* m_timeline = nullptr;
    BrowserPanel* m_browser = nullptr;
    ProjectPanel* m_projectPanel = nullptr;
    QFrame* m_featureFrame = nullptr;
    MeasurePanel* m_measurePanel = nullptr;
    QFrame* m_measureFrame = nullptr;
    SketchPalette* m_sketchPalette = nullptr;
    QFrame* m_paletteFrame = nullptr;
    ViewControls* m_viewControls = nullptr;
    QToolBar* m_sketchBar = nullptr;
    QLabel* m_selectionStatus = nullptr;
    QLabel* m_sketchStatus = nullptr;
    QLabel* m_hint = nullptr;
    QMenu* m_recentMenu = nullptr;

    FindingCapture* m_findingCapture = nullptr;
    DesignLoader* m_loader = nullptr;
    std::optional<Opening> m_opening;
    std::uint64_t m_openings = 0;
    bool m_opened = false;
    QElapsedTimer m_openTimer;
    QProgressBar* m_openProgress = nullptr;
    QToolButton* m_openCancel = nullptr;
    QTimer* m_openPoll = nullptr;
    QLabel* m_surfaceParts = nullptr;
    QToolButton* m_surfaceDismiss = nullptr;
    QLabel* m_softwareNotice = nullptr;
    QToolButton* m_softwareDismiss = nullptr;
    bool m_softwareDismissed = false;
    QLabel* m_agentReading = nullptr;
    std::vector<QAction*> m_designActions;
    std::optional<std::filesystem::path> m_requestedDesign;
    bool m_opensWhenShown = false;
    bool m_readingStep = false;
    std::vector<Recovery> m_waitingRecoveries;
    QDateTime m_recoveredAt;
    bool m_offeringRecoveries = true;
    std::optional<std::filesystem::path> m_toldVersionLost;

    std::optional<core::Project> m_project;
    core::ShapeStore m_shapes;
    bool m_openedWithoutShapes = false;
    core::SnapshotCache m_contextSnapshots;
    bool m_pickingPlane = false;
    core::FeatureId m_timelineHighlight = 0;

    QAction* m_undo = nullptr;
    QAction* m_redo = nullptr;
    QAction* m_createSketch = nullptr;
    QAction* m_extrude = nullptr;
    QAction* m_revolve = nullptr;
    QAction* m_fillet = nullptr;
    QAction* m_chamfer = nullptr;
    QAction* m_shell = nullptr;
    QAction* m_pressPull = nullptr;
    QAction* m_hole = nullptr;
    QAction* m_move = nullptr;
    QAction* m_combine = nullptr;
    QAction* m_appearance = nullptr;
    QAction* m_pattern = nullptr;
    QAction* m_offsetPlane = nullptr;
    QAction* m_planeAtAngle = nullptr;
    QAction* m_midplane = nullptr;
    QAction* m_axis = nullptr;
    QAction* m_point = nullptr;
    QAction* m_measure = nullptr;
    QAction* m_finishSketch = nullptr;
    QAction* m_construction = nullptr;
    QAction* m_breakLink = nullptr;
    QAction* m_pickAgain = nullptr;
    QAction* m_delete = nullptr;
    QAction* m_showOrigin = nullptr;
    QAction* m_repeat = nullptr;
    CommandSearch* m_commandSearch = nullptr;
    ParametersDialog* m_parameters = nullptr;
    std::vector<QAction*> m_recentCommands;
    QActionGroup* m_sketchTools = nullptr;
    std::map<SketchEditor::Tool, QAction*> m_toolActions;
};

} // namespace kalve137::app
