#include "ui/CalibrationDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTabWidget>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace rtsa {
namespace {

enum TableCol {
    kColFreqMHz = 0,
    kColRefDbm = 1,
    kColMeasuredDbfs = 2,
    kColCorrectionDb = 3,
    kColStatus = 4,
    kColCount = 5
};

QString formatFreqMHzText(const double freqHz)
{
    if (freqHz >= 1.0e9) {
        return QStringLiteral("%1 GHz").arg(freqHz / 1.0e9, 0, 'f', 4);
    }
    if (freqHz >= 1.0e6) {
        return QStringLiteral("%1 MHz").arg(freqHz / 1.0e6, 0, 'f', 3);
    }
    return QStringLiteral("%1 kHz").arg(freqHz / 1.0e3, 0, 'f', 2);
}

} // namespace

CalibrationDialog::CalibrationDialog(const AmplitudeCalibrationConfig& initialConfig,
                                     const QString& currentFilePath,
                                     PeakSampleFn peakSampler,
                                     TuneCenterFn tuneCenter,
                                     QWidget* parent)
    : QDialog(parent)
    , workingConfig_(initialConfig)
    , filePath_(currentFilePath)
    , peakSampler_(std::move(peakSampler))
    , tuneCenter_(std::move(tuneCenter))
{
    setWindowTitle(tr("幅度与频响校准向导（Calibration）"));
    setObjectName(QStringLiteral("calibrationDialog"));
    resize(780, 580);
    setMinimumSize(680, 500);

    buildUi();
    populateTableFromConfig();
    updateSummaryLabel();

    liveTimer_ = new QTimer(this);
    liveTimer_->setInterval(250);
    connect(liveTimer_, &QTimer::timeout, this, &CalibrationDialog::refreshLivePeak);
    liveTimer_->start();
    refreshLivePeak();
}

