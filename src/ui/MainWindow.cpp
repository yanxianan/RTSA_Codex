#include "ui/MainWindow.h"

#include "core/AmplitudeUnits.h"
#include "core/FrequencyMapper.h"
#include "core/NcoFrequency.h"
#include "core/PlRegisterMap.h"
#include "core/RealtimeMetrics.h"
#include "core/SpectrumFrameCodec.h"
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
#include "ui/CalibrationDialog.h"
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
#include <QPoint>
#include <QStandardPaths>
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
#include <QStyle>
#include <QTabWidget>
#include <QTableWidget>
#include <QTextBrowser>
#include <QTextDocument>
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

QString formatDuration(const double seconds)
{
    if (!std::isfinite(seconds) || seconds <= 0.0) {
        return QStringLiteral("--");
    }
    if (seconds < 1.0e-6) {
        return QStringLiteral("%1 ns").arg(seconds * 1.0e9, 0, 'f', 1);
    }
    if (seconds < 1.0e-3) {
        return QStringLiteral("%1 µs").arg(seconds * 1.0e6, 0, 'f', 2);
    }
    if (seconds < 1.0) {
        return QStringLiteral("%1 ms").arg(seconds * 1.0e3, 0, 'f', 2);
    }
    return QStringLiteral("%1 s").arg(seconds, 0, 'f', 3);
}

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

QString formatMarkerFrequency(const double frequencyHz)
{
    if (!std::isfinite(frequencyHz)) {
        return QStringLiteral("--");
    }

    constexpr int significantDigits = 6;
    const double absolute = std::abs(frequencyHz);
    double scaled = frequencyHz;
    const char* unit = "Hz";
    if (absolute >= 1.0e9) {
        scaled /= 1.0e9;
        unit = "GHz";
    } else if (absolute >= 1.0e6) {
        scaled /= 1.0e6;
        unit = "MHz";
    } else if (absolute >= 1.0e3) {
        scaled /= 1.0e3;
        unit = "kHz";
    }

    const double scaledAbsolute = std::abs(scaled);
    const int integerDigits = scaledAbsolute >= 1.0
        ? static_cast<int>(std::floor(std::log10(scaledAbsolute))) + 1
        : 1;
    const int decimals = std::max(0, significantDigits - integerDigits);
    return QStringLiteral("%1 %2")
        .arg(scaled, 0, 'f', decimals)
        .arg(QString::fromLatin1(unit));
}

QString helpKey(const QString& text)
{
    return QStringLiteral(
        "<span style=\"color:#22d3ee; background-color:#0b2533; "
        "border:1px solid #155e75; padding:0px 4px; "
        "font-family:Consolas,monospace;\">%1</span>")
        .arg(text.toHtmlEscaped());
}

QString helpSection(const int number, const QString& title, const QString& body)
{
    return QStringLiteral(
        "<tr>"
        "<td width=\"30\" valign=\"top\" style=\"padding:0px 8px 18px 0px; "
        "color:#22d3ee; font-size:14px; font-weight:bold;\">%1.</td>"
        "<td valign=\"top\" style=\"padding:0px 0px 18px 0px;\">"
        "<div style=\"color:#f1f5f9; font-size:14px; font-weight:bold; "
        "margin-bottom:4px;\">%2</div>"
        "<div style=\"color:#aebdca; font-size:13px;\">%3</div>"
        "</td></tr>")
        .arg(number)
        .arg(title.toHtmlEscaped(), body);
}

QString helpGroup(const QString& title)
{
    return QStringLiteral(
        "<tr><td colspan=\"2\" style=\"padding:16px 0px 6px 0px; "
        "color:#94a3b8; font-size:11px; font-weight:bold;\">%1</td></tr>")
        .arg(title.toHtmlEscaped());
}

QString helpShortcut(const QString& keys, const QString& description)
{
    return QStringLiteral(
        "<tr>"
        "<td width=\"132\" style=\"padding:7px 12px 7px 0px;\">%1</td>"
        "<td style=\"padding:7px 0px; color:#cbd5e1; font-size:13px; "
        "border-bottom:1px solid #1f2937;\">%2</td>"
        "</tr>")
        .arg(helpKey(keys), description.toHtmlEscaped());
}

void showHelpDocument(QWidget* parent,
                      const QString& windowTitle,
                      const QString& heading,
                      const QString& subtitle,
                      const QString& html)
{
    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("helpDocumentDialog"));
    dialog.setWindowTitle(windowTitle);
    dialog.setModal(true);
    dialog.setSizeGripEnabled(true);
    dialog.setStyleSheet(QStringLiteral(
        "QDialog#helpDocumentDialog { background-color:#151a21; }"
        "QLabel#helpDialogHeading { color:#e6f7ff; font-size:18px; font-weight:600; }"
        "QLabel#helpDialogSubtitle { color:#78909c; font-size:11px; }"
        "QTextBrowser#helpDocumentBrowser {"
        "  background-color:#0b1118; color:#cbd5e1;"
        "  border:1px solid #2d3748; border-radius:6px;"
        "  padding:4px; selection-background-color:#155e75;"
        "}"
        "QPushButton {"
        "  background-color:#1b2430; color:#dbe6ef;"
        "  border:1px solid #3b4a5a; border-radius:3px;"
        "  padding:6px 18px; font-weight:bold;"
        "}"
        "QPushButton:hover { background-color:#22303e; border-color:#22d3ee; }"
        "QPushButton:pressed { background-color:#111827; }"));

    QScreen* screen = parent ? parent->screen() : QGuiApplication::primaryScreen();
    const QRect available = screen ? screen->availableGeometry() : QRect(0, 0, 1280, 800);
    const int width = std::min(760, std::max(520, available.width() - 80));
    const int height = std::min(680, std::max(420, available.height() - 80));
    dialog.resize(width, height);
    dialog.setMinimumSize(std::min(560, width), std::min(440, height));

    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(18, 16, 18, 14);
    layout->setSpacing(12);

    auto* header = new QHBoxLayout;
    header->setSpacing(12);
    auto* iconLabel = new QLabel(&dialog);
    iconLabel->setFixedSize(42, 42);
    iconLabel->setScaledContents(true);
    QIcon icon = parent ? parent->windowIcon() : QIcon();
    if (icon.isNull()) {
        icon = QIcon(QStringLiteral(":/icons/app.png"));
    }
    if (icon.isNull()) {
        icon = dialog.style()->standardIcon(QStyle::SP_MessageBoxInformation);
    }
    iconLabel->setPixmap(icon.pixmap(42, 42));

    auto* titleColumn = new QVBoxLayout;
    titleColumn->setSpacing(2);
    auto* headingLabel = new QLabel(heading, &dialog);
    headingLabel->setObjectName(QStringLiteral("helpDialogHeading"));
    auto* subtitleLabel = new QLabel(subtitle, &dialog);
    subtitleLabel->setObjectName(QStringLiteral("helpDialogSubtitle"));
    titleColumn->addWidget(headingLabel);
    titleColumn->addWidget(subtitleLabel);
    header->addWidget(iconLabel, 0, Qt::AlignTop);
    header->addLayout(titleColumn, 1);
    layout->addLayout(header);

    auto* divider = new QFrame(&dialog);
    divider->setFrameShape(QFrame::HLine);
    divider->setStyleSheet(QStringLiteral("color:#263238; background:#263238; max-height:1px;"));
    layout->addWidget(divider);

    auto* browser = new QTextBrowser(&dialog);
    browser->setObjectName(QStringLiteral("helpDocumentBrowser"));
    browser->setOpenExternalLinks(false);
    browser->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    browser->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    browser->document()->setDocumentMargin(16);
    browser->setHtml(html);
    layout->addWidget(browser, 1);

    auto* footer = new QHBoxLayout;
    auto* hint = new QLabel(QObject::tr("按 Esc 关闭"), &dialog);
    hint->setStyleSheet(QStringLiteral("color:#64748b; font-size:11px;"));
    auto* closeButton = new QPushButton(QObject::tr("关闭"), &dialog);
    closeButton->setObjectName(QStringLiteral("helpDocumentCloseButton"));
    closeButton->setDefault(true);
    closeButton->setMinimumWidth(88);
    QObject::connect(closeButton, &QPushButton::clicked, &dialog, &QDialog::accept);
    footer->addWidget(hint);
    footer->addStretch(1);
    footer->addWidget(closeButton);
    layout->addLayout(footer);

    dialog.exec();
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
    const bool firstReplayFrame = isReplaySource() && !replayGeometrySynced_;
    if (firstReplayFrame) {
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
    if (firstReplayFrame) {
        updateRbwLabel();
    }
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

    updateRealtimeLabels();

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
        if (overlapModeCombo_) {
            cfg.overlapMode = static_cast<std::uint8_t>(
                std::clamp(overlapModeCombo_->currentData().toInt(), 0, 3));
        }
        if (ddsFrequencySpin_) {
            cfg.ddsFrequencyHz = ddsFrequencySpin_->frequencyHz();
        }

        // The hardware FFT supports runtime 1024 / 4096 points (register 0x250).
        // Its complex FFT span is the post-decimation sample rate:
        //   312.5 MSPS / (CIC_RATE x 2^HB_LEVEL)
        const int selectedBins = fftSizeCombo_
            ? fftSizeCombo_->currentData().toInt()
            : dmaFftSize_;
        cfg.binCount = (selectedBins == 4096) ? 4096U : 1024U;
        dmaFftSize_ = static_cast<int>(cfg.binCount);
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
        // Auto-compensate digital gain differences across every Span/CIC profile
        // (including CIC=1 bypass +6.02 dB and CIC=8192/trunc=80 residual +6.02 dB)
        // so switching Span or RBW causes 0.00 dB relative amplitude drift.
        cfg.calibrationOffsetQ16_16 = compensatedCalibrationOffsetQ16_16(
            cfg.cicRate, cfg.cicTrunc, kPlDefaultCalibrationOffsetQ16_16);
        cfg.frameBytes = static_cast<std::uint32_t>(spectrumFrameBytesForVersion(
            static_cast<std::uint32_t>(cfg.binCount),
            static_cast<std::uint8_t>(SpectrumDataFormat::Int16LogDb001),
            kSpectrumFrameVersionV2));
        ++cfg.configEpoch;
        dmaSource->setConfiguration(cfg);
    }
    updateRbwLabel();
    updateRealtimeLabels();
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
    if (!plot_ || !markerLabel_ || !activeMarkerDeltaLabel_ || !markerTable_
        || !deltaTable_) {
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
        const QString targetText = tr("● M%1  %2\n幅度 %3 %4%5")
            .arg(active + 1U)
            .arg(formatMarkerFrequency(activeMeasure.frequencyHz))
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
        markerLabel_->setToolTip(
            tr("频率：%1 Hz\n幅度：%2 %3%4")
                .arg(activeMeasure.frequencyHz, 0, 'f', 0)
                .arg(activeMeasure.amplitude, 0, 'f', 2)
                .arg(unit)
                .arg(frame && frame->metadata.calibrated
                         ? QString()
                         : tr("（未校准）")));
    } else {
        const QString targetText = tr("○ M%1 未启用\n点击上方启用或搜索峰值").arg(active + 1U);
        if (markerLabel_->text() != targetText) {
            markerLabel_->setText(targetText);
        }
        const QString targetStyle = QStringLiteral("color: #78909C; font-weight: normal;");
        if (markerLabel_->styleSheet() != targetStyle) {
            markerLabel_->setStyleSheet(targetStyle);
        }
        markerLabel_->setToolTip(QString());
    }

    // 3. 自动计算活动标记的 Delta 差分值
    // 差分读数固定为三行，避免宽度变化时 Qt 在 “ΔA” 数值中间自动换行。
    QString deltaTargetText;
    if (active == 0U) {
        bool hasOther = false;
        for (std::size_t i = 1; i < kSpectrumMarkerCount; ++i) {
            if (plot_->isMarkerEnabled(i)) {
                const auto d = plot_->deltaMarkerMeasurement(i, 0U);
                if (d.valid) {
                    const QString signA = d.amplitudeDelta >= 0 ? QStringLiteral("+") : QString();
                    deltaTargetText = tr("M1 [基准]  (M%1-M1)\nΔF %2\nΔA %3%4 dB")
                        .arg(i + 1U)
                        .arg(formatMarkerFrequency(d.frequencyDeltaHz))
                        .arg(signA)
                        .arg(d.amplitudeDelta, 0, 'f', 2);
                    hasOther = true;
                    break;
                }
            }
        }
        if (!hasOther) {
            deltaTargetText = tr("M1 [基准参考]\nΔF --\nΔA --");
        }
    } else {
        const auto d = plot_->deltaMarkerMeasurement(active, 0U);
        if (d.valid) {
            const QString signA = d.amplitudeDelta >= 0 ? QStringLiteral("+") : QString();
            deltaTargetText = tr("Δ(M%1 - M1)\nΔF %2\nΔA %3%4 dB")
                .arg(active + 1U)
                .arg(formatMarkerFrequency(d.frequencyDeltaHz))
                .arg(signA)
                .arg(d.amplitudeDelta, 0, 'f', 2);
        } else if (isActEnabled && !plot_->isMarkerEnabled(0U)) {
            deltaTargetText = tr("Δ(M%1 - M1)\nΔF --\nΔA 需启用 M1").arg(active + 1U);
        } else {
            deltaTargetText = tr("Δ(M%1 - M1)\nΔF --\nΔA --").arg(active + 1U);
        }
    }
    if (activeMarkerDeltaLabel_->text() != deltaTargetText) {
        activeMarkerDeltaLabel_->setText(deltaTargetText);
    }
    const auto activeDelta = active == 0U
        ? DeltaMarkerMeasurement {}
        : plot_->deltaMarkerMeasurement(active, 0U);
    activeMarkerDeltaLabel_->setToolTip(
        activeDelta.valid
            ? tr("ΔF：%1 Hz\nΔA：%2 dB")
                  .arg(activeDelta.frequencyDeltaHz, 0, 'f', 0)
                  .arg(activeDelta.amplitudeDelta, 0, 'f', 2)
            : QString());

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

        const bool isRowActive = (i == active);

        if (m.valid) {
            updateItemText(itemF, formatMarkerFrequency(m.frequencyHz));
            updateItemText(itemA, QStringLiteral("%1 %2").arg(m.amplitude, 0, 'f', 2).arg(unit));
            updateItemText(itemM, QStringLiteral("● M%1").arg(i + 1U));
            itemF->setToolTip(
                tr("%1 Hz").arg(m.frequencyHz, 0, 'f', 0));
        } else {
            updateItemText(itemF, QStringLiteral("--"));
            updateItemText(itemA, QStringLiteral("--"));
            updateItemText(itemM, QStringLiteral("○ M%1").arg(i + 1U));
            itemF->setToolTip(QString());
        }

        const QColor rowBg = isRowActive ? QColor(0, 229, 255, 36) : QColor(0, 0, 0, 0);
        for (int col = 0; col < 3; ++col) {
            updateItemBg(markerTable_->item(static_cast<int>(i), col), rowBg);
        }
    }

    // 5. 更新全标记差分表 (Delta Table M2~M4 vs M1)
    const bool m1Enabled = plot_->isMarkerEnabled(0U);
    for (int row = 0; row < 3; ++row) {
        const std::size_t markerIdx = static_cast<std::size_t>(row + 1);
        const bool mEnabled = plot_->isMarkerEnabled(markerIdx);
        const bool isCardActive = (markerIdx == active);

        auto* itemM = deltaTable_->item(row, 0);
        auto* itemF = deltaTable_->item(row, 1);
        auto* itemA = deltaTable_->item(row, 2);
        QString freqText = QStringLiteral("--");
        QString ampText = QStringLiteral("--");
        QString tooltip;

        if (!mEnabled) {
            freqText = tr("未启用");
            tooltip = tr("启用 M%1 后自动测量相对 M1 的差分").arg(markerIdx + 1U);
        } else if (!m1Enabled) {
            freqText = tr("缺失 M1");
            tooltip = tr("需启用 M1 作为参考基准");
        } else {
            const auto d = plot_->deltaMarkerMeasurement(markerIdx, 0U);
            if (d.valid) {
                const QString signA = d.amplitudeDelta >= 0 ? QStringLiteral("+") : QString();
                freqText = formatMarkerFrequency(d.frequencyDeltaHz);
                ampText = QStringLiteral("%1%2 dB").arg(signA).arg(d.amplitudeDelta, 0, 'f', 2);
                tooltip = tr("ΔF：%1 Hz\nΔA：%2 dB")
                              .arg(d.frequencyDeltaHz, 0, 'f', 0)
                              .arg(d.amplitudeDelta, 0, 'f', 2);
            }
        }

        itemM->setText(QStringLiteral("%1 M%2")
                           .arg(mEnabled ? QStringLiteral("●") : QStringLiteral("○"))
                           .arg(markerIdx + 1U));
        itemM->setForeground(markerColors[markerIdx]);
        itemF->setText(freqText);
        itemA->setText(ampText);
        itemF->setToolTip(tooltip);
        itemA->setToolTip(tooltip);
        itemM->setToolTip(isCardActive ? tr("当前活动标记") : tr("点击切换为活动标记"));

        const QColor rowBg = isCardActive ? QColor(0, 229, 255, 36) : QColor(0, 0, 0, 0);
        for (int col = 0; col < 3; ++col) {
            if (auto* item = deltaTable_->item(row, col)) {
                item->setBackground(rowBg);
            }
        }
    }
}

