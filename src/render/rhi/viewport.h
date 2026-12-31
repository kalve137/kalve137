// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "camera/camera.h"
#include "render/annotations.h"
#include "render/chunk_set.h"
#include "render/datums.h"
#include "render/graphics_api.h"
#include "render/grid_overlay.h"
#include "render/handles.h"
#include "render/measure.h"
#include "render/outlines.h"
#include "render/pick_id.h"
#include "render/sketches.h"
#include "render/style.h"
#include "render/view_cube.h"
#include "snapshot/body.h"
#include "snapshot/sketch.h"

#include <QEventPoint>
#include <QList>
#include <QPointF>
#include <QRect>
#include <QRectF>
#include <QRhiWidget>
#include <QString>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <vector>

class QLabel;
class QRhiCommandBuffer;
class QRhiRenderTarget;
class QTouchEvent;

namespace kalve137::render {

class RhiBackend;

inline constexpr std::uint64_t kPickChunkIds = std::uint64_t{1} << 48;

struct DeviceProbe {
    bool created = false;
    bool texelFetch = false;
    bool openGl = false;
    bool openGlEs = false;
    int major = 0;
    int minor = 0;
};

enum class StartProblem { None, NoDevice, TooOld };

struct IdPick {
    PickedItem item;
    IdHit hit;
    std::optional<DatumKey> datum;
    std::optional<SketchKey> sketch;
};

StartProblem startProblem(const DeviceProbe& probe);
StartProblem checkStart(GraphicsApi api);
bool canStart(GraphicsApi api);
bool isSoftwareDevice(bool cpuDevice, const QString& name);
QLabel* makeFailureNotice(GraphicsApi api, StartProblem problem, QWidget* parent);

class Viewport : public QRhiWidget {
    Q_OBJECT

public:
    explicit Viewport(GraphicsApi api, QWidget* parent = nullptr);
    ~Viewport() override;
    Viewport(const Viewport&) = delete;
    Viewport& operator=(const Viewport&) = delete;
    Viewport(Viewport&&) = delete;
    Viewport& operator=(Viewport&&) = delete;

    void setViewportStyle(const ViewportStyle& style);
    const ViewportStyle& viewportStyle() const { return m_style; }
    void setGrid(const GridSettings& settings);
    const GridOverlay& grid() const { return m_grid; }
    void setDatums(Datums datums);
    const Datums& datums() const { return m_datums; }
    void setDatumMarks(DatumMarks marks);
    const DatumMarks& datumMarks() const { return m_datumMarks; }
    DatumDraw datumDraw() const;
    void setMarkers(std::vector<MarkerItem> markers);
    const std::vector<MarkerItem>& markers() const { return m_markers; }
    void setVertexMarks(std::vector<MarkerItem> marks);
    const std::vector<MarkerItem>& vertexMarks() const { return m_vertexMarks; }
    void setOrbitPivot(std::optional<camera::Vec3> pivot);
    const std::optional<camera::Vec3>& orbitPivot() const { return m_orbitPivot; }
    MarkerDraw markerDraw() const;
    std::optional<camera::Box> fitBounds(double emptyHalfSize) const;
    void setScene(snapshot::Scene scene);
    const snapshot::Scene& scene() const { return m_scene; }
    void setPickScene(std::optional<snapshot::Scene> scene);
    const snapshot::Scene& pickScene() const { return m_pickScene ? *m_pickScene : m_scene; }
    const std::optional<camera::Box>& sceneBounds() const { return m_bounds; }
    void setSketches(std::vector<snapshot::Sketch> sketches);
    const std::vector<snapshot::Sketch>& sketches() const { return m_sketches; }
    void setSketchLook(SketchLook look);
    const SketchLook& sketchLook() const { return m_sketchLook; }
    void setSketchMarks(SketchMarks marks);
    const SketchGeometry& sketchGeometry() const { return m_sketchGeometry; }
    SketchDraw sketchDraw() const;
    void setActiveSketch(ActiveSketch sketch);
    const ActiveSketch& activeSketch() const { return m_activeSketch; }
    void setSketchPreview(SketchPreview preview);
    const SketchPreview& sketchPreview() const { return m_sketchPreview; }
    ActiveSketchDraw activeSketchDraw() const;
    void setAnnotations(Annotations annotations);
    const Annotations& annotations() const { return m_annotations; }
    AnnotationDraw annotationDraw() const;
    void setHandles(std::vector<HandleItem> handles);
    const std::vector<HandleItem>& handles() const { return m_handles; }
    HandleDraw handleDraw() const;
    void setMeasure(MeasureItems measure);
    const MeasureItems& measure() const { return m_measure; }
    void setOutlines(std::vector<OutlineItem> outlines);
    const std::vector<OutlineItem>& outlines() const { return m_outlines; }
    void setPreviewEdges(std::vector<OutlineItem> edges);
    const std::vector<OutlineItem>& previewEdges() const { return m_previewEdges; }
    void setViewCube(const std::optional<ViewCubeStyle>& style);
    const std::optional<ViewCubeStyle>& viewCube() const { return m_cubeStyle; }
    void setNavBarArea(const QRectF& area);
    QRectF viewCubeRect() const;
    bool isOverViewCube(QPointF position) const { return viewCubeFacetAt(position).has_value(); }
    bool tapViewCube(QPointF position);
    void setViewCubeHoverPaused(bool paused);
    ViewCubeDraw viewCubeDraw() const;
    void setTextFamily(const QString& family);
    void setHighlight(Highlight highlight);
    void setHover(std::set<PickedItem> hovered, std::set<PickedItem> hoveredOutline,
                  std::set<std::pair<int, int>> tinted = {});
    void setCamera(const camera::Camera& camera);
    const camera::Camera& camera() const { return m_camera; }
    void setLeftButtonCaptured(bool captured) { m_leftCaptured = captured; }
    bool isLeftButtonCaptured() const { return m_leftCaptured; }
    camera::Viewport viewport() const;
    Frame frame() const;

