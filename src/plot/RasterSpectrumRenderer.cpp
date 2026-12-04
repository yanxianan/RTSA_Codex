#include "plot/RasterSpectrumRenderer.h"

#include "core/AmplitudeUnits.h"
#include "core/FrequencyMapper.h"

#include <QColor>
#include <QElapsedTimer>
#include <QFontMetrics>
#include <QPainter>
#include <QPen>
#include <QString>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace rtsa {

void RasterSpectrumRenderer::setViewport(const QSize& widgetSize,
                                         const QRect& plotRect,
                                         const double devicePixelRatio)
{
    const double safeDpr = (std::isfinite(devicePixelRatio) && devicePixelRatio >= 1.0)
        ? std::min(devicePixelRatio, 4.0)
        : 1.0;
    if (widgetSize_ == widgetSize && plotRect_ == plotRect
        && std::abs(devicePixelRatio_ - safeDpr) < 1.0e-3) {
        return;
    }
    widgetSize_ = widgetSize;
    plotRect_ = plotRect;
    devicePixelRatio_ = safeDpr;
    staticLayerDirty_ = true;
    rebuildGeometry();
}

void RasterSpectrumRenderer::setAmplitudeScale(const float referenceLevel,
                                               const float bottomLevel)
{
    const float safeBottom = std::min(bottomLevel, referenceLevel - 1.0F);
    if (referenceLevel_ == referenceLevel && bottomLevel_ == safeBottom) {
        return;
    }
    referenceLevel_ = referenceLevel;
    bottomLevel_ = safeBottom;
    staticLayerDirty_ = true;
    rebuildGeometry();
}

void RasterSpectrumRenderer::setAppearance(const QColor& traceColor,
                                           const int traceWidth,
                                           const bool gridVisible,
                                           const int themeIndex,
                                           const QColor& customBgColor)
{
    const QColor safeColor = traceColor.isValid() ? traceColor : QColor(0, 235, 180);
    const int safeWidth = std::clamp(traceWidth, 1, 4);
    if (traceColor_ == safeColor && traceWidth_ == safeWidth
        && gridVisible_ == gridVisible && themeIndex_ == themeIndex
        && customBgColor_ == customBgColor) {
        return;
    }
    traceColor_ = safeColor;
    traceWidth_ = safeWidth;
    gridVisible_ = gridVisible;
    themeIndex_ = themeIndex;
    customBgColor_ = customBgColor;
    staticLayerDirty_ = true;
}

void RasterSpectrumRenderer::setAppearance(const QColor& traceColor,
                                           const int traceWidth,
                                           const bool gridVisible,
                                           const bool lightTheme)
{
    setAppearance(traceColor, traceWidth, gridVisible, lightTheme ? 1 : 0, QColor());
}

void RasterSpectrumRenderer::setFrame(ConstSpectrumFramePtr frame)
{
    const bool samePublication =
        frame_ && frame
        && frame->metadata.publicationSequence != 0U
        && frame_->metadata.publicationSequence == frame->metadata.publicationSequence
        && frame_->metadata.configurationEpoch == frame->metadata.configurationEpoch;
    if (frame_ && frame
        && (frame_.get() == frame.get() || samePublication)) {
        return;
    }

    const bool axesChanged = !frame_ || !frame
        || frame_->metadata.centerFrequencyHz != frame->metadata.centerFrequencyHz
        || frame_->metadata.spanHz != frame->metadata.spanHz
        || frame_->metadata.rbwHz != frame->metadata.rbwHz
        || frame_->metadata.binCount != frame->metadata.binCount
        || frame_->metadata.unit != frame->metadata.unit
        || frame_->metadata.calibrated != frame->metadata.calibrated;
    frame_ = std::move(frame);
    if (axesChanged) {
        staticLayerDirty_ = true;
    }
    rebuildGeometry();
}

void RasterSpectrumRenderer::setMarkerBins(
    const std::array<std::optional<std::size_t>, kSpectrumMarkerCount>& markerBins,
    const std::size_t activeMarkerIndex)
{
    markerBins_ = markerBins;
    activeMarkerIndex_ = std::min(activeMarkerIndex, kSpectrumMarkerCount - 1U);
}

void RasterSpectrumRenderer::invalidateStaticLayer()
{
    staticLayerDirty_ = true;
}

void RasterSpectrumRenderer::resetFrameTimings()
{
    lastTimings_ = {};
}

