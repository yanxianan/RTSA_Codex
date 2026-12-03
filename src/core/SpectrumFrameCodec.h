#pragma once

#include "core/SpectrumFrame.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace rtsa {

inline constexpr std::uint32_t kSpectrumFrameMagic = 0x52545341U;
inline constexpr std::uint16_t kSpectrumFrameVersion = 1U;
inline constexpr std::uint16_t kSpectrumFrameVersionV1 = 1U;
inline constexpr std::uint16_t kSpectrumFrameVersionV2 = 2U;
inline constexpr std::uint16_t kSpectrumFrameHeaderBytes = 64U;
inline constexpr std::uint16_t kSpectrumFrameHeaderBytesV1 = 64U;
inline constexpr std::uint16_t kSpectrumFrameHeaderBytesV2 = 80U;

enum class SpectrumDataFormat : std::uint8_t {
    Int16LogDb001 = 0,
    Int32LogDbQ16_16 = 1,
    Int32LinearPower = 2,
    Int16ComplexIq = 3,
    Int32ComplexIq = 4
};

enum class SpectrumFrameParseError {
    None,
    BufferTooSmall,
    BadMagic,
    BadVersion,
    BadHeaderBytes,
    BadFrameBytes,
    BadBinCount,
    BadSpan,
    UnsupportedDataFormat,
    PayloadSizeMismatch
};

struct SpectrumFrameHeader {
    std::uint32_t magic = 0;
    std::uint16_t version = 0;
    std::uint16_t headerBytes = 0;
    std::uint32_t frameBytes = 0;
    std::uint32_t flags = 0;
    std::uint64_t sequence = 0;
    std::uint64_t timestampTicks = 0;
    std::int64_t centerFrequencyHz = 0;
    std::uint64_t spanHz = 0;
    std::uint32_t binCount = 0;
    std::uint8_t traceMode = 0;
    std::uint16_t accumulationFrames = 1;
    std::uint8_t windowType = 0;
    std::int32_t calibrationOffsetDbQ16_16 = 0;
    std::uint8_t dataFormat = 0;
    std::uint8_t unit = 0;
    std::uint16_t configEpoch = 0;

    // V2 extension (bytes 0x40..0x4F, populated when version == 2).
    bool hasV2Extension = false;
    std::uint32_t fftCount = 0;
    std::uint16_t overlapPercent = 0;
    std::uint16_t peakBin = 0;
    std::uint32_t gapCount = 0;
    std::int16_t peakLogDb001 = 0;
    std::uint16_t reservedV2 = 0;

    bool fftShift() const noexcept { return (flags & (1U << 3U)) != 0U; }
    bool calibrated() const noexcept { return (flags & (1U << 2U)) != 0U; }
    bool iqCapture() const noexcept { return (flags & (1U << 5U)) != 0U; }
    bool overrange() const noexcept { return (flags & (1U << 6U)) != 0U; }
    bool fifoOverflow() const noexcept { return (flags & (1U << 7U)) != 0U; }
    bool frameValid() const noexcept { return (flags & (1U << 8U)) != 0U; }
};

std::size_t bytesPerSpectrumBin(std::uint8_t dataFormat) noexcept;
std::uint16_t spectrumFrameHeaderBytesForVersion(std::uint16_t version) noexcept;
std::size_t spectrumFrameBytes(std::uint32_t binCount,
                               std::uint8_t dataFormat) noexcept;
std::size_t spectrumFrameBytesForVersion(std::uint32_t binCount,
                                         std::uint8_t dataFormat,
                                         std::uint16_t version) noexcept;
bool isSupportedSpectrumBinCount(std::uint32_t binCount) noexcept;

// Window types as carried in the V1 header's window_type field.
inline constexpr std::uint8_t kWindowRectangular = 0U;
inline constexpr std::uint8_t kWindowHann = 1U;
inline constexpr std::uint8_t kWindowHamming = 2U;
inline constexpr std::uint8_t kWindowBlackman = 3U;
inline constexpr std::uint8_t kWindowBlackmanHarris = 4U;
inline constexpr std::uint8_t kWindowFlatTop = 5U;

// The PL's constant dB trim was estimated on this configuration, so the
// normalisation correction is exactly zero here.
inline constexpr std::uint32_t kNormalizationReferenceBinCount = 1024U;
inline constexpr std::uint8_t kNormalizationReferenceWindowType = kWindowBlackmanHarris;

// Equivalent noise bandwidth in bins (noise gain / coherent gain squared).
double windowEnbwFactor(std::uint8_t windowType) noexcept;

// Coherent gain of the window, normalised so the peak coefficient is 1.0.
double windowCoherentGain(std::uint8_t windowType) noexcept;

// dB to add to a raw bin value so that one bin keeps meaning "power in one
// RBW" when the FFT length or the window differs from the reference.
double normalizationOffsetDb(std::uint32_t binCount, std::uint8_t windowType) noexcept;

bool parseSpectrumFrameHeader(const std::uint8_t* data,
                              std::size_t availableBytes,
                              SpectrumFrameHeader& header,
                              SpectrumFrameParseError& error) noexcept;

bool copyInt16LogBins(const std::uint8_t* payload,
                      std::size_t payloadBytes,
                      std::uint32_t binCount,
                      bool alreadyFftShifted,
                      std::vector<std::int16_t>& output,
                      SpectrumFrameParseError& error) noexcept;

// Copy the payload into frame.logBins and fill every metadata field that the
// V1 header carries (sequence, centre/span, RBW, ENBW, unit, calibration,
// epoch, flags). Shared by the DMA source and the replay source so both paths
// interpret a frame identically.
bool decodeFrame(const SpectrumFrameHeader& header,
                 const std::uint8_t* payload,
                 std::size_t payloadBytes,
                 SpectrumFrame& frame,
                 SpectrumFrameParseError& error) noexcept;

} // namespace rtsa