void CalibrationDialog::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setSpacing(10);

    // 1) Top global calibration bar (enable + unit + external attenuator + live peak)
    auto* globalBox = new QGroupBox(tr("全局幅度基准与外部链路补偿"), this);
    auto* globalLayout = new QVBoxLayout(globalBox);
    auto* topRow = new QHBoxLayout();

    enableCalCheck_ = new QCheckBox(tr("启用频响校准表"), globalBox);
    enableCalCheck_->setObjectName(QStringLiteral("calEnableCheck"));
    enableCalCheck_->setChecked(workingConfig_.enabled);

    auto* unitLabel = new QLabel(tr("显示单位:"), globalBox);
    unitCombo_ = new QComboBox(globalBox);
    unitCombo_->setObjectName(QStringLiteral("calUnitCombo"));
    unitCombo_->addItem(QStringLiteral("dBFS（相对满量程）"),
                        static_cast<int>(AmplitudeUnit::Dbfs));
    unitCombo_->addItem(QStringLiteral("dBm（绝对功率）"),
                        static_cast<int>(AmplitudeUnit::Dbm));
    const int unitIdx = unitCombo_->findData(static_cast<int>(workingConfig_.displayUnit));
    unitCombo_->setCurrentIndex(unitIdx >= 0 ? unitIdx : 0);

    auto* attenLabel = new QLabel(tr("外部衰减器/线损:"), globalBox);
    extAttenSpin_ = new QDoubleSpinBox(globalBox);
    extAttenSpin_->setObjectName(QStringLiteral("calExtAttenSpin"));
    extAttenSpin_->setRange(-60.0, 120.0);
    extAttenSpin_->setDecimals(2);
    extAttenSpin_->setSingleStep(1.0);
    extAttenSpin_->setSuffix(QStringLiteral(" dB"));
    extAttenSpin_->setValue(workingConfig_.externalAttenuationDb);
    extAttenSpin_->setToolTip(
        tr("Ref Level Offset / External Attenuation：若 RF 输入前串接了 20 dB 固定衰减器，填 +20.0 dB，读数自动加回 20 dB。"));

    topRow->addWidget(enableCalCheck_);
    topRow->addSpacing(12);
    topRow->addWidget(unitLabel);
    topRow->addWidget(unitCombo_);
    topRow->addSpacing(12);
    topRow->addWidget(attenLabel);
    topRow->addWidget(extAttenSpin_);
    topRow->addStretch(1);

    livePeakLabel_ = new QLabel(tr("当前未校准主峰：等待采集帧..."), globalBox);
    livePeakLabel_->setObjectName(QStringLiteral("calLivePeakLabel"));
    livePeakLabel_->setStyleSheet(
        QStringLiteral("padding: 7px 12px; background: #0a1018; border: 1px solid #26384d; "
                       "border-radius: 5px; color: #38bdf8; font-weight: 600; "
                       "font-family: 'Cascadia Mono', Consolas, monospace;"));

    globalLayout->addLayout(topRow);
    globalLayout->addWidget(livePeakLabel_);
    root->addWidget(globalBox);

    // 2) Calibration modes tabs
    tabs_ = new QTabWidget(this);

    // --- Tab 1: Single-point quick reference calibration ---
    auto* singleTab = new QWidget(tabs_);
    auto* singleLayout = new QVBoxLayout(singleTab);
    auto* singleDesc = new QLabel(
        tr("【单点参考电平校准】适用于单频段快速标定：\n"
           "1. 将信号发生器连接到 RF 输入端口（建议输出 -30 ～ -10 dBm，避免 ADC 过载）；\n"
           "2. 确认主界面已看到清晰单音主峰，在下方填入信号源实际输出功率；\n"
           "3. 点击“采样当前主峰并立即标定”，系统自动计算 0 dBFS ↔ dBm 基准偏置并生效。"),
        singleTab);
    singleDesc->setWordWrap(true);
    singleDesc->setStyleSheet(QStringLiteral("color: #cbd5e1;"));

    auto* singleForm = new QFormLayout();
    singleRefDbmSpin_ = new QDoubleSpinBox(singleTab);
    singleRefDbmSpin_->setObjectName(QStringLiteral("calSingleRefDbm"));
    singleRefDbmSpin_->setRange(-140.0, 40.0);
    singleRefDbmSpin_->setDecimals(2);
    singleRefDbmSpin_->setSingleStep(1.0);
    singleRefDbmSpin_->setValue(-20.0);
    singleRefDbmSpin_->setSuffix(QStringLiteral(" dBm"));
    singleForm->addRow(tr("信号源已知输出功率:"), singleRefDbmSpin_);

    auto* singleBtn = new QPushButton(tr("采样当前主峰并立即标定（生成单点基准）"), singleTab);
    singleBtn->setObjectName(QStringLiteral("calSingleSampleBtn"));
    singleBtn->setMinimumHeight(34);
    singleBtn->setStyleSheet(QStringLiteral(
        "QPushButton { background: #0e7490; color: #f8fafc; font-weight: bold; "
        "border: 1px solid #22d3ee; border-radius: 4px; padding: 6px 14px; }"
        "QPushButton:hover { background: #0891b2; }"));
    connect(singleBtn, &QPushButton::clicked,
            this, &CalibrationDialog::performSinglePointCalibration);

    singleResultLabel_ = new QLabel(tr("尚未执行单点采样。"), singleTab);
    singleResultLabel_->setWordWrap(true);
    singleResultLabel_->setStyleSheet(QStringLiteral("color: #94a3b8;"));

    singleLayout->addWidget(singleDesc);
    singleLayout->addLayout(singleForm);
    singleLayout->addWidget(singleBtn);
    singleLayout->addWidget(singleResultLabel_);
    singleLayout->addStretch(1);
    tabs_->addTab(singleTab, tr("1. 单点快速校准"));

    // --- Tab 2: Multi-point flatness sweep wizard & CSV table ---
    auto* sweepTab = new QWidget(tabs_);
    auto* sweepLayout = new QVBoxLayout(sweepTab);

    auto* planRow = new QHBoxLayout();
    sweepStartMHzSpin_ = new QDoubleSpinBox(sweepTab);
    sweepStartMHzSpin_->setRange(1.0, 2500.0);
    sweepStartMHzSpin_->setDecimals(1);
    sweepStartMHzSpin_->setValue(100.0);
    sweepStartMHzSpin_->setSuffix(QStringLiteral(" MHz"));

    sweepStopMHzSpin_ = new QDoubleSpinBox(sweepTab);
    sweepStopMHzSpin_->setRange(1.0, 2500.0);
    sweepStopMHzSpin_->setDecimals(1);
    sweepStopMHzSpin_->setValue(2400.0);
    sweepStopMHzSpin_->setSuffix(QStringLiteral(" MHz"));

    sweepStepMHzSpin_ = new QDoubleSpinBox(sweepTab);
    sweepStepMHzSpin_->setRange(1.0, 1000.0);
    sweepStepMHzSpin_->setDecimals(1);
    sweepStepMHzSpin_->setValue(100.0);
    sweepStepMHzSpin_->setSuffix(QStringLiteral(" MHz"));

    sweepRefDbmSpin_ = new QDoubleSpinBox(sweepTab);
    sweepRefDbmSpin_->setRange(-140.0, 40.0);
    sweepRefDbmSpin_->setDecimals(2);
    sweepRefDbmSpin_->setValue(-20.0);
    sweepRefDbmSpin_->setSuffix(QStringLiteral(" dBm"));

    auto* genPlanBtn = new QPushButton(tr("生成扫频计划"), sweepTab);
    genPlanBtn->setObjectName(QStringLiteral("calGenPlanBtn"));
    connect(genPlanBtn, &QPushButton::clicked,
            this, &CalibrationDialog::generateSweepPlan);

    planRow->addWidget(new QLabel(tr("起:"), sweepTab));
    planRow->addWidget(sweepStartMHzSpin_);
    planRow->addWidget(new QLabel(tr("止:"), sweepTab));
    planRow->addWidget(sweepStopMHzSpin_);
    planRow->addWidget(new QLabel(tr("步进:"), sweepTab));
    planRow->addWidget(sweepStepMHzSpin_);
    planRow->addWidget(new QLabel(tr("功率:"), sweepTab));
    planRow->addWidget(sweepRefDbmSpin_);
    planRow->addWidget(genPlanBtn);
    sweepLayout->addLayout(planRow);

    table_ = new QTableWidget(0, kColCount, sweepTab);
    table_->setObjectName(QStringLiteral("calTable"));
    table_->setHorizontalHeaderLabels({
        tr("频率 (MHz)"),
        tr("信号源参考 (dBm)"),
        tr("实测未校准 (dBFS)"),
        tr("修正量 (dB)"),
        tr("状态")
    });
    table_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setAlternatingRowColors(true);
    table_->verticalHeader()->setDefaultSectionSize(25);
    table_->verticalHeader()->setVisible(false);
    sweepLayout->addWidget(table_, 1);

    auto* wizardRow = new QHBoxLayout();
    auto* tuneBtn = new QPushButton(tr("调谐中心频率至选中行"), sweepTab);
    tuneBtn->setObjectName(QStringLiteral("calTuneBtn"));
    connect(tuneBtn, &QPushButton::clicked, this, &CalibrationDialog::tuneSelectedRow);

    auto* sampleBtn = new QPushButton(tr("采样当前行并跳下一频点"), sweepTab);
    sampleBtn->setObjectName(QStringLiteral("calSampleNextBtn"));
    sampleBtn->setStyleSheet(QStringLiteral(
        "QPushButton { background: #065f46; color: #ecfdf5; font-weight: bold; "
        "border: 1px solid #00e5b0; border-radius: 4px; padding: 4px 12px; }"
        "QPushButton:hover { background: #047857; }"));
    connect(sampleBtn, &QPushButton::clicked,
            this, &CalibrationDialog::sampleSelectedRowAndAdvance);

    auto* addRowBtn = new QPushButton(tr("+ 新增行"), sweepTab);
    connect(addRowBtn, &QPushButton::clicked, this, &CalibrationDialog::addManualRow);
    auto* delRowBtn = new QPushButton(tr("- 删除行"), sweepTab);
    connect(delRowBtn, &QPushButton::clicked, this, &CalibrationDialog::removeSelectedRow);

    wizardRow->addWidget(tuneBtn);
    wizardRow->addWidget(sampleBtn);
    wizardRow->addStretch(1);
    wizardRow->addWidget(addRowBtn);
    wizardRow->addWidget(delRowBtn);
    sweepLayout->addLayout(wizardRow);

    auto* csvRow = new QHBoxLayout();
    auto* importBtn = new QPushButton(tr("导入 CSV 校准表..."), sweepTab);
    importBtn->setObjectName(QStringLiteral("calImportBtn"));
    connect(importBtn, &QPushButton::clicked, this, &CalibrationDialog::importCsv);

    auto* exportBtn = new QPushButton(tr("导出 CSV 校准表..."), sweepTab);
    exportBtn->setObjectName(QStringLiteral("calExportBtn"));
    connect(exportBtn, &QPushButton::clicked, this, &CalibrationDialog::exportCsv);

    auto* clearBtn = new QPushButton(tr("清除并恢复未校准"), sweepTab);
    clearBtn->setObjectName(QStringLiteral("calClearBtn"));
    connect(clearBtn, &QPushButton::clicked, this, &CalibrationDialog::clearCalibration);

    csvRow->addWidget(importBtn);
    csvRow->addWidget(exportBtn);
    csvRow->addStretch(1);
    csvRow->addWidget(clearBtn);
    sweepLayout->addLayout(csvRow);

    tabs_->addTab(sweepTab, tr("2. 多点频响平坦度向导 & CSV 表"));
    // Open tab 2 directly if a multi-point table is already loaded.
    if (workingConfig_.table.size() > 1U) {
        tabs_->setCurrentIndex(1);
    }
    root->addWidget(tabs_, 1);

    // 3) Bottom summary + dialog actions
    summaryLabel_ = new QLabel(this);
    summaryLabel_->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 11px;"));
    root->addWidget(summaryLabel_);

    auto* btnRow = new QHBoxLayout();
    auto* applyBtn = new QPushButton(tr("应用（实时生效）"), this);
    applyBtn->setObjectName(QStringLiteral("calApplyBtn"));
    connect(applyBtn, &QPushButton::clicked, this, &CalibrationDialog::applyNow);

    auto* okBtn = new QPushButton(tr("确定并关闭"), this);
    okBtn->setObjectName(QStringLiteral("calOkBtn"));
    okBtn->setDefault(true);
    connect(okBtn, &QPushButton::clicked, this, &CalibrationDialog::acceptAndApply);

    auto* cancelBtn = new QPushButton(tr("取消"), this);
    connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);

    btnRow->addStretch(1);
    btnRow->addWidget(applyBtn);
    btnRow->addWidget(okBtn);
    btnRow->addWidget(cancelBtn);
    root->addLayout(btnRow);
}

