#include "core/NcoFrequency.h"
#include "core/PlRegisterMap.h"
#include "plot/SpectrumPlotWidget.h"
#include "plot/WaterfallPlotWidget.h"
#include "sources/DmaSpectrumSource.h"
#include "sources/SimulatedSpectrumSource.h"
#include "ui/ApplicationTheme.h"
#include "ui/FrequencySpinBox.h"
#include "ui/MainWindow.h"

#include <QAction>
#include <QApplication>
#include <QDoubleSpinBox>
#include <QCheckBox>
#include <QComboBox>
#include <QElapsedTimer>
#include <QFormLayout>
#include <QFontMetrics>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QPoint>
#include <QPushButton>
#include <QSpinBox>
#include <QSplitter>
#include <QTableWidget>
#include <QTabWidget>
#include <QWidget>
#include <QtTest>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <utility>

namespace rtsa {

class FakeSpectrumSource final : public ISpectrumSource {
public:
    FakeSpectrumSource()
        : ISpectrumSource(nullptr)
    {
    }

    void setFrameSink(FrameSink sink) override { sink_ = std::move(sink); }
    bool start(AcquisitionMode = AcquisitionMode::Continuous) override
    {
        state_ = SourceState::Running;
        emit stateChanged(static_cast<int>(state_));
        return true;
    }
    void pause() override { state_ = SourceState::Paused; }
    void resume() override { state_ = SourceState::Running; }
    void stop() override { state_ = SourceState::Stopped; }
    SourceState state() const noexcept override { return state_; }
    SourceStatistics statistics() const override { return {}; }
    bool deliver(const SpectrumFramePtr& frame) { return sink_ && sink_(frame); }

private:
    FrameSink sink_;
    SourceState state_ = SourceState::Initialized;
};

class MainWindowTests final : public QObject {
    Q_OBJECT

private slots:
    void applicationThemeMaintainsReadableControlContrast();
    void centerSpanAndStartStopStaySynchronized();
    void zoomAndResetRestoreUserRange();
    void nonFrequencyChangeDoesNotReplaceResetRange();
    void boxZoomAndResetRestoreUserRange();
    void repeatedExternalSequenceDisplaysNewSessionFrame();
    void displaySkipUsesPublicationSequence();
    void singleAcquisitionDisplaysExactlyOneSequence();
    void fullScreenStateUpdatesButtonText();
    void responsiveLayoutAdaptsAcrossWidths();
    void fullHdRasterEndToEndPerformance();
    void simulatorControlsUpdateInjectedSource();
    void nonSimulationSourceHidesSimulatorControls();
    void dmaHardwareControlsConfigureSource();
    void dmaSpanPlanDrivesHardwareAndRbw();
    void dmaVariableFftAndRbwPlanConfigureHardware();
    void dmaAutoCicTruncAndGainZeroingTrackSpanPlans();
    void amplitudeUnitSwitchesSuffixes();
    void dmaParameterEditsApplyWithoutManualCommit();
    void initialScenarioPopulatesControlsAndSource();
    void invalidSweepOffsetsAreCorrected();
    void markerControlsSupportFourMarkersAndDelta();
    void canvasSingleClickDoesNotPlaceMarkers();
    void telemetryShowsProcessingRenderAndQueueDepth();
    void renderModeAndDisplayRefreshRateAreConfigurable();
    void unfocusedInputsIgnoreMouseWheelToPreventAccidentalChanges();
    void frequencySpinBoxSeparatesValueAndUnitWithAutoScaling();
    void frequencySpinBoxStepsDownFromKhzToHzBelowOneKilohertz();
    void instrumentMenusExposeExistingWorkflows();
    void displayMenuProvidesThemesTraceColorsLineWidthAndGrid();
    void displayAppearanceCustomizationsApplyToSpectrumPlot();
    void enablingM2WithoutM1DoesNotHang();
    void startStopButtonTogglesStateAndText();
    void pausedParameterAdjustmentUpdatesPlotImmediately();
    void autoTuneLocatesSignalAndAdjustsSpanAndAmplitude();
};

namespace {

double linearColorComponent(int component)
{
    const double normalized = static_cast<double>(component) / 255.0;
    return normalized <= 0.04045
        ? normalized / 12.92
        : std::pow((normalized + 0.055) / 1.055, 2.4);
}

double relativeLuminance(const QColor& color)
{
    return 0.2126 * linearColorComponent(color.red())
        + 0.7152 * linearColorComponent(color.green())
        + 0.0722 * linearColorComponent(color.blue());
}

double contrastRatio(const QColor& first, const QColor& second)
{
    const double firstLuminance = relativeLuminance(first);
    const double secondLuminance = relativeLuminance(second);
    const double lighter = std::max(firstLuminance, secondLuminance);
    const double darker = std::min(firstLuminance, secondLuminance);
    return (lighter + 0.05) / (darker + 0.05);
}

} // namespace

void MainWindowTests::applicationThemeMaintainsReadableControlContrast()
{
    const QPalette palette = createApplicationPalette();
    for (const QPalette::ColorGroup group : {
             QPalette::Active, QPalette::Inactive, QPalette::Disabled }) {
        const double inputContrast = contrastRatio(
            palette.color(group, QPalette::Text),
            palette.color(group, QPalette::Base));
        const double buttonContrast = contrastRatio(
            palette.color(group, QPalette::ButtonText),
            palette.color(group, QPalette::Button));
        const double labelContrast = contrastRatio(
            palette.color(group, QPalette::WindowText),
            palette.color(group, QPalette::Window));
        QVERIFY2(inputContrast >= 4.5, "Input text contrast is below 4.5:1");
        QVERIFY2(buttonContrast >= 4.5, "Button text contrast is below 4.5:1");
        QVERIFY2(labelContrast >= 4.5, "Label text contrast is below 4.5:1");
    }
}

void MainWindowTests::centerSpanAndStartStopStaySynchronized()
{
    MainWindow window(std::make_unique<SimulatedSpectrumSource>(), nullptr, false);
    auto* center = window.findChild<QDoubleSpinBox*>(QStringLiteral("centerFrequencyMHz"));
    auto* span = window.findChild<QDoubleSpinBox*>(QStringLiteral("spanMHz"));
    auto* start = window.findChild<QDoubleSpinBox*>(QStringLiteral("startFrequencyMHz"));
    auto* stop = window.findChild<QDoubleSpinBox*>(QStringLiteral("stopFrequencyMHz"));
    QVERIFY(center && span && start && stop);

    center->setValue(1200.0);
    span->setValue(100.0);
    QVERIFY(QMetaObject::invokeMethod(&window, "applySourceConfiguration"));
    QCOMPARE(start->value(), 1150.0);
    QCOMPARE(stop->value(), 1250.0);

    start->setValue(900.0);
    stop->setValue(1100.0);
    QVERIFY(QMetaObject::invokeMethod(&window, "applyStartStopConfiguration"));
    QCOMPARE(center->value(), 1000.0);
    QCOMPARE(span->value(), 200.0);
}

void MainWindowTests::zoomAndResetRestoreUserRange()
{
    MainWindow window(std::make_unique<SimulatedSpectrumSource>(), nullptr, false);
    auto* center = window.findChild<QDoubleSpinBox*>(QStringLiteral("centerFrequencyMHz"));
    auto* span = window.findChild<QDoubleSpinBox*>(QStringLiteral("spanMHz"));
    QVERIFY(center && span);
    center->setValue(1000.0);
    span->setValue(200.0);
    QVERIFY(QMetaObject::invokeMethod(&window, "applySourceConfiguration"));

    QVERIFY(QMetaObject::invokeMethod(&window,
                                      "handleSpanScaleRequested",
                                      Q_ARG(double, 0.5),
                                      Q_ARG(double, 1.0e9)));
    QCOMPARE(span->value(), 100.0);
    QVERIFY(QMetaObject::invokeMethod(&window, "resetFrequencyRange"));
    QCOMPARE(center->value(), 1000.0);
    QCOMPARE(span->value(), 200.0);
}

void MainWindowTests::nonFrequencyChangeDoesNotReplaceResetRange()
{
    MainWindow window(std::make_unique<SimulatedSpectrumSource>(), nullptr, false);
    auto* span = window.findChild<QDoubleSpinBox*>(QStringLiteral("spanMHz"));
    auto* noise = window.findChild<QDoubleSpinBox*>(QStringLiteral("noiseDeviationDb"));
    QVERIFY(span && noise);
    span->setValue(200.0);
    QVERIFY(QMetaObject::invokeMethod(&window, "applySourceConfiguration"));
    QVERIFY(QMetaObject::invokeMethod(&window,
                                      "handleSpanScaleRequested",
                                      Q_ARG(double, 0.5),
                                      Q_ARG(double, 1.0e9)));
    QCOMPARE(span->value(), 100.0);

    noise->setValue(2.5);
    QVERIFY(QMetaObject::invokeMethod(&window,
                                      "applyNonFrequencySourceConfiguration"));
    QVERIFY(QMetaObject::invokeMethod(&window, "resetFrequencyRange"));
    QCOMPARE(span->value(), 200.0);
}

void MainWindowTests::boxZoomAndResetRestoreUserRange()
{
    MainWindow window(std::make_unique<SimulatedSpectrumSource>(), nullptr, false);
    auto* center = window.findChild<QDoubleSpinBox*>(QStringLiteral("centerFrequencyMHz"));
    auto* span = window.findChild<QDoubleSpinBox*>(QStringLiteral("spanMHz"));
    QVERIFY(center && span);
    center->setValue(1000.0);
    span->setValue(200.0);
    QVERIFY(QMetaObject::invokeMethod(&window, "applySourceConfiguration"));

    QVERIFY(QMetaObject::invokeMethod(&window,
                                      "handleFrequencyRangeSelected",
                                      Q_ARG(double, 950.0e6),
                                      Q_ARG(double, 1050.0e6)));
    QCOMPARE(span->value(), 100.0);
    QVERIFY(QMetaObject::invokeMethod(&window, "resetFrequencyRange"));
    QCOMPARE(center->value(), 1000.0);
    QCOMPARE(span->value(), 200.0);
}

void MainWindowTests::repeatedExternalSequenceDisplaysNewSessionFrame()
{
    auto source = std::make_unique<FakeSpectrumSource>();
    auto* observer = source.get();
    MainWindow window(std::move(source), nullptr, false);
    auto* plot = window.findChild<SpectrumPlotWidget*>(QStringLiteral("spectrumPlot"));
    QVERIFY(plot);

    window.singleAcquisition();
    auto first = std::make_shared<SpectrumFrame>();
    first->metadata.sequence = 1;
    first->metadata.configurationEpoch = 1;
    first->metadata.binCount = 2;
    first->bins = { -10.0F, -20.0F };
    QVERIFY(observer->deliver(first));
    QVERIFY(QMetaObject::invokeMethod(&window, "refreshDisplay"));
    QCOMPARE(plot->frame()->bins[0], -10.0F);

    window.singleAcquisition();
    auto second = std::make_shared<SpectrumFrame>(*first);
    second->bins[0] = -3.0F;
    QVERIFY(observer->deliver(second));
    QVERIFY(QMetaObject::invokeMethod(&window, "refreshDisplay"));
    QCOMPARE(plot->frame()->bins[0], -3.0F);
}

void MainWindowTests::displaySkipUsesPublicationSequence()
{
    auto source = std::make_unique<FakeSpectrumSource>();
    auto* observer = source.get();
    MainWindow window(std::move(source), nullptr, false);
    auto* skipped = window.findChild<QLabel*>(QStringLiteral("displaySkipped"));
    QVERIFY(skipped);
    window.startAcquisition();

    for (const std::uint64_t sourceSequence : { 1U, 100U }) {
        auto frame = std::make_shared<SpectrumFrame>();
        frame->metadata.sequence = sourceSequence;
        frame->metadata.binCount = 2;
        frame->bins = { -10.0F, -20.0F };
        QVERIFY(observer->deliver(frame));
        QVERIFY(QMetaObject::invokeMethod(&window, "refreshDisplay"));
    }
    QVERIFY(QMetaObject::invokeMethod(&window, "refreshStatistics"));
    QCOMPARE(skipped->text(), QStringLiteral("0 / 2"));
}

void MainWindowTests::singleAcquisitionDisplaysExactlyOneSequence()
{
    MainWindow window(std::make_unique<SimulatedSpectrumSource>(), nullptr, false);
    auto* plot = window.findChild<SpectrumPlotWidget*>(QStringLiteral("spectrumPlot"));
    QVERIFY(plot);
    window.singleAcquisition();
    QTRY_VERIFY_WITH_TIMEOUT(plot->frame() != nullptr, 1000);
    const std::uint64_t sequence = plot->frame()->metadata.sequence;
    QTest::qWait(100);
    QCOMPARE(plot->frame()->metadata.sequence, sequence);
    QCOMPARE(sequence, std::uint64_t(1));
}

void MainWindowTests::fullScreenStateUpdatesButtonText()
{
    MainWindow window(std::make_unique<SimulatedSpectrumSource>(), nullptr, false);
    auto* button = window.findChild<QPushButton*>(QStringLiteral("fullScreenButton"));
    QVERIFY(button);
    window.showFullScreen();
    QTRY_COMPARE_WITH_TIMEOUT(button->text(), QStringLiteral("退出全屏"), 500);
    window.showNormal();
    QTRY_COMPARE_WITH_TIMEOUT(button->text(), QStringLiteral("进入全屏"), 500);
}

void MainWindowTests::responsiveLayoutAdaptsAcrossWidths()
{
    MainWindow window(std::make_unique<SimulatedSpectrumSource>(), nullptr, false);
    window.show();
    QTest::qWait(20);

    auto* splitter = window.findChild<QSplitter*>(QStringLiteral("mainSplitter"));
    auto* panel = window.findChild<QWidget*>(QStringLiteral("controlPanel"));
    QVERIFY(splitter);
    QVERIFY(panel);

    window.resize(2560, 1440);
    QTRY_COMPARE_WITH_TIMEOUT(splitter->orientation(), Qt::Horizontal, 500);
    QTRY_VERIFY_WITH_TIMEOUT(panel->width() >= 300 && panel->width() <= 400, 500);
    QVERIFY(splitter->widget(0)->width() > panel->width() * 4);

    const auto wideForms = panel->findChildren<QFormLayout*>();
    QVERIFY(!wideForms.isEmpty());
    for (const QFormLayout* form : wideForms) {
        QCOMPARE(form->rowWrapPolicy(), QFormLayout::WrapLongRows);
    }

    window.resize(1000, 1200);
    QTRY_COMPARE_WITH_TIMEOUT(splitter->orientation(), Qt::Vertical, 500);
    for (const QFormLayout* form : panel->findChildren<QFormLayout*>()) {
        QCOMPARE(form->rowWrapPolicy(), QFormLayout::WrapAllRows);
    }

    window.resize(2560, 1440);
    QTRY_COMPARE_WITH_TIMEOUT(splitter->orientation(), Qt::Horizontal, 500);
    for (const QFormLayout* form : panel->findChildren<QFormLayout*>()) {
        QCOMPARE(form->rowWrapPolicy(), QFormLayout::WrapLongRows);
    }
}

void MainWindowTests::fullHdRasterEndToEndPerformance()
{
    MainWindow window(std::make_unique<SimulatedSpectrumSource>(), nullptr, false);
    window.resize(1920, 1080);
    window.show();
    auto* plot = window.findChild<SpectrumPlotWidget*>(QStringLiteral("spectrumPlot"));
    auto* latencyP95 = window.findChild<QLabel*>(QStringLiteral("latencyP95"));
    QVERIFY(plot && latencyP95);
    window.startAcquisition();
    QTRY_VERIFY_WITH_TIMEOUT(plot->frame() != nullptr, 1000);

    QElapsedTimer timer;
    timer.start();
    std::uint64_t lastSequence = plot->frame()->metadata.sequence;
    int distinctDisplayFrames = 0;
    while (timer.elapsed() < 2000) {
        QTest::qWait(5);
        const auto frame = plot->frame();
        if (frame && frame->metadata.sequence != lastSequence) {
            lastSequence = frame->metadata.sequence;
            ++distinctDisplayFrames;
        }
    }
    window.stopAcquisition();

    const double viewFps = static_cast<double>(distinctDisplayFrames) * 1000.0
        / static_cast<double>(timer.elapsed());
    QVERIFY2(viewFps >= 30.0, "Full-HD end-to-end display fell below 30 FPS");
    QVERIFY2(plot->lastPaintMilliseconds() < 100.0,
             "Full-HD CPU Raster paint is unexpectedly slow");
    bool latencyOk = false;
    const double latency = latencyP95->text().left(
        latencyP95->text().size() - 3).toDouble(&latencyOk);
    QVERIFY(latencyOk);
    qInfo().nospace() << "MainWindow 1920x1080 Raster: view=" << viewFps
                      << " FPS, last paint=" << plot->lastPaintMilliseconds()
                      << " ms, painted-visible latency P95=" << latency << " ms";
    QVERIFY2(latency < 150.0,
             "Full-HD continuous visible latency P95 exceeded 150 ms");
}

void MainWindowTests::simulatorControlsUpdateInjectedSource()
{
    auto source = std::make_unique<SimulatedSpectrumSource>();
    auto* sourceObserver = source.get();
    MainWindow window(std::move(source), nullptr, false);
    auto* enabled = window.findChild<QCheckBox*>(QStringLiteral("tone1Enabled"));
    auto* frequency = window.findChild<QDoubleSpinBox*>(QStringLiteral("tone1FrequencyMHz"));
    auto* amplitude = window.findChild<QDoubleSpinBox*>(QStringLiteral("tone1AmplitudeDbfs"));
    auto* sweepDirection = window.findChild<QComboBox*>(QStringLiteral("sweepDirection"));
    auto* transientDuration = window.findChild<QDoubleSpinBox*>(
        QStringLiteral("transientDurationSeconds"));
    QVERIFY(enabled && frequency && amplitude && sweepDirection && transientDuration);

    enabled->setChecked(false);
    frequency->setValue(987.5);
    amplitude->setValue(-44.0);
    sweepDirection->setCurrentIndex(sweepDirection->findData(
        static_cast<int>(SweepDirection::Down)));
    transientDuration->setValue(0.75);
    QVERIFY(QMetaObject::invokeMethod(&window, "applyNonFrequencySourceConfiguration"));
    const SimulationConfig config = sourceObserver->configuration();
    QCOMPARE(config.tones.size(), std::size_t(2));
    QVERIFY(!config.tones[0].enabled);
    QCOMPARE(config.tones[0].frequencyHz, 987.5e6);
    QCOMPARE(config.tones[0].amplitudeDbfs, -44.0F);
    QCOMPARE(static_cast<int>(config.sweepDirection),
             static_cast<int>(SweepDirection::Down));
    QCOMPARE(config.transientDurationSeconds, 0.75);
}

void MainWindowTests::nonSimulationSourceHidesSimulatorControls()
{
    MainWindow window(std::make_unique<FakeSpectrumSource>(), nullptr, false);
    QVERIFY(!window.findChild<QDoubleSpinBox*>(QStringLiteral("noiseDeviationDb")));
    QVERIFY(!window.findChild<QPushButton*>(QStringLiteral("saveScenarioButton")));
    auto* hardwareGroup = window.findChild<QWidget*>(QStringLiteral("hardwareGroup"));
    QVERIFY(hardwareGroup);
    QVERIFY(hardwareGroup->isHidden());
    window.startAcquisition();
    window.stopAcquisition();
}

void MainWindowTests::dmaHardwareControlsConfigureSource()
{
    auto source = std::make_unique<DmaSpectrumSource>();
    auto* sourceObserver = source.get();
    MainWindow window(std::move(source), nullptr, false);

    auto* hardwareGroup = window.findChild<QWidget*>(QStringLiteral("hardwareGroup"));
    auto* mode = window.findChild<QComboBox*>(QStringLiteral("dmaMode"));
    auto* cicRate = window.findChild<QSpinBox*>(QStringLiteral("cicRate"));
    auto* cicTrunc = window.findChild<QSpinBox*>(QStringLiteral("cicTrunc"));
    auto* hbLevel = window.findChild<QSpinBox*>(QStringLiteral("hbLevel"));
    auto* maxHold = window.findChild<QSpinBox*>(QStringLiteral("maxHoldFrames"));
    auto* ddsFrequency = window.findChild<FrequencySpinBox*>(
        QStringLiteral("ddsFrequencyMHz"));
    auto* center = window.findChild<FrequencySpinBox*>(
        QStringLiteral("centerFrequencyMHz"));
    auto* sampleRate = window.findChild<QLabel*>(QStringLiteral("hardwareSampleRate"));
    auto* span = window.findChild<FrequencySpinBox*>(QStringLiteral("spanMHz"));
    auto* trace = window.findChild<QComboBox*>(QStringLiteral("traceMode"));
    auto* averageCount = window.findChild<QSpinBox*>(QStringLiteral("averageCount"));
    QVERIFY(hardwareGroup && mode && cicRate && cicTrunc && hbLevel
            && maxHold && ddsFrequency && center && sampleRate
            && span && trace && averageCount);
    QVERIFY(!hardwareGroup->isHidden());
    QVERIFY(mode->isEnabled());
    QVERIFY(ddsFrequency->isEnabled());

    DmaSourceConfig defaults = sourceObserver->configuration();
    QCOMPARE(defaults.dmaMode, std::uint8_t(1U));
    QCOMPARE(defaults.cicRate, std::uint16_t(8U));
    QCOMPARE(defaults.hbLevel, std::uint8_t(2U));
    QCOMPARE(defaults.maxHoldFrames, std::uint16_t(80U));
    QVERIFY(sampleRate->text().contains(QStringLiteral("9.765625 MHz")));
    QVERIFY(!span->isEnabled());
    QVERIFY(!trace->isEnabled());
    QVERIFY(!averageCount->isEnabled());
    QVERIFY(std::abs(span->frequencyHz() - 9765625.0) < 1.0);

    const int adc0Index = mode->findData(2);
    QVERIFY(adc0Index >= 0);
    mode->setCurrentIndex(adc0Index);
    QVERIFY(!ddsFrequency->isEnabled());
    // RFADC mode now drives the RFDC NCO directly, so the centre frequency
    // stays user-editable and is clamped to the first Nyquist zone instead
    // of being locked to the IP's 1.7 GHz default.
    QCOMPARE(center->frequencyHz(), 1.0e9);
    QVERIFY(center->isEnabled());

    // The UI must program the same 48-bit NCO word that the core conversion
    // produces; otherwise the frame-header centre and the actual RF band
    // would disagree.
    center->setFrequencyHz(1.6e9);
    QVERIFY(QMetaObject::invokeMethod(&window, "applySourceConfiguration"));
    std::uint64_t expectedNcoWord = 0U;
    QVERIFY(ncoFrequencyWord(1.6e9, expectedNcoWord));
    QCOMPARE(sourceObserver->configuration().ncoFrequencyWord, expectedNcoWord);
    center->setFrequencyHz(1.0e9);

    cicRate->setValue(4);
    cicRate->setValue(2);
    QCOMPARE(cicRate->value(), 4);
    cicTrunc->setValue(40);
    hbLevel->setValue(0);
    maxHold->setValue(32);
    QVERIFY(QMetaObject::invokeMethod(&window,
                                      "applyNonFrequencySourceConfiguration"));

    auto* overlapMode = window.findChild<QComboBox*>(QStringLiteral("overlapMode"));
    auto* realtimePoi = window.findChild<QLabel*>(QStringLiteral("realtimePoiLabel"));
    QVERIFY(overlapMode && realtimePoi);
    const int ovl50Index = overlapMode->findData(2);
    QVERIFY(ovl50Index >= 0);
    overlapMode->setCurrentIndex(ovl50Index);

    const DmaSourceConfig applied = sourceObserver->configuration();
    QCOMPARE(applied.dmaMode, std::uint8_t(2U));
    QCOMPARE(applied.cicRate, std::uint16_t(4U));
    QCOMPARE(applied.cicTrunc, std::uint8_t(40U));
    QCOMPARE(applied.hbLevel, std::uint8_t(0U));
    QCOMPARE(applied.maxHoldFrames, std::uint16_t(32U));
    QCOMPARE(applied.accumulationFrames, std::uint16_t(32U));
    QCOMPARE(applied.overlapMode, std::uint8_t(2U));
    QCOMPARE(applied.binCount, std::size_t(1024U));
    QCOMPARE(applied.frameBytes, std::uint32_t(2128U));
    QCOMPARE(applied.hardwareSpanHz, std::uint64_t(78'125'000ULL));
    QVERIFY(sampleRate->text().contains(QStringLiteral("78.125 MHz")));
    QVERIFY(realtimePoi->text().contains(QStringLiteral("50%")));

    // CIC=1 is the wideband bypass: 312.5 MSPS / 2^HB (clamped to 0% overlap).
    cicRate->setValue(1);
    hbLevel->setValue(0);
    maxHold->setValue(32);
    QVERIFY(QMetaObject::invokeMethod(&window,
                                      "applyNonFrequencySourceConfiguration"));
    const DmaSourceConfig appliedWide = sourceObserver->configuration();
    QCOMPARE(appliedWide.cicRate, std::uint16_t(1U));
    QCOMPARE(appliedWide.hbLevel, std::uint8_t(0U));
    QCOMPARE(appliedWide.hardwareSpanHz, std::uint64_t(312'500'000ULL));
    QVERIFY(sampleRate->text().contains(QStringLiteral("312.5 MHz")));
    QVERIFY(realtimePoi->text().contains(QStringLiteral("0%")));
    QVERIFY(!cicTrunc->isEnabled());

    const int ddsIndex = mode->findData(1);
    QVERIFY(ddsIndex >= 0);
    mode->setCurrentIndex(ddsIndex);
    QCOMPARE(center->frequencyHz(), 1.0e9);
    QVERIFY(center->isEnabled());
}

void MainWindowTests::dmaSpanPlanDrivesHardwareAndRbw()
{
    auto source = std::make_unique<DmaSpectrumSource>();
    auto* sourceObserver = source.get();
    MainWindow window(std::move(source), nullptr, false);

    auto* spanPlan = window.findChild<QComboBox*>(QStringLiteral("spanPlan"));
    auto* rbw = window.findChild<QLabel*>(QStringLiteral("rbwLabel"));
    QVERIFY(spanPlan && rbw);
    QVERIFY(spanPlan->isEnabled());

    const int narrow = spanPlan->findData(QPoint(4, 0));
    QVERIFY(narrow >= 0);
    spanPlan->setCurrentIndex(narrow);
    QCOMPARE(sourceObserver->configuration().cicRate, std::uint16_t(4U));
    QCOMPARE(sourceObserver->configuration().hbLevel, std::uint8_t(0U));
    QCOMPARE(sourceObserver->configuration().hardwareSpanHz,
             std::uint64_t(78'125'000ULL));
    QVERIFY(rbw->text().contains(QStringLiteral("kHz")));

    const int wide = spanPlan->findData(QPoint(1, 0));
    QVERIFY(wide >= 0);
    spanPlan->setCurrentIndex(wide);
    QCOMPARE(sourceObserver->configuration().cicRate, std::uint16_t(1U));
    QCOMPARE(sourceObserver->configuration().hbLevel, std::uint8_t(0U));
    QCOMPARE(sourceObserver->configuration().hardwareSpanHz,
             std::uint64_t(312'500'000ULL));

    const int standard = spanPlan->findData(QPoint(8, 2));
    QVERIFY(standard >= 0);
    spanPlan->setCurrentIndex(standard);
    QCOMPARE(sourceObserver->configuration().hardwareSpanHz,
             std::uint64_t(9'765'625ULL));
    QVERIFY(rbw->text().contains(QStringLiteral("kHz")));
}

void MainWindowTests::dmaVariableFftAndRbwPlanConfigureHardware()
{
    auto source = std::make_unique<DmaSpectrumSource>();
    auto* sourceObserver = source.get();
    MainWindow window(std::move(source), nullptr, false);

    auto* fftSize = window.findChild<QComboBox*>(QStringLiteral("fftSize"));
    auto* rbwPlan = window.findChild<QComboBox*>(QStringLiteral("rbwPlan"));
    auto* rbw = window.findChild<QLabel*>(QStringLiteral("rbwLabel"));
    auto* sampleRate = window.findChild<QLabel*>(QStringLiteral("hardwareSampleRate"));
    auto* realtimePoi = window.findChild<QLabel*>(QStringLiteral("realtimePoiLabel"));
    QVERIFY(fftSize && rbwPlan && rbw && sampleRate && realtimePoi);

    // DMA mode exposes runtime 1024 / 4096 FFT points and enables the combo.
    QVERIFY(fftSize->isEnabled());
    QCOMPARE(fftSize->count(), 2);
    QCOMPARE(fftSize->itemData(0).toInt(), 1024);
    QCOMPARE(fftSize->itemData(1).toInt(), 4096);
    QVERIFY(rbwPlan->isEnabled());
    QCOMPARE(rbwPlan->count(), 32);

    // Default 1024-pt @ 9.765625 MHz -> RBW ~19.13 kHz, 2128 B V2 frame.
    QCOMPARE(sourceObserver->configuration().binCount, std::size_t(1024U));
    QCOMPARE(sourceObserver->configuration().frameBytes, std::uint32_t(2128U));
    const QString rbw1024 = rbw->text();
    const QString poi1024 = realtimePoi->text();

    // Switch FFT size to 4096 -> 8272 B V2 frame, 4x finer RBW, 4x longer POI pulse.
    const int idx4096 = fftSize->findData(4096);
    QVERIFY(idx4096 >= 0);
    fftSize->setCurrentIndex(idx4096);
    QCOMPARE(sourceObserver->configuration().binCount, std::size_t(4096U));
    QCOMPARE(sourceObserver->configuration().frameBytes, std::uint32_t(8272U));
    QVERIFY(sampleRate->text().contains(QStringLiteral("4096")));
    QVERIFY(rbw->text() != rbw1024);
    QVERIFY(realtimePoi->text() != poi1024);

    // Selecting the finest RBW plan drives (4096, CIC=8192, HB=2).
    rbwPlan->setCurrentIndex(0);
    const DmaSourceConfig finest = sourceObserver->configuration();
    QCOMPARE(finest.binCount, std::size_t(4096U));
    QCOMPARE(finest.frameBytes, std::uint32_t(8272U));
    QCOMPARE(finest.cicRate, std::uint16_t(8192U));
    QCOMPARE(finest.hbLevel, std::uint8_t(2U));

    // Selecting the widest/coarsest RBW plan drives (1024, CIC=1, HB=0).
    rbwPlan->setCurrentIndex(rbwPlan->count() - 1);
    const DmaSourceConfig coarsest = sourceObserver->configuration();
    QCOMPARE(coarsest.binCount, std::size_t(1024U));
    QCOMPARE(coarsest.frameBytes, std::uint32_t(2128U));
    QCOMPARE(coarsest.cicRate, std::uint16_t(1U));
    QCOMPARE(coarsest.hbLevel, std::uint8_t(0U));
}

void MainWindowTests::dmaAutoCicTruncAndGainZeroingTrackSpanPlans()
{
    auto source = std::make_unique<DmaSpectrumSource>();
    auto* sourceObserver = source.get();
    MainWindow window(std::move(source), nullptr, false);

    auto* spanPlan = window.findChild<QComboBox*>(QStringLiteral("spanPlan"));
    auto* cicTrunc = window.findChild<QSpinBox*>(QStringLiteral("cicTrunc"));
    QVERIFY(spanPlan && cicTrunc);

    // 4.88 MHz (CIC=16, HB=2) -> auto cicTrunc = 36, 0 dB gain delta.
    const int idx16 = spanPlan->findData(QPoint(16, 2));
    QVERIFY(idx16 >= 0);
    spanPlan->setCurrentIndex(idx16);
    QCOMPARE(cicTrunc->value(), 36);
    QCOMPARE(sourceObserver->configuration().cicTrunc, std::uint8_t(36U));
    QCOMPARE(sourceObserver->configuration().calibrationOffsetQ16_16,
             kPlDefaultCalibrationOffsetQ16_16);

    // 9.54 kHz (CIC=8192, HB=2) -> auto cicTrunc clamps at 80, 0x118 cancels +6.02 dB residual.
    const int idx8192 = spanPlan->findData(QPoint(8192, 2));
    QVERIFY(idx8192 >= 0);
    spanPlan->setCurrentIndex(idx8192);
    QCOMPARE(cicTrunc->value(), 80);
    QCOMPARE(sourceObserver->configuration().cicTrunc, std::uint8_t(80U));
    const double cal8192Db =
        static_cast<double>(sourceObserver->configuration().calibrationOffsetQ16_16) / 65536.0;
    QVERIFY(std::abs(cal8192Db - (-190.0 - 6.0206)) < 0.01);

    // 312.5 MHz (CIC=1, HB=0) bypass -> 0x118 cancels +6.02 dB bypass step.
    const int idx1 = spanPlan->findData(QPoint(1, 0));
    QVERIFY(idx1 >= 0);
    spanPlan->setCurrentIndex(idx1);
    const double calBypassDb =
        static_cast<double>(sourceObserver->configuration().calibrationOffsetQ16_16) / 65536.0;
    QVERIFY(std::abs(calBypassDb - (-190.0 - 6.0206)) < 0.01);
}

void MainWindowTests::amplitudeUnitSwitchesSuffixes()
{
    MainWindow window(std::make_unique<SimulatedSpectrumSource>(), nullptr, false);
    auto* unitCombo = window.findChild<QComboBox*>(QStringLiteral("amplitudeUnit"));
    auto* refSpin = window.findChild<QDoubleSpinBox*>(QStringLiteral("referenceLevel"));
    auto* botSpin = window.findChild<QDoubleSpinBox*>(QStringLiteral("bottomLevel"));
    auto* calBtn = window.findChild<QPushButton*>(QStringLiteral("calibrationButton"));
    QVERIFY(unitCombo && refSpin && botSpin && calBtn);

    const int dbmIdx = unitCombo->findData(static_cast<int>(AmplitudeUnit::Dbm));
    QVERIFY(dbmIdx >= 0);
    unitCombo->setCurrentIndex(dbmIdx);
    QVERIFY(refSpin->suffix().contains(QStringLiteral("dBm")));
    QVERIFY(botSpin->suffix().contains(QStringLiteral("dBm")));

    const int dbfsIdx = unitCombo->findData(static_cast<int>(AmplitudeUnit::Dbfs));
    QVERIFY(dbfsIdx >= 0);
    unitCombo->setCurrentIndex(dbfsIdx);
    QVERIFY(refSpin->suffix().contains(QStringLiteral("dBFS")));
}

void MainWindowTests::dmaParameterEditsApplyWithoutManualCommit()
{
    auto source = std::make_unique<DmaSpectrumSource>();
    auto* sourceObserver = source.get();
    MainWindow window(std::move(source), nullptr, false);

    auto* center = window.findChild<FrequencySpinBox*>(
        QStringLiteral("centerFrequencyMHz"));
    auto* span = window.findChild<FrequencySpinBox*>(QStringLiteral("spanMHz"));
    auto* dds = window.findChild<FrequencySpinBox*>(
        QStringLiteral("ddsFrequencyMHz"));
    auto* cicRate = window.findChild<QSpinBox*>(QStringLiteral("cicRate"));
    auto* hbLevel = window.findChild<QSpinBox*>(QStringLiteral("hbLevel"));
    auto* maxHold = window.findChild<QSpinBox*>(
        QStringLiteral("maxHoldFrames"));
    QVERIFY(center && span && dds && cicRate && hbLevel && maxHold);

    center->setFrequencyHz(2.4e9);
    span->setFrequencyHz(50.0e6);
    dds->setFrequencyHz(3.0e6);
    cicRate->setValue(16);
    hbLevel->setValue(3);
    maxHold->setValue(32);

    const DmaSourceConfig applied = sourceObserver->configuration();
    QCOMPARE(applied.centerFrequencyHz, 2.4e9);
    QCOMPARE(applied.spanHz, static_cast<double>(applied.hardwareSpanHz));
    QCOMPARE(applied.ddsFrequencyHz, 3.0e6);
    QCOMPARE(applied.cicRate, std::uint16_t(16U));
    QCOMPARE(applied.hbLevel, std::uint8_t(3U));
    QCOMPARE(applied.maxHoldFrames, std::uint16_t(32U));
    QCOMPARE(applied.accumulationFrames, std::uint16_t(32U));
    QCOMPARE(applied.hardwareSpanHz, std::uint64_t(2'441'406ULL));
}

void MainWindowTests::initialScenarioPopulatesControlsAndSource()
{
    auto source = std::make_unique<SimulatedSpectrumSource>();
    auto* sourceObserver = source.get();
    SimulationConfig scenario;
    scenario.binCount = 32768;
    scenario.frameRate = 777.0;
    scenario.unthrottled = true;
    scenario.centerFrequencyHz = 2.4e9;
    scenario.spanHz = 80.0e6;
    scenario.noiseFloorDbfs = -125.0F;
    scenario.noiseDeviationDb = 0.75F;
    scenario.randomSeed = 12345U;
    scenario.tones = {
        ToneConfig { true, 2.39e9, -30.0F, 4.5e6 },
        ToneConfig { false, 2.42e9, -15.0F, 6.5e6 }
    };
    scenario.sweepEnabled = true;
    scenario.sweepStartHz = 2.37e9;
    scenario.sweepStopHz = 2.43e9;
    scenario.sweepDirection = SweepDirection::PingPong;
    scenario.sweepPeriodSeconds = 7.0;
    scenario.transientDurationSeconds = 0.4;

    MainWindow window(std::move(source), nullptr, false, &scenario);
    const SimulationConfig applied = sourceObserver->configuration();
    QCOMPARE(applied.binCount, scenario.binCount);
    QCOMPARE(applied.randomSeed, scenario.randomSeed);
    QCOMPARE(applied.unthrottled, true);
    QCOMPARE(applied.tones.size(), std::size_t(2));
    QCOMPARE(applied.tones[0].widthHz, 4.5e6);
    QCOMPARE(applied.sweepStartHz, scenario.sweepStartHz);
    QCOMPARE(applied.sweepStopHz, scenario.sweepStopHz);

    auto* unthrottled = window.findChild<QCheckBox*>(QStringLiteral("unthrottled"));
    auto* frameRate = window.findChild<QDoubleSpinBox*>(QStringLiteral("sourceFrameRate"));
    auto* sweepStart = window.findChild<QDoubleSpinBox*>(
        QStringLiteral("sweepStartFrequencyMHz"));
    auto* toneWidth = window.findChild<QDoubleSpinBox*>(QStringLiteral("tone1WidthMHz"));
    QVERIFY(unthrottled && sweepStart && toneWidth);
    QVERIFY(window.findChild<QPushButton*>(QStringLiteral("saveScenarioButton")));
    QVERIFY(unthrottled->isChecked());
    if (frameRate) {
        QVERIFY(!frameRate->isEnabled());
    }
    QCOMPARE(sweepStart->value(), 2370.0);
    QCOMPARE(toneWidth->value(), 4.5);
}

void MainWindowTests::invalidSweepOffsetsAreCorrected()
{
    auto source = std::make_unique<SimulatedSpectrumSource>();
    auto* sourceObserver = source.get();
    MainWindow window(std::move(source), nullptr, false);
    auto* sweepStart = window.findChild<QDoubleSpinBox*>(
        QStringLiteral("sweepStartFrequencyMHz"));
    auto* sweepStop = window.findChild<QDoubleSpinBox*>(
        QStringLiteral("sweepStopFrequencyMHz"));
    QVERIFY(sweepStart && sweepStop);

    sweepStart->setValue(1050.0);
    sweepStop->setValue(950.0);
    QVERIFY(QMetaObject::invokeMethod(&window,
                                      "applyNonFrequencySourceConfiguration"));
    QVERIFY(sweepStop->value() > sweepStart->value());
    const SimulationConfig config = sourceObserver->configuration();
    QVERIFY(config.sweepStopHz > config.sweepStartHz);
}

void MainWindowTests::markerControlsSupportFourMarkersAndDelta()
{
    MainWindow window(std::make_unique<SimulatedSpectrumSource>(), nullptr, false);
    window.resize(1440, 860);
    window.show();
    auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("mainTabWidget"));
    auto* plot = window.findChild<SpectrumPlotWidget*>(QStringLiteral("spectrumPlot"));
    auto* active = window.findChild<QComboBox*>(QStringLiteral("activeMarker"));
    auto* threshold = window.findChild<QDoubleSpinBox*>(QStringLiteral("peakThreshold"));
    auto* markerEnabled = window.findChild<QCheckBox*>(QStringLiteral("markerEnabled"));
    auto* markerFreq = window.findChild<FrequencySpinBox*>(QStringLiteral("markerFrequencyMHz"));
    auto* markerTable = window.findChild<QTableWidget*>(QStringLiteral("markerTable"));
    auto* deltaTable = window.findChild<QTableWidget*>(QStringLiteral("deltaTable"));
    auto* markerLabel = window.findChild<QLabel*>(QStringLiteral("markerLabel"));
    auto* deltaLabel = window.findChild<QLabel*>(QStringLiteral("activeMarkerDeltaLabel"));
    auto* mToCf = window.findChild<QPushButton*>(QStringLiteral("markerToCenterButton"));
    auto* center = window.findChild<FrequencySpinBox*>(QStringLiteral("centerFrequencyMHz"));

