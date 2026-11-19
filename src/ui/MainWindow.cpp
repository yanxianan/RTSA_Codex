#include "ui/MainWindow.h"

#include "core/AmplitudeUnits.h"
#include "core/FrequencyMapper.h"
#include "core/NcoFrequency.h"
#include "core/PlRegisterMap.h"
#include "core/SpectrumMeasurements.h"
#include "plot/SpectrumPlotWidget.h"
#include "plot/WaterfallPlotWidget.h"
#include "services/ConfigurationStore.h"
#include "services/SpectrumExporter.h"
#include "sources/DmaSpectrumSource.h"
#include "sources/ReplaySpectrumSource.h"
#include "sources/SimulatedSpectrumSource.h"
#include "sources/SpectrumSourceFactory.h"
#include "sources/SimulationScenarioWriter.h"
#include "ui/FrequencySpinBox.h"
#include "ui/UnfocusedWheelFilter.h"

#include <QAction>
#include <QActionGroup>
#include <QCloseEvent>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDateTime>
#include <QDebug>
#include <QDialog>
#include <QDir>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QGuiApplication>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QKeySequence>
#include <QMenuBar>
#include <QMenu>
#include <QMessageBox>
#include <QPixmap>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScreen>
#include <QSettings>
#include <QShowEvent>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QStatusBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>
#include <QWindow>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <limits>
#include <array>
#include <chrono>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace rtsa {
namespace {

constexpr std::array<QRgb, 6> kClassicTraceRgb = {
    0xFF00EBB4, // 0: 经典翠绿 (Emerald Green)
    0xFF00A6FF, // 1: 科技青蓝 (Cyan Blue)
    0xFFFFCD37, // 2: 琥珀明黄 (Amber Yellow)
    0xFFEBF0F5, // 3: 纯净亮白 (Pure White)
    0xFFFF6D00, // 4: 工业烈橙 (Industrial Orange)
    0xFFFF4081  // 5: 荧光洋红 (Neon Magenta)
};

constexpr std::array<QRgb, 4> kClassicThemeRgb = {
    0xFF04090E, // 0: 经典深黑 (Classic Dark)
    0xFFFAFCFD, // 1: 明亮浅色 (High Contrast Light)
    0xFF07131E, // 2: 深海科技 (Deep Navy)
    0xFF000000  // 3: 复古纯黑 (Pitch Black)
};

// Fixed RFDC NCO used by ADC0/ADC1 slice 0 in the current bitstream.
constexpr double kRfadcNcoCenterHz = 1.7e9;

[[maybe_unused]] QString sourceStateText(const SourceState state)
{
    switch (state) {
    case SourceState::Initialized:
        return QObject::tr("已初始化");
    case SourceState::Starting:
        return QObject::tr("正在启动");
    case SourceState::Running:
        return QObject::tr("运行中");
    case SourceState::Paused:
        return QObject::tr("已暂停");
    case SourceState::Error:
        return QObject::tr("错误");
    case SourceState::Stopped:
    default:
        return QObject::tr("已停止");
    }
}

QString formatFrequency(const double frequencyHz)
{
    const double absolute = std::abs(frequencyHz);
    if (absolute >= 1.0e9) {
        return QStringLiteral("%1 GHz").arg(frequencyHz / 1.0e9, 0, 'f', 6);
    }
    if (absolute >= 1.0e6) {
        return QStringLiteral("%1 MHz").arg(frequencyHz / 1.0e6, 0, 'f', 6);
    }
    if (absolute >= 1.0e3) {
        return QStringLiteral("%1 kHz").arg(frequencyHz / 1.0e3, 0, 'f', 3);
    }
    return QStringLiteral("%1 Hz").arg(frequencyHz, 0, 'f', 1);
}

QString formatFrequencyDelta(const double frequencyHz)
{
    const double absolute = std::abs(frequencyHz);
    if (absolute >= 1.0e9) {
        return QStringLiteral("%1 GHz").arg(frequencyHz / 1.0e9, 0, 'f', 6);
    }
    if (absolute >= 1.0e6) {
        return QStringLiteral("%1 MHz").arg(frequencyHz / 1.0e6, 0, 'f', 6);
    }
    if (absolute >= 1.0e3) {
        return QStringLiteral("%1 kHz").arg(frequencyHz / 1.0e3, 0, 'f', 3);
    }
    return QStringLiteral("%1 Hz").arg(frequencyHz, 0, 'f', 1);
}

} // namespace

MainWindow::MainWindow(std::unique_ptr<ISpectrumSource> source,
                       QWidget* parent,
                       const bool settingsEnabled,
                       const SimulationConfig* initialSimulation)
    : QMainWindow(parent)
    , source_(std::move(source))
    , settingsEnabled_(settingsEnabled)
{
    if (!source_) {
        throw std::invalid_argument("MainWindow requires a spectrum source.");
    }
    simulationControl_ = dynamic_cast<ISimulationConfigurable*>(source_.get());
    setWindowTitle(tr("SpectrumPro - 大带宽实时频谱分析仪"));
    QIcon windowIcon(QStringLiteral(":/icons/app.ico"));
    if (windowIcon.isNull()) {
        windowIcon = QIcon(QStringLiteral(":/icons/app.png"));
    }
    setWindowIcon(windowIcon);

    layoutUpdateTimer_ = new QTimer(this);
    layoutUpdateTimer_->setSingleShot(true);
    layoutUpdateTimer_->setInterval(60);
    connect(layoutUpdateTimer_, &QTimer::timeout,
            this, &MainWindow::applyResponsiveLayout);

    resize(1440, 860);
    buildUi();
    loadSettings();
    applyInitialWindowGeometry();
    applyResponsiveLayout();
    if (initialSimulation && simulationControl_) {
        simulationControl_->configure(*initialSimulation);
        loadSimulationConfiguration(*initialSimulation);
    }
    if (sourceKindCombo_) {
        const QSignalBlocker blocker(sourceKindCombo_);
        SpectrumSourceKind currentKind = SpectrumSourceKind::Simulated;
        if (dynamic_cast<DmaSpectrumSource*>(source_.get()) != nullptr) {
            currentKind = SpectrumSourceKind::Dma;
        } else if (auto* replay = dynamic_cast<ReplaySpectrumSource*>(source_.get())) {
            currentKind = SpectrumSourceKind::Replay;
            replayPath_ = replay->sourcePath();
        }
        const int kindIdx = sourceKindCombo_->findData(static_cast<int>(currentKind));
        if (kindIdx >= 0) {
            sourceKindCombo_->setCurrentIndex(kindIdx);
        }
    }
    updateSourceUiState();
    fullRangeCenterHz_ = centerFrequencySpin_->frequencyHz();
    fullRangeSpanHz_ = spanSpin_->frequencyHz();
    connectUi();

    source_->setFrameSink([this](const SpectrumFramePtr& frame) {
        return pipeline_.submit(frame);
    });
    applyTraceConfiguration();
    applyAmplitudeScale();
    applyPlotAppearance();
    applyDisplayViewMode();
    applyWaterfallSettings();
    configureSourceFromUi();

    exportWatcher_ = new QFutureWatcher<ExportResult>(this);
    connect(exportWatcher_, &QFutureWatcher<ExportResult>::finished,
            this, &MainWindow::handleExportFinished);

    renderTimer_ = new QTimer(this);
    renderTimer_->setTimerType(Qt::PreciseTimer);
    renderTimer_->setInterval(static_cast<int>(
        std::lround(1000.0 / static_cast<double>(displayRefreshRate_))));
    connect(renderTimer_, &QTimer::timeout, this, &MainWindow::refreshDisplay);
    renderTimer_->start();

    statisticsTimer_ = new QTimer(this);
    statisticsTimer_->setInterval(500);
    connect(statisticsTimer_, &QTimer::timeout, this, &MainWindow::refreshStatistics);
    statisticsTimer_->start();

    displayRateTimer_.start();
    paintedRateTimer_.start();
    updateButtonStates(source_->state());
    refreshStatistics();
}

MainWindow::~MainWindow()
{
    source_->stop();
    if (exportWatcher_ && exportWatcher_->isRunning()) {
        exportWatcher_->waitForFinished();
    }
    saveSettings();
}

bool MainWindow::setSpectrumRenderMode(const QString& mode)
{
    const QString normalized = mode.trimmed().toLower();
    SpectrumPlotWidget::RenderMode renderMode;
    if (normalized == QStringLiteral("direct")) {
        renderMode = SpectrumPlotWidget::RenderMode::Direct;
    } else if (normalized == QStringLiteral("offscreen")) {
        renderMode = SpectrumPlotWidget::RenderMode::Offscreen;
    } else {
        return false;
    }

    if (plot_) {
        plot_->setRenderMode(renderMode);
    }
    return true;
}

QString MainWindow::spectrumRenderMode() const
{
    if (!plot_) {
        return QStringLiteral("offscreen");
    }
    return plot_->renderMode() == SpectrumPlotWidget::RenderMode::Direct
        ? QStringLiteral("direct")
        : QStringLiteral("offscreen");
}

void MainWindow::setDisplayRefreshRate(const int fps)
{
    displayRefreshRate_ = std::clamp(fps, 1, 240);
    if (!renderTimer_) {
        return;
    }

    const int intervalMs = std::max(
        1, static_cast<int>(std::lround(1000.0 / displayRefreshRate_)));
    renderTimer_->setInterval(intervalMs);
    if (!renderTimer_->isActive()) {
        renderTimer_->start();
    }
}

int MainWindow::displayRefreshRate() const noexcept
{
    return displayRefreshRate_;
}

void MainWindow::setRenderDiagnosticsEnabled(const bool enabled)
{
    renderDiagnosticsEnabled_ = enabled;
    if (enabled) {
        if (plot_) {
            plot_->resetRenderDiagnostics();
        }
        if (waterfallPlot_) {
            waterfallPlot_->resetRenderDiagnostics();
        }
        paintedFramesInWindow_ = 0U;
        paintedFramesPerSecond_ = 0.0;
        paintedRateTimer_.restart();
    }
}

bool MainWindow::renderDiagnosticsEnabled() const noexcept
{
    return renderDiagnosticsEnabled_;
}

bool MainWindow::setRenderBenchmarkMode(const QString& mode)
{
    const QString normalized = mode.trimmed().toLower();
    RenderBenchmarkMode benchmarkMode;
    if (normalized == QStringLiteral("off")) {
        benchmarkMode = RenderBenchmarkMode::Off;
    } else if (normalized == QStringLiteral("static")) {
        benchmarkMode = RenderBenchmarkMode::Static;
    } else if (normalized == QStringLiteral("trace")) {
        benchmarkMode = RenderBenchmarkMode::Trace;
    } else if (normalized == QStringLiteral("waterfall")) {
        benchmarkMode = RenderBenchmarkMode::Waterfall;
    } else if (normalized == QStringLiteral("mixed")) {
        benchmarkMode = RenderBenchmarkMode::Mixed;
    } else {
        return false;
    }

    if (benchmarkMode != RenderBenchmarkMode::Off
        && source_
        && (source_->state() == SourceState::Running
            || source_->state() == SourceState::Starting)) {
        source_->stop();
    }

    renderBenchmarkMode_ = benchmarkMode;
    benchmarkBaseFrame_.reset();
    benchmarkSequence_ = 0U;
    benchmarkPhase_ = 0.0;
    benchmarkStaticFrameSent_ = false;
    if (waterfallPlot_ && benchmarkMode != RenderBenchmarkMode::Off) {
        waterfallPlot_->clear();
    }

    switch (benchmarkMode) {
    case RenderBenchmarkMode::Static:
    case RenderBenchmarkMode::Trace:
        setDisplayViewMode(0);
        break;
    case RenderBenchmarkMode::Waterfall:
        setDisplayViewMode(1);
        break;
    case RenderBenchmarkMode::Mixed:
        setDisplayViewMode(2);
        break;
    case RenderBenchmarkMode::Off:
    default:
        break;
    }
    return true;
}

QString MainWindow::renderBenchmarkMode() const
{
    switch (renderBenchmarkMode_) {
    case RenderBenchmarkMode::Static:
        return QStringLiteral("static");
    case RenderBenchmarkMode::Trace:
        return QStringLiteral("trace");
    case RenderBenchmarkMode::Waterfall:
        return QStringLiteral("waterfall");
    case RenderBenchmarkMode::Mixed:
        return QStringLiteral("mixed");
    case RenderBenchmarkMode::Off:
    default:
        return QStringLiteral("off");
    }
}

void MainWindow::closeEvent(QCloseEvent* event)
{
    saveSettings();
    QMainWindow::closeEvent(event);
}

void MainWindow::changeEvent(QEvent* event)
{
    QMainWindow::changeEvent(event);
    if (event->type() == QEvent::WindowStateChange) {
        if (fullScreenButton_) {
            fullScreenButton_->setText(isFullScreen() ? tr("退出全屏") : tr("进入全屏"));
        }
        QTimer::singleShot(0, this, [this] {
            if (fullScreenButton_) {
                fullScreenButton_->setText(isFullScreen() ? tr("退出全屏") : tr("进入全屏"));
            }
        });
        scheduleResponsiveLayout();
    }
}

void MainWindow::resizeEvent(QResizeEvent* event)
{
    QMainWindow::resizeEvent(event);
    if (fullScreenButton_) {
        fullScreenButton_->setText(isFullScreen() ? tr("退出全屏") : tr("进入全屏"));
    }
    scheduleResponsiveLayout();
}