RenderContext RasterSpectrumRenderer::currentContext() const
{
    RenderContext ctx;
    ctx.frame = frame_;
    ctx.widgetSize = widgetSize_;
    ctx.plotRect = plotRect_;
    ctx.devicePixelRatio = devicePixelRatio_;
    ctx.referenceLevel = referenceLevel_;
    ctx.bottomLevel = bottomLevel_;
    ctx.traceColor = traceColor_;
    ctx.traceWidth = traceWidth_;
    ctx.gridVisible = gridVisible_;
    ctx.themeIndex = themeIndex_;
    ctx.customBgColor = customBgColor_;
    ctx.markerBins = markerBins_;
    ctx.activeMarkerIndex = activeMarkerIndex_;
    return ctx;
}

void RasterSpectrumRenderer::renderToImage(const RenderContext& ctx, QImage& targetImage)
{
    std::uint64_t targetStaticLayerGeneration = 0U;
    renderToImage(ctx, targetImage, targetStaticLayerGeneration);
}

void RasterSpectrumRenderer::renderToImage(
    const RenderContext& ctx,
    QImage& targetImage,
    std::uint64_t& targetStaticLayerGeneration)
{
    resetFrameTimings();
    QElapsedTimer totalTimer;
    totalTimer.start();

    setViewport(ctx.widgetSize, ctx.plotRect, ctx.devicePixelRatio);
    setAmplitudeScale(ctx.referenceLevel, ctx.bottomLevel);
    setAppearance(ctx.traceColor, ctx.traceWidth, ctx.gridVisible, ctx.themeIndex, ctx.customBgColor);
    setFrame(ctx.frame);
    setMarkerBins(ctx.markerBins, ctx.activeMarkerIndex);

    if (staticLayerDirty_) {
        QElapsedTimer staticBuildTimer;
        staticBuildTimer.start();
        rebuildStaticLayer();
        lastTimings_.staticBuildMs +=
            static_cast<double>(staticBuildTimer.nsecsElapsed()) / 1.0e6;
    }

    if (staticLayer_.isNull()) {
        targetImage = QImage();
        targetStaticLayerGeneration = 0U;
        lastTimings_.totalMs = static_cast<double>(totalTimer.nsecsElapsed()) / 1.0e6;
        return;
    }

    QElapsedTimer staticRestoreTimer;
    staticRestoreTimer.start();
    const bool fullStaticRestore =
        targetImage.size() != staticLayer_.size()
        || targetImage.format() != staticLayer_.format()
        || std::abs(targetImage.devicePixelRatio() - staticLayer_.devicePixelRatio()) > 1.0e-3
        || targetStaticLayerGeneration != staticLayerGeneration_;
    if (fullStaticRestore) {
        targetImage = staticLayer_.copy();
        targetStaticLayerGeneration = staticLayerGeneration_;
    } else {
        restorePlotBackground(targetImage);
    }
    lastTimings_.staticRestoreMs +=
        static_cast<double>(staticRestoreTimer.nsecsElapsed()) / 1.0e6;

    QElapsedTimer traceTimer;
    traceTimer.start();
    QPainter painter(&targetImage);
    drawTraceAndMarkers(painter);
    painter.end();
    lastTimings_.traceMs +=
        static_cast<double>(traceTimer.nsecsElapsed()) / 1.0e6;
    lastTimings_.totalMs = static_cast<double>(totalTimer.nsecsElapsed()) / 1.0e6;
}

void RasterSpectrumRenderer::paint(QPainter& painter)
{
    QElapsedTimer totalTimer;
    totalTimer.start();
    lastTimings_.staticBuildMs = 0.0;
    lastTimings_.staticRestoreMs = 0.0;

    if (staticLayerDirty_) {
        QElapsedTimer staticBuildTimer;
        staticBuildTimer.start();
        rebuildStaticLayer();
        lastTimings_.staticBuildMs +=
            static_cast<double>(staticBuildTimer.nsecsElapsed()) / 1.0e6;
    }

    if (!staticLayer_.isNull()) {
        painter.drawImage(QPoint(0, 0), staticLayer_);
    }

    QElapsedTimer traceTimer;
    traceTimer.start();
    drawTraceAndMarkers(painter);
    lastTimings_.traceMs =
        static_cast<double>(traceTimer.nsecsElapsed()) / 1.0e6;
    lastTimings_.totalMs = static_cast<double>(totalTimer.nsecsElapsed()) / 1.0e6;
}