    QVERIFY(plot && tabs && active && threshold && markerEnabled && markerFreq
            && markerTable && deltaTable && markerLabel && deltaLabel && mToCf
            && center);
    tabs->setCurrentIndex(3);
    QTest::qWait(100);
    QCoreApplication::processEvents();
    QCOMPARE(active->count(), 4);
    QCOMPARE(markerTable->rowCount(), 4);
    QCOMPARE(markerTable->columnCount(), 3);
    QCOMPARE(deltaTable->rowCount(), 3);
    QCOMPARE(deltaTable->columnCount(), 3);

    window.singleAcquisition();
    QTRY_VERIFY_WITH_TIMEOUT(plot->frame() != nullptr, 1000);
    threshold->setValue(-180.0);

    // M1 Peak Search
    active->setCurrentIndex(0);
    plot->peakSearch();
    QVERIFY(plot->markerBin(0).has_value());

    // M2 Peak Search & Next Peak
    active->setCurrentIndex(1);
    plot->peakSearch();
    plot->nextPeak();
    QVERIFY(plot->markerBin(1).has_value());
    QVERIFY(plot->markerBin(0).has_value());

    // Delta measurement is automatically valid without any checkbox
    QVERIFY(plot->deltaMarkerMeasurement().valid);
    QVERIFY(deltaLabel->text().contains(QStringLiteral("Δ(M2 - M1)")));
    QVERIFY(!deltaLabel->wordWrap());
    for (const QString& line : deltaLabel->text().split(QLatin1Char('\n'))) {
        if (line.contains(QStringLiteral("ΔA"))) {
            QVERIFY(line.contains(QStringLiteral("dB")));
        }
    }
    QVERIFY(markerTable->item(1, 1)->text().contains(QStringLiteral("MHz"))
            || markerTable->item(1, 1)->text().contains(QStringLiteral("GHz")));
    QVERIFY(markerTable->item(1, 2)->text().contains(QStringLiteral("dBFS")));
    QVERIFY(deltaTable->item(0, 1)->text() != QStringLiteral("--"));
    QVERIFY(markerTable->item(1, 1)->text().size() <= 12);
    QVERIFY(deltaTable->item(0, 1)->text().size() <= 12);
    QCoreApplication::processEvents();
    for (int column = 1; column < 3; ++column) {
        QVERIFY(std::abs(markerTable->columnWidth(0)
                         - markerTable->columnWidth(column)) <= 1);
        QVERIFY(std::abs(deltaTable->columnWidth(0)
                         - deltaTable->columnWidth(column)) <= 1);
    }
    const QFontMetrics markerMetrics(markerTable->font());
    const QFontMetrics deltaMetrics(deltaTable->font());
    for (int row = 0; row < markerTable->rowCount(); ++row) {
        for (int column = 0; column < markerTable->columnCount(); ++column) {
            const auto* item = markerTable->item(row, column);
            QVERIFY(item);
            QVERIFY2(markerMetrics.horizontalAdvance(item->text()) + 8
                         <= markerTable->columnWidth(column),
                     qPrintable(item->text()));
        }
    }
    for (int row = 0; row < deltaTable->rowCount(); ++row) {
        for (int column = 0; column < deltaTable->columnCount(); ++column) {
            const auto* item = deltaTable->item(row, column);
            QVERIFY(item);
            QVERIFY2(deltaMetrics.horizontalAdvance(item->text()) + 8
                         <= deltaTable->columnWidth(column),
                     qPrintable(item->text()));
        }
    }