void MainWindow::syncMenuStates()
{
    const auto syncGroup = [](QActionGroup* group, const QVariant& currentData) {
        if (!group) {
            return;
        }
        const QSignalBlocker blocker(group);
        for (QAction* action : group->actions()) {
            action->setChecked(action->data() == currentData);
        }
    };

    if (displayViewModeCombo_) {
        syncGroup(viewModeActionGroup_, displayViewModeCombo_->currentData());
    }
    if (waterfallColormapCombo_) {
        syncGroup(colormapActionGroup_, waterfallColormapCombo_->currentData());
    }
    if (sourceKindCombo_) {
        syncGroup(sourceKindActionGroup_, sourceKindCombo_->currentData());
    }
    if (traceModeCombo_) {
        syncGroup(traceModeActionGroup_, traceModeCombo_->currentData());
    }
    if (activeMarkerCombo_) {
        syncGroup(activeMarkerActionGroup_, activeMarkerCombo_->currentData());
    }
    if (spanPlanCombo_) {
        syncGroup(spanPlanActionGroup_, spanPlanCombo_->currentData());
    }
    if (gridAction_) {
        const QSignalBlocker blocker(gridAction_);
        gridAction_->setChecked(plotGridVisible_);
    }

    const SourceState state = source_ ? source_->state() : SourceState::Stopped;
    const bool running = state == SourceState::Running
        || state == SourceState::Starting;
    if (acquisitionToggleAction_) {
        acquisitionToggleAction_->setText(
            running ? tr("停止采集") : tr("开始 / 连续采集"));
    }
    if (pauseResumeAction_) {
        const bool paused = state == SourceState::Paused;
        pauseResumeAction_->setEnabled(paused || state == SourceState::Running);
        pauseResumeAction_->setText(paused ? tr("继续采集") : tr("暂停采集"));
    }
    if (singleAcquisitionAction_) {
        singleAcquisitionAction_->setEnabled(!running);
    }

    const bool isDma = dynamic_cast<DmaSpectrumSource*>(source_.get()) != nullptr;
    const bool fixedGeometry = usesFixedFrameGeometry();
    if (quickSpanMenuAction_) {
        quickSpanMenuAction_->setEnabled(!fixedGeometry);
    }
    if (spanPlanMenuAction_) {
        spanPlanMenuAction_->setEnabled(isDma);
    }
    if (traceModeMenuAction_) {
        traceModeMenuAction_->setEnabled(!fixedGeometry);
    }
    if (clearTraceAction_) {
        clearTraceAction_->setEnabled(!fixedGeometry);
    }
    if (clearWaterfallAction_) {
        clearWaterfallAction_->setEnabled(waterfallPlot_ != nullptr);
    }
    if (hardwareDialogAction_) {
        hardwareDialogAction_->setEnabled(isDma);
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
    QString html = QStringLiteral(
        "<html><body style=\"color:#cbd5e1;\">"
        "<p style=\"color:#78909c; font-size:12px; margin:0px 0px 6px 0px;\">%1</p>"
        "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\">")
        .arg(tr("常用键盘快捷键与画布交互方式"));
    html += helpGroup(tr("采集与运行"));
    html += helpShortcut(QStringLiteral("Space"), tr("开始 / 停止连续采集"));
    html += helpShortcut(QStringLiteral("F7"), tr("执行单次采集"));
    html += helpShortcut(QStringLiteral("F8"), tr("暂停 / 继续采集"));
    html += helpGroup(tr("频率、幅度与显示"));
    html += helpShortcut(QStringLiteral("F5"), tr("Auto Set（自动设置）"));
    html += helpShortcut(QStringLiteral("Ctrl+R"), tr("自动适配幅度范围"));
    html += helpShortcut(QStringLiteral("Ctrl+0"), tr("重置频率范围"));
    html += helpShortcut(QStringLiteral("Ctrl+G"), tr("显示 / 隐藏网格"));
    html += helpShortcut(QStringLiteral("F11"), tr("进入 / 退出全屏"));
    html += helpShortcut(QStringLiteral("Esc"), tr("退出全屏"));
    html += helpGroup(tr("标记与测量"));
    html += helpShortcut(QStringLiteral("M"), tr("搜索活动标记最高峰"));
    html += helpShortcut(QStringLiteral("Ctrl+←"), tr("移动到上一个峰值"));
    html += helpShortcut(QStringLiteral("Ctrl+→"), tr("移动到下一个峰值"));
    html += helpGroup(tr("文件"));
    html += helpShortcut(QStringLiteral("Ctrl+E"), tr("导出当前频谱 CSV"));
    html += helpShortcut(QStringLiteral("Ctrl+S"), tr("保存频谱截图"));
    html += helpShortcut(QStringLiteral("Alt+F4"), tr("退出软件"));
    html += helpGroup(tr("鼠标与手势"));
    html += helpShortcut(tr("滚轮"), tr("以鼠标所在频点为中心缩放 Span"));
    html += helpShortcut(tr("左键拖拽"), tr("平移中心频率"));
    html += helpShortcut(tr("左键框选"), tr("框选频段与幅度范围进行局部放大"));
    html += helpShortcut(tr("双击画布"), tr("重置频率范围与幅度刻度"));
    html += QStringLiteral("</table></body></html>");

    showHelpDocument(
        this,
        tr("快捷键说明"),
        tr("快捷键与交互"),
        tr("SpectrumPro · 键盘快捷键与画布操作"),
        html);
}

void MainWindow::showUserGuideDialog()
{
    QString html = QStringLiteral(
        "<html><body style=\"color:#cbd5e1;\">"
        "<p style=\"color:#78909c; font-size:12px; margin:0px 0px 6px 0px;\">%1</p>"
        "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\">")
        .arg(tr("从数据源设置到标记测量的常用操作流程"));
    html += helpSection(
        1,
        tr("数据源与频率设置"),
        tr("在“频率与幅度”页选择模拟源、DMA 或回放，设置中心频率、Span、"
           "FFT 点数和帧率。%1 切换连续采集，%2 执行单次采集。")
            .arg(helpKey(QStringLiteral("Space")),
                 helpKey(QStringLiteral("F7"))));
    html += helpSection(
        2,
        tr("幅度与坐标刻度"),
        tr("设置参考电平和底部电平；按 %1 自动适配当前频谱动态范围。"
           "DMA 和回放模式下部分坐标参数由帧数据决定。")
            .arg(helpKey(QStringLiteral("Ctrl+R"))));
    html += helpSection(
        3,
        tr("采集状态控制"),
        tr("按 %1 开始或停止连续采集，按 %2 暂停或继续。"
           "状态栏会同步显示运行、暂停、停止和异常状态。")
            .arg(helpKey(QStringLiteral("Space")),
                 helpKey(QStringLiteral("F8"))));
    html += helpSection(
        4,
        tr("显示与瀑布图"),
        tr("在“显示”菜单切换频谱/瀑布视图、绘图区主题、曲线颜色与线宽、"
           "网格和瀑布色表。%1 进入或退出全屏。")
            .arg(helpKey(QStringLiteral("F11"))));
    html += helpSection(
        5,
        tr("标记与差分测量"),
        tr("“标记”页支持 M1～M4、Delta 差分和 Marker→中心频率。"
           "按 %1 搜索最高峰，使用 %2 在相邻峰值之间移动。")
            .arg(helpKey(QStringLiteral("M")),
                 helpKey(QStringLiteral("Ctrl+← / Ctrl+→"))));
    html += helpSection(
        6,
        tr("自动设置与范围恢复"),
        tr("按 %1 执行 Auto Set，自动定位信号并设置中心频率和分析带宽；"
           "按 %2 恢复完整频率范围。")
            .arg(helpKey(QStringLiteral("F5")),
                 helpKey(QStringLiteral("Ctrl+0"))));
    html += helpSection(
        7,
        tr("导出与保存"),
        tr("按 %1 导出频谱 CSV，按 %2 保存频谱截图；"
           "模拟源下可从“文件”菜单保存当前场景。")
            .arg(helpKey(QStringLiteral("Ctrl+E")),
                 helpKey(QStringLiteral("Ctrl+S"))));
    html += QStringLiteral("</table></body></html>");

    showHelpDocument(
        this,
        tr("RTSA 实时频谱分析仪操作指南"),
        tr("快速操作指南"),
        tr("SpectrumPro · 大带宽实时频谱分析仪"),
        html);
}

void MainWindow::showAboutDialog()
{
    const QString html = QStringLiteral(
        "<html><body style=\"color:#cbd5e1;\">"
        "<p style=\"color:#78909c; font-size:12px; margin:0px 0px 16px 0px;\">%1</p>"
        "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\">"
        "<tr><td width=\"118\" style=\"padding:7px 12px 7px 0px; color:#94a3b8;\">%2</td>"
        "<td style=\"padding:7px 0px; border-bottom:1px solid #1f2937;\">%3</td></tr>"
        "<tr><td style=\"padding:7px 12px 7px 0px; color:#94a3b8;\">%4</td>"
        "<td style=\"padding:7px 0px; border-bottom:1px solid #1f2937;\">%5</td></tr>"
        "<tr><td style=\"padding:7px 12px 7px 0px; color:#94a3b8;\">%6</td>"
        "<td style=\"padding:7px 0px; border-bottom:1px solid #1f2937;\">%7</td></tr>"
        "<tr><td style=\"padding:7px 12px 7px 0px; color:#94a3b8;\">%8</td>"
        "<td style=\"padding:7px 0px; border-bottom:1px solid #1f2937;\">%9</td></tr>"
        "</table>"
        "<p style=\"color:#64748b; font-size:11px; margin-top:20px;\">%10</p>"
        "</body></html>")
        .arg(tr("面向 RFSoC 平台的高性能实时频谱分析与瀑布图显示软件。"),
             tr("版本"),
             tr("v2.0 Industrial Edition"),
             tr("渲染引擎"),
             tr("Qt 6 / 高性能 CPU Raster 零拷贝双缓冲"),
             tr("时频架构"),
             tr("无锁环形队列 (Lock-Free SPSC) + 连续瀑布图谱"),
             tr("工业标准"),
             tr("对标 Keysight / Rohde & Schwarz / Tektronix 射频仪器规范"),
             tr("Copyright © 2026 SpectrumPro Team. All rights reserved."));

    showHelpDocument(
        this,
        tr("关于 SpectrumPro 实时频谱分析系统"),
        tr("SpectrumPro"),
        tr("大带宽实时频谱分析仪 · v2.0 Industrial Edition"),
        html);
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

    // 1. 文件
    auto* fileMenu = bar->addMenu(tr("文件 (&F)"));
    fileMenu->setObjectName(QStringLiteral("menuFile"));
    auto* exportAction = fileMenu->addAction(tr("导出频谱 CSV (&E)..."), this, &MainWindow::exportCsv);
    exportAction->setObjectName(QStringLiteral("actionExportCsv"));
    exportAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_E));
    auto* screenshotAction = fileMenu->addAction(tr("保存屏幕截图 (&S)..."), this, &MainWindow::saveScreenshot);
    screenshotAction->setObjectName(QStringLiteral("actionSaveScreenshot"));
    screenshotAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_S));
    saveScenarioAction_ = fileMenu->addAction(tr("保存模拟场景 (&C)..."), this, &MainWindow::saveSimulationScenario);
    saveScenarioAction_->setObjectName(QStringLiteral("actionSaveScenario"));
    saveScenarioAction_->setVisible(simulationControl_ != nullptr);
    fileMenu->addSeparator();
    auto* closeAction = fileMenu->addAction(tr("退出 (&X)"), this, &QWidget::close);
    closeAction->setObjectName(QStringLiteral("actionExit"));
    closeAction->setShortcut(QKeySequence(Qt::ALT | Qt::Key_F4));

    // 2. 采集：连续/单次、暂停与数据源切换
    auto* acquisitionMenu = bar->addMenu(tr("采集 (&A)"));
    acquisitionMenu->setObjectName(QStringLiteral("menuAcquisition"));
    acquisitionToggleAction_ = acquisitionMenu->addAction(
        tr("开始 / 停止采集"), this, &MainWindow::toggleAcquisition);
    acquisitionToggleAction_->setObjectName(QStringLiteral("actionAcquisitionToggle"));
    acquisitionToggleAction_->setShortcut(QKeySequence(Qt::Key_Space));
    acquisitionToggleAction_->setToolTip(tr("切换连续采集状态（Space）"));

    pauseResumeAction_ = acquisitionMenu->addAction(
        tr("暂停采集"), this, [this] {
            if (source_->state() == SourceState::Paused) {
                startAcquisition();
            } else if (source_->state() == SourceState::Running) {
                pauseAcquisition();
            }
        });
    pauseResumeAction_->setObjectName(QStringLiteral("actionAcquisitionPause"));
    pauseResumeAction_->setShortcut(QKeySequence(Qt::Key_F8));

    singleAcquisitionAction_ = acquisitionMenu->addAction(
        tr("单次采集"), this, &MainWindow::singleAcquisition);
    singleAcquisitionAction_->setObjectName(QStringLiteral("actionAcquisitionSingle"));
    singleAcquisitionAction_->setShortcut(QKeySequence(Qt::Key_F7));

    acquisitionMenu->addSeparator();
    auto* sourceMenu = acquisitionMenu->addMenu(tr("数据源 (&S)"));
    sourceMenu->setObjectName(QStringLiteral("menuSourceKind"));
    sourceKindActionGroup_ = new QActionGroup(this);
    if (sourceKindCombo_) {
        for (int index = 0; index < sourceKindCombo_->count(); ++index) {
            auto* action = sourceMenu->addAction(sourceKindCombo_->itemText(index));
            action->setObjectName(
                QStringLiteral("actionSourceKind%1")
                    .arg(sourceKindCombo_->itemData(index).toInt()));
            action->setCheckable(true);
            action->setData(sourceKindCombo_->itemData(index));
            sourceKindActionGroup_->addAction(action);
            connect(action, &QAction::triggered, this, [this, index] {
                if (sourceKindCombo_) {
                    sourceKindCombo_->setCurrentIndex(index);
                }
            });
        }
        connect(sourceKindCombo_, qOverload<int>(&QComboBox::currentIndexChanged),
                this, [this](int) { syncMenuStates(); });
    }

    // 3. 设置：自动设置、幅度适配、频率范围、分析与常用带宽
    auto* settingsMenu = bar->addMenu(tr("设置 (&S)"));
    settingsMenu->setObjectName(QStringLiteral("menuSettings"));
    auto* autoTuneAction = settingsMenu->addAction(
        tr("自动设置 (&Auto Set)"), this, &MainWindow::autoTune);
    autoTuneAction->setObjectName(QStringLiteral("actionAutoSet"));
    autoTuneAction->setShortcut(QKeySequence(Qt::Key_F5));

    auto* autoRangeAction = settingsMenu->addAction(
        tr("自动幅度范围"), this, &MainWindow::autoRangeAmplitude);
    autoRangeAction->setObjectName(QStringLiteral("actionAutoRange"));
    autoRangeAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_R));

    auto* resetRangeAction = settingsMenu->addAction(
        tr("重置频率范围"), this, &MainWindow::resetFrequencyRange);
    resetRangeAction->setObjectName(QStringLiteral("actionResetFrequencyRange"));
    resetRangeAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_0));
    settingsMenu->addSeparator();

    auto* quickSpanMenu = settingsMenu->addMenu(tr("常用频宽"));
    quickSpanMenu->setObjectName(QStringLiteral("menuQuickSpan"));
    quickSpanMenuAction_ = quickSpanMenu->menuAction();
    const struct QuickSpanMenuEntry {
        QString label;
        double spanHz;
    } quickSpanEntries[] = {
        { tr("10 MHz"), 10.0e6 },
        { tr("20 MHz"), 20.0e6 },
        { tr("50 MHz"), 50.0e6 },
        { tr("100 MHz"), 100.0e6 },
        { tr("200 MHz"), 200.0e6 },
        { tr("500 MHz"), 500.0e6 },
        { tr("1 GHz"), 1000.0e6 },
        { tr("全频宽"), 0.0 }
    };
    for (const auto& entry : quickSpanEntries) {
        auto* action = quickSpanMenu->addAction(entry.label, [this, spanHz = entry.spanHz] {
            setQuickSpan(spanHz <= 0.0 ? fullRangeSpanHz_ : spanHz);
        });
        action->setData(entry.spanHz);
    }

    auto* spanPlanMenu = settingsMenu->addMenu(tr("分析带宽"));
    spanPlanMenu->setObjectName(QStringLiteral("menuAnalysisBandwidth"));
    spanPlanMenuAction_ = spanPlanMenu->menuAction();
    spanPlanActionGroup_ = new QActionGroup(this);
    if (spanPlanCombo_) {
        for (int index = 0; index < spanPlanCombo_->count(); ++index) {
            auto* action = spanPlanMenu->addAction(spanPlanCombo_->itemText(index));
            action->setCheckable(true);
            action->setData(spanPlanCombo_->itemData(index));
            spanPlanActionGroup_->addAction(action);
            connect(action, &QAction::triggered, this, [this, index] {
                if (spanPlanCombo_) {
                    spanPlanCombo_->setCurrentIndex(index);
                }
            });
        }
        connect(spanPlanCombo_, qOverload<int>(&QComboBox::currentIndexChanged),
                this, [this](int) { syncMenuStates(); });
    }

    // 4. 轨迹：现有轨迹模式与历史清除
    auto* traceMenu = bar->addMenu(tr("轨迹 (&T)"));
    traceMenu->setObjectName(QStringLiteral("menuTrace"));
    auto* traceModeMenu = traceMenu->addMenu(tr("轨迹模式"));
    traceModeMenu->setObjectName(QStringLiteral("menuTraceMode"));
    traceModeMenuAction_ = traceModeMenu->menuAction();
    traceModeActionGroup_ = new QActionGroup(this);
    if (traceModeCombo_) {
        for (int index = 0; index < traceModeCombo_->count(); ++index) {
            auto* action = traceModeMenu->addAction(traceModeCombo_->itemText(index));
            action->setObjectName(
                QStringLiteral("actionTraceMode%1")
                    .arg(traceModeCombo_->itemData(index).toInt()));
            action->setCheckable(true);
            action->setData(traceModeCombo_->itemData(index));
            traceModeActionGroup_->addAction(action);
            connect(action, &QAction::triggered, this, [this, index] {
                if (traceModeCombo_) {
                    traceModeCombo_->setCurrentIndex(index);
                }
            });
        }
        connect(traceModeCombo_, qOverload<int>(&QComboBox::currentIndexChanged),
                this, [this](int) { syncMenuStates(); });
    }
    traceMenu->addSeparator();
    clearTraceAction_ = traceMenu->addAction(tr("清除历史轨迹"), this, [this] {
        pipeline_.resetTrace();
    });
    clearTraceAction_->setObjectName(QStringLiteral("actionClearTrace"));

    // 5. 标记：活动标记、峰值搜索、差分与清除
    auto* markerMenu = bar->addMenu(tr("标记 (&M)"));
    markerMenu->setObjectName(QStringLiteral("menuMarker"));
    auto* activeMarkerMenu = markerMenu->addMenu(tr("活动标记"));
    activeMarkerMenu->setObjectName(QStringLiteral("menuActiveMarker"));
    activeMarkerActionGroup_ = new QActionGroup(this);
    if (activeMarkerCombo_) {
        for (int index = 0; index < activeMarkerCombo_->count(); ++index) {
            auto* action = activeMarkerMenu->addAction(activeMarkerCombo_->itemText(index));
            action->setObjectName(
                QStringLiteral("actionActiveMarkerM%1").arg(index + 1));
            action->setCheckable(true);
            action->setData(activeMarkerCombo_->itemData(index));
            activeMarkerActionGroup_->addAction(action);
            connect(action, &QAction::triggered, this, [this, index] {
                if (activeMarkerCombo_) {
                    activeMarkerCombo_->setCurrentIndex(index);
                }
            });
        }
        connect(activeMarkerCombo_, qOverload<int>(&QComboBox::currentIndexChanged),
                this, [this](int) { syncMenuStates(); });
    }
    markerMenu->addSeparator();
    auto* peakSearchAction = markerMenu->addAction(
        tr("搜索最高峰"), this, [this] {
            plot_->peakSearch();
            refreshMarkerLabels();
        });
    peakSearchAction->setObjectName(QStringLiteral("actionPeakSearch"));
    peakSearchAction->setShortcut(QKeySequence(Qt::Key_M));

    auto* previousPeakAction = markerMenu->addAction(
        tr("上一个峰值"), this, [this] {
            plot_->previousPeak();
            refreshMarkerLabels();
        });
    previousPeakAction->setObjectName(QStringLiteral("actionPreviousPeak"));
    previousPeakAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Left));

    auto* nextPeakAction = markerMenu->addAction(
        tr("下一个峰值"), this, [this] {
            plot_->nextPeak();
            refreshMarkerLabels();
        });
    nextPeakAction->setObjectName(QStringLiteral("actionNextPeak"));
    nextPeakAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Right));
    markerMenu->addSeparator();

    auto* markerToCenterAction = markerMenu->addAction(
        tr("标记 → 中心频率"), this, &MainWindow::markerToCenter);
    markerToCenterAction->setObjectName(QStringLiteral("actionMarkerToCenter"));
    auto* clearMarkerAction = markerMenu->addAction(
        tr("清除当前标记"), this, [this] {
            plot_->clearMarker();
            refreshMarkerLabels();
        });
    clearMarkerAction->setObjectName(QStringLiteral("actionClearMarker"));
    auto* clearAllMarkersAction = markerMenu->addAction(
        tr("清除全部标记"), this, [this] {
            plot_->clearAllMarkers();
            refreshMarkerLabels();
        });
    clearAllMarkersAction->setObjectName(QStringLiteral("actionClearAllMarkers"));

    // 6. 显示
    auto* displayMenu = bar->addMenu(tr("显示 (&D)"));
    displayMenu->setObjectName(QStringLiteral("menuDisplay"));

    // 6.1 视图模式
    auto* viewModeMenu = displayMenu->addMenu(tr("视图模式 (&V)"));
    viewModeMenu->setObjectName(QStringLiteral("menuViewMode"));
    viewModeActionGroup_ = new QActionGroup(this);

    auto* dualViewAction = viewModeMenu->addAction(tr("双视图分屏 (Dual View)"), [this] {
        setDisplayViewMode(2);
    });
    dualViewAction->setObjectName(QStringLiteral("actionViewModeDual"));
    dualViewAction->setCheckable(true);
    dualViewAction->setData(2);
    viewModeActionGroup_->addAction(dualViewAction);

    auto* spectrumOnlyAction = viewModeMenu->addAction(tr("仅频谱图 (Spectrum Only)"), [this] {
        setDisplayViewMode(0);
    });
    spectrumOnlyAction->setObjectName(QStringLiteral("actionViewModeSpectrum"));
    spectrumOnlyAction->setCheckable(true);
    spectrumOnlyAction->setData(0);
    viewModeActionGroup_->addAction(spectrumOnlyAction);

    auto* waterfallOnlyAction = viewModeMenu->addAction(tr("仅瀑布图 (Waterfall Only)"), [this] {
        setDisplayViewMode(1);
    });
    waterfallOnlyAction->setObjectName(QStringLiteral("actionViewModeWaterfall"));
    waterfallOnlyAction->setCheckable(true);
    waterfallOnlyAction->setData(1);
    viewModeActionGroup_->addAction(waterfallOnlyAction);

    displayMenu->addSeparator();

    // 6.2 绘图区主题
    auto* themeMenu = displayMenu->addMenu(tr("绘图区主题 (&T)"));
    themeMenu->setObjectName(QStringLiteral("menuPlotTheme"));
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

    // 6.3 曲线颜色
    auto* colorMenu = displayMenu->addMenu(tr("曲线颜色 (&C)"));
    colorMenu->setObjectName(QStringLiteral("menuTraceColor"));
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

    // 6.4 曲线线宽
    auto* widthMenu = displayMenu->addMenu(tr("曲线线宽 (&W)"));
    widthMenu->setObjectName(QStringLiteral("menuTraceWidth"));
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

    // 6.5 显示网格
    gridAction_ = displayMenu->addAction(tr("显示网格 (&G)"), [this](bool checked) {
        setGridVisible(checked);
    });
    gridAction_->setObjectName(QStringLiteral("actionShowGrid"));
    gridAction_->setCheckable(true);
    gridAction_->setChecked(true);
    gridAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_G));

    displayMenu->addSeparator();

    // 6.6 瀑布图
    auto* colormapMenu = displayMenu->addMenu(tr("瀑布图色图 (&M)"));
    colormapMenu->setObjectName(QStringLiteral("menuWaterfallColormap"));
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

    clearWaterfallAction_ = displayMenu->addAction(
        tr("清除瀑布历史"), this, [this] {
            if (waterfallPlot_) {
                waterfallPlot_->clear();
            }
        });
    clearWaterfallAction_->setObjectName(QStringLiteral("actionClearWaterfall"));

    displayMenu->addSeparator();
    auto* fullScreenAction = displayMenu->addAction(tr("全屏切换 (&Full Screen)"), this, &MainWindow::toggleFullScreen);
    fullScreenAction->setObjectName(QStringLiteral("actionFullScreen"));
    fullScreenAction->setShortcut(QKeySequence(Qt::Key_F11));

    // 7. 工具
    auto* toolsMenu = bar->addMenu(tr("工具 (&O)"));
    toolsMenu->setObjectName(QStringLiteral("menuTools"));
    auto* telemetryAction = toolsMenu->addAction(
        tr("实时遥测监控..."), this, &MainWindow::showTelemetryDialog);
    telemetryAction->setObjectName(QStringLiteral("actionTelemetry"));
    calibrationAction_ = toolsMenu->addAction(
        tr("幅度与频响校准 (&C)..."), this, &MainWindow::showCalibrationDialog);
    calibrationAction_->setObjectName(QStringLiteral("actionCalibration"));
    toolsMenu->addSeparator();
    hardwareDialogAction_ = toolsMenu->addAction(
        tr("高级硬件参数（工程模式）..."), this, [this] {
            if (hardwareDialog_) {
                hardwareDialog_->show();
                hardwareDialog_->raise();
                hardwareDialog_->activateWindow();
            }
        });
    hardwareDialogAction_->setObjectName(QStringLiteral("actionHardwareDialog"));

    // 8. 帮助
    auto* helpMenu = bar->addMenu(tr("帮助 (&H)"));
    helpMenu->setObjectName(QStringLiteral("menuHelp"));
    auto* shortcutsAction = helpMenu->addAction(
        tr("快捷键说明 (&S)..."), this, &MainWindow::showShortcutsDialog);
    shortcutsAction->setObjectName(QStringLiteral("actionShowShortcuts"));
    auto* guideAction = helpMenu->addAction(
        tr("操作指南 (&G)..."), this, &MainWindow::showUserGuideDialog);
    guideAction->setObjectName(QStringLiteral("actionShowGuide"));
    helpMenu->addSeparator();
    auto* aboutAction = helpMenu->addAction(
        tr("关于软件 (&A)..."), this, &MainWindow::showAboutDialog);
    aboutAction->setObjectName(QStringLiteral("actionShowAbout"));

    syncMenuStates();
}

