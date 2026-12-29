// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/shell/smoke.h"

#include "app/session/design_session.h"
#include "app/shell/main_window.h"
#include "app/shell/startup_options.h"
#include "app/theme/fonts.h"

#include "core/recompute.h"
#include "core/serialization.h"
#include "core/shape_store.h"
#include "geometry/exchange.h"
#include "log/log.h"
#include "render/rhi/viewport.h"
#include "viewer/occt_view_widget.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QImageReader>
#include <QStandardPaths>

#include <TopAbs_ShapeEnum.hxx>
#include <TopExp_Explorer.hxx>

#include <exception>
#include <format>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

namespace kalve137::app {

namespace {

constexpr int kRenderTimeoutMs = 20000;
constexpr int kEventSliceMs = 20;
constexpr int kWindowWidth = 1280;
constexpr int kWindowHeight = 800;

class Report {
public:
    void check(bool passed, const std::string& what)
    {
        m_lines.push_back(std::format("{} {}", passed ? "ok  " : "FAIL", what));
        if (passed) {
            K137_INFO(App, "Smoke check passed: {}", what);
        } else {
            K137_ERROR(App, "Smoke check failed: {}", what);
            m_passed = false;
        }
    }

    bool passed() const { return m_passed; }

    void write(const std::filesystem::path& path) const
    {
        std::ofstream out(path);
        for (const std::string& line : m_lines) {
            out << line << '\n';
        }
        out << (m_passed ? "PASSED" : "FAILED") << '\n';
    }

private:
    std::vector<std::string> m_lines;
    bool m_passed = true;
};

struct BodyCounts {
    int solids = 0;
    int surfaceBodies = 0;
};

BodyCounts countsOf(const std::vector<geometry::StepPart>& parts)
{
    BodyCounts counts;
    for (const geometry::StepPart& part : parts) {
        TopExp_Explorer solid(part.shape, TopAbs_SOLID);
        counts.surfaceBodies += solid.More() ? 0 : 1;
        for (; solid.More(); solid.Next()) {
            ++counts.solids;
        }
    }
    return counts;
}

std::optional<ViewKind> shownView(const MainWindow& window)
{
    if (window.centralWidget() == window.viewport()) {
        return ViewKind::New;
    }
    if (window.centralWidget() == window.oldView()) {
        return ViewKind::Old;
    }
    return std::nullopt;
}

std::string graphicsOf(const MainWindow& window)
{
    const render::Viewport* viewport = window.viewport();
    const QString backend = viewport != nullptr ? viewport->backendName() : QStringLiteral("OpenGL");
    const QString device = viewport != nullptr ? viewport->deviceName() : window.oldView()->deviceName();
    return std::format("{} on {}", backend.toStdString(), device.toStdString());
}

template <typename Condition>
bool waitFor(const Condition& done)
{
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < kRenderTimeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, kEventSliceMs);
    }
    return done();
}

bool waitForFrame(viewer::OcctViewWidget& view)
{
    bool rendered = false;
    const QMetaObject::Connection connection =
        QObject::connect(&view, &viewer::OcctViewWidget::rendered, [&rendered] { rendered = true; });
    view.update();
    waitFor([&rendered] { return rendered; });
    QObject::disconnect(connection);
    return rendered;
}

bool waitForFrame(render::Viewport& viewport)
{
    return waitFor([&viewport] { return viewport.isReady() || viewport.hasFailed(); }) &&
           viewport.benchFrame().has_value() && !viewport.hasFailed();
}

bool waitForFrame(const MainWindow& window)
{
    const std::optional<ViewKind> shown = shownView(window);
    if (!shown) {
        return false;
    }
    return *shown == ViewKind::New ? waitForFrame(*window.viewport()) : waitForFrame(*window.oldView());
}

std::string utf8(const std::filesystem::path& path)
{
    return QDir::toNativeSeparators(QString::fromStdU16String(path.u16string())).toStdString();
}

} // namespace

void prepareSmoke()
{
    QStandardPaths::setTestModeEnabled(true);
    for (const QStandardPaths::StandardLocation location :
         {QStandardPaths::AppLocalDataLocation, QStandardPaths::AppDataLocation}) {
        if (const QString folder = QStandardPaths::writableLocation(location); !folder.isEmpty()) {
            QDir(folder).removeRecursively();
        }
    }
}

int runSmoke(const StartupOptions& options, const std::filesystem::path& design, const std::filesystem::path& out)
{
    Report report;
    std::error_code error;
    std::filesystem::create_directories(out, error);

    report.check(!QGuiApplication::platformName().isEmpty(),
                 std::format("Platform plugin {}", QGuiApplication::platformName().toStdString()));
    report.check(QImageReader::supportedImageFormats().contains("svg"), "SVG image plugin");
    report.check(fonts::families().qt == QStringLiteral("Roboto"),
                 std::format("UI font {}", fonts::families().qt.toStdString()));

    MainWindow window(options);
    window.setAttribute(Qt::WA_DontShowOnScreen);
    window.resize(kWindowWidth, kWindowHeight);
    window.show();
    const std::optional<ViewKind> shown = shownView(window);
    const std::string asked = viewName(options.view).toStdString();
    report.check(shown == options.view,
                 std::format("Shows {} view, {} view asked for", shown ? viewName(*shown).toStdString() : "no", asked));
    if (shown) {
        const bool rendered = waitForFrame(window);
        report.check(rendered, std::format("Rendered with {}", graphicsOf(window)));
    }

    bool loaded = false;
    try {
        core::ShapeStore shapes(core::shapeFolder(design));
        const core::Document document = core::loadDesign(design, shapes);
        loaded = !document.features().empty();
    } catch (const std::exception& failure) {
        report.check(false, std::format("Open {}: {}", utf8(design), failure.what()));
    }
    if (loaded) {
        window.openDesignAt(design);
        report.check(window.waitUntilOpened(), std::format("Open {} in the window", utf8(design)));
        QCoreApplication::processEvents();
        const core::Model& model = window.findChild<DesignSession*>()->model();
        int failed = 0;
        for (const auto& [id, status] : model.status) {
            if (status.health == core::FeatureHealth::Failed) {
                ++failed;
            }
        }
        report.check(failed == 0 && !model.bodies.empty(),
                     std::format("Recomputed {} with {} bodies and {} failed features", utf8(design.filename()),
                                 model.bodies.size(), failed));
        report.check(waitForFrame(window), "Rendered the design");

        const std::filesystem::path step = out / "smoke.step";
        const std::filesystem::path stl = out / "smoke.stl";
        try {
            const std::vector<geometry::StepPart> parts = model.stepParts();
            geometry::writeStep(parts, step, std::string("Kalve 137 ") + KALVE137_VERSION);
            geometry::writeStl(model.shapes(), stl);
            const BodyCounts written = countsOf(parts);
            const BodyCounts readBack = countsOf(geometry::readStep(step).parts);
            report.check(readBack.solids == written.solids,
                         std::format("STEP export read back {} of {} solids", readBack.solids, written.solids));
            report.check(readBack.surfaceBodies == written.surfaceBodies,
                         std::format("STEP export read back {} of {} surface bodies", readBack.surfaceBodies,
                                     written.surfaceBodies));
            report.check(std::filesystem::file_size(stl, error) > 0, "STL export");
        } catch (const std::exception& failure) {
            report.check(false, std::format("Export: {}", failure.what()));
        }
    }

    report.write(out / "smoke.txt");
    return report.passed() ? 0 : 1;
}

} // namespace kalve137::app