void RasterSpectrumRenderer::drawTraceAndMarkers(QPainter& painter)
{
    painter.save();
    painter.setClipRect(plotRect_);
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    if (peakPolyline_.size() > 1) {
        QPen tracePen(traceColor_);
        tracePen.setWidth(traceWidth_);
        painter.setPen(tracePen);
        painter.drawPolyline(peakPolyline_.constData(), peakPolyline_.size());
    }

    if (frame_ && frame_->binCount() > 0U && plotRect_.width() > 10 && plotRect_.height() > 10) {
        const std::array<QColor, kSpectrumMarkerCount> colors {
            QColor(255, 213, 79),  // M1: 琥珀金黄 (Amber Yellow)
            QColor(0, 229, 255),   // M2: 科技青蓝 (Electric Cyan)
            QColor(255, 64, 129),  // M3: 荧光洋红 (Neon Magenta)
            QColor(0, 230, 118)    // M4: 明亮翠绿 (Bright Green)
        };
        const QFont originalFont = painter.font();

        const int minY = std::min(plotRect_.top(), plotRect_.bottom());
        const int maxY = std::max(plotRect_.top(), plotRect_.bottom());

        for (std::size_t markerIndex = 0; markerIndex < markerBins_.size(); ++markerIndex) {
            if (!markerBins_[markerIndex]) {
                continue;
            }
            const std::size_t bin = std::min(
                *markerBins_[markerIndex], frame_->binCount() - 1U);
            const double ratio = frame_->binCount() > 1
                ? static_cast<double>(bin) / static_cast<double>(frame_->binCount() - 1U)
                : 0.0;
            const int x = plotRect_.left() + static_cast<int>(std::lround(
                ratio * static_cast<double>(plotRect_.width() - 1)));
            const float rawAmp = frame_->binDb(bin);
            const float safeAmp = std::isfinite(rawAmp) ? rawAmp : bottomLevel_;
            const int y = std::clamp(yForAmplitude(safeAmp), minY, maxY);
            const bool active = markerIndex == activeMarkerIndex_;
            const QColor markerColor = colors[markerIndex];

            // 1. 工业级微弱垂直虚线标尺 (仅从采样点向下落到X轴，不横跨整个屏幕，不遮挡其他信号)
            if (active) {
                QPen guidePen(QColor(markerColor.red(), markerColor.green(), markerColor.blue(), 100), 1, Qt::DotLine);
                painter.setPen(guidePen);
                painter.drawLine(x, y, x, plotRect_.bottom());
            }

            // 2. 曲线峰值倒三角标 (Inverted Triangle Badge ▼) 精准锚定在 (x, y)
            constexpr int kTriHalfWidth = 5;
            constexpr int kTriHeight = 8;
            QPolygonF triangle;
            triangle << QPointF(x, y)
                     << QPointF(x - kTriHalfWidth, y - kTriHeight)
                     << QPointF(x + kTriHalfWidth, y - kTriHeight);

            painter.setBrush(active ? markerColor : QColor(markerColor.red(), markerColor.green(), markerColor.blue(), 140));
            painter.setPen(QPen(active ? Qt::white : markerColor.darker(130), 1.0));
            painter.drawPolygon(triangle);

            // 3. 紧凑型编号标签 (例如 M1 / M2)，位于倒三角上方
            const QString tag = QStringLiteral("M%1").arg(markerIndex + 1U);
            QFont tagFont = originalFont;
            tagFont.setPixelSize(9);
            tagFont.setBold(active);
            painter.setFont(tagFont);

            const int tagW = 20;
            const int tagH = 12;
            int tagY = y - kTriHeight - tagH - 1;
            if (tagY < plotRect_.top() + 2) {
                tagY = y + 4; // 若靠近绘图区顶部则放置在顶点下方
            }
            const int minTagX = plotRect_.left() + 2;
            const int maxTagX = std::max(minTagX, plotRect_.right() - tagW - 2);
            const int tagX = std::clamp(x - tagW / 2, minTagX, maxTagX);
            const QRect tagRect(tagX, tagY, tagW, tagH);

            painter.fillRect(tagRect, QColor(10, 15, 22, active ? 230 : 180));
            painter.setPen(QPen(active ? markerColor : markerColor.darker(110), 1));
            painter.drawRect(tagRect);
            painter.setPen(active ? Qt::white : markerColor);
            painter.drawText(tagRect, Qt::AlignCenter, tag);
        }
        painter.setFont(originalFont);
    }

    painter.restore();
}