void MainWindow::buildStatusBar()
{
    auto* bar = statusBar();
    bar->setSizeGripEnabled(false);

    statusStateChip_ = new QLabel(this);
    statusStateChip_->setObjectName(QStringLiteral("statusStateChip"));
    statusStateChip_->setStyleSheet(
        QStringLiteral("QLabel { font-weight: 600; font-size: 11px; padding: 2px 10px; border-radius: 9px; background: #1a2432; color: #94a3b8; border: 1px solid #334559; }"));
    statusStateChip_->setText(tr("■  已停止"));
    bar->addWidget(statusStateChip_);

    statusMetricsLabel_ = new QLabel(this);
    statusMetricsLabel_->setObjectName(QStringLiteral("statusMetrics"));
    statusMetricsLabel_->setStyleSheet(QStringLiteral("QLabel { color: #8da2b8; font-family: 'Cascadia Mono', Consolas, monospace; font-size: 11px; padding-right: 4px; }"));
    bar->addPermanentWidget(statusMetricsLabel_);
}

void MainWindow::buildUi()
{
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
    buildMenuBar();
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
        "  font-size: 13px; font-weight: 700; color: #5ef2cc; "
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #0f3a34, stop:1 #092420); "
        "  border: 1.5px solid #00c9a0; border-radius: 5px; padding: 6px 12px; "
        "} "
        "QPushButton:hover { background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #144d44, stop:1 #0d322c); border-color: #5ef2cc; color: #b6ffec; } "
        "QPushButton:pressed { background: #071d1a; } "
        "QPushButton:disabled { color: #4e6e64; border-color: #245247; background: #0e1a17; }"));

    singleButton_ = new QPushButton(tr("○  单次"), acqBox);
    singleButton_->setObjectName(QStringLiteral("singleButton"));
    singleButton_->setMinimumHeight(38);
    singleButton_->setStyleSheet(QStringLiteral(
        "QPushButton { "
        "  font-size: 12px; font-weight: 600; color: #dbe5f0; "
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #233041, stop:1 #18222f); "
        "  border: 1.5px solid #354960; border-radius: 5px; padding: 6px 12px; "
        "} "
        "QPushButton:hover { background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #2b3b50, stop:1 #1e2b3b); border-color: #22d3ee; color: #f0f9ff; } "
        "QPushButton:pressed { background: #111827; } "
        "QPushButton:disabled { color: #64748b; border-color: #263241; background: #151c25; }"));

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

    // Engineering-only hardware controls live in a separate dialog.  Normal
    // users choose an analysis span (see buildSourceGroup) and the software
    // selects CIC/HB internally.
    hardwareDialog_ = new QDialog(this);
    hardwareDialog_->setObjectName(QStringLiteral("hardwareDialog"));
    hardwareDialog_->setWindowTitle(tr("高级硬件参数（工程模式）"));
    hardwareDialog_->resize(440, 560);
    auto* hardwareDialogLayout = new QVBoxLayout(hardwareDialog_);
    hardwareDialogLayout->addWidget(buildHardwareGroup());
    auto* hardwareCloseButton = new QPushButton(tr("关闭"), hardwareDialog_);
    connect(hardwareCloseButton, &QPushButton::clicked,
            hardwareDialog_, &QDialog::accept);
    hardwareDialogLayout->addWidget(hardwareCloseButton);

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

    dmaModeCombo_ = new QComboBox(group);
    dmaModeCombo_->setObjectName(QStringLiteral("dmaMode"));
    dmaModeCombo_->addItem(tr("内部 DDS（链路自检）"), 1);
    dmaModeCombo_->addItem(tr("RFADC0"), 2);
    dmaModeCombo_->addItem(tr("RFADC1"), 3);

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

    spanPlanCombo_ = new QComboBox(group);
    spanPlanCombo_->setObjectName(QStringLiteral("spanPlan"));
    spanPlanCombo_->setToolTip(
        tr("选择分析带宽；软件会自动选择 CIC/HB 抽取配置，普通用户无需设置硬件参数。"));
    {
        struct SpanPlanEntry {
            int cicRate;
            int hbLevel;
        };
        static const SpanPlanEntry kSpanPlans[] = {
            { 1, 0 },    // 312.5 MHz
            { 1, 1 },    // 156.25 MHz
            { 4, 0 },    // 78.125 MHz
            { 8, 0 },    // 39.0625 MHz
            { 16, 0 },   // 19.53125 MHz
            { 8, 2 },    // 9.765625 MHz (calibration profile)
            { 16, 2 },   // 4.8828125 MHz
            { 32, 2 },   // 2.44140625 MHz
            { 64, 2 },   // 1.220703125 MHz
            { 128, 2 },  // 610.3515625 kHz
            { 256, 2 },  // 305.17578125 kHz
            { 512, 2 },  // 152.587890625 kHz
            { 1024, 2 }, // 76.2939453125 kHz
            { 2048, 2 }, // 38.14697265625 kHz
            { 4096, 2 }, // 19.073486328125 kHz
            { 8192, 2 }, // 9.5367431640625 kHz
        };
        for (const SpanPlanEntry& plan : kSpanPlans) {
            const double planSpan = plDecimatedSampleRateHz(
                static_cast<std::uint16_t>(plan.cicRate),
                static_cast<std::uint8_t>(plan.hbLevel));
            spanPlanCombo_->addItem(
                formatFrequency(planSpan),
                QPoint(plan.cicRate, plan.hbLevel));
        }
        const int defaultIndex = spanPlanCombo_->findData(QPoint(8, 2));
        const QSignalBlocker blocker(spanPlanCombo_);
        spanPlanCombo_->setCurrentIndex(defaultIndex >= 0 ? defaultIndex : 0);
    }

    spanPlanRow_ = new QWidget(group);
    auto* spanPlanLayout = new QHBoxLayout(spanPlanRow_);
    spanPlanLayout->setContentsMargins(0, 0, 0, 0);
    spanPlanLayout->setSpacing(4);
    spanPlanLayout->addWidget(spanPlanCombo_, 1);

    rbwPlanCombo_ = new QComboBox(group);
    rbwPlanCombo_->setObjectName(QStringLiteral("rbwPlan"));
    rbwPlanCombo_->setToolTip(
        tr("直接选择目标分辨率带宽（RBW）；软件将自动联动 FFT 点数（1024/4096）与 CIC/HB 抽取档位。"
           "4096 点可将 RBW 细化为 1/4，同时单帧 FFT 时长变为 4 倍（帧率降为约 1/4）。"));
    rbwPlans_ = enumerateHardwareRbwPlans(4U);
    {
        const QSignalBlocker blocker(rbwPlanCombo_);
        for (std::size_t i = 0; i < rbwPlans_.size(); ++i) {
            const RbwPlan& plan = rbwPlans_[i];
            rbwPlanCombo_->addItem(
                tr("%1  (%2 · %3点)")
                    .arg(formatFrequency(plan.rbwHz), formatFrequency(plan.spanHz))
                    .arg(plan.fftPoints),
                static_cast<int>(i));
        }
    }

    rbwLabel_ = new QLabel(QStringLiteral("--"), group);
    rbwLabel_->setObjectName(QStringLiteral("rbwLabel"));
    rbwLabel_->setToolTip(
        tr("RBW ≈ ENBW × Span / 频点数（Blackman-Harris 窗 ENBW≈2.0063）。"
           "DMA 硬件支持 1024 / 4096 点实时切换，并可通过“目标 RBW”直接联动配置。"));

    realtimePoiLabel_ = new QLabel(QStringLiteral("--"), group);
    realtimePoiLabel_->setObjectName(QStringLiteral("realtimePoiLabel"));
    realtimePoiLabel_->setToolTip(
        tr("当前生效的重叠率及 100% 满幅截获概率（POI）最短脉宽："
           "T_POI100 = (2 - 重叠率) × N / Span。"));

    poiCaptureLabel_ = new QLabel(QStringLiteral("--"), group);
    poiCaptureLabel_->setObjectName(QStringLiteral("poiCaptureLabel"));
    poiCaptureLabel_->setToolTip(
        tr("基于 V2 帧头内 FFT 累积数与 PL 丢帧计数的滑动窗口实测捕获率；"
           "若发生下游阻塞丢帧，此值会实时下降并告警。"));

    advancedHardwareButton_ = new QPushButton(tr("高级硬件参数（工程模式）..."), group);
    advancedHardwareButton_->setObjectName(QStringLiteral("advancedHardwareButton"));
    advancedHardwareButton_->setToolTip(
        tr("仅供工程调试/标定：CIC 抽取、CIC 截位、HB 级数、Max Hold 帧数和 DDS 频率。"
           "普通测量请使用上方的分析带宽和 RBW。"));
    connect(advancedHardwareButton_, &QPushButton::clicked, this, [this] {
        if (hardwareDialog_) {
            hardwareDialog_->show();
            hardwareDialog_->raise();
            hardwareDialog_->activateWindow();
        }
    });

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
            "QPushButton { font-size: 11px; font-weight: bold; padding: 2px 4px; background-color: #1b2430; color: #b0bec5; border: 1px solid #3b4a5a; border-radius: 3px; } "
            "QPushButton:hover { background-color: #243241; color: #22d3ee; border-color: #22d3ee; } "
            "QPushButton:pressed { background-color: #111827; }"));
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
    form->addRow(tr("输入通道"), dmaModeCombo_);
    dmaModeLabel_ = form->labelForField(dmaModeCombo_);
    form->addRow(tr("中心频率"), centerFrequencySpin_->createCompoundWidget(group));
    form->addRow(tr("分析带宽"), spanPlanRow_);
    spanPlanLabel_ = form->labelForField(spanPlanRow_);
    form->addRow(tr("目标 RBW"), rbwPlanCombo_);
    rbwPlanLabel_ = form->labelForField(rbwPlanCombo_);
    form->addRow(tr("显示频宽（Span）"), spanSpin_->createCompoundWidget(group));
    form->addRow(tr("分辨率带宽 (RBW)"), rbwLabel_);
    form->addRow(tr("实时截获 (POI)"), realtimePoiLabel_);
    realtimePoiRowLabel_ = form->labelForField(realtimePoiLabel_);
    form->addRow(tr("实测捕获率"), poiCaptureLabel_);
    poiCaptureRowLabel_ = form->labelForField(poiCaptureLabel_);
    form->addRow(tr("常用频宽"), quickSpanWidget_);
    quickSpanLabel_ = form->labelForField(quickSpanWidget_);
    form->addRow(tr("起始频率"), startFrequencySpin_->createCompoundWidget(group));
    form->addRow(tr("终止频率"), stopFrequencySpin_->createCompoundWidget(group));
    form->addRow(tr("频点数"), fftSizeCombo_);
    form->addRow(tr("输入帧率"), sourceFrameRateSpin_);
    sourceFrameRateLabel_ = form->labelForField(sourceFrameRateSpin_);
    form->addRow(tr("噪声底"), noiseFloorSpin_);
    noiseFloorLabel_ = form->labelForField(noiseFloorSpin_);
    form->addRow(tr("工程参数"), advancedHardwareButton_);
    advancedHardwareLabel_ = form->labelForField(advancedHardwareButton_);

    return group;
}