void MainWindow::showEvent(QShowEvent* event)
{
    QMainWindow::showEvent(event);

    if (!screenSignalsConnected_) {
        if (QWindow* handle = windowHandle()) {
            connect(handle, &QWindow::screenChanged, this, [this](QScreen*) {
                scheduleResponsiveLayout();
                ensureWindowWithinScreen();
            });
            connect(handle, &QWindow::windowStateChanged, this, [this](Qt::WindowState) {
                if (fullScreenButton_) {
                    fullScreenButton_->setText(isFullScreen() ? tr("退出全屏") : tr("进入全屏"));
                }
                scheduleResponsiveLayout();
            });
        }

        for (QScreen* screen : QGuiApplication::screens()) {
            connect(screen, &QScreen::geometryChanged, this, [this](const QRect&) {
                scheduleResponsiveLayout();
                ensureWindowWithinScreen();
            });
            connect(screen, &QScreen::availableGeometryChanged, this, [this](const QRect&) {
                scheduleResponsiveLayout();
                ensureWindowWithinScreen();
            });
            connect(screen, &QScreen::logicalDotsPerInchChanged, this, [this](qreal) {
                scheduleResponsiveLayout();
            });
        }
        screenSignalsConnected_ = true;
    }

    ensureWindowWithinScreen();
    QTimer::singleShot(0, this, [this] {
        ensureWindowWithinScreen();
        scheduleResponsiveLayout();
    });
    applyResponsiveLayout();

    if (!uiEnvironmentLogged_) {
        const QScreen* screen = currentScreen();
        qInfo().noquote()
            << "UI environment:"
            << "qt=" << qVersion()
            << "qpa=" << QGuiApplication::platformName()
            << "screen=" << (screen ? screen->name() : QStringLiteral("<none>"))
            << "geometry=" << (screen ? screen->geometry() : QRect())
            << "available=" << (screen ? screen->availableGeometry() : QRect())
            << "dpr=" << (screen ? screen->devicePixelRatio() : 0.0)
            << "logicalDpi=" << (screen ? screen->logicalDotsPerInch() : 0.0)
            << "physicalDpi=" << (screen ? screen->physicalDotsPerInch() : 0.0)
            << "font=" << QGuiApplication::font().toString()
            << "scaleFactor=" << qEnvironmentVariable("QT_SCALE_FACTOR")
            << "screenScaleFactors=" << qEnvironmentVariable("QT_SCREEN_SCALE_FACTORS")
            << "autoScreenScale=" << qEnvironmentVariable("QT_AUTO_SCREEN_SCALE_FACTOR")
            << "fontDpi=" << qEnvironmentVariable("QT_FONT_DPI")
            << "window=" << frameGeometry()
            << "layout=" << (compactLayout_ ? "compact" : "wide")
            << "panel=" << (controlPanel_ ? controlPanel_->size() : QSize())
            << "plot=" << (plot_ ? plot_->size() : QSize());
        uiEnvironmentLogged_ = true;
    }
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::MouseButtonPress) {
        for (std::size_t i = 0; i < deltaCards_.size(); ++i) {
            if (watched == deltaCards_[i] ||
                watched == deltaCardTitleLabels_[i] ||
                watched == deltaCardValueLabels_[i]) {
                if (activeMarkerCombo_) {
                    activeMarkerCombo_->setCurrentIndex(static_cast<int>(i + 1));
                }
                return true;
            }
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::toggleAcquisition()
{
    const auto state = source_->state();
    if (state == SourceState::Running || state == SourceState::Starting) {
        stopAcquisition();
    } else {
        startAcquisition();
    }
}

void MainWindow::startAcquisition()
{
    if (source_->state() == SourceState::Paused) {
        source_->resume();
        return;
    }
    if (source_->state() == SourceState::Running || source_->state() == SourceState::Starting) {
        return;
    }
    if (source_->state() == SourceState::Error) {
        // Join the failed worker before attempting a clean restart.
        source_->stop();
    }

    configureSourceFromUi();
    pipeline_.clear();
    plot_->setFrame({});
    lastDisplayedPublicationSequence_ = 0;
    lastLatencyPublicationSequence_ = 0;
    displayLatencyCount_ = 0;
    displayLatencyWriteIndex_ = 0;
    if (!source_->start()) {
        QMessageBox::warning(this, tr("启动失败"), tr("无法启动模拟数据源。"));
    }
}

void MainWindow::pauseAcquisition()
{
    source_->pause();
}

void MainWindow::stopAcquisition()
{
    source_->stop();
}

void MainWindow::singleAcquisition()
{
    source_->stop();
    configureSourceFromUi();
    pipeline_.clear();
    plot_->setFrame({});
    lastDisplayedPublicationSequence_ = 0;
    lastLatencyPublicationSequence_ = 0;
    displayLatencyCount_ = 0;
    displayLatencyWriteIndex_ = 0;
    if (!source_->start(AcquisitionMode::SingleFrame)) {
        QMessageBox::warning(this, tr("单次采集失败"), tr("无法启动模拟数据源。"));
    }
}

void MainWindow::toggleFullScreen()
{
    if (isFullScreen()) {
        showNormal();
        fullScreenButton_->setText(tr("进入全屏"));
    } else {
        showFullScreen();
        fullScreenButton_->setText(tr("退出全屏"));
    }
}

void MainWindow::refreshDisplay()
{
    if (renderBenchmarkMode_ != RenderBenchmarkMode::Off) {
        refreshRenderBenchmark();
        return;
    }

    const auto frame = pipeline_.latest();
    if (!frame
        || frame->metadata.publicationSequence == lastDisplayedPublicationSequence_) {
        return;
    }

    if (lastDisplayedPublicationSequence_ != 0
        && frame->metadata.publicationSequence > lastDisplayedPublicationSequence_ + 1U) {
        displaySkippedFrames_ += frame->metadata.publicationSequence
            - lastDisplayedPublicationSequence_ - 1U;
    }
    lastDisplayedPublicationSequence_ = frame->metadata.publicationSequence;
    ++displayedFramesInWindow_;
    ++displayedFramesTotal_;

    // A replayed dump dictates its own centre/span/bin count. Mirror the first
    // frame into the (locked) controls once so the panel does not show stale
    // values from the previous source.
    if (isReplaySource() && !replayGeometrySynced_) {
        replayGeometrySynced_ = true;
        {
            const QSignalBlocker centerBlocker(centerFrequencySpin_);
            const QSignalBlocker spanBlocker(spanSpin_);
            centerFrequencySpin_->setFrequencyHz(frame->metadata.centerFrequencyHz);
            spanSpin_->setFrequencyHz(frame->metadata.spanHz);
        }
        if (fftSizeCombo_) {
            const int sizeIndex =
                fftSizeCombo_->findData(static_cast<int>(frame->metadata.binCount));
            if (sizeIndex >= 0) {
                const QSignalBlocker fftBlocker(fftSizeCombo_);
                fftSizeCombo_->setCurrentIndex(sizeIndex);
            }
        }
        synchronizeStartStopFromCenterSpan();
    }

    plot_->setFrame(frame);
    if (waterfallPlot_ && waterfallPlot_->isVisible()) {
        waterfallPlot_->addFrame(frame);
    }
}

void MainWindow::refreshRenderBenchmark()
{
    if (renderBenchmarkMode_ == RenderBenchmarkMode::Off || !plot_) {
        return;
    }

    if (renderBenchmarkMode_ == RenderBenchmarkMode::Static) {
        if (!benchmarkStaticFrameSent_) {
            const SpectrumFramePtr frame = createBenchmarkFrame(false);
            if (!frame) {
                return;
            }
            plot_->setFrame(frame);
            lastDisplayedPublicationSequence_ = frame->metadata.publicationSequence;
            benchmarkStaticFrameSent_ = true;
        }
        plot_->update();
    } else {
        const SpectrumFramePtr frame = createBenchmarkFrame(true);
        if (!frame) {
            return;
        }
        if (renderBenchmarkMode_ == RenderBenchmarkMode::Trace
            || renderBenchmarkMode_ == RenderBenchmarkMode::Mixed) {
            plot_->setFrame(frame);
        }
        if (waterfallPlot_
            && (renderBenchmarkMode_ == RenderBenchmarkMode::Waterfall
                || renderBenchmarkMode_ == RenderBenchmarkMode::Mixed)) {
            waterfallPlot_->addFrame(frame);
        }
        lastDisplayedPublicationSequence_ = frame->metadata.publicationSequence;
    }

    ++displayedFramesInWindow_;
    ++displayedFramesTotal_;
}

SpectrumFramePtr MainWindow::createBenchmarkFrame(const bool advancePhase)
{
    if (!benchmarkBaseFrame_) {
        auto base = std::make_shared<SpectrumFrame>();
        const int configuredBins = fftSizeCombo_
            ? fftSizeCombo_->currentData().toInt()
            : 16384;
        const int binCount = std::clamp(configuredBins, 1024, 65536);
        base->metadata.binCount = static_cast<std::uint32_t>(binCount);
        base->metadata.centerFrequencyHz = centerFrequencySpin_
            ? centerFrequencySpin_->frequencyHz()
            : 1.0e9;
        base->metadata.spanHz = spanSpin_
            ? spanSpin_->frequencyHz()
            : 200.0e6;
        base->metadata.configurationEpoch = 1U;
        base->bins.resize(static_cast<std::size_t>(binCount));

        const auto addPeak = [&base](const double centerRatio,
                                     const double widthRatio,
                                     const float peakLevel) {
            const std::size_t count = base->bins.size();
            const double center = centerRatio * static_cast<double>(count - 1U);
            const double sigma = std::max(1.0, widthRatio * static_cast<double>(count));
            const int halfWidth = std::max(2, static_cast<int>(std::ceil(sigma * 4.0)));
            const int first = std::max(0, static_cast<int>(center) - halfWidth);
            const int last = std::min(
                static_cast<int>(count) - 1,
                static_cast<int>(center) + halfWidth);
            for (int index = first; index <= last; ++index) {
                const double delta = (static_cast<double>(index) - center) / sigma;
                const float value = peakLevel
                    - static_cast<float>(3.0 * delta * delta);
                base->bins[static_cast<std::size_t>(index)] = std::max(
                    base->bins[static_cast<std::size_t>(index)], value);
            }
        };

        for (int index = 0; index < binCount; ++index) {
            const double x = static_cast<double>(index);
            const float floor = -108.0F
                + static_cast<float>(2.0 * std::sin(x * 0.013))
                + static_cast<float>(0.8 * std::cos(x * 0.071));
            base->bins[static_cast<std::size_t>(index)] = floor;
        }
        addPeak(0.18, 0.008, -22.0F);
        addPeak(0.46, 0.014, -35.0F);
        addPeak(0.73, 0.0035, -16.0F);
        benchmarkBaseFrame_ = std::move(base);
    }

    // Each tick gets its own frame object. The pool only recycles a buffer
    // after its last shared_ptr is dropped, so the offscreen worker never sees
    // its frame rewritten underneath it (a fixed ring of two buffers could be
    // overwritten while a slow render was still reading the older one).
    SpectrumFramePtr frame = benchmarkPool_.acquire(benchmarkBaseFrame_->bins.size());
    if (!frame) {
        return {};
    }
    frame->metadata = benchmarkBaseFrame_->metadata;
    frame->bins.assign(benchmarkBaseFrame_->bins.begin(), benchmarkBaseFrame_->bins.end());
    frame->logBins.clear();

    if (advancePhase && !frame->bins.empty()) {
        const std::size_t count = frame->bins.size();
        const std::size_t center = static_cast<std::size_t>(
            (0.10 + benchmarkPhase_ * 0.80) * static_cast<double>(count - 1U));
        const int halfWidth = std::max(2, static_cast<int>(count / 512U));
        const int first = std::max(0, static_cast<int>(center) - halfWidth);
        const int last = std::min(
            static_cast<int>(count) - 1,
            static_cast<int>(center) + halfWidth);
        for (int index = first; index <= last; ++index) {
            const double normalized =
                static_cast<double>(index - static_cast<int>(center))
                / static_cast<double>(halfWidth);
            frame->bins[static_cast<std::size_t>(index)] = std::max(
                frame->bins[static_cast<std::size_t>(index)],
                static_cast<float>(-14.0 - 20.0 * normalized * normalized));
        }
        benchmarkPhase_ += 0.035;
        if (benchmarkPhase_ >= 1.0) {
            benchmarkPhase_ -= 1.0;
        }
    }

    ++benchmarkSequence_;
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    frame->metadata.sequence = benchmarkSequence_;
    frame->metadata.publicationSequence = benchmarkSequence_;
    frame->metadata.timestampNs = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
    return frame;
}

void MainWindow::refreshStatistics()
{
    const auto sourceStats = source_->statistics();
    const auto pipelineStats = pipeline_.statistics();
    const qint64 displayElapsedMs = std::max<qint64>(1, displayRateTimer_.restart());
    const qint64 paintedElapsedMs = std::max<qint64>(1, paintedRateTimer_.restart());
    displayFramesPerSecond_ = static_cast<double>(displayedFramesInWindow_) * 1000.0
        / static_cast<double>(displayElapsedMs);
    paintedFramesPerSecond_ = static_cast<double>(paintedFramesInWindow_) * 1000.0
        / static_cast<double>(paintedElapsedMs);
    displayedFramesInWindow_ = 0;
    paintedFramesInWindow_ = 0;
    sourceStateLabel_->setText(sourceStateText(source_->state()));
    inputRateLabel_->setText(formatRate(sourceStats.intervalFrameRate, QStringLiteral("FPS")));
    displayRateLabel_->setText(formatRate(displayFramesPerSecond_, QStringLiteral("FPS")));
    dataRateLabel_->setText(formatRate(sourceStats.bytesPerSecond, QStringLiteral("B/s")));
    if (sourceStats.plFrameDrops > 0 || sourceStats.plFftOverflow
        || sourceStats.plRfdcMismatch) {
        QString dropText = QStringLiteral("%1 (PL 组帧 %2")
            .arg(sourceStats.droppedFrames)
            .arg(sourceStats.plFrameDrops);
        if (sourceStats.plFftOverflow) {
            dropText += QStringLiteral(", FIFO 溢出");
        }
        if (sourceStats.plRfdcMismatch) {
            dropText += QStringLiteral(", I/Q 错位");
        }
        dropText += QLatin1Char(')');
        sourceDropLabel_->setText(dropText);
    } else {
        sourceDropLabel_->setText(QString::number(sourceStats.droppedFrames));
    }
    invalidFrameLabel_->setText(QString::number(pipelineStats.invalidFrames));
    processingDropLabel_->setText(QString::number(pipelineStats.processingDrops));
    publishedFrameLabel_->setText(QStringLiteral("%1 / %2")
        .arg(pipelineStats.publishedFrames)
        .arg(pipelineStats.submittedFrames));
    displaySkippedLabel_->setText(QStringLiteral("%1 / %2")
        .arg(displaySkippedFrames_)
        .arg(displayedFramesTotal_));
    uptimeLabel_->setText(QStringLiteral("%1 s").arg(sourceStats.uptimeSeconds, 0, 'f', 1));
    processingTimeLabel_->setText(QStringLiteral("%1 ms")
        .arg(pipelineStats.lastProcessingMilliseconds, 0, 'f', 3));
    renderTimeLabel_->setText(QStringLiteral("%1 ms")
        .arg(plot_->lastPaintMilliseconds(), 0, 'f', 3));
    queueDepthLabel_->setText(QString::number(pipelineStats.queueDepth));
    latencyP95Label_->setText(displayLatencyCount_ > 0U
        ? QStringLiteral("%1 ms").arg(displayLatencyP95(), 0, 'f', 1)
        : QStringLiteral("--"));

    const auto latest = pipeline_.latest();
    if (latest) {
        fftSizeLabel_->setText(QString::number(latest->metadata.binCount));
        const auto now = std::chrono::steady_clock::now().time_since_epoch();
        const auto nowNs = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
        const double ageMs = nowNs >= latest->metadata.timestampNs
            ? static_cast<double>(nowNs - latest->metadata.timestampNs) / 1.0e6
            : 0.0;
        latencyLabel_->setText(QStringLiteral("%1 ms").arg(ageMs, 0, 'f', 1));
    } else {
        latencyLabel_->setText(QStringLiteral("--"));
        fftSizeLabel_->setText(fftSizeCombo_->currentText());
    }

    if (statusMetricsLabel_) {
        QString modeTag;
        if (plot_->renderMode() == SpectrumPlotWidget::RenderMode::Direct) {
            modeTag = tr("[直绘]");
        } else if (plot_->isLastPaintOffscreen()) {
            modeTag = tr("[离屏]");
        } else {
            modeTag = tr("[同步兜底]");
        }
        statusMetricsLabel_->setText(tr("显示: %1 | 渲染: %2 ms %3 | 处理: %4 ms | P95延时: %5 | 队列: %6")
            .arg(displayRateLabel_->text())
            .arg(plot_->lastPaintMilliseconds(), 0, 'f', 1)
            .arg(modeTag)
            .arg(pipelineStats.lastProcessingMilliseconds, 0, 'f', 2)
            .arg(latencyP95Label_->text())
            .arg(pipelineStats.queueDepth));

        static int statLogCounter = 0;
        if (++statLogCounter >= 4) {
            statLogCounter = 0;
            qInfo().noquote() << statusMetricsLabel_->text();
        }
    }

    if (renderDiagnosticsEnabled_ && plot_) {
        const SpectrumRenderDiagnostics plotMetrics = plot_->renderDiagnostics();
        const WaterfallRenderDiagnostics waterfallMetrics =
            waterfallPlot_ ? waterfallPlot_->renderDiagnostics()
                           : WaterfallRenderDiagnostics {};
        const auto timingText = [](const TimingSummary& timing) {
            return QStringLiteral("%1/%2/%3/%4")
                .arg(timing.lastMs, 0, 'f', 2)
                .arg(timing.p50Ms, 0, 'f', 2)
                .arg(timing.p95Ms, 0, 'f', 2)
                .arg(timing.p99Ms, 0, 'f', 2);
        };
        qInfo().noquote().nospace()
            << "Render diagnostics: mode=" << spectrumRenderMode()
            << " benchmark=" << renderBenchmarkMode()
            << " targetFps=" << displayRefreshRate_
            << " displayFps=" << QString::number(displayFramesPerSecond_, 'f', 1)
            << " paintedFps=" << QString::number(paintedFramesPerSecond_, 'f', 1)
            << " paint(last/p50/p95/p99)=" << timingText(plotMetrics.guiPaint) << "ms"
            << " render=" << timingText(plotMetrics.renderTotal) << "ms"
            << " geometry=" << timingText(plotMetrics.geometry) << "ms"
            << " staticBuild=" << timingText(plotMetrics.staticBuild) << "ms"
            << " staticRestore=" << timingText(plotMetrics.staticRestore) << "ms"
            << " trace=" << timingText(plotMetrics.trace) << "ms"
            << " pendingOverwrite=" << plotMetrics.pendingOverwriteCount
            << " syncFallback=" << plotMetrics.syncFallbackCount
            << " directPaints=" << plotMetrics.directPaintCount
            << " offscreenPaints=" << plotMetrics.offscreenPaintCount
            << " waterfallIngest=" << timingText(waterfallMetrics.ingest) << "ms"
            << " waterfallPaint=" << timingText(waterfallMetrics.paint) << "ms"
            << " qtPaintLatencyP95="
            << (displayLatencyCount_ > 0U ? displayLatencyP95() : 0.0) << "ms";
    }
}

void MainWindow::applySourceConfiguration()
{
    synchronizeStartStopFromCenterSpan();
    fullRangeCenterHz_ = centerFrequencySpin_->frequencyHz();
    fullRangeSpanHz_ = spanSpin_->frequencyHz();
    configureSourceFromUi();
}

void MainWindow::applyNonFrequencySourceConfiguration()
{
    if (simulationControl_
        && sweepStartFrequencySpin_->frequencyHz() >= sweepStopFrequencySpin_->frequencyHz()) {
        const QSignalBlocker blocker(sweepStopFrequencySpin_);
        sweepStopFrequencySpin_->setFrequencyHz(sweepStartFrequencySpin_->frequencyHz() + 1.0e3);
    }
    configureSourceFromUi();
}

void MainWindow::applyStartStopConfiguration()
{
    double startHz = startFrequencySpin_->frequencyHz();
    double stopHz = stopFrequencySpin_->frequencyHz();
    if (stopHz <= startHz) {
        stopHz = startHz + 1.0e3;
    }
    const double spanHz = std::clamp(stopHz - startHz,
                                      spanSpin_->minimumFrequencyHz(), spanSpin_->maximumFrequencyHz());
    const double centerHz = std::clamp((startHz + stopHz) * 0.5,
                                        centerFrequencySpin_->minimumFrequencyHz(),
                                        centerFrequencySpin_->maximumFrequencyHz());
    {
        const QSignalBlocker centerBlocker(centerFrequencySpin_);
        const QSignalBlocker spanBlocker(spanSpin_);
        centerFrequencySpin_->setFrequencyHz(centerHz);
        spanSpin_->setFrequencyHz(spanHz);
    }
    applySourceConfiguration();
}

void MainWindow::configureSourceFromUi()
{
    if (simulationControl_) {
        simulationControl_->configure(configurationFromUi());
    } else if (auto* dmaSource = dynamic_cast<DmaSpectrumSource*>(source_.get())) {
        auto cfg = dmaSource->configuration();
        if (centerFrequencySpin_) {
            cfg.centerFrequencyHz = centerFrequencySpin_->frequencyHz();
        }
        if (spanSpin_) {
            cfg.spanHz = spanSpin_->frequencyHz();
        }
        if (dmaModeCombo_) {
            cfg.dmaMode = static_cast<std::uint8_t>(
                std::clamp(dmaModeCombo_->currentData().toInt(), 1, 3));
        }
        if (cicRateSpin_) {
            cfg.cicRate = normalizeCicRate(static_cast<std::uint16_t>(
                std::clamp(cicRateSpin_->value(), 1, 8192)));
        }
        if (cicTruncSpin_) {
            cfg.cicTrunc = static_cast<std::uint8_t>(
                std::clamp(cicTruncSpin_->value(), 0, 80));
        }
        if (hbLevelSpin_) {
            cfg.hbLevel = static_cast<std::uint8_t>(
                std::clamp(hbLevelSpin_->value(), 0, 6));
        }
        if (maxHoldFramesSpin_) {
            cfg.maxHoldFrames = static_cast<std::uint16_t>(
                std::clamp(maxHoldFramesSpin_->value(), 1, 65535));
            cfg.accumulationFrames = cfg.maxHoldFrames;
        }
        if (ddsFrequencySpin_) {
            cfg.ddsFrequencyHz = ddsFrequencySpin_->frequencyHz();
        }

        // The hardware FFT is fixed at 1024 points. Its complex FFT span is
        // exactly the post-decimation sample rate:
        //   312.5 MSPS / (CIC_RATE x 2^HB_LEVEL)
        cfg.binCount = 1024U;
        cfg.hardwareSpanHz = static_cast<std::uint64_t>(std::llround(
            plDecimatedSampleRateHz(cfg.cicRate, cfg.hbLevel)));
        // DMA frames are always rendered at the hardware FFT span. The
        // display-span control is locked to the same value in DMA mode.
        cfg.spanHz = static_cast<double>(cfg.hardwareSpanHz);

        // Centre frequency and NCO are one physical parameter.  The RFDC can
        // only down-convert inside the first Nyquist zone, so keep the whole
        // analysis band in range and encode the result as the 48 bit NCO word.
        {
            const double halfSpan = static_cast<double>(cfg.hardwareSpanHz) * 0.5;
            const double limit = ncoFrequencyLimitHz();
            if (cfg.centerFrequencyHz == 0U) {
                cfg.centerFrequencyHz = static_cast<std::uint64_t>(
                    std::llround(kRfadcNcoCenterHz));
            }
            const double maxCenter = limit - halfSpan;
            // In DDS mode the centre is only an axis label; in ADC mode it is
            // the NCO itself and must stay inside the first Nyquist zone.
            if (cfg.dmaMode >= 2U && maxCenter > halfSpan) {
                const double requested = static_cast<double>(cfg.centerFrequencyHz);
                const double clamped = std::clamp(requested, halfSpan, maxCenter);
                cfg.centerFrequencyHz = static_cast<std::uint64_t>(
                    std::llround(clamped));
                if (centerFrequencySpin_
                    && std::fabs(clamped - requested) > 1.0) {
                    // Keep the control honest: show the value the hardware got.
                    const QSignalBlocker blocker(centerFrequencySpin_);
                    centerFrequencySpin_->setFrequencyHz(clamped);
                }
            }
            std::uint64_t word = cfg.ncoFrequencyWord;
            if (ncoFrequencyWord(static_cast<double>(cfg.centerFrequencyHz), word)) {
                cfg.ncoFrequencyWord = word;
            }
        }
        cfg.traceMode = 1U; // PL data path implements Max Hold.
        cfg.frameBytes = 2112U;
        ++cfg.configEpoch;
        dmaSource->setConfiguration(cfg);
    }
    refreshDisplay();
}

void MainWindow::applyTraceConfiguration()
{
    const auto mode = static_cast<TraceMode>(traceModeCombo_->currentData().toInt());
    const bool isDma = usesFixedFrameGeometry();
    pipeline_.setAverageCount(static_cast<std::size_t>(averageCountSpin_->value()));
    pipeline_.setTraceMode(mode);
    averageCountSpin_->setEnabled(!isDma && mode == TraceMode::Average);
}

void MainWindow::applyAmplitudeScale()
{
    if (bottomLevelSpin_->value() >= referenceLevelSpin_->value()) {
        const QSignalBlocker blocker(bottomLevelSpin_);
        bottomLevelSpin_->setValue(referenceLevelSpin_->value() - 10.0);
    }
    {
        const QSignalBlocker blocker(verticalScaleSpin_);
        verticalScaleSpin_->setValue(
            (referenceLevelSpin_->value() - bottomLevelSpin_->value()) / 10.0);
    }
    plot_->setAmplitudeScale(static_cast<float>(referenceLevelSpin_->value()),
                             static_cast<float>(bottomLevelSpin_->value()));
    if (waterfallPlot_) {
        waterfallPlot_->setAmplitudeScale(static_cast<float>(referenceLevelSpin_->value()),
                                          static_cast<float>(bottomLevelSpin_->value()));
    }
}

void MainWindow::applyVerticalScale()
{
    const double requestedBottom = referenceLevelSpin_->value()
        - verticalScaleSpin_->value() * 10.0;
    {
        const QSignalBlocker blocker(bottomLevelSpin_);
        bottomLevelSpin_->setValue(requestedBottom);
    }
    applyAmplitudeScale();
}

void MainWindow::applyPlotAppearance()
{
    if (!plot_) {
        return;
    }
    const QColor traceColor = (plotColorPreset_ >= 0 && plotColorPreset_ < static_cast<int>(kClassicTraceRgb.size()))
        ? QColor(kClassicTraceRgb[plotColorPreset_])
        : (customTraceColor_.isValid() ? customTraceColor_ : QColor(0, 235, 180));

    plot_->setAppearance(traceColor,
                         plotLineWidth_,
                         plotGridVisible_,
                         plotTheme_,
                         customThemeColor_);
}

void MainWindow::setPlotTheme(const int themeIndex)
{
    plotTheme_ = themeIndex;
    if (themeActionGroup_) {
        for (auto* action : themeActionGroup_->actions()) {
            if (action->data().toInt() == themeIndex) {
                const QSignalBlocker blocker(themeActionGroup_);
                action->setChecked(true);
                break;
            }
        }
    }
    applyPlotAppearance();
}

void MainWindow::chooseCustomThemeColor()
{
    const QColor initial = customThemeColor_.isValid() ? customThemeColor_ : QColor(4, 9, 14);
    const QColor chosen = QColorDialog::getColor(initial, this, tr("选择绘图区自定义背景颜色"));
    if (chosen.isValid()) {
        customThemeColor_ = chosen;
        plotTheme_ = 4; // Custom
        if (customThemeAction_) {
            QPixmap pix(14, 14);
            pix.fill(chosen);
            customThemeAction_->setIcon(QIcon(pix));
            const QSignalBlocker blocker(themeActionGroup_);
            customThemeAction_->setChecked(true);
        }
        applyPlotAppearance();
    } else {
        setPlotTheme(plotTheme_);
    }
}

void MainWindow::setTraceColorPreset(const int presetIndex)
{
    plotColorPreset_ = presetIndex;
    if (traceColorActionGroup_) {
        for (auto* action : traceColorActionGroup_->actions()) {
            if (action->data().toInt() == presetIndex) {
                const QSignalBlocker blocker(traceColorActionGroup_);
                action->setChecked(true);
                break;
            }
        }
    }
    applyPlotAppearance();
}

void MainWindow::chooseCustomTraceColor()
{
    const QColor initial = customTraceColor_.isValid() ? customTraceColor_ : QColor(0, 235, 180);
    const QColor chosen = QColorDialog::getColor(initial, this, tr("选择自定义曲线颜色"));
    if (chosen.isValid()) {
        customTraceColor_ = chosen;
        plotColorPreset_ = 6; // Custom
        if (customTraceColorAction_) {
            QPixmap pix(14, 14);
            pix.fill(chosen);
            customTraceColorAction_->setIcon(QIcon(pix));
            const QSignalBlocker blocker(traceColorActionGroup_);
            customTraceColorAction_->setChecked(true);
        }
        applyPlotAppearance();
    } else {
        setTraceColorPreset(plotColorPreset_);
    }
}

void MainWindow::setTraceLineWidth(const int width)
{
    plotLineWidth_ = std::clamp(width, 1, 4);
    if (lineWidthActionGroup_) {
        for (auto* action : lineWidthActionGroup_->actions()) {
            if (action->data().toInt() == plotLineWidth_) {
                const QSignalBlocker blocker(lineWidthActionGroup_);
                action->setChecked(true);
                break;
            }
        }
    }
    applyPlotAppearance();
}

void MainWindow::setGridVisible(const bool visible)
{
    plotGridVisible_ = visible;
    if (gridAction_ && gridAction_->isChecked() != visible) {
        const QSignalBlocker blocker(gridAction_);
        gridAction_->setChecked(visible);
    }
    applyPlotAppearance();
}

void MainWindow::setDisplayViewMode(const int mode)
{
    if (displayViewModeCombo_) {
        const int index = displayViewModeCombo_->findData(mode);
        if (index >= 0 && displayViewModeCombo_->currentIndex() != index) {
            const QSignalBlocker blocker(displayViewModeCombo_);
            displayViewModeCombo_->setCurrentIndex(index);
        }
    }
    if (viewModeActionGroup_) {
        for (auto* action : viewModeActionGroup_->actions()) {
            if (action->data().toInt() == mode) {
                const QSignalBlocker blocker(viewModeActionGroup_);
                action->setChecked(true);
                break;
            }
        }
    }
    applyDisplayViewMode();
}

void MainWindow::setWaterfallColormap(const int colormap)
{
    if (waterfallColormapCombo_) {
        const int index = waterfallColormapCombo_->findData(colormap);
        if (index >= 0 && waterfallColormapCombo_->currentIndex() != index) {
            const QSignalBlocker blocker(waterfallColormapCombo_);
            waterfallColormapCombo_->setCurrentIndex(index);
        }
    }
    if (colormapActionGroup_) {
        for (auto* action : colormapActionGroup_->actions()) {
            if (action->data().toInt() == colormap) {
                const QSignalBlocker blocker(colormapActionGroup_);
                action->setChecked(true);
                break;
            }
        }
    }
    applyWaterfallSettings();
}

void MainWindow::applyDisplayViewMode()
{
    if (!plot_ || !waterfallPlot_ || !displayViewModeCombo_) {
        return;
    }
    const int mode = displayViewModeCombo_->currentData().toInt();
    switch (mode) {
    case 0:
        plot_->show();
        waterfallPlot_->hide();
        break;
    case 1:
        plot_->hide();
        waterfallPlot_->show();
        break;
    case 2:
    default:
        plot_->show();
        waterfallPlot_->show();
        break;
    }
}

void MainWindow::applyWaterfallSettings()
{
    if (!waterfallPlot_ || !waterfallColormapCombo_ || !waterfallHistorySpin_) {
        return;
    }
    waterfallPlot_->setColormap(static_cast<ColormapPreset>(
        waterfallColormapCombo_->currentData().toInt()));
    waterfallPlot_->setHistoryDepth(waterfallHistorySpin_->value());
}

void MainWindow::autoRangeAmplitude()
{
    const auto frame = pipeline_.latest();
    if (!frame || frame->binCount() == 0U) {
        return;
    }
    double minimum = std::numeric_limits<double>::infinity();
    double maximum = -std::numeric_limits<double>::infinity();
    for (std::size_t index = 0; index < frame->binCount(); ++index) {
        const double value = static_cast<double>(frame->binDb(index));
        minimum = std::min(minimum, value);
        maximum = std::max(maximum, value);
    }
    const double dataRange = std::max(20.0, maximum - minimum);
    const double margin = std::max(3.0, dataRange * 0.1);
    double reference = std::ceil((maximum + margin) / 10.0) * 10.0;
    double bottom = std::floor((minimum - margin) / 10.0) * 10.0;
    reference = std::clamp(reference,
                           referenceLevelSpin_->minimum(), referenceLevelSpin_->maximum());
    bottom = std::clamp(bottom,
                        bottomLevelSpin_->minimum(), bottomLevelSpin_->maximum());
    if (bottom >= reference) {
        bottom = std::max(bottomLevelSpin_->minimum(), reference - 10.0);
    }
    {
        const QSignalBlocker referenceBlocker(referenceLevelSpin_);
        const QSignalBlocker bottomBlocker(bottomLevelSpin_);
        referenceLevelSpin_->setValue(reference);
        bottomLevelSpin_->setValue(bottom);
    }
    applyAmplitudeScale();
}

void MainWindow::setQuickSpan(const double spanHz)
{
    double targetSpanHz = spanHz;
    if (dynamic_cast<DmaSpectrumSource*>(source_.get()) != nullptr
        && cicRateSpin_ && hbLevelSpin_) {
        targetSpanHz = plDecimatedSampleRateHz(
            static_cast<std::uint16_t>(cicRateSpin_->value()),
            static_cast<std::uint8_t>(hbLevelSpin_->value()));
    }
    const double clamped = std::clamp(targetSpanHz,
                                      spanSpin_->minimumFrequencyHz(),
                                      spanSpin_->maximumFrequencyHz());
    {
        const QSignalBlocker blocker(spanSpin_);
        spanSpin_->setFrequencyHz(clamped);
    }
    applySourceConfiguration();
}

void MainWindow::autoTune()
{
    double targetCenterHz = 0.0;
    double targetSpanHz = 100.0e6;
    float peakAmpDbfs = -20.0F;
    double measuredBaseWidthHz = 0.0;
    bool foundSignal = false;

    if (simulationControl_) {
        const auto config = simulationControl_->configuration();
        float maxToneAmp = -1000.0F;
        double maxToneFreq = 0.0;
        double maxToneWidth = 0.0;

        for (const auto& tone : config.tones) {
            if (tone.enabled && tone.amplitudeDbfs > maxToneAmp) {
                maxToneAmp = tone.amplitudeDbfs;
                maxToneFreq = tone.frequencyHz;
                maxToneWidth = tone.widthHz;
                foundSignal = true;
            }
        }

        if (!foundSignal && !config.tones.empty()) {
            for (const auto& tone : config.tones) {
                if (tone.amplitudeDbfs > maxToneAmp) {
                    maxToneAmp = tone.amplitudeDbfs;
                    maxToneFreq = tone.frequencyHz;
                    maxToneWidth = tone.widthHz;
                }
            }
            if (tone1EnabledCheck_) {
                const QSignalBlocker blocker(tone1EnabledCheck_);
                tone1EnabledCheck_->setChecked(true);
            }
            foundSignal = true;
        }

        if (config.sweepEnabled && config.sweepAmplitudeDbfs > maxToneAmp) {
            maxToneAmp = config.sweepAmplitudeDbfs;
            maxToneFreq = (config.sweepStartHz + config.sweepStopHz) * 0.5;
            maxToneWidth = std::abs(config.sweepStopHz - config.sweepStartHz) / 12.0;
            foundSignal = true;
        }

        if (foundSignal) {
            targetCenterHz = maxToneFreq;
            peakAmpDbfs = maxToneAmp;
            if (maxToneWidth > 0.0) {
                measuredBaseWidthHz = 12.0 * maxToneWidth;
            }
        }
    }

    // Inspect the actual spectrum frame to refine peak position and base width
    const auto frame = pipeline_.latest();
    if (frame && frame->binCount() > 0U) {
        std::size_t maxBin = 0U;
        float framePeakAmp = frame->binDb(0);
        for (std::size_t index = 1U; index < frame->binCount(); ++index) {
            const float value = frame->binDb(index);
            if (value > framePeakAmp) {
                framePeakAmp = value;
                maxBin = index;
            }
        }

        if (!foundSignal || framePeakAmp > peakAmpDbfs - 10.0F) {
            const double binFreq = FrequencyMapper::frequencyForBin(frame->metadata, maxBin);
            const double binRes = frame->metadata.spanHz / static_cast<double>(frame->binCount());
            const float noiseFloor = noiseFloorSpin_ ? static_cast<float>(noiseFloorSpin_->value()) : -110.0F;
            const float threshold = std::max(noiseFloor + 3.0F, framePeakAmp - 50.0F);

            // Search left for base boundary
            std::size_t leftBin = maxBin;
            while (leftBin > 0 && frame->binDb(leftBin) > threshold) {
                if (leftBin + 1 < frame->binCount() && leftBin > 1
                    && frame->binDb(leftBin) < framePeakAmp - 20.0F
                    && frame->binDb(leftBin) < frame->binDb(leftBin - 1)
                    && frame->binDb(leftBin) < frame->binDb(leftBin + 1)) {
                    break;
                }
                --leftBin;
            }

            // Search right for base boundary
            std::size_t rightBin = maxBin;
            while (rightBin + 1 < frame->binCount() && frame->binDb(rightBin) > threshold) {
                if (rightBin > 0 && rightBin + 2 < frame->binCount()
                    && frame->binDb(rightBin) < framePeakAmp - 20.0F
                    && frame->binDb(rightBin) < frame->binDb(rightBin + 1)
                    && frame->binDb(rightBin) < frame->binDb(rightBin - 1)) {
                    break;
                }
                ++rightBin;
            }

            const double frameBaseWidth = std::max(2.0 * binRes, static_cast<double>(rightBin - leftBin) * binRes);

            if (!foundSignal) {
                targetCenterHz = binFreq;
                peakAmpDbfs = framePeakAmp;
                measuredBaseWidthHz = frameBaseWidth;
                foundSignal = true;
            } else if (measuredBaseWidthHz <= 0.0) {
                measuredBaseWidthHz = frameBaseWidth;
            }
        }
    }

    if (!foundSignal) {
        targetCenterHz = fullRangeCenterHz_ > 0.0 ? fullRangeCenterHz_ : 1000.0e6;
        measuredBaseWidthHz = 40.0e6;
        peakAmpDbfs = -10.0F;
    }

    // Scale the peak signal so its full base width occupies exactly ~2 divisions (20% of the 10-div screen)
    const double effectiveBaseWidth = std::max(2.0e6, measuredBaseWidthHz);
    targetSpanHz = std::clamp(effectiveBaseWidth * 5.0,
                              spanSpin_->minimumFrequencyHz(),
                              spanSpin_->maximumFrequencyHz());

    {
        const QSignalBlocker centerBlocker(centerFrequencySpin_);
        const QSignalBlocker spanBlocker(spanSpin_);
        centerFrequencySpin_->setFrequencyHz(targetCenterHz);
        spanSpin_->setFrequencyHz(targetSpanHz);
    }
    synchronizeStartStopFromCenterSpan();

    // Amplitude scaling:
    // Peak is ~1 division from top; noise floor is ~1 division from bottom
    const double noiseFloor = noiseFloorSpin_ ? noiseFloorSpin_->value() : -110.0;
    const double peakToNoise = std::max(20.0, static_cast<double>(peakAmpDbfs) - noiseFloor);
    const double scale = std::clamp(std::ceil((peakToNoise / 8.0) / 2.0) * 2.0, 5.0, 25.0);
    const double refLevel = std::ceil((static_cast<double>(peakAmpDbfs) + scale) / 10.0) * 10.0;
    const double bottomLevel = refLevel - 10.0 * scale;

    {
        const QSignalBlocker refBlocker(referenceLevelSpin_);
        const QSignalBlocker bottomBlocker(bottomLevelSpin_);
        const QSignalBlocker scaleBlocker(verticalScaleSpin_);
        referenceLevelSpin_->setValue(std::clamp(refLevel, referenceLevelSpin_->minimum(), referenceLevelSpin_->maximum()));
        bottomLevelSpin_->setValue(std::clamp(bottomLevel, bottomLevelSpin_->minimum(), bottomLevelSpin_->maximum()));
        verticalScaleSpin_->setValue(scale);
    }
    applyAmplitudeScale();
    applySourceConfiguration();

    if (plot_) {
        plot_->setMarkerEnabled(0, true);
        plot_->setMarkerFrequency(0, targetCenterHz);
        plot_->setActiveMarker(0);
        refreshMarkerLabels();
    }
    refreshDisplay();
}

void MainWindow::markerToCenter()
{
    if (!plot_ || !centerFrequencySpin_) {
        return;
    }
    const auto active = plot_->activeMarker();
    const auto measurement = plot_->markerMeasurement(active);
    if (!measurement.valid) {
        return;
    }
    centerFrequencySpin_->setFrequencyHz(measurement.frequencyHz);
    applySourceConfiguration();
}

void MainWindow::handleMarkerEnableToggled(const bool enabled)
{
    if (!plot_) {
        return;
    }
    const auto active = plot_->activeMarker();
    plot_->setMarkerEnabled(active, enabled);
    refreshMarkerLabels();
}

void MainWindow::applyMarkerFrequencyFromUi()
{
    if (!plot_ || !markerFrequencySpin_) {
        return;
    }
    const auto active = plot_->activeMarker();
    plot_->setMarkerFrequency(active, markerFrequencySpin_->frequencyHz());
    refreshMarkerLabels();
}

void MainWindow::synchronizeStartStopFromCenterSpan()
{
    const double centerHz = centerFrequencySpin_->frequencyHz();
    const double halfSpanHz = spanSpin_->frequencyHz() * 0.5;
    const QSignalBlocker startBlocker(startFrequencySpin_);
    const QSignalBlocker stopBlocker(stopFrequencySpin_);
    startFrequencySpin_->setFrequencyHz(centerHz - halfSpanHz, false);
    stopFrequencySpin_->setFrequencyHz(centerHz + halfSpanHz, false);
}

void MainWindow::handleSourceState(const int stateValue)
{
    updateButtonStates(static_cast<SourceState>(stateValue));
}

void MainWindow::handleMarkerChanged(const double,
                                     const float,
                                     const QString&,
                                     const bool)
{
    refreshMarkerLabels();
}

void MainWindow::refreshMarkerLabels()
{
    if (!plot_ || !markerLabel_ || !activeMarkerDeltaLabel_ || !markerTable_) {
        return;
    }
    const std::size_t active = plot_->activeMarker();
    const auto frame = plot_->frame();
    const QString unit = frame
        ? QString::fromLatin1(amplitudeUnitSymbol(frame->metadata.unit))
        : QStringLiteral("dBFS");

    const std::array<QColor, kSpectrumMarkerCount> markerColors {
        QColor(255, 213, 79), QColor(0, 229, 255), QColor(255, 64, 129), QColor(0, 230, 118)
    };

    // 1. 同步活动标记的控件状态
    const bool isActEnabled = plot_->isMarkerEnabled(active);
    if (markerEnabledCheck_) {
        const QSignalBlocker blocker(markerEnabledCheck_);
        markerEnabledCheck_->setChecked(isActEnabled);
        markerEnabledCheck_->setText(tr("启用 M%1").arg(active + 1U));
    }
    if (markerFrequencySpin_) {
        markerFrequencySpin_->setEnabled(isActEnabled);
        const auto freq = plot_->markerFrequency(active);
        if (freq && !markerFrequencySpin_->hasFocus()) {
            const QSignalBlocker blocker(markerFrequencySpin_);
            markerFrequencySpin_->setFrequencyHz(*freq, false);
        }
    }

    // 更新活动卡片外框发光主题色
    auto* activeCard = findChild<QFrame*>(QStringLiteral("activeMarkerCard"));
    if (activeCard) {
        activeCard->setStyleSheet(QStringLiteral(
            "QFrame#activeMarkerCard {"
            "  background-color: #071018;"
            "  border: 1.5px solid %1;"
            "  border-radius: 6px;"
            "  padding: 6px 10px;"
            "}"
        ).arg(markerColors[active].name()));
    }

    // 2. 更新活动标记读数主卡片 (Active Marker Card)
    const MarkerMeasurement activeMeasure = plot_->markerMeasurement(active);
    if (activeMeasure.valid) {
        const QString targetText = tr("● M%1 频率: %2\n   幅度: %3 %4%5")
            .arg(active + 1U)
            .arg(formatFrequency(activeMeasure.frequencyHz))
            .arg(activeMeasure.amplitude, 0, 'f', 2)
            .arg(unit)
            .arg(frame && frame->metadata.calibrated ? QString() : tr(" (未校准)"));
        if (markerLabel_->text() != targetText) {
            markerLabel_->setText(targetText);
        }
        const QString targetStyle = QStringLiteral("color: %1; font-weight: bold; line-height: 140%;").arg(markerColors[active].name());
        if (markerLabel_->styleSheet() != targetStyle) {
            markerLabel_->setStyleSheet(targetStyle);
        }
    } else {
        const QString targetText = tr("○ M%1 未启用\n(点击上方启用或搜索峰值)").arg(active + 1U);
        if (markerLabel_->text() != targetText) {
            markerLabel_->setText(targetText);
        }
        const QString targetStyle = QStringLiteral("color: #78909C; font-weight: normal;");
        if (markerLabel_->styleSheet() != targetStyle) {
            markerLabel_->setStyleSheet(targetStyle);
        }
    }

    // 3. 自动计算活动标记的 Delta 差分值
    QString deltaTargetText;
    if (active == 0U) {
        bool hasOther = false;
        for (std::size_t i = 1; i < kSpectrumMarkerCount; ++i) {
            if (plot_->isMarkerEnabled(i)) {
                const auto d = plot_->deltaMarkerMeasurement(i, 0U);
                if (d.valid) {
                    const QString signA = d.amplitudeDelta >= 0 ? QStringLiteral("+") : QString();
                    deltaTargetText = tr("M1 [基准] | M%1 差分: ΔF = %2, ΔA = %3%4 %5")
                        .arg(i + 1U)
                        .arg(formatFrequencyDelta(d.frequencyDeltaHz))
                        .arg(signA)
                        .arg(d.amplitudeDelta, 0, 'f', 2)
                        .arg(unit);
                    hasOther = true;
                    break;
                }
            }
        }
        if (!hasOther) {
            deltaTargetText = tr("M1 [基准参考] (启用多个标记自动计算 Δ)");
        }
    } else {
        const auto d = plot_->deltaMarkerMeasurement(active, 0U);
        if (d.valid) {
            const QString signA = d.amplitudeDelta >= 0 ? QStringLiteral("+") : QString();
            deltaTargetText = tr("Δ(M%1 - M1):  %2  |  %3%4 %5")
                .arg(active + 1U)
                .arg(formatFrequencyDelta(d.frequencyDeltaHz))
                .arg(signA)
                .arg(d.amplitudeDelta, 0, 'f', 2)
                .arg(unit);
        } else if (isActEnabled && !plot_->isMarkerEnabled(0U)) {
            deltaTargetText = tr("Δ(M%1): 缺失基准 (需启用 M1)").arg(active + 1U);
        } else {
            deltaTargetText = tr("Δ 差分: ---");
        }
    }
    if (activeMarkerDeltaLabel_->text() != deltaTargetText) {
        activeMarkerDeltaLabel_->setText(deltaTargetText);
    }

    // 4. 更新全标记多路读数表 (Multi-Marker Table M1~M4)
    auto updateItemText = [](QTableWidgetItem* item, const QString& text) {
        if (item && item->text() != text) {
            item->setText(text);
        }
    };
    auto updateItemBg = [](QTableWidgetItem* item, const QColor& color) {
        if (item && item->background() != QBrush(color)) {
            item->setBackground(color);
        }
    };

    for (std::size_t i = 0; i < kSpectrumMarkerCount; ++i) {
        const MarkerMeasurement m = plot_->markerMeasurement(i);
        auto* itemM = markerTable_->item(static_cast<int>(i), 0);
        auto* itemF = markerTable_->item(static_cast<int>(i), 1);
        auto* itemA = markerTable_->item(static_cast<int>(i), 2);
        auto* itemD = markerTable_->item(static_cast<int>(i), 3);

        const bool isRowActive = (i == active);

        if (m.valid) {
            updateItemText(itemF, formatFrequency(m.frequencyHz));
            updateItemText(itemA, QStringLiteral("%1 %2").arg(m.amplitude, 0, 'f', 2).arg(unit));
            if (i == 0U) {
                updateItemText(itemD, tr("[基准参考]"));
            } else {
                const auto d = plot_->deltaMarkerMeasurement(i, 0U);
                if (d.valid) {
                    const QString signA = d.amplitudeDelta >= 0 ? QStringLiteral("+") : QString();
                    updateItemText(itemD, QStringLiteral("ΔF: %1, ΔA: %2%3 dB")
                        .arg(formatFrequencyDelta(d.frequencyDeltaHz))
                        .arg(signA)
                        .arg(d.amplitudeDelta, 0, 'f', 2));
                } else {
                    updateItemText(itemD, QStringLiteral("--"));
                }
            }
            updateItemText(itemM, QStringLiteral("● M%1%2").arg(i + 1U).arg(i == 0 ? tr(" [Ref]") : QString()));
        } else {
            updateItemText(itemF, QStringLiteral("--"));
            updateItemText(itemA, QStringLiteral("--"));
            updateItemText(itemD, i == 0 ? tr("[基准]") : QStringLiteral("--"));
            updateItemText(itemM, QStringLiteral("○ M%1").arg(i + 1U));
        }

        const QColor rowBg = isRowActive ? QColor(0, 229, 255, 36) : QColor(0, 0, 0, 0);
        for (int col = 0; col < 4; ++col) {
            updateItemBg(markerTable_->item(static_cast<int>(i), col), rowBg);
        }
    }

    // 5. 更新全标记多路差分卡片看板 (Delta Cards M2~M4 vs M1)
    const bool m1Enabled = plot_->isMarkerEnabled(0U);
    for (std::size_t i = 0; i < 3; ++i) {
        if (!deltaCards_[i] || !deltaCardTitleLabels_[i] || !deltaCardValueLabels_[i]) {
            continue;
        }
        const std::size_t markerIdx = i + 1U;
        const bool mEnabled = plot_->isMarkerEnabled(markerIdx);
        const bool isCardActive = (markerIdx == active);

        const QString activeBorder = isCardActive
            ? QStringLiteral("border: 1.5px solid %1; background-color: #0E2233;").arg(markerColors[markerIdx].name())
            : QStringLiteral("border: 1px solid #1E3347; background-color: #0A141E;");
        deltaCards_[i]->setStyleSheet(QStringLiteral(
            "QFrame {"
            "  %1"
            "  border-radius: 5px;"
            "  padding: 4px 8px;"
            "}"
            "QFrame:hover {"
            "  background-color: #12283D;"
            "  border: 1px solid %2;"
            "}"
        ).arg(activeBorder, markerColors[markerIdx].name()));

        if (mEnabled && m1Enabled) {
            const auto d = plot_->deltaMarkerMeasurement(markerIdx, 0U);
            if (d.valid) {
                const QString signA = d.amplitudeDelta >= 0 ? QStringLiteral("+") : QString();
                deltaCardTitleLabels_[i]->setText(
                    QStringLiteral("● M%1 - M1 (%2)").arg(markerIdx + 1U).arg(isCardActive ? tr("当前活动") : tr("有效")));
                deltaCardValueLabels_[i]->setText(
                    QStringLiteral("ΔF: %1\nΔA: %2%3 dB")
                        .arg(formatFrequencyDelta(d.frequencyDeltaHz))
                        .arg(signA)
                        .arg(d.amplitudeDelta, 0, 'f', 2));
                deltaCardValueLabels_[i]->setStyleSheet(QStringLiteral("color: #FFFFFF; font-weight: bold;"));
                continue;
            }
        }

        if (!m1Enabled && mEnabled) {
            deltaCardTitleLabels_[i]->setText(QStringLiteral("○ M%1 - M1 (缺失基准)").arg(markerIdx + 1U));
            deltaCardValueLabels_[i]->setText(tr("需启用 M1 作为参考基准"));
            deltaCardValueLabels_[i]->setStyleSheet(QStringLiteral("color: #E57373;"));
        } else if (!mEnabled) {
            deltaCardTitleLabels_[i]->setText(QStringLiteral("○ M%1 - M1 (未启用)").arg(markerIdx + 1U));
            deltaCardValueLabels_[i]->setText(tr("点击启用 M%1 测量相对差分").arg(markerIdx + 1U));
            deltaCardValueLabels_[i]->setStyleSheet(QStringLiteral("color: #607D8B;"));
        } else {
            deltaCardTitleLabels_[i]->setText(QStringLiteral("○ M%1 - M1").arg(markerIdx + 1U));
            deltaCardValueLabels_[i]->setText(QStringLiteral("--"));
            deltaCardValueLabels_[i]->setStyleSheet(QStringLiteral("color: #607D8B;"));
        }
    }
}

void MainWindow::handleSpanScaleRequested(const double scaleFactor,
                                          const double anchorFrequencyHz)
{
    if (usesFixedFrameGeometry()) {
        return;
    }
    const double oldCenterHz = centerFrequencySpin_->frequencyHz();
    const double oldSpanHz = spanSpin_->frequencyHz();
    const double newSpanHz = std::clamp(oldSpanHz * scaleFactor, 1.0e3, 10.0e9);
    const double newCenterHz = anchorFrequencyHz + (oldCenterHz - anchorFrequencyHz) * scaleFactor;

    {
        const QSignalBlocker centerBlocker(centerFrequencySpin_);
        const QSignalBlocker spanBlocker(spanSpin_);
        centerFrequencySpin_->setFrequencyHz(newCenterHz);
        spanSpin_->setFrequencyHz(newSpanHz);
    }
    synchronizeStartStopFromCenterSpan();
    configureSourceFromUi();
}

void MainWindow::handleFrequencyPanRequested(const double centerShiftHz)
{
    const QSignalBlocker blocker(centerFrequencySpin_);
    centerFrequencySpin_->setFrequencyHz(
        centerFrequencySpin_->frequencyHz() + centerShiftHz);
    synchronizeStartStopFromCenterSpan();
    configureSourceFromUi();
}

void MainWindow::handleFrequencyRangeSelected(const double startFrequencyHz,
                                              const double stopFrequencyHz)
{
    if (usesFixedFrameGeometry()) {
        return;
    }
    if (!std::isfinite(startFrequencyHz) || !std::isfinite(stopFrequencyHz)
        || stopFrequencyHz <= startFrequencyHz) {
        return;
    }
    const double spanHz = std::clamp(
        stopFrequencyHz - startFrequencyHz,
        spanSpin_->minimumFrequencyHz(), spanSpin_->maximumFrequencyHz());
    const double centerHz = std::clamp(
        (startFrequencyHz + stopFrequencyHz) * 0.5,
        centerFrequencySpin_->minimumFrequencyHz(), centerFrequencySpin_->maximumFrequencyHz());
    {
        const QSignalBlocker centerBlocker(centerFrequencySpin_);
        const QSignalBlocker spanBlocker(spanSpin_);
        centerFrequencySpin_->setFrequencyHz(centerHz);
        spanSpin_->setFrequencyHz(spanHz);
    }
    synchronizeStartStopFromCenterSpan();
    configureSourceFromUi();
}

void MainWindow::recordPaintedFrameLatency(const std::uint64_t publicationSequence,
                                           const std::uint64_t timestampNs)
{
    if (publicationSequence == 0U
        || publicationSequence == lastLatencyPublicationSequence_) {
        return;
    }
    lastLatencyPublicationSequence_ = publicationSequence;
    ++paintedFramesInWindow_;
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    const auto nowNs = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
    const double latencyMs = nowNs >= timestampNs
        ? static_cast<double>(nowNs - timestampNs) / 1.0e6
        : 0.0;
    displayLatenciesMs_[displayLatencyWriteIndex_] = latencyMs;
    displayLatencyWriteIndex_ = (displayLatencyWriteIndex_ + 1U)
        % displayLatenciesMs_.size();
    displayLatencyCount_ = std::min(displayLatencyCount_ + 1U,
                                    displayLatenciesMs_.size());
}

void MainWindow::resetFrequencyRange()
{
    {
        const QSignalBlocker centerBlocker(centerFrequencySpin_);
        const QSignalBlocker spanBlocker(spanSpin_);
        centerFrequencySpin_->setFrequencyHz(fullRangeCenterHz_);
        spanSpin_->setFrequencyHz(fullRangeSpanHz_);
    }
    synchronizeStartStopFromCenterSpan();
    configureSourceFromUi();
}

void MainWindow::saveScreenshot()
{
    const QString suggested = QDir::home().filePath(
        QStringLiteral("rtsa-spectrum-%1.png")
            .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"))));
    const QString filePath = QFileDialog::getSaveFileName(
        this, tr("保存频谱截图"), suggested, tr("PNG 图像 (*.png)"));
    if (filePath.isEmpty()) {
        return;
    }

    const bool saved = plot_->grab().save(filePath, "PNG");
    fileOperationLabel_->setText(saved ? tr("截图已保存") : tr("截图保存失败"));
    if (!saved) {
        QMessageBox::warning(this, tr("保存失败"), tr("无法将截图写入：%1").arg(filePath));
    }
}

void MainWindow::saveSimulationScenario()
{
    if (!simulationControl_) {
        return;
    }
    const QString suggested = QDir::home().filePath(
        QStringLiteral("rtsa-scenario-%1.json")
            .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"))));
    QString filePath = QFileDialog::getSaveFileName(
        this, tr("保存模拟场景"), suggested, tr("JSON 场景 (*.json)"));
    if (filePath.isEmpty()) {
        return;
    }
    const QString scenarioName = QFileInfo(filePath).completeBaseName();
    const SimulationScenarioSaveResult result = SimulationScenarioWriter::saveFile(
        filePath, scenarioName, configurationFromUi());
    if (result.success) {
        fileOperationLabel_->setText(tr("模拟场景已保存"));
        statusBar()->showMessage(tr("场景已保存：%1").arg(filePath), 5000);
        return;
    }
    fileOperationLabel_->setText(tr("模拟场景保存失败"));
    QMessageBox::warning(this, tr("保存失败"), result.errorMessage);
}

void MainWindow::exportCsv()
{
    if (exportWatcher_->isRunning()) {
        return;
    }
    const auto frame = pipeline_.latest();
    if (!frame) {
        QMessageBox::information(this, tr("没有数据"), tr("请先启动采集并等待频谱数据。"));
        return;
    }

    const QString suggested = QDir::home().filePath(
        QStringLiteral("rtsa-spectrum-%1.csv")
            .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"))));
    const QString filePath = QFileDialog::getSaveFileName(
        this, tr("导出当前频谱"), suggested, tr("CSV 数据 (*.csv)"));
    if (filePath.isEmpty()) {
        return;
    }

    exportCsvButton_->setEnabled(false);
    fileOperationLabel_->setText(tr("正在后台导出 %1 个频点…").arg(frame->binCount()));
    exportWatcher_->setFuture(QtConcurrent::run([frame, filePath] {
        return SpectrumExporter::writeCsv(frame, filePath);
    }));
}

void MainWindow::handleExportFinished()
{
    exportCsvButton_->setEnabled(true);
    const ExportResult result = exportWatcher_->result();
    if (result.success) {
        fileOperationLabel_->setText(tr("已导出 %1 个频点").arg(result.exportedBins));
        statusBar()->showMessage(tr("CSV 已保存：%1").arg(result.filePath), 5000);
        return;
    }

    fileOperationLabel_->setText(tr("CSV 导出失败"));
    QMessageBox::warning(this, tr("导出失败"),
                         tr("无法导出频谱：%1").arg(result.errorMessage));
}

void MainWindow::showShortcutsDialog()
{
    QMessageBox box(this);
    box.setWindowTitle(tr("快捷键说明"));
    box.setTextFormat(Qt::RichText);
    box.setText(tr(
        "<h3>⌨️ RTSA 快捷键参考</h3>"
        "<table border='0' cellpadding='4' cellspacing='0' style='font-size: 12px; color: #cfd8dc;'>"
        "<tr><td><b>F5</b></td><td>自动设置 (Auto Set)</td></tr>"
        "<tr><td><b>空格键 (Space)</b></td><td>开始 / 停止采集切换</td></tr>"
        "<tr><td><b>F7</b></td><td>单次扫描采集</td></tr>"
        "<tr><td><b>F11</b></td><td>全屏模式切换 (ESC 退出)</td></tr>"
        "<tr><td><b>Ctrl + G</b></td><td>显示 / 隐藏网格 (Toggle Grid)</td></tr>"
        "<tr><td><b>Ctrl + 0</b></td><td>重置频率范围 (Reset Span)</td></tr>"
        "<tr><td><b>M</b></td><td>活动标记峰值搜索 (Peak Search)</td></tr>"
        "<tr><td><b>Ctrl + E</b></td><td>导出当前频谱为 CSV 数据</td></tr>"
        "<tr><td><b>Ctrl + S</b></td><td>保存当前频谱分析仪截图</td></tr>"
        "<tr><td><b>Alt + F4</b></td><td>退出软件</td></tr>"
        "</table>"
        "<hr>"
        "<h4>🖱️ 鼠标与手势交互</h4>"
        "<ul>"
        "<li><b>滚轮滚动</b>：以鼠标所在频点为中心缩放 Span</li>"
        "<li><b>左键拖拽</b>：平移中心频率 (Pan)</li>"
        "<li><b>左键框选</b>：局部放大选中频段与幅度矩形</li>"
        "<li><b>双击画布</b>：重置频率范围与幅度刻度</li>"
        "</ul>"
    ));
    box.setIcon(QMessageBox::Information);
    box.exec();
}

void MainWindow::showUserGuideDialog()
{
    QMessageBox box(this);
    box.setWindowTitle(tr("RTSA 实时频谱分析仪操作指南"));
    box.setTextFormat(Qt::RichText);
    box.setText(tr(
        "<h3>📖 RTSA 快速操作指南</h3>"
        "<ol style='font-size: 12px; line-height: 1.6; color: #cfd8dc;'>"
        "<li><b>数据源与频率设置</b>：<br>"
        "在【频率与幅度】选项卡中设置中心频率、Span 频宽、FFT 频点数与输入帧率。支持通过滚轮或键盘微调，未聚焦时滚轮不误触。</li>"
        "<li><b>幅度与坐标刻度</b>：<br>"
        "设置参考电平 (Ref Level)、底电平 (Bottom Level) 或直接使用 <code>Ctrl+R</code> 自动适配最佳动态范围。</li>"
        "<li><b>显示与视觉定制</b>：<br>"
        "通过顶部【显示】菜单，可实时切换经典深黑/深海科技/复古纯黑/明亮浅色主题或自定义绘图区背景色，并提供 6 种经典荧光曲线颜色、自定义色及 1~4 px 线宽与网格开关。</li>"
        "<li><b>时频瀑布图分析</b>：<br>"
        "在【迹线与瀑布】中可切换频谱、瀑布图或双屏联动。瀑布图严格按时间自顶向底连续流动，支持 Turbo、Viridis、Jet 等专业色谱。</li>"
        "<li><b>标记与差分测量</b>：<br>"
        "在【标记与测量】中支持 M1~M4 四组标记与 Delta 差分模式，按 <code>M</code> 键快速锁定最高峰值。</li>"
        "<li><b>信道功率与选段分析</b>：<br>"
        "设定测量起始与终止频点，点击“区间峰值”或“信道功率”实时计算选段总积分功率。</li>"
        "</ol>"
    ));
    box.setIcon(QMessageBox::Information);
    box.exec();
}

void MainWindow::showAboutDialog()
{
    QMessageBox aboutBox(this);
    aboutBox.setWindowTitle(tr("关于 SpectrumPro 实时频谱分析系统"));
    aboutBox.setTextFormat(Qt::RichText);
    aboutBox.setText(tr(
        "<h3>SpectrumPro - 大带宽实时频谱分析仪</h3>"
        "<p><b>版本：</b>v2.0 Industrial Edition</p>"
        "<p><b>渲染引擎：</b>Qt 6 / 高性能 CPU Raster 零拷贝双缓冲</p>"
        "<p><b>时频架构：</b>无锁环形队列 (Lock-Free SPSC) + 连续瀑布图谱 (Spectrogram)</p>"
        "<p><b>工业标准：</b>对标 Keysight / Rohde & Schwarz / Tektronix 射频仪器规范</p>"
        "<hr>"
        "<p style='color: #888;'>Copyright &copy; 2026 SpectrumPro Team. All rights reserved.</p>"
    ));
    const QIcon aboutIcon(QStringLiteral(":/icons/app.png"));
    if (!aboutIcon.isNull()) {
        aboutBox.setIconPixmap(aboutIcon.pixmap(64, 64));
    } else {
        aboutBox.setIcon(QMessageBox::Information);
    }
    aboutBox.exec();
}

void MainWindow::showTelemetryDialog()
{
    if (telemetryDialog_) {
        telemetryDialog_->show();
        telemetryDialog_->raise();
        telemetryDialog_->activateWindow();
    }
}

void MainWindow::buildMenuBar()
{
    auto* bar = menuBar();
    bar->clear();

    // 1. File Menu
    auto* fileMenu = bar->addMenu(tr("文件 (&F)"));
    auto* exportAction = fileMenu->addAction(tr("导出频谱 CSV (&E)..."), this, &MainWindow::exportCsv);
    exportAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_E));
    auto* screenshotAction = fileMenu->addAction(tr("保存屏幕截图 (&S)..."), this, &MainWindow::saveScreenshot);
    screenshotAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_S));
    saveScenarioAction_ = fileMenu->addAction(tr("保存模拟场景 (&C)..."), this, &MainWindow::saveSimulationScenario);
    saveScenarioAction_->setVisible(simulationControl_ != nullptr);
    fileMenu->addSeparator();
    auto* closeAction = fileMenu->addAction(tr("退出 (&X)"), this, &QWidget::close);
    closeAction->setShortcut(QKeySequence(Qt::ALT | Qt::Key_F4));

    // 2. Display Menu (显示菜单)
    auto* displayMenu = bar->addMenu(tr("显示 (&D)"));

    // 2.1 视图模式
    auto* viewModeMenu = displayMenu->addMenu(tr("视图模式 (&V)"));
    viewModeActionGroup_ = new QActionGroup(this);

    auto* dualViewAction = viewModeMenu->addAction(tr("双视图分屏 (Dual View)"), [this] {
        setDisplayViewMode(2);
    });
    dualViewAction->setCheckable(true);
    dualViewAction->setChecked(true);
    dualViewAction->setData(2);
    viewModeActionGroup_->addAction(dualViewAction);

    auto* spectrumOnlyAction = viewModeMenu->addAction(tr("仅频谱图 (Spectrum Only)"), [this] {
        setDisplayViewMode(0);
    });
    spectrumOnlyAction->setCheckable(true);
    spectrumOnlyAction->setData(0);
    viewModeActionGroup_->addAction(spectrumOnlyAction);

    auto* waterfallOnlyAction = viewModeMenu->addAction(tr("仅瀑布图 (Waterfall Only)"), [this] {
        setDisplayViewMode(1);
    });
    waterfallOnlyAction->setCheckable(true);
    waterfallOnlyAction->setData(1);
    viewModeActionGroup_->addAction(waterfallOnlyAction);

    displayMenu->addSeparator();

    // 2.2 绘图区主题 (Plot Area Theme)
    auto* themeMenu = displayMenu->addMenu(tr("绘图区主题 (&T)"));
    themeActionGroup_ = new QActionGroup(this);

    struct ThemeEntry {
        QString name;
        int index;
        QRgb rgb;
    };
    const std::array<ThemeEntry, 4> themeEntries {{
        { tr("经典深黑 (Classic Dark)"), 0, kClassicThemeRgb[0] },
        { tr("深海科技 (Deep Navy)"), 2, kClassicThemeRgb[2] },
        { tr("复古纯黑 (Pitch Black)"), 3, kClassicThemeRgb[3] },
        { tr("明亮浅色 (High Contrast Light)"), 1, kClassicThemeRgb[1] }
    }};

    for (const auto& entry : themeEntries) {
        QPixmap pix(14, 14);
        pix.fill(QColor(entry.rgb));
        auto* action = themeMenu->addAction(QIcon(pix), entry.name, [this, idx = entry.index] {
            setPlotTheme(idx);
        });
        action->setCheckable(true);
        action->setData(entry.index);
        if (entry.index == 0) action->setChecked(true);
        themeActionGroup_->addAction(action);
    }
    themeMenu->addSeparator();
    customThemeAction_ = themeMenu->addAction(tr("自定义背景颜色 (&B)..."), this, &MainWindow::chooseCustomThemeColor);
    customThemeAction_->setCheckable(true);
    customThemeAction_->setData(4);
    themeActionGroup_->addAction(customThemeAction_);

    // 2.3 曲线颜色 (Trace Color)
    auto* colorMenu = displayMenu->addMenu(tr("曲线颜色 (&C)"));
    traceColorActionGroup_ = new QActionGroup(this);

    struct ColorEntry {
        QString name;
        int index;
        QRgb rgb;
    };
    const std::array<ColorEntry, 6> colorEntries {{
        { tr("经典翠绿 (Emerald Green)"), 0, kClassicTraceRgb[0] },
        { tr("科技青蓝 (Cyan Blue)"), 1, kClassicTraceRgb[1] },
        { tr("琥珀明黄 (Amber Yellow)"), 2, kClassicTraceRgb[2] },
        { tr("纯净亮白 (Pure White)"), 3, kClassicTraceRgb[3] },
        { tr("工业烈橙 (Industrial Orange)"), 4, kClassicTraceRgb[4] },
        { tr("荧光洋红 (Neon Magenta)"), 5, kClassicTraceRgb[5] }
    }};

    for (const auto& entry : colorEntries) {
        QPixmap pix(14, 14);
        pix.fill(QColor(entry.rgb));
        auto* action = colorMenu->addAction(QIcon(pix), entry.name, [this, idx = entry.index] {
            setTraceColorPreset(idx);
        });
        action->setCheckable(true);
        action->setData(entry.index);
        if (entry.index == 0) action->setChecked(true);
        traceColorActionGroup_->addAction(action);
    }
    colorMenu->addSeparator();
    customTraceColorAction_ = colorMenu->addAction(tr("自定义曲线颜色 (&U)..."), this, &MainWindow::chooseCustomTraceColor);
    customTraceColorAction_->setCheckable(true);
    customTraceColorAction_->setData(6);
    traceColorActionGroup_->addAction(customTraceColorAction_);

    // 2.4 曲线线宽 (Trace Line Width)
    auto* widthMenu = displayMenu->addMenu(tr("曲线线宽 (&W)"));
    lineWidthActionGroup_ = new QActionGroup(this);
    const QString widthLabels[4] = {
        tr("1 px（精细）"),
        tr("2 px（标准）"),
        tr("3 px（加粗）"),
        tr("4 px（高亮）")
    };
    for (int w = 1; w <= 4; ++w) {
        auto* action = widthMenu->addAction(widthLabels[w - 1], [this, w] {
            setTraceLineWidth(w);
        });
        action->setCheckable(true);
        action->setData(w);
        if (w == 1) action->setChecked(true);
        lineWidthActionGroup_->addAction(action);
    }

    // 2.5 显示网格 (Grid)
    gridAction_ = displayMenu->addAction(tr("显示网格 (&G)"), [this](bool checked) {
        setGridVisible(checked);
    });
    gridAction_->setCheckable(true);
    gridAction_->setChecked(true);
    gridAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_G));

    displayMenu->addSeparator();

    // 2.6 瀑布图色图 (Waterfall Colormap)
    auto* colormapMenu = displayMenu->addMenu(tr("瀑布图色图 (&M)"));
    colormapActionGroup_ = new QActionGroup(this);
    const struct ColormapEntry {
        QString name;
        int mapIndex;
    } colormapEntries[] = {
        { tr("工业标准彩虹 (Classic Rainbow)"), static_cast<int>(ColormapPreset::ClassicRainbow) },
        { tr("高对比深海 (Rohde & Schwarz)"), static_cast<int>(ColormapPreset::RohdeSchwarz) },
        { tr("铁红热力 (Ironbow)"), static_cast<int>(ColormapPreset::Ironbow) },
        { tr("深海冰蓝 (Deep Ocean)"), static_cast<int>(ColormapPreset::DeepOcean) },
        { tr("单通道灰度 (Grayscale)"), static_cast<int>(ColormapPreset::Grayscale) }
    };
    for (const auto& entry : colormapEntries) {
        auto* action = colormapMenu->addAction(entry.name, [this, idx = entry.mapIndex] {
            setWaterfallColormap(idx);
        });
        action->setCheckable(true);
        action->setData(entry.mapIndex);
        if (entry.mapIndex == 0) action->setChecked(true);
        colormapActionGroup_->addAction(action);
    }

    displayMenu->addSeparator();

    // 2.7 自动设置与全屏
    auto* autoTuneAction = displayMenu->addAction(tr("自动设置 (&Auto Set)"), this, &MainWindow::autoTune);
    autoTuneAction->setShortcut(QKeySequence(Qt::Key_F5));
    auto* fullScreenAction = displayMenu->addAction(tr("全屏切换 (&Full Screen)"), this, &MainWindow::toggleFullScreen);
    fullScreenAction->setShortcut(QKeySequence(Qt::Key_F11));

    // 3. Help Menu
    auto* helpMenu = bar->addMenu(tr("帮助 (&H)"));
    helpMenu->addAction(tr("快捷键设置 (&S)..."), this, &MainWindow::showShortcutsDialog);
    helpMenu->addAction(tr("操作指南 (&G)..."), this, &MainWindow::showUserGuideDialog);
    helpMenu->addSeparator();
    helpMenu->addAction(tr("关于软件 (&A)..."), this, &MainWindow::showAboutDialog);
}

