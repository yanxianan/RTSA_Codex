#include "plot/WaterfallPlotWidget.h"
#include "core/AmplitudeUnits.h"
#include "core/FrequencyMapper.h"

#include <QApplication>
#include <QEvent>
#include <QFontMetrics>
#include <QGestureEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPanGesture>
#include <QPainter>
#include <QPaintEvent>
#include <QPinchGesture>
#include <QResizeEvent>
#include <QRubberBand>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace rtsa {
namespace {

constexpr int kLeftMargin = 76;
constexpr int kRightMargin = 72;
constexpr int kTopMargin = 14;
constexpr int kBottomMargin = 42;

} // namespace

WaterfallPlotWidget::WaterfallPlotWidget(QWidget* parent)
    : QWidget(parent)
{
    setMinimumSize(480, 200);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setAutoFillBackground(false);
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    setAttribute(Qt::WA_AcceptTouchEvents, true);
    grabGesture(Qt::PinchGesture);
    grabGesture(Qt::PanGesture);

    colorTable_ = Colormap::createColorTable(colormapPreset_);
    rebuildColorBarImage();
    updatePlotGeometry();
}

void WaterfallPlotWidget::setAmplitudeScale(const float referenceLevel, const float bottomLevel)
{
    const float safeBottom = std::min(bottomLevel, referenceLevel - 1.0F);
    if (referenceLevel_ == referenceLevel && bottomLevel_ == safeBottom) {
        return;
    }
    referenceLevel_ = referenceLevel;
    bottomLevel_ = safeBottom;
    invalidateStaticLayer();
    update();
}

void WaterfallPlotWidget::setColormap(const ColormapPreset preset)
{
    if (colormapPreset_ == preset && !colorTable_.isEmpty()) {
        return;
    }
    colormapPreset_ = preset;
    colorTable_ = Colormap::createColorTable(preset);
    if (!bufferImage_.isNull()) {
        bufferImage_.setColorTable(colorTable_);
    }
    displayImage_ = QImage();   // 用新调色板重建显示缓存
    pendingPeakValid_ = false;
    rebuildColorBarImage();
    invalidateStaticLayer();
    update();
}

void WaterfallPlotWidget::setHistoryDepth(int depth)
{
    depth = std::clamp(depth, 64, 2048);
    if (historyDepth_ == depth) {
        return;
    }
    resizeImageBuffer(bufferWidth_, depth);
    invalidateStaticLayer();
    update();
}

void WaterfallPlotWidget::clear()
{
    headRow_ = 0;
    rowCount_ = 0;
    totalFramesAdded_ = 0;
    if (!bufferImage_.isNull()) {
        bufferImage_.fill(0);
    }
    update();
}

QRect WaterfallPlotWidget::calculatePlotRect() const
{
    return rect().adjusted(kLeftMargin, kTopMargin, -kRightMargin, -kBottomMargin);
}

namespace {

// QRgb -> RGB565，用于控件分辨率的显示缓存。
inline quint16 toRgb565(const QRgb color)
{
    return static_cast<quint16>(((qRed(color) >> 3) << 11)
                                | ((qGreen(color) >> 2) << 5)
                                | (qBlue(color) >> 3));
}

} // namespace

void WaterfallPlotWidget::updatePlotGeometry()
{
    const QRect nextPlotRect = calculatePlotRect();
    if (plotRect_ != nextPlotRect) {
        plotRect_ = nextPlotRect;
        displayImage_ = QImage();   // 尺寸变了，缓存下次重绘时重建
        displayFilledRows_ = 0;
        pendingRows_ = 0.0;
        pendingPeakValid_ = false;
        invalidateStaticLayer();
    }
    if (staticLayer_.size() != size()) {
        invalidateStaticLayer();
    }
    const int targetWidth = std::max(64, plotRect_.width());
    if (bufferImage_.isNull() || bufferWidth_ != targetWidth || bufferImage_.height() != historyDepth_) {
        resizeImageBuffer(targetWidth, historyDepth_);
    }
}