QWidget* MainWindow::buildHardwareGroup()
{
    auto* group = new QGroupBox(tr("高级硬件参数（工程模式）"), this);
    group->setObjectName(QStringLiteral("hardwareGroup"));
    hardwareGroup_ = group;
    auto* form = new QFormLayout(group);

    auto* warning = new QLabel(
        tr("以下为 PL 底层参数，仅供工程调试/标定；普通测量请使用“分析带宽”和“RBW”。"
           "修改 CIC/HB/DDS 可能导致频谱不正确或帧率下降。"),
        group);
    warning->setWordWrap(true);
    warning->setStyleSheet(QStringLiteral("color: #ffb74d; font-size: 11px;"));
    form->addRow(warning);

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

    autoCicTruncCheck_ = new QCheckBox(tr("随分析带宽自动截位（防饱和 + 零增益漂移）"), group);
    autoCicTruncCheck_->setObjectName(QStringLiteral("autoCicTrunc"));
    autoCicTruncCheck_->setChecked(true);
    autoCicTruncCheck_->setToolTip(
        tr("开启后，切换 CIC 抽取率/分析带宽/目标 RBW 时自动按 31 + 5·log2(R/8) 设置 CIC 截位，"
           "同时将 CIC=1 旁路及截位残余增益通过 0x118 自动归零。"));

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

    overlapModeCombo_ = new QComboBox(group);
    overlapModeCombo_->setObjectName(QStringLiteral("overlapMode"));
    overlapModeCombo_->addItem(tr("自动（按带宽最大无损重叠）"), static_cast<int>(kPlOverlapModeAuto));
    overlapModeCombo_->addItem(tr("0%（无重叠）"), static_cast<int>(kPlOverlapMode0));
    overlapModeCombo_->addItem(tr("50%（512 点重叠）"), static_cast<int>(kPlOverlapMode50));
    overlapModeCombo_->addItem(tr("75%（768 点重叠）"), static_cast<int>(kPlOverlapMode75));
    overlapModeCombo_->setToolTip(
        tr("写入 PL 寄存器 0x24C。312.5 MHz 硬件上限 0%，156.25 MHz 硬件上限 50%，"
           "≤78.125 MHz 支持 0%/50%/75%；超出上限时由 PL 自动安全钳位并在帧头回传。"));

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
           "复数 FFT（1024 / 4096 点）的 span 等于该采样率。"));

    auto* note = new QLabel(
        tr("参数实时下发到 PL；RFADC0/1 的中心频率直接驱动 RFDC 的 NCO，"
           "可调范围 0～2.5 GHz（需保证分析带宽落在第一奈奎斯特区内）。"
           "CIC/HB/DDS 切换会有短暂重建间隙。"
           "312.5 MHz 直通（CIC=1/HB=0）建议 Max Hold ≥16，以降低 DMA 帧率。"), group);
    note->setWordWrap(true);
    note->setStyleSheet(QStringLiteral("color: #90a4ae; font-size: 11px;"));

    form->addRow(tr("CIC 抽取"), cicRateSpin_);
    form->addRow(tr("CIC 截位"), cicTruncSpin_);
    form->addRow(QString(), autoCicTruncCheck_);
    form->addRow(tr("HB 级数"), hbLevelSpin_);
    form->addRow(tr("Max Hold"), maxHoldFramesSpin_);
    form->addRow(tr("FFT 重叠率"), overlapModeCombo_);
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

    amplitudeUnitCombo_ = new QComboBox(group);
    amplitudeUnitCombo_->setObjectName(QStringLiteral("amplitudeUnit"));
    amplitudeUnitCombo_->addItem(QStringLiteral("dBFS"),
                                 static_cast<int>(AmplitudeUnit::Dbfs));
    amplitudeUnitCombo_->addItem(QStringLiteral("dBm"),
                                 static_cast<int>(AmplitudeUnit::Dbm));
    amplitudeUnitCombo_->setToolTip(
        tr("切换频谱、瀑布图、Marker 与 CSV 导出的幅度单位；"
           "dBm 绝对功率精度依赖“幅度校准”向导或 CSV 频响校准表。"));

    auto* calRow = new QWidget(group);
    auto* calLayout = new QHBoxLayout(calRow);
    calLayout->setContentsMargins(0, 0, 0, 0);
    calLayout->setSpacing(6);
    calibrationStatusLabel_ = new QLabel(tr("未校准"), calRow);
    calibrationStatusLabel_->setObjectName(QStringLiteral("calibrationStatusLabel"));
    calibrationStatusLabel_->setStyleSheet(QStringLiteral("color: #f59e0b; font-weight: 600;"));
    calibrationButton_ = new QPushButton(tr("校准 / CSV..."), calRow);
    calibrationButton_->setObjectName(QStringLiteral("calibrationButton"));
    calLayout->addWidget(calibrationStatusLabel_, 1);
    calLayout->addWidget(calibrationButton_);

    autoTuneButton_ = new QPushButton(tr("自动设置 (Auto Set / F5)"), group);
    autoTuneButton_->setObjectName(QStringLiteral("autoTuneButton"));
    autoTuneButton_->setMinimumHeight(34);
    autoTuneButton_->setStyleSheet(QStringLiteral(
        "QPushButton { "
        "  font-size: 12px; font-weight: 700; color: #38bdf8; "
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #11354a, stop:1 #0b2231); "
        "  border: 1.5px solid #22d3ee; border-radius: 5px; padding: 5px 10px; "
        "} "
        "QPushButton:hover { background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #164763, stop:1 #0f2f43); border-color: #67e8f9; color: #e0f2fe; } "
        "QPushButton:pressed { background: #091c28; }"));

    fullScreenButton_ = new QPushButton(tr("⛶ 进入全屏 (F11)"), group);
    fullScreenButton_->setObjectName(QStringLiteral("fullScreenButton"));

    form->addRow(tr("参考电平"), referenceLevelSpin_);
    form->addRow(tr("底部电平"), bottomLevelSpin_);
    form->addRow(tr("垂直刻度"), verticalScaleSpin_);
    form->addRow(tr("幅度单位"), amplitudeUnitCombo_);
    form->addRow(tr("频响校准"), calRow);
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
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setRowWrapPolicy(QFormLayout::DontWrapRows);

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
    markerFrequencySpin_->setMinimumWidth(0);
    markerFrequencySpin_->setMaximumWidth(138);

    peakThresholdSpin_ = new QDoubleSpinBox(group);
    peakThresholdSpin_->setObjectName(QStringLiteral("peakThreshold"));
    peakThresholdSpin_->setRange(-180.0, 50.0);
    peakThresholdSpin_->setDecimals(1);
    peakThresholdSpin_->setValue(-100.0);
    peakThresholdSpin_->setSuffix(tr(" dBFS"));

    peakButton_ = new QPushButton(tr("搜索峰值"), group);
    peakButton_->setObjectName(QStringLiteral("peakButton"));
    peakButton_->setToolTip(tr("Peak Search：搜索当前视图最高峰"));
    previousPeakButton_ = new QPushButton(tr("◀ 上一峰"), group);
    previousPeakButton_->setObjectName(QStringLiteral("previousPeakButton"));
    previousPeakButton_->setToolTip(tr("Previous Peak：跳到上一个峰值"));
    nextPeakButton_ = new QPushButton(tr("下一峰 ▶"), group);
    nextPeakButton_->setObjectName(QStringLiteral("nextPeakButton"));
    nextPeakButton_->setToolTip(tr("Next Peak：跳到下一个峰值"));

    auto* peakButtons = new QWidget(group);
    auto* peakLayout = new QHBoxLayout(peakButtons);
    peakLayout->setContentsMargins(0, 0, 0, 0);
    peakLayout->setSpacing(4);
    for (QPushButton* button : { previousPeakButton_, peakButton_, nextPeakButton_ }) {
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        button->setMinimumWidth(0);
    }
    peakLayout->addWidget(previousPeakButton_, 1);
    peakLayout->addWidget(peakButton_, 1);
    peakLayout->addWidget(nextPeakButton_, 1);

    markerToCenterButton_ = new QPushButton(tr("M→中心"), group);
    markerToCenterButton_->setObjectName(QStringLiteral("markerToCenterButton"));
    markerToCenterButton_->setToolTip(tr("Marker → Center Frequency：把活动标记设为中心频率"));
    clearMarkerButton_ = new QPushButton(tr("清除当前"), group);
    clearMarkerButton_->setObjectName(QStringLiteral("clearMarkerButton"));
    clearAllMarkersButton_ = new QPushButton(tr("清除全部"), group);
    clearAllMarkersButton_->setObjectName(QStringLiteral("clearAllMarkersButton"));

    auto* actionButtons = new QWidget(group);
    auto* actionLayout = new QHBoxLayout(actionButtons);
    actionLayout->setContentsMargins(0, 0, 0, 0);
    actionLayout->setSpacing(4);
    for (QPushButton* button : { markerToCenterButton_, clearMarkerButton_,
                                 clearAllMarkersButton_ }) {
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        button->setMinimumWidth(0);
    }
    actionLayout->addWidget(markerToCenterButton_, 1);
    actionLayout->addWidget(clearMarkerButton_, 1);
    actionLayout->addWidget(clearAllMarkersButton_, 1);

    const QString compactMarkerButtonStyle =
        QStringLiteral("QPushButton { padding: 3px 4px; font-size: 11px; }");
    for (QPushButton* button : { previousPeakButton_, peakButton_, nextPeakButton_,
                                 markerToCenterButton_, clearMarkerButton_,
                                 clearAllMarkersButton_ }) {
        button->setStyleSheet(compactMarkerButtonStyle);
    }

    form->addRow(tr("活动标记"), markerSelectRow);
    form->addRow(tr("频率"), markerFrequencySpin_->createCompoundWidget(group));
    form->addRow(tr("峰值门限"), peakThresholdSpin_);
    form->addRow(peakButtons);
    form->addRow(actionButtons);

    return group;
}