void CalibrationDialog::populateTableFromConfig()
{
    const QSignalBlocker blocker(table_);
    table_->setRowCount(0);
    const auto& points = workingConfig_.table.points();
    table_->setRowCount(static_cast<int>(points.size()));
    for (int row = 0; row < static_cast<int>(points.size()); ++row) {
        const CalibrationPoint& pt = points[static_cast<std::size_t>(row)];
        setRowValues(row,
                     pt.frequencyHz / 1.0e6,
                     pt.hasTraceability ? pt.referenceDbm : -20.0,
                     pt.hasTraceability,
                     pt.measuredDbfs,
                     pt.correctionDb,
                     tr("已就绪"));
    }
}

void CalibrationDialog::setRowValues(const int row,
                                     const double freqMHz,
                                     const double refDbm,
                                     const bool hasMeasured,
                                     const double rawDbfs,
                                     const double correctionDb,
                                     const QString& statusText)
{
    auto setItem = [this, row](int col, const QString& text, bool editable) {
        auto* item = new QTableWidgetItem(text);
        item->setTextAlignment(Qt::AlignCenter);
        if (!editable) {
            item->setFlags(item->flags() & ~Qt::ItemIsEditable);
        }
        table_->setItem(row, col, item);
    };

    setItem(kColFreqMHz, QString::number(freqMHz, 'f', 3), true);
    setItem(kColRefDbm, QString::number(refDbm, 'f', 2), true);
    setItem(kColMeasuredDbfs,
            hasMeasured ? QString::number(rawDbfs, 'f', 2) : QStringLiteral("--"),
            false);
    setItem(kColCorrectionDb, QString::number(correctionDb, 'f', 3), true);
    setItem(kColStatus, statusText, false);
}