void WaterfallPlotWidget::resizeImageBuffer(const int width, const int height)
{
    const int newWidth = std::max(64, width);
    const int newHeight = std::max(64, height);
    if (bufferWidth_ == newWidth && historyDepth_ == newHeight && !bufferImage_.isNull()) {
        return;
    }

    QImage newImage(newWidth, newHeight, QImage::Format_Indexed8);
    newImage.setColorTable(colorTable_);
    newImage.fill(0);

    if (!bufferImage_.isNull() && rowCount_ > 0 && bufferWidth_ > 0) {
        const int copyRows = std::min(rowCount_, newHeight);
        if (bufferWidth_ == newWidth) {
            for (int i = 0; i < copyRows; ++i) {
                const int oldRow = (headRow_ + i) % bufferImage_.height();
                const int newRow = (newHeight - copyRows + i) % newHeight;
                const uchar* srcScan = bufferImage_.constScanLine(oldRow);
                uchar* dstScan = newImage.scanLine(newRow);
                std::memcpy(dstScan, srcScan, static_cast<std::size_t>(newWidth));
            }
        } else if (newWidth > bufferWidth_) {
            // Upsampling (e.g. entering full screen): bilinear interpolation across width
            struct InterpEntry {
                int s0;
                int s1;
                int w0;
                int w1;
            };
            std::vector<InterpEntry> xMap(newWidth);
            for (int col = 0; col < newWidth; ++col) {
                const double srcPos = (static_cast<double>(col) + 0.5) * bufferWidth_ / newWidth - 0.5;
                const double clampedPos = std::clamp(srcPos, 0.0, static_cast<double>(bufferWidth_ - 1));
                const int s0 = static_cast<int>(std::floor(clampedPos));
                const int s1 = std::min(bufferWidth_ - 1, s0 + 1);
                const int frac = static_cast<int>(std::round((clampedPos - s0) * 256.0));
                xMap[col] = { s0, s1, 256 - frac, frac };
            }

            for (int i = 0; i < copyRows; ++i) {
                const int oldRow = (headRow_ + i) % bufferImage_.height();
                const int newRow = (newHeight - copyRows + i) % newHeight;
                const uchar* srcScan = bufferImage_.constScanLine(oldRow);
                uchar* dstScan = newImage.scanLine(newRow);
                for (int col = 0; col < newWidth; ++col) {
                    const auto& m = xMap[col];
                    dstScan[col] = static_cast<uchar>((srcScan[m.s0] * m.w0 + srcScan[m.s1] * m.w1 + 128) >> 8);
                }
            }
        } else {
            // Downsampling (e.g. exiting full screen): peak-hold to preserve narrow signals
            struct DownsampleRange {
                int start;
                int end;
            };
            std::vector<DownsampleRange> xMap(newWidth);
            for (int col = 0; col < newWidth; ++col) {
                const int start = std::clamp(col * bufferWidth_ / newWidth, 0, bufferWidth_ - 1);
                const int end = std::clamp((col + 1) * bufferWidth_ / newWidth + 1, start + 1, bufferWidth_);
                xMap[col] = { start, end };
            }

            for (int i = 0; i < copyRows; ++i) {
                const int oldRow = (headRow_ + i) % bufferImage_.height();
                const int newRow = (newHeight - copyRows + i) % newHeight;
                const uchar* srcScan = bufferImage_.constScanLine(oldRow);
                uchar* dstScan = newImage.scanLine(newRow);
                for (int col = 0; col < newWidth; ++col) {
                    const auto& range = xMap[col];
                    uchar maxVal = srcScan[range.start];
                    for (int s = range.start + 1; s < range.end; ++s) {
                        if (srcScan[s] > maxVal) {
                            maxVal = srcScan[s];
                        }
                    }
                    dstScan[col] = maxVal;
                }
            }
        }
        headRow_ = (newHeight - copyRows) % newHeight;
        rowCount_ = copyRows;
    } else {
        headRow_ = 0;
        rowCount_ = 0;
    }

    bufferWidth_ = newWidth;
    historyDepth_ = newHeight;
    bufferImage_ = std::move(newImage);
    displayImage_ = QImage();      // 历史被重排/缩放，显示缓存必须重建
    displayFilledRows_ = 0;
    pendingRows_ = 0.0;
    pendingPeakValid_ = false;
}

