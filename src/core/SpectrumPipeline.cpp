#include "core/SpectrumPipeline.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <memory>

namespace rtsa {
namespace {

std::int16_t saturateAddInt16(const std::int16_t base,
                              const std::int16_t delta) noexcept
{
    const int sum = static_cast<int>(base) + static_cast<int>(delta);
    return static_cast<std::int16_t>(std::clamp(
        sum,
        static_cast<int>(std::numeric_limits<std::int16_t>::min()),
        static_cast<int>(std::numeric_limits<std::int16_t>::max())));
}

} // namespace

bool SpectrumPipeline::submit(const SpectrumFramePtr& frame)
{
    const auto start = std::chrono::steady_clock::now();
    const auto recordDuration = [this, start] {
        const auto nanoseconds = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - start).count();
        lastProcessingNanoseconds_.store(
            static_cast<std::uint64_t>(std::max<std::int64_t>(0, nanoseconds)),
            std::memory_order_relaxed);
    };
    submittedFrames_.fetch_add(1, std::memory_order_relaxed);
    if (!frame || !frame->isConsistent() || !frame->hasFiniteBins()
        || frame->metadata.binCount < 2
        || frame->metadata.spanHz <= 0.0
        || !std::isfinite(frame->metadata.centerFrequencyHz)
        || !std::isfinite(frame->metadata.spanHz)) {
        invalidFrames_.fetch_add(1, std::memory_order_relaxed);
        recordDuration();
        return false;
    }

    // DMA frames already contain a PL-detected trace. Do not apply a second
    // Max Hold/Average stage in the PS.
    auto processed = frame->usesLogBins()
        ? frame
        : traceProcessor_.process(frame);
    if (!processed) {
        processingDrops_.fetch_add(1, std::memory_order_relaxed);
        recordDuration();
        return false;
    }

    processed->metadata.publicationSequence =
        publishedFrames_.fetch_add(1, std::memory_order_relaxed) + 1U;
    if (processed->metadata.hasRealtimeMeta) {
        std::lock_guard<std::mutex> lock(poiMutex_);
        poiTracker_.observe(processed->metadata.sequence,
                            processed->metadata.configEpoch,
                            processed->metadata.binCount,
                            processed->metadata.spanHz,
                            processed->metadata.fftCount,
                            processed->metadata.overlapPercent,
                            processed->metadata.gapCount);
    }

    latestUncalibratedFrame_.publish(processed);
    auto output = applyCalibration(processed);
    latestFrame_.publish(output);
    recordDuration();
    return true;
}

void SpectrumPipeline::setTraceMode(const TraceMode mode)
{
    traceProcessor_.setMode(mode);
}

void SpectrumPipeline::setAverageCount(const std::size_t count)
{
    traceProcessor_.setAverageCount(count);
}

void SpectrumPipeline::resetTrace()
{
    traceProcessor_.reset();
}

void SpectrumPipeline::setAmplitudeCalibration(const AmplitudeCalibrationConfig& config)
{
    {
        std::lock_guard<std::mutex> lock(calibrationMutex_);
        calibration_ = config;
        ++calibrationRevision_;
        cachedRevision_ = 0U;
    }

    // Immediately re-project the latest cached frame so paused / single-shot
    // views reflect dBm/dBFS or new calibration curves without waiting for DMA.
    const ConstSpectrumFramePtr rawConst = latestUncalibratedFrame_.latest();
    if (rawConst) {
        auto rawCopy = std::make_shared<SpectrumFrame>(*rawConst);
        rawCopy->metadata.publicationSequence =
            publishedFrames_.fetch_add(1, std::memory_order_relaxed) + 1U;
        latestFrame_.publish(applyCalibration(rawCopy));
    }
}

AmplitudeCalibrationConfig SpectrumPipeline::amplitudeCalibration() const
{
    std::lock_guard<std::mutex> lock(calibrationMutex_);
    return calibration_;
}