void CalibrationDialog::markRowMeasured(const int row,
                                        const double freqHz,
                                        const double refDbm,
                                        const double rawDbfs,
                                        const double correctionDb)
{
    setRowValues(row, freqHz / 1.0e6, refDbm, true, rawDbfs, correctionDb, tr("已采样"));
    if (auto* st = table_->item(row, kColStatus)) {
        st->setForeground(QColor(QStringLiteral("#00e5b0")));
    }
}

void CalibrationDialog::refreshLivePeak()
{
    if (!peakSampler_ || !livePeakLabel_) {
        return;
    }
    double peakFreqHz = 0.0;
    double rawDbfs = 0.0;
    if (!peakSampler_(0.0, 0.0, peakFreqHz, rawDbfs)) {
        livePeakLabel_->setText(tr("当前未校准主峰：暂无有效频谱帧（请先启动采集）"));
        return;
    }
    const double previewOffset = (enableCalCheck_->isChecked() && !workingConfig_.table.empty())
        ? workingConfig_.table.evaluateCorrectionDb(peakFreqHz)
        : 0.0;
    const double previewDbm = rawDbfs + previewOffset + extAttenSpin_->value();
    livePeakLabel_->setText(
        tr("当前实时主峰：%1 | 原始未校准 %2 dBFS | 应用后预估 %3 %4")
            .arg(formatFreqMHzText(peakFreqHz))
            .arg(rawDbfs, 0, 'f', 2)
            .arg(previewDbm, 0, 'f', 2)
            .arg(unitCombo_->currentData().toInt() == static_cast<int>(AmplitudeUnit::Dbm)
                     ? QStringLiteral("dBm")
                     : QStringLiteral("dBFS")));
}