QRect RasterSpectrumRenderer::plotRect() const noexcept
{
    return plotRect_;
}

std::size_t RasterSpectrumRenderer::envelopeColumnCount() const noexcept
{
    return envelope_.size();
}

std::optional<std::size_t> RasterSpectrumRenderer::markerBin(
    const std::size_t markerIndex) const noexcept
{
    return markerIndex < markerBins_.size()
        ? markerBins_[markerIndex] : std::optional<std::size_t> {};
}

std::uint64_t RasterSpectrumRenderer::staticLayerGeneration() const noexcept
{
    return staticLayerGeneration_;
}

RasterRenderTiming RasterSpectrumRenderer::lastTimings() const noexcept
{
    return lastTimings_;
}

void RasterSpectrumRenderer::rebuildStaticLayer()
{
    staticLayerDirty_ = false;
    ++staticLayerGeneration_;
    if (widgetSize_.isEmpty()) {
        staticLayer_ = QImage();
        return;
    }

    const QSize physSize(
        std::max(1, static_cast<int>(std::lround(static_cast<double>(widgetSize_.width()) * devicePixelRatio_))),
        std::max(1, static_cast<int>(std::lround(static_cast<double>(widgetSize_.height()) * devicePixelRatio_))));
    staticLayer_ = QImage(physSize, QImage::Format_RGB16);
    staticLayer_.setDevicePixelRatio(devicePixelRatio_);
    QColor windowColor;
    QColor plotColor;
    QColor gridColor;
    QColor majorGridColor;
    QColor borderColor;
    QColor textColor;
    QColor accentTextColor;
    QColor hudBgColor;

    switch (themeIndex_) {
    case 1: // 明亮浅色 (High Contrast Light)
        windowColor = QColor(232, 236, 240);
        plotColor = QColor(250, 252, 253);
        gridColor = QColor(206, 214, 222);
        majorGridColor = QColor(168, 179, 190);
        borderColor = QColor(102, 114, 126);
        textColor = QColor(35, 42, 48);
        accentTextColor = QColor(8, 118, 148);
        hudBgColor = QColor(220, 227, 235);
        break;
    case 2: // 深海科技 (Deep Navy)
        windowColor = QColor(11, 25, 40);
        plotColor = QColor(6, 15, 25);
        gridColor = QColor(23, 52, 82);
        majorGridColor = QColor(36, 78, 118);
        borderColor = QColor(0, 184, 212);
        textColor = QColor(148, 216, 250);
        accentTextColor = QColor(34, 211, 238);
        hudBgColor = QColor(14, 33, 52);
        break;
    case 3: // 复古纯黑 (Pitch Black / OLED)
        windowColor = QColor(8, 10, 12);
        plotColor = QColor(0, 0, 0);
        gridColor = QColor(32, 36, 40);
        majorGridColor = QColor(54, 60, 66);
        borderColor = QColor(72, 80, 88);
        textColor = QColor(0, 230, 118);
        accentTextColor = QColor(105, 240, 174);
        hudBgColor = QColor(16, 18, 20);
        break;
    case 4: // 自定义背景颜色 (Custom Background)
        if (customBgColor_.isValid()) {
            plotColor = customBgColor_;
            const int l = customBgColor_.lightness();
            if (l >= 128) {
                windowColor = customBgColor_.darker(108);
                gridColor = customBgColor_.darker(120);
                majorGridColor = customBgColor_.darker(140);
                borderColor = customBgColor_.darker(160);
                textColor = QColor(25, 30, 35);
                accentTextColor = QColor(8, 118, 148);
                hudBgColor = customBgColor_.darker(114);
            } else {
                windowColor = customBgColor_.lighter(130);
                gridColor = customBgColor_.lighter(170);
                majorGridColor = customBgColor_.lighter(215);
                borderColor = customBgColor_.lighter(240);
                textColor = QColor(210, 224, 236);
                accentTextColor = QColor(56, 189, 248);
                hudBgColor = customBgColor_.lighter(145);
            }
        } else {
            windowColor = QColor(14, 20, 28);
            plotColor = QColor(5, 10, 16);
            gridColor = QColor(33, 47, 62);
            majorGridColor = QColor(50, 72, 94);
            borderColor = QColor(56, 78, 100);
            textColor = QColor(162, 182, 202);
            accentTextColor = QColor(56, 189, 248);
            hudBgColor = QColor(19, 27, 38);
        }
        break;
    case 0: // 经典深黑 (Classic Dark - Keysight/R&S Instrument Style)
    default:
        windowColor = QColor(14, 20, 28);
        plotColor = QColor(5, 10, 16);
        gridColor = QColor(33, 47, 62);
        majorGridColor = QColor(50, 72, 94);
        borderColor = QColor(56, 78, 100);
        textColor = QColor(162, 182, 202);
        accentTextColor = QColor(56, 189, 248);
        hudBgColor = QColor(19, 27, 38);
        break;
    }

    staticLayer_.fill(windowColor);
    QPainter painter(&staticLayer_);
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    painter.fillRect(plotRect_, plotColor);

    constexpr int divisions = 10;
    if (gridVisible_) {
        const QPen minorPen(gridColor, 1, Qt::DotLine);
        const QPen majorPen(majorGridColor, 1, Qt::DashLine);
        for (int division = 1; division < divisions; ++division) {
            const int x = plotRect_.left() + division * plotRect_.width() / divisions;
            const int y = plotRect_.top() + division * plotRect_.height() / divisions;
            painter.setPen(division == divisions / 2 ? majorPen : minorPen);
            painter.drawLine(x, plotRect_.top() + 1, x, plotRect_.bottom() - 1);
            painter.drawLine(plotRect_.left() + 1, y, plotRect_.right() - 1, y);
        }
    }

    // Crisp instrument frame + external precision tick marks
    painter.setPen(QPen(borderColor, 1));
    painter.drawRect(plotRect_);
    for (int division = 0; division <= divisions; ++division) {
        const int x = plotRect_.left() + division * plotRect_.width() / divisions;
        const int y = plotRect_.top() + division * plotRect_.height() / divisions;
        painter.drawLine(plotRect_.left() - 3, y, plotRect_.left(), y);
        if (division % 2 == 0) {
            painter.drawLine(x, plotRect_.bottom(), x, plotRect_.bottom() + 4);
        } else {
            painter.drawLine(x, plotRect_.bottom(), x, plotRect_.bottom() + 2);
        }
    }

    QFont axisFont = painter.font();
    axisFont.setPointSize(8);
    painter.setFont(axisFont);
    painter.setPen(textColor);

    const QFontMetrics metrics(axisFont);
    for (int division = 0; division <= divisions; ++division) {
        const float amplitude = referenceLevel_
            - static_cast<float>(division) * (referenceLevel_ - bottomLevel_) / divisions;
        const int y = plotRect_.top() + division * plotRect_.height() / divisions;
        const QString label = QStringLiteral("%1").arg(amplitude, 0, 'f', 0);
        painter.drawText(QRect(2, y - metrics.height() / 2, plotRect_.left() - 9, metrics.height()),
                         Qt::AlignRight | Qt::AlignVCenter,
                         label);
    }

    if (frame_) {
        const double startHz = frame_->startFrequencyHz();
        const double stopHz = frame_->stopFrequencyHz();
        for (int division = 0; division <= divisions; division += 2) {
            const double frequency = startHz
                + (stopHz - startHz) * static_cast<double>(division) / divisions;
            const int x = plotRect_.left() + division * plotRect_.width() / divisions;
            const QString label = formatFrequency(frequency);
            const int width = metrics.horizontalAdvance(label) + 6;
            const int minX = 2;
            const int maxX = std::max(minX, widgetSize_.width() - width - 2);
            const int drawX = std::clamp(x - width / 2, minX, maxX);
            painter.drawText(QRect(drawX,
                                   plotRect_.bottom() + 7,
                                   width,
                                   metrics.height()),
                             Qt::AlignCenter,
                             label);
        }

        // Top instrument HUD strip flush with plot top border (drawn into staticLayer_, 0 runtime cost)
        const int hudTop = 4;
        const int hudH = std::max(18, plotRect_.top() - hudTop);
        const QRect hudRect(plotRect_.left(), hudTop, plotRect_.width(), hudH);
        painter.fillRect(hudRect, hudBgColor);
        painter.setPen(QPen(borderColor, 1));
        painter.drawRect(hudRect);

        QFont hudKeyFont = axisFont;
        hudKeyFont.setPointSize(8);
        hudKeyFont.setBold(true);
        QFont hudValFont = axisFont;
        hudValFont.setPointSize(9);
        hudValFont.setBold(false);
        const QFontMetrics keyMetrics(hudKeyFont);
        const QFontMetrics valMetrics(hudValFont);

        // Right-side CAL / UNCAL badge pill
        const bool isCal = frame_->metadata.calibrated;
        const QString badgeText = isCal ? QStringLiteral("CAL") : QStringLiteral("UNCAL");
        const int badgeW = keyMetrics.horizontalAdvance(badgeText) + 12;
        const QRect badgeRect(hudRect.right() - badgeW - 4,
                              hudRect.top() + 3,
                              badgeW,
                              std::max(12, hudRect.height() - 6));
        const QColor badgeBg = isCal ? QColor(6, 78, 59) : QColor(66, 38, 12);
        const QColor badgeBorder = isCal ? QColor(0, 229, 176) : QColor(245, 158, 11);
        const QColor badgeFg = isCal ? QColor(110, 245, 208) : QColor(253, 210, 120);
        painter.fillRect(badgeRect, badgeBg);
        painter.setPen(QPen(badgeBorder, 1));
        painter.drawRect(badgeRect);
        painter.setFont(hudKeyFont);
        painter.setPen(badgeFg);
        painter.drawText(badgeRect, Qt::AlignCenter, badgeText);

        // Left-to-right instrument readout pairs: CF | SPAN | RBW | REF | PTS
        int cursorX = hudRect.left() + 8;
        const int maxCursorX = badgeRect.left() - 8;
        auto drawHudPair = [&](const QString& key, const QString& val) {
            const int keyW = keyMetrics.horizontalAdvance(key) + 5;
            const int valW = valMetrics.horizontalAdvance(val) + 14;
            if (cursorX + keyW + valW > maxCursorX) {
                return;
            }
            painter.setFont(hudKeyFont);
            painter.setPen(accentTextColor);
            painter.drawText(QRect(cursorX, hudRect.top(), keyW, hudRect.height()),
                             Qt::AlignLeft | Qt::AlignVCenter, key);
            cursorX += keyW;
            painter.setFont(hudValFont);
            painter.setPen(themeIndex_ == 1 ? QColor(20, 28, 36) : QColor(240, 246, 252));
            painter.drawText(QRect(cursorX, hudRect.top(), valW, hudRect.height()),
                             Qt::AlignLeft | Qt::AlignVCenter, val);
            cursorX += valW;
        };

        drawHudPair(QStringLiteral("CF"), formatFrequency(frame_->metadata.centerFrequencyHz));
        drawHudPair(QStringLiteral("SPAN"), formatFrequency(frame_->metadata.spanHz));
        if (frame_->metadata.rbwHz > 0.0) {
            drawHudPair(QStringLiteral("RBW"), formatFrequency(frame_->metadata.rbwHz));
        }
        drawHudPair(QStringLiteral("REF"),
                    QStringLiteral("%1 %2")
                        .arg(referenceLevel_, 0, 'f', 1)
                        .arg(QString::fromLatin1(amplitudeUnitSymbol(frame_->metadata.unit))));
        if (frame_->metadata.binCount > 0U) {
            drawHudPair(QStringLiteral("PTS"), QString::number(frame_->metadata.binCount));
        }

        painter.setFont(axisFont);
        painter.setPen(textColor);
    }

    painter.save();
    painter.translate(10, plotRect_.center().y());
    painter.rotate(-90.0);
    painter.drawText(QRect(-plotRect_.height() / 2, 0, plotRect_.height(), metrics.height()),
                     Qt::AlignCenter,
                     amplitudeUnitText());
    painter.restore();
}

