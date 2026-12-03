#include "core/SpectrumFrameCodec.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace rtsa {
namespace {

std::uint16_t readLe16(const std::uint8_t* data) noexcept
{
    return static_cast<std::uint16_t>(data[0])
        | static_cast<std::uint16_t>(static_cast<std::uint16_t>(data[1]) << 8U);
}

std::uint32_t readLe32(const std::uint8_t* data) noexcept
{
    return static_cast<std::uint32_t>(data[0])
        | (static_cast<std::uint32_t>(data[1]) << 8U)
        | (static_cast<std::uint32_t>(data[2]) << 16U)
        | (static_cast<std::uint32_t>(data[3]) << 24U);
}

std::uint64_t readLe64(const std::uint8_t* data) noexcept
{
    std::uint64_t value = 0;
    for (unsigned index = 0; index < 8U; ++index) {
        value |= static_cast<std::uint64_t>(data[index]) << (index * 8U);
    }
    return value;
}

} // namespace

std::size_t bytesPerSpectrumBin(const std::uint8_t dataFormat) noexcept
{
    switch (static_cast<SpectrumDataFormat>(dataFormat)) {
    case SpectrumDataFormat::Int16LogDb001:
        return 2U;
    case SpectrumDataFormat::Int32LogDbQ16_16:
    case SpectrumDataFormat::Int32LinearPower:
        return 4U;
    default:
        return 0U;
    }
}

std::uint16_t spectrumFrameHeaderBytesForVersion(const std::uint16_t version) noexcept
{
    switch (version) {
    case kSpectrumFrameVersionV1:
        return kSpectrumFrameHeaderBytesV1;
    case kSpectrumFrameVersionV2:
        return kSpectrumFrameHeaderBytesV2;
    default:
        return 0U;
    }
}

std::size_t spectrumFrameBytes(const std::uint32_t binCount,
                               const std::uint8_t dataFormat) noexcept
{
    return spectrumFrameBytesForVersion(binCount, dataFormat, kSpectrumFrameVersionV1);
}

std::size_t spectrumFrameBytesForVersion(const std::uint32_t binCount,
                                         const std::uint8_t dataFormat,
                                         const std::uint16_t version) noexcept
{
    const std::size_t headerBytes = spectrumFrameHeaderBytesForVersion(version);
    const std::size_t bytesPerBin = bytesPerSpectrumBin(dataFormat);
    if (headerBytes == 0U || bytesPerBin == 0U) {
        return 0U;
    }
    return headerBytes + static_cast<std::size_t>(binCount) * bytesPerBin;
}

bool isSupportedSpectrumBinCount(const std::uint32_t binCount) noexcept
{
    return binCount >= 1024U && binCount <= 65536U
        && (binCount & (binCount - 1U)) == 0U;
}

double windowEnbwFactor(const std::uint8_t windowType) noexcept
{
    // ENBW in bins = noise power gain / (coherent gain)^2. The value for the
    // Blackman-Harris type was measured from the RTL coefficient ROM
    // (blackman_harris_1024_q17.coe); the rest are the standard figures.
    switch (windowType) {
    case kWindowRectangular:
        return 1.0000;
    case kWindowHann:
        return 1.5000;
    case kWindowHamming:
        return 1.3628;
    case kWindowBlackman:
        return 1.7269;
    case kWindowBlackmanHarris:
        return 2.0063;
    case kWindowFlatTop:
        return 3.7702;
    default:
        return 1.0000;
    }
}

double windowCoherentGain(const std::uint8_t windowType) noexcept
{
    switch (windowType) {
    case kWindowRectangular:
        return 1.000000;
    case kWindowHann:
        return 0.500000;
    case kWindowHamming:
        return 0.540000;
    case kWindowBlackman:
        return 0.420000;
    case kWindowBlackmanHarris:
        // mean(w/peak) of blackman_harris_1024_q17.coe.
        return 0.358402;
    case kWindowFlatTop:
        return 0.215579;
    default:
        return 1.000000;
    }
}

