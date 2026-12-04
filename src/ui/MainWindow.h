#pragma once

#include "core/CalibrationTable.h"
#include "core/FramePool.h"
#include "core/RealtimeMetrics.h"
#include "core/SpectrumPipeline.h"
#include "sources/ISimulationConfigurable.h"
#include "sources/ISpectrumSource.h"

#include <QColor>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QMainWindow>

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

class QAction;
class QActionGroup;
class QComboBox;
class QCheckBox;
class QCloseEvent;
class QDialog;
class QEvent;
class QFrame;
class QDoubleSpinBox;
class FrequencySpinBox;
class QLabel;
class QPushButton;
class QResizeEvent;
class QScreen;
class QShowEvent;
class QSpinBox;
class QSplitter;
class QTabWidget;
class QTableWidget;
class QTimer;

namespace rtsa {

class SpectrumPlotWidget;
class WaterfallPlotWidget;
struct ExportResult;

class MainWindow final : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(std::unique_ptr<ISpectrumSource> source,
                        QWidget* parent = nullptr,
                        bool settingsEnabled = true,
                        const SimulationConfig* initialSimulation = nullptr);
    ~MainWindow() override;

    bool setSpectrumRenderMode(const QString& mode);
    QString spectrumRenderMode() const;
    void setDisplayRefreshRate(int fps);
    int displayRefreshRate() const noexcept;
    void setRenderDiagnosticsEnabled(bool enabled);
    bool renderDiagnosticsEnabled() const noexcept;
    bool setRenderBenchmarkMode(const QString& mode);
    QString renderBenchmarkMode() const;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

public slots:
    void toggleAcquisition();
    void startAcquisition();
    void pauseAcquisition();
    void stopAcquisition();
    void singleAcquisition();
    void toggleFullScreen();
    void autoTune();
    void autoRangeAmplitude();
    void setQuickSpan(double spanHz);
    void resetFrequencyRange();
    void saveScreenshot();
    void saveSimulationScenario();
    void exportCsv();
    void handleExportFinished();
    void showAboutDialog();
    void showShortcutsDialog();
    void showUserGuideDialog();
    void showTelemetryDialog();
    void showCalibrationDialog();
    void setPlotTheme(int themeIndex);
    void chooseCustomThemeColor();
    void setTraceColorPreset(int presetIndex);
    void chooseCustomTraceColor();
    void setTraceLineWidth(int width);
    void setGridVisible(bool visible);
    void setDisplayViewMode(int mode);
    void setWaterfallColormap(int colormap);

private slots:
    void refreshDisplay();
    void refreshStatistics();
    void applySourceConfiguration();
    void applyNonFrequencySourceConfiguration();
    void applyStartStopConfiguration();
    void applyTraceConfiguration();
    void applyAmplitudeScale();
    void applyVerticalScale();
    void applyPlotAppearance();
    void applyDisplayViewMode();
    void applyWaterfallSettings();
    void applySpanPlan(int index);
    void updateSpanPlanFromHardware();
    void applyRbwPlan(int index);
    void updateRbwPlanFromHardware();
    void applyAmplitudeUnitFromUi();
    void updateCalibrationStatusUi();
    void updateRbwLabel();
    void updateRealtimeLabels();
    void markerToCenter();
    void applyMarkerFrequencyFromUi();
    void handleMarkerEnableToggled(bool enabled);
    void handleSourceState(int stateValue);
    void handleMarkerChanged(double frequencyHz, float amplitude,
                             const QString& unitText, bool calibrated);
    void handleSpanScaleRequested(double scaleFactor, double anchorFrequencyHz);
    void handleFrequencyPanRequested(double centerShiftHz);
    void handleFrequencyRangeSelected(double startFrequencyHz, double stopFrequencyHz);
    void handleSourceKindChanged(int index);
    void recordPaintedFrameLatency(std::uint64_t publicationSequence,
                                   std::uint64_t timestampNs);

protected:
    void closeEvent(QCloseEvent* event) override;
    void changeEvent(QEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    void buildUi();
    void buildMenuBar();
    void buildStatusBar();
    QWidget* buildControlPanel();
    QWidget* buildSourceGroup();
    QWidget* buildHardwareGroup();
    QWidget* buildDisplayGroup();
    QWidget* buildWaterfallGroup();
    QWidget* buildSimulationGroup();
    QWidget* buildTraceGroup();
    QWidget* buildMarkerGroup();
    QWidget* buildMarkerTableGroup();
    QWidget* buildFileGroup();
    QWidget* buildTelemetryGroup();
    void connectUi();
    void loadSettings();
    void loadSimulationConfiguration(const SimulationConfig& config);
    void saveSettings() const;
    void applyInitialWindowGeometry();
    void applyResponsiveLayout();
    void configureFormWrapPolicy(bool compact);
    void ensureWindowWithinScreen();
    QScreen* currentScreen() const;
    void scheduleResponsiveLayout();
    void refreshRenderBenchmark();
    SpectrumFramePtr createBenchmarkFrame(bool advancePhase);
    void updateButtonStates(SourceState state);
    void updateSourceUiState();
    void updateHardwareUiState();
    // True for sources whose frequency/bin setup is dictated by the data
    // (DMA hardware or a replayed dump) rather than by the UI controls.
    bool usesFixedFrameGeometry() const;
    bool isReplaySource() const;
    void ensureSimulationTabCreated();
    void refreshMarkerLabels();
    void syncMenuStates();
    void configureSourceFromUi();
    void applyCalibrationConfig(const AmplitudeCalibrationConfig& config,
                                const QString& filePath,
                                bool persistDefaultCopy);
    bool sampleUncalibratedPeak(double targetFreqHz,
                                double searchWindowHz,
                                double& outPeakFreqHz,
                                double& outRawDbfs) const;
    void synchronizeStartStopFromCenterSpan();
    SimulationConfig configurationFromUi() const;
    static QString formatRate(double value, const QString& suffix);
    double displayLatencyP95() const;

    SpectrumPipeline pipeline_;
    std::unique_ptr<ISpectrumSource> source_;
    ISimulationConfigurable* simulationControl_ = nullptr;
    SpectrumPlotWidget* plot_ = nullptr;
    WaterfallPlotWidget* waterfallPlot_ = nullptr;
    QSplitter* plotSplitter_ = nullptr;
    QSplitter* mainSplitter_ = nullptr;
    QWidget* controlPanel_ = nullptr;
    QTimer* layoutUpdateTimer_ = nullptr;
    QTimer* renderTimer_ = nullptr;
    QTimer* statisticsTimer_ = nullptr;

    QComboBox* sourceKindCombo_ = nullptr;
    QWidget* hardwareGroup_ = nullptr;
    QComboBox* dmaModeCombo_ = nullptr;
    QWidget* dmaModeLabel_ = nullptr;
    QComboBox* spanPlanCombo_ = nullptr;
    QWidget* spanPlanRow_ = nullptr;
    QWidget* spanPlanLabel_ = nullptr;
    QComboBox* rbwPlanCombo_ = nullptr;
    QWidget* rbwPlanLabel_ = nullptr;
    QLabel* rbwLabel_ = nullptr;
    QLabel* realtimePoiLabel_ = nullptr;
    QWidget* realtimePoiRowLabel_ = nullptr;
    QLabel* poiCaptureLabel_ = nullptr;
    QWidget* poiCaptureRowLabel_ = nullptr;
    QPushButton* advancedHardwareButton_ = nullptr;
    QWidget* advancedHardwareLabel_ = nullptr;
    QDialog* hardwareDialog_ = nullptr;
    QSpinBox* cicRateSpin_ = nullptr;
    QSpinBox* cicTruncSpin_ = nullptr;
    QCheckBox* autoCicTruncCheck_ = nullptr;
    QSpinBox* hbLevelSpin_ = nullptr;
    QSpinBox* maxHoldFramesSpin_ = nullptr;
    QComboBox* overlapModeCombo_ = nullptr;
    FrequencySpinBox* ddsFrequencySpin_ = nullptr;
    QLabel* hardwareSampleRateLabel_ = nullptr;
    FrequencySpinBox* centerFrequencySpin_ = nullptr;
    FrequencySpinBox* spanSpin_ = nullptr;
    QWidget* quickSpanWidget_ = nullptr;
    QWidget* quickSpanLabel_ = nullptr;
    FrequencySpinBox* startFrequencySpin_ = nullptr;
    FrequencySpinBox* stopFrequencySpin_ = nullptr;
    QComboBox* fftSizeCombo_ = nullptr;
    QDoubleSpinBox* sourceFrameRateSpin_ = nullptr;
    QWidget* sourceFrameRateLabel_ = nullptr;
    QCheckBox* unthrottledCheck_ = nullptr;
    QDoubleSpinBox* noiseFloorSpin_ = nullptr;
    QWidget* noiseFloorLabel_ = nullptr;
    QDoubleSpinBox* noiseDeviationSpin_ = nullptr;
    QCheckBox* tone1EnabledCheck_ = nullptr;
    FrequencySpinBox* tone1FrequencySpin_ = nullptr;
    QDoubleSpinBox* tone1AmplitudeSpin_ = nullptr;
    FrequencySpinBox* tone1WidthSpin_ = nullptr;
    QCheckBox* tone2EnabledCheck_ = nullptr;
    FrequencySpinBox* tone2FrequencySpin_ = nullptr;
    QDoubleSpinBox* tone2AmplitudeSpin_ = nullptr;
    FrequencySpinBox* tone2WidthSpin_ = nullptr;
    QCheckBox* sweepEnabledCheck_ = nullptr;
    FrequencySpinBox* sweepStartFrequencySpin_ = nullptr;
    FrequencySpinBox* sweepStopFrequencySpin_ = nullptr;
    QComboBox* sweepDirectionCombo_ = nullptr;
    QDoubleSpinBox* sweepPeriodSpin_ = nullptr;
    QDoubleSpinBox* sweepAmplitudeSpin_ = nullptr;
    QDoubleSpinBox* transientProbabilitySpin_ = nullptr;
    QDoubleSpinBox* transientAmplitudeSpin_ = nullptr;
    QDoubleSpinBox* transientDurationSpin_ = nullptr;
    QDoubleSpinBox* referenceLevelSpin_ = nullptr;
    QDoubleSpinBox* bottomLevelSpin_ = nullptr;
    QDoubleSpinBox* verticalScaleSpin_ = nullptr;
    QComboBox* amplitudeUnitCombo_ = nullptr;
    QLabel* calibrationStatusLabel_ = nullptr;
    QPushButton* calibrationButton_ = nullptr;
    QAction* calibrationAction_ = nullptr;
    QComboBox* displayViewModeCombo_ = nullptr;
    QComboBox* waterfallColormapCombo_ = nullptr;
    QSpinBox* waterfallHistorySpin_ = nullptr;
    QPushButton* waterfallClearButton_ = nullptr;
    QComboBox* traceModeCombo_ = nullptr;
    QComboBox* activeMarkerCombo_ = nullptr;
    QCheckBox* markerEnabledCheck_ = nullptr;
    FrequencySpinBox* markerFrequencySpin_ = nullptr;
    QSpinBox* averageCountSpin_ = nullptr;
    QDoubleSpinBox* peakThresholdSpin_ = nullptr;

    int plotColorPreset_ = 0;
    QColor customTraceColor_ { 0, 235, 180 };
    int plotLineWidth_ = 1;
    bool plotGridVisible_ = true;
    int plotTheme_ = 0;
    QColor customThemeColor_ { 4, 9, 14 };

    QActionGroup* viewModeActionGroup_ = nullptr;
    QActionGroup* themeActionGroup_ = nullptr;
    QActionGroup* traceColorActionGroup_ = nullptr;
    QActionGroup* lineWidthActionGroup_ = nullptr;
    QActionGroup* sourceKindActionGroup_ = nullptr;
    QActionGroup* traceModeActionGroup_ = nullptr;
    QActionGroup* activeMarkerActionGroup_ = nullptr;
    QActionGroup* spanPlanActionGroup_ = nullptr;
    QAction* gridAction_ = nullptr;
    QActionGroup* colormapActionGroup_ = nullptr;
    QAction* customThemeAction_ = nullptr;
    QAction* customTraceColorAction_ = nullptr;
    QAction* acquisitionToggleAction_ = nullptr;
    QAction* pauseResumeAction_ = nullptr;
    QAction* singleAcquisitionAction_ = nullptr;
    QAction* quickSpanMenuAction_ = nullptr;
    QAction* spanPlanMenuAction_ = nullptr;
    QAction* traceModeMenuAction_ = nullptr;
    QAction* clearTraceAction_ = nullptr;
    QAction* clearWaterfallAction_ = nullptr;
    QAction* hardwareDialogAction_ = nullptr;
    QPushButton* startStopButton_ = nullptr;
    QPushButton* singleButton_ = nullptr;
    QPushButton* autoTuneButton_ = nullptr;
    QPushButton* fullScreenButton_ = nullptr;
    QPushButton* peakButton_ = nullptr;
    QPushButton* nextPeakButton_ = nullptr;
    QPushButton* previousPeakButton_ = nullptr;
    QPushButton* markerToCenterButton_ = nullptr;
    QPushButton* clearMarkerButton_ = nullptr;
    QPushButton* clearAllMarkersButton_ = nullptr;
    QPushButton* resetTraceButton_ = nullptr;
    QPushButton* screenshotButton_ = nullptr;
    QPushButton* exportCsvButton_ = nullptr;
    QPushButton* saveScenarioButton_ = nullptr;
    QLabel* markerLabel_ = nullptr;
    QLabel* activeMarkerDeltaLabel_ = nullptr;
    QTableWidget* markerTable_ = nullptr;
    QTableWidget* deltaTable_ = nullptr;
    QLabel* sourceStateLabel_ = nullptr;
    QLabel* inputRateLabel_ = nullptr;
    QLabel* displayRateLabel_ = nullptr;
    QLabel* dataRateLabel_ = nullptr;
    QLabel* sourceDropLabel_ = nullptr;
    QLabel* invalidFrameLabel_ = nullptr;
    QLabel* processingDropLabel_ = nullptr;
    QLabel* publishedFrameLabel_ = nullptr;
    QLabel* displaySkippedLabel_ = nullptr;
    QLabel* uptimeLabel_ = nullptr;
    QLabel* fftSizeLabel_ = nullptr;
    QLabel* lastErrorLabel_ = nullptr;
    QLabel* latencyLabel_ = nullptr;
    QLabel* latencyP95Label_ = nullptr;
    QLabel* processingTimeLabel_ = nullptr;
    QLabel* renderTimeLabel_ = nullptr;
    QLabel* queueDepthLabel_ = nullptr;
    QLabel* telemetryPoiLabel_ = nullptr;
    QLabel* fileOperationLabel_ = nullptr;
    QLabel* statusStateChip_ = nullptr;
    QLabel* statusMetricsLabel_ = nullptr;
    QTabWidget* mainTabWidget_ = nullptr;
    QWidget* simulationTab_ = nullptr;
    int simulationTabIndex_ = -1;
    QAction* saveScenarioAction_ = nullptr;
    QDialog* telemetryDialog_ = nullptr;

    QFutureWatcher<ExportResult>* exportWatcher_ = nullptr;
    bool settingsEnabled_ = true;
    bool restoredGeometry_ = false;
    bool layoutInitialized_ = false;
    bool compactLayout_ = false;
    bool screenSignalsConnected_ = false;
    bool uiEnvironmentLogged_ = false;
    bool renderDiagnosticsEnabled_ = false;
    int displayRefreshRate_ = 100;
    enum class RenderBenchmarkMode {
        Off,
        Static,
        Trace,
        Waterfall,
        Mixed
    };
    RenderBenchmarkMode renderBenchmarkMode_ = RenderBenchmarkMode::Off;
    SpectrumFramePtr benchmarkBaseFrame_;
    // Benchmark frames must stay immutable while the offscreen worker renders
    // them, so they are recycled by reference count instead of a fixed ring.
    FramePool benchmarkPool_ { 8 };
    std::uint64_t benchmarkSequence_ = 0;
    double benchmarkPhase_ = 0.0;
    bool benchmarkStaticFrameSent_ = false;
    double fullRangeCenterHz_ = 1.0e9;
    double fullRangeSpanHz_ = 200.0e6;
    double spanBeforeDmaHz_ = 200.0e6;
    bool lastUiWasDma_ = false;
    QString replayPath_;
    bool replayGeometrySynced_ = false;
    int lastDmaMode_ = 1;
    int simFftSize_ = 16384;
    int dmaFftSize_ = 1024;
    std::vector<RbwPlan> rbwPlans_;
    AmplitudeCalibrationConfig calibrationConfig_;
    QString calibrationFilePath_;

    std::uint64_t lastDisplayedPublicationSequence_ = 0;
    std::uint64_t lastLatencyPublicationSequence_ = 0;
    std::uint64_t displayedFramesInWindow_ = 0;
    std::uint64_t paintedFramesInWindow_ = 0;
    std::uint64_t displayedFramesTotal_ = 0;
    std::uint64_t displaySkippedFrames_ = 0;
    double displayFramesPerSecond_ = 0.0;
    double paintedFramesPerSecond_ = 0.0;
    std::array<double, 256> displayLatenciesMs_ {};
    std::size_t displayLatencyCount_ = 0;
    std::size_t displayLatencyWriteIndex_ = 0;
    QElapsedTimer displayRateTimer_;
    QElapsedTimer paintedRateTimer_;
    QElapsedTimer markerUpdateTimer_;
    QString lastSourceError_;
    QString lastSourceErrorTime_;
};

} // namespace rtsa