void MainWindow::buildStatusBar()
{
    auto* bar = statusBar();
    bar->setSizeGripEnabled(false);

    statusStateChip_ = new QLabel(this);
    statusStateChip_->setObjectName(QStringLiteral("statusStateChip"));
    statusStateChip_->setStyleSheet(
        QStringLiteral("QLabel { font-weight: bold; padding: 2px 8px; border-radius: 3px; background: #263238; color: #b0bec5; }"));
    statusStateChip_->setText(tr("【■ 已停止】"));
    bar->addWidget(statusStateChip_);

    statusMetricsLabel_ = new QLabel(this);
    statusMetricsLabel_->setObjectName(QStringLiteral("statusMetrics"));
    statusMetricsLabel_->setStyleSheet(QStringLiteral("QLabel { color: #90a4ae; font-family: monospace; font-size: 11px; }"));
    bar->addPermanentWidget(statusMetricsLabel_);
}

void MainWindow::buildUi()
{
    buildMenuBar();
    buildStatusBar();

    auto* central = new QWidget(this);
    auto* layout = new QHBoxLayout(central);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->setSpacing(6);

    mainSplitter_ = new QSplitter(Qt::Horizontal, central);
    mainSplitter_->setObjectName(QStringLiteral("mainSplitter"));
    mainSplitter_->setChildrenCollapsible(false);
    mainSplitter_->setHandleWidth(6);

    plotSplitter_ = new QSplitter(Qt::Vertical, central);
    plotSplitter_->setObjectName(QStringLiteral("plotSplitter"));
    plotSplitter_->setChildrenCollapsible(false);
    plotSplitter_->setHandleWidth(6);

    plot_ = new SpectrumPlotWidget(plotSplitter_);
    plot_->setObjectName(QStringLiteral("spectrumPlot"));
    plot_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    waterfallPlot_ = new WaterfallPlotWidget(plotSplitter_);
    waterfallPlot_->setObjectName(QStringLiteral("waterfallPlot"));
    waterfallPlot_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    plotSplitter_->addWidget(plot_);
    plotSplitter_->addWidget(waterfallPlot_);
    plotSplitter_->setStretchFactor(0, 1);
    plotSplitter_->setStretchFactor(1, 1);

    controlPanel_ = buildControlPanel();
    mainSplitter_->addWidget(plotSplitter_);
    mainSplitter_->addWidget(controlPanel_);
    mainSplitter_->setStretchFactor(0, 1);
    mainSplitter_->setStretchFactor(1, 0);

    layout->addWidget(mainSplitter_);
    setCentralWidget(central);
}

