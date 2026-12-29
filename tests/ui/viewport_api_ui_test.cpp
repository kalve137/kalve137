// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "scenario.h"
#include "viewport_ui_support.h"

#include "app/diagnostics/diagnostics.h"
#include "app/session/design_session.h"
#include "app/session/step_import.h"
#include "app/shell/main_window.h"
#include "app/sketch/sketch_editor.h"
#include "app/theme/theme.h"
#include "app/view/pick_source.h"
#include "app/view/scene.h"
#include "core/document.h"
#include "core/serialization.h"
#include "core/shape_store.h"
#include "geometry/shapes.h"
#include "render/graphics_api.h"
#include "render/rhi/rhi_backend.h"
#include "render/rhi/viewport.h"

#include <QAction>
#include <QByteArray>
#include <QCoreApplication>
#include <QFileOpenEvent>
#include <QImage>
#include <QLabel>
#include <QMainWindow>
#include <QMenuBar>
#include <QRectF>
#include <QStatusBar>
#include <QSurface>
#include <QTest>
#include <QToolButton>
#include <QWindow>
#include <QtLogging>

#include <cstddef>
#include <filesystem>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>

namespace kalve137::uitest {
namespace {

constexpr QSize kWindowSize{800, 600};

#if defined(_WIN32)
constexpr render::GraphicsApi kUnavailableApi = render::GraphicsApi::Metal;
#else
constexpr render::GraphicsApi kUnavailableApi = render::GraphicsApi::Direct3D11;
#endif
constexpr int kNarrowWindowWidth = 640;
constexpr int kOpenMs = 20000;
constexpr std::size_t kSamePixels = 50;
constexpr const char* kPreferSoftware = "QSG_RHI_PREFER_SOFTWARE_RENDERER";
const QString kSoftwareText = QStringLiteral("Drawing runs without the graphics card and may be slow.");

class VariableSet {
public:
    VariableSet(const char* name, const QByteArray& value)
        : m_name(name), m_wasSet(qEnvironmentVariableIsSet(name)), m_before(qgetenv(name))
    {
        value.isEmpty() ? qunsetenv(name) : qputenv(name, value);
    }
    VariableSet(const VariableSet&) = delete;
    VariableSet& operator=(const VariableSet&) = delete;
    ~VariableSet() { m_wasSet ? qputenv(m_name, m_before) : qunsetenv(m_name); }

private:
    const char* m_name;
    bool m_wasSet;
    QByteArray m_before;
};

void breakPipelines(render::Viewport& canvas)
{
    ASSERT_NE(canvas.backend(), nullptr);
    allowProblem("QRhiGraphicsPipeline");
    allowProblem("pipeline");
    const_cast<render::RhiBackend*>(canvas.backend())->setTarget(nullptr, canvas.sampleCount());
}

QString viewFailure(const render::Viewport& canvas)
{
    const auto* notice = canvas.findChild<QLabel*>("viewFailure");
    return notice != nullptr && notice->isVisible() ? notice->text() : QString();
}

bool picksMiddle(render::Viewport& canvas)
{
    return canvas.pickAt(QRectF(canvas.rect()).center(), {}).has_value();
}

#if defined(_WIN32)
constexpr const char* kAdapter = "QT_D3D_ADAPTER_INDEX";

class FirstAdapterMissing {
public:
    FirstAdapterMissing()
    {
        g_failures = 0;
        g_next = qInstallMessageHandler(onMessage);
    }
    FirstAdapterMissing(const FirstAdapterMissing&) = delete;
    FirstAdapterMissing& operator=(const FirstAdapterMissing&) = delete;
    ~FirstAdapterMissing() { qInstallMessageHandler(g_next); }

    void breakNext() const { qputenv(kAdapter, "99"); }