    // Test Marker -> Center Frequency (M->CF)
    const double m2Freq = plot->markerMeasurement(1).frequencyHz;
    mToCf->click();
    QCOMPARE(center->frequencyHz(), m2Freq);
}

void MainWindowTests::canvasSingleClickDoesNotPlaceMarkers()
{
    MainWindow window(std::make_unique<SimulatedSpectrumSource>(), nullptr, false);
    auto* plot = window.findChild<SpectrumPlotWidget*>(QStringLiteral("spectrumPlot"));
    QVERIFY(plot);

    window.singleAcquisition();
    QTRY_VERIFY_WITH_TIMEOUT(plot->frame() != nullptr, 1000);
    plot->clearAllMarkers();
    for (std::size_t i = 0; i < kSpectrumMarkerCount; ++i) {
        QVERIFY(!plot->markerBin(i).has_value());
    }

    // Single click on canvas center
    const QPoint centerPoint = plot->rect().center();
    QTest::mouseClick(plot, Qt::LeftButton, Qt::NoModifier, centerPoint);

    // Verify canvas click did NOT create/trigger any marker
    for (std::size_t i = 0; i < kSpectrumMarkerCount; ++i) {
        QVERIFY(!plot->markerBin(i).has_value());
    }

    // Now enable M1 through API / Peak Search
    plot->peakSearch();
    QVERIFY(plot->markerBin(0).has_value());
}