QWidget* MainWindow::buildControlPanel()
{
    auto* panel = new QWidget(this);
    panel->setObjectName(QStringLiteral("controlPanel"));
    auto* layout = new QVBoxLayout(panel);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);

    // 1. Top Instrument Acquisition Control Bar (Unified Start/Stop Toggle & Single)
    auto* acqBox = new QGroupBox(tr("采集控制"), panel);
    auto* acqLayout = new QGridLayout(acqBox);
    acqLayout->setContentsMargins(6, 8, 6, 6);
    acqLayout->setSpacing(6);

    startStopButton_ = new QPushButton(tr("▶  开始 / 连续"), acqBox);
    startStopButton_->setObjectName(QStringLiteral("startStopButton"));
    startStopButton_->setMinimumHeight(38);
    startStopButton_->setStyleSheet(QStringLiteral(
        "QPushButton { "
        "  font-size: 13px; font-weight: bold; color: #00e676; "
        "  background-color: #0d2315; border: 1.5px solid #00e676; "
        "  border-radius: 3px; padding: 6px 12px; "
        "} "
        "QPushButton:hover { background-color: #153822; border-color: #69f0ae; color: #69f0ae; } "
        "QPushButton:pressed { background-color: #1f4f30; } "
        "QPushButton:disabled { color: #5a7364; border-color: #2e4737; background-color: #121c15; }"));

    singleButton_ = new QPushButton(tr("○  单次"), acqBox);
    singleButton_->setObjectName(QStringLiteral("singleButton"));
    singleButton_->setMinimumHeight(38);
    singleButton_->setStyleSheet(QStringLiteral(
        "QPushButton { "
        "  font-size: 12px; font-weight: bold; color: #cfd8dc; "
        "  background-color: #1e2631; border: 1.5px solid #37474f; "
        "  border-radius: 3px; padding: 6px 12px; "
        "} "
        "QPushButton:hover { background-color: #2b3644; border-color: #546e7a; color: #eceff1; } "
        "QPushButton:pressed { background-color: #161c24; } "
        "QPushButton:disabled { color: #607d8b; border-color: #263238; background-color: #161c22; }"));

    acqLayout->addWidget(startStopButton_, 0, 0);
    acqLayout->addWidget(singleButton_, 0, 1);
    layout->addWidget(acqBox);

    // 2. Tab Widget with 4 Clean Functional Pages
    mainTabWidget_ = new QTabWidget(panel);
    mainTabWidget_->setObjectName(QStringLiteral("mainTabWidget"));
    mainTabWidget_->setMinimumWidth(0);

    // Tab 1: 频率与幅度 (Freq & Amplitude)
    auto* freqAmpPage = new QWidget;
    freqAmpPage->setMinimumWidth(0);
    freqAmpPage->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    auto* freqAmpLayout = new QVBoxLayout(freqAmpPage);
    freqAmpLayout->setContentsMargins(2, 4, 2, 4);
    freqAmpLayout->setSpacing(6);
    freqAmpLayout->addWidget(buildSourceGroup());
    freqAmpLayout->addWidget(buildHardwareGroup());
    freqAmpLayout->addWidget(buildDisplayGroup());
    freqAmpLayout->addStretch(1);

    auto* freqAmpScroll = new QScrollArea;
    freqAmpScroll->setWidgetResizable(true);
    freqAmpScroll->setFrameShape(QFrame::NoFrame);
    freqAmpScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    freqAmpScroll->setWidget(freqAmpPage);
    mainTabWidget_->addTab(freqAmpScroll, tr("频率与幅度"));

    // Tab 2: 模拟信号源 (Simulated Source) - if supported
    if (simulationControl_) {
        ensureSimulationTabCreated();
    }

    // Tab 3: 迹线与瀑布 (Trace & Waterfall)
    auto* traceViewPage = new QWidget;
    traceViewPage->setMinimumWidth(0);
    traceViewPage->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    auto* traceViewLayout = new QVBoxLayout(traceViewPage);
    traceViewLayout->setContentsMargins(2, 4, 2, 4);
    traceViewLayout->setSpacing(6);
    traceViewLayout->addWidget(buildTraceGroup());
    traceViewLayout->addWidget(buildWaterfallGroup());
    traceViewLayout->addStretch(1);

    auto* traceViewScroll = new QScrollArea;
    traceViewScroll->setWidgetResizable(true);
    traceViewScroll->setFrameShape(QFrame::NoFrame);
    traceViewScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    traceViewScroll->setWidget(traceViewPage);
    mainTabWidget_->addTab(traceViewScroll, tr("迹线与瀑布"));

    // Tab 4: 标记 (Markers)
    auto* markerPage = new QWidget;
    markerPage->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    markerPage->setMinimumWidth(0);
    auto* markerLayout = new QVBoxLayout(markerPage);
    markerLayout->setContentsMargins(2, 4, 2, 4);
    markerLayout->setSpacing(6);
    markerLayout->addWidget(buildMarkerGroup());
    markerLayout->addWidget(buildMarkerTableGroup());
    markerLayout->addStretch(1);

    auto* markerScroll = new QScrollArea(mainTabWidget_);
    markerScroll->setWidgetResizable(true);
    markerScroll->setFrameShape(QFrame::NoFrame);
    markerScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    markerScroll->setWidget(markerPage);
    mainTabWidget_->addTab(markerScroll, tr("标记"));

    layout->addWidget(mainTabWidget_, 1);

    // Hidden host for file operation widgets so actions & unit tests retain object access
    auto* fileHost = new QWidget(panel);
    fileHost->setVisible(false);
    auto* fileHostLayout = new QVBoxLayout(fileHost);
    fileHostLayout->addWidget(buildFileGroup());
    layout->addWidget(fileHost);

    // Pre-create telemetryDialog_ containing telemetry group so telemetry widgets always exist
    telemetryDialog_ = new QDialog(this);
    telemetryDialog_->setObjectName(QStringLiteral("telemetryDialog"));
    telemetryDialog_->setWindowTitle(tr("RTSA 引擎实时遥测监控"));
    telemetryDialog_->resize(420, 520);
    auto* dlgLayout = new QVBoxLayout(telemetryDialog_);
    dlgLayout->addWidget(buildTelemetryGroup());
    auto* closeBtn = new QPushButton(tr("关闭"), telemetryDialog_);
    connect(closeBtn, &QPushButton::clicked, telemetryDialog_, &QDialog::accept);
    dlgLayout->addWidget(closeBtn);

    panel->setMinimumWidth(300);
    panel->setMaximumWidth(400);
    panel->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
    UnfocusedWheelFilter::installRecursively(panel);
    return panel;
}