void CalibrationDialog::performSinglePointCalibration()
{
    if (!peakSampler_) {
        return;
    }
    double peakFreqHz = 0.0;
    double rawDbfs = 0.0;
    if (!peakSampler_(0.0, 0.0, peakFreqHz, rawDbfs)) {
        QMessageBox::warning(this, tr("采样失败"),
                             tr("当前没有可用的频谱帧，请先启动采集并确保信号源已接入。"));
        return;
    }

    const double refDbm = singleRefDbmSpin_->value();
    const double extAtten = extAttenSpin_->value();
    const double correctionDb = refDbm - rawDbfs - extAtten;

    CalibrationPoint pt;
    pt.frequencyHz = peakFreqHz;
    pt.correctionDb = correctionDb;
    pt.measuredDbfs = rawDbfs;
    pt.referenceDbm = refDbm;
    pt.hasTraceability = true;

    workingConfig_.table.clear();
    workingConfig_.table.setCreatedAt(
        QDateTime::currentDateTime().toString(Qt::ISODate).toStdString());
    workingConfig_.table.setNotes("Single-point reference calibration");
    workingConfig_.table.setPoints({ pt });
    workingConfig_.enabled = true;
    workingConfig_.displayUnit = AmplitudeUnit::Dbm;
    workingConfig_.externalAttenuationDb = extAtten;

    enableCalCheck_->setChecked(true);
    const int dbmIdx = unitCombo_->findData(static_cast<int>(AmplitudeUnit::Dbm));
    if (dbmIdx >= 0) {
        unitCombo_->setCurrentIndex(dbmIdx);
    }

    populateTableFromConfig();
    singleResultLabel_->setText(
        tr("单点标定成功！频点 %1：实测 %2 dBFS → 目标 %3 dBm（外部衰减 %4 dB），"
           "基准修正量 = %5 dB（即 0 dBFS ≈ %6 dBm）。")
            .arg(formatFreqMHzText(peakFreqHz))
            .arg(rawDbfs, 0, 'f', 2)
            .arg(refDbm, 0, 'f', 2)
            .arg(extAtten, 0, 'f', 2)
            .arg(correctionDb, 0, 'f', 2)
            .arg(correctionDb + extAtten, 0, 'f', 2));
    singleResultLabel_->setStyleSheet(QStringLiteral("color: #00e5b0; font-weight: 600;"));
    updateSummaryLabel();
    emit calibrationApplied(workingConfig_, filePath_);
    refreshLivePeak();
}