void RasterSpectrumRenderer::restorePlotBackground(QImage& targetImage) const
{
    if (targetImage.format() != QImage::Format_RGB16
        || staticLayer_.format() != targetImage.format()
        || targetImage.size() != staticLayer_.size()) {
        return;
    }

    const int physLeft = static_cast<int>(std::floor(static_cast<double>(plotRect_.left()) * devicePixelRatio_));
    const int physTop = static_cast<int>(std::floor(static_cast<double>(plotRect_.top()) * devicePixelRatio_));
    const int physRight = static_cast<int>(std::ceil(static_cast<double>(plotRect_.right() + 1) * devicePixelRatio_)) - 1;
    const int physBottom = static_cast<int>(std::ceil(static_cast<double>(plotRect_.bottom() + 1) * devicePixelRatio_)) - 1;
    const QRect physPlotRect(QPoint(physLeft, physTop), QPoint(physRight, physBottom));
    const QRect restoreRect = physPlotRect.intersected(targetImage.rect());
    if (restoreRect.isEmpty()) {
        return;
    }

    const int bytesPerPixel = 2;
    const int copyBytes = restoreRect.width() * bytesPerPixel;
    for (int y = restoreRect.top(); y <= restoreRect.bottom(); ++y) {
        const uchar* source = staticLayer_.constScanLine(y)
            + restoreRect.left() * bytesPerPixel;
        uchar* destination = targetImage.scanLine(y)
            + restoreRect.left() * bytesPerPixel;
        std::memcpy(destination, source, static_cast<std::size_t>(copyBytes));
    }
}