QWidget* MainWindow::buildSourceGroup()
{
    auto* group = new QGroupBox(tr("数据源与频率"), this);
    auto* form = new QFormLayout(group);

    sourceKindCombo_ = new QComboBox(group);
    sourceKindCombo_->setObjectName(QStringLiteral("sourceKind"));
    sourceKindCombo_->addItem(tr("模拟数据源 (Simulated)"), static_cast<int>(SpectrumSourceKind::Simulated));
    sourceKindCombo_->addItem(tr("AXI DMA 硬件源 (DMA)"), static_cast<int>(SpectrumSourceKind::Dma));
    sourceKindCombo_->addItem(tr("离线回放 (Replay dump)"), static_cast<int>(SpectrumSourceKind::Replay));

    centerFrequencySpin_ = new FrequencySpinBox(group);
    centerFrequencySpin_->setObjectName(QStringLiteral("centerFrequencyMHz"));
    centerFrequencySpin_->setFrequencyRangeHz(0.0, 20.0e9);
    centerFrequencySpin_->setFrequencyHz(1000.0e6);
    centerFrequencySpin_->setKeyboardTracking(false);

    spanSpin_ = new FrequencySpinBox(group);
    spanSpin_->setObjectName(QStringLiteral("spanMHz"));
    spanSpin_->setFrequencyRangeHz(1.0e3, 10.0e9);
    spanSpin_->setFrequencyHz(200.0e6);
    spanSpin_->setKeyboardTracking(false);

    startFrequencySpin_ = new FrequencySpinBox(group);
    startFrequencySpin_->setObjectName(QStringLiteral("startFrequencyMHz"));
    startFrequencySpin_->setFrequencyRangeHz(-5.0e9, 25.0e9);
    startFrequencySpin_->setFrequencyHz(900.0e6);
    startFrequencySpin_->setKeyboardTracking(false);

    stopFrequencySpin_ = new FrequencySpinBox(group);
    stopFrequencySpin_->setObjectName(QStringLiteral("stopFrequencyMHz"));
    stopFrequencySpin_->setFrequencyRangeHz(-5.0e9, 25.0e9);
    stopFrequencySpin_->setFrequencyHz(1100.0e6);
    stopFrequencySpin_->setKeyboardTracking(false);

    fftSizeCombo_ = new QComboBox(group);
    fftSizeCombo_->setObjectName(QStringLiteral("fftSize"));
    for (const int size : { 1024, 2048, 4096, 8192, 16384, 32768, 65536 }) {
        fftSizeCombo_->addItem(QString::number(size), size);
    }
    fftSizeCombo_->setCurrentText(QStringLiteral("16384"));

    sourceFrameRateSpin_ = new QDoubleSpinBox(group);
    sourceFrameRateSpin_->setObjectName(QStringLiteral("sourceFrameRate"));
    sourceFrameRateSpin_->setRange(1.0, 1000.0);
    sourceFrameRateSpin_->setDecimals(0);
    sourceFrameRateSpin_->setValue(200.0);
    sourceFrameRateSpin_->setSuffix(tr(" 帧/s"));

    noiseFloorSpin_ = new QDoubleSpinBox(group);
    noiseFloorSpin_->setObjectName(QStringLiteral("noiseFloorDbfs"));
    noiseFloorSpin_->setRange(-180.0, -10.0);
    noiseFloorSpin_->setValue(-110.0);
    noiseFloorSpin_->setSuffix(tr(" dBFS"));

    // Quick Span Preset Buttons Grid
    quickSpanWidget_ = new QWidget(group);
    auto* quickSpanLayout = new QGridLayout(quickSpanWidget_);
    quickSpanLayout->setContentsMargins(0, 2, 0, 2);
    quickSpanLayout->setSpacing(4);

    const struct QuickSpanEntry {
        QString label;
        double spanHz;
    } quickSpans[] = {
        { QStringLiteral("10M"), 10.0e6 },
        { QStringLiteral("20M"), 20.0e6 },
        { QStringLiteral("50M"), 50.0e6 },
        { QStringLiteral("100M"), 100.0e6 },
        { QStringLiteral("200M"), 200.0e6 },
        { QStringLiteral("500M"), 500.0e6 },
        { QStringLiteral("1.0G"), 1000.0e6 },
        { QStringLiteral("全频宽"), 0.0 }
    };

    int spanCol = 0;
    int spanRow = 0;
    for (const auto& qs : quickSpans) {
        auto* btn = new QPushButton(qs.label, quickSpanWidget_);
        btn->setMinimumHeight(24);
        btn->setStyleSheet(QStringLiteral(
            "QPushButton { font-size: 11px; font-weight: bold; padding: 2px 4px; background-color: #1e2631; color: #b0bec5; border: 1px solid #37474f; border-radius: 3px; } "
            "QPushButton:hover { background-color: #2b3644; color: #00e5ff; border-color: #00e5ff; } "
            "QPushButton:pressed { background-color: #161c24; }"));
        const double targetSpan = qs.spanHz;
        connect(btn, &QPushButton::clicked, this, [this, targetSpan] {
            setQuickSpan(targetSpan <= 0.0 ? fullRangeSpanHz_ : targetSpan);
        });
        quickSpanLayout->addWidget(btn, spanRow, spanCol);
        if (++spanCol >= 4) {
            spanCol = 0;
            ++spanRow;
        }
    }

    form->addRow(tr("数据源类型"), sourceKindCombo_);
    form->addRow(tr("中心频率"), centerFrequencySpin_->createCompoundWidget(group));
    form->addRow(tr("显示频宽（Span）"), spanSpin_->createCompoundWidget(group));
    form->addRow(tr("常用频宽"), quickSpanWidget_);
    form->addRow(tr("起始频率"), startFrequencySpin_->createCompoundWidget(group));
    form->addRow(tr("终止频率"), stopFrequencySpin_->createCompoundWidget(group));
    form->addRow(tr("频点数"), fftSizeCombo_);
    form->addRow(tr("输入帧率"), sourceFrameRateSpin_);
    form->addRow(tr("噪声底"), noiseFloorSpin_);

    return group;
}

QWidget* MainWindow::buildHardwareGroup()
{
    auto* group = new QGroupBox(tr("PL 硬件采集"), this);
    group->setObjectName(QStringLiteral("hardwareGroup"));
    hardwareGroup_ = group;
    auto* form = new QFormLayout(group);

    dmaModeCombo_ = new QComboBox(group);
    dmaModeCombo_->setObjectName(QStringLiteral("dmaMode"));
    dmaModeCombo_->addItem(tr("内部 DDS（链路自检）"), 1);
    dmaModeCombo_->addItem(tr("RFADC0"), 2);
    dmaModeCombo_->addItem(tr("RFADC1"), 3);

    cicRateSpin_ = new QSpinBox(group);
    cicRateSpin_->setObjectName(QStringLiteral("cicRate"));
    cicRateSpin_->setRange(1, 8192);
    cicRateSpin_->setValue(8);
    cicRateSpin_->setKeyboardTracking(false);
    cicRateSpin_->setSuffix(tr(" 倍"));
    cicRateSpin_->setToolTip(
        tr("1 = 旁路 CIC（宽带直通）。CIC=1、HB=0 时 FFT 输入为 312.5 MSPS，"
           "span 为 312.5 MHz；HB 仍可继续 2^HB 抽取。"));

    cicTruncSpin_ = new QSpinBox(group);
    cicTruncSpin_->setObjectName(QStringLiteral("cicTrunc"));
    cicTruncSpin_->setRange(0, 80);
    cicTruncSpin_->setValue(31);
    cicTruncSpin_->setKeyboardTracking(false);
    cicTruncSpin_->setSuffix(tr(" 位"));

    hbLevelSpin_ = new QSpinBox(group);
    hbLevelSpin_->setObjectName(QStringLiteral("hbLevel"));
    hbLevelSpin_->setRange(0, 6);
    hbLevelSpin_->setValue(2);
    hbLevelSpin_->setKeyboardTracking(false);
    hbLevelSpin_->setSuffix(tr(" 级"));
    hbLevelSpin_->setToolTip(tr("0=旁路，1～6 级分别对应 2～64 倍抽取。"));

    maxHoldFramesSpin_ = new QSpinBox(group);
    maxHoldFramesSpin_->setObjectName(QStringLiteral("maxHoldFrames"));
    maxHoldFramesSpin_->setRange(1, 65535);
    maxHoldFramesSpin_->setValue(80);
    maxHoldFramesSpin_->setKeyboardTracking(false);
    maxHoldFramesSpin_->setSuffix(tr(" 帧"));

    ddsFrequencySpin_ = new FrequencySpinBox(group);
    ddsFrequencySpin_->setObjectName(QStringLiteral("ddsFrequencyMHz"));
    ddsFrequencySpin_->setFrequencyRangeHz(0.0, 625.0e6);
    ddsFrequencySpin_->setFrequencyHz(1.5e6);
    ddsFrequencySpin_->setKeyboardTracking(false);
    ddsFrequencySpin_->setToolTip(
        tr("DDS 四相 1.25 GSPS 等效采样率，可用范围 0～625 MHz。"));

    hardwareSampleRateLabel_ = new QLabel(group);
    hardwareSampleRateLabel_->setObjectName(QStringLiteral("hardwareSampleRate"));
    hardwareSampleRateLabel_->setText(formatFrequency(9765625.0));
    hardwareSampleRateLabel_->setToolTip(
        tr("312.5 MHz ÷ CIC 抽取 ÷ 2^HB 级数；CIC=1 表示旁路 CIC。"
           "1024 点复数 FFT 的 span 等于该采样率。"));

    auto* note = new QLabel(
        tr("参数实时下发到 PL；RFADC0/1 的中心频率直接驱动 RFDC 的 NCO，"
           "可调范围 0～2.5 GHz（需保证分析带宽落在第一奈奎斯特区内）。"
           "CIC/HB/DDS/信号来源切换会有短暂重建间隙。"
           "312.5 MHz 直通（CIC=1/HB=0）建议 Max Hold ≥16，以降低 DMA 帧率。"), group);
    note->setWordWrap(true);
    note->setStyleSheet(QStringLiteral("color: #90a4ae; font-size: 11px;"));

    form->addRow(tr("信号来源"), dmaModeCombo_);
    form->addRow(tr("CIC 抽取"), cicRateSpin_);
    form->addRow(tr("CIC 截位"), cicTruncSpin_);
    form->addRow(tr("HB 级数"), hbLevelSpin_);
    form->addRow(tr("Max Hold"), maxHoldFramesSpin_);
    form->addRow(tr("DDS 频率"), ddsFrequencySpin_->createCompoundWidget(group));
    form->addRow(tr("采样率 / Span"), hardwareSampleRateLabel_);
    form->addRow(note);
    return group;
}

QWidget* MainWindow::buildDisplayGroup()
{
    auto* group = new QGroupBox(tr("幅度与刻度"), this);
    auto* form = new QFormLayout(group);

    referenceLevelSpin_ = new QDoubleSpinBox(group);
    referenceLevelSpin_->setObjectName(QStringLiteral("referenceLevel"));
    referenceLevelSpin_->setRange(-100.0, 50.0);
    referenceLevelSpin_->setValue(0.0);
    referenceLevelSpin_->setSuffix(tr(" dBFS"));

    bottomLevelSpin_ = new QDoubleSpinBox(group);
    bottomLevelSpin_->setObjectName(QStringLiteral("bottomLevel"));
    bottomLevelSpin_->setRange(-200.0, 40.0);
    bottomLevelSpin_->setValue(-140.0);
    bottomLevelSpin_->setSuffix(tr(" dBFS"));

    verticalScaleSpin_ = new QDoubleSpinBox(group);
    verticalScaleSpin_->setObjectName(QStringLiteral("verticalScale"));
    verticalScaleSpin_->setRange(0.1, 25.0);
    verticalScaleSpin_->setDecimals(1);
    verticalScaleSpin_->setValue(14.0);
    verticalScaleSpin_->setSuffix(tr(" dB/格"));

    autoTuneButton_ = new QPushButton(tr("自动设置 (Auto Set / F5)"), group);
    autoTuneButton_->setObjectName(QStringLiteral("autoTuneButton"));
    autoTuneButton_->setMinimumHeight(34);
    autoTuneButton_->setStyleSheet(QStringLiteral(
        "QPushButton { "
        "  font-size: 12px; font-weight: bold; color: #00e5ff; "
        "  background-color: #0b2533; border: 1.5px solid #00e5ff; "
        "  border-radius: 3px; padding: 5px 10px; "
        "} "
        "QPushButton:hover { background-color: #12384d; border-color: #80d8ff; color: #80d8ff; } "
        "QPushButton:pressed { background-color: #1a4d69; }"));

    fullScreenButton_ = new QPushButton(tr("⛶ 进入全屏 (F11)"), group);
    fullScreenButton_->setObjectName(QStringLiteral("fullScreenButton"));

    form->addRow(tr("参考电平"), referenceLevelSpin_);
    form->addRow(tr("底部电平"), bottomLevelSpin_);
    form->addRow(tr("垂直刻度"), verticalScaleSpin_);
    form->addRow(autoTuneButton_);
    form->addRow(fullScreenButton_);
    return group;
}

QWidget* MainWindow::buildWaterfallGroup()
{
    auto* group = new QGroupBox(tr("瀑布图"), this);
    auto* form = new QFormLayout(group);

    displayViewModeCombo_ = new QComboBox(group);
    displayViewModeCombo_->setObjectName(QStringLiteral("displayViewMode"));
    displayViewModeCombo_->addItem(tr("仅频谱图"), 0);
    displayViewModeCombo_->addItem(tr("仅瀑布图"), 1);
    displayViewModeCombo_->addItem(tr("频谱+瀑布图"), 2);
    displayViewModeCombo_->setCurrentIndex(2);

    waterfallColormapCombo_ = new QComboBox(group);
    waterfallColormapCombo_->setObjectName(QStringLiteral("waterfallColormap"));
    waterfallColormapCombo_->addItem(tr("工业标准彩虹 (Keysight/DPX)"), static_cast<int>(ColormapPreset::ClassicRainbow));
    waterfallColormapCombo_->addItem(tr("高对比深海 (R&S)"), static_cast<int>(ColormapPreset::RohdeSchwarz));
    waterfallColormapCombo_->addItem(tr("铁红热力 (Ironbow)"), static_cast<int>(ColormapPreset::Ironbow));
    waterfallColormapCombo_->addItem(tr("深海冰蓝 (Deep Ocean)"), static_cast<int>(ColormapPreset::DeepOcean));
    waterfallColormapCombo_->addItem(tr("单通道灰度 (Grayscale)"), static_cast<int>(ColormapPreset::Grayscale));

    waterfallHistorySpin_ = new QSpinBox(group);
    waterfallHistorySpin_->setObjectName(QStringLiteral("waterfallHistoryDepth"));
    waterfallHistorySpin_->setRange(64, 2048);
    waterfallHistorySpin_->setValue(512);
    waterfallHistorySpin_->setSuffix(tr(" 行"));

    waterfallClearButton_ = new QPushButton(tr("清空瀑布图"), group);
    waterfallClearButton_->setObjectName(QStringLiteral("waterfallClearButton"));

    form->addRow(tr("显示视图"), displayViewModeCombo_);
    form->addRow(tr("调色板"), waterfallColormapCombo_);
    form->addRow(tr("历史深度"), waterfallHistorySpin_);
    form->addRow(waterfallClearButton_);
    return group;
}