void CalibrationDialog::generateSweepPlan()
{
    const double startMHz = sweepStartMHzSpin_->value();
    const double stopMHz = sweepStopMHzSpin_->value();
    const double stepMHz = sweepStepMHzSpin_->value();
    const double refDbm = sweepRefDbmSpin_->value();
    if (stopMHz < startMHz || stepMHz <= 0.0) {
        QMessageBox::warning(this, tr("参数无效"), tr("请确保终止频率不小于起始频率且步进大于 0。"));
        return;
    }

    const int count = static_cast<int>(std::floor((stopMHz - startMHz) / stepMHz + 1.0e-6)) + 1;
    if (count > 500) {
        QMessageBox::warning(this, tr("点数过多"), tr("单次计划最多支持 500 个频点，请适当增大步进。"));
        return;
    }

    table_->setRowCount(0);
    table_->setRowCount(count);
    for (int i = 0; i < count; ++i) {
        const double freqMHz = std::min(stopMHz, startMHz + static_cast<double>(i) * stepMHz);
        setRowValues(i, freqMHz, refDbm, false, 0.0, 0.0, tr("待测"));
    }
    if (count > 0) {
        table_->selectRow(0);
    }
    updateSummaryLabel();
}

void CalibrationDialog::tuneSelectedRow()
{
    const int row = table_->currentRow();
    if (row < 0 || !tuneCenter_) {
        return;
    }
    bool ok = false;
    const double freqMHz = table_->item(row, kColFreqMHz)
        ? table_->item(row, kColFreqMHz)->text().toDouble(&ok)
        : 0.0;
    if (!ok || freqMHz <= 0.0) {
        return;
    }
    tuneCenter_(freqMHz * 1.0e6);
}

void CalibrationDialog::sampleSelectedRowAndAdvance()
{
    int row = table_->currentRow();
    if (row < 0) {
        if (table_->rowCount() == 0) {
            return;
        }
        row = 0;
        table_->selectRow(0);
    }
    if (!peakSampler_) {
        return;
    }

    bool freqOk = false;
    bool refOk = false;
    const double freqMHz = table_->item(row, kColFreqMHz)
        ? table_->item(row, kColFreqMHz)->text().toDouble(&freqOk)
        : 0.0;
    const double refDbm = table_->item(row, kColRefDbm)
        ? table_->item(row, kColRefDbm)->text().toDouble(&refOk)
        : -20.0;
    if (!freqOk || freqMHz <= 0.0 || !refOk) {
        QMessageBox::warning(this, tr("行数据无效"), tr("请先填写合法的频率与参考电平。"));
        return;
    }

    const double targetFreqHz = freqMHz * 1.0e6;
    double peakFreqHz = 0.0;
    double rawDbfs = 0.0;
    if (!peakSampler_(targetFreqHz, 0.0, peakFreqHz, rawDbfs)) {
        QMessageBox::warning(this, tr("采样失败"), tr("当前暂无有效频谱帧，请先启动采集。"));
        return;
    }

    const double extAtten = extAttenSpin_->value();
    const double correctionDb = refDbm - rawDbfs - extAtten;
    markRowMeasured(row, targetFreqHz, refDbm, rawDbfs, correctionDb);

    // Sync partial table into workingConfig_ and advance to next point + auto-tune NCO.
    QString err;
    if (collectTableIntoConfig(workingConfig_, err)) {
        workingConfig_.enabled = true;
        workingConfig_.displayUnit = AmplitudeUnit::Dbm;
        enableCalCheck_->setChecked(true);
        const int dbmIdx = unitCombo_->findData(static_cast<int>(AmplitudeUnit::Dbm));
        if (dbmIdx >= 0) {
            unitCombo_->setCurrentIndex(dbmIdx);
        }
        updateSummaryLabel();
    }

    if (row + 1 < table_->rowCount()) {
        table_->selectRow(row + 1);
        tuneSelectedRow();
    }
}