QWidget* MainWindow::buildMarkerTableGroup()
{
    auto* group = new QGroupBox(tr("标记参数与读数 (Marker Readouts)"), this);
    auto* vbox = new QVBoxLayout(group);
    vbox->setSpacing(6);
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
    activeCard->setMinimumHeight(112);
    auto* cardLayout = new QVBoxLayout(activeCard);
    cardLayout->setContentsMargins(4, 4, 4, 4);
    cardLayout->setSpacing(6);

    markerLabel_ = new QLabel(tr("○ M1 未启用\n点击上方启用或搜索峰值"), activeCard);
    markerLabel_->setObjectName(QStringLiteral("markerLabel"));
    markerLabel_->setWordWrap(false);
    markerLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    QFont monoFont(QStringLiteral("Consolas, Courier New, monospace"));
    monoFont.setPointSize(10);
    monoFont.setBold(true);
    markerLabel_->setFont(monoFont);
    markerLabel_->setStyleSheet(QStringLiteral("color: #78909C; line-height: 140%;"));

    activeMarkerDeltaLabel_ = new QLabel(tr("M1 [基准参考]\nΔF --\nΔA --"), activeCard);
    activeMarkerDeltaLabel_->setObjectName(QStringLiteral("activeMarkerDeltaLabel"));
    activeMarkerDeltaLabel_->setWordWrap(false);
    activeMarkerDeltaLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    QFont deltaFont(QStringLiteral("Consolas, Courier New, monospace"));
    deltaFont.setPointSize(9);
    deltaFont.setBold(true);
    activeMarkerDeltaLabel_->setFont(deltaFont);
    activeMarkerDeltaLabel_->setStyleSheet(QStringLiteral(
        "color: #22D3EE; background-color: #0B2533; border: 1px solid #155E75; border-radius: 4px; padding: 4px 6px;"
    ));

    cardLayout->addWidget(markerLabel_);
    cardLayout->addWidget(activeMarkerDeltaLabel_);
    vbox->addWidget(activeCard);

    // 2. 多标记一览表 (Multi-Marker Table)
    markerTable_ = new QTableWidget(4, 3, group);
    markerTable_->setObjectName(QStringLiteral("markerTable"));
    markerTable_->setHorizontalHeaderLabels({ tr("标记"), tr("频率"), tr("幅度") });
    markerTable_->verticalHeader()->setVisible(false);
    markerTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    markerTable_->setSelectionMode(QAbstractItemView::SingleSelection);
    markerTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    markerTable_->setShowGrid(true);
    markerTable_->setWordWrap(false);
    markerTable_->setTextElideMode(Qt::ElideNone);
    markerTable_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    markerTable_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    markerTable_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    markerTable_->horizontalHeader()->setStretchLastSection(false);
    markerTable_->horizontalHeader()->setMinimumSectionSize(0);
    for (int column = 0; column < 3; ++column) {
        markerTable_->horizontalHeader()->setSectionResizeMode(
            column, QHeaderView::Stretch);
    }
    markerTable_->horizontalHeader()->setDefaultAlignment(Qt::AlignCenter);
    markerTable_->setFixedHeight(168);
    QFont tableFont = markerTable_->font();
    tableFont.setPointSize(8);
    markerTable_->setFont(tableFont);
    markerTable_->horizontalHeader()->setFont(tableFont);

    const QStringList markerNames = {
        QStringLiteral("● M1"),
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

        markerTable_->setItem(row, 0, itemM);
        markerTable_->setItem(row, 1, itemF);
        markerTable_->setItem(row, 2, itemA);
        markerTable_->setRowHeight(row, 32);
    }

    connect(markerTable_, &QTableWidget::cellClicked, this, [this](int row, int) {
        if (row >= 0 && row < static_cast<int>(kSpectrumMarkerCount)) {
            activeMarkerCombo_->setCurrentIndex(row);
        }
    });

    vbox->addWidget(markerTable_);

    // 3. 全标记差分表 (Delta vs M1) - 固定三行，保证不同数据下形状一致
    auto* deltaDeckHeader = new QLabel(tr("差分测量 (Delta vs M1):"), group);
    deltaDeckHeader->setStyleSheet(QStringLiteral("font-size: 11px; font-weight: bold; color: #90A4AE; margin-top: 4px;"));
    vbox->addWidget(deltaDeckHeader);

    deltaTable_ = new QTableWidget(3, 3, group);
    deltaTable_->setObjectName(QStringLiteral("deltaTable"));
    deltaTable_->setHorizontalHeaderLabels({ tr("标记"), tr("ΔF"), tr("ΔA") });
    deltaTable_->verticalHeader()->setVisible(false);
    deltaTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    deltaTable_->setSelectionMode(QAbstractItemView::SingleSelection);
    deltaTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    deltaTable_->setWordWrap(false);
    deltaTable_->setTextElideMode(Qt::ElideNone);
    deltaTable_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    deltaTable_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    deltaTable_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    deltaTable_->horizontalHeader()->setStretchLastSection(false);
    deltaTable_->horizontalHeader()->setMinimumSectionSize(0);
    for (int column = 0; column < 3; ++column) {
        deltaTable_->horizontalHeader()->setSectionResizeMode(
            column, QHeaderView::Stretch);
    }
    deltaTable_->horizontalHeader()->setDefaultAlignment(Qt::AlignCenter);
    deltaTable_->setFixedHeight(122);
    deltaTable_->setFont(tableFont);
    deltaTable_->horizontalHeader()->setFont(tableFont);

    const QColor deltaColors[] = {
        QColor(0, 229, 255),  // M2
        QColor(255, 64, 129), // M3
        QColor(0, 230, 118)   // M4
    };
    for (int row = 0; row < 3; ++row) {
        auto* itemM = new QTableWidgetItem(QStringLiteral("○ M%1").arg(row + 2));
        itemM->setForeground(deltaColors[row]);
        itemM->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        auto* itemF = new QTableWidgetItem(QStringLiteral("--"));
        itemF->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        auto* itemA = new QTableWidgetItem(QStringLiteral("--"));
        itemA->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        deltaTable_->setItem(row, 0, itemM);
        deltaTable_->setItem(row, 1, itemF);
        deltaTable_->setItem(row, 2, itemA);
        deltaTable_->setRowHeight(row, 30);
    }
    deltaTable_->setToolTip(tr("点击行切换活动标记；M1 为差分基准"));
    connect(deltaTable_, &QTableWidget::cellClicked, this, [this](int row, int) {
        if (row >= 0 && row < 3 && activeMarkerCombo_) {
            activeMarkerCombo_->setCurrentIndex(row + 1);
        }
    });
    vbox->addWidget(deltaTable_);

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
    telemetryPoiLabel_ = new QLabel(QStringLiteral("--"), group);
    telemetryPoiLabel_->setObjectName(QStringLiteral("telemetryPoi"));
    telemetryPoiLabel_->setWordWrap(true);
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
    form->addRow(tr("实时性 / POI"), telemetryPoiLabel_);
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
    connect(spanPlanCombo_, qOverload<int>(&QComboBox::currentIndexChanged),
            this, &MainWindow::applySpanPlan);
    if (rbwPlanCombo_) {
        connect(rbwPlanCombo_, qOverload<int>(&QComboBox::currentIndexChanged),
                this, &MainWindow::applyRbwPlan);
    }
    connect(cicRateSpin_, qOverload<int>(&QSpinBox::valueChanged),
            this, [this](int) {
        if (cicRateSpin_->value() > 1 && cicRateSpin_->value() < 4) {
            const QSignalBlocker blocker(cicRateSpin_);
            cicRateSpin_->setValue(4);
        }
        if (autoCicTruncCheck_ && autoCicTruncCheck_->isChecked() && cicTruncSpin_) {
            const QSignalBlocker truncBlocker(cicTruncSpin_);
            cicTruncSpin_->setValue(static_cast<int>(recommendedCicTruncForRate(
                static_cast<std::uint16_t>(cicRateSpin_->value()))));
        }
        updateHardwareUiState();
        applyNonFrequencySourceConfiguration();
    });
    if (autoCicTruncCheck_) {
        connect(autoCicTruncCheck_, &QCheckBox::toggled, this, [this](const bool checked) {
            if (checked && cicRateSpin_ && cicTruncSpin_) {
                const QSignalBlocker truncBlocker(cicTruncSpin_);
                cicTruncSpin_->setValue(static_cast<int>(recommendedCicTruncForRate(
                    static_cast<std::uint16_t>(cicRateSpin_->value()))));
                applyNonFrequencySourceConfiguration();
            }
        });
    }
    connect(cicTruncSpin_, qOverload<int>(&QSpinBox::valueChanged),
            this, &MainWindow::applyNonFrequencySourceConfiguration);
    connect(hbLevelSpin_, qOverload<int>(&QSpinBox::valueChanged),
            this, [this](int) {
        updateHardwareUiState();
        applyNonFrequencySourceConfiguration();
    });
    connect(maxHoldFramesSpin_, qOverload<int>(&QSpinBox::valueChanged),
            this, &MainWindow::applyNonFrequencySourceConfiguration);
    if (overlapModeCombo_) {
        connect(overlapModeCombo_, qOverload<int>(&QComboBox::currentIndexChanged),
                this, [this](int) {
            updateHardwareUiState();
            applyNonFrequencySourceConfiguration();
        });
    }
    connect(ddsFrequencySpin_, &FrequencySpinBox::frequencyChanged,
            this, [this](double) { applyNonFrequencySourceConfiguration(); });
    connect(fftSizeCombo_, qOverload<int>(&QComboBox::currentIndexChanged),
            this, [this](int) {
        if (!fftSizeCombo_) {
            return;
        }
        const int bins = fftSizeCombo_->currentData().toInt();
        if (dynamic_cast<DmaSpectrumSource*>(source_.get()) != nullptr) {
            dmaFftSize_ = (bins == 4096) ? 4096 : 1024;
            updateHardwareUiState();
        } else if (simulationControl_) {
            if (bins > 0) {
                simFftSize_ = bins;
            }
        }
        applyNonFrequencySourceConfiguration();
    });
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
    if (amplitudeUnitCombo_) {
        connect(amplitudeUnitCombo_, qOverload<int>(&QComboBox::currentIndexChanged),
                this, [this](int) { applyAmplitudeUnitFromUi(); });
    }
    if (calibrationButton_) {
        connect(calibrationButton_, &QPushButton::clicked,
                this, &MainWindow::showCalibrationDialog);
    }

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
    if (cicRateSpin_ && hbLevelSpin_) {
        const QSignalBlocker cicBlocker(cicRateSpin_);
        const QSignalBlocker hbBlocker(hbLevelSpin_);
        cicRateSpin_->setValue(settings.dmaCicRate);
        hbLevelSpin_->setValue(settings.dmaHbLevel);
        if (autoCicTruncCheck_) {
            const QSignalBlocker autoBlocker(autoCicTruncCheck_);
            autoCicTruncCheck_->setChecked(settings.dmaAutoCicTrunc);
        }
        if (cicTruncSpin_ && settings.dmaAutoCicTrunc) {
            const QSignalBlocker truncBlocker(cicTruncSpin_);
            cicTruncSpin_->setValue(static_cast<int>(recommendedCicTruncForRate(
                static_cast<std::uint16_t>(settings.dmaCicRate))));
        }
    }
    if (overlapModeCombo_) {
        const QSignalBlocker overlapBlocker(overlapModeCombo_);
        const int idx = overlapModeCombo_->findData(settings.dmaOverlapMode);
        overlapModeCombo_->setCurrentIndex(idx >= 0 ? idx : 0);
    }

    // Restore amplitude unit & frequency-response calibration table if present.
    {
        AmplitudeCalibrationConfig loadedCal;
        loadedCal.displayUnit = (settings.amplitudeUnit == 1)
            ? AmplitudeUnit::Dbm
            : AmplitudeUnit::Dbfs;
        loadedCal.externalAttenuationDb = settings.externalAttenuationDb;
        loadedCal.enabled = settings.amplitudeCalibrationEnabled;
        QString calPath = settings.calibrationFilePath;
        if (!calPath.isEmpty() && QFileInfo::exists(calPath)) {
            std::string err;
            if (!loadedCal.table.loadFromCsvFile(calPath.toStdString(), err)) {
                qWarning() << "Failed to load saved calibration CSV:"
                           << calPath << QString::fromStdString(err);
                loadedCal.enabled = false;
            }
        } else if (loadedCal.table.empty()) {
            loadedCal.enabled = false;
        }
        applyCalibrationConfig(loadedCal, calPath, false);
    }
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

    simFftSize_ = settings.binCount;
    dmaFftSize_ = (settings.dmaFftSize == 4096) ? 4096 : 1024;
    const int initialBins = (dynamic_cast<DmaSpectrumSource*>(source_.get()) != nullptr)
        ? dmaFftSize_
        : simFftSize_;
    const int fftIndex = fftSizeCombo_->findData(initialBins);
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
    syncMenuStates();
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
    if (simulationControl_) {
        settings.binCount = fftSizeCombo_->currentData().toInt();
        settings.dmaFftSize = dmaFftSize_;
    } else if (dynamic_cast<DmaSpectrumSource*>(source_.get()) != nullptr) {
        settings.binCount = simFftSize_;
        const int bins = fftSizeCombo_->currentData().toInt();
        settings.dmaFftSize = (bins == 4096) ? 4096 : 1024;
    } else {
        settings.binCount = simFftSize_;
        settings.dmaFftSize = dmaFftSize_;
    }
    if (cicRateSpin_ && hbLevelSpin_) {
        settings.dmaCicRate = cicRateSpin_->value();
        settings.dmaHbLevel = hbLevelSpin_->value();
    }
    if (autoCicTruncCheck_) {
        settings.dmaAutoCicTrunc = autoCicTruncCheck_->isChecked();
    }
    if (overlapModeCombo_) {
        settings.dmaOverlapMode = overlapModeCombo_->currentData().toInt();
    }
    settings.amplitudeUnit = (calibrationConfig_.displayUnit == AmplitudeUnit::Dbm) ? 1 : 0;
    settings.amplitudeCalibrationEnabled = calibrationConfig_.enabled;
    settings.externalAttenuationDb = calibrationConfig_.externalAttenuationDb;
    settings.calibrationFilePath = calibrationFilePath_;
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

    simFftSize_ = static_cast<int>(config.binCount);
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
                "  font-size: 13px; font-weight: 700; color: #ff6b6b; "
                "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #3f181a, stop:1 #281012); "
                "  border: 1.5px solid #ef4444; border-radius: 5px; padding: 6px 12px; "
                "} "
                "QPushButton:hover { background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #521f22, stop:1 #361517); border-color: #f87171; color: #fecaca; } "
                "QPushButton:pressed { background: #200c0e; } "
                "QPushButton:disabled { color: #785a5a; border-color: #422828; background: #1e1313; }"));
        } else {
            startStopButton_->setText(tr("▶  开始 / 连续"));
            startStopButton_->setStyleSheet(QStringLiteral(
                "QPushButton { "
                "  font-size: 13px; font-weight: 700; color: #5ef2cc; "
                "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #0f3a34, stop:1 #092420); "
                "  border: 1.5px solid #00c9a0; border-radius: 5px; padding: 6px 12px; "
                "} "
                "QPushButton:hover { background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #144d44, stop:1 #0d322c); border-color: #5ef2cc; color: #b6ffec; } "
                "QPushButton:pressed { background: #071d1a; } "
                "QPushButton:disabled { color: #4e6e64; border-color: #245247; background: #0e1a17; }"));
        }
    }

    if (singleButton_) {
        singleButton_->setEnabled(!running);
    }

    if (statusStateChip_) {
        switch (state) {
        case SourceState::Running:
        case SourceState::Starting:
            statusStateChip_->setText(tr("●  运行中"));
            statusStateChip_->setStyleSheet(
                QStringLiteral("QLabel { font-weight: 600; font-size: 11px; padding: 2px 10px; border-radius: 9px; background: #063d34; color: #6ef5d0; border: 1px solid #00c9a0; }"));
            break;
        case SourceState::Paused:
            statusStateChip_->setText(tr("❚❚  已暂停"));
            statusStateChip_->setStyleSheet(
                QStringLiteral("QLabel { font-weight: 600; font-size: 11px; padding: 2px 10px; border-radius: 9px; background: #4a2608; color: #fcd34d; border: 1px solid #f59e0b; }"));
            break;
        case SourceState::Error:
            statusStateChip_->setText(tr("⚠  异常"));
            statusStateChip_->setStyleSheet(
                QStringLiteral("QLabel { font-weight: 600; font-size: 11px; padding: 2px 10px; border-radius: 9px; background: #4c1116; color: #fca5a5; border: 1px solid #ef4444; }"));
            break;
        default:
            statusStateChip_->setText(tr("■  已停止"));
            statusStateChip_->setStyleSheet(
                QStringLiteral("QLabel { font-weight: 600; font-size: 11px; padding: 2px 10px; border-radius: 9px; background: #1a2432; color: #94a3b8; border: 1px solid #334559; }"));
            break;
        }
    }
    syncMenuStates();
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

    const bool isDma = dynamic_cast<DmaSpectrumSource*>(source_.get()) != nullptr;
    if (fftSizeCombo_) {
        const QSignalBlocker blocker(fftSizeCombo_);
        fftSizeCombo_->clear();
        if (isDma) {
            for (const int size : { 1024, 4096 }) {
                fftSizeCombo_->addItem(QString::number(size), size);
            }
            const int target = (dmaFftSize_ == 4096) ? 4096 : 1024;
            const int idx = fftSizeCombo_->findData(target);
            fftSizeCombo_->setCurrentIndex(idx >= 0 ? idx : 0);
            fftSizeCombo_->setEnabled(true);
            fftSizeCombo_->setToolTip(
                tr("硬件实时 FFT 点数（1024 或 4096，寄存器 0x250）。"
                   "切换为 4096 点可将 RBW 细化为 1/4，同时单帧 FFT 时长变为 4 倍"
                   "（帧率降为约 1/4、100% POI 脉宽变宽 4 倍）。"));
        } else if (isSim) {
            for (const int size : { 1024, 2048, 4096, 8192, 16384, 32768, 65536 }) {
                fftSizeCombo_->addItem(QString::number(size), size);
            }
            const int idx = fftSizeCombo_->findData(simFftSize_);
            fftSizeCombo_->setCurrentIndex(idx >= 0 ? idx : fftSizeCombo_->findData(16384));
            fftSizeCombo_->setEnabled(true);
            fftSizeCombo_->setToolTip(tr("模拟数据源的频点数（FFT 长度）。"));
        } else {
            for (const int size : { 1024, 2048, 4096, 8192, 16384, 32768, 65536 }) {
                fftSizeCombo_->addItem(QString::number(size), size);
            }
            const int idx = fftSizeCombo_->findData(1024);
            fftSizeCombo_->setCurrentIndex(idx >= 0 ? idx : 0);
            fftSizeCombo_->setEnabled(false);
            fftSizeCombo_->setToolTip(tr("离线回放模式由转储文件帧头决定频点数。"));
        }
    }
    if (sourceFrameRateSpin_) {
        sourceFrameRateSpin_->setEnabled(isSim && (!unthrottledCheck_ || !unthrottledCheck_->isChecked()));
        sourceFrameRateSpin_->setVisible(isSim);
    }
    if (sourceFrameRateLabel_) {
        sourceFrameRateLabel_->setVisible(isSim);
    }
    if (noiseFloorSpin_) {
        noiseFloorSpin_->setEnabled(isSim);
        noiseFloorSpin_->setVisible(isSim);
    }
    if (noiseFloorLabel_) {
        noiseFloorLabel_->setVisible(isSim);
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
    if (spanPlanRow_) {
        spanPlanRow_->setVisible(isDma);
    }
    if (spanPlanLabel_) {
        spanPlanLabel_->setVisible(isDma);
    }
    if (spanPlanCombo_) {
        spanPlanCombo_->setEnabled(isDma);
    }
    if (rbwPlanCombo_) {
        rbwPlanCombo_->setVisible(isDma);
        rbwPlanCombo_->setEnabled(isDma);
    }
    if (rbwPlanLabel_) {
        rbwPlanLabel_->setVisible(isDma);
    }
    if (advancedHardwareButton_) {
        advancedHardwareButton_->setEnabled(isDma);
        advancedHardwareButton_->setVisible(isDma);
    }
    if (advancedHardwareLabel_) {
        advancedHardwareLabel_->setVisible(isDma);
    }

    if (dmaModeCombo_) {
        dmaModeCombo_->setEnabled(isDma);
        dmaModeCombo_->setVisible(isDma);
    }
    if (dmaModeLabel_) {
        dmaModeLabel_->setVisible(isDma);
    }
    for (QSpinBox* spin : { cicRateSpin_, cicTruncSpin_, hbLevelSpin_,
                            maxHoldFramesSpin_ }) {
        if (spin) {
            spin->setEnabled(isDma);
        }
    }
    if (overlapModeCombo_) {
        overlapModeCombo_->setEnabled(isDma);
    }
    if (realtimePoiLabel_) {
        realtimePoiLabel_->setVisible(fixedGeometry);
    }
    if (realtimePoiRowLabel_) {
        realtimePoiRowLabel_->setVisible(fixedGeometry);
    }
    if (poiCaptureLabel_) {
        poiCaptureLabel_->setVisible(fixedGeometry);
    }
    if (poiCaptureRowLabel_) {
        poiCaptureRowLabel_->setVisible(fixedGeometry);
    }
    if (cicTruncSpin_) {
        cicTruncSpin_->setEnabled(
            isDma && (!cicRateSpin_ || cicRateSpin_->value() != 1));
    }
    if (autoCicTruncCheck_) {
        autoCicTruncCheck_->setEnabled(isDma);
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
        quickSpanWidget_->setVisible(!fixedGeometry);
    }
    if (quickSpanLabel_) {
        quickSpanLabel_->setVisible(!fixedGeometry);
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
        const int activeDmaBins = (fftSizeCombo_ && fftSizeCombo_->currentData().toInt() == 4096)
            ? 4096
            : 1024;
        hardwareSampleRateLabel_->setText(
            tr("%1 MHz（%2 点复数 FFT Span）").arg(rateText).arg(activeDmaBins));
    }

    updateSpanPlanFromHardware();
    updateRbwPlanFromHardware();
    updateRbwLabel();
    updateRealtimeLabels();
    syncMenuStates();
}

