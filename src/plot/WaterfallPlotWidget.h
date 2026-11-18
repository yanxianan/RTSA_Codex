#pragma once

#include "core/SpectrumFrame.h"
#include "plot/Colormap.h"
#include "plot/RenderTiming.h"

#include <QElapsedTimer>
#include <QImage>
#include <QPoint>
#include <QRect>
#include <QWidget>

#include <cstddef>
#include <vector>

class QRubberBand;

namespace rtsa {

struct WaterfallRenderDiagnostics {
    TimingSummary ingest;
    TimingSummary paint;
    double lastIngestMilliseconds = 0.0;
    double lastPaintMilliseconds = 0.0;
};

class WaterfallPlotWidget final : public QWidget {
    Q_OBJECT

public:
    explicit WaterfallPlotWidget(QWidget* parent = nullptr);
    ~WaterfallPlotWidget() override = default;

    void addFrame(ConstSpectrumFramePtr frame);
    void setAmplitudeScale(float referenceLevel, float bottomLevel);
    void setColormap(ColormapPreset preset);
    ColormapPreset colormap() const noexcept { return colormapPreset_; }
    void setHistoryDepth(int depth);
    int historyDepth() const noexcept { return historyDepth_; }
    void clear();

    QRect plotRect() const noexcept { return plotRect_; }
    double lastPaintMilliseconds() const noexcept { return lastPaintMilliseconds_; }
    double lastIngestMilliseconds() const noexcept { return lastIngestMilliseconds_; }
    WaterfallRenderDiagnostics renderDiagnostics() const;
    void resetRenderDiagnostics();

signals:
    void spanScaleRequested(double scaleFactor, double anchorFrequencyHz);
    void frequencyPanRequested(double centerShiftHz);
    void frequencyRangeSelected(double startFrequencyHz, double stopFrequencyHz);
    void frequencyRangeResetRequested();

protected:
    bool event(QEvent* event) override;
    void changeEvent(QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;

private:
    QRect calculatePlotRect() const;
    void updatePlotGeometry();
    void resizeImageBuffer(int width, int height);
    void invalidateStaticLayer();
    void rebuildStaticLayer();
    void rebuildColorBarImage();
    void drawAxisText(QPainter& painter);
    void drawGridAndBorder(QPainter& painter);
    void drawWaterfallImage(QPainter& painter, const QRect& dirtyRect);
    void drawColorBar(QPainter& painter);
    QString formatFrequency(double frequencyHz) const;
    QPoint mousePosition(const QMouseEvent* event) const;
    QPoint wheelPosition(const QWheelEvent* event) const;

    QRect plotRect_;
    ConstSpectrumFramePtr latestFrame_;
    QImage bufferImage_;
    int historyDepth_ = 512;
    int bufferWidth_ = 800;
    int headRow_ = 0;
    int rowCount_ = 0;
    std::uint64_t totalFramesAdded_ = 0;
    // --- 显示缓存 -----------------------------------------------------------
    // bufferImage_ 是 2048 行的历史（Indexed8）；每帧把它整体缩放画到控件上
    // 在 A55 上要 20~35 ms（Qt 对索引色的缩放是逐像素查表），足以把 60 FPS
    // 的界面拖到 30 FPS。这里额外维护一张"控件分辨率"的 RGB16 缓存：
    // 每落一个像素行只做一次 memmove + 写一行像素，paint 时 1:1 贴图。
    QImage displayImage_;
    int displayFilledRows_ = 0;
    double pendingRows_ = 0.0;          // 已累积、尚未落成像素行的历史行数
    std::vector<float> pendingPeakDb_;  // 这些行的逐列峰值（保持窄带信号可见）
    bool pendingPeakValid_ = false;
    void rebuildDisplayImage();
    void flushDisplayRow();
    float referenceLevel_ = 0.0F;
    float bottomLevel_ = -140.0F;
    double staticCenterFrequencyHz_ = 1.0e9;
    double staticSpanHz_ = 200.0e6;
    ColormapPreset colormapPreset_ = ColormapPreset::ClassicRainbow;
    QVector<QRgb> colorTable_;
    std::vector<float> columnMaxAmplitudes_;
    QImage colorBarImage_;
    QImage staticLayer_;
    bool staticLayerDirty_ = true;

    QElapsedTimer paintTimer_;
    QElapsedTimer ingestTimer_;
    double lastPaintMilliseconds_ = 0.0;
    double lastIngestMilliseconds_ = 0.0;
    bool lightTheme_ = false;
    RollingTiming ingestTiming_;
    RollingTiming paintTiming_;

    // Mouse drag interaction
    bool dragging_ = false;
    QPoint dragStartPos_;
    bool shiftSelecting_ = false;
    QRubberBand* rubberBand_ = nullptr;
    QPoint rubberBandOrigin_;
};

} // namespace rtsa