QWidget* MainWindow::buildSimulationGroup()
{
    auto* group = new QGroupBox(tr("模拟信号"), this);
    auto* form = new QFormLayout(group);

    noiseDeviationSpin_ = new QDoubleSpinBox(group);
    noiseDeviationSpin_->setObjectName(QStringLiteral("noiseDeviationDb"));
    noiseDeviationSpin_->setRange(0.0, 30.0);
    noiseDeviationSpin_->setDecimals(2);
    noiseDeviationSpin_->setValue(1.5);
    noiseDeviationSpin_->setSuffix(tr(" dB"));

    tone1EnabledCheck_ = new QCheckBox(tr("启用"), group);
    tone1EnabledCheck_->setObjectName(QStringLiteral("tone1Enabled"));
    tone1EnabledCheck_->setChecked(true);
    tone1FrequencySpin_ = new FrequencySpinBox(group);
    tone1FrequencySpin_->setObjectName(QStringLiteral("tone1FrequencyMHz"));
    tone1FrequencySpin_->setFrequencyRangeHz(0.0, 25.0e9);
    tone1FrequencySpin_->setFrequencyHz(980.0e6);
    tone1AmplitudeSpin_ = new QDoubleSpinBox(group);
    tone1AmplitudeSpin_->setObjectName(QStringLiteral("tone1AmplitudeDbfs"));
    tone1AmplitudeSpin_->setRange(-180.0, 0.0);
    tone1AmplitudeSpin_->setValue(-35.0);
    tone1AmplitudeSpin_->setSuffix(tr(" dBFS"));
    tone1WidthSpin_ = new FrequencySpinBox(group);
    tone1WidthSpin_->setObjectName(QStringLiteral("tone1WidthMHz"));
    tone1WidthSpin_->setFrequencyRangeHz(1.0, 10.0e9);
    tone1WidthSpin_->setFrequencyHz(1.5e6);

    tone2EnabledCheck_ = new QCheckBox(tr("启用"), group);
    tone2EnabledCheck_->setObjectName(QStringLiteral("tone2Enabled"));
    tone2EnabledCheck_->setChecked(true);
    tone2FrequencySpin_ = new FrequencySpinBox(group);
    tone2FrequencySpin_->setObjectName(QStringLiteral("tone2FrequencyMHz"));
    tone2FrequencySpin_->setFrequencyRangeHz(0.0, 25.0e9);
    tone2FrequencySpin_->setFrequencyHz(1035.0e6);
    tone2AmplitudeSpin_ = new QDoubleSpinBox(group);
    tone2AmplitudeSpin_->setObjectName(QStringLiteral("tone2AmplitudeDbfs"));
    tone2AmplitudeSpin_->setRange(-180.0, 0.0);
    tone2AmplitudeSpin_->setValue(-18.0);
    tone2AmplitudeSpin_->setSuffix(tr(" dBFS"));
    tone2WidthSpin_ = new FrequencySpinBox(group);
    tone2WidthSpin_->setObjectName(QStringLiteral("tone2WidthMHz"));
    tone2WidthSpin_->setFrequencyRangeHz(1.0, 10.0e9);
    tone2WidthSpin_->setFrequencyHz(2.5e6);

    sweepEnabledCheck_ = new QCheckBox(tr("启用"), group);
    sweepEnabledCheck_->setObjectName(QStringLiteral("sweepEnabled"));
    sweepEnabledCheck_->setChecked(true);
    sweepDirectionCombo_ = new QComboBox(group);
    sweepDirectionCombo_->setObjectName(QStringLiteral("sweepDirection"));
    sweepDirectionCombo_->addItem(tr("向上"), static_cast<int>(SweepDirection::Up));
    sweepDirectionCombo_->addItem(tr("向下"), static_cast<int>(SweepDirection::Down));
    sweepDirectionCombo_->addItem(tr("往返"), static_cast<int>(SweepDirection::PingPong));
    sweepStartFrequencySpin_ = new FrequencySpinBox(group);
    sweepStartFrequencySpin_->setObjectName(QStringLiteral("sweepStartFrequencyMHz"));
    sweepStartFrequencySpin_->setFrequencyRangeHz(0.0, 24.999e9);
    sweepStartFrequencySpin_->setFrequencyHz(930.0e6);
    sweepStopFrequencySpin_ = new FrequencySpinBox(group);
    sweepStopFrequencySpin_->setObjectName(QStringLiteral("sweepStopFrequencyMHz"));
    sweepStopFrequencySpin_->setFrequencyRangeHz(1.0e3, 25.0e9);
    sweepStopFrequencySpin_->setFrequencyHz(1070.0e6);
    sweepPeriodSpin_ = new QDoubleSpinBox(group);
    sweepPeriodSpin_->setObjectName(QStringLiteral("sweepPeriodSeconds"));
    sweepPeriodSpin_->setRange(0.1, 3600.0);
    sweepPeriodSpin_->setDecimals(2);
    sweepPeriodSpin_->setValue(4.0);
    sweepPeriodSpin_->setSuffix(tr(" s"));
    sweepAmplitudeSpin_ = new QDoubleSpinBox(group);
    sweepAmplitudeSpin_->setObjectName(QStringLiteral("sweepAmplitudeDbfs"));
    sweepAmplitudeSpin_->setRange(-180.0, 0.0);
    sweepAmplitudeSpin_->setValue(-45.0);
    sweepAmplitudeSpin_->setSuffix(tr(" dBFS"));

    transientProbabilitySpin_ = new QDoubleSpinBox(group);
    transientProbabilitySpin_->setObjectName(QStringLiteral("transientProbabilityPercent"));
    transientProbabilitySpin_->setRange(0.0, 100.0);
    transientProbabilitySpin_->setDecimals(3);
    transientProbabilitySpin_->setValue(0.2);
    transientProbabilitySpin_->setSuffix(tr(" %/帧"));
    transientAmplitudeSpin_ = new QDoubleSpinBox(group);
    transientAmplitudeSpin_->setObjectName(QStringLiteral("transientAmplitudeDbfs"));
    transientAmplitudeSpin_->setRange(-180.0, 0.0);
    transientAmplitudeSpin_->setValue(-12.0);
    transientAmplitudeSpin_->setSuffix(tr(" dBFS"));
    transientDurationSpin_ = new QDoubleSpinBox(group);
    transientDurationSpin_->setObjectName(QStringLiteral("transientDurationSeconds"));
    transientDurationSpin_->setRange(0.001, 60.0);
    transientDurationSpin_->setDecimals(3);
    transientDurationSpin_->setValue(0.1);
    transientDurationSpin_->setSuffix(tr(" s"));

    unthrottledCheck_ = new QCheckBox(tr("启用"), group);
    unthrottledCheck_->setObjectName(QStringLiteral("unthrottled"));

    form->addRow(tr("无等待压测"), unthrottledCheck_);
    form->addRow(tr("噪声起伏"), noiseDeviationSpin_);
    form->addRow(tr("单音 1"), tone1EnabledCheck_);
    form->addRow(tr("单音 1 频率"), tone1FrequencySpin_->createCompoundWidget(group));
    form->addRow(tr("单音 1 幅度"), tone1AmplitudeSpin_);
    form->addRow(tr("单音 1 带宽"), tone1WidthSpin_->createCompoundWidget(group));
    form->addRow(tr("单音 2"), tone2EnabledCheck_);
    form->addRow(tr("单音 2 频率"), tone2FrequencySpin_->createCompoundWidget(group));
    form->addRow(tr("单音 2 幅度"), tone2AmplitudeSpin_);
    form->addRow(tr("单音 2 带宽"), tone2WidthSpin_->createCompoundWidget(group));
    form->addRow(tr("扫频"), sweepEnabledCheck_);
    form->addRow(tr("扫频方向"), sweepDirectionCombo_);
    form->addRow(tr("扫频起点"), sweepStartFrequencySpin_->createCompoundWidget(group));
    form->addRow(tr("扫频终点"), sweepStopFrequencySpin_->createCompoundWidget(group));
    form->addRow(tr("扫频周期"), sweepPeriodSpin_);
    form->addRow(tr("扫频幅度"), sweepAmplitudeSpin_);
    form->addRow(tr("瞬态概率"), transientProbabilitySpin_);
    form->addRow(tr("瞬态幅度"), transientAmplitudeSpin_);
    form->addRow(tr("瞬态持续"), transientDurationSpin_);
    return group;
}

QWidget* MainWindow::buildTraceGroup()
{
    auto* group = new QGroupBox(tr("轨迹"), this);
    auto* form = new QFormLayout(group);

    traceModeCombo_ = new QComboBox(group);
    traceModeCombo_->setObjectName(QStringLiteral("traceMode"));
    traceModeCombo_->addItem(tr("实时刷新"), static_cast<int>(TraceMode::ClearWrite));
    traceModeCombo_->addItem(tr("平均"), static_cast<int>(TraceMode::Average));
    traceModeCombo_->addItem(tr("最大保持"), static_cast<int>(TraceMode::MaxHold));
    traceModeCombo_->addItem(tr("最小保持"), static_cast<int>(TraceMode::MinHold));

    averageCountSpin_ = new QSpinBox(group);
    averageCountSpin_->setObjectName(QStringLiteral("averageCount"));
    averageCountSpin_->setRange(1, 1024);
    averageCountSpin_->setValue(16);
    averageCountSpin_->setEnabled(false);

    resetTraceButton_ = new QPushButton(tr("清除历史轨迹"), group);
    form->addRow(tr("模式"), traceModeCombo_);
    form->addRow(tr("平均次数"), averageCountSpin_);
    form->addRow(resetTraceButton_);
    return group;
}

QWidget* MainWindow::buildMarkerGroup()
{
    auto* group = new QGroupBox(tr("标记控制 (Marker Controls)"), this);
    auto* form = new QFormLayout(group);

    auto* markerSelectRow = new QWidget(group);
    auto* markerSelectLayout = new QHBoxLayout(markerSelectRow);
    markerSelectLayout->setContentsMargins(0, 0, 0, 0);
    markerSelectLayout->setSpacing(8);

    activeMarkerCombo_ = new QComboBox(markerSelectRow);
    activeMarkerCombo_->setObjectName(QStringLiteral("activeMarker"));
    for (std::size_t index = 0; index < kSpectrumMarkerCount; ++index) {
        activeMarkerCombo_->addItem(QStringLiteral("M%1").arg(index + 1U),
                                    static_cast<int>(index));
    }
    activeMarkerCombo_->setMinimumWidth(64);
    activeMarkerCombo_->setMaximumWidth(96);
    activeMarkerCombo_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);

    markerEnabledCheck_ = new QCheckBox(tr("启用 M1"), markerSelectRow);
    markerEnabledCheck_->setObjectName(QStringLiteral("markerEnabled"));
    markerEnabledCheck_->setChecked(false);
    markerEnabledCheck_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);

    markerSelectLayout->addWidget(activeMarkerCombo_);
    markerSelectLayout->addWidget(markerEnabledCheck_);

    markerFrequencySpin_ = new FrequencySpinBox(group);
    markerFrequencySpin_->setObjectName(QStringLiteral("markerFrequencyMHz"));
    markerFrequencySpin_->setFrequencyRangeHz(-5.0e9, 30.0e9);
    markerFrequencySpin_->setFrequencyHz(1000.0e6);
    markerFrequencySpin_->setEnabled(false);

    peakThresholdSpin_ = new QDoubleSpinBox(group);
    peakThresholdSpin_->setObjectName(QStringLiteral("peakThreshold"));
    peakThresholdSpin_->setRange(-180.0, 50.0);
    peakThresholdSpin_->setDecimals(1);
    peakThresholdSpin_->setValue(-100.0);
    peakThresholdSpin_->setSuffix(tr(" dBFS"));

    peakButton_ = new QPushButton(tr("搜索峰值 (Peak)"), group);
    peakButton_->setObjectName(QStringLiteral("peakButton"));
    previousPeakButton_ = new QPushButton(tr("◀ 上一峰值"), group);
    previousPeakButton_->setObjectName(QStringLiteral("previousPeakButton"));
    nextPeakButton_ = new QPushButton(tr("下一峰值 ▶"), group);
    nextPeakButton_->setObjectName(QStringLiteral("nextPeakButton"));

    auto* peakButtons = new QWidget(group);
    auto* peakLayout = new QHBoxLayout(peakButtons);
    peakLayout->setContentsMargins(0, 0, 0, 0);
    peakLayout->setSpacing(4);
    peakLayout->addWidget(previousPeakButton_);
    peakLayout->addWidget(peakButton_);
    peakLayout->addWidget(nextPeakButton_);

    markerToCenterButton_ = new QPushButton(tr("设为中心 (M->CF)"), group);
    markerToCenterButton_->setObjectName(QStringLiteral("markerToCenterButton"));
    clearMarkerButton_ = new QPushButton(tr("清除当前"), group);
    clearMarkerButton_->setObjectName(QStringLiteral("clearMarkerButton"));
    clearAllMarkersButton_ = new QPushButton(tr("清除全部"), group);
    clearAllMarkersButton_->setObjectName(QStringLiteral("clearAllMarkersButton"));

    auto* actionButtons = new QWidget(group);
    auto* actionLayout = new QHBoxLayout(actionButtons);
    actionLayout->setContentsMargins(0, 0, 0, 0);
    actionLayout->setSpacing(4);
    actionLayout->addWidget(markerToCenterButton_);
    actionLayout->addWidget(clearMarkerButton_);
    actionLayout->addWidget(clearAllMarkersButton_);

    form->addRow(tr("活动标记"), markerSelectRow);
    form->addRow(tr("标记频率"), markerFrequencySpin_->createCompoundWidget(group));
    form->addRow(tr("峰值门限"), peakThresholdSpin_);
    form->addRow(peakButtons);
    form->addRow(actionButtons);

    return group;
}

QWidget* MainWindow::buildMarkerTableGroup()
{
    auto* group = new QGroupBox(tr("标记参数与读数 (Marker Readouts)"), this);
    auto* vbox = new QVBoxLayout(group);
    vbox->setSpacing(10);
    vbox->setContentsMargins(8, 12, 8, 10);

    // 1. 活动标记主读数卡片 (Active Marker Card)
    auto* activeCard = new QFrame(group);
    activeCard->setObjectName(QStringLiteral("activeMarkerCard"));
    activeCard->setStyleSheet(QStringLiteral(
        "QFrame#activeMarkerCard {"
        "  background-color: #071018;"
        "  border: 1.5px solid #FFD54F;"
        "  border-radius: 6px;"
        "  padding: 6px 10px;"
        "}"
    ));
    auto* cardLayout = new QVBoxLayout(activeCard);
    cardLayout->setContentsMargins(4, 4, 4, 4);
    cardLayout->setSpacing(6);

    markerLabel_ = new QLabel(tr("○ M1 未启用\n(点击上方启用或搜索峰值)"), activeCard);
    markerLabel_->setObjectName(QStringLiteral("markerLabel"));
    markerLabel_->setWordWrap(true);
    markerLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    QFont monoFont(QStringLiteral("Consolas, Courier New, monospace"));
    monoFont.setPointSize(11);
    monoFont.setBold(true);
    markerLabel_->setFont(monoFont);
    markerLabel_->setStyleSheet(QStringLiteral("color: #78909C; line-height: 140%;"));

    activeMarkerDeltaLabel_ = new QLabel(tr("Δ 差分: ---"), activeCard);
    activeMarkerDeltaLabel_->setObjectName(QStringLiteral("activeMarkerDeltaLabel"));
    activeMarkerDeltaLabel_->setWordWrap(true);
    activeMarkerDeltaLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    QFont deltaFont(QStringLiteral("Consolas, Courier New, monospace"));
    deltaFont.setPointSize(10);
    deltaFont.setBold(true);
    activeMarkerDeltaLabel_->setFont(deltaFont);
    activeMarkerDeltaLabel_->setStyleSheet(QStringLiteral(
        "color: #80D8FF; background-color: #0D1E2D; border: 1px solid #1A3E5C; border-radius: 4px; padding: 4px 6px;"
    ));

    cardLayout->addWidget(markerLabel_);
    cardLayout->addWidget(activeMarkerDeltaLabel_);
    vbox->addWidget(activeCard);

    // 2. 多标记一览表 (Multi-Marker Table)
    markerTable_ = new QTableWidget(4, 4, group);
    markerTable_->setObjectName(QStringLiteral("markerTable"));
    markerTable_->setHorizontalHeaderLabels({ tr("标记"), tr("频率"), tr("幅度"), tr("Δ 相对M1") });
    markerTable_->verticalHeader()->setVisible(false);
    markerTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    markerTable_->setSelectionMode(QAbstractItemView::SingleSelection);
    markerTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    markerTable_->setShowGrid(true);
    markerTable_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    markerTable_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    markerTable_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    markerTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Fixed);
    markerTable_->setColumnWidth(0, 62);
    markerTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Fixed);
    markerTable_->setColumnWidth(1, 102);
    markerTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Fixed);
    markerTable_->setColumnWidth(2, 72);
    markerTable_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    markerTable_->setFixedHeight(156);

    const QStringList markerNames = {
        QStringLiteral("● M1 [Ref]"),
        QStringLiteral("● M2"),
        QStringLiteral("● M3"),
        QStringLiteral("● M4")
    };
    const QColor markerColors[] = {
        QColor(255, 213, 79),
        QColor(0, 229, 255),
        QColor(255, 64, 129),
        QColor(0, 230, 118)
    };

    for (int row = 0; row < 4; ++row) {
        auto* itemM = new QTableWidgetItem(markerNames[row]);
        itemM->setForeground(markerColors[row]);
        itemM->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);

        auto* itemF = new QTableWidgetItem(QStringLiteral("--"));
        itemF->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);

        auto* itemA = new QTableWidgetItem(QStringLiteral("--"));
        itemA->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);

        auto* itemD = new QTableWidgetItem(row == 0 ? tr("[基准]") : QStringLiteral("--"));
        itemD->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);

        markerTable_->setItem(row, 0, itemM);
        markerTable_->setItem(row, 1, itemF);
        markerTable_->setItem(row, 2, itemA);
        markerTable_->setItem(row, 3, itemD);
        markerTable_->setRowHeight(row, 29);
    }

    connect(markerTable_, &QTableWidget::cellClicked, this, [this](int row, int) {
        if (row >= 0 && row < static_cast<int>(kSpectrumMarkerCount)) {
            activeMarkerCombo_->setCurrentIndex(row);
        }
    });

    vbox->addWidget(markerTable_);

    // 3. 全标记多路差分卡片看板 (Delta Details Deck - 充分利用下方空闲空间)
    auto* deltaDeckHeader = new QLabel(tr("差分测量速览看板 (Delta vs M1):"), group);
    deltaDeckHeader->setStyleSheet(QStringLiteral("font-size: 11px; font-weight: bold; color: #90A4AE; margin-top: 4px;"));
    vbox->addWidget(deltaDeckHeader);

    const QColor deltaColors[] = {
        QColor(0, 229, 255),  // M2
        QColor(255, 64, 129), // M3
        QColor(0, 230, 118)   // M4
    };

    for (std::size_t i = 0; i < 3; ++i) {
        auto* card = new QFrame(group);
        card->setObjectName(QStringLiteral("deltaCard_%1").arg(i + 2));
        card->setCursor(Qt::PointingHandCursor);
        card->setToolTip(tr("点击直接切换活动标记至 M%1").arg(i + 2));
        card->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        card->setStyleSheet(QStringLiteral(
            "QFrame {"
            "  background-color: #0A141E;"
            "  border: 1px solid #1E3347;"
            "  border-radius: 5px;"
            "  padding: 4px 8px;"
            "}"
            "QFrame:hover {"
            "  background-color: #0F1E2C;"
            "  border: 1px solid %1;"
            "}"
        ).arg(deltaColors[i].name()));

        auto* cLayout = new QVBoxLayout(card);
        cLayout->setContentsMargins(6, 4, 6, 4);
        cLayout->setSpacing(2);

        auto* tLabel = new QLabel(QStringLiteral("○ M%1 - M1 (待启用)").arg(i + 2), card);
        tLabel->setFont(QFont(QStringLiteral("Consolas, Courier New, monospace"), 9, QFont::Bold));
        tLabel->setStyleSheet(QStringLiteral("color: %1;").arg(deltaColors[i].name()));
        tLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);

        auto* vLabel = new QLabel(tr("启用 M%1 后自动测量差分").arg(i + 2), card);
        vLabel->setFont(QFont(QStringLiteral("Consolas, Courier New, monospace"), 9));
        vLabel->setStyleSheet(QStringLiteral("color: #78909C;"));
        vLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        vLabel->setWordWrap(true);

        cLayout->addWidget(tLabel);
        cLayout->addWidget(vLabel);

        card->installEventFilter(this);
        tLabel->installEventFilter(this);
        vLabel->installEventFilter(this);

        deltaCards_[i] = card;
        deltaCardTitleLabels_[i] = tLabel;
        deltaCardValueLabels_[i] = vLabel;

        vbox->addWidget(card);
    }

    return group;
}

QWidget* MainWindow::buildFileGroup()
{
    auto* group = new QGroupBox(tr("文件"), this);
    auto* layout = new QGridLayout(group);
    screenshotButton_ = new QPushButton(tr("保存 PNG 截图"), group);
    exportCsvButton_ = new QPushButton(tr("导出当前 CSV"), group);
    fileOperationLabel_ = new QLabel(tr("就绪"), group);
    fileOperationLabel_->setWordWrap(true);
    layout->addWidget(screenshotButton_, 0, 0);
    layout->addWidget(exportCsvButton_, 0, 1);
    int statusRow = 1;
    if (simulationControl_) {
        saveScenarioButton_ = new QPushButton(tr("保存模拟场景"), group);
        saveScenarioButton_->setObjectName(QStringLiteral("saveScenarioButton"));
        layout->addWidget(saveScenarioButton_, 1, 0, 1, 2);
        statusRow = 2;
    }
    layout->addWidget(fileOperationLabel_, statusRow, 0, 1, 2);
    return group;
}

