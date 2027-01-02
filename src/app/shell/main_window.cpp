// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/shell/main_window.h"

#include "app/agent/server.h"
#include "app/diagnostics/diagnostics.h"
#include "app/feature/feature_panel.h"
#include "app/feature/measure_panel.h"
#include "app/panels/browser_panel.h"
#include "app/panels/parameters_dialog.h"
#include "app/panels/project_panel.h"
#include "app/panels/properties_dialog.h"
#include "app/panels/timeline_widget.h"
#include "app/session/autosave.h"
#include "app/session/design_loader.h"
#include "app/session/design_session.h"
#include "app/session/paths.h"
#include "app/session/preferences_dialog.h"
#include "app/shell/command_search.h"
#include "app/shell/modal_scrim.h"
#include "app/shell/notices_dialog.h"
#include "app/shell/shortcuts_dialog.h"
#include "app/shell/toolbar_fit.h"
#include "app/sketch/sketch_palette.h"
#include "app/theme/fonts.h"
#include "app/theme/icons.h"
#include "app/theme/theme.h"
#include "app/view/body_opacity.h"
#include "app/view/camera_commands.h"
#include "app/view/grid_settings.h"
#include "app/view/scene.h"
#include "app/view/sketch_snapshots.h"
#include "app/view/view_controls.h"
#include "app/view/view_cube_arrows.h"
#include "app/view/view_overlay.h"
#include "app/view/view_projection.h"
#include "app/view/viewport_picker.h"
#include "core/naming.h"
#include "core/recompute.h"

#include "platform/platform.h"
#include "render/rhi/viewport.h"
#include "viewer/occt_view_widget.h"

#include <OcctQtTools.h>

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QGuiApplication>
#include <QKeySequence>
#include <QLabel>
#include <QLayout>
#include <QMenu>
#include <QMenuBar>
#include <QPainter>
#include <QPixmap>
#include <QProgressBar>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSettings>
#include <QStatusBar>
#include <QSvgRenderer>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <initializer_list>
#include <memory>
#include <utility>
#include <variant>
#include <vector>