void WaterfallPlotWidget::addFrame(ConstSpectrumFramePtr frame)
{
    if (!frame || frame->binCount() == 0U) {
        return;
    }
    ingestTimer_.restart();

    const bool axesChanged =
        staticLayer_.isNull()
        || staticCenterFrequencyHz_ != frame->metadata.centerFrequencyHz
        || staticSpanHz_ != frame->metadata.spanHz;
    if (axesChanged) {
        staticCenterFrequencyHz_ = frame->metadata.centerFrequencyHz;
        staticSpanHz_ = frame->metadata.spanHz;
        invalidateStaticLayer();
    }
    latestFrame_ = frame;

    if (bufferImage_.isNull() || plotRect_ != calculatePlotRect()) {
        updatePlotGeometry();
    }

    const std::size_t binCount = frame->binCount();
    if (columnMaxAmplitudes_.size() != static_cast<std::size_t>(bufferWidth_)) {
        columnMaxAmplitudes_.resize(bufferWidth_);
    }

    // Peak-downsample bins into bufferWidth_ columns
    const double binsPerCol = static_cast<double>(binCount) / static_cast<double>(bufferWidth_);
    for (int col = 0; col < bufferWidth_; ++col) {
        const std::size_t startBin = static_cast<std::size_t>(std::floor(col * binsPerCol));
        const std::size_t endBin = std::min(binCount,
            static_cast<std::size_t>(std::ceil((col + 1) * binsPerCol)));
        
        float maxVal = -1000.0F;
        for (std::size_t b = startBin; b < endBin; ++b) {
        const float value = frame->binDb(b);
        if (value > maxVal) {
            maxVal = value;
            }
        }
        columnMaxAmplitudes_[col] = maxVal;
    }

    // Advance ring buffer head backwards so increasing index goes chronologically backwards (top to bottom)
    headRow_ = (headRow_ - 1 + historyDepth_) % historyDepth_;
    rowCount_ = std::min(rowCount_ + 1, historyDepth_);
    ++totalFramesAdded_;

    // Write to ring buffer scanline at headRow_
    std::uint8_t* scanLine = bufferImage_.scanLine(headRow_);
    for (int col = 0; col < bufferWidth_; ++col) {
        scanLine[col] = Colormap::mapToColorIndex(columnMaxAmplitudes_[col], referenceLevel_, bottomLevel_);
    }

    lastIngestMilliseconds_ =
        static_cast<double>(ingestTimer_.nsecsElapsed()) / 1.0e6;
    ingestTiming_.add(lastIngestMilliseconds_);

    if (axesChanged) {
        displayImage_ = QImage();
        displayFilledRows_ = 0;
        pendingRows_ = 0.0;
        pendingPeakValid_ = false;
        update();
        return;
    }

    // 逐列取这一帧与"尚未落图的那几帧"的最大值。historyDepth_ 行铺满
    // plotRect_.height() 像素，一帧往往不足一个像素；直接丢弃会让窄带信号
    // 在两个像素行之间闪掉，所以按峰值保持。
    if (pendingPeakDb_.size() != static_cast<std::size_t>(bufferWidth_)) {
        pendingPeakDb_.assign(static_cast<std::size_t>(bufferWidth_), -1000.0F);
        pendingPeakValid_ = false;
    }
    if (!pendingPeakValid_) {
        std::copy(columnMaxAmplitudes_.begin(), columnMaxAmplitudes_.end(),
                  pendingPeakDb_.begin());
        pendingPeakValid_ = true;
    } else {
        for (int col = 0; col < bufferWidth_; ++col) {
            pendingPeakDb_[col] = std::max(pendingPeakDb_[col], columnMaxAmplitudes_[col]);
        }
    }

    const double rowsPerPixel = plotRect_.height() > 0
        ? static_cast<double>(historyDepth_) / static_cast<double>(plotRect_.height())
        : 1.0;
    pendingRows_ += 1.0;
    if (pendingRows_ < rowsPerPixel) {
        return;   // 还不足一个像素行，不重绘
    }
    pendingRows_ -= rowsPerPixel;
    flushDisplayRow();
    update(plotRect_);
}