void MainWindow::applySpanPlan(const int index)
{
    if (!spanPlanCombo_ || !cicRateSpin_ || !hbLevelSpin_ || index < 0) {
        return;
    }
    const QPoint plan = spanPlanCombo_->itemData(index).toPoint();
    if (plan.x() <= 0 || plan.y() < 0) {
        return;
    }
    {
        const QSignalBlocker cicBlocker(cicRateSpin_);
        const QSignalBlocker hbBlocker(hbLevelSpin_);
        cicRateSpin_->setValue(plan.x());
        hbLevelSpin_->setValue(plan.y());
        if (autoCicTruncCheck_ && autoCicTruncCheck_->isChecked() && cicTruncSpin_) {
            const QSignalBlocker truncBlocker(cicTruncSpin_);
            cicTruncSpin_->setValue(static_cast<int>(recommendedCicTruncForRate(
                static_cast<std::uint16_t>(plan.x()))));
        }
    }
    updateHardwareUiState();
    applyNonFrequencySourceConfiguration();
}

void MainWindow::updateSpanPlanFromHardware()
{
    if (!spanPlanCombo_ || !cicRateSpin_ || !hbLevelSpin_) {
        return;
    }
    const QPoint current(cicRateSpin_->value(), hbLevelSpin_->value());
    const QSignalBlocker blocker(spanPlanCombo_);
    int index = spanPlanCombo_->findData(current);
    if (index < 0) {
        spanPlanCombo_->addItem(tr("自定义（当前工程配置）"), current);
        index = spanPlanCombo_->count() - 1;
    }
    spanPlanCombo_->setCurrentIndex(index);
}