    static inline int g_failures = 0;

private:
    static void onMessage(QtMsgType type, const QMessageLogContext& context, const QString& message)
    {
        if (message == QStringLiteral("No adapter")) {
            ++g_failures;
            qunsetenv(kAdapter);
        }
        g_next(type, context, message);
    }

    static inline QtMessageHandler g_next = nullptr;
};
#endif

QString softwareNotice(const app::MainWindow& window)
{
    const auto* notice = window.findChild<QLabel*>("softwareNotice");
    return notice != nullptr && notice->isVisible() ? notice->text() : QString();
}

void expectWholeInBar(const QStatusBar& bar, std::initializer_list<const char*> names)
{
    for (const char* name : names) {
        const auto* part = bar.findChild<QWidget*>(name);
        ASSERT_NE(part, nullptr) << name;
        EXPECT_TRUE(part->isVisible()) << name;
        EXPECT_TRUE(bar.rect().contains(part->geometry())) << name << " leaves a narrow window";
        EXPECT_GE(part->width(), part->sizeHint().width()) << name << " is cut off in a narrow window";
    }
}

TEST_F(ViewportTest, AnUnavailableApiShowsOneMessageAndStillOpensAndSaves)
{
    allowProblem("graphics device");
    EXPECT_FALSE(render::canStart(kUnavailableApi));
    app::MainWindow window({.view = app::ViewKind::New, .graphicsApi = kUnavailableApi});
    window.setAttribute(Qt::WA_DontShowOnScreen);
    window.resize(kWindowSize);
    window.show();
    QTest::qWait(kSettleMs);
    EXPECT_EQ(window.oldView(), nullptr);
    ASSERT_NE(window.viewport(), nullptr);
    EXPECT_FALSE(window.viewport()->isReady());
    EXPECT_FALSE(window.viewport()->isVisible());
    EXPECT_EQ(window.windowHandle()->surfaceType(), QSurface::RasterSurface) << "the notice needs no graphics device";
    const QList<QLabel*> messages = window.findChildren<QLabel*>(QStringLiteral("viewFailure"));
    ASSERT_EQ(messages.size(), 1);
    EXPECT_TRUE(messages.front()->isVisible());
    EXPECT_EQ(window.centralWidget(), messages.front());
    const QString api = QString::fromUtf8(render::graphicsApiName(kUnavailableApi).data());
    EXPECT_TRUE(messages.front()->text().contains(api)) << messages.front()->text().toStdString();
    EXPECT_FALSE(window.menuBar()->grab().isNull());

    const std::filesystem::path design = scratch() / "part.k137";
    std::filesystem::copy_file(std::filesystem::path(KALVE137_SOURCE_DIR) / "assets" / "samples" / "dodecahedron.k137",
                               design);
    window.openDesignAt(design);
    ASSERT_TRUE(QTest::qWaitFor([&window] { return !window.isOpening(); }, kOpenMs)) << "open never ends";
    auto* session = window.findChild<app::DesignSession*>();
    ASSERT_NE(session, nullptr);
    ASSERT_EQ(session->path(), design);
    EXPECT_FALSE(session->model().bodies.empty());

    const auto trigger = [&window](const QString& text) {
        for (QAction* action : window.findChildren<QAction*>()) {
            if (action->text().remove('&') == text || action->shortcut().toString() == text) {
                ASSERT_TRUE(action->isEnabled()) << text.toStdString();
                action->trigger();
                return;
            }
        }
        FAIL() << "No action " << text.toStdString();
    };
    const auto expectNoPicks = [&window](const char* step) {
        app::PickSource& picks = *window.picks();
        EXPECT_FALSE(picks.hovered()) << step;
        EXPECT_FALSE(picks.selectHovered()) << step;
        EXPECT_TRUE(picks.selected().empty()) << step;
        EXPECT_TRUE(picks.takePicks().empty()) << step;
        EXPECT_FALSE(picks.selectedByBox()) << step;
        picks.clearSelection();
    };
    expectNoPicks("opened");
    trigger("Create Sketch");
    EXPECT_EQ(window.scene()->pickMode(), app::PickMode::Planes);
    expectNoPicks("picking a plane");
    trigger("Esc");
    EXPECT_EQ(window.scene()->pickMode(), app::PickMode::None);
    expectNoPicks("plane pick canceled");

    session->setOriginVisible(true);
    ASSERT_TRUE(session->isDirty());
    trigger("Save");
    EXPECT_FALSE(session->isDirty());
    core::ShapeStore shapes;
    EXPECT_TRUE(core::loadDesign(design, shapes).visibility().origin) << "saved file holds the change";

    const auto* editor = window.findChild<app::SketchEditor*>();
    ASSERT_NE(editor, nullptr);
    window.beginSketch(session->document().features().front().id);
    ASSERT_TRUE(editor->isActive());
    trigger("Rectangle");
    trigger("Fit All");
    trigger("Esc");
    trigger("Finish Sketch");
    EXPECT_FALSE(editor->isActive());
    trigger("Extrude");
    trigger("Esc");
    trigger("Measure");
    EXPECT_EQ(window.scene()->pickMode(), app::PickMode::Measure);
    expectNoPicks("measuring");
    trigger("Esc");
    EXPECT_EQ(window.scene()->pickMode(), app::PickMode::None);
    const SchemeReset reset;
    app::theme::setScheme(app::theme::Scheme::Light);
    QTest::qWait(kSettleMs);
    EXPECT_FALSE(window.viewport()->isReady());
    EXPECT_FALSE(session->isDirty());
    EXPECT_TRUE(window.close());
}

TEST_F(ViewportTest, ADesignGivenAtLaunchOpensAtOnceWithoutAGraphicsDevice)
{
    allowProblem("graphics device");
    const std::filesystem::path sample =
        std::filesystem::path(KALVE137_SOURCE_DIR) / "assets" / "samples" / "dodecahedron.k137";
    for (const bool fromEvent : {false, true}) {
        SCOPED_TRACE(fromEvent ? "file open event" : "command line");
        app::MainWindow window({.view = app::ViewKind::New, .graphicsApi = kUnavailableApi});
        window.setAttribute(Qt::WA_DontShowOnScreen);
        window.show();
        if (fromEvent) {
            QFileOpenEvent event(QString::fromStdU16String(sample.u16string()));
            QCoreApplication::sendEvent(qApp, &event);
        } else {
            window.openDesignWhenShown(sample);
        }
        QCoreApplication::processEvents();
        EXPECT_TRUE(window.isOpening()) << "waits for a frame that never comes";
        ASSERT_TRUE(window.waitUntilOpened());
        EXPECT_FALSE(window.findChild<app::DesignSession*>()->model().bodies.empty());
    }
}

TEST_F(ViewportTest, AnOpenGlBelowThreePointTwoShowsTheRequirementOnce)
{
    const render::DeviceProbe old{
        .created = true, .texelFetch = true, .openGl = true, .openGlEs = false, .major = 3, .minor = 1};
    const render::StartProblem problem = render::startProblem(old);
    ASSERT_EQ(problem, render::StartProblem::TooOld);
    QWidget host;
    host.setAttribute(Qt::WA_DontShowOnScreen);
    host.resize(kWindowSize);
    QLabel* notice = render::makeFailureNotice(render::GraphicsApi::OpenGL, problem, &host);
    host.show();
    QTest::qWait(kSettleMs);
    const QList<QLabel*> messages = host.findChildren<QLabel*>(QStringLiteral("viewFailure"));
    ASSERT_EQ(messages.size(), 1);
    EXPECT_EQ(messages.front(), notice);
    EXPECT_TRUE(notice->text().contains(QStringLiteral("OpenGL 3.2 or OpenGL ES 3.0"))) << notice->text().toStdString();
    EXPECT_TRUE(notice->text().contains(QStringLiteral("--view old")));
}

TEST_F(ViewportTest, ASoftwareRendererDrawsABodyAndSaysSoUntilDismissed)
{
    if (ui->viewport() == nullptr) {
        GTEST_SKIP() << "Runs with KALVE137_VIEW=new";
    }
    const VariableSet software(kPreferSoftware, "1");
    ui.reset();
    ui = std::make_unique<UiDriver>();
    render::Viewport& canvas = *ui->viewport();
    if (!canvas.isSoftware()) {
        GTEST_SKIP() << "No software renderer to force, draws on " << canvas.deviceName().toStdString();
    }
    EXPECT_EQ(softwareNotice(ui->window()), kSoftwareText);
    EXPECT_TRUE(app::diagnostics::systemInfo().contains(canvas.deviceName()));

    const QImage empty = grabbed(canvas);
    block(*ui);
    homeView(*ui);
    {
        const GridHidden noGrid(canvas);
        const ViewCubeHidden noCube(canvas);
        expectShown(canvas, empty, "block in software");
    }

    const QStatusBar& bar = *ui->window().statusBar();
    const QSize wide = ui->window().size();
    for (const app::theme::Scheme scheme : {app::theme::Scheme::Dark, app::theme::Scheme::Light}) {
        app::theme::setScheme(scheme);
        const std::string theme = scheme == app::theme::Scheme::Dark ? "dark" : "light";
        ui->save(theme + " software");
        ui->window().resize(kNarrowWindowWidth, wide.height());
        ui->settle(kSettleMs);
        ASSERT_EQ(ui->window().width(), kNarrowWindowWidth);
        expectWholeInBar(bar, {"softwareNotice", "softwareDismiss"});
        ui->save(theme + " software narrow");
        ui->window().resize(wide);
        ui->settle(kSettleMs);
    }
    app::theme::setScheme(app::theme::Scheme::Dark);

    ui->window().resize(kNarrowWindowWidth, wide.height());
    ui->window().addImport(
        "mixed.step",
        {.parts = {{"Box", geometry::makeBox(10.0, 10.0, 10.0), std::nullopt}}, .meshes = {}, .surfaceParts = 2});
    ui->settle(kSettleMs);
    expectWholeInBar(bar, {"surfaceParts", "surfaceDismiss"});
    EXPECT_EQ(softwareNotice(ui->window()), QString()) << "Both notices don't fit a narrow window";
    ui->click(bar.findChild<QToolButton*>("surfaceDismiss"));
    EXPECT_EQ(softwareNotice(ui->window()), kSoftwareText) << "The notice outlasts the one about the import";
    ui->settle(kSettleMs);
    EXPECT_EQ(bar.currentMessage(), QStringLiteral("Imported mixed.step"));
    EXPECT_FALSE(bar.findChild<QLabel*>("statusHint")->isVisible()) << "The navigation hint shows under the message";

    ui->click(bar.findChild<QToolButton*>("softwareDismiss"));
    EXPECT_EQ(softwareNotice(ui->window()), QString());
    ui->session().markSaved({});
    ui->trigger("New Design");
    EXPECT_EQ(softwareNotice(ui->window()), QString()) << "A dismissed notice came back";
}

TEST_F(ViewportTest, AGraphicsCardShowsNoSoftwareNotice)
{
    app::StartupOptions options = app::startupFromEnvironment();
    {
        const VariableSet software(kPreferSoftware, "1");
        options.view = app::ViewKind::Old;
        ui.reset();
        ui = std::make_unique<UiDriver>(options);
        EXPECT_EQ(softwareNotice(ui->window()), QString()) << "The old view has its own renderer";
    }
    const VariableSet hardware(kPreferSoftware, {});
    options.view = app::ViewKind::New;
    ui.reset();
    ui = std::make_unique<UiDriver>(options);
    if (ui->viewport()->isSoftware()) {
        GTEST_SKIP() << "No graphics card here, draws on " << ui->viewport()->deviceName().toStdString();
    }
    EXPECT_EQ(softwareNotice(ui->window()), QString());
    EXPECT_TRUE(app::diagnostics::systemInfo().contains(ui->viewport()->deviceName()));
}

TEST_F(ViewportTest, AViewportOutOfMemoryDrawsAgainOnANewDeviceOrAfterASceneChange)
{
    if (ui->viewport() == nullptr) {
        GTEST_SKIP() << "Runs with KALVE137_VIEW=new";
    }
    render::Viewport& canvas = *ui->viewport();
    const GridHidden noGrid(canvas);
    block(*ui);
    homeView(*ui);
    const QImage drawn = grabbed(canvas);
    expectShown(canvas, {}, "block");
    ASSERT_TRUE(picksMiddle(canvas));

    const auto stopDrawing = [&] {
        breakPipelines(canvas);
        ui->frame();
        EXPECT_TRUE(canvas.hasFailed());
        EXPECT_TRUE(viewFailure(canvas).contains(QStringLiteral("graphics memory")))
            << viewFailure(canvas).toStdString();
        EXPECT_FALSE(picksMiddle(canvas));
        canvas.update();
        QTest::qWait(kSettleMs);
        EXPECT_TRUE(canvas.hasFailed()) << "tries again without a reason";
    };
    const auto expectDrawnAgain = [&](const std::string& step) {
        EXPECT_TRUE(QTest::qWaitFor([&] { return !canvas.hasFailed(); })) << step;
        EXPECT_EQ(viewFailure(canvas), QString()) << step;
        EXPECT_LT(differing(drawn, grabbed(canvas)), kSamePixels) << step;
        EXPECT_TRUE(picksMiddle(canvas)) << step;
    };

    stopDrawing();
    canvas.setScene(canvas.scene());
    expectDrawnAgain("scene change");

    stopDrawing();
    QMainWindow other;
    other.setAttribute(Qt::WA_DontShowOnScreen);
    other.resize(ui->window().size());
    const QSize size = canvas.size();
    other.setCentralWidget(ui->window().takeCentralWidget());
    other.show();
    canvas.setFixedSize(size);
    expectDrawnAgain("another window");
    ui->window().setCentralWidget(other.takeCentralWidget());
    expectDrawnAgain("back in its window");
}

#if defined(_WIN32)
TEST_F(ViewportTest, AGraphicsCardThatFailsToStartLeavesTheSoftwareRenderer)
{
    if (ui->viewport() == nullptr) {
        GTEST_SKIP() << "Runs with KALVE137_VIEW=new";
    }
    allowProblem("No adapter");
    allowProblem("No graphics card could start");
    const VariableSet hardwareFirst(kPreferSoftware, {});
    const VariableSet original(kAdapter, {});
    const FirstAdapterMissing missing;
    missing.breakNext();
    app::MainWindow window({.view = app::ViewKind::New, .graphicsApi = render::GraphicsApi::Direct3D11});
    ASSERT_EQ(window.centralWidget(), window.viewport()) << "The start check gave up without trying software";
    EXPECT_EQ(FirstAdapterMissing::g_failures, 1);
    missing.breakNext();
    window.setAttribute(Qt::WA_DontShowOnScreen);
    window.resize(kWindowSize);
    window.show();
    ASSERT_TRUE(QTest::qWaitFor([&window] { return window.viewport()->isReady(); }));
    QTest::qWait(kSettleMs);
    EXPECT_EQ(FirstAdapterMissing::g_failures, 2);
    EXPECT_TRUE(window.viewport()->isSoftware()) << window.viewport()->deviceName().toStdString();
    EXPECT_FALSE(window.viewport()->hasFailed());
    EXPECT_EQ(softwareNotice(window), kSoftwareText);
}
#endif

} // namespace
} // namespace kalve137::uitest
