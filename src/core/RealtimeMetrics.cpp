#include "core/RealtimeMetrics.h"
#include "core/PlRegisterMap.h"

#include <algorithm>
#include <cmath>

namespace rtsa {

std::uint16_t effectiveOverlapPercent(const std::uint16_t cicRate,
                                      const std::uint8_t hbLevel,
                                      const std::uint8_t overlapMode) noexcept
{
    const std::uint16_t normalizedCic = normalizeCicRate(cicRate);
    const std::uint8_t clampedHb = std::min<std::uint8_t>(hbLevel, 6U);

    if (normalizedCic == 1U && clampedHb == 0U) {
        return 0U;
    }
    if (normalizedCic == 1U && clampedHb == 1U) {
        return (overlapMode == kPlOverlapMode0) ? 0U : 50U;
    }

    switch (overlapMode) {
    case kPlOverlapMode0:
        return 0U;
    case kPlOverlapMode50:
        return 50U;
    case kPlOverlapMode75:
    case kPlOverlapModeAuto:
    default:
        return 75U;
    }
}

double fftWindowDurationSeconds(const std::uint32_t binCount,
                                const double sampleRateHz) noexcept
{
    if (binCount == 0U || !std::isfinite(sampleRateHz) || sampleRateHz <= 0.0) {
        return 0.0;
    }
    return static_cast<double>(binCount) / sampleRateHz;
}

double minFullAmplitudePulseSeconds(const std::uint32_t binCount,
                                    const double sampleRateHz,
                                    const std::uint16_t overlapPercent) noexcept
{
    const double tFft = fftWindowDurationSeconds(binCount, sampleRateHz);
    if (tFft <= 0.0) {
        return 0.0;
    }
    const double alpha = std::clamp(static_cast<double>(overlapPercent) / 100.0, 0.0, 0.99);
    return (2.0 - alpha) * tFft;
}

void PoiTracker::reset() noexcept
{
    ring_.fill(Sample {});
    writeIndex_ = 0U;
    count_ = 0U;
    sumFfts_ = 0U;
    sumGaps_ = 0U;
    hasPrev_ = false;
    prevSequence_ = 0U;
    prevGapCount_ = 0U;
    lastEpoch_ = 0U;
    latest_ = PoiSnapshot {};
}

void PoiTracker::observe(const std::uint64_t sequence,
                         const std::uint16_t configEpoch,
                         const std::uint32_t binCount,
                         const double spanHz,
                         const std::uint32_t fftCountPerFrame,
                         const std::uint16_t overlapPercent,
                         const std::uint32_t cumulativeGapCount) noexcept
{
    const std::uint32_t effectiveFft = std::max<std::uint32_t>(1U, fftCountPerFrame);

    // Reset sliding window when configuration epoch changes or sequence restarts.
    if (hasPrev_ && (configEpoch != lastEpoch_ || sequence <= prevSequence_)) {
        reset();
    }

    if (hasPrev_) {
        const std::uint64_t seqDelta = sequence - prevSequence_;
        // Guard against wildly stale jumps (e.g. replay loop wrap).
        if (seqDelta > 1000000ULL) {
            reset();
        } else {
            const std::uint64_t deltaFfts = seqDelta * static_cast<std::uint64_t>(effectiveFft);
            // Unsigned 32-bit wrap-safe delta; if datapath reset cleared gapCount
            // while sequence kept going, treat negative jump as 0 gap.
            const std::uint32_t rawGapDelta = cumulativeGapCount - prevGapCount_;
            const std::uint64_t deltaGaps = (rawGapDelta > 0x80000000U)
                ? 0ULL
                : static_cast<std::uint64_t>(rawGapDelta);

            if (count_ == kWindowCapacity) {
                sumFfts_ -= ring_[writeIndex_].ffts;
                sumGaps_ -= ring_[writeIndex_].gaps;
            } else {
                ++count_;
            }
            ring_[writeIndex_] = Sample { deltaFfts, deltaGaps };
            sumFfts_ += deltaFfts;
            sumGaps_ += deltaGaps;
            writeIndex_ = (writeIndex_ + 1U) % kWindowCapacity;
        }
    }

    hasPrev_ = true;
    prevSequence_ = sequence;
    prevGapCount_ = cumulativeGapCount;
    lastEpoch_ = configEpoch;

    latest_.valid = true;
    latest_.windowFftCount = sumFfts_;
    latest_.windowGapCount = sumGaps_;
    latest_.totalGapCount = cumulativeGapCount;
    latest_.overlapPercent = overlapPercent;
    latest_.fftCountPerFrame = effectiveFft;
    latest_.fftWindowSeconds = fftWindowDurationSeconds(binCount, spanHz);
    latest_.minPulse100PoiSeconds =
        minFullAmplitudePulseSeconds(binCount, spanHz, overlapPercent);

    const std::uint64_t totalEvents = sumFfts_ + sumGaps_;
    if (totalEvents > 0ULL) {
        latest_.poiPercent =
            100.0 * static_cast<double>(sumFfts_) / static_cast<double>(totalEvents);
    } else {
        latest_.poiPercent = 100.0;
    }
}

PoiSnapshot PoiTracker::snapshot() const noexcept
{
    return latest_;
}

} // namespace rtsa
