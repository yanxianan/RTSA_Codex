#pragma once

#include "core/EnvelopeReducer.h"
#include "core/SpectrumFrame.h"

#include <QImage>
#include <QColor>
#include <QLine>
#include <QPoint>
#include <QRect>
#include <QSize>
#include <QVector>

#include <cstddef>
#include <array>
#include <cstdint>
#include <optional>
#include <vector>

class QPainter;

namespace rtsa {

constexpr std::size_t kSpectrumMarkerCount = 4U;

struct RenderContext {
    ConstSpectrumFramePtr frame;
    QSize widgetSize;
    QRect plotRect;
    double devicePixelRatio = 1.0;
    float referenceLevel = 0.0F;
    float bottomLevel = -140.0F;
    QColor traceColor { 0, 235, 180 };
    int traceWidth = 1;
    bool gridVisible = true;
    int themeIndex = 0;
    QColor customBgColor;
    std::array<std::optional<std::size_t>, kSpectrumMarkerCount> markerBins {};
    std::size_t activeMarkerIndex = 0;
};

struct RasterRenderTiming {
    double geometryMs = 0.0;
    double staticBuildMs = 0.0;
    double staticRestoreMs = 0.0;
    double traceMs = 0.0;
    double totalMs = 0.0;
};

class RasterSpectrumRenderer final {
public:
    void setViewport(const QSize& widgetSize,
                     const QRect& plotRect,
                     double devicePixelRatio = 1.0);
    void setAmplitudeScale(float referenceLevel, float bottomLevel);
    void setAppearance(const QColor& traceColor, int traceWidth,
                       bool gridVisible, int themeIndex,
                       const QColor& customBgColor = QColor());
    void setAppearance(const QColor& traceColor, int traceWidth,
                       bool gridVisible, bool lightTheme);
    void setFrame(ConstSpectrumFramePtr frame);
    void setMarkerBins(
        const std::array<std::optional<std::size_t>, kSpectrumMarkerCount>& markerBins,
        std::size_t activeMarkerIndex);
    void invalidateStaticLayer();
    void resetFrameTimings();

    RenderContext currentContext() const;
    void renderToImage(const RenderContext& ctx, QImage& targetImage);
    void renderToImage(const RenderContext& ctx, QImage& targetImage,
                       std::uint64_t& targetStaticLayerGeneration);

    void paint(QPainter& painter);

    QRect plotRect() const noexcept;
    std::size_t envelopeColumnCount() const noexcept;
    std::optional<std::size_t> markerBin(std::size_t markerIndex) const noexcept;
    std::uint64_t staticLayerGeneration() const noexcept;
    RasterRenderTiming lastTimings() const noexcept;

private:
    void rebuildStaticLayer();
    void rebuildGeometry();
    void restorePlotBackground(QImage& targetImage) const;
    void drawTraceAndMarkers(QPainter& painter);
    int yForAmplitude(float amplitude) const noexcept;
    QString formatFrequency(double frequencyHz) const;
    QString amplitudeUnitText() const;

    QSize widgetSize_;
    QRect plotRect_;
    double devicePixelRatio_ = 1.0;
    QImage staticLayer_;
    bool staticLayerDirty_ = true;
    std::uint64_t staticLayerGeneration_ = 0U;
    float referenceLevel_ = 0.0F;
    float bottomLevel_ = -140.0F;
    QColor traceColor_ { 0, 235, 180 };
    int traceWidth_ = 1;
    bool gridVisible_ = true;
    int themeIndex_ = 0;
    QColor customBgColor_;
    ConstSpectrumFramePtr frame_;
    std::vector<EnvelopeColumn> envelope_;
    QVector<QLine> envelopeLines_;
    QVector<QPoint> peakPolyline_;
    std::array<std::optional<std::size_t>, kSpectrumMarkerCount> markerBins_;
    std::size_t activeMarkerIndex_ = 0;
    RasterRenderTiming lastTimings_;
};

} // namespace rtsa