namespace kalve137::app {

namespace {

const char* const kWindowGeometryKey = "windowGeometry";

} // namespace

MainWindow::MainWindow(const StartupOptions& options, QWidget* parent) : QMainWindow(parent)
{
    m_session = new DesignSession(this);
    m_autosave = new Autosave(*m_session, this);

    if (options.view == ViewKind::New) {
        const render::GraphicsApi api = options.graphicsApi.value_or(render::platformGraphicsApi());
        if (const render::StartProblem problem = render::checkStart(api); problem == render::StartProblem::None) {
            m_viewport = new render::Viewport(api, this);
            setCentralWidget(m_viewport);
        } else {
            m_unshownViewport = std::make_unique<render::Viewport>(api);
            m_viewport = m_unshownViewport.get();
            setCentralWidget(render::makeFailureNotice(api, problem, this));
        }
        m_viewport->setTextFamily(fonts::families().qt);
    } else {
        m_view = new viewer::OcctViewWidget(this);
        setCentralWidget(m_view);
    }
    applyViewportTheme();

    m_scene = std::make_unique<Scene>(m_view, m_session->snapshots(), m_session->rays());
    m_picks = m_scene.get();
    if (m_viewport != nullptr) {
        m_viewportPicker = new ViewportPicker(*m_viewport, *m_session, *m_scene, m_session->rays(), this);
        m_scene->setPicks(*m_viewportPicker);
        m_picks = m_viewportPicker;
        connect(m_scene.get(), &Scene::rebuilt, this, [this] {
            m_viewport->setDatums(m_scene->datums());
            m_viewport->setSketchLook(sketchLook(*m_scene));
        });
        connect(m_scene.get(), &Scene::pickModeChanged, this, &MainWindow::showPickModeOpacity);
    }
    m_agents = new agent::Server(*m_session, [this] { return busyReason(); }, [this] { return heldPicks(); }, this);
    connect(m_agents, &agent::Server::failed, this,
            [this] { statusBar()->showMessage(tr("AI agents can't connect, see log for reason"), kMessageTimeoutMs); });
    connect(m_agents, &agent::Server::reading, this, &MainWindow::showAgentReading);
    m_viewProjection = new ViewProjection(m_view, m_viewport, this);
    m_sketchEditor = new SketchEditor(*m_session, *m_scene, *m_viewProjection, this);
    m_cameraCommands = new CameraCommands(m_view, m_viewport, [this] { return sceneIsEmpty(); }, this);

    createActions();
    createDocks();
    createOverlays();
    createMenus();
    createToolBars();

    m_selectionStatus = new QLabel(this);
    statusBar()->addPermanentWidget(m_selectionStatus);
    m_sketchStatus = new QLabel(this);
    statusBar()->addPermanentWidget(m_sketchStatus);
    m_hint = new QLabel(this);
    m_hint->setObjectName(QStringLiteral("statusHint"));
    m_hint->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    statusBar()->addWidget(m_hint, 1);
    connect(statusBar(), &QStatusBar::messageChanged, m_hint,
            [this](const QString& text) { m_hint->setVisible(text.isEmpty()); });
    m_openProgress = new QProgressBar(this);
    m_openProgress->setTextVisible(false);
    m_openProgress->setFixedWidth(theme::kWidthStatusProgress);
    m_openProgress->hide();
    m_openCancel = new QToolButton(this);
    m_openCancel->setText(tr("Cancel"));
    m_openCancel->setToolTip(tr("Stop opening and keep the current design (Esc)"));
    m_openCancel->hide();
    connect(m_openCancel, &QToolButton::clicked, this, &MainWindow::cancelOpening);
    m_surfaceParts = new QLabel(this);
    m_surfaceParts->setObjectName(QStringLiteral("surfaceParts"));
    m_surfaceParts->hide();
    m_surfaceDismiss = new QToolButton(this);
    m_surfaceDismiss->setObjectName(QStringLiteral("surfaceDismiss"));
    m_surfaceDismiss->setText(tr("Dismiss"));
    m_surfaceDismiss->hide();
    connect(m_surfaceDismiss, &QToolButton::clicked, this, &MainWindow::hideSurfaceParts);
    m_softwareNotice = new QLabel(tr("Drawing runs without the graphics card and may be slow."), this);
    m_softwareNotice->setObjectName(QStringLiteral("softwareNotice"));
    m_softwareNotice->hide();
    m_softwareDismiss = new QToolButton(this);
    m_softwareDismiss->setObjectName(QStringLiteral("softwareDismiss"));
    m_softwareDismiss->setText(tr("Dismiss"));
    m_softwareDismiss->hide();
    connect(m_softwareDismiss, &QToolButton::clicked, this, [this] {
        m_softwareDismissed = true;
        updateSoftwareNotice();
    });
    m_agentReading = new QLabel(tr("An AI agent is reading the design"), this);
    m_agentReading->setObjectName(QStringLiteral("agentReading"));
    m_agentReading->hide();
    m_openPoll = new QTimer(this);
    m_openPoll->setInterval(kOpenPollMs);
    connect(m_openPoll, &QTimer::timeout, this,
            [this] { m_openProgress->setValue(static_cast<int>(m_loader->progress() * kOpenProgressSteps)); });
    m_loader = new DesignLoader(this);
    connect(m_loader, &DesignLoader::loaded, this, &MainWindow::adoptOpened);
    connect(m_loader, &DesignLoader::failed, this, &MainWindow::failOpening);
    new ModalScrim(this);
    layout()->setSizeConstraint(QLayout::SetNoConstraint);

    if (!restoreGeometry(QSettings().value(kWindowGeometryKey).toByteArray()) ||
        QGuiApplication::screenAt(geometry().center()) == nullptr) {
        resize(theme::onScreen(*this, sizeHint()));
        move(QGuiApplication::primaryScreen()->availableGeometry().center() - rect().center());
    }

    connect(m_session, &DesignSession::changed, this, [this] {
        m_measurePanel->stop();
        m_featurePanel->cancel();
        refreshScene();
        updateActions();
    });
    connect(m_session, &DesignSession::visibilityChanged, this, &MainWindow::refreshScene);
    connect(m_session, &DesignSession::bodiesVisibilityChanged, this, &MainWindow::refreshVisibility);
    connect(m_session, &DesignSession::fileStateChanged, this, &MainWindow::updateTitle);
    if (m_viewport != nullptr) {
        connect(m_viewport, &render::Viewport::ready, this, [this] {
            refreshScene();
            m_cameraCommands->fit(CameraCommands::Move::Jump);
        });
        connect(
            m_viewport, &render::Viewport::ready, this,
            [this] {
                if (!m_opening && !m_opensWhenShown) {
                    m_viewport->readIds(QRect(0, 0, 1, 1));
                }
            },
            Qt::QueuedConnection);
        connect(m_viewport, &render::Viewport::deviceChanged, this, &MainWindow::showDevice);
    } else {
        connect(m_view, &viewer::OcctViewWidget::ready, this, [this] {
            diagnostics::setGraphicsInfo(m_view->glInfo());
            refreshScene();
            m_cameraCommands->fit(CameraCommands::Move::Jump);
        });
        connect(m_view, &viewer::OcctViewWidget::menuRequested, this, &MainWindow::showMarkingMenu);
        connect(
            m_view, &viewer::OcctViewWidget::frameFailed, this,
            [this](bool redrawStopped) {
                statusBar()->showMessage(redrawStopped ? tr("The view could not be drawn, move the mouse to retry")
                                                       : tr("The view hit a drawing error and was reset"),
                                         kMessageTimeoutMs);
            },
            Qt::QueuedConnection);
    }
    connect(m_autosave, &Autosave::failed, this,
            [this] { statusBar()->showMessage(tr("Autosave failed, save to keep your changes"), kMessageTimeoutMs); });
    connect(qApp, &QGuiApplication::commitDataRequest, m_autosave, &Autosave::writeNow);
    connect(m_cameraCommands, &CameraCommands::menuRequested, this, &MainWindow::showMarkingMenu);
    if (m_viewportPicker != nullptr) {
        connect(m_cameraCommands, &CameraCommands::tapped, this, [this](QPointF position) {
            if (!m_viewport->isLeftButtonCaptured()) {
                m_viewportPicker->clickAt(position, Qt::NoModifier);
            }
        });
    }
    connect(m_picks, &PickSource::selectionChanged, this, &MainWindow::onViewSelection);
    connect(m_picks, &PickSource::hoverChanged, this, &MainWindow::onViewHover);

    connect(m_sketchEditor, &SketchEditor::toolChanged, this, [this] {
        if (auto it = m_toolActions.find(m_sketchEditor->tool()); it != m_toolActions.end()) {
            it->second->setChecked(true);
        }
        updatePickMode();
        updateActions();
        updateStatus();
    });
    connect(m_sketchEditor, &SketchEditor::stateChanged, this, &MainWindow::updateStatus);
    connect(m_sketchEditor, &SketchEditor::message, this,
            [this](const QString& text) { statusBar()->showMessage(text, kMessageTimeoutMs); });
    connect(m_sketchEditor, &SketchEditor::finished, this, &MainWindow::finishSketch);

    connect(m_featurePanel, &FeaturePanel::activeChanged, this, [this](bool active) {
        m_featureFrame->setVisible(active);
        if (!active) {
            refreshScene();
            updatePickMode();
        }
        updateActions();
    });
    connect(m_measurePanel, &MeasurePanel::activeChanged, this, [this](bool active) {
        m_measureFrame->setVisible(active);
        if (!active) {
            updatePickMode();
        }
        updateActions();
    });
    connect(m_featurePanel, &FeaturePanel::message, this,
            [this](const QString& text) { statusBar()->showMessage(text, kMessageTimeoutMs); });
    connect(m_featurePanel, &FeaturePanel::selectionSummary, m_selectionStatus, &QLabel::setText);
    connect(m_session, &DesignSession::editRefused, this,
            [this](const QString& text) { statusBar()->showMessage(text, kMessageTimeoutMs); });
    connect(theme::notifier(), &theme::Notifier::changed, this, [this] {
        applyViewportTheme();
        if (m_view != nullptr && m_view->isReady()) {
            m_scene->restyle();
        }
    });

    if (options.capture) {
        createFindingCapture(options.view);
    }

    m_preferences = Preferences::load();
    m_savedPreferences = m_preferences;
    applyPreferences();

    restoreSession();
    updateActions();
    updateTitle();
    updateStatus();
    qApp->installEventFilter(this);
}

MainWindow::~MainWindow()
{
    m_agents->setListening(false);
    m_loader->cancel();
    if (m_opening) {
        QGuiApplication::restoreOverrideCursor();
    }
    m_measurePanel->stop();
    m_featurePanel->cancel();
    m_sketchEditor->end();
    delete m_featureFrame;
    delete m_measureFrame;
}

void MainWindow::showViewportScene(snapshot::Scene scene)
{
    m_viewport->setScene(withBodyOpacity(std::move(scene), m_scene->pickMode()));
}

void MainWindow::showDevice()
{
    diagnostics::setGraphicsInfo(QStringLiteral("Graphics: %1 on %2, %3x samples%4")
                                     .arg(m_viewport->backendName(), m_viewport->deviceName())
                                     .arg(m_viewport->sampleCount())
                                     .arg(m_viewport->isSoftware() ? QStringLiteral(", software") : QString()));
    m_softwareDismissed = false;
    updateSoftwareNotice();
}

void MainWindow::updateSoftwareNotice()
{
    const bool shown =
        m_viewport != nullptr && m_viewport->isSoftware() && !m_softwareDismissed && m_surfaceParts->isHidden();
    if (shown && m_softwareNotice->isHidden()) {
        statusBar()->addPermanentWidget(m_softwareNotice);
        statusBar()->addPermanentWidget(m_softwareDismiss);
        m_softwareNotice->show();
        m_softwareDismiss->show();
    } else if (!shown) {
        statusBar()->removeWidget(m_softwareNotice);
        statusBar()->removeWidget(m_softwareDismiss);
    }
}

void MainWindow::showAgentReading(bool reading)
{
    if (!reading) {
        statusBar()->removeWidget(m_agentReading);
        return;
    }
    statusBar()->addPermanentWidget(m_agentReading);
    m_agentReading->show();
    statusBar()->layout()->activate();
    statusBar()->repaint();
}

void MainWindow::showPickModeOpacity()
{
    snapshot::Scene shown = withBodyOpacity(m_viewport->scene(), m_scene->pickMode());
    const snapshot::Scene& current = m_viewport->scene();
    if (shown.bodies != current.bodies || shown.hidden != current.hidden) {
        m_viewport->setScene(std::move(shown));
    }
}

} // namespace kalve137::app