void MainWindowTests::telemetryShowsProcessingRenderAndQueueDepth()
{
    MainWindow window(std::make_unique<SimulatedSpectrumSource>(), nullptr, false);
    window.show();
    auto* processing = window.findChild<QLabel*>(QStringLiteral("processingTime"));
    auto* render = window.findChild<QLabel*>(QStringLiteral("renderTime"));
    auto* queue = window.findChild<QLabel*>(QStringLiteral("queueDepth"));
    auto* latencyP95 = window.findChild<QLabel*>(QStringLiteral("latencyP95"));
    QVERIFY(processing && render && queue && latencyP95);
    window.singleAcquisition();
    QTRY_VERIFY_WITH_TIMEOUT(latencyP95->text().endsWith(QStringLiteral(" ms")), 1000);
    QVERIFY(processing->text().endsWith(QStringLiteral(" ms")));
    QVERIFY(render->text().endsWith(QStringLiteral(" ms")));
    QCOMPARE(queue->text(), QStringLiteral("0"));
    bool latencyOk = false;
    const double latency = latencyP95->text().left(
        latencyP95->text().size() - 3).toDouble(&latencyOk);
    QVERIFY(latencyOk);
    QVERIFY2(latency < 150.0, "single-frame visible latency P95 exceeded 150 ms");
}