double normalizationOffsetDb(const std::uint32_t binCount,
                             const std::uint8_t windowType) noexcept
{
    if (binCount == 0U) {
        return 0.0;
    }
    const double reference = static_cast<double>(kNormalizationReferenceBinCount)
        * windowCoherentGain(kNormalizationReferenceWindowType);
    const double current = static_cast<double>(binCount)
        * windowCoherentGain(windowType);
    if (reference <= 0.0 || current <= 0.0) {
        return 0.0;
    }
    // The peak bin of a windowed FFT grows as N * CG, so a longer FFT or a
    // window with more coherent gain pushes every reading up. Subtract that
    // growth relative to the reference configuration.
    return -20.0 * std::log10(current / reference);
}

bool parseSpectrumFrameHeader(const std::uint8_t* data,
                              const std::size_t availableBytes,
                              SpectrumFrameHeader& header,
                              SpectrumFrameParseError& error) noexcept
{
    header = SpectrumFrameHeader {};
    error = SpectrumFrameParseError::None;
    if (data == nullptr || availableBytes < kSpectrumFrameHeaderBytesV1) {
        error = SpectrumFrameParseError::BufferTooSmall;
        return false;
    }

    header.magic = readLe32(data + 0x00U);
    header.version = readLe16(data + 0x04U);
    header.headerBytes = readLe16(data + 0x06U);
    header.frameBytes = readLe32(data + 0x08U);
    header.flags = readLe32(data + 0x0CU);
    header.sequence = readLe64(data + 0x10U);
    header.timestampTicks = readLe64(data + 0x18U);
    header.centerFrequencyHz = static_cast<std::int64_t>(readLe64(data + 0x20U));
    header.spanHz = readLe64(data + 0x28U);
    header.binCount = readLe32(data + 0x30U);
    header.traceMode = data[0x34U];
    header.accumulationFrames = readLe16(data + 0x35U);
    header.windowType = data[0x37U];
    header.calibrationOffsetDbQ16_16 =
        static_cast<std::int32_t>(readLe32(data + 0x38U));
    header.dataFormat = data[0x3CU];
    header.unit = data[0x3DU];
    header.configEpoch = readLe16(data + 0x3EU);

    if (header.magic != kSpectrumFrameMagic) {
        error = SpectrumFrameParseError::BadMagic;
        return false;
    }
    const std::uint16_t expectedHeaderBytes =
        spectrumFrameHeaderBytesForVersion(header.version);
    if (expectedHeaderBytes == 0U) {
        error = SpectrumFrameParseError::BadVersion;
        return false;
    }
    if (header.headerBytes != expectedHeaderBytes) {
        error = SpectrumFrameParseError::BadHeaderBytes;
        return false;
    }
    if (availableBytes < expectedHeaderBytes) {
        error = SpectrumFrameParseError::BufferTooSmall;
        return false;
    }
    if (!isSupportedSpectrumBinCount(header.binCount)) {
        error = SpectrumFrameParseError::BadBinCount;
        return false;
    }
    if (header.spanHz == 0U) {
        error = SpectrumFrameParseError::BadSpan;
        return false;
    }
    const std::size_t expectedFrameBytes =
        spectrumFrameBytesForVersion(header.binCount, header.dataFormat, header.version);
    if (expectedFrameBytes == 0U) {
        error = SpectrumFrameParseError::UnsupportedDataFormat;
        return false;
    }
    if (header.frameBytes != expectedFrameBytes) {
        error = SpectrumFrameParseError::BadFrameBytes;
        return false;
    }

    if (header.version == kSpectrumFrameVersionV2) {
        header.hasV2Extension = true;
        header.fftCount = readLe32(data + 0x40U);
        header.overlapPercent = readLe16(data + 0x44U);
        header.peakBin = readLe16(data + 0x46U);
        header.gapCount = readLe32(data + 0x48U);
        header.peakLogDb001 = static_cast<std::int16_t>(readLe16(data + 0x4CU));
        header.reservedV2 = readLe16(data + 0x4EU);
    }
    return true;
}