void WaterfallPlotWidget::rebuildDisplayImage()
{
    const int width = plotRect_.width();
    const int height = plotRect_.height();
    displayFilledRows_ = 0;
    pendingRows_ = 0.0;
    pendingPeakValid_ = false;

    if (width <= 0 || height <= 0) {
        displayImage_ = QImage();
        return;
    }

    displayImage_ = QImage(width, height, QImage::Format_RGB16);
    displayImage_.fill(colorTable_.isEmpty() ? quint16(0) : toRgb565(colorTable_.at(0)));

    if (rowCount_ <= 0 || bufferImage_.isNull() || colorTable_.isEmpty()) {
        return;
    }

    // 只在尺寸/调色板变化时走这条整图缩放的慢路径。
    const int filledHeight = std::max(
        1, static_cast<int>(std::round(height * static_cast<double>(rowCount_)
                                       / static_cast<double>(historyDepth_))));
    QPainter painter(&displayImage_);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
    if (rowCount_ < historyDepth_) {
        painter.drawImage(QRect(0, 0, width, filledHeight), bufferImage_,
                          QRect(0, headRow_, bufferWidth_, rowCount_));
    } else {
        const int newerRows = historyDepth_ - headRow_;
        const int newerPixels = static_cast<int>(std::round(
            height * static_cast<double>(newerRows) / static_cast<double>(historyDepth_)));
        painter.drawImage(QRect(0, 0, width, newerPixels), bufferImage_,
                          QRect(0, headRow_, bufferWidth_, newerRows));
        if (headRow_ > 0) {
            painter.drawImage(QRect(0, newerPixels, width, height - newerPixels),
                              bufferImage_, QRect(0, 0, bufferWidth_, headRow_));
        }
    }
    painter.end();
    displayFilledRows_ = std::min(height, filledHeight);
}

void WaterfallPlotWidget::flushDisplayRow()
{
    if (displayImage_.isNull() || displayImage_.size() != plotRect_.size()) {
        rebuildDisplayImage();
        return;
    }
    if (colorTable_.isEmpty()) {
        return;
    }

    const int height = displayImage_.height();
    const int width = displayImage_.width();
    const int stride = displayImage_.bytesPerLine();
    uchar* base = displayImage_.bits();

    if (displayFilledRows_ < height) {
        // 还没填满：已填部分整体下移一行（不滚动整张图，避免把空白行也带走）
        if (displayFilledRows_ > 0) {
            std::memmove(base + stride, base,
                         static_cast<std::size_t>(stride) * static_cast<std::size_t>(displayFilledRows_));
        }
        ++displayFilledRows_;
    } else {
        // 已填满：整图下移一行，最后一行丢弃
        std::memmove(base + stride, base,
                     static_cast<std::size_t>(stride) * static_cast<std::size_t>(height - 1));
    }

    auto* line = reinterpret_cast<quint16*>(base);
    for (int col = 0; col < width; ++col) {
        const float db = (pendingPeakValid_
                          && col < static_cast<int>(pendingPeakDb_.size()))
            ? pendingPeakDb_[static_cast<std::size_t>(col)]
            : bottomLevel_;
        const int index = Colormap::mapToColorIndex(db, referenceLevel_, bottomLevel_);
        const int clamped =
            std::clamp(index, 0, static_cast<int>(colorTable_.size()) - 1);
        line[col] = toRgb565(colorTable_.at(clamped));
    }
    pendingPeakValid_ = false;
}

void WaterfallPlotWidget::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    updatePlotGeometry();
}

void WaterfallPlotWidget::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    switch (event->type()) {
    case QEvent::FontChange:
    case QEvent::PaletteChange:
    case QEvent::StyleChange:
    case QEvent::ApplicationFontChange:
    case QEvent::LocaleChange:
    case QEvent::LanguageChange:
        invalidateStaticLayer();
        update();
        break;
    default:
        break;
    }
}

