#include "core/CalibrationTable.h"
#include "core/EnvelopeReducer.h"
#include "core/PlRegisterMap.h"
#include "core/RealtimeMetrics.h"
#include "core/SpectrumFrameCodec.h"
#include "core/SpectrumMeasurements.h"
#include "core/SpectrumPipeline.h"

#include <QtTest>

#include <array>
#include <cmath>
#include <cstring>
#include <vector>

namespace rtsa {
namespace {

void writeLe16(std::vector<std::uint8_t>& data, const std::size_t offset,
               const std::uint16_t value)
{
    data[offset + 0U] = static_cast<std::uint8_t>(value & 0xFFU);
    data[offset + 1U] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
}

void writeLe32(std::vector<std::uint8_t>& data, const std::size_t offset,
               const std::uint32_t value)
{
    for (unsigned index = 0; index < 4U; ++index) {
        data[offset + index] =
            static_cast<std::uint8_t>((value >> (index * 8U)) & 0xFFU);
    }
}

void writeLe64(std::vector<std::uint8_t>& data, const std::size_t offset,
               const std::uint64_t value)
{
    for (unsigned index = 0; index < 8U; ++index) {
        data[offset + index] =
            static_cast<std::uint8_t>((value >> (index * 8U)) & 0xFFU);
    }
}

std::vector<std::uint8_t> makeFrame(const std::uint32_t binCount,
                                    const bool fftShift,
                                    const std::uint64_t sequence = 7U)
{
    const std::size_t frameBytes =
        spectrumFrameBytes(binCount, static_cast<std::uint8_t>(
            SpectrumDataFormat::Int16LogDb001));
    std::vector<std::uint8_t> frame(frameBytes, 0U);
    writeLe32(frame, 0x00U, kSpectrumFrameMagic);
    writeLe16(frame, 0x04U, kSpectrumFrameVersion);
    writeLe16(frame, 0x06U, kSpectrumFrameHeaderBytes);
    writeLe32(frame, 0x08U, static_cast<std::uint32_t>(frameBytes));
    writeLe32(frame, 0x0CU, 1U | 0x100U | (fftShift ? (1U << 3U) : 0U));
    writeLe64(frame, 0x10U, sequence);
    writeLe64(frame, 0x18U, 123456U);
    writeLe64(frame, 0x20U, 0U);
    writeLe64(frame, 0x28U, 9765625U);
    writeLe32(frame, 0x30U, binCount);
    frame[0x34U] = 1U; // Max Hold
    writeLe16(frame, 0x35U, 80U);
    frame[0x37U] = 4U; // Blackman-Harris
    writeLe32(frame, 0x38U, 0U);
    frame[0x3CU] = static_cast<std::uint8_t>(SpectrumDataFormat::Int16LogDb001);
    frame[0x3DU] = 0U; // dBFS
    writeLe16(frame, 0x3EU, 3U);

    for (std::uint32_t index = 0; index < binCount; ++index) {
        const std::int16_t value =
            static_cast<std::int16_t>((index % 200U) - 100);
        const std::size_t offset = kSpectrumFrameHeaderBytes
            + static_cast<std::size_t>(index) * 2U;
        writeLe16(frame, offset, static_cast<std::uint16_t>(value));
    }
    return frame;
}

} // namespace

class FrameCodecTests final : public QObject {
    Q_OBJECT

private slots:
    void parsesValidHeader();
    void rejectsBadMagic();
    void rejectsBadVersion();
    void rejectsBadFrameBytes();
    void rejectsBadBinCount();
    void rejectsBadSpan();
    void rejectsShortPayload();
    void rotatesNaturalOrderIntoCenteredOrder();
    void reducesInt16LogEnvelope();
    void pipelineAcceptsLogFramesWithoutDoubleTrace();
    void measurementsUseLogBins();
    void plRegisterMapWritesConfiguration();
    void ddsPhaseAndSampleRateConversions();
    void logBinsApplyCalibrationOffset();
    void normalizationIsZeroForReferenceConfiguration();
    void normalizationCompensatesFftLength();
    void normalizationCompensatesWindowGain();
    void windowFactorsMatchRtlCoefficients();
    void calibrationProfileReportsGainDrift();
    void plRegisterMapReadsDataPathDiagnostics();
    void parsesV2HeaderAndDecodesRealtimeMetadata();
    void effectiveOverlapRespectsThroughputGuard();
    void poiTrackerComputesWindowPoiAndMinPulse();
    void plRegisterMapWritesOverlapModeAndReadsFftCount();
    void plRegisterMapWritesFftSizeMode();
    void rbwPlannerChoosesClosestAndPreservesSpanOnTies();
    void v2Frame4096Matches1024AmplitudeWithPlComp();
    void recommendedCicTruncAndGainZeroingAcrossAllSpans();
    void calibrationTableInterpolatesAndRoundTripsCsv();
    void pipelineAppliesFlatAndMultiPointCalibration();
};

void FrameCodecTests::parsesValidHeader()
{
    const auto frame = makeFrame(1024U, false);
    SpectrumFrameHeader header;
    SpectrumFrameParseError error = SpectrumFrameParseError::None;
    QVERIFY(parseSpectrumFrameHeader(frame.data(), frame.size(), header, error));
    QVERIFY(error == SpectrumFrameParseError::None);
    QCOMPARE(header.magic, kSpectrumFrameMagic);
    QCOMPARE(header.version, kSpectrumFrameVersion);
    QCOMPARE(header.headerBytes, kSpectrumFrameHeaderBytes);
    QCOMPARE(header.frameBytes, std::uint32_t(2112U));
    QCOMPARE(header.binCount, std::uint32_t(1024U));
    QCOMPARE(header.spanHz, std::uint64_t(9765625U));
    QCOMPARE(header.sequence, std::uint64_t(7U));
    QCOMPARE(header.traceMode, std::uint8_t(1U));
    QCOMPARE(header.accumulationFrames, std::uint16_t(80U));
    QCOMPARE(header.windowType, std::uint8_t(4U));
    QCOMPARE(header.configEpoch, std::uint16_t(3U));
    QVERIFY(!header.fftShift());
}

void FrameCodecTests::rejectsBadMagic()
{
    auto data = makeFrame(1024U, false);
    data[0] = 0U;
    SpectrumFrameHeader header;
    SpectrumFrameParseError error = SpectrumFrameParseError::None;
    QVERIFY(!parseSpectrumFrameHeader(data.data(), data.size(), header, error));
    QVERIFY(error == SpectrumFrameParseError::BadMagic);
}

void FrameCodecTests::rejectsBadVersion()
{
    auto data = makeFrame(1024U, false);
    writeLe16(data, 0x04U, 3U);
    SpectrumFrameHeader header;
    SpectrumFrameParseError error = SpectrumFrameParseError::None;
    QVERIFY(!parseSpectrumFrameHeader(data.data(), data.size(), header, error));
    QVERIFY(error == SpectrumFrameParseError::BadVersion);
}

void FrameCodecTests::rejectsBadFrameBytes()
{
    auto data = makeFrame(1024U, false);
    writeLe32(data, 0x08U, 1234U);
    SpectrumFrameHeader header;
    SpectrumFrameParseError error = SpectrumFrameParseError::None;
    QVERIFY(!parseSpectrumFrameHeader(data.data(), data.size(), header, error));
    QVERIFY(error == SpectrumFrameParseError::BadFrameBytes);
}

void FrameCodecTests::rejectsBadBinCount()
{
    auto data = makeFrame(1024U, false);
    writeLe32(data, 0x30U, 1000U);
    SpectrumFrameHeader header;
    SpectrumFrameParseError error = SpectrumFrameParseError::None;
    QVERIFY(!parseSpectrumFrameHeader(data.data(), data.size(), header, error));
    QVERIFY(error == SpectrumFrameParseError::BadBinCount);
}

void FrameCodecTests::rejectsBadSpan()
{
    auto data = makeFrame(1024U, false);
    writeLe64(data, 0x28U, 0U);
    SpectrumFrameHeader header;
    SpectrumFrameParseError error = SpectrumFrameParseError::None;
    QVERIFY(!parseSpectrumFrameHeader(data.data(), data.size(), header, error));
    QVERIFY(error == SpectrumFrameParseError::BadSpan);
}

void FrameCodecTests::rejectsShortPayload()
{
    const auto data = makeFrame(1024U, false);
    SpectrumFrameHeader header;
    SpectrumFrameParseError error = SpectrumFrameParseError::None;
    QVERIFY(parseSpectrumFrameHeader(data.data(), data.size(), header, error));

    std::vector<std::int16_t> bins;
    QVERIFY(!copyInt16LogBins(data.data() + kSpectrumFrameHeaderBytes,
                              1024U,
                              header.binCount,
                              false,
                              bins,
                              error));
    QVERIFY(error == SpectrumFrameParseError::PayloadSizeMismatch);
}

void FrameCodecTests::rotatesNaturalOrderIntoCenteredOrder()
{
    const auto data = makeFrame(1024U, false);
    SpectrumFrameHeader header;
    SpectrumFrameParseError error = SpectrumFrameParseError::None;
    QVERIFY(parseSpectrumFrameHeader(data.data(), data.size(), header, error));

    std::vector<std::int16_t> bins;
    QVERIFY(copyInt16LogBins(data.data() + kSpectrumFrameHeaderBytes,
                             data.size() - kSpectrumFrameHeaderBytes,
                             header.binCount,
                             false,
                             bins,
                             error));
    QCOMPARE(bins.size(), std::size_t(1024U));
    QCOMPARE(bins[0], static_cast<std::int16_t>((512U % 200U) - 100U));
    QCOMPARE(bins[512], static_cast<std::int16_t>(0 - 100));
}

void FrameCodecTests::reducesInt16LogEnvelope()
{
    const std::vector<std::int16_t> bins { -1000, -2000, -500, -1500 };
    std::vector<EnvelopeColumn> columns;
    EnvelopeReducer::reduce(bins.data(), bins.size(), 2U, columns);
    QCOMPARE(columns.size(), std::size_t(2U));
    QCOMPARE(columns[0].minimum, -20.0F);
    QCOMPARE(columns[0].maximum, -10.0F);
    QCOMPARE(columns[1].minimum, -15.0F);
    QCOMPARE(columns[1].maximum, -5.0F);

    const std::vector<std::int16_t> calibratedBins { -6000 };
    EnvelopeReducer::reduce(calibratedBins.data(), calibratedBins.size(), 1U,
                            columns, -190.0F);
    QCOMPARE(columns[0].maximum, -250.0F);
}

void FrameCodecTests::pipelineAcceptsLogFramesWithoutDoubleTrace()
{
    SpectrumPipeline pipeline;
    pipeline.setTraceMode(TraceMode::MaxHold);

    auto first = std::make_shared<SpectrumFrame>();
    first->metadata.binCount = 1024U;
    first->metadata.centerFrequencyHz = 0.0;
    first->metadata.spanHz = 9.765625e6;
    first->logBins.assign(1024U, -1000);
    QVERIFY(pipeline.submit(first));
    QVERIFY(pipeline.latest() != nullptr);
    QCOMPARE(pipeline.latest()->metadata.publicationSequence, std::uint64_t(1U));
    QCOMPARE(pipeline.latest()->binDb(0), -10.0F);

    auto second = std::make_shared<SpectrumFrame>();
    second->metadata.binCount = 1024U;
    second->metadata.centerFrequencyHz = 0.0;
    second->metadata.spanHz = 9.765625e6;
    second->logBins.assign(1024U, -2000);
    QVERIFY(pipeline.submit(second));
    QCOMPARE(pipeline.latest()->metadata.publicationSequence, std::uint64_t(2U));
    QCOMPARE(pipeline.latest()->binDb(0), -20.0F);
}

void FrameCodecTests::measurementsUseLogBins()
{
    SpectrumFrame frame;
    frame.metadata.binCount = 4U;
    frame.metadata.centerFrequencyHz = 2.0;
    frame.metadata.spanHz = 4.0;
    frame.logBins = { -1000, -1000, -4000, -4000 };

    const auto peak = SpectrumMeasurements::peakInRange(frame, 0.0, 4.0);
    QVERIFY(peak.valid);
    QCOMPARE(peak.bin, std::size_t(0U));
    QCOMPARE(peak.amplitude, -10.0F);

    const auto power = SpectrumMeasurements::channelPowerInRange(frame, 0.0, 4.0);
    QVERIFY(power.valid);
    QVERIFY(power.integratedBins == 4U);
    QVERIFY(power.value > -7.1 && power.value < -6.9);
}

void FrameCodecTests::plRegisterMapWritesConfiguration()
{
    std::array<std::uint32_t, 2048U> memory {};
    PlRegisterMap registers;
    QVERIFY(registers.attachMemoryForTest(memory.data(), memory.size()));

    PlConfig config;
    config.centerFrequencyHz = 1'000'000'000ULL;
    config.spanHz = 200'000'000ULL;
    config.traceMode = 2U;
    config.accumulationFrames = 16U;
    config.windowType = 1U;
    config.calibrationOffsetQ16_16 = -32768;
    config.configEpoch = 7U;
    config.dmaMode = 2U;
    config.cicRate = 16U;
    config.cicTrunc = 33U;
    config.hbLevel = 3U;
    config.maxHoldFrames = 120U;
    config.ddsFrequencyHz = 1.5e6;
    QVERIFY(registers.writeConfig(config));

    QCOMPARE(memory[kPlRegCenterLow / 4U], std::uint32_t(1'000'000'000U));
    QCOMPARE(memory[kPlRegCenterHigh / 4U], std::uint32_t(0U));
    QCOMPARE(memory[kPlRegSpanLow / 4U], std::uint32_t(200'000'000U));
    QCOMPARE(memory[kPlRegTraceAccum / 4U],
             (std::uint32_t(16U) << 8U) | 2U);
    QCOMPARE(memory[kPlRegWindow / 4U], std::uint32_t(1U));
    QCOMPARE(memory[kPlRegCommit / 4U], std::uint32_t(1U));
    QCOMPARE(memory[kPlRegDdsPhaseHigh / 4U], std::uint32_t(0x004EU));
    QCOMPARE(memory[kPlRegDdsPhaseLow / 4U], std::uint32_t(0xA4A9U));
    QCOMPARE(memory[kPlRegDmaMode / 4U], std::uint32_t(2U));
    QCOMPARE(memory[kPlRegCicRate / 4U], std::uint32_t(16U));
    QCOMPARE(memory[kPlRegCicTrunc / 4U], std::uint32_t(33U));
    QCOMPARE(memory[kPlRegHbLevel / 4U], std::uint32_t(3U));
    QCOMPARE(memory[kPlRegMaxHoldFrames / 4U], std::uint32_t(120U));
    QCOMPARE(memory[kPlRegDdsResync / 4U], std::uint32_t(0U));
    QCOMPARE(memory[kPlRegCicConfigValid / 4U], std::uint32_t(0U));

    const PlConfig readBack = registers.readConfig();
    QCOMPARE(readBack.centerFrequencyHz, config.centerFrequencyHz);
    QCOMPARE(readBack.spanHz, config.spanHz);
    QCOMPARE(readBack.traceMode, config.traceMode);
    QCOMPARE(readBack.accumulationFrames, config.accumulationFrames);
    QCOMPARE(readBack.windowType, config.windowType);
    QCOMPARE(readBack.calibrationOffsetQ16_16,
             config.calibrationOffsetQ16_16);
    QCOMPARE(readBack.configEpoch, config.configEpoch);
    QCOMPARE(readBack.dmaMode, config.dmaMode);
    QCOMPARE(readBack.cicRate, config.cicRate);
    QCOMPARE(readBack.cicTrunc, config.cicTrunc);
    QCOMPARE(readBack.hbLevel, config.hbLevel);
    QCOMPARE(readBack.maxHoldFrames, config.maxHoldFrames);
    QVERIFY(std::abs(readBack.ddsFrequencyHz - 1.5e6) < 0.1);

    // A second commit must remain effective even though the PS-visible commit
    // level was already 1 at the end of the first transaction.
    config.configEpoch = 8U;
    config.maxHoldFrames = 64U;
    QVERIFY(registers.writeConfig(config));
    QCOMPARE(memory[kPlRegCommit / 4U], std::uint32_t(1U));
    QCOMPARE(registers.readConfig().configEpoch, std::uint16_t(8U));
    QCOMPARE(registers.readConfig().maxHoldFrames, std::uint16_t(64U));

    // Runtime soft update: frame metadata and Max Hold may change without
    // touching the DDS/CIC/HB datapath registers.
    PlConfig soft = config;
    soft.centerFrequencyHz = 2'400'000'000ULL;
    soft.accumulationFrames = 32U;
    soft.maxHoldFrames = 32U;
    soft.configEpoch = 9U;
    QVERIFY(registers.writeFrameConfig(soft));
    QCOMPARE(registers.readConfig().centerFrequencyHz, soft.centerFrequencyHz);
    QCOMPARE(registers.readConfig().accumulationFrames,
             soft.accumulationFrames);
    QCOMPARE(registers.readConfig().maxHoldFrames, soft.maxHoldFrames);
    QCOMPARE(registers.readConfig().configEpoch, soft.configEpoch);
    QCOMPARE(registers.readConfig().dmaMode, std::uint8_t(2U));
    QCOMPARE(registers.readConfig().cicRate, std::uint16_t(16U));
    QCOMPARE(registers.readConfig().hbLevel, std::uint8_t(3U));

    // CIC=1 is the wideband bypass and must not be clamped to 4.
    PlConfig wide = config;
    wide.cicRate = 1U;
    wide.hbLevel = 0U;
    wide.configEpoch = 10U;
    QVERIFY(registers.writeConfig(wide));
    QCOMPARE(memory[kPlRegCicRate / 4U], std::uint32_t(1U));
    QCOMPARE(registers.readConfig().cicRate, std::uint16_t(1U));
    QCOMPARE(registers.readConfig().hbLevel, std::uint8_t(0U));

    // CIC 2/3 are not legal in the PL. They must be normalized to 4.
    PlConfig invalidCic = config;
    invalidCic.cicRate = 2U;
    invalidCic.configEpoch = 11U;
    QVERIFY(registers.writeConfig(invalidCic));
    QCOMPARE(memory[kPlRegCicRate / 4U], std::uint32_t(4U));

    // Config sequencer status is exposed read-only to the PS.
    memory[kPlRegConfigStatus / 4U] = 1U;
    bool busy = false;
    QVERIFY(registers.readConfigBusy(busy));
    QVERIFY(busy);
    memory[kPlRegConfigStatus / 4U] = 0U;
    QVERIFY(registers.readConfigBusy(busy));
    QVERIFY(!busy);

    memory[kPlRegActiveEpoch / 4U] = 9U;
    std::uint16_t activeEpoch = 0U;
    QVERIFY(registers.readActiveEpoch(activeEpoch));
    QCOMPARE(activeEpoch, std::uint16_t(9U));
    QVERIFY(registers.waitForActiveEpoch(9U, 10));
    memory[kPlRegActiveEpoch / 4U] = 8U;
    QVERIFY(!registers.waitForActiveEpoch(9U, 0));
}

void FrameCodecTests::ddsPhaseAndSampleRateConversions()
{
    QCOMPARE(ddsPhaseStepWord(1.5e6), std::uint32_t(0x004EA4A9U));
    QVERIFY(std::abs(ddsFrequencyFromPhaseStep(0x004EA4A9U) - 1.5e6) < 0.1);
    QCOMPARE(ddsPhaseStepWord(625.0e6), std::uint32_t(0x80000000U));
    QCOMPARE(ddsPhaseStepWord(-1.0), std::uint32_t(0U));

    QCOMPARE(normalizeCicRate(0U), std::uint16_t(1U));
    QCOMPARE(normalizeCicRate(1U), std::uint16_t(1U));
    QCOMPARE(normalizeCicRate(2U), std::uint16_t(4U));
    QCOMPARE(normalizeCicRate(3U), std::uint16_t(4U));
    QCOMPARE(normalizeCicRate(4U), std::uint16_t(4U));
    QCOMPARE(normalizeCicRate(8192U), std::uint16_t(8192U));

    QCOMPARE(plDecimatedSampleRateHz(8U, 2U), 9765625.0);
    QCOMPARE(plDecimatedSampleRateHz(2U, 0U), 78125000.0);
    QCOMPARE(plDecimatedSampleRateHz(1U, 0U), 312500000.0);
    QCOMPARE(plDecimatedSampleRateHz(1U, 1U), 156250000.0);
    QCOMPARE(plDecimatedSampleRateHz(4U, 0U), 78125000.0);
    QCOMPARE(plDecimatedSampleRateHz(8192U, 6U), 596.04644775390625);
}

void FrameCodecTests::logBinsApplyCalibrationOffset()
{
    SpectrumFrame frame;
    frame.metadata.binCount = 2U;
    frame.metadata.calibrationOffsetDb = -190.0;
    frame.logBins = { -1000, -2000 };
    QCOMPARE(frame.binDb(0), -200.0F);
    QCOMPARE(frame.binDb(1), -210.0F);
}

void FrameCodecTests::normalizationIsZeroForReferenceConfiguration()
{
    // 1024 bins with the 4-term Blackman-Harris window is the configuration the
    // PL's constant dB trim was estimated on, so nothing is added there.
    QCOMPARE(normalizationOffsetDb(1024U, kWindowBlackmanHarris), 0.0);

    const auto bytes = makeFrame(1024U, true);
    SpectrumFrameHeader header;
    SpectrumFrameParseError error = SpectrumFrameParseError::None;
    QVERIFY(parseSpectrumFrameHeader(bytes.data(), bytes.size(), header, error));
    SpectrumFrame frame;
    QVERIFY(decodeFrame(header,
                        bytes.data() + kSpectrumFrameHeaderBytes,
                        bytes.size() - kSpectrumFrameHeaderBytes,
                        frame,
                        error));
    QCOMPARE(frame.metadata.normalizationDb, 0.0);
    QCOMPARE(frame.totalOffsetDb(), 0.0F);
}

void FrameCodecTests::normalizationCompensatesFftLength()
{
    // A windowed FFT peak grows as N * CG, i.e. +6.02 dB per doubling.
    const double offset4k = normalizationOffsetDb(4096U, kWindowBlackmanHarris);
    QVERIFY(std::abs(offset4k + 20.0 * std::log10(4.0)) < 1.0e-9);

    // The same tone must read the same dBFS at 1024 and 4096 bins even though
    // the raw payload is 12.04 dB higher at 4096.
    SpectrumFrame reference;
    reference.metadata.binCount = 1U;
    reference.metadata.calibrationOffsetDb = -190.0;
    reference.metadata.normalizationDb = normalizationOffsetDb(1024U, kWindowBlackmanHarris);
    reference.logBins = { -10000 };

    SpectrumFrame longer = reference;
    longer.metadata.normalizationDb = offset4k;
    longer.logBins = { static_cast<std::int16_t>(-10000 + 1204) };

    QVERIFY(std::abs(reference.binDb(0) - longer.binDb(0)) < 0.05F);
}

void FrameCodecTests::normalizationCompensatesWindowGain()
{
    const double offset = normalizationOffsetDb(1024U, kWindowBlackmanHarris)
        - normalizationOffsetDb(1024U, kWindowRectangular);
    // Rectangular passes 20*log10(1 / 0.358402) = 8.91 dB more signal, so the
    // rectified reading has to remove exactly that much.
    QVERIFY(std::abs(offset - 8.913) < 0.01);
}

void FrameCodecTests::windowFactorsMatchRtlCoefficients()
{
    // Measured from blackman_harris_1024_q17.coe (peak-normalised Q1.17).
    QVERIFY(std::abs(windowCoherentGain(kWindowBlackmanHarris) - 0.358402) < 1.0e-6);
    QVERIFY(std::abs(windowEnbwFactor(kWindowBlackmanHarris) - 2.0063) < 1.0e-4);

    const double rbwHz = 9765625.0 / 1024.0;
    QVERIFY(std::abs(rbwHz - 9536.743) < 0.01);
    QVERIFY(std::abs(rbwHz * windowEnbwFactor(kWindowBlackmanHarris) - 19133.7) < 1.0);
}

void FrameCodecTests::calibrationProfileReportsGainDrift()
{
    PlConfig config;
    QVERIFY(matchesCalibrationProfile(config));
    QCOMPARE(digitalGainDeltaDb(config), 0.0);

    // Five CIC stages: doubling the rate adds 100*log10(2) = 30.10 dB.
    PlConfig faster = config;
    faster.cicRate = 16U;
    QVERIFY(!matchesCalibrationProfile(faster));
    QVERIFY(std::abs(digitalGainDeltaDb(faster) - 30.103) < 0.01);

    // Five bits less truncation removes exactly the same amount.
    PlConfig lessTrunc = config;
    lessTrunc.cicTrunc = 26U;
    QVERIFY(std::abs(digitalGainDeltaDb(lessTrunc) - 30.103) < 0.01);

    PlConfig both = config;
    both.cicRate = 16U;
    both.cicTrunc = 26U;
    QVERIFY(std::abs(digitalGainDeltaDb(both) - 60.206) < 0.01);

    // The CIC bypass path is not comparable on a dB scale.
    PlConfig bypass = config;
    bypass.cicRate = 1U;
    QCOMPARE(digitalGainDeltaDb(bypass), 0.0);
}

void FrameCodecTests::plRegisterMapReadsDataPathDiagnostics()
{
    std::array<std::uint32_t, 2048U> memory {};
    PlRegisterMap registers;
    QVERIFY(registers.attachMemoryForTest(memory.data(), memory.size()));

    auto diagnostics = registers.readDiagnostics();
    QVERIFY(diagnostics.valid);
    QCOMPARE(diagnostics.frameDropCount, 0U);
    QVERIFY(!diagnostics.fftFifoOverflow);
    QVERIFY(!diagnostics.rfdcValidMismatch);

    memory[kPlRegFrameDropCount / 4U] = 42U;
    memory[kPlRegDataPathStatus / 4U] = 0x3U;
    memory[kPlRegFftCount / 4U] = 12345U;
    diagnostics = registers.readDiagnostics();
    QCOMPARE(diagnostics.frameDropCount, 42U);
    QCOMPARE(diagnostics.fftCount, 12345U);
    QVERIFY(diagnostics.fftFifoOverflow);
    QVERIFY(diagnostics.rfdcValidMismatch);
}

void FrameCodecTests::parsesV2HeaderAndDecodesRealtimeMetadata()
{
    constexpr std::uint32_t kBins = 1024U;
    const std::size_t frameBytes = spectrumFrameBytesForVersion(
        kBins, static_cast<std::uint8_t>(SpectrumDataFormat::Int16LogDb001),
        kSpectrumFrameVersionV2);
    QCOMPARE(frameBytes, std::size_t(2128U));

    std::vector<std::uint8_t> raw(frameBytes, 0U);
    writeLe32(raw, 0x00U, kSpectrumFrameMagic);
    writeLe16(raw, 0x04U, kSpectrumFrameVersionV2);
    writeLe16(raw, 0x06U, kSpectrumFrameHeaderBytesV2);
    writeLe32(raw, 0x08U, static_cast<std::uint32_t>(frameBytes));
    writeLe32(raw, 0x0CU, 0x00000101U); // natural order (fftShift=0)
    writeLe64(raw, 0x10U, 100U);
    writeLe64(raw, 0x18U, 50000U);
    writeLe64(raw, 0x20U, 1700000000ULL);
    writeLe64(raw, 0x28U, 156250000ULL);
    writeLe32(raw, 0x30U, kBins);
    raw[0x34U] = 1U;
    writeLe16(raw, 0x35U, 80U);
    raw[0x37U] = kWindowBlackmanHarris;
    writeLe32(raw, 0x38U, static_cast<std::uint32_t>(-12451840)); // -190.0 dB
    raw[0x3CU] = static_cast<std::uint8_t>(SpectrumDataFormat::Int16LogDb001);
    raw[0x3DU] = 0U;
    writeLe16(raw, 0x3EU, 4U);

    // V2 extension bytes 0x40..0x4F
    writeLe32(raw, 0x40U, 80U);    // fft_count
    writeLe16(raw, 0x44U, 50U);    // overlap_percent = 50%
    writeLe16(raw, 0x46U, 157U);   // raw peak_bin -> centered = 157 + 512 = 669
    writeLe32(raw, 0x48U, 12U);    // gap_count
    writeLe16(raw, 0x4CU, static_cast<std::uint16_t>(std::int16_t(13806))); // 138.06 - 190 = -51.94 dBFS
    writeLe16(raw, 0x4EU, 0U);

    writeLe16(raw, kSpectrumFrameHeaderBytesV2 + 157U * 2U,
              static_cast<std::uint16_t>(std::int16_t(13806)));

    SpectrumFrameHeader header;
    SpectrumFrameParseError error = SpectrumFrameParseError::None;
    QVERIFY(parseSpectrumFrameHeader(raw.data(), raw.size(), header, error));
    QVERIFY(header.hasV2Extension);
    QCOMPARE(header.version, kSpectrumFrameVersionV2);
    QCOMPARE(header.headerBytes, kSpectrumFrameHeaderBytesV2);
    QCOMPARE(header.fftCount, 80U);
    QCOMPARE(header.overlapPercent, std::uint16_t(50U));
    QCOMPARE(header.peakBin, std::uint16_t(157U));
    QCOMPARE(header.gapCount, 12U);
    QCOMPARE(header.peakLogDb001, std::int16_t(13806));

    SpectrumFrame frame;
    QVERIFY(decodeFrame(header, raw.data() + header.headerBytes,
                        raw.size() - header.headerBytes, frame, error));
    QVERIFY(frame.metadata.hasRealtimeMeta);
    QCOMPARE(frame.metadata.fftCount, 80U);
    QCOMPARE(frame.metadata.overlapPercent, std::uint16_t(50U));
    QCOMPARE(frame.metadata.gapCount, 12U);
    QCOMPARE(frame.metadata.peakBin, std::uint16_t(669U));
    QVERIFY(std::abs(frame.hardwarePeakDb() - frame.binDb(669U)) < 1.0e-4F);
    QVERIFY(std::abs(frame.hardwarePeakDb() - (-51.94F)) < 0.02F);
}

void FrameCodecTests::effectiveOverlapRespectsThroughputGuard()
{
    // 312.5 MSPS (CIC=1, HB=0) always clamps to 0%.
    QCOMPARE(effectiveOverlapPercent(1U, 0U, kPlOverlapModeAuto), std::uint16_t(0U));
    QCOMPARE(effectiveOverlapPercent(1U, 0U, kPlOverlapMode75), std::uint16_t(0U));
    // 156.25 MSPS (CIC=1, HB=1) supports up to 50%; Auto picks 50%, 75% clamps to 50%.
    QCOMPARE(effectiveOverlapPercent(1U, 1U, kPlOverlapModeAuto), std::uint16_t(50U));
    QCOMPARE(effectiveOverlapPercent(1U, 1U, kPlOverlapMode0), std::uint16_t(0U));
    QCOMPARE(effectiveOverlapPercent(1U, 1U, kPlOverlapMode75), std::uint16_t(50U));
    // Narrowband (<=78.125 MSPS) supports 0/50/75%; Auto picks 75%.
    QCOMPARE(effectiveOverlapPercent(8U, 2U, kPlOverlapModeAuto), std::uint16_t(75U));
    QCOMPARE(effectiveOverlapPercent(8U, 2U, kPlOverlapMode0), std::uint16_t(0U));
    QCOMPARE(effectiveOverlapPercent(8U, 2U, kPlOverlapMode50), std::uint16_t(50U));
    QCOMPARE(effectiveOverlapPercent(8U, 2U, kPlOverlapMode75), std::uint16_t(75U));
}

void FrameCodecTests::poiTrackerComputesWindowPoiAndMinPulse()
{
    // T_fft = 1024 / 312.5e6 = 3.2768 us
    const double tFft = fftWindowDurationSeconds(1024U, 312.5e6);
    QVERIFY(std::abs(tFft - 3.2768e-6) < 1.0e-10);
    // 0% overlap -> 2 * T_fft = 6.5536 us; 50% -> 1.5 * T_fft; 75% -> 1.25 * T_fft
    QVERIFY(std::abs(minFullAmplitudePulseSeconds(1024U, 312.5e6, 0U) - 2.0 * tFft) < 1.0e-10);
    QVERIFY(std::abs(minFullAmplitudePulseSeconds(1024U, 312.5e6, 50U) - 1.5 * tFft) < 1.0e-10);
    QVERIFY(std::abs(minFullAmplitudePulseSeconds(1024U, 312.5e6, 75U) - 1.25 * tFft) < 1.0e-10);

    PoiTracker tracker;
    // Frame 10 (baseline)
    tracker.observe(10U, 1U, 1024U, 9765625.0, 80U, 75U, 0U);
    QVERIFY(tracker.snapshot().valid);
    QCOMPARE(tracker.snapshot().poiPercent, 100.0);

    // Frame 15 (delta seq = 5 -> 400 FFTs, 0 gaps) -> POI = 100%
    tracker.observe(15U, 1U, 1024U, 9765625.0, 80U, 75U, 0U);
    QCOMPARE(tracker.snapshot().windowFftCount, std::uint64_t(400U));
    QCOMPARE(tracker.snapshot().windowGapCount, std::uint64_t(0U));
    QCOMPARE(tracker.snapshot().poiPercent, 100.0);

    // Frame 20 (delta seq = 5 -> +400 FFTs, +200 gaps) -> total 800 FFT / 200 gap -> 80%
    tracker.observe(20U, 1U, 1024U, 9765625.0, 80U, 75U, 200U);
    QCOMPARE(tracker.snapshot().windowFftCount, std::uint64_t(800U));
    QCOMPARE(tracker.snapshot().windowGapCount, std::uint64_t(200U));
    QVERIFY(std::abs(tracker.snapshot().poiPercent - 80.0) < 1.0e-6);

    // Epoch switch resets window cleanly
    tracker.observe(21U, 2U, 1024U, 9765625.0, 80U, 50U, 200U);
    QCOMPARE(tracker.snapshot().windowFftCount, std::uint64_t(0U));
    QCOMPARE(tracker.snapshot().windowGapCount, std::uint64_t(0U));
    QCOMPARE(tracker.snapshot().poiPercent, 100.0);
}

void FrameCodecTests::plRegisterMapWritesOverlapModeAndReadsFftCount()
{
    std::array<std::uint32_t, 2048U> memory {};
    PlRegisterMap registers;
    QVERIFY(registers.attachMemoryForTest(memory.data(), memory.size()));

    PlConfig cfg;
    cfg.overlapMode = kPlOverlapMode50;
    QVERIFY(registers.writeConfig(cfg));
    QCOMPARE(memory[kPlRegOverlapMode / 4U], std::uint32_t(kPlOverlapMode50));

    const PlConfig readBack = registers.readConfig();
    QCOMPARE(readBack.overlapMode, kPlOverlapMode50);
}

void FrameCodecTests::plRegisterMapWritesFftSizeMode()
{
    QCOMPARE(plFftSizeModeForBins(1024U), kPlFftSizeMode1024);
    QCOMPARE(plFftSizeModeForBins(4096U), kPlFftSizeMode4096);
    QCOMPARE(plBinsForFftSizeMode(kPlFftSizeMode1024), std::uint32_t(1024U));
    QCOMPARE(plBinsForFftSizeMode(kPlFftSizeMode4096), std::uint32_t(4096U));

    std::array<std::uint32_t, 2048U> memory {};
    PlRegisterMap registers;
    QVERIFY(registers.attachMemoryForTest(memory.data(), memory.size()));

    PlConfig cfg;
    cfg.fftSizeMode = kPlFftSizeMode4096;
    QVERIFY(registers.writeConfig(cfg));
    QCOMPARE(memory[kPlRegFftSizeMode / 4U], std::uint32_t(kPlFftSizeMode4096));

    const PlConfig readBack = registers.readConfig();
    QCOMPARE(readBack.fftSizeMode, kPlFftSizeMode4096);
}

void FrameCodecTests::rbwPlannerChoosesClosestAndPreservesSpanOnTies()
{
    const auto plans = enumerateHardwareRbwPlans(kWindowBlackmanHarris);
    QCOMPARE(plans.size(), std::size_t(32U));
    for (std::size_t i = 1; i < plans.size(); ++i) {
        QVERIFY(plans[i].rbwHz >= plans[i - 1].rbwHz);
    }

    // Exact RBW of (1024pt @ 9.765625 MHz) == (4096pt @ 39.0625 MHz) (~19.13 kHz).
    const double sharedRbw = 9765625.0 / 1024.0 * windowEnbwFactor(kWindowBlackmanHarris);
    const RbwPlan keepNarrow = chooseHardwareRbwPlan(sharedRbw, 9765625.0, kWindowBlackmanHarris);
    QCOMPARE(keepNarrow.fftPoints, std::uint32_t(1024U));
    QVERIFY(std::abs(keepNarrow.spanHz - 9765625.0) < 1.0);

    const RbwPlan keepWide = chooseHardwareRbwPlan(sharedRbw, 39062500.0, kWindowBlackmanHarris);
    QCOMPARE(keepWide.fftPoints, std::uint32_t(4096U));
    QVERIFY(std::abs(keepWide.spanHz - 39062500.0) < 1.0);

    // Finest RBW (~4.67 Hz) must select 4096-pt at CIC=8192, HB=2.
    const RbwPlan finest = chooseHardwareRbwPlan(1.0, 9765625.0, kWindowBlackmanHarris);
    QCOMPARE(finest.fftPoints, std::uint32_t(4096U));
    QCOMPARE(finest.cicRate, std::uint16_t(8192U));
    QCOMPARE(finest.hbLevel, std::uint8_t(2U));
}

void FrameCodecTests::v2Frame4096Matches1024AmplitudeWithPlComp()
{
    constexpr std::uint32_t kBins = 4096U;
    const std::size_t frameBytes = spectrumFrameBytesForVersion(
        kBins, static_cast<std::uint8_t>(SpectrumDataFormat::Int16LogDb001),
        kSpectrumFrameVersionV2);
    QCOMPARE(frameBytes, std::size_t(8272U));

    std::vector<std::uint8_t> raw(frameBytes, 0U);
    writeLe32(raw, 0x00U, kSpectrumFrameMagic);
    writeLe16(raw, 0x04U, kSpectrumFrameVersionV2);
    writeLe16(raw, 0x06U, kSpectrumFrameHeaderBytesV2);
    writeLe32(raw, 0x08U, static_cast<std::uint32_t>(frameBytes));
    writeLe32(raw, 0x0CU, 0x00000101U); // natural order
    writeLe64(raw, 0x10U, 200U);
    writeLe64(raw, 0x18U, 99999U);
    writeLe64(raw, 0x20U, 1000000000ULL);
    writeLe64(raw, 0x28U, 9765625ULL);
    writeLe32(raw, 0x30U, kBins);
    raw[0x34U] = 1U;
    writeLe16(raw, 0x35U, 80U);
    raw[0x37U] = kWindowBlackmanHarris;
    // PL adds +789131 (+12.0412 dB in Q16.16) to -12451840 (-190 dB) in 4096-pt mode.
    writeLe32(raw, 0x38U, static_cast<std::uint32_t>(-12451840 + 789131));
    raw[0x3CU] = static_cast<std::uint8_t>(SpectrumDataFormat::Int16LogDb001);
    raw[0x3DU] = 0U;
    writeLe16(raw, 0x3EU, 5U);

    writeLe32(raw, 0x40U, 80U);
    writeLe16(raw, 0x44U, 75U);
    writeLe16(raw, 0x46U, 3456U); // raw bin 3456 -> centered = 3456 - 2048 = 1408
    writeLe32(raw, 0x48U, 0U);
    writeLe16(raw, 0x4CU, static_cast<std::uint16_t>(std::int16_t(13806)));
    writeLe16(raw, 0x4EU, 0U);

    writeLe16(raw, kSpectrumFrameHeaderBytesV2 + 3456U * 2U,
              static_cast<std::uint16_t>(std::int16_t(13806)));

    SpectrumFrameHeader header;
    SpectrumFrameParseError error = SpectrumFrameParseError::None;
    QVERIFY(parseSpectrumFrameHeader(raw.data(), raw.size(), header, error));
    QCOMPARE(header.binCount, kBins);
    QCOMPARE(header.frameBytes, std::uint32_t(8272U));

    SpectrumFrame frame;
    QVERIFY(decodeFrame(header, raw.data() + header.headerBytes,
                        raw.size() - header.headerBytes, frame, error));
    QCOMPARE(frame.metadata.binCount, kBins);
    QCOMPARE(frame.metadata.peakBin, std::uint16_t(1408U));
    // 138.06 + (-190 + 12.0412) + (-12.0412) == -51.94 dBFS (matches 1024-pt exactly!)
    QVERIFY(std::abs(frame.binDb(1408U) - (-51.94F)) < 0.02F);
    QVERIFY(std::abs(frame.hardwarePeakDb() - frame.binDb(1408U)) < 1.0e-4F);
}

void FrameCodecTests::recommendedCicTruncAndGainZeroingAcrossAllSpans()
{
    QCOMPARE(recommendedCicTruncForRate(4U), std::uint8_t(26U));
    QCOMPARE(recommendedCicTruncForRate(8U), std::uint8_t(31U));
    QCOMPARE(recommendedCicTruncForRate(16U), std::uint8_t(36U));
    QCOMPARE(recommendedCicTruncForRate(4096U), std::uint8_t(76U));
    QCOMPARE(recommendedCicTruncForRate(8192U), std::uint8_t(80U)); // Hardware max ceiling

    // CIC=1 bypass is exactly +6.0206 dB (2^16 vs 2^15).
    QVERIFY(std::abs(datapathGainDeltaDb(1U, 31U) - 6.0205999) < 1.0e-4);
    // Power-of-two rates 4..4096 with auto trunc have 0.000 dB gain delta.
    for (const std::uint16_t rate : { 4U, 8U, 16U, 32U, 64U, 128U, 256U, 512U, 1024U, 2048U, 4096U }) {
        const std::uint8_t trunc = recommendedCicTruncForRate(rate);
        QVERIFY(std::abs(datapathGainDeltaDb(rate, trunc)) < 1.0e-6);
        QCOMPARE(compensatedCalibrationOffsetQ16_16(rate, trunc),
                 kPlDefaultCalibrationOffsetQ16_16);
    }
    // CIC=8192 hits trunc=80 ceiling -> +6.0206 dB residual; compensated 0x118 cancels it.
    QVERIFY(std::abs(datapathGainDeltaDb(8192U, 80U) - 6.0205999) < 1.0e-4);
    const std::int32_t comp8192 = compensatedCalibrationOffsetQ16_16(8192U, 80U);
    const double net8192 = static_cast<double>(comp8192) / 65536.0
        + datapathGainDeltaDb(8192U, 80U);
    QVERIFY(std::abs(net8192 - (-190.0)) < 1.0e-3);

    // CIC=1 bypass +6.0206 dB is also cancelled to -190.0 dB net.
    const std::int32_t compBypass = compensatedCalibrationOffsetQ16_16(1U, 31U);
    const double netBypass = static_cast<double>(compBypass) / 65536.0
        + datapathGainDeltaDb(1U, 31U);
    QVERIFY(std::abs(netBypass - (-190.0)) < 1.0e-3);
}

void FrameCodecTests::calibrationTableInterpolatesAndRoundTripsCsv()
{
    CalibrationTable table;
    std::string err;
    // Minimal user-authored MHz CSV with comments & out-of-order rows.
    const std::string userCsv =
        "# Bench test\n"
        "frequency_mhz,correction_db\n"
        "2000,4.0\n"
        "1000,2.0\n";
    QVERIFY2(table.loadFromCsvString(userCsv, err), err.c_str());
    QCOMPARE(table.size(), std::size_t(2U));
    QVERIFY(!table.isFlat());
    QVERIFY(std::abs(table.evaluateCorrectionDb(500.0e6) - 2.0) < 1.0e-6);  // low clamp
    QVERIFY(std::abs(table.evaluateCorrectionDb(1500.0e6) - 3.0) < 1.0e-6); // midpoint
    QVERIFY(std::abs(table.evaluateCorrectionDb(2500.0e6) - 4.0) < 1.0e-6); // high clamp

    // Round-trip through full 4-column CSV format.
    table.setNotes("ZU47DR RFADC0");
    const std::string exported = table.toCsvString();
    CalibrationTable reloaded;
    QVERIFY2(reloaded.loadFromCsvString(exported, err), err.c_str());
    QCOMPARE(reloaded.size(), std::size_t(2U));
    QCOMPARE(reloaded.notes(), std::string("ZU47DR RFADC0"));
    QVERIFY(std::abs(reloaded.evaluateCorrectionDb(1500.0e6) - 3.0) < 1.0e-4);
}

void FrameCodecTests::pipelineAppliesFlatAndMultiPointCalibration()
{
    SpectrumPipeline pipeline;

    auto makeLogFrame = []() {
        auto frame = std::make_shared<SpectrumFrame>();
        frame->metadata.sequence = 1U;
        frame->metadata.centerFrequencyHz = 1.5e9;
        frame->metadata.spanHz = 1.0e9; // 1.0 GHz .. 2.0 GHz
        frame->metadata.binCount = 4U;
        frame->metadata.calibrationOffsetDb = -190.0;
        frame->metadata.normalizationDb = 0.0;
        frame->metadata.unit = AmplitudeUnit::Dbfs;
        frame->metadata.calibrated = false;
        frame->metadata.hasRealtimeMeta = true;
        frame->metadata.peakBin = 3U;
        frame->metadata.peakLogDb001 = 15000; // -40.00 dBFS raw
        frame->logBins = { 15000, 15000, 15000, 15000 }; // all -40.00 dBFS
        return frame;
    };

    // Uncalibrated baseline
    QVERIFY(pipeline.submit(makeLogFrame()));
    auto base = pipeline.latest();
    QVERIFY(base != nullptr);
    QCOMPARE(base->metadata.unit, AmplitudeUnit::Dbfs);
    QVERIFY(!base->metadata.calibrated);
    QVERIFY(std::abs(base->binDb(0) - (-40.0F)) < 0.02F);

    // Apply multi-point slope: 1.0 GHz -> +2.0 dB, 2.0 GHz -> +6.0 dB, plus +10 dB ext atten.
    // Bin centers: 1.125 GHz (+2.5), 1.375 GHz (+3.5), 1.625 GHz (+4.5), 1.875 GHz (+5.5).
    AmplitudeCalibrationConfig cal;
    cal.enabled = true;
    cal.displayUnit = AmplitudeUnit::Dbm;
    cal.externalAttenuationDb = 10.0;
    cal.table.setPoints({
        CalibrationPoint { 1.0e9, 2.0, -22.0, -20.0, true },
        CalibrationPoint { 2.0e9, 6.0, -26.0, -20.0, true }
    });
    pipeline.setAmplitudeCalibration(cal);

    // Immediate re-projection on paused latest frame!
    auto calFrame = pipeline.latest();
    QVERIFY(calFrame != nullptr);
    QCOMPARE(calFrame->metadata.unit, AmplitudeUnit::Dbm);
    QVERIFY(calFrame->metadata.calibrated);
    QVERIFY(std::abs(calFrame->binDb(0) - (-40.0F + 2.5F + 10.0F)) < 0.05F);
    QVERIFY(std::abs(calFrame->binDb(3) - (-40.0F + 5.5F + 10.0F)) < 0.05F);
    QVERIFY(std::abs(calFrame->hardwarePeakDb() - calFrame->binDb(3)) < 0.05F);

    // Uncalibrated snapshot stays untouched at -40.00 dBFS for re-calibration!
    auto rawFrame = pipeline.latestUncalibrated();
    QVERIFY(rawFrame != nullptr);
    QCOMPARE(rawFrame->metadata.unit, AmplitudeUnit::Dbfs);
    QVERIFY(std::abs(rawFrame->binDb(3) - (-40.0F)) < 0.02F);
}

} // namespace rtsa

QTEST_MAIN(rtsa::FrameCodecTests)

#include "tst_FrameCodec.moc"