void MainWindowTests::renderModeAndDisplayRefreshRateAreConfigurable()
{
    MainWindow window(std::make_unique<SimulatedSpectrumSource>(), nullptr, false);
    auto* plot = window.findChild<SpectrumPlotWidget*>(QStringLiteral("spectrumPlot"));
    QVERIFY(plot);
    QCOMPARE(window.displayRefreshRate(), 100);

    window.setDisplayRefreshRate(30);
    QCOMPARE(window.displayRefreshRate(), 30);
    window.setDisplayRefreshRate(60);
    QCOMPARE(window.displayRefreshRate(), 60);

    QVERIFY(window.setSpectrumRenderMode(QStringLiteral("direct")));
    QCOMPARE(window.spectrumRenderMode(), QStringLiteral("direct"));
    QCOMPARE(plot->renderMode(), SpectrumPlotWidget::RenderMode::Direct);

    QVERIFY(!window.setSpectrumRenderMode(QStringLiteral("unsupported")));
    QCOMPARE(plot->renderMode(), SpectrumPlotWidget::RenderMode::Direct);

    QVERIFY(window.setSpectrumRenderMode(QStringLiteral("offscreen")));
    QCOMPARE(window.spectrumRenderMode(), QStringLiteral("offscreen"));
    QCOMPARE(plot->renderMode(), SpectrumPlotWidget::RenderMode::Offscreen);

    window.setRenderDiagnosticsEnabled(true);
    QVERIFY(window.renderDiagnosticsEnabled());
    window.setRenderDiagnosticsEnabled(false);
    QVERIFY(!window.renderDiagnosticsEnabled());

    QCOMPARE(window.renderBenchmarkMode(), QStringLiteral("off"));
    QVERIFY(!window.setRenderBenchmarkMode(QStringLiteral("unsupported")));
    QCOMPARE(window.renderBenchmarkMode(), QStringLiteral("off"));
    QVERIFY(window.setRenderBenchmarkMode(QStringLiteral("static")));
    QCOMPARE(window.renderBenchmarkMode(), QStringLiteral("static"));
    QVERIFY(window.setRenderBenchmarkMode(QStringLiteral("trace")));
    QCOMPARE(window.renderBenchmarkMode(), QStringLiteral("trace"));
    QVERIFY(QMetaObject::invokeMethod(&window, "refreshDisplay"));
    QVERIFY(plot->frame() != nullptr);
    const std::uint64_t firstBenchmarkSequence = plot->frame()->metadata.sequence;
    QVERIFY(QMetaObject::invokeMethod(&window, "refreshDisplay"));
    QVERIFY(plot->frame()->metadata.sequence > firstBenchmarkSequence);
    QVERIFY(window.setRenderBenchmarkMode(QStringLiteral("static")));
    QVERIFY(QMetaObject::invokeMethod(&window, "refreshDisplay"));
    const std::uint64_t staticBenchmarkSequence = plot->frame()->metadata.sequence;
    QVERIFY(QMetaObject::invokeMethod(&window, "refreshDisplay"));
    QCOMPARE(plot->frame()->metadata.sequence, staticBenchmarkSequence);
    QVERIFY(window.setRenderBenchmarkMode(QStringLiteral("waterfall")));
    QCOMPARE(window.renderBenchmarkMode(), QStringLiteral("waterfall"));
    QVERIFY(window.setRenderBenchmarkMode(QStringLiteral("mixed")));
    QCOMPARE(window.renderBenchmarkMode(), QStringLiteral("mixed"));
    QVERIFY(window.setRenderBenchmarkMode(QStringLiteral("off")));
    QCOMPARE(window.renderBenchmarkMode(), QStringLiteral("off"));
}