WaterfallRenderDiagnostics WaterfallPlotWidget::renderDiagnostics() const
{
    WaterfallRenderDiagnostics diagnostics;
    diagnostics.ingest = ingestTiming_.summary();
    diagnostics.paint = paintTiming_.summary();
    diagnostics.lastIngestMilliseconds = lastIngestMilliseconds_;
    diagnostics.lastPaintMilliseconds = lastPaintMilliseconds_;
    return diagnostics;
}

void WaterfallPlotWidget::resetRenderDiagnostics()
{
    ingestTiming_ = RollingTiming();
    paintTiming_ = RollingTiming();
    lastIngestMilliseconds_ = 0.0;
    lastPaintMilliseconds_ = 0.0;
}

void WaterfallPlotWidget::invalidateStaticLayer()
{
    staticLayerDirty_ = true;
}

void WaterfallPlotWidget::rebuildColorBarImage()
{
    if (colorTable_.isEmpty()) {
        colorBarImage_ = QImage();
        return;
    }

    colorBarImage_ = QImage(1, 256, QImage::Format_Indexed8);
    colorBarImage_.setColorTable(colorTable_);
    for (int i = 0; i < 256; ++i) {
        colorBarImage_.scanLine(255 - i)[0] = static_cast<uchar>(i);
    }
}

void WaterfallPlotWidget::rebuildStaticLayer()
{
    staticLayerDirty_ = false;
    if (size().isEmpty()) {
        staticLayer_ = QImage();
        return;
    }

    const double dpr = std::max<double>(1.0, devicePixelRatioF());
    const QSize physSize(
        std::max(1, static_cast<int>(std::lround(static_cast<double>(width()) * dpr))),
        std::max(1, static_cast<int>(std::lround(static_cast<double>(height()) * dpr))));
    const QColor bgColor = lightTheme_ ? QColor(232, 236, 240) : QColor(14, 20, 28);
    const QColor plotColor = lightTheme_ ? QColor(250, 252, 253) : QColor(5, 10, 16);
    staticLayer_ = QImage(physSize, QImage::Format_RGB16);
    staticLayer_.setDevicePixelRatio(dpr);
    staticLayer_.fill(bgColor);

    QPainter painter(&staticLayer_);
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    painter.fillRect(plotRect_, plotColor);
    drawAxisText(painter);
    drawColorBar(painter);
}

void WaterfallPlotWidget::paintEvent(QPaintEvent* event)
{
    paintTimer_.restart();

    if (plotRect_ != calculatePlotRect()) {
        updatePlotGeometry();
    }
    const double dpr = std::max<double>(1.0, devicePixelRatioF());
    const QSize expectedPhysSize(
        std::max(1, static_cast<int>(std::lround(static_cast<double>(width()) * dpr))),
        std::max(1, static_cast<int>(std::lround(static_cast<double>(height()) * dpr))));
    if (staticLayerDirty_ || staticLayer_.size() != expectedPhysSize) {
        rebuildStaticLayer();
    }

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, false);
    const QRect dirty = (event && !event->rect().isEmpty())
        ? event->rect().intersected(rect())
        : rect();
    painter.setClipRect(dirty);

    if (!staticLayer_.isNull()) {
        if (std::abs(dpr - 1.0) < 1.0e-3) {
            painter.drawImage(dirty.topLeft(), staticLayer_, dirty);
        } else {
            const QRectF srcRect(dirty.x() * dpr, dirty.y() * dpr,
                                 dirty.width() * dpr, dirty.height() * dpr);
            painter.drawImage(QRectF(dirty), staticLayer_, srcRect);
        }
    }

    drawWaterfallImage(painter, dirty);
    drawGridAndBorder(painter);

    painter.end();
    lastPaintMilliseconds_ =
        static_cast<double>(paintTimer_.nsecsElapsed()) / 1.0e6;
    paintTiming_.add(lastPaintMilliseconds_);
}