QWidget* MainWindow::buildTelemetryGroup()
{
    auto* group = new QGroupBox(tr("运行状态"), this);
    auto* form = new QFormLayout(group);
    sourceStateLabel_ = new QLabel(tr("已停止"), group);
    inputRateLabel_ = new QLabel(QStringLiteral("0 FPS"), group);
    displayRateLabel_ = new QLabel(QStringLiteral("0 FPS"), group);
    dataRateLabel_ = new QLabel(QStringLiteral("0 B/s"), group);
    sourceDropLabel_ = new QLabel(QStringLiteral("0"), group);
    invalidFrameLabel_ = new QLabel(QStringLiteral("0"), group);
    processingDropLabel_ = new QLabel(QStringLiteral("0"), group);
    publishedFrameLabel_ = new QLabel(QStringLiteral("0 / 0"), group);
    displaySkippedLabel_ = new QLabel(QStringLiteral("0 / 0"), group);
    displaySkippedLabel_->setObjectName(QStringLiteral("displaySkipped"));
    uptimeLabel_ = new QLabel(QStringLiteral("0.0 s"), group);
    fftSizeLabel_ = new QLabel(QStringLiteral("--"), group);
    latencyLabel_ = new QLabel(QStringLiteral("--"), group);
    latencyP95Label_ = new QLabel(QStringLiteral("--"), group);
    latencyP95Label_->setObjectName(QStringLiteral("latencyP95"));
    processingTimeLabel_ = new QLabel(QStringLiteral("0.000 ms"), group);
    processingTimeLabel_->setObjectName(QStringLiteral("processingTime"));
    renderTimeLabel_ = new QLabel(QStringLiteral("0.000 ms"), group);
    renderTimeLabel_->setObjectName(QStringLiteral("renderTime"));
    queueDepthLabel_ = new QLabel(QStringLiteral("0"), group);
    queueDepthLabel_->setObjectName(QStringLiteral("queueDepth"));
    lastErrorLabel_ = new QLabel(tr("无"), group);
    lastErrorLabel_->setWordWrap(true);

    form->addRow(tr("状态"), sourceStateLabel_);
    form->addRow(tr("输入速率"), inputRateLabel_);
    form->addRow(tr("显示速率"), displayRateLabel_);
    form->addRow(tr("输入数据率"), dataRateLabel_);
    form->addRow(tr("源/传输丢帧"), sourceDropLabel_);
    form->addRow(tr("无效帧"), invalidFrameLabel_);
    form->addRow(tr("处理丢帧"), processingDropLabel_);
    form->addRow(tr("发布/提交"), publishedFrameLabel_);
    form->addRow(tr("显示跳过/已显示"), displaySkippedLabel_);
    form->addRow(tr("运行时间"), uptimeLabel_);
    form->addRow(tr("FFT 点数"), fftSizeLabel_);
    form->addRow(tr("帧龄"), latencyLabel_);
    form->addRow(tr("显示延迟 P95"), latencyP95Label_);
    form->addRow(tr("处理耗时"), processingTimeLabel_);
    form->addRow(tr("绘制耗时"), renderTimeLabel_);
    form->addRow(tr("处理队列深度"), queueDepthLabel_);
    form->addRow(tr("最近错误"), lastErrorLabel_);
    return group;
}

void MainWindow::connectUi()
{
    connect(startStopButton_, &QPushButton::clicked, this, &MainWindow::toggleAcquisition);
    connect(singleButton_, &QPushButton::clicked, this, &MainWindow::singleAcquisition);
    if (autoTuneButton_) {
        connect(autoTuneButton_, &QPushButton::clicked, this, &MainWindow::autoTune);
    }
    connect(fullScreenButton_, &QPushButton::clicked, this, &MainWindow::toggleFullScreen);
    connect(screenshotButton_, &QPushButton::clicked, this, &MainWindow::saveScreenshot);
    connect(exportCsvButton_, &QPushButton::clicked, this, &MainWindow::exportCsv);
    if (saveScenarioButton_) {
        connect(saveScenarioButton_, &QPushButton::clicked,
                this, &MainWindow::saveSimulationScenario);
    }
    connect(peakButton_, &QPushButton::clicked, this, [this] {
        plot_->peakSearch();
        refreshMarkerLabels();
    });
    connect(nextPeakButton_, &QPushButton::clicked, this, [this] {
        plot_->nextPeak();
        refreshMarkerLabels();
    });
    connect(previousPeakButton_, &QPushButton::clicked, this, [this] {
        plot_->previousPeak();
        refreshMarkerLabels();
    });
    connect(markerToCenterButton_, &QPushButton::clicked, this, &MainWindow::markerToCenter);
    connect(clearMarkerButton_, &QPushButton::clicked, this, [this] {
        plot_->clearMarker();
        refreshMarkerLabels();
    });
    connect(clearAllMarkersButton_, &QPushButton::clicked, this, [this] {
        plot_->clearAllMarkers();
        refreshMarkerLabels();
    });
    connect(activeMarkerCombo_, qOverload<int>(&QComboBox::currentIndexChanged),
            this, [this](const int index) {
        if (index >= 0) {
            plot_->setActiveMarker(static_cast<std::size_t>(index));
            refreshMarkerLabels();
        }
    });
    connect(markerEnabledCheck_, &QCheckBox::toggled, this, &MainWindow::handleMarkerEnableToggled);
    connect(markerFrequencySpin_, &FrequencySpinBox::editingFinished, this, &MainWindow::applyMarkerFrequencyFromUi);
    connect(peakThresholdSpin_, qOverload<double>(&QDoubleSpinBox::valueChanged),
            this, [this](const double threshold) {
        plot_->setPeakThreshold(static_cast<float>(threshold));
    });
    connect(plot_, &SpectrumPlotWidget::markerCleared, this, [this] {
        refreshMarkerLabels();
    });
    connect(resetTraceButton_, &QPushButton::clicked, this, [this] {
        pipeline_.resetTrace();
    });

    connect(centerFrequencySpin_, &FrequencySpinBox::frequencyChanged,
            this, [this](double) { applySourceConfiguration(); });
    connect(spanSpin_, &FrequencySpinBox::frequencyChanged,
            this, [this](double) { applySourceConfiguration(); });
    connect(startFrequencySpin_, &FrequencySpinBox::frequencyChanged,
            this, [this](double) { applyStartStopConfiguration(); });
    connect(stopFrequencySpin_, &FrequencySpinBox::frequencyChanged,
            this, [this](double) { applyStartStopConfiguration(); });
    connect(sourceFrameRateSpin_, &QDoubleSpinBox::editingFinished,
            this, &MainWindow::applyNonFrequencySourceConfiguration);
    connect(noiseFloorSpin_, &QDoubleSpinBox::editingFinished,
            this, &MainWindow::applyNonFrequencySourceConfiguration);
    connect(sourceKindCombo_, qOverload<int>(&QComboBox::currentIndexChanged),
            this, &MainWindow::handleSourceKindChanged);
    connect(dmaModeCombo_, qOverload<int>(&QComboBox::currentIndexChanged),
            this, [this](int) {
        updateHardwareUiState();
        applyNonFrequencySourceConfiguration();
    });
    connect(cicRateSpin_, qOverload<int>(&QSpinBox::valueChanged),
            this, [this](int) {
        if (cicRateSpin_->value() > 1 && cicRateSpin_->value() < 4) {
            const QSignalBlocker blocker(cicRateSpin_);
            cicRateSpin_->setValue(4);
        }
        updateHardwareUiState();
        applyNonFrequencySourceConfiguration();
    });
    connect(cicTruncSpin_, qOverload<int>(&QSpinBox::valueChanged),
            this, &MainWindow::applyNonFrequencySourceConfiguration);
    connect(hbLevelSpin_, qOverload<int>(&QSpinBox::valueChanged),
            this, [this](int) {
        updateHardwareUiState();
        applyNonFrequencySourceConfiguration();
    });
    connect(maxHoldFramesSpin_, qOverload<int>(&QSpinBox::valueChanged),
            this, &MainWindow::applyNonFrequencySourceConfiguration);
    connect(ddsFrequencySpin_, &FrequencySpinBox::frequencyChanged,
            this, [this](double) { applyNonFrequencySourceConfiguration(); });
    connect(fftSizeCombo_, qOverload<int>(&QComboBox::currentIndexChanged),
            this, &MainWindow::applyNonFrequencySourceConfiguration);
    connect(traceModeCombo_, qOverload<int>(&QComboBox::currentIndexChanged),
            this, &MainWindow::applyTraceConfiguration);
    connect(averageCountSpin_, qOverload<int>(&QSpinBox::valueChanged),
            this, &MainWindow::applyTraceConfiguration);
    connect(referenceLevelSpin_, &QDoubleSpinBox::editingFinished,
            this, &MainWindow::applyAmplitudeScale);
    connect(bottomLevelSpin_, &QDoubleSpinBox::editingFinished,
            this, &MainWindow::applyAmplitudeScale);
    connect(verticalScaleSpin_, &QDoubleSpinBox::editingFinished,
            this, &MainWindow::applyVerticalScale);

    connect(source_.get(), &ISpectrumSource::stateChanged,
            this, &MainWindow::handleSourceState);
    connect(source_.get(), &ISpectrumSource::errorOccurred, this, [this](const QString& message) {
        lastSourceError_ = message;
        lastSourceErrorTime_ = QDateTime::currentDateTime().toString(
            QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        lastErrorLabel_->setText(tr("%1：%2").arg(lastSourceErrorTime_, lastSourceError_));
        QMessageBox::critical(this, tr("数据源错误"), message);
    });
    connect(plot_, &SpectrumPlotWidget::markerChanged,
            this, &MainWindow::handleMarkerChanged);
    connect(plot_, &SpectrumPlotWidget::spanScaleRequested,
            this, &MainWindow::handleSpanScaleRequested);
    connect(plot_, &SpectrumPlotWidget::frequencyPanRequested,
            this, &MainWindow::handleFrequencyPanRequested);
    connect(plot_, &SpectrumPlotWidget::frequencyRangeSelected,
            this, &MainWindow::handleFrequencyRangeSelected);
    connect(plot_, &SpectrumPlotWidget::frequencyRangeResetRequested,
            this, &MainWindow::resetFrequencyRange);
    connect(plot_, &SpectrumPlotWidget::framePainted,
            this, &MainWindow::recordPaintedFrameLatency);

    connect(displayViewModeCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](const int index) {
        setDisplayViewMode(displayViewModeCombo_->itemData(index).toInt());
    });
    connect(waterfallColormapCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](const int index) {
        setWaterfallColormap(waterfallColormapCombo_->itemData(index).toInt());
    });
    connect(waterfallHistorySpin_, qOverload<int>(&QSpinBox::valueChanged),
            this, &MainWindow::applyWaterfallSettings);
    connect(waterfallClearButton_, &QPushButton::clicked,
            waterfallPlot_, &WaterfallPlotWidget::clear);

    connect(waterfallPlot_, &WaterfallPlotWidget::spanScaleRequested,
            this, &MainWindow::handleSpanScaleRequested);
    connect(waterfallPlot_, &WaterfallPlotWidget::frequencyPanRequested,
            this, &MainWindow::handleFrequencyPanRequested);
    connect(waterfallPlot_, &WaterfallPlotWidget::frequencyRangeSelected,
            this, &MainWindow::handleFrequencyRangeSelected);
    connect(waterfallPlot_, &WaterfallPlotWidget::frequencyRangeResetRequested,
            this, &MainWindow::resetFrequencyRange);

    auto* escapeShortcut = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    connect(escapeShortcut, &QShortcut::activated, this, [this] {
        if (isFullScreen()) {
            toggleFullScreen();
        }
    });
}

void MainWindow::loadSettings()
{
    if (!settingsEnabled_) {
        return;
    }

    QSettings storage;
    const SettingsLoadResult result = ConfigurationStore::load(storage);
    const AppSettings& settings = result.settings;
    if (!result.warning.isEmpty()) {
        qWarning().noquote() << result.warning;
    }
    if (!settings.windowGeometry.isEmpty()) {
        if (restoreGeometry(settings.windowGeometry)) {
            restoredGeometry_ = true;
        } else {
            qWarning() << "Ignoring invalid saved window geometry.";
        }
    }

    centerFrequencySpin_->setFrequencyHz(settings.centerFrequencyMHz * 1.0e6);
    spanSpin_->setFrequencyHz(settings.spanMHz * 1.0e6);
    synchronizeStartStopFromCenterSpan();
    sourceFrameRateSpin_->setValue(settings.sourceFrameRate);
    noiseFloorSpin_->setValue(settings.noiseFloorDbfs);
    if (simulationControl_) {
        unthrottledCheck_->setChecked(settings.unthrottled);
        sourceFrameRateSpin_->setEnabled(!settings.unthrottled);
        noiseDeviationSpin_->setValue(settings.noiseDeviationDb);
        tone1EnabledCheck_->setChecked(settings.tone1Enabled);
        tone1FrequencySpin_->setFrequencyHz(settings.tone1FrequencyMHz * 1.0e6);
        tone1AmplitudeSpin_->setValue(settings.tone1AmplitudeDbfs);
        tone1WidthSpin_->setFrequencyHz(settings.tone1WidthMHz * 1.0e6);
        tone2EnabledCheck_->setChecked(settings.tone2Enabled);
        tone2FrequencySpin_->setFrequencyHz(settings.tone2FrequencyMHz * 1.0e6);
        tone2AmplitudeSpin_->setValue(settings.tone2AmplitudeDbfs);
        tone2WidthSpin_->setFrequencyHz(settings.tone2WidthMHz * 1.0e6);
        sweepEnabledCheck_->setChecked(settings.sweepEnabled);
        sweepStartFrequencySpin_->setFrequencyHz(settings.sweepStartFrequencyMHz * 1.0e6);
        sweepStopFrequencySpin_->setFrequencyHz(settings.sweepStopFrequencyMHz * 1.0e6);
        const int sweepDirectionIndex = sweepDirectionCombo_->findData(settings.sweepDirection);
        if (sweepDirectionIndex >= 0) {
            sweepDirectionCombo_->setCurrentIndex(sweepDirectionIndex);
        }
        sweepPeriodSpin_->setValue(settings.sweepPeriodSeconds);
        sweepAmplitudeSpin_->setValue(settings.sweepAmplitudeDbfs);
        transientProbabilitySpin_->setValue(settings.transientProbabilityPercent);
        transientAmplitudeSpin_->setValue(settings.transientAmplitudeDbfs);
        transientDurationSpin_->setValue(settings.transientDurationSeconds);
    }
    referenceLevelSpin_->setValue(settings.referenceLevelDbfs);
    bottomLevelSpin_->setValue(settings.bottomLevelDbfs);
    setTraceColorPreset(settings.plotColorPreset);
    if (!settings.customTraceColorHex.isEmpty()) {
        customTraceColor_ = QColor(settings.customTraceColorHex);
        if (settings.plotColorPreset == 6 && customTraceColorAction_) {
            QPixmap pix(14, 14);
            pix.fill(customTraceColor_);
            customTraceColorAction_->setIcon(QIcon(pix));
            customTraceColorAction_->setChecked(true);
        }
    }
    setTraceLineWidth(settings.plotLineWidth);
    setGridVisible(settings.plotGridVisible);
    setPlotTheme(settings.plotTheme);
    if (!settings.customThemeColorHex.isEmpty()) {
        customThemeColor_ = QColor(settings.customThemeColorHex);
        if (settings.plotTheme == 4 && customThemeAction_) {
            QPixmap pix(14, 14);
            pix.fill(customThemeColor_);
            customThemeAction_->setIcon(QIcon(pix));
            customThemeAction_->setChecked(true);
        }
    }
    averageCountSpin_->setValue(settings.averageCount);

    const int fftIndex = fftSizeCombo_->findData(settings.binCount);
    if (fftIndex >= 0) {
        fftSizeCombo_->setCurrentIndex(fftIndex);
    }
    const int traceIndex = traceModeCombo_->findData(settings.traceMode);
    if (traceIndex >= 0) {
        traceModeCombo_->setCurrentIndex(traceIndex);
    }
    const int viewModeIndex = displayViewModeCombo_->findData(settings.displayViewMode);
    if (viewModeIndex >= 0) {
        displayViewModeCombo_->setCurrentIndex(viewModeIndex);
    }
    const int colormapIndex = waterfallColormapCombo_->findData(settings.waterfallColormap);
    if (colormapIndex >= 0) {
        waterfallColormapCombo_->setCurrentIndex(colormapIndex);
    }
    waterfallHistorySpin_->setValue(settings.waterfallHistoryDepth);
    applyDisplayViewMode();
    applyWaterfallSettings();
}

void MainWindow::saveSettings() const
{
    if (!settingsEnabled_ || !centerFrequencySpin_) {
        return;
    }

    AppSettings settings;
    settings.windowGeometry = saveGeometry();
    settings.centerFrequencyMHz = centerFrequencySpin_->valueMHz();
    settings.spanMHz = spanSpin_->valueMHz();
    settings.binCount = fftSizeCombo_->currentData().toInt();
    settings.sourceFrameRate = sourceFrameRateSpin_->value();
    settings.noiseFloorDbfs = noiseFloorSpin_->value();
    if (simulationControl_) {
        settings.unthrottled = unthrottledCheck_->isChecked();
        settings.noiseDeviationDb = noiseDeviationSpin_->value();
        settings.tone1Enabled = tone1EnabledCheck_->isChecked();
        settings.tone1FrequencyMHz = tone1FrequencySpin_->valueMHz();
        settings.tone1AmplitudeDbfs = tone1AmplitudeSpin_->value();
        settings.tone1WidthMHz = tone1WidthSpin_->valueMHz();
        settings.tone2Enabled = tone2EnabledCheck_->isChecked();
        settings.tone2FrequencyMHz = tone2FrequencySpin_->valueMHz();
        settings.tone2AmplitudeDbfs = tone2AmplitudeSpin_->value();
        settings.tone2WidthMHz = tone2WidthSpin_->valueMHz();
        settings.sweepEnabled = sweepEnabledCheck_->isChecked();
        settings.sweepStartFrequencyMHz = sweepStartFrequencySpin_->valueMHz();
        settings.sweepStopFrequencyMHz = sweepStopFrequencySpin_->valueMHz();
        settings.sweepDirection = sweepDirectionCombo_->currentData().toInt();
        settings.sweepPeriodSeconds = sweepPeriodSpin_->value();
        settings.sweepAmplitudeDbfs = sweepAmplitudeSpin_->value();
        settings.transientProbabilityPercent = transientProbabilitySpin_->value();
        settings.transientAmplitudeDbfs = transientAmplitudeSpin_->value();
        settings.transientDurationSeconds = transientDurationSpin_->value();
    }
    settings.referenceLevelDbfs = referenceLevelSpin_->value();
    settings.bottomLevelDbfs = bottomLevelSpin_->value();
    settings.plotColorPreset = plotColorPreset_;
    settings.customTraceColorHex = customTraceColor_.name(QColor::HexRgb);
    settings.plotLineWidth = plotLineWidth_;
    settings.plotGridVisible = plotGridVisible_;
    settings.plotTheme = plotTheme_;
    settings.customThemeColorHex = customThemeColor_.name(QColor::HexRgb);
    settings.traceMode = traceModeCombo_->currentData().toInt();
    settings.averageCount = averageCountSpin_->value();
    settings.displayViewMode = displayViewModeCombo_->currentData().toInt();
    settings.waterfallColormap = waterfallColormapCombo_->currentData().toInt();
    settings.waterfallHistoryDepth = waterfallHistorySpin_->value();

    QSettings storage;
    const SettingsSaveResult result = ConfigurationStore::save(storage, settings);
    if (!result.success) {
        qWarning().noquote() << result.errorMessage;
    }
}

QScreen* MainWindow::currentScreen() const
{
    if (const QWindow* handle = windowHandle()) {
        if (QScreen* screen = handle->screen()) {
            return screen;
        }
    }
    if (QScreen* screen = QGuiApplication::screenAt(frameGeometry().center())) {
        return screen;
    }
    return QGuiApplication::primaryScreen();
}

void MainWindow::applyInitialWindowGeometry()
{
    if (isFullScreen() || isMaximized()) {
        return;
    }

    QScreen* screen = currentScreen();
    if (!screen) {
        return;
    }

    QRect available = screen->availableGeometry().adjusted(8, 8, -8, -8);
    if (available.width() < 320 || available.height() < 240) {
        available = screen->availableGeometry();
    }

    bool restoredGeometryVisible = false;
    if (restoredGeometry_) {
        const QRect current = geometry();
        const int requiredWidth = std::min(320, current.width());
        const int requiredHeight = std::min(200, current.height());
        for (const QScreen* candidate : QGuiApplication::screens()) {
            const QRect intersection = candidate->availableGeometry().intersected(current);
            if (intersection.width() >= requiredWidth
                && intersection.height() >= requiredHeight) {
                restoredGeometryVisible = true;
                break;
            }
        }
    }

    if (!restoredGeometryVisible) {
        const QSize targetSize = QSize(1440, 860).boundedTo(available.size());
        resize(targetSize);
        QRect target(QPoint(0, 0), targetSize);
        target.moveCenter(available.center());
        move(target.topLeft());
        return;
    }

    ensureWindowWithinScreen();
}

void MainWindow::ensureWindowWithinScreen()
{
    if (isFullScreen() || isMaximized()) {
        return;
    }

    QScreen* screen = currentScreen();
    if (!screen) {
        return;
    }

    QRect available = screen->availableGeometry().adjusted(8, 8, -8, -8);
    if (available.width() < 320 || available.height() < 240) {
        available = screen->availableGeometry();
    }

    const QRect initialFrame = frameGeometry();
    const QSize frameChrome = initialFrame.size() - size();
    const QSize maximumClientSize(
        std::max(1, available.width() - frameChrome.width()),
        std::max(1, available.height() - frameChrome.height()));
    const QSize targetClientSize = size().boundedTo(maximumClientSize);
    if (targetClientSize != size()) {
        resize(targetClientSize);
    }

    const QRect currentFrame = frameGeometry();
    const int maxX = std::max(available.left(),
                              available.right() - currentFrame.width() + 1);
    const int maxY = std::max(available.top(),
                              available.bottom() - currentFrame.height() + 1);
    const QPoint targetFramePosition(
        std::clamp(currentFrame.left(), available.left(), maxX),
        std::clamp(currentFrame.top(), available.top(), maxY));
    if (targetFramePosition != currentFrame.topLeft()) {
        const QPoint frameDelta = targetFramePosition - currentFrame.topLeft();
        move(pos() + frameDelta);
    }
}