void RasterSpectrumRenderer::rebuildGeometry()
{
    QElapsedTimer geometryTimer;
    geometryTimer.start();
    envelope_.clear();
    envelopeLines_.clear();
    peakPolyline_.clear();

    if (!frame_ || !frame_->isConsistent() || plotRect_.width() <= 0 || plotRect_.height() <= 0) {
        lastTimings_.geometryMs +=
            static_cast<double>(geometryTimer.nsecsElapsed()) / 1.0e6;
        return;
    }

    if (frame_->usesLogBins()) {
        EnvelopeReducer::reduce(frame_->logBins.data(),
                                frame_->logBins.size(),
                                static_cast<std::size_t>(plotRect_.width()),
                                envelope_,
                                frame_->totalOffsetDb());
    } else {
        EnvelopeReducer::reduce(frame_->bins.data(),
                                frame_->bins.size(),
                                static_cast<std::size_t>(plotRect_.width()),
                                envelope_);
    }
    peakPolyline_.reserve(static_cast<int>(envelope_.size()));

    const double horizontalScale = envelope_.size() > 1U
        ? static_cast<double>(plotRect_.width() - 1)
            / static_cast<double>(envelope_.size() - 1U)
        : 0.0;
    for (std::size_t column = 0; column < envelope_.size(); ++column) {
        const auto& value = envelope_[column];
        if (!value.valid) {
            continue;
        }
        const int x = plotRect_.left()
            + static_cast<int>(std::lround(static_cast<double>(column) * horizontalScale));
        const int topY = yForAmplitude(value.maximum);
        // envelopeLines_.append(QLine(x, topY, x, bottomY));
        peakPolyline_.append(QPoint(x, topY));
    }
    lastTimings_.geometryMs +=
        static_cast<double>(geometryTimer.nsecsElapsed()) / 1.0e6;
}