void MainWindow::applyRbwPlan(const int index)
{
    if (!rbwPlanCombo_ || !cicRateSpin_ || !hbLevelSpin_ || index < 0) {
        return;
    }
    const int planIndex = rbwPlanCombo_->itemData(index).toInt();
    if (planIndex < 0 || static_cast<std::size_t>(planIndex) >= rbwPlans_.size()) {
        return;
    }
    const RbwPlan& plan = rbwPlans_[static_cast<std::size_t>(planIndex)];
    {
        const QSignalBlocker cicBlocker(cicRateSpin_);
        const QSignalBlocker hbBlocker(hbLevelSpin_);
        cicRateSpin_->setValue(static_cast<int>(plan.cicRate));
        hbLevelSpin_->setValue(static_cast<int>(plan.hbLevel));
        if (autoCicTruncCheck_ && autoCicTruncCheck_->isChecked() && cicTruncSpin_) {
            const QSignalBlocker truncBlocker(cicTruncSpin_);
            cicTruncSpin_->setValue(static_cast<int>(recommendedCicTruncForRate(plan.cicRate)));
        }
    }
    dmaFftSize_ = (plan.fftPoints == 4096U) ? 4096 : 1024;
    if (fftSizeCombo_) {
        const QSignalBlocker fftBlocker(fftSizeCombo_);
        const int fftIdx = fftSizeCombo_->findData(dmaFftSize_);
        if (fftIdx >= 0) {
            fftSizeCombo_->setCurrentIndex(fftIdx);
        }
    }
    updateHardwareUiState();
    applyNonFrequencySourceConfiguration();
}

void MainWindow::showCalibrationDialog()
{
    CalibrationDialog dialog(
        calibrationConfig_,
        calibrationFilePath_,
        [this](const double targetFreqHz, const double searchWindowHz,
               double& outPeakFreqHz, double& outRawDbfs) {
            return sampleUncalibratedPeak(targetFreqHz, searchWindowHz,
                                          outPeakFreqHz, outRawDbfs);
        },
        [this](const double centerFreqHz) {
            if (centerFrequencySpin_) {
                centerFrequencySpin_->setFrequencyHz(centerFreqHz);
                applySourceConfiguration();
            }
        },
        this);

    connect(&dialog, &CalibrationDialog::calibrationApplied,
            this, [this](const AmplitudeCalibrationConfig& cfg, const QString& path) {
        applyCalibrationConfig(cfg, path, true);
    });
    dialog.exec();
}

void MainWindow::applyAmplitudeUnitFromUi()
{
    if (!amplitudeUnitCombo_) {
        return;
    }
    const auto unit = static_cast<AmplitudeUnit>(
        amplitudeUnitCombo_->currentData().toInt());
    AmplitudeCalibrationConfig next = calibrationConfig_;
    next.displayUnit = unit;
    if (unit == AmplitudeUnit::Dbm && !next.table.empty()) {
        next.enabled = true;
    } else if (unit == AmplitudeUnit::Dbfs) {
        next.enabled = false;
    }
    applyCalibrationConfig(next, calibrationFilePath_, false);
}