void CalibrationDialog::addManualRow()
{
    const int row = table_->rowCount();
    table_->insertRow(row);
    const double defaultFreqMHz = (row > 0 && table_->item(row - 1, kColFreqMHz))
        ? table_->item(row - 1, kColFreqMHz)->text().toDouble() + 100.0
        : 1000.0;
    setRowValues(row, defaultFreqMHz, sweepRefDbmSpin_->value(), false, 0.0, 0.0, tr("手动"));
    table_->selectRow(row);
    updateSummaryLabel();
}

void CalibrationDialog::removeSelectedRow()
{
    const int row = table_->currentRow();
    if (row >= 0) {
        table_->removeRow(row);
        updateSummaryLabel();
    }
}

void CalibrationDialog::importCsv()
{
    const QString path = QFileDialog::getOpenFileName(
        this,
        tr("导入频响校准表 (CSV)"),
        filePath_.isEmpty() ? QString() : QFileInfo(filePath_).absolutePath(),
        tr("CSV 校准表 (*.csv);;所有文件 (*)"));
    if (path.isEmpty()) {
        return;
    }
    CalibrationTable loaded;
    std::string error;
    if (!loaded.loadFromCsvFile(path.toStdString(), error)) {
        QMessageBox::warning(this, tr("导入失败"), QString::fromStdString(error));
        return;
    }
    workingConfig_.table = std::move(loaded);
    workingConfig_.enabled = true;
    workingConfig_.displayUnit = AmplitudeUnit::Dbm;
    filePath_ = path;

    enableCalCheck_->setChecked(true);
    const int dbmIdx = unitCombo_->findData(static_cast<int>(AmplitudeUnit::Dbm));
    if (dbmIdx >= 0) {
        unitCombo_->setCurrentIndex(dbmIdx);
    }
    populateTableFromConfig();
    updateSummaryLabel();
    emit calibrationApplied(workingConfig_, filePath_);
}

void CalibrationDialog::exportCsv()
{
    AmplitudeCalibrationConfig candidate;
    QString err;
    if (!collectTableIntoConfig(candidate, err) || candidate.table.empty()) {
        QMessageBox::warning(this, tr("导出失败"),
                             err.isEmpty() ? tr("当前校准表为空，没有可导出的有效校准点。") : err);
        return;
    }

    const QString suggested = filePath_.isEmpty()
        ? QStringLiteral("rtsa_calibration.csv")
        : filePath_;
    const QString path = QFileDialog::getSaveFileName(
        this,
        tr("导出频响校准表 (CSV)"),
        suggested,
        tr("CSV 校准表 (*.csv);;所有文件 (*)"));
    if (path.isEmpty()) {
        return;
    }

    std::string ioError;
    if (!candidate.table.saveToCsvFile(path.toStdString(), ioError)) {
        QMessageBox::warning(this, tr("导出失败"), QString::fromStdString(ioError));
        return;
    }
    filePath_ = path;
    workingConfig_ = candidate;
    updateSummaryLabel();
    QMessageBox::information(this, tr("导出成功"),
                             tr("已保存 %1 个频响校准点至：\n%2")
                                 .arg(workingConfig_.table.size())
                                 .arg(path));
}

void CalibrationDialog::clearCalibration()
{
    workingConfig_.table.clear();
    workingConfig_.enabled = false;
    workingConfig_.displayUnit = AmplitudeUnit::Dbfs;
    workingConfig_.externalAttenuationDb = 0.0;
    filePath_.clear();

    enableCalCheck_->setChecked(false);
    extAttenSpin_->setValue(0.0);
    const int dbfsIdx = unitCombo_->findData(static_cast<int>(AmplitudeUnit::Dbfs));
    if (dbfsIdx >= 0) {
        unitCombo_->setCurrentIndex(dbfsIdx);
    }
    table_->setRowCount(0);
    singleResultLabel_->setText(tr("已清除校准表，恢复未校准 dBFS。"));
    singleResultLabel_->setStyleSheet(QStringLiteral("color: #94a3b8;"));
    updateSummaryLabel();
    emit calibrationApplied(workingConfig_, filePath_);
}