void WaterfallPlotWidget::drawColorBar(QPainter& painter)
{
    if (plotRect_.width() <= 0 || plotRect_.height() <= 0 || colorTable_.isEmpty()) {
        return;
    }

    const int barX = plotRect_.right() + 10;
    const int barY = plotRect_.top();
    const int barW = 12;
    const int barH = plotRect_.height();

    if (colorBarImage_.isNull()) {
        rebuildColorBarImage();
    }
    painter.drawImage(QRect(barX, barY, barW, barH), colorBarImage_);

    // Border
    const QColor frameColor = lightTheme_ ? QColor(102, 114, 126) : QColor(56, 78, 100);
    const QColor textColor = lightTheme_ ? QColor(35, 42, 48) : QColor(162, 182, 202);
    painter.setPen(QPen(frameColor, 1));
    painter.drawRect(barX, barY, barW, barH);

    // Text Labels
    painter.setPen(textColor);
    QFont font = painter.font();
    font.setPointSize(7);
    painter.setFont(font);
    const QFontMetrics metrics(font);

    const QString topText = QStringLiteral("%1").arg(std::round(referenceLevel_));
    const QString midText = QStringLiteral("%1").arg(std::round((referenceLevel_ + bottomLevel_) * 0.5F));
    const QString botText = QStringLiteral("%1").arg(std::round(bottomLevel_));

    painter.drawText(barX + barW + 5, barY + metrics.ascent() + 1, topText);
    painter.drawText(barX + barW + 5, barY + barH / 2 + metrics.ascent() / 2, midText);
    painter.drawText(barX + barW + 5, barY + barH, botText);

    const QString unitText = latestFrame_
        ? QString::fromLatin1(amplitudeUnitSymbol(latestFrame_->metadata.unit))
        : QStringLiteral("dBFS");
    painter.drawText(barX, barY - 4, unitText);
}

void WaterfallPlotWidget::drawWaterfallImage(QPainter& painter,
                                             const QRect& dirtyRect)
{
    if (plotRect_.width() <= 0 || plotRect_.height() <= 0) {
        return;
    }
    if (displayImage_.isNull() || displayImage_.size() != plotRect_.size()) {
        rebuildDisplayImage();
    }
    if (displayImage_.isNull()) {
        return;
    }
    const QRect paintRect = plotRect_.intersected(dirtyRect);
    if (paintRect.isEmpty()) {
        return;
    }

    // 1:1 贴图（缓存已是控件分辨率），不再做整图缩放。
    painter.drawImage(paintRect.topLeft(), displayImage_, 
                      QRect(paintRect.topLeft() - plotRect_.topLeft(), paintRect.size()));
}

void WaterfallPlotWidget::drawAxisText(QPainter& painter)
{
    const QColor textColor = lightTheme_ ? QColor(35, 42, 48) : QColor(162, 182, 202);
    constexpr int kDivisions = 10;
    const double colStep = static_cast<double>(plotRect_.width()) / kDivisions;
    constexpr int kTimeDivisions = 4;
    const double rowStep = static_cast<double>(plotRect_.height()) / kTimeDivisions;

    // Frequency Axis Labels (Bottom)
    painter.setPen(textColor);
    QFont font = painter.font();
    font.setPointSize(8);
    painter.setFont(font);
    const QFontMetrics metrics(font);

    double centerHz = 1.0e9;
    double spanHz = 200.0e6;
    if (latestFrame_) {
        centerHz = latestFrame_->metadata.centerFrequencyHz;
        spanHz = latestFrame_->metadata.spanHz;
    }
    const double startHz = centerHz - spanHz * 0.5;

    for (int i = 0; i <= kDivisions; i += 2) {
        const double freq = startHz + spanHz * (static_cast<double>(i) / kDivisions);
        const QString text = formatFrequency(freq);
        const int textWidth = metrics.horizontalAdvance(text);
        const int targetX = plotRect_.left() + static_cast<int>(std::round(i * colStep)) - textWidth / 2;
        const int minX = 2;
        const int maxX = std::max(minX, width() - textWidth - 2);
        const int x = std::clamp(targetX, minX, maxX);
        painter.drawText(x, plotRect_.bottom() + 18, text);
    }

    // Time Axis Labels (Left Margin: "最新/0", "-100", "-200", etc.)
    for (int j = 0; j <= kTimeDivisions; ++j) {
        const int frameOffset = static_cast<int>(j * (static_cast<double>(historyDepth_) / kTimeDivisions));
        const QString timeText = j == 0 ? tr("最新") : QStringLiteral("-%1").arg(frameOffset);
        const int textWidth = metrics.horizontalAdvance(timeText);
        const int y = plotRect_.top() + static_cast<int>(std::round(j * rowStep)) + metrics.ascent() / 2;
        painter.drawText(plotRect_.left() - textWidth - 6, y, timeText);
    }

    // Bottom Axis Unit Title
    const QString axisTitle = tr("频率 (Hz)");
    const int titleWidth = metrics.horizontalAdvance(axisTitle);
    painter.drawText(plotRect_.center().x() - titleWidth / 2, plotRect_.bottom() + 34, axisTitle);
}

