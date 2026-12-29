// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/shell/startup_options.h"
#include "core/document.h"

#include <gp_Pnt.hxx>
#include <nlohmann/json.hpp>

#include <QEvent>
#include <QEventPoint>
#include <QImage>
#include <QInputDevice>
#include <QMessageBox>
#include <QPoint>
#include <QPointF>
#include <QPointer>
#include <QPointingDevice>
#include <QString>
#include <QWidget>

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

class QAbstractButton;
class QAction;

namespace kalve137::camera {
class Camera;
}

namespace kalve137::viewer {
class OcctViewWidget;
}

namespace kalve137::render {
class Viewport;
}

namespace kalve137::app {
class DesignSession;
class MainWindow;
} // namespace kalve137::app

namespace kalve137::uitest {

std::filesystem::path shotFolder();
std::filesystem::path scratchFolder();
void installHarness();
void resetSettings();
std::vector<std::string> takeProblems();
void allowProblem(const std::string& fragment);

using DialogAnswer = std::function<void(QWidget&)>;
void answerDialog(DialogAnswer answer);
void answerFile(const std::filesystem::path& path);
void answerMessage(QMessageBox::StandardButton button);
void answerText(const QString& text);
void chooseFromMenu(const QString& item);
QWidget* openMarkingMenu();
std::size_t pendingAnswers();
bool paintsAccent(QWidget& button);
bool drawsReferenceColors(const viewer::OcctViewWidget& oldView);
qint64 timeBudgetMs(qint64 baseMs);
bool fullChecks();
void slowBecause(const char* reason);

class TouchSequence {
public:
    TouchSequence(QWidget& target, const QPointingDevice& device);

    TouchSequence& press(int id, QPointF pos);
    TouchSequence& move(int id, QPointF pos);
    TouchSequence& release(int id, QPointF pos);
    bool commit();
    void cancel();

private:
    TouchSequence& add(int id, QEventPoint::State state, QPointF pos);

    QWidget* m_target;
    const QPointingDevice* m_device;
    std::map<int, QPointF> m_active;
    std::map<int, std::pair<QEventPoint::State, QPointF>> m_changes;
    ulong m_timestamp = 0;
};

class UiDriver {
public:
    UiDriver();
    explicit UiDriver(const app::StartupOptions& options);
    ~UiDriver();
    UiDriver(const UiDriver&) = delete;
    UiDriver& operator=(const UiDriver&) = delete;

    app::MainWindow& window() { return *m_window; }
    viewer::OcctViewWidget& view() { return *m_view; }
    render::Viewport* viewport() { return m_viewport; }
    QWidget* canvas() const;
    QImage canvasImage();
    QRectF viewCubeRect() const;
    void moveCamera(const std::function<void(camera::Camera&)>& edit);
    app::DesignSession& session() { return *m_session; }
    const core::Document& document() const;

    QAction* action(const QString& text) const;
    void trigger(const QString& text);
    void frame();
    void settle(int milliseconds = 0);

    QPointF at(const gp_Pnt& world) const;
    QPointF originPlane(core::OriginPlane plane);
    void move(QPointF pos, Qt::MouseButtons buttons = Qt::NoButton);
    void press(QPointF pos, Qt::MouseButton button = Qt::LeftButton, Qt::KeyboardModifiers modifiers = {});
    void release(QPointF pos, Qt::MouseButton button = Qt::LeftButton, Qt::KeyboardModifiers modifiers = {});
    void click(QPointF pos, Qt::MouseButton button = Qt::LeftButton, Qt::KeyboardModifiers modifiers = {});
    void click(const gp_Pnt& world, Qt::KeyboardModifiers modifiers = {});
    void doubleClick(QPointF pos);
    void drag(QPointF from, QPointF to, Qt::MouseButton button = Qt::LeftButton, Qt::KeyboardModifiers modifiers = {},
              int steps = 8);
    void wheel(QPointF pos, int notches);
    TouchSequence touch(QInputDevice::DeviceType type = QInputDevice::DeviceType::TouchScreen);
    TouchSequence touch(QWidget& target);
    void tap(QPointF pos);
    void scroll(QPointF pos, QPoint angleDelta, QPoint pixelDelta, Qt::ScrollPhase phase, bool inverted = false,
                Qt::KeyboardModifiers modifiers = {});
    void nativeGesture(Qt::NativeGestureType type, QPointF pos, double value, QPointF delta = {});
    QPointF centerOf(const QWidget* widget) const;
    QPointF inView(const QWidget* widget, QPoint local) const;
    QPointF timelineChip(core::FeatureId id) const;
    QPointF browserItem(const QString& text);
    void contextMenu(QPointF pos, const QString& item);
    void click(const QWidget* widget);
    QWidget* field(const QString& label) const;
    void fill(const QString& label, const QString& text, bool accept = true);
    void choose(const QString& label, const QString& item);
    QAbstractButton* button(const QString& text) const;
    void pressButton(const QString& text);

    QWidget* focused() const;
    void key(int key, Qt::KeyboardModifiers modifiers = {});
    void type(const QString& text);
    void enterValue(const QString& text, bool accept = true);

    QString statusText() const;
    QString selectionText() const;
    QImage shot();
    std::filesystem::path save(const std::string& name);
    nlohmann::json state() const;

private:
    void keepActive();
    void sendMouse(QEvent::Type type, QPointF pos, Qt::MouseButton button, Qt::MouseButtons buttons,
                   Qt::KeyboardModifiers modifiers);

    std::unique_ptr<app::MainWindow> m_window;
    viewer::OcctViewWidget* m_view = nullptr;
    render::Viewport* m_viewport = nullptr;
    app::DesignSession* m_session = nullptr;
    Qt::MouseButtons m_buttons;
    QPointer<QWidget> m_grab;
    int m_shotIndex = 0;
};

} // namespace kalve137::uitest
