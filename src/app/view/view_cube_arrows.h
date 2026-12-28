// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/theme/theme.h"
#include "camera/navigation.h"

#include <QObject>
#include <QPoint>

#include <vector>

class QAbstractButton;
class QWidget;

namespace kalve137::app {

inline constexpr int kArrowHitSize = theme::kRowIconSize + theme::kSpaceS;
inline constexpr int kArrowDistance = theme::kSpaceXl + theme::kSpaceXs;
inline constexpr int kArrowHoverMargin = 40;

class CameraCommands;
class ViewProjection;

class ViewCubeArrows : public QObject {
    Q_OBJECT

public:
    ViewCubeArrows(const ViewProjection& projection, CameraCommands& commands);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    struct Arrow {
        QAbstractButton* button = nullptr;
        camera::ViewTurn turn;
    };

    void add(QAbstractButton* button, camera::ViewTurn turn, const QString& name);
    void place() const;
    void refresh(QPoint pointer) const;
    bool wanted(QPoint pointer) const;

    QWidget* m_canvas;
    CameraCommands* m_commands;
    std::vector<Arrow> m_arrows;
};

} // namespace kalve137::app