void MainWindowTests::unfocusedInputsIgnoreMouseWheelToPreventAccidentalChanges()
{
    MainWindow window(std::make_unique<SimulatedSpectrumSource>(), nullptr, false);
    window.show();
    auto* centerSpin = window.findChild<QDoubleSpinBox*>(QStringLiteral("centerFrequencyMHz"));
    auto* fftCombo = window.findChild<QComboBox*>(QStringLiteral("fftSize"));
    QVERIFY(centerSpin && fftCombo);

    window.setFocus();
    QVERIFY(!centerSpin->hasFocus());
    QVERIFY(!fftCombo->hasFocus());

    const double initialCenter = centerSpin->value();
    const int initialFftIndex = fftCombo->currentIndex();

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    QWheelEvent wheelEvent(QPointF(10, 10), QPointF(10, 10), QPoint(0, 0), QPoint(0, 120),
                           Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
#else
    QWheelEvent wheelEvent(QPoint(10, 10), 120, Qt::NoButton, Qt::NoModifier);
#endif

    // 1. Unfocused spinbox in main window ignores wheel
    QApplication::sendEvent(centerSpin, &wheelEvent);
    QCOMPARE(centerSpin->value(), initialCenter);

    // 2. Unfocused combobox in main window ignores wheel
    QApplication::sendEvent(fftCombo, &wheelEvent);
    QCOMPARE(fftCombo->currentIndex(), initialFftIndex);
}

void MainWindowTests::frequencySpinBoxSeparatesValueAndUnitWithAutoScaling()
{
    FrequencySpinBox spin;
    spin.setFrequencyRangeHz(0.0, 20.0e9);

    // Initial default in MHz
    spin.setFrequencyHz(1000.0e6);
    QCOMPARE(spin.value(), 1000.0);
    QCOMPARE(spin.unit(), FrequencySpinBox::Unit::MHz);
    QCOMPARE(spin.unitComboBox()->currentText(), QStringLiteral("MHz"));

    // Changing dropdown to GHz preserves physical frequency and changes value to 1.0
    spin.setUnit(FrequencySpinBox::Unit::GHz);
    QCOMPARE(spin.unit(), FrequencySpinBox::Unit::GHz);
    QCOMPARE(spin.value(), 1.0);
    QCOMPARE(spin.frequencyHz(), 1000.0e6);

    QSignalSpy editSpy(&spin, &QDoubleSpinBox::editingFinished);
    QSignalSpy frequencySpy(&spin, &FrequencySpinBox::frequencyChanged);
    spin.unitComboBox()->setCurrentIndex(
        static_cast<int>(FrequencySpinBox::Unit::MHz));
    QCOMPARE(editSpy.count(), 0);
    QCOMPARE(frequencySpy.count(), 0);

    // Compound widget layout test
    QWidget* compound = spin.createCompoundWidget();
    QVERIFY(compound);
    QVERIFY(spin.parentWidget() == compound);
    QVERIFY(spin.unitComboBox()->parentWidget() == compound);
}

void MainWindowTests::frequencySpinBoxStepsDownFromKhzToHzBelowOneKilohertz()
{
    FrequencySpinBox spin;
    spin.setFrequencyRangeHz(0.0, 20.0e9);

    // Set to 5 kHz
    spin.setFrequencyHz(5.0e3);
    QCOMPARE(spin.unit(), FrequencySpinBox::Unit::kHz);
    QCOMPARE(spin.value(), 5.0);
    QCOMPARE(spin.unitComboBox()->currentText(), QStringLiteral("kHz"));

    // Step down 1: 5 kHz -> 4 kHz
    spin.stepBy(-1);
    QCOMPARE(spin.unit(), FrequencySpinBox::Unit::kHz);
    QCOMPARE(spin.value(), 4.0);

    // Step down 2: 4 kHz -> 3 kHz
    spin.stepBy(-1);
    QCOMPARE(spin.unit(), FrequencySpinBox::Unit::kHz);
    QCOMPARE(spin.value(), 3.0);

    // Step down 3: 3 kHz -> 2 kHz
    spin.stepBy(-1);
    QCOMPARE(spin.unit(), FrequencySpinBox::Unit::kHz);
    QCOMPARE(spin.value(), 2.0);

    // Step down 4: 2 kHz -> 1 kHz
    spin.stepBy(-1);
    QCOMPARE(spin.unit(), FrequencySpinBox::Unit::kHz);
    QCOMPARE(spin.value(), 1.0);

    // Step down 5: When decreasing below 1 kHz, unit automatically switches to Hz and value starts from 1000 downwards (999 Hz)
    spin.stepBy(-1);
    QCOMPARE(spin.unit(), FrequencySpinBox::Unit::Hz);
    QCOMPARE(spin.unitComboBox()->currentText(), QStringLiteral("Hz"));
    QCOMPARE(spin.value(), 999.0);
    QCOMPARE(spin.frequencyHz(), 999.0);

    // Continue decreasing in Hz
    spin.stepBy(-1);
    QCOMPARE(spin.unit(), FrequencySpinBox::Unit::Hz);
    QCOMPARE(spin.value(), 998.0);
    QCOMPARE(spin.frequencyHz(), 998.0);

    // Step up back to 1000 Hz: auto-switches back to kHz (1.000 kHz)
    spin.stepBy(1); // 999 Hz
    QCOMPARE(spin.value(), 999.0);
    spin.stepBy(1); // 1000 Hz -> switches to kHz
    QCOMPARE(spin.unit(), FrequencySpinBox::Unit::kHz);
    QCOMPARE(spin.unitComboBox()->currentText(), QStringLiteral("kHz"));
    QCOMPARE(spin.value(), 1.0);

    // Also test MHz to kHz boundary: at 1.0 MHz, step down becomes 999.0 kHz
    spin.setFrequencyHz(1.0e6);
    QCOMPARE(spin.unit(), FrequencySpinBox::Unit::MHz);
    QCOMPARE(spin.value(), 1.0);
    spin.stepBy(-1);
    QCOMPARE(spin.unit(), FrequencySpinBox::Unit::kHz);
    QCOMPARE(spin.unitComboBox()->currentText(), QStringLiteral("kHz"));
    QCOMPARE(spin.value(), 999.0);

    // Also test GHz to MHz boundary: at 1.0 GHz, step down becomes 999.0 MHz
    spin.setUnit(FrequencySpinBox::Unit::GHz);
    spin.setValue(1.0);
    QCOMPARE(spin.unit(), FrequencySpinBox::Unit::GHz);
    QCOMPARE(spin.value(), 1.0);
    spin.stepBy(-1);
    QCOMPARE(spin.unit(), FrequencySpinBox::Unit::MHz);
    QCOMPARE(spin.unitComboBox()->currentText(), QStringLiteral("MHz"));
    QCOMPARE(spin.value(), 999.0);
}

void MainWindowTests::instrumentMenusExposeExistingWorkflows()
{
    MainWindow window(std::make_unique<SimulatedSpectrumSource>(), nullptr, false);
    auto* bar = window.menuBar();
    QVERIFY(bar);

    const auto findMenu = [bar](const QString& title) -> QMenu* {
        for (QAction* action : bar->actions()) {
            if (action->text().contains(title)) {
                return action->menu();
            }
        }
        return nullptr;
    };
    for (const QString& title : { QStringLiteral("文件"),
                                  QStringLiteral("采集"),
                                  QStringLiteral("设置"),
                                  QStringLiteral("轨迹"),
                                  QStringLiteral("标记"),
                                  QStringLiteral("显示"),
                                  QStringLiteral("工具"),
                                  QStringLiteral("帮助") }) {
        QVERIFY2(findMenu(title) != nullptr, qPrintable(title));
    }

    auto* acquisitionToggle = window.findChild<QAction*>(
        QStringLiteral("actionAcquisitionToggle"));
    auto* pauseResume = window.findChild<QAction*>(
        QStringLiteral("actionAcquisitionPause"));
    auto* singleAcquisition = window.findChild<QAction*>(
        QStringLiteral("actionAcquisitionSingle"));
    auto* autoRange = window.findChild<QAction*>(QStringLiteral("actionAutoRange"));
    auto* resetRange = window.findChild<QAction*>(
        QStringLiteral("actionResetFrequencyRange"));
    auto* peakSearch = window.findChild<QAction*>(QStringLiteral("actionPeakSearch"));
    auto* hardwareDialog = window.findChild<QAction*>(
        QStringLiteral("actionHardwareDialog"));
    QVERIFY(acquisitionToggle && pauseResume && singleAcquisition && autoRange
            && resetRange && peakSearch && hardwareDialog);
    QCOMPARE(acquisitionToggle->shortcut(), QKeySequence(Qt::Key_Space));
    QCOMPARE(pauseResume->shortcut(), QKeySequence(Qt::Key_F8));
    QCOMPARE(singleAcquisition->shortcut(), QKeySequence(Qt::Key_F7));
    QCOMPARE(autoRange->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_R));
    QCOMPARE(resetRange->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_0));
    QCOMPARE(peakSearch->shortcut(), QKeySequence(Qt::Key_M));
    QVERIFY(!hardwareDialog->isEnabled());

    auto* sourceMenu = window.findChild<QMenu*>(QStringLiteral("menuSourceKind"));
    auto* bandwidthMenu = window.findChild<QMenu*>(
        QStringLiteral("menuAnalysisBandwidth"));
    QVERIFY(sourceMenu && bandwidthMenu);
    QCOMPARE(sourceMenu->actions().size(), 3);
    QCOMPARE(bandwidthMenu->actions().size(), 16);
    QVERIFY(!bandwidthMenu->menuAction()->isEnabled());

    auto* traceCombo = window.findChild<QComboBox*>(QStringLiteral("traceMode"));
    auto* maxHoldAction = window.findChild<QAction*>(QStringLiteral("actionTraceMode2"));
    QVERIFY(traceCombo && maxHoldAction);
    maxHoldAction->trigger();
    QCOMPARE(traceCombo->currentData().toInt(), 2);
    QVERIFY(maxHoldAction->isChecked());
    traceCombo->setCurrentIndex(traceCombo->findData(0));
    QCoreApplication::processEvents();
    QVERIFY(window.findChild<QAction*>(QStringLiteral("actionTraceMode0"))->isChecked());

    auto* activeMarkerCombo = window.findChild<QComboBox*>(
        QStringLiteral("activeMarker"));
    auto* markerM2Action = window.findChild<QAction*>(
        QStringLiteral("actionActiveMarkerM2"));
    QVERIFY(activeMarkerCombo && markerM2Action);
    markerM2Action->trigger();
    QCOMPARE(activeMarkerCombo->currentIndex(), 1);
    QVERIFY(markerM2Action->isChecked());
}

