#pragma once

#include "core/CalibrationTable.h"
#include "core/LatestFrameStore.h"
#include "core/RealtimeMetrics.h"
#include "core/TraceProcessor.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

namespace rtsa {

struct PipelineStatistics {
    std::uint64_t submittedFrames = 0;
    std::uint64_t publishedFrames = 0;
    std::uint64_t invalidFrames = 0;
    std::uint64_t processingDrops = 0;
    double lastProcessingMilliseconds = 0.0;
    std::uint32_t queueDepth = 0;
};

class SpectrumPipeline final {
public:
    bool submit(const SpectrumFramePtr& frame);

    void setTraceMode(TraceMode mode);
    void setAverageCount(std::size_t count);
    void resetTrace();

    // User-side amplitude calibration (single-point or piecewise-linear CSV table)
    // plus dBFS/dBm unit selection and external attenuator offset.
    void setAmplitudeCalibration(const AmplitudeCalibrationConfig& config);
    AmplitudeCalibrationConfig amplitudeCalibration() const;

    ConstSpectrumFramePtr latest() const noexcept;
    // Latest frame before user amplitude calibration/dBm conversion (authoritative
    // uncalibrated dBFS snapshot used by the interactive calibration wizard).
    ConstSpectrumFramePtr latestUncalibrated() const noexcept;

    PipelineStatistics statistics() const noexcept;
    PoiSnapshot poiSnapshot() const noexcept;
    void clear();

private:
    SpectrumFramePtr applyCalibration(const SpectrumFramePtr& rawFrame);

    TraceProcessor traceProcessor_;
    LatestFrameStore latestFrame_;
    LatestFrameStore latestUncalibratedFrame_;
    mutable std::mutex poiMutex_;
    PoiTracker poiTracker_;

    mutable std::mutex calibrationMutex_;
    AmplitudeCalibrationConfig calibration_;
    std::uint64_t calibrationRevision_ = 0U;
    // Cached per-bin residual offsets (relative to center frequency) for non-flat tables.
    std::uint64_t cachedRevision_ = 0U;
    double cachedCenterHz_ = 0.0;
    double cachedSpanHz_ = 0.0;
    std::uint32_t cachedBinCount_ = 0U;
    double cachedCenterCorrectionDb_ = 0.0;
    std::vector<std::int16_t> cachedLogDelta001_;
    std::vector<float> cachedFloatCorrectionDb_;

    std::atomic<std::uint64_t> submittedFrames_ { 0 };
    std::atomic<std::uint64_t> publishedFrames_ { 0 };
    std::atomic<std::uint64_t> invalidFrames_ { 0 };
    std::atomic<std::uint64_t> processingDrops_ { 0 };
    std::atomic<std::uint64_t> lastProcessingNanoseconds_ { 0 };
};

} // namespace rtsa