void MainWindow::applyCalibrationConfig(const AmplitudeCalibrationConfig& config,
                                        const QString& filePath,
                                        const bool persistDefaultCopy)
{
    calibrationConfig_ = config;
    calibrationFilePath_ = filePath;

    // Persist newly created bench calibration tables into AppConfigLocation when
    // no explicit CSV path has been chosen yet, so calibration survives restarts.
    if (persistDefaultCopy && settingsEnabled_ && !calibrationConfig_.table.empty()
        && calibrationFilePath_.isEmpty()) {
        const QString cfgDir =
            QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
        if (!cfgDir.isEmpty()) {
            QDir().mkpath(cfgDir);
            const QString defaultPath = cfgDir + QStringLiteral("/rtsa_calibration.csv");
            std::string ioErr;
            if (calibrationConfig_.table.saveToCsvFile(defaultPath.toStdString(), ioErr)) {
                calibrationFilePath_ = defaultPath;
            }
        }
    }

    pipeline_.setAmplitudeCalibration(calibrationConfig_);
    updateCalibrationStatusUi();
    refreshDisplay();
    refreshMarkerLabels();
}

void MainWindow::updateCalibrationStatusUi()
{
    if (amplitudeUnitCombo_) {
        const QSignalBlocker blocker(amplitudeUnitCombo_);
        const int idx = amplitudeUnitCombo_->findData(
            static_cast<int>(calibrationConfig_.displayUnit));
        if (idx >= 0) {
            amplitudeUnitCombo_->setCurrentIndex(idx);
        }
    }

    const QString unitSuffix = (calibrationConfig_.displayUnit == AmplitudeUnit::Dbm)
        ? tr(" dBm")
        : tr(" dBFS");
    if (referenceLevelSpin_) {
        referenceLevelSpin_->setSuffix(unitSuffix);
    }
    if (bottomLevelSpin_) {
        bottomLevelSpin_->setSuffix(unitSuffix);
    }

    if (calibrationStatusLabel_) {
        const double ext = calibrationConfig_.externalAttenuationDb;
        const QString extTag = (std::abs(ext) > 1.0e-3)
            ? tr(" · 外衰 %1%2 dB").arg(ext > 0.0 ? QStringLiteral("+") : QString()).arg(ext, 0, 'f', 1)
            : QString();
        if (calibrationConfig_.isCalibrated()) {
            calibrationStatusLabel_->setText(
                tr("已校准 (%1 点%2)")
                    .arg(calibrationConfig_.table.size())
                    .arg(extTag));
            calibrationStatusLabel_->setStyleSheet(
                QStringLiteral("color: #00e5b0; font-weight: 600;"));
        } else if (!calibrationConfig_.table.empty()) {
            calibrationStatusLabel_->setText(
                tr("已暂停 (%1 点%2)")
                    .arg(calibrationConfig_.table.size())
                    .arg(extTag));
            calibrationStatusLabel_->setStyleSheet(
                QStringLiteral("color: #94a3b8; font-weight: 600;"));
        } else {
            calibrationStatusLabel_->setText(tr("未校准%1").arg(extTag));
            calibrationStatusLabel_->setStyleSheet(
                QStringLiteral("color: #f59e0b; font-weight: 600;"));
        }
    }
}

bool MainWindow::sampleUncalibratedPeak(const double targetFreqHz,
                                        const double searchWindowHz,
                                        double& outPeakFreqHz,
                                        double& outRawDbfs) const
{
    const ConstSpectrumFramePtr frame = pipeline_.latestUncalibrated();
    if (!frame || frame->binCount() == 0U || frame->metadata.spanHz <= 0.0) {
        return false;
    }

    const std::size_t n = frame->binCount();
    const double startHz = frame->startFrequencyHz();
    const double stopHz = frame->stopFrequencyHz();
    const double binWidthHz = frame->metadata.spanHz / static_cast<double>(n);

    std::size_t beginBin = 0U;
    std::size_t endBin = n;
    if (targetFreqHz > 0.0 && targetFreqHz >= startHz && targetFreqHz <= stopHz) {
        const double window = (searchWindowHz > 0.0)
            ? searchWindowHz
            : std::max(binWidthHz * 5.0, frame->metadata.spanHz * 0.01);
        const double lo = std::clamp(targetFreqHz - window, startHz, stopHz);
        const double hi = std::clamp(targetFreqHz + window, startHz, stopHz);
        beginBin = static_cast<std::size_t>(std::floor((lo - startHz) / binWidthHz));
        endBin = static_cast<std::size_t>(std::ceil((hi - startHz) / binWidthHz)) + 1U;
        beginBin = std::min(beginBin, n - 1U);
        endBin = std::clamp(endBin, beginBin + 1U, n);
    }

    std::size_t bestBin = beginBin;
    float bestDb = frame->binDb(beginBin);
    for (std::size_t i = beginBin + 1U; i < endBin; ++i) {
        const float db = frame->binDb(i);
        if (db > bestDb) {
            bestDb = db;
            bestBin = i;
        }
    }

    outPeakFreqHz = startHz + (static_cast<double>(bestBin) + 0.5) * binWidthHz;
    outRawDbfs = static_cast<double>(bestDb);
    return std::isfinite(outPeakFreqHz) && std::isfinite(outRawDbfs);
}

void MainWindow::updateRbwPlanFromHardware()
{
    if (!rbwPlanCombo_ || !cicRateSpin_ || !hbLevelSpin_) {
        return;
    }
    const auto cic = static_cast<std::uint16_t>(cicRateSpin_->value());
    const auto hb = static_cast<std::uint8_t>(hbLevelSpin_->value());
    const std::uint32_t bins = (fftSizeCombo_ && fftSizeCombo_->currentData().toInt() == 4096)
        ? 4096U
        : 1024U;

    int matchIndex = -1;
    for (std::size_t i = 0; i < rbwPlans_.size(); ++i) {
        const RbwPlan& p = rbwPlans_[i];
        if (p.fftPoints == bins && p.cicRate == cic && p.hbLevel == hb) {
            matchIndex = static_cast<int>(i);
            break;
        }
    }

    const QSignalBlocker blocker(rbwPlanCombo_);
    while (rbwPlanCombo_->count() > static_cast<int>(rbwPlans_.size())) {
        rbwPlanCombo_->removeItem(rbwPlanCombo_->count() - 1);
    }
    if (matchIndex >= 0) {
        rbwPlanCombo_->setCurrentIndex(matchIndex);
    } else {
        const double spanHz = plDecimatedSampleRateHz(cic, hb);
        const double rbwHz = spanHz / static_cast<double>(bins) * windowEnbwFactor(4U);
        rbwPlanCombo_->addItem(
            tr("自定义 %1 (%2 · %3点)")
                .arg(formatFrequency(rbwHz), formatFrequency(spanHz))
                .arg(bins),
            -1);
        rbwPlanCombo_->setCurrentIndex(rbwPlanCombo_->count() - 1);
    }
}

void MainWindow::updateRbwLabel()
{
    if (!rbwLabel_) {
        return;
    }

    double spanHz = 0.0;
    int bins = 1024;
    if (dynamic_cast<DmaSpectrumSource*>(source_.get()) != nullptr) {
        if (cicRateSpin_ && hbLevelSpin_) {
            spanHz = plDecimatedSampleRateHz(
                static_cast<std::uint16_t>(cicRateSpin_->value()),
                static_cast<std::uint8_t>(hbLevelSpin_->value()));
        }
        bins = (fftSizeCombo_ && fftSizeCombo_->currentData().toInt() == 4096) ? 4096 : 1024;
    } else if (isReplaySource()) {
        const ConstSpectrumFramePtr frame = plot_ ? plot_->frame()
                                                  : ConstSpectrumFramePtr {};
        if (frame) {
            spanHz = frame->metadata.spanHz;
            bins = static_cast<int>(frame->metadata.binCount);
        } else if (spanSpin_) {
            spanHz = spanSpin_->frequencyHz();
        }
    } else {
        if (spanSpin_) {
            spanHz = spanSpin_->frequencyHz();
        }
        if (fftSizeCombo_) {
            bins = fftSizeCombo_->currentData().toInt();
        }
    }

    if (spanHz <= 0.0 || bins <= 0) {
        rbwLabel_->setText(QStringLiteral("--"));
        return;
    }
    const double rbwHz = spanHz / static_cast<double>(bins)
        * windowEnbwFactor(4);
    rbwLabel_->setText(tr("≈ %1").arg(formatFrequency(rbwHz)));
}

void MainWindow::updateRealtimeLabels()
{
    const bool isDma = dynamic_cast<DmaSpectrumSource*>(source_.get()) != nullptr;
    const bool isReplay = isReplaySource();
    const PoiSnapshot poi = pipeline_.poiSnapshot();
    const ConstSpectrumFramePtr latest = pipeline_.latest();

    double spanHz = 0.0;
    std::uint32_t binCount = 1024U;
    std::uint16_t overlapPct = 0U;

    if (poi.valid) {
        overlapPct = poi.overlapPercent;
        if (latest) {
            spanHz = latest->metadata.spanHz;
            binCount = latest->metadata.binCount;
        }
    } else if (isDma && cicRateSpin_ && hbLevelSpin_) {
        const auto cic = static_cast<std::uint16_t>(cicRateSpin_->value());
        const auto hb = static_cast<std::uint8_t>(hbLevelSpin_->value());
        const auto mode = overlapModeCombo_
            ? static_cast<std::uint8_t>(std::clamp(overlapModeCombo_->currentData().toInt(), 0, 3))
            : kPlOverlapModeAuto;
        spanHz = plDecimatedSampleRateHz(cic, hb);
        binCount = (fftSizeCombo_ && fftSizeCombo_->currentData().toInt() == 4096) ? 4096U : 1024U;
        overlapPct = effectiveOverlapPercent(cic, hb, mode);
    } else if (isReplay && latest) {
        spanHz = latest->metadata.spanHz;
        binCount = latest->metadata.binCount;
        overlapPct = latest->metadata.hasRealtimeMeta ? latest->metadata.overlapPercent : 0U;
    }

    const double minPulseSec = poi.valid
        ? poi.minPulse100PoiSeconds
        : minFullAmplitudePulseSeconds(binCount, spanHz, overlapPct);

    if (realtimePoiLabel_) {
        if (spanHz > 0.0 && binCount > 0U) {
            realtimePoiLabel_->setText(
                tr("%1% 重叠 · 100% POI ≥ %2")
                    .arg(overlapPct)
                    .arg(formatDuration(minPulseSec)));
        } else {
            realtimePoiLabel_->setText(QStringLiteral("--"));
        }
    }

    if (poiCaptureLabel_) {
        if (poi.valid) {
            QString text;
            QString color;
            if (poi.windowGapCount == 0ULL) {
                text = tr("%1%（无间隙，%2 FFT/帧）")
                    .arg(poi.poiPercent, 0, 'f', 2)
                    .arg(poi.fftCountPerFrame);
                color = QStringLiteral("#00E5B0");
            } else {
                text = tr("%1%（窗口丢 %2 / 累计 %3）")
                    .arg(poi.poiPercent, 0, 'f', 2)
                    .arg(poi.windowGapCount)
                    .arg(poi.totalGapCount);
                color = (poi.poiPercent < 95.0)
                    ? QStringLiteral("#F87171")
                    : QStringLiteral("#F59E0B");
            }
            poiCaptureLabel_->setText(text);
            poiCaptureLabel_->setStyleSheet(
                QStringLiteral("color: %1; font-weight: 600;").arg(color));
        } else if (latest && !latest->metadata.hasRealtimeMeta && (isDma || isReplay)) {
            poiCaptureLabel_->setText(tr("V1 帧（无实时 POI 元数据）"));
            poiCaptureLabel_->setStyleSheet(QStringLiteral("color: #94A3B8;"));
        } else {
            poiCaptureLabel_->setText(QStringLiteral("--"));
            poiCaptureLabel_->setStyleSheet(QString());
        }
    }

    if (telemetryPoiLabel_) {
        if (poi.valid) {
            QString detail = tr("POI %1% | 重叠 %2% | 100% 脉宽 ≥ %3 | 窗口 %4 FFT / %5 Gap（累计 %6）")
                .arg(poi.poiPercent, 0, 'f', 2)
                .arg(poi.overlapPercent)
                .arg(formatDuration(poi.minPulse100PoiSeconds))
                .arg(poi.windowFftCount)
                .arg(poi.windowGapCount)
                .arg(poi.totalGapCount);
            if (latest && latest->metadata.hasRealtimeMeta) {
                detail += tr(" | PL主峰 bin %1 (%2 dBFS)")
                    .arg(latest->metadata.peakBin)
                    .arg(latest->hardwarePeakDb(), 0, 'f', 2);
            }
            telemetryPoiLabel_->setText(detail);
        } else if (isDma && spanHz > 0.0) {
            telemetryPoiLabel_->setText(
                tr("待采集 V2 帧 | 预期重叠 %1% | 100% POI ≥ %2")
                    .arg(overlapPct)
                    .arg(formatDuration(minPulseSec)));
        } else {
            telemetryPoiLabel_->setText(QStringLiteral("--"));
        }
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
            syncMenuStates();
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
        syncMenuStates();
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
