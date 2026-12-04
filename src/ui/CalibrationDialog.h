#pragma once

#include "core/CalibrationTable.h"

#include <QDialog>
#include <QString>

#include <functional>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QTabWidget;
class QTableWidget;
class QTimer;

namespace rtsa {

// Commercial-style amplitude & frequency-response calibration dialog:
//   - Live uncalibrated peak monitor (frequency + raw dBFS + calibrated dBm)
//   - Tab 1: Single-point reference level calibration (known CW tone -> dBm)
//   - Tab 2: Multi-point flatness sweep wizard (auto-tune NCO, sample & advance,
//            inline table editing, CSV import/export, external attenuator offset)
class CalibrationDialog final : public QDialog {
    Q_OBJECT

public:
    // Samples the latest uncalibrated frame. If targetFreqHz > 0 and lies inside
    // the current span, searches around targetFreqHz within +/- searchWindowHz;
    // otherwise returns the global peak of the frame.
    using PeakSampleFn = std::function<bool(double targetFreqHz,
                                            double searchWindowHz,
                                            double& outPeakFreqHz,
                                            double& outRawDbfs)>;
    using TuneCenterFn = std::function<void(double centerFreqHz)>;

    explicit CalibrationDialog(const AmplitudeCalibrationConfig& initialConfig,
                               const QString& currentFilePath,
                               PeakSampleFn peakSampler,
                               TuneCenterFn tuneCenter,
                               QWidget* parent = nullptr);

    AmplitudeCalibrationConfig calibrationConfig() const;
    QString calibrationFilePath() const { return filePath_; }

signals:
    void calibrationApplied(const rtsa::AmplitudeCalibrationConfig& config,
                            const QString& filePath);

private slots:
    void refreshLivePeak();
    void performSinglePointCalibration();
    void generateSweepPlan();
    void tuneSelectedRow();
    void sampleSelectedRowAndAdvance();
    void addManualRow();
    void removeSelectedRow();
    void importCsv();
    void exportCsv();
    void clearCalibration();
    void applyNow();
    void acceptAndApply();

private:
    void buildUi();
    void populateTableFromConfig();
    bool collectTableIntoConfig(AmplitudeCalibrationConfig& outConfig,
                                QString& errorMessage) const;
    void updateSummaryLabel();
    void markRowMeasured(int row,
                         double freqHz,
                         double refDbm,
                         double rawDbfs,
                         double correctionDb);
    void setRowValues(int row,
                      double freqMHz,
                      double refDbm,
                      bool hasMeasured,
                      double rawDbfs,
                      double correctionDb,
                      const QString& statusText);

    AmplitudeCalibrationConfig workingConfig_;
    QString filePath_;
    PeakSampleFn peakSampler_;
    TuneCenterFn tuneCenter_;

    QCheckBox* enableCalCheck_ = nullptr;
    QComboBox* unitCombo_ = nullptr;
    QDoubleSpinBox* extAttenSpin_ = nullptr;
    QLabel* livePeakLabel_ = nullptr;
    QLabel* summaryLabel_ = nullptr;

    QTabWidget* tabs_ = nullptr;

    // Tab 1: Single-point reference calibration
    QDoubleSpinBox* singleRefDbmSpin_ = nullptr;
    QLabel* singleResultLabel_ = nullptr;

    // Tab 2: Multi-point flatness sweep wizard + CSV table
    QDoubleSpinBox* sweepStartMHzSpin_ = nullptr;
    QDoubleSpinBox* sweepStopMHzSpin_ = nullptr;
    QDoubleSpinBox* sweepStepMHzSpin_ = nullptr;
    QDoubleSpinBox* sweepRefDbmSpin_ = nullptr;
    QTableWidget* table_ = nullptr;

    QTimer* liveTimer_ = nullptr;
};

} // namespace rtsa
