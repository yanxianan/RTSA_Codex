#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace rtsa {

// Overlap mode register (0x24C) encoding shared with PL spectrum_engine.v.
inline constexpr std::uint8_t kPlOverlapModeAuto = 0U;
inline constexpr std::uint8_t kPlOverlapMode0    = 1U;
inline constexpr std::uint8_t kPlOverlapMode50   = 2U;
inline constexpr std::uint8_t kPlOverlapMode75   = 3U;

// Mirrors the hardware throughput guard in spectrum_engine.v:
//   - CIC=1, HB=0 (312.5 MSPS): max 0%
//   - CIC=1, HB=1 (156.25 MSPS): max 50% (Auto -> 50%)
//   - total decimation >= 4 (<= 78.125 MSPS): 0% / 50% / 75% (Auto -> 75%)
std::uint16_t effectiveOverlapPercent(std::uint16_t cicRate,
                                      std::uint8_t hbLevel,
                                      std::uint8_t overlapMode) noexcept;

// Single FFT window duration: T_fft = N / fs.
double fftWindowDurationSeconds(std::uint32_t binCount,
                                double sampleRateHz) noexcept;

// Minimum signal duration guaranteed to be captured at full amplitude (100% POI)
// regardless of arrival phase: T_poi100 = (2 - overlap) * N / fs.
double minFullAmplitudePulseSeconds(std::uint32_t binCount,
                                    double sampleRateHz,
                                    std::uint16_t overlapPercent) noexcept;

struct PoiSnapshot {
    bool valid = false;
    double poiPercent = 100.0;          // 0.0 .. 100.0
    std::uint64_t windowFftCount = 0;   // FFTs accounted in sliding window
    std::uint64_t windowGapCount = 0;   // Gaps (dropped frames) in sliding window
    std::uint32_t totalGapCount = 0;    // Latest cumulative PL gap counter
    std::uint16_t overlapPercent = 0;
    std::uint32_t fftCountPerFrame = 0;
    double fftWindowSeconds = 0.0;
    double minPulse100PoiSeconds = 0.0;
};

// Sliding-window Probability-of-Intercept (POI) tracker driven by V2 frame metadata.
// Handles UI frame-rate throttling cleanly by scaling delta-sequence * fftCount.
class PoiTracker final {
public:
    static constexpr std::size_t kWindowCapacity = 64U;

    void reset() noexcept;

    void observe(std::uint64_t sequence,
                 std::uint16_t configEpoch,
                 std::uint32_t binCount,
                 double spanHz,
                 std::uint32_t fftCountPerFrame,
                 std::uint16_t overlapPercent,
                 std::uint32_t cumulativeGapCount) noexcept;

    PoiSnapshot snapshot() const noexcept;

private:
    struct Sample {
        std::uint64_t ffts = 0;
        std::uint64_t gaps = 0;
    };

    std::array<Sample, kWindowCapacity> ring_ {};
    std::size_t writeIndex_ = 0;
    std::size_t count_ = 0;
    std::uint64_t sumFfts_ = 0;
    std::uint64_t sumGaps_ = 0;

    bool hasPrev_ = false;
    std::uint64_t prevSequence_ = 0;
    std::uint32_t prevGapCount_ = 0;
    std::uint16_t lastEpoch_ = 0;

    PoiSnapshot latest_ {};
};

// P3 RBW planner: maps a desired RBW to the closest hardware (FFT, CIC, HB)
// combination while preserving preferredSpanHz when ties occur.
struct RbwPlan {
    std::uint32_t fftPoints = 1024U;
    std::uint16_t cicRate = 8U;
    std::uint8_t hbLevel = 2U;
    double spanHz = 9765625.0;
    double rbwHz = 0.0;
};

std::vector<RbwPlan> enumerateHardwareRbwPlans(std::uint8_t windowType = 4U);

RbwPlan chooseHardwareRbwPlan(double targetRbwHz,
                              double preferredSpanHz = 0.0,
                              std::uint8_t windowType = 4U) noexcept;

} // namespace rtsa