SpectrumFramePtr SpectrumPipeline::applyCalibration(const SpectrumFramePtr& rawFrame)
{
    if (!rawFrame) {
        return rawFrame;
    }

    std::lock_guard<std::mutex> lock(calibrationMutex_);
    if (!calibration_.isActive()) {
        return rawFrame;
    }

    auto calibrated = std::make_shared<SpectrumFrame>(*rawFrame);
    calibrated->metadata.unit = calibration_.displayUnit;
    calibrated->metadata.calibrated = calibration_.isCalibrated();

    const std::uint32_t bins = calibrated->metadata.binCount;
    const double centerHz = calibrated->metadata.centerFrequencyHz;
    const double spanHz = calibrated->metadata.spanHz;
    const bool flat = !calibration_.enabled || calibration_.table.isFlat();

    if (flat) {
        const double totalOffset = calibration_.totalCorrectionDb(centerHz);
        if (calibrated->usesLogBins()) {
            calibrated->metadata.calibrationOffsetDb += totalOffset;
        } else {
            const float delta = static_cast<float>(totalOffset);
            for (float& value : calibrated->bins) {
                value += delta;
            }
        }
        return calibrated;
    }

    const bool cacheValid = (cachedRevision_ == calibrationRevision_)
        && (cachedBinCount_ == bins)
        && (std::abs(cachedCenterHz_ - centerHz) < 1.0)
        && (std::abs(cachedSpanHz_ - spanHz) < 1.0);
    if (!cacheValid) {
        cachedRevision_ = calibrationRevision_;
        cachedCenterHz_ = centerHz;
        cachedSpanHz_ = spanHz;
        cachedBinCount_ = bins;
        cachedCenterCorrectionDb_ = calibration_.totalCorrectionDb(centerHz);
        cachedLogDelta001_.resize(bins);
        cachedFloatCorrectionDb_.resize(bins);

        const double startHz = centerHz - spanHz * 0.5;
        const double binStepHz = spanHz / static_cast<double>(bins);
        for (std::uint32_t i = 0U; i < bins; ++i) {
            const double freqHz = startHz + (static_cast<double>(i) + 0.5) * binStepHz;
            const double totalAtBin = calibration_.totalCorrectionDb(freqHz);
            cachedFloatCorrectionDb_[i] = static_cast<float>(totalAtBin);
            const double residualDb = totalAtBin - cachedCenterCorrectionDb_;
            const long long scaled = std::llround(residualDb * 100.0);
            cachedLogDelta001_[i] = static_cast<std::int16_t>(std::clamp<long long>(
                scaled,
                static_cast<long long>(std::numeric_limits<std::int16_t>::min()),
                static_cast<long long>(std::numeric_limits<std::int16_t>::max())));
        }
    }

    if (calibrated->usesLogBins()) {
        calibrated->metadata.calibrationOffsetDb += cachedCenterCorrectionDb_;
        for (std::uint32_t i = 0U; i < bins; ++i) {
            calibrated->logBins[i] =
                saturateAddInt16(calibrated->logBins[i], cachedLogDelta001_[i]);
        }
        if (calibrated->metadata.hasRealtimeMeta
            && calibrated->metadata.peakBin < bins) {
            calibrated->metadata.peakLogDb001 = saturateAddInt16(
                calibrated->metadata.peakLogDb001,
                cachedLogDelta001_[calibrated->metadata.peakBin]);
        }
    } else {
        for (std::uint32_t i = 0U; i < bins; ++i) {
            calibrated->bins[i] += cachedFloatCorrectionDb_[i];
        }
    }
    return calibrated;
}

ConstSpectrumFramePtr SpectrumPipeline::latest() const noexcept
{
    return latestFrame_.latest();
}

ConstSpectrumFramePtr SpectrumPipeline::latestUncalibrated() const noexcept
{
    return latestUncalibratedFrame_.latest();
}

PipelineStatistics SpectrumPipeline::statistics() const noexcept
{
    return PipelineStatistics {
        submittedFrames_.load(std::memory_order_relaxed),
        publishedFrames_.load(std::memory_order_relaxed),
        invalidFrames_.load(std::memory_order_relaxed),
        processingDrops_.load(std::memory_order_relaxed),
        static_cast<double>(lastProcessingNanoseconds_.load(
            std::memory_order_relaxed)) / 1.0e6,
        0U
    };
}

PoiSnapshot SpectrumPipeline::poiSnapshot() const noexcept
{
    std::lock_guard<std::mutex> lock(poiMutex_);
    return poiTracker_.snapshot();
}

void SpectrumPipeline::clear()
{
    latestFrame_.clear();
    latestUncalibratedFrame_.clear();
    traceProcessor_.reset();
    std::lock_guard<std::mutex> lock(poiMutex_);
    poiTracker_.reset();
}

} // namespace rtsa