void MainWindow::applyResponsiveLayout()
{
    if (!mainSplitter_ || !controlPanel_) {
        return;
    }

    const bool compact = width() < 1180 || height() > width() * 1.15;
    if (layoutInitialized_ && compact == compactLayout_) {
        return;
    }

    layoutInitialized_ = true;
    compactLayout_ = compact;

    if (compact) {
        mainSplitter_->setOrientation(Qt::Vertical);
        controlPanel_->setMinimumWidth(0);
        controlPanel_->setMaximumWidth(QWIDGETSIZE_MAX);
        controlPanel_->setMinimumHeight(220);
        controlPanel_->setMaximumHeight(QWIDGETSIZE_MAX);
        controlPanel_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

        const int availableHeight = mainSplitter_->height() > 0
            ? mainSplitter_->height() : height();
        const int panelHeight = std::clamp(availableHeight * 36 / 100, 220, 420);
        mainSplitter_->setSizes({
            std::max(200, availableHeight - panelHeight - mainSplitter_->handleWidth()),
            panelHeight
        });
    } else {
        mainSplitter_->setOrientation(Qt::Horizontal);
        controlPanel_->setMinimumHeight(0);
        controlPanel_->setMaximumHeight(QWIDGETSIZE_MAX);
        controlPanel_->setMinimumWidth(300);
        controlPanel_->setMaximumWidth(400);
        controlPanel_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);

        const int availableWidth = mainSplitter_->width() > 0
            ? mainSplitter_->width() : width();
        const int panelWidth = std::clamp(availableWidth * 23 / 100, 300, 400);
        mainSplitter_->setSizes({
            std::max(200, availableWidth - panelWidth - mainSplitter_->handleWidth()),
            panelWidth
        });
    }

    mainSplitter_->setStretchFactor(0, 1);
    mainSplitter_->setStretchFactor(1, 0);
    configureFormWrapPolicy(compact);
}

void MainWindow::configureFormWrapPolicy(const bool compact)
{
    if (!controlPanel_) {
        return;
    }

    const auto forms = controlPanel_->findChildren<QFormLayout*>();
    for (QFormLayout* form : forms) {
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        form->setFormAlignment(Qt::AlignLeft | Qt::AlignTop);
        form->setRowWrapPolicy(compact
            ? QFormLayout::WrapAllRows
            : QFormLayout::WrapLongRows);
        form->invalidate();
    }
    controlPanel_->updateGeometry();
}

void MainWindow::scheduleResponsiveLayout()
{
    if (layoutUpdateTimer_) {
        layoutUpdateTimer_->start();
    } else {
        applyResponsiveLayout();
    }
}

void MainWindow::loadSimulationConfiguration(const SimulationConfig& config)
{
    if (!simulationControl_) {
        return;
    }

    centerFrequencySpin_->setFrequencyHz(config.centerFrequencyHz);
    spanSpin_->setFrequencyHz(config.spanHz);
    synchronizeStartStopFromCenterSpan();
    sourceFrameRateSpin_->setValue(config.frameRate);
    unthrottledCheck_->setChecked(config.unthrottled);
    sourceFrameRateSpin_->setEnabled(!config.unthrottled);
    noiseFloorSpin_->setValue(config.noiseFloorDbfs);
    noiseDeviationSpin_->setValue(config.noiseDeviationDb);

    const ToneConfig emptyTone { false, config.centerFrequencyHz, -20.0F, 1.0e6 };
    const ToneConfig& tone1 = config.tones.empty() ? emptyTone : config.tones[0];
    const ToneConfig& tone2 = config.tones.size() < 2 ? emptyTone : config.tones[1];
    tone1EnabledCheck_->setChecked(tone1.enabled);
    tone1FrequencySpin_->setFrequencyHz(tone1.frequencyHz);
    tone1AmplitudeSpin_->setValue(tone1.amplitudeDbfs);
    tone1WidthSpin_->setFrequencyHz(tone1.widthHz);
    tone2EnabledCheck_->setChecked(tone2.enabled);
    tone2FrequencySpin_->setFrequencyHz(tone2.frequencyHz);
    tone2AmplitudeSpin_->setValue(tone2.amplitudeDbfs);
    tone2WidthSpin_->setFrequencyHz(tone2.widthHz);

    sweepEnabledCheck_->setChecked(config.sweepEnabled);
    sweepStartFrequencySpin_->setFrequencyHz(config.sweepStartHz);
    sweepStopFrequencySpin_->setFrequencyHz(config.sweepStopHz);
    const int directionIndex = sweepDirectionCombo_->findData(
        static_cast<int>(config.sweepDirection));
    if (directionIndex >= 0) {
        sweepDirectionCombo_->setCurrentIndex(directionIndex);
    }
    sweepPeriodSpin_->setValue(config.sweepPeriodSeconds);
    sweepAmplitudeSpin_->setValue(config.sweepAmplitudeDbfs);
    transientProbabilitySpin_->setValue(config.transientProbability * 100.0F);
    transientAmplitudeSpin_->setValue(config.transientAmplitudeDbfs);
    transientDurationSpin_->setValue(config.transientDurationSeconds);

    const int fftIndex = fftSizeCombo_->findData(static_cast<int>(config.binCount));
    if (fftIndex >= 0) {
        fftSizeCombo_->setCurrentIndex(fftIndex);
    }
}

void MainWindow::updateButtonStates(const SourceState state)
{
    const bool running = state == SourceState::Running || state == SourceState::Starting;

    if (startStopButton_) {
        startStopButton_->setEnabled(true);
        if (running) {
            startStopButton_->setText(tr("■  停止"));
            startStopButton_->setStyleSheet(QStringLiteral(
                "QPushButton { "
                "  font-size: 13px; font-weight: bold; color: #ff5252; "
                "  background-color: #2d1515; border: 1.5px solid #ff5252; "
                "  border-radius: 3px; padding: 6px 12px; "
                "} "
                "QPushButton:hover { background-color: #421d1d; border-color: #ff8a80; color: #ff8a80; } "
                "QPushButton:pressed { background-color: #572222; } "
                "QPushButton:disabled { color: #785a5a; border-color: #422828; background-color: #1e1313; }"));
        } else {
            startStopButton_->setText(tr("▶  开始 / 连续"));
            startStopButton_->setStyleSheet(QStringLiteral(
                "QPushButton { "
                "  font-size: 13px; font-weight: bold; color: #00e676; "
                "  background-color: #0d2315; border: 1.5px solid #00e676; "
                "  border-radius: 3px; padding: 6px 12px; "
                "} "
                "QPushButton:hover { background-color: #153822; border-color: #69f0ae; color: #69f0ae; } "
                "QPushButton:pressed { background-color: #1f4f30; } "
                "QPushButton:disabled { color: #5a7364; border-color: #2e4737; background-color: #121c15; }"));
        }
    }

    if (singleButton_) {
        singleButton_->setEnabled(!running);
    }

    if (statusStateChip_) {
        switch (state) {
        case SourceState::Running:
        case SourceState::Starting:
            statusStateChip_->setText(tr("【● 运行中】"));
            statusStateChip_->setStyleSheet(
                QStringLiteral("QLabel { font-weight: bold; padding: 2px 8px; border-radius: 3px; background: #1b5e20; color: #a5d6a7; border: 1px solid #2e7d32; }"));
            break;
        case SourceState::Paused:
            statusStateChip_->setText(tr("【❚❚ 已暂停】"));
            statusStateChip_->setStyleSheet(
                QStringLiteral("QLabel { font-weight: bold; padding: 2px 8px; border-radius: 3px; background: #e65100; color: #ffe0b2; border: 1px solid #ef6c00; }"));
            break;
        case SourceState::Error:
            statusStateChip_->setText(tr("【⚠ 异常】"));
            statusStateChip_->setStyleSheet(
                QStringLiteral("QLabel { font-weight: bold; padding: 2px 8px; border-radius: 3px; background: #b71c1c; color: #ffcdd2; border: 1px solid #c62828; }"));
            break;
        default:
            statusStateChip_->setText(tr("【■ 已停止】"));
            statusStateChip_->setStyleSheet(
                QStringLiteral("QLabel { font-weight: bold; padding: 2px 8px; border-radius: 3px; background: #263238; color: #b0bec5; border: 1px solid #37474f; }"));
            break;
        }
    }
}

void MainWindow::ensureSimulationTabCreated()
{
    if (simulationTab_) {
        if (simulationTabIndex_ >= 0 && mainTabWidget_) {
            mainTabWidget_->setTabVisible(simulationTabIndex_, true);
        }
        return;
    }

    auto* simPage = new QWidget;
    simPage->setMinimumWidth(0);
    simPage->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    auto* simLayout = new QVBoxLayout(simPage);
    simLayout->setContentsMargins(2, 4, 2, 4);
    simLayout->setSpacing(6);
    simLayout->addWidget(buildSimulationGroup());
    simLayout->addStretch(1);

    auto* simScroll = new QScrollArea;
    simScroll->setWidgetResizable(true);
    simScroll->setFrameShape(QFrame::NoFrame);
    simScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    simScroll->setWidget(simPage);
    simulationTab_ = simScroll;
    simulationTabIndex_ = mainTabWidget_->insertTab(1, simScroll, tr("模拟信号源"));

    for (QDoubleSpinBox* spin : std::initializer_list<QDoubleSpinBox*>{
             noiseDeviationSpin_, tone1FrequencySpin_,
             tone1AmplitudeSpin_, tone1WidthSpin_,
             tone2FrequencySpin_, tone2AmplitudeSpin_,
             tone2WidthSpin_, sweepStartFrequencySpin_,
             sweepStopFrequencySpin_, sweepPeriodSpin_,
             sweepAmplitudeSpin_, transientProbabilitySpin_,
             transientAmplitudeSpin_, transientDurationSpin_ }) {
        connect(spin, &QDoubleSpinBox::editingFinished,
                this, &MainWindow::applyNonFrequencySourceConfiguration);
    }
    connect(tone1EnabledCheck_, &QCheckBox::toggled,
            this, &MainWindow::applyNonFrequencySourceConfiguration);
    connect(tone2EnabledCheck_, &QCheckBox::toggled,
            this, &MainWindow::applyNonFrequencySourceConfiguration);
    connect(sweepEnabledCheck_, &QCheckBox::toggled,
            this, &MainWindow::applyNonFrequencySourceConfiguration);
    connect(sweepDirectionCombo_, qOverload<int>(&QComboBox::currentIndexChanged),
            this, &MainWindow::applyNonFrequencySourceConfiguration);
    connect(unthrottledCheck_, &QCheckBox::toggled, this, [this](const bool enabled) {
        if (simulationControl_) {
            sourceFrameRateSpin_->setEnabled(!enabled);
        }
        applyNonFrequencySourceConfiguration();
    });
    configureFormWrapPolicy(compactLayout_);
}

void MainWindow::updateSourceUiState()
{
    const bool isSim = (simulationControl_ != nullptr);
    if (isSim) {
        ensureSimulationTabCreated();
    } else if (simulationTabIndex_ >= 0 && mainTabWidget_) {
        mainTabWidget_->setTabVisible(simulationTabIndex_, false);
    }
    if (saveScenarioAction_) {
        saveScenarioAction_->setVisible(isSim);
    }
    if (saveScenarioButton_) {
        saveScenarioButton_->setVisible(isSim);
    }

    if (fftSizeCombo_) {
        if (isSim) {
            fftSizeCombo_->setEnabled(true);
        } else {
            fftSizeCombo_->setCurrentText(QStringLiteral("1024"));
            fftSizeCombo_->setEnabled(false);
        }
    }
    if (sourceFrameRateSpin_) {
        sourceFrameRateSpin_->setEnabled(isSim && (!unthrottledCheck_ || !unthrottledCheck_->isChecked()));
    }
    if (noiseFloorSpin_) {
        noiseFloorSpin_->setEnabled(isSim);
    }
    updateHardwareUiState();
}

bool MainWindow::usesFixedFrameGeometry() const
{
    return dynamic_cast<DmaSpectrumSource*>(source_.get()) != nullptr
        || dynamic_cast<ReplaySpectrumSource*>(source_.get()) != nullptr;
}

bool MainWindow::isReplaySource() const
{
    return dynamic_cast<ReplaySpectrumSource*>(source_.get()) != nullptr;
}

void MainWindow::updateHardwareUiState()
{
    const bool isDma = dynamic_cast<DmaSpectrumSource*>(source_.get()) != nullptr;
    const bool isReplay = isReplaySource();
    const bool fixedGeometry = isDma || isReplay;
    if (hardwareGroup_) {
        hardwareGroup_->setVisible(isDma);
    }

    if (dmaModeCombo_) {
        dmaModeCombo_->setEnabled(isDma);
    }
    for (QSpinBox* spin : { cicRateSpin_, cicTruncSpin_, hbLevelSpin_,
                            maxHoldFramesSpin_ }) {
        if (spin) {
            spin->setEnabled(isDma);
        }
    }
    if (cicTruncSpin_) {
        cicTruncSpin_->setEnabled(
            isDma && (!cicRateSpin_ || cicRateSpin_->value() != 1));
    }
    const bool ddsSelected = dmaModeCombo_
        && dmaModeCombo_->currentData().toInt() == 1;
    const int hardwareMode = dmaModeCombo_
        ? dmaModeCombo_->currentData().toInt()
        : 1;
    if (centerFrequencySpin_) {
        if (isDma && hardwareMode >= 2 && lastDmaMode_ < 2
            && centerFrequencySpin_->frequencyHz() <= 0.0) {
            const QSignalBlocker blocker(centerFrequencySpin_);
            centerFrequencySpin_->setFrequencyHz(kRfadcNcoCenterHz);
        }
        centerFrequencySpin_->setEnabled(!isReplay);
    }
    lastDmaMode_ = isDma ? hardwareMode : 1;

    if (ddsFrequencySpin_) {
        ddsFrequencySpin_->setEnabled(isDma && ddsSelected);
    }

    const double hardwareSpanHz = (cicRateSpin_ && hbLevelSpin_)
        ? plDecimatedSampleRateHz(
              static_cast<std::uint16_t>(cicRateSpin_->value()),
              static_cast<std::uint8_t>(hbLevelSpin_->value()))
        : 9765625.0;

    if (spanSpin_) {
        if (isDma) {
            if (!lastUiWasDma_) {
                spanBeforeDmaHz_ = spanSpin_->frequencyHz();
            }
            {
                const QSignalBlocker blocker(spanSpin_);
                spanSpin_->setFrequencyRangeHz(
                    std::min(1.0, hardwareSpanHz),
                    std::max(10.0e9, hardwareSpanHz));
                spanSpin_->setFrequencyHz(hardwareSpanHz);
            }
            spanSpin_->setEnabled(false);
            fullRangeSpanHz_ = hardwareSpanHz;
        } else if (isReplay) {
            // The dump carries its own centre/span; the axis follows the frame
            // header, so the spin box is informational and stays locked.
            spanSpin_->setEnabled(false);
        } else {
            if (lastUiWasDma_) {
                const QSignalBlocker blocker(spanSpin_);
                spanSpin_->setFrequencyRangeHz(1.0e3, 10.0e9);
                spanSpin_->setFrequencyHz(spanBeforeDmaHz_);
            }
            spanSpin_->setEnabled(true);
            fullRangeSpanHz_ = spanBeforeDmaHz_;
        }
    }
    if (startFrequencySpin_) {
        startFrequencySpin_->setEnabled(!fixedGeometry);
    }
    if (stopFrequencySpin_) {
        stopFrequencySpin_->setEnabled(!fixedGeometry);
    }
    if (quickSpanWidget_) {
        quickSpanWidget_->setEnabled(!fixedGeometry);
    }

    // DMA log frames already carry the PL trace. The PS trace processor is
    // intentionally bypassed for them, so these controls must not pretend to
    // change DMA data.
    if (traceModeCombo_) {
        traceModeCombo_->setEnabled(!fixedGeometry);
    }
    if (resetTraceButton_) {
        resetTraceButton_->setEnabled(!fixedGeometry);
    }
    if (averageCountSpin_) {
        const bool averageSelected = traceModeCombo_
            && traceModeCombo_->currentData().toInt()
                == static_cast<int>(TraceMode::Average);
        averageCountSpin_->setEnabled(!fixedGeometry && averageSelected);
    }

    if (isDma || lastUiWasDma_ != isDma) {
        synchronizeStartStopFromCenterSpan();
    }
    lastUiWasDma_ = isDma;

    if (hardwareSampleRateLabel_ && cicRateSpin_ && hbLevelSpin_) {
        const double sampleRate = hardwareSpanHz;
        QString rateText = QString::number(sampleRate / 1.0e6, 'f', 6);
        while (rateText.endsWith(QLatin1Char('0'))) {
            rateText.chop(1);
        }
        if (rateText.endsWith(QLatin1Char('.'))) {
            rateText.chop(1);
        }
        hardwareSampleRateLabel_->setText(
            tr("%1 MHz（1024 点复数 FFT Span）").arg(rateText));
    }
}

void MainWindow::handleSourceKindChanged(int index)
{
    if (index < 0 || !sourceKindCombo_) {
        return;
    }
    const auto newKind = static_cast<SpectrumSourceKind>(sourceKindCombo_->itemData(index).toInt());
    SpectrumSourceKind currentKind = SpectrumSourceKind::Simulated;
    if (dynamic_cast<DmaSpectrumSource*>(source_.get()) != nullptr) {
        currentKind = SpectrumSourceKind::Dma;
    } else if (dynamic_cast<ReplaySpectrumSource*>(source_.get()) != nullptr) {
        currentKind = SpectrumSourceKind::Replay;
    }
    if (newKind == currentKind) {
        return;
    }

    if (newKind == SpectrumSourceKind::Replay) {
        const QString chosen = QFileDialog::getOpenFileName(
            this,
            tr("选择要回放的 DMA dump"),
            replayPath_.isEmpty() ? QString() : replayPath_,
            tr("DMA dump (*.bin *.dat);;所有文件 (*)"));
        if (chosen.isEmpty()) {
            const QSignalBlocker blocker(sourceKindCombo_);
            sourceKindCombo_->setCurrentIndex(
                sourceKindCombo_->findData(static_cast<int>(currentKind)));
            return;
        }
        replayPath_ = chosen;
    }

    const bool wasRunning = (source_->state() == SourceState::Running || source_->state() == SourceState::Starting);

    auto creationResult = createSpectrumSource(newKind, replayPath_);
    if (!creationResult.source) {
        QMessageBox::warning(this, tr("切换数据源失败"), creationResult.errorMessage);
        const QSignalBlocker blocker(sourceKindCombo_);
        sourceKindCombo_->setCurrentIndex(sourceKindCombo_->findData(static_cast<int>(currentKind)));
        return;
    }

    source_->stop();
    disconnect(source_.get(), nullptr, this, nullptr);

    source_ = std::move(creationResult.source);
    simulationControl_ = dynamic_cast<ISimulationConfigurable*>(source_.get());
    replayGeometrySynced_ = false;

    connect(source_.get(), &ISpectrumSource::stateChanged,
            this, &MainWindow::handleSourceState);
    connect(source_.get(), &ISpectrumSource::errorOccurred, this, [this](const QString& message) {
        lastSourceError_ = message;
        lastSourceErrorTime_ = QDateTime::currentDateTime().toString(
            QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        lastErrorLabel_->setText(tr("%1：%2").arg(lastSourceErrorTime_, lastSourceError_));
        QMessageBox::critical(this, tr("数据源错误"), message);
    });

    source_->setFrameSink([this](const SpectrumFramePtr& frame) {
        return pipeline_.submit(frame);
    });

    updateSourceUiState();
    configureSourceFromUi();

    if (wasRunning) {
        startAcquisition();
    } else {
        updateButtonStates(source_->state());
    }
}

SimulationConfig MainWindow::configurationFromUi() const
{
    SimulationConfig config = simulationControl_
        ? simulationControl_->configuration()
        : SimulationConfig {};
    config.centerFrequencyHz = centerFrequencySpin_->frequencyHz();
    config.spanHz = spanSpin_->frequencyHz();
    config.binCount = static_cast<std::size_t>(fftSizeCombo_->currentData().toUInt());
    config.frameRate = sourceFrameRateSpin_->value();
    config.unthrottled = unthrottledCheck_ && unthrottledCheck_->isChecked();
    config.noiseFloorDbfs = static_cast<float>(noiseFloorSpin_->value());
    if (simulationControl_) {
        config.noiseDeviationDb = static_cast<float>(noiseDeviationSpin_->value());
    }

    const double startHz = config.centerFrequencyHz - config.spanHz * 0.5;
    config.sweepStartHz = startHz + config.spanHz * 0.15;
    config.sweepStopHz = startHz + config.spanHz * 0.85;
    if (simulationControl_) {
        config.tones = {
            ToneConfig { tone1EnabledCheck_->isChecked(),
                         tone1FrequencySpin_->frequencyHz(),
                         static_cast<float>(tone1AmplitudeSpin_->value()),
                         tone1WidthSpin_->frequencyHz() },
            ToneConfig { tone2EnabledCheck_->isChecked(),
                         tone2FrequencySpin_->frequencyHz(),
                         static_cast<float>(tone2AmplitudeSpin_->value()),
                         tone2WidthSpin_->frequencyHz() }
        };
        config.sweepEnabled = sweepEnabledCheck_->isChecked();
        config.sweepStartHz = sweepStartFrequencySpin_->frequencyHz();
        config.sweepStopHz = sweepStopFrequencySpin_->frequencyHz();
        config.sweepDirection = static_cast<SweepDirection>(
            sweepDirectionCombo_->currentData().toInt());
        config.sweepPeriodSeconds = sweepPeriodSpin_->value();
        config.sweepAmplitudeDbfs = static_cast<float>(sweepAmplitudeSpin_->value());
        config.transientProbability = static_cast<float>(
            transientProbabilitySpin_->value() / 100.0);
        config.transientAmplitudeDbfs = static_cast<float>(transientAmplitudeSpin_->value());
        config.transientDurationSeconds = transientDurationSpin_->value();
    }
    return config;
}

double MainWindow::displayLatencyP95() const
{
    if (displayLatencyCount_ == 0U) {
        return 0.0;
    }
    auto sorted = displayLatenciesMs_;
    std::sort(sorted.begin(), sorted.begin()
        + static_cast<std::ptrdiff_t>(displayLatencyCount_));
    const std::size_t rank = static_cast<std::size_t>(
        std::ceil(static_cast<double>(displayLatencyCount_) * 0.95)) - 1U;
    return sorted[std::min(rank, displayLatencyCount_ - 1U)];
}

QString MainWindow::formatRate(const double value, const QString& suffix)
{
    const double absolute = std::abs(value);
    if (absolute >= 1.0e9) {
        return QStringLiteral("%1 G%2").arg(value / 1.0e9, 0, 'f', 2).arg(suffix);
    }
    if (absolute >= 1.0e6) {
        return QStringLiteral("%1 M%2").arg(value / 1.0e6, 0, 'f', 2).arg(suffix);
    }
    if (absolute >= 1.0e3) {
        return QStringLiteral("%1 k%2").arg(value / 1.0e3, 0, 'f', 2).arg(suffix);
    }
    return QStringLiteral("%1 %2").arg(value, 0, 'f', 1).arg(suffix);
}

} // namespace rtsa