void WaterfallPlotWidget::drawGridAndBorder(QPainter& painter)
{
    const QColor frameColor = lightTheme_ ? QColor(102, 114, 126) : QColor(56, 78, 100);
    const QColor gridColor = lightTheme_ ? QColor(206, 214, 222, 160) : QColor(38, 54, 72, 170);

    painter.setPen(QPen(frameColor, 1));
    painter.drawRect(plotRect_);

    constexpr int kDivisions = 10;
    const double colStep = static_cast<double>(plotRect_.width()) / kDivisions;
    painter.setPen(QPen(gridColor, 1, Qt::DashLine));
    for (int i = 1; i < kDivisions; ++i) {
        const int x = plotRect_.left() + static_cast<int>(std::round(i * colStep));
        painter.drawLine(x, plotRect_.top(), x, plotRect_.bottom());
    }

    constexpr int kTimeDivisions = 4;
    const double rowStep = static_cast<double>(plotRect_.height()) / kTimeDivisions;
    for (int j = 1; j < kTimeDivisions; ++j) {
        const int y = plotRect_.top() + static_cast<int>(std::round(j * rowStep));
        painter.drawLine(plotRect_.left(), y, plotRect_.right(), y);
    }
}

QString WaterfallPlotWidget::formatFrequency(const double frequencyHz) const
{
    const double absFreq = std::abs(frequencyHz);
    if (absFreq >= 1.0e9) {
        return QStringLiteral("%1 GHz").arg(frequencyHz / 1.0e9, 0, 'f', 3);
    }
    if (absFreq >= 1.0e6) {
        return QStringLiteral("%1 MHz").arg(frequencyHz / 1.0e6, 0, 'f', 2);
    }
    if (absFreq >= 1.0e3) {
        return QStringLiteral("%1 kHz").arg(frequencyHz / 1.0e3, 0, 'f', 1);
    }
    return QStringLiteral("%1 Hz").arg(frequencyHz, 0, 'f', 0);
}

QPoint WaterfallPlotWidget::mousePosition(const QMouseEvent* event) const
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return event->position().toPoint();
#else
    return event->pos();
#endif
}

QPoint WaterfallPlotWidget::wheelPosition(const QWheelEvent* event) const
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return event->position().toPoint();
#else
    return event->pos();
#endif
}

bool WaterfallPlotWidget::event(QEvent* event)
{
    if (event->type() == QEvent::Gesture && latestFrame_) {
        auto* gestureEvent = static_cast<QGestureEvent*>(event);
        if (auto* pinch = static_cast<QPinchGesture*>(gestureEvent->gesture(Qt::PinchGesture))) {
            if (pinch->changeFlags().testFlag(QPinchGesture::ScaleFactorChanged) && pinch->scaleFactor() > 0.0) {
                emit spanScaleRequested(1.0 / pinch->scaleFactor(), latestFrame_->metadata.centerFrequencyHz);
            }
        }
        if (auto* pan = static_cast<QPanGesture*>(gestureEvent->gesture(Qt::PanGesture))) {
            if (plotRect_.width() > 1 && pan->delta().x() != 0.0) {
                emit frequencyPanRequested(-pan->delta().x() * latestFrame_->metadata.spanHz / static_cast<double>(plotRect_.width() - 1));
            }
        }
        gestureEvent->accept();
        return true;
    }
    return QWidget::event(event);
}