void MainWindowTests::displayMenuProvidesThemesTraceColorsLineWidthAndGrid()
{
    MainWindow window(std::make_unique<SimulatedSpectrumSource>(), nullptr, false);
    auto* bar = window.menuBar();
    QVERIFY(bar);

    QMenu* displayMenu = nullptr;
    for (auto* action : bar->actions()) {
        if (action->text().contains(QStringLiteral("显示"))) {
            displayMenu = action->menu();
            break;
        }
    }
    QVERIFY2(displayMenu != nullptr, "Display menu '显示 (&D)' must be present on the top menu bar");

    // Check submenus and actions within displayMenu
    bool foundViewMode = false;
    bool foundThemes = false;
    bool foundTraceColors = false;
    bool foundLineWidth = false;
    bool foundGrid = false;
    bool foundColormap = false;

    for (auto* action : displayMenu->actions()) {
        const QString text = action->text();
        if (text.contains(QStringLiteral("视图模式"))) {
            foundViewMode = true;
            QVERIFY(action->menu());
            QCOMPARE(action->menu()->actions().size(), 3);
        } else if (text.contains(QStringLiteral("绘图区主题"))) {
            foundThemes = true;
            QVERIFY(action->menu());
            QVERIFY(action->menu()->actions().size() >= 5);
        } else if (text.contains(QStringLiteral("曲线颜色"))) {
            foundTraceColors = true;
            QVERIFY(action->menu());
            QVERIFY(action->menu()->actions().size() >= 7);
        } else if (text.contains(QStringLiteral("曲线线宽"))) {
            foundLineWidth = true;
            QVERIFY(action->menu());
            QCOMPARE(action->menu()->actions().size(), 4);
        } else if (text.contains(QStringLiteral("网格"))) {
            foundGrid = true;
            QVERIFY(action->isCheckable());
            QVERIFY(action->isChecked());
        } else if (text.contains(QStringLiteral("瀑布图色图"))) {
            foundColormap = true;
            QVERIFY(action->menu());
            QCOMPARE(action->menu()->actions().size(), 5);
        }
    }

    QVERIFY(foundViewMode);
    QVERIFY(foundThemes);
    QVERIFY(foundTraceColors);
    QVERIFY(foundLineWidth);
    QVERIFY(foundGrid);
    QVERIFY(foundColormap);
}