int RasterSpectrumRenderer::yForAmplitude(const float amplitude) const noexcept
{
    const float safeAmp = std::isfinite(amplitude) ? amplitude : bottomLevel_;
    const float range = std::max(1.0F, referenceLevel_ - bottomLevel_);
    const float normalized = std::clamp((referenceLevel_ - safeAmp) / range, 0.0F, 1.0F);
    const int pixelSpan = std::max(0, plotRect_.height() - 1);
    return plotRect_.top()
        + static_cast<int>(std::lround(normalized * static_cast<float>(pixelSpan)));
}

QString RasterSpectrumRenderer::formatFrequency(const double frequencyHz) const
{
    const double absolute = std::abs(frequencyHz);
    if (absolute >= 1.0e9) {
        return QStringLiteral("%1 GHz").arg(frequencyHz / 1.0e9, 0, 'f', 3);
    }
    if (absolute >= 1.0e6) {
        return QStringLiteral("%1 MHz").arg(frequencyHz / 1.0e6, 0, 'f', 3);
    }
    if (absolute >= 1.0e3) {
        return QStringLiteral("%1 kHz").arg(frequencyHz / 1.0e3, 0, 'f', 3);
    }
    return QStringLiteral("%1 Hz").arg(frequencyHz, 0, 'f', 1);
}

QString RasterSpectrumRenderer::amplitudeUnitText() const
{
    if (!frame_) {
        return QStringLiteral("dBFS");
    }
    return QString::fromLatin1(amplitudeUnitSymbol(frame_->metadata.unit));
}

} // namespace rtsa