bool CalibrationDialog::collectTableIntoConfig(AmplitudeCalibrationConfig& outConfig,
                                               QString& errorMessage) const
{
    outConfig = workingConfig_;
    outConfig.enabled = enableCalCheck_->isChecked();
    outConfig.displayUnit = static_cast<AmplitudeUnit>(unitCombo_->currentData().toInt());
    outConfig.externalAttenuationDb = extAttenSpin_->value();

    std::vector<CalibrationPoint> points;
    points.reserve(static_cast<std::size_t>(table_->rowCount()));
    for (int row = 0; row < table_->rowCount(); ++row) {
        const QString status = table_->item(row, kColStatus)
            ? table_->item(row, kColStatus)->text()
            : QString();
        if (status == tr("待测")) {
            // Skip unmeasured rows in an in-progress sweep plan.
            continue;
        }
        bool freqOk = false;
        bool corrOk = false;
        const double freqMHz = table_->item(row, kColFreqMHz)
            ? table_->item(row, kColFreqMHz)->text().toDouble(&freqOk)
            : 0.0;
        const double corrDb = table_->item(row, kColCorrectionDb)
            ? table_->item(row, kColCorrectionDb)->text().toDouble(&corrOk)
            : 0.0;
        if (!freqOk || freqMHz < 0.0 || !corrOk) {
            errorMessage = tr("第 %1 行的频率或修正量不是有效数字。").arg(row + 1);
            return false;
        }
        CalibrationPoint pt;
        pt.frequencyHz = freqMHz * 1.0e6;
        pt.correctionDb = corrDb;
        bool refOk = false;
        bool measOk = false;
        const double refDbm = table_->item(row, kColRefDbm)
            ? table_->item(row, kColRefDbm)->text().toDouble(&refOk)
            : 0.0;
        const double measDbfs = table_->item(row, kColMeasuredDbfs)
            ? table_->item(row, kColMeasuredDbfs)->text().toDouble(&measOk)
            : 0.0;
        if (refOk && measOk) {
            pt.referenceDbm = refDbm;
            pt.measuredDbfs = measDbfs;
            pt.hasTraceability = true;
        }
        points.push_back(pt);
    }

    CalibrationTable table;
    table.setCreatedAt(workingConfig_.table.createdAt().empty()
        ? QDateTime::currentDateTime().toString(Qt::ISODate).toStdString()
        : workingConfig_.table.createdAt());
    table.setNotes(workingConfig_.table.notes().empty()
        ? "RTSA amplitude calibration"
        : workingConfig_.table.notes());
    table.setPoints(std::move(points));
    outConfig.table = std::move(table);
    return true;
}

AmplitudeCalibrationConfig CalibrationDialog::calibrationConfig() const
{
    AmplitudeCalibrationConfig cfg;
    QString ignored;
    if (collectTableIntoConfig(cfg, ignored)) {
        return cfg;
    }
    return workingConfig_;
}

void CalibrationDialog::updateSummaryLabel()
{
    if (!summaryLabel_) {
        return;
    }
    const int totalRows = table_->rowCount();
    int validRows = 0;
    for (int r = 0; r < totalRows; ++r) {
        if (!table_->item(r, kColStatus) || table_->item(r, kColStatus)->text() != tr("待测")) {
            ++validRows;
        }
    }
    const QString fileText = filePath_.isEmpty()
        ? tr("未绑定 CSV 文件")
        : filePath_;
    summaryLabel_->setText(
        tr("有效校准点：%1 / %2 | 外部衰减：%3 dB | 文件：%4")
            .arg(validRows)
            .arg(totalRows)
            .arg(extAttenSpin_->value(), 0, 'f', 2)
            .arg(fileText));
}

void CalibrationDialog::applyNow()
{
    AmplitudeCalibrationConfig candidate;
    QString err;
    if (!collectTableIntoConfig(candidate, err)) {
        QMessageBox::warning(this, tr("校准表错误"), err);
        return;
    }
    workingConfig_ = candidate;
    updateSummaryLabel();
    emit calibrationApplied(workingConfig_, filePath_);
    refreshLivePeak();
}

void CalibrationDialog::acceptAndApply()
{
    AmplitudeCalibrationConfig candidate;
    QString err;
    if (!collectTableIntoConfig(candidate, err)) {
        QMessageBox::warning(this, tr("校准表错误"), err);
        return;
    }
    workingConfig_ = candidate;
    emit calibrationApplied(workingConfig_, filePath_);
    accept();
}

} // namespace rtsa