    bool isReady() const { return m_ready; }
    bool hasFailed() const { return m_failure != Failure::None; }
    QString backendName() const { return m_backend; }
    QString deviceName() const { return m_device; }
    bool isSoftware() const { return m_software; }
    const ChunkSet& chunks() const { return m_chunks; }
    const RhiBackend* backend() const { return m_bodies.get(); }
    std::optional<double> benchFrame();
    double lastUpdateMs() const { return m_updateMs; }
    std::optional<IdImage> readIds(const QRect& deviceRect, const IdStyle& style = {});
    std::optional<IdPick> pickAt(QPointF position, const PickKinds& kinds, const IdStyle& style = {});
    std::optional<camera::Vec3> pointOf(int x, int y, float depth, DepthReach reach) const;
    std::optional<camera::Vec3> surfaceAt(int x, int y);
    std::optional<std::vector<PickedItem>> itemsIn(const QRect& deviceRect, bool whole, const PickKinds& kinds,
                                                   const IdStyle& style = {});
    std::uint64_t idPasses() const { return m_idPasses; }

signals:
    void ready();
    void deviceChanged();
    void resized();
    void sceneChanged();
    void cameraChanged();
    void mouseLeft();
    void mousePressed(QPointF position, Qt::MouseButton button, Qt::MouseButtons buttons,
                      Qt::KeyboardModifiers modifiers);
    void mouseReleased(QPointF position, Qt::MouseButton button, Qt::MouseButtons buttons,
                       Qt::KeyboardModifiers modifiers);
    void mouseMoved(QPointF position, Qt::MouseButtons buttons, Qt::KeyboardModifiers modifiers);
    void wheelTurned(QPointF position, double notches);
    void touched(const QList<QEventPoint>& points);
    void touchCanceled();
    void capturedPress(QPointF position, Qt::KeyboardModifiers modifiers);
    void capturedRelease(QPointF position);
    void capturedDoubleClick(QPointF position);
    void viewCubePressed();
    void viewCubeClicked(camera::Vec3 back);

protected:
    void initialize(QRhiCommandBuffer* buffer) override;
    void render(QRhiCommandBuffer* buffer) override;
    void releaseResources() override;
    void resizeEvent(QResizeEvent* event) override;
    bool event(QEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    struct IdTargets;
    enum class Failure { None, Device, Memory };
    struct CubePress {
        CubeView view;
        std::optional<std::size_t> facet;
        bool held = true;
    };

    void updateChunks();
    const ChunkSet& pickChunks() const { return m_pickScene ? m_pickChunks : m_chunks; }
    void refreshBounds();
    void refreshDatums();
    void refreshMarkers();
    void refreshPreview();
    std::optional<camera::Box> activeBounds() const;
    void refreshSketches();
    void refreshAnnotations();
    void refreshHandles();
    void refreshActiveFill();
    void refreshActiveSketch();
    void refreshViewCube();
    CubeView shownViewCube() const;
    std::optional<std::size_t> viewCubeFacetAt(QPointF position) const;
    bool hoverViewCube(std::optional<QPointF> pointer);
    bool pressViewCube(QPointF position, bool again);
    bool releaseViewCube(QPointF position);
    Qt::MouseButtons buttonsPastViewCube(Qt::MouseButtons buttons) const;
    void record(QRhiCommandBuffer* buffer, QRhiRenderTarget* target);
    bool ensureIdTargets(QSize size);
    QRhiTexture* resolvedTexture() const;
    void createBackend();
    void setTargets();
    void fail(Failure failure);
    void recover();
    void retry();
    void placeMessage();
    bool takesTouch(const QTouchEvent& event) const;
    bool fromTouch(const QMouseEvent& event) const;

    GraphicsApi m_api;
    ViewportStyle m_style;
    snapshot::Scene m_scene;
    std::optional<camera::Box> m_bounds;
    std::vector<snapshot::Sketch> m_sketches;
    std::optional<camera::Box> m_sketchBounds;
    SketchLook m_sketchLook;
    SketchMarks m_sketchMarks;
    SketchGeometry m_sketchGeometry;
    std::uint64_t m_sketchRevision = 0;
    ActiveSketch m_activeSketch;
    std::optional<camera::Box> m_activeBounds;
    std::vector<OverlayVertex> m_activeFill;
    std::uint64_t m_activeFillRevision = 0;
    ActiveGeometry m_activeGeometry;
    std::uint64_t m_activeRevision = 0;
    SketchPreview m_sketchPreview;
    std::optional<camera::Box> m_previewBounds;
    std::vector<DatumLine> m_previewLines;
    std::uint64_t m_previewRevision = 0;
    camera::Camera m_camera;
    GridOverlay m_grid;
    Datums m_datums;
    DatumMarks m_datumMarks;
    DatumGeometry m_datumGeometry;
    std::uint64_t m_datumRevision = 0;
    std::vector<MarkerItem> m_markers;
    std::vector<MarkerItem> m_vertexMarks;
    std::optional<camera::Vec3> m_orbitPivot;
    std::vector<Marker> m_markerGeometry;
    std::uint64_t m_markerRevision = 0;
    Annotations m_annotations;
    PlacedAnnotations m_placedAnnotations;
    std::uint64_t m_annotationRevision = 0;
    std::vector<HandleItem> m_handles;
    HandleGeometry m_handleGeometry;
    std::uint64_t m_handleRevision = 0;
    MeasureItems m_measure;
    std::vector<OutlineItem> m_outlines;
    std::vector<OutlineItem> m_previewEdges;
    std::optional<ViewCubeStyle> m_cubeStyle;
    std::optional<ScreenBox> m_navBar;
    std::optional<QPointF> m_cubePointer;
    std::optional<std::size_t> m_cubeHovered;
    std::optional<CubePress> m_cubePress;
    bool m_cubeHoverPaused = false;
    ViewCubeGeometry m_cubeGeometry;
    std::uint64_t m_cubeRevision = 0;
    QString m_textFamily = QStringLiteral("Roboto");
    ChunkSet m_chunks;
    std::optional<snapshot::Scene> m_pickScene;
    ChunkSet m_pickChunks{ChunkSet::kDefaultVertexBudget, kPickChunkIds};
    std::unique_ptr<RhiBackend> m_bodies;
    std::unique_ptr<IdTargets> m_ids;
    IdStyle m_idStyle;
    bool m_idsFresh = false;
    bool m_idsFailed = false;
    bool m_idsWarm = false;
    std::uint64_t m_idPasses = 0;
    QString m_backend;
    QString m_device;
    QLabel* m_message = nullptr;
    double m_updateMs = 0.0;
    bool m_software = false;
    bool m_ready = false;
    Failure m_failure = Failure::None;
    bool m_blocked = false;
    bool m_leftCaptured = false;
    bool m_overCube = false;
    bool m_touchSeen = false;
};

} // namespace kalve137::render