void WaterfallPlotWidget::mousePressEvent(QMouseEvent* event)
{
    if (!latestFrame_ || !plotRect_.contains(mousePosition(event))) {
        QWidget::mousePressEvent(event);
        return;
    }

    if (event->button() == Qt::LeftButton) {
        if (event->modifiers().testFlag(Qt::ShiftModifier)) {
            shiftSelecting_ = true;
            rubberBandOrigin_ = mousePosition(event);
            if (!rubberBand_) {
                rubberBand_ = new QRubberBand(QRubberBand::Rectangle, this);
            }
            rubberBand_->setGeometry(QRect(rubberBandOrigin_, QSize()));
            rubberBand_->show();
        } else {
            dragging_ = true;
            dragStartPos_ = mousePosition(event);
            setCursor(Qt::ClosedHandCursor);
        }
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void WaterfallPlotWidget::mouseMoveEvent(QMouseEvent* event)
{
    if (shiftSelecting_ && rubberBand_) {
        const QPoint pos = mousePosition(event);
        const int left = std::max(plotRect_.left(), std::min(rubberBandOrigin_.x(), pos.x()));
        const int right = std::min(plotRect_.right(), std::max(rubberBandOrigin_.x(), pos.x()));
        rubberBand_->setGeometry(QRect(QPoint(left, plotRect_.top()), QPoint(right, plotRect_.bottom())));
        event->accept();
        return;
    }

    if (dragging_ && latestFrame_ && plotRect_.width() > 1) {
        const QPoint pos = mousePosition(event);
        const int deltaX = pos.x() - dragStartPos_.x();
        dragStartPos_ = pos;
        const double shiftHz = -static_cast<double>(deltaX) * latestFrame_->metadata.spanHz / static_cast<double>(plotRect_.width() - 1);
        emit frequencyPanRequested(shiftHz);
        event->accept();
        return;
    }
    QWidget::mouseMoveEvent(event);
}

void WaterfallPlotWidget::mouseReleaseEvent(QMouseEvent* event)
{
    if (shiftSelecting_ && rubberBand_ && latestFrame_) {
        shiftSelecting_ = false;
        rubberBand_->hide();
        const QRect selected = rubberBand_->geometry();
        if (selected.width() >= 10 && plotRect_.width() > 1) {
            const double startFraction = static_cast<double>(selected.left() - plotRect_.left()) / static_cast<double>(plotRect_.width() - 1);
            const double stopFraction = static_cast<double>(selected.right() - plotRect_.left()) / static_cast<double>(plotRect_.width() - 1);
            const double startHz = latestFrame_->startFrequencyHz() + startFraction * latestFrame_->metadata.spanHz;
            const double stopHz = latestFrame_->startFrequencyHz() + stopFraction * latestFrame_->metadata.spanHz;
            emit frequencyRangeSelected(startHz, stopHz);
        }
        event->accept();
        return;
    }

    if (dragging_) {
        dragging_ = false;
        setCursor(Qt::ArrowCursor);
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void WaterfallPlotWidget::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        emit frequencyRangeResetRequested();
        event->accept();
        return;
    }
    QWidget::mouseDoubleClickEvent(event);
}

void WaterfallPlotWidget::wheelEvent(QWheelEvent* event)
{
    if (!latestFrame_ || !plotRect_.contains(wheelPosition(event))) {
        QWidget::wheelEvent(event);
        return;
    }

    const double numDegrees = static_cast<double>(event->angleDelta().y()) / 8.0;
    const double numSteps = numDegrees / 15.0;
    const double factor = std::pow(0.85, numSteps);

    const double fraction = static_cast<double>(wheelPosition(event).x() - plotRect_.left()) / static_cast<double>(plotRect_.width() - 1);
    const double anchorHz = latestFrame_->startFrequencyHz() + fraction * latestFrame_->metadata.spanHz;

    emit spanScaleRequested(factor, anchorHz);
    event->accept();
}

} // namespace rtsa
