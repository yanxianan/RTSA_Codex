#pragma once

#include <cstddef>
#include <cstdint>
#include <cmath>
#include <memory>
#include <vector>

namespace rtsa {

enum SpectrumFrameFlag : std::uint32_t {
    SpectrumFrameTransient = 1U << 0U,
    SpectrumFrameInjectedInvalid = 1U << 1U,
    SpectrumFrameSequenceJump = 1U << 2U,
    SpectrumFrameBurst = 1U << 3U
};

enum class AmplitudeUnit : std::uint8_t {
    Dbfs,
    Dbm,
    Dbc,
    LinearPower
};

struct SpectrumMetadata {
    std::uint64_t sequence = 0;
    std::uint64_t publicationSequence = 0;
    std::uint64_t timestampNs = 0;
    std::uint64_t completionTimestampNs = 0;
    std::uint64_t plTimestampTicks = 0;
    double centerFrequencyHz = 1.0e9;
    double spanHz = 200.0e6;
    double rbwHz = 0.0;
    double enbwHz = 0.0;
    double calibrationOffsetDb = 0.0;
    // PS-side correction that keeps "one bin = power in one RBW" true when the
    // FFT length or the window changes. Zero for the reference configuration
    // (1024 bins, 4-term Blackman-Harris), which is what the PL's -190 dB trim
    // was estimated against. See docs/design/幅度语义与标定规范.md.
    double normalizationDb = 0.0;
    std::uint32_t binCount = 0;
    std::uint16_t accumulationFrames = 1;
    std::uint16_t configEpoch = 0;
    std::uint8_t traceMode = 0;
    std::uint8_t windowType = 0;
    std::uint8_t dataFormat = 0;
    AmplitudeUnit unit = AmplitudeUnit::Dbfs;
    bool calibrated = false;
    bool fftShift = false;
    std::uint32_t flags = 0;
    std::uint32_t configurationEpoch = 0;

    // P2 (V2 header) real-time frame metadata.
    bool hasRealtimeMeta = false;
    std::uint32_t fftCount = 0;
    std::uint16_t overlapPercent = 0;
    std::uint32_t gapCount = 0;
    std::uint16_t peakBin = 0;
    std::int16_t peakLogDb001 = 0;

    // 计算"帧到屏幕"延时用的时间基准，必须和 std::chrono::steady_clock 同源。
    //
    // DMA 帧的 timestampNs 来自 PL 的自由计数（自加载 bitstream 起算，按
    // 3.2 ns/tick 换算），而 completionTimestampNs 是驱动在 DMA 完成中断里取
    // 的 ktime（CLOCK_MONOTONIC）。两者直接相减会得到一个恒定假差值 —— 板上
    // 实测 P95 显示 198 s，实际就是"开机到加载 bitstream"的间隔。
    // 模拟/回放源没有完成时间戳时回退到 timestampNs。
    std::uint64_t latencyReferenceNs() const noexcept
    {
        return completionTimestampNs != 0U ? completionTimestampNs : timestampNs;
    }
};

struct SpectrumFrame {
    SpectrumMetadata metadata;

    // Simulation and legacy paths use float dB values.
    std::vector<float> bins;

    // DMA path uses int16 log values with 0.01 dB/LSB.
    // When non-empty, this vector is the authoritative spectrum payload.
    std::vector<std::int16_t> logBins;

    std::size_t binCount() const noexcept
    {
        return logBins.empty() ? bins.size() : logBins.size();
    }

    bool usesLogBins() const noexcept
    {
        return !logBins.empty();
    }

    // Everything that has to be added to an int16 log payload to obtain dBFS:
    // the PL calibration trim plus the PS-side RBW normalisation.
    float totalOffsetDb() const noexcept
    {
        return static_cast<float>(metadata.calibrationOffsetDb + metadata.normalizationDb);
    }

    float hardwarePeakDb() const noexcept
    {
        return static_cast<float>(metadata.peakLogDb001) * 0.01F + totalOffsetDb();
    }

    float binDb(const std::size_t index) const noexcept
    {
        if (index >= binCount()) {
            return -200.0F;
        }
        return usesLogBins()
            ? static_cast<float>(logBins[index]) * 0.01F + totalOffsetDb()
            : bins[index];
    }

    const std::int16_t* logBinData() const noexcept
    {
        return logBins.empty() ? nullptr : logBins.data();
    }

    bool isConsistent() const noexcept
    {
        const std::size_t count = binCount();
        if (metadata.binCount != count || count == 0U) {
            return false;
        }
        if (usesLogBins()) {
            return bins.empty();
        }
        return bins.size() == count;
    }

    bool hasFiniteBins() const noexcept
    {
        if (usesLogBins()) {
            return logBins.size() == binCount();
        }
        for (const float value : bins) {
            if (!std::isfinite(value)) {
                return false;
            }
        }
        return true;
    }

    double startFrequencyHz() const noexcept
    {
        return metadata.centerFrequencyHz - metadata.spanHz * 0.5;
    }

    double stopFrequencyHz() const noexcept
    {
        return metadata.centerFrequencyHz + metadata.spanHz * 0.5;
    }
};

using SpectrumFramePtr = std::shared_ptr<SpectrumFrame>;
using ConstSpectrumFramePtr = std::shared_ptr<const SpectrumFrame>;

} // namespace rtsa