bool copyInt16LogBins(const std::uint8_t* payload,
                      const std::size_t payloadBytes,
                      const std::uint32_t binCount,
                      const bool alreadyFftShifted,
                      std::vector<std::int16_t>& output,
                      SpectrumFrameParseError& error) noexcept
{
    error = SpectrumFrameParseError::None;
    const std::size_t requiredBytes =
        static_cast<std::size_t>(binCount) * sizeof(std::int16_t);
    if (payload == nullptr || payloadBytes < requiredBytes) {
        error = SpectrumFrameParseError::PayloadSizeMismatch;
        return false;
    }

    output.resize(binCount);
    // The host and PL are both little-endian. The contract fixes little-endian
    // for the wire format, and the Zynq PS is little-endian as well.
    std::memcpy(output.data(), payload, requiredBytes);

    if (!alreadyFftShifted && binCount > 1U) {
        const auto middle = output.begin() + static_cast<std::ptrdiff_t>(binCount / 2U);
        std::rotate(output.begin(), middle, output.end());
    }
    return true;
}

bool decodeFrame(const SpectrumFrameHeader& header,
                 const std::uint8_t* payload,
                 const std::size_t payloadBytes,
                 SpectrumFrame& frame,
                 SpectrumFrameParseError& error) noexcept
{
    if (!copyInt16LogBins(payload, payloadBytes, header.binCount,
                          header.fftShift(), frame.logBins, error)) {
        return false;
    }

    const double spanHz = static_cast<double>(header.spanHz);
    const double rbwHz = header.binCount > 0U
        ? spanHz / static_cast<double>(header.binCount)
        : 0.0;

    auto& metadata = frame.metadata;
    metadata.sequence = header.sequence;
    // The PL emits a 312.5 MHz tick counter; 3.2 ns per tick.
    metadata.timestampNs = header.timestampTicks != 0U
        ? static_cast<std::uint64_t>(static_cast<double>(header.timestampTicks) * 3.2)
        : 0U;
    metadata.plTimestampTicks = header.timestampTicks;
    metadata.centerFrequencyHz = static_cast<double>(header.centerFrequencyHz);
    metadata.spanHz = spanHz;
    metadata.rbwHz = rbwHz;
    metadata.enbwHz = rbwHz * windowEnbwFactor(header.windowType);
    metadata.calibrationOffsetDb =
        static_cast<double>(header.calibrationOffsetDbQ16_16) / 65536.0;
    metadata.normalizationDb =
        normalizationOffsetDb(header.binCount, header.windowType);
    metadata.binCount = header.binCount;
    metadata.accumulationFrames = std::max<std::uint16_t>(1U, header.accumulationFrames);
    metadata.traceMode = header.traceMode;
    metadata.windowType = header.windowType;
    metadata.dataFormat = header.dataFormat;
    metadata.configEpoch = header.configEpoch;
    metadata.configurationEpoch = header.configEpoch;
    metadata.fftShift = true;
    metadata.calibrated = header.calibrated();
    metadata.unit = header.unit == 1U ? AmplitudeUnit::Dbm
        : header.unit == 2U ? AmplitudeUnit::Dbc
        : AmplitudeUnit::Dbfs;
    metadata.flags = header.flags;

    if (header.hasV2Extension) {
        metadata.hasRealtimeMeta = true;
        metadata.fftCount = header.fftCount != 0U
            ? header.fftCount
            : static_cast<std::uint32_t>(metadata.accumulationFrames);
        metadata.overlapPercent = header.overlapPercent;
        metadata.gapCount = header.gapCount;
        const std::uint32_t rawPeak =
            header.binCount > 0U ? (header.peakBin % header.binCount) : 0U;
        const std::uint32_t centeredPeak = (!header.fftShift() && header.binCount > 1U)
            ? ((rawPeak + header.binCount / 2U) % header.binCount)
            : rawPeak;
        metadata.peakBin = static_cast<std::uint16_t>(centeredPeak);
        metadata.peakLogDb001 = header.peakLogDb001;
    } else {
        metadata.hasRealtimeMeta = false;
        metadata.fftCount = static_cast<std::uint32_t>(metadata.accumulationFrames);
        metadata.overlapPercent = 0U;
        metadata.gapCount = 0U;
        metadata.peakBin = 0U;
        metadata.peakLogDb001 = 0;
    }
    return true;
}

} // namespace rtsa