void MainWindowTests::displayAppearanceCustomizationsApplyToSpectrumPlot()
{
    MainWindow window(std::make_unique<SimulatedSpectrumSource>(), nullptr, false);
    auto* plot = window.findChild<SpectrumPlotWidget*>(QStringLiteral("spectrumPlot"));
    QVERIFY(plot);

    // 1. Theme switching
    window.setPlotTheme(2); // Deep Navy
    window.setPlotTheme(1); // Light
    window.setPlotTheme(3); // Pitch Black
    window.setPlotTheme(0); // Classic Dark

    // 2. Trace color preset switching
    window.setTraceColorPreset(1); // Cyan Blue
    window.setTraceColorPreset(4); // Industrial Orange
    window.setTraceColorPreset(0); // Emerald Green

    // 3. Line width switching
    window.setTraceLineWidth(3);
    window.setTraceLineWidth(1);

    // 4. Grid visibility toggling
    window.setGridVisible(false);
    window.setGridVisible(true);

    // 5. View mode switching
    window.setDisplayViewMode(0); // Spectrum Only
    QVERIFY(!plot->isHidden());
    window.setDisplayViewMode(1); // Waterfall Only
    QVERIFY(plot->isHidden());
    window.setDisplayViewMode(2); // Dual View
    QVERIFY(!plot->isHidden());
}

void MainWindowTests::enablingM2WithoutM1DoesNotHang()
{
    MainWindow window(std::make_unique<SimulatedSpectrumSource>(), nullptr, false);
    window.show();
    auto* plot = window.findChild<SpectrumPlotWidget*>(QStringLiteral("spectrumPlot"));
    auto* active = window.findChild<QComboBox*>(QStringLiteral("activeMarker"));
    auto* markerEnabled = window.findChild<QCheckBox*>(QStringLiteral("markerEnabled"));
    auto* markerFreq = window.findChild<FrequencySpinBox*>(QStringLiteral("markerFrequencyMHz"));
    auto* peakButton = window.findChild<QPushButton*>(QStringLiteral("peakButton"));
    auto* markerTable = window.findChild<QTableWidget*>(QStringLiteral("markerTable"));
    auto* deltaLabel = window.findChild<QLabel*>(QStringLiteral("activeMarkerDeltaLabel"));

    QVERIFY(plot && active && markerEnabled && markerFreq && peakButton && markerTable && deltaLabel);

    // 1. Start acquisition
    window.startAcquisition();
    QTRY_VERIFY_WITH_TIMEOUT(plot->frame() != nullptr, 1000);

    // 2. M1 is disabled initially
    QVERIFY(!plot->isMarkerEnabled(0));

    // 3. Switch active marker to M2 (index 1) directly via combo
    active->setCurrentIndex(1);
    QCOMPARE(plot->activeMarker(), 1U);
    QVERIFY(!markerEnabled->isChecked());

    // 4. Enable M2 while M1 is still NOT enabled
    markerEnabled->setChecked(true);
    QVERIFY(plot->isMarkerEnabled(1));
    QVERIFY(!plot->isMarkerEnabled(0));

    // 5. Let acquisition and render loop run for several frames
    QTest::qWait(200);

    // 6. Peak search with M2
    peakButton->click();
    QTest::qWait(100);
    QVERIFY(plot->isMarkerEnabled(1));
    QVERIFY(!plot->isMarkerEnabled(0));

    // 7. Click on marker table row 0 (switch back to M1)
    markerTable->cellClicked(0, 0);
    QCOMPARE(plot->activeMarker(), 0U);
    QVERIFY(!markerEnabled->isChecked()); // M1 is still disabled
    QTest::qWait(100);

    // 8. Click on marker table row 1 (switch back to M2)
    markerTable->cellClicked(1, 0);
    QCOMPARE(plot->activeMarker(), 1U);
    QVERIFY(markerEnabled->isChecked()); // M2 is enabled
    QTest::qWait(200);

    window.stopAcquisition();
}

void MainWindowTests::startStopButtonTogglesStateAndText()
{
    MainWindow window(std::make_unique<SimulatedSpectrumSource>(), nullptr, false);
    auto* startStop = window.findChild<QPushButton*>(QStringLiteral("startStopButton"));
    auto* single = window.findChild<QPushButton*>(QStringLiteral("singleButton"));
    QVERIFY(startStop && single);

    // Initial state: Stopped / Initialized -> button shows "开始"
    QVERIFY(startStop->text().contains(QStringLiteral("开始")));
    QVERIFY(single->isEnabled());

    // Click startStop -> starts acquisition
    startStop->click();
    QTest::qWait(100);
    QVERIFY(startStop->text().contains(QStringLiteral("停止")));
    QVERIFY(!single->isEnabled());

    // Click startStop again -> stops acquisition
    startStop->click();
    QTest::qWait(100);
    QVERIFY(startStop->text().contains(QStringLiteral("开始")));
    QVERIFY(single->isEnabled());
}

void MainWindowTests::pausedParameterAdjustmentUpdatesPlotImmediately()
{
    MainWindow window(std::make_unique<SimulatedSpectrumSource>(), nullptr, false);
    auto* plot = window.findChild<SpectrumPlotWidget*>(QStringLiteral("spectrumPlot"));
    auto* center = window.findChild<FrequencySpinBox*>(QStringLiteral("centerFrequencyMHz"));
    auto* span = window.findChild<FrequencySpinBox*>(QStringLiteral("spanMHz"));
    QVERIFY(plot && center && span);

    // Start then pause
    window.startAcquisition();
    QTest::qWait(100);
    window.pauseAcquisition();
    QTest::qWait(50);

    // Change center frequency to 1.5 GHz and span to 50 MHz while paused
    center->setFrequencyHz(1.5e9);
    span->setFrequencyHz(50.0e6);
    QMetaObject::invokeMethod(&window, "applySourceConfiguration");

    QTRY_VERIFY_WITH_TIMEOUT(plot->frame() != nullptr, 500);
    QCOMPARE(plot->frame()->metadata.centerFrequencyHz, 1.5e9);
    QCOMPARE(plot->frame()->metadata.spanHz, 50.0e6);

    window.stopAcquisition();
}

void MainWindowTests::autoTuneLocatesSignalAndAdjustsSpanAndAmplitude()
{
    SimulationConfig config;
    config.centerFrequencyHz = 5.0e9; // Current center is far away at 5 GHz
    config.spanHz = 20.0e6;
    ToneConfig tone;
    tone.enabled = true;
    tone.frequencyHz = 1.2e9; // Signal is at 1.2 GHz
    tone.amplitudeDbfs = -15.0F;
    tone.widthHz = 2.0e6;
    config.tones = { tone };

    auto source = std::make_unique<SimulatedSpectrumSource>();
    source->configure(config);

    MainWindow window(std::move(source), nullptr, false, &config);
    auto* plot = window.findChild<SpectrumPlotWidget*>(QStringLiteral("spectrumPlot"));
    auto* center = window.findChild<FrequencySpinBox*>(QStringLiteral("centerFrequencyMHz"));
    auto* autoTuneBtn = window.findChild<QPushButton*>(QStringLiteral("autoTuneButton"));
    QVERIFY(plot && center && autoTuneBtn);

    // Click Auto Tune
    autoTuneBtn->click();
    QTest::qWait(100);

    // Verify center is moved to 1.2 GHz
    QCOMPARE(center->frequencyHz(), 1.2e9);
    // Verify span scales the 24 MHz base width to 2 divisions (20% of 120 MHz)
    auto* span = window.findChild<FrequencySpinBox*>(QStringLiteral("spanMHz"));
    QVERIFY(span);
    QCOMPARE(span->frequencyHz(), 120.0e6);

    // Verify Marker 1 is enabled and at 1.2 GHz
    QVERIFY(plot->isMarkerEnabled(0));
    QVERIFY(std::abs(plot->markerMeasurement(0).frequencyHz - 1.2e9)
            <= 1.0e6);

    // Verify plotRect right alignment between spectrum plot and waterfall plot
    auto* waterfall = window.findChild<WaterfallPlotWidget*>(QStringLiteral("waterfallPlot"));
    QVERIFY(waterfall);
    window.resize(1024, 768);
    QCOMPARE(plot->plotRect().right(), waterfall->plotRect().right());
    QCOMPARE(plot->plotRect().left(), waterfall->plotRect().left());
    QCOMPARE(plot->plotRect().width(), waterfall->plotRect().width());
}

} // namespace rtsa

QTEST_MAIN(rtsa::MainWindowTests)

#include "tst_MainWindow.moc"
