#pragma once

#include "sources/ISpectrumSource.h"
#include "sources/SourceTypes.h"

#include <QString>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>

namespace rtsa {

// Replays a captured DMA dump through the normal frame contract. It lets the
// real acquisition payload (including its calibration offset, epoch changes and
// corrupt slots) drive the UI on a desktop, without a board attached.
class ReplaySpectrumSource final : public ISpectrumSource {
    Q_OBJECT

public:
    explicit ReplaySpectrumSource(QObject* parent = nullptr);
    ~ReplaySpectrumSource() override;

    ReplaySpectrumSource(const ReplaySpectrumSource&) = delete;
    ReplaySpectrumSource& operator=(const ReplaySpectrumSource&) = delete;

    void setFrameSink(FrameSink sink) override;

    void setSourcePath(const QString& path);
    QString sourcePath() const;

    // Frames per second emitted to the pipeline. 0 means "unthrottled".
    void setPlaybackRate(double framesPerSecond);
    double playbackRate() const noexcept;

    void setLooping(bool loop);
    bool looping() const noexcept;

    bool start(AcquisitionMode mode = AcquisitionMode::Continuous) override;
    void pause() override;
    void resume() override;
    void stop() override;

    SourceState state() const noexcept override;
    SourceStatistics statistics() const override;

private:
    void runGuarded() noexcept;
    void run();
    void setState(SourceState state);
    void wakeWorker() noexcept;

    mutable std::mutex mutex_;
    std::condition_variable wake_;
    FrameSink sink_;
    QString path_;
    double playbackRate_ = 60.0;
    bool looping_ = true;

    std::thread thread_;
    std::atomic<SourceState> state_ { SourceState::Initialized };
    std::atomic<bool> stopRequested_ { false };
    std::atomic<bool> paused_ { false };
    AcquisitionMode mode_ = AcquisitionMode::Continuous;

    std::atomic<std::uint64_t> producedFrames_ { 0 };
    std::atomic<std::uint64_t> producedBytes_ { 0 };
    std::atomic<std::uint64_t> droppedFrames_ { 0 };
    std::atomic<std::uint64_t> statisticsStopNs_ { 0 };

    std::chrono::steady_clock::time_point statisticsStart_;
    mutable std::mutex statisticsMutex_;
    mutable std::uint64_t lastStatisticsFrames_ = 0;
    mutable std::uint64_t lastStatisticsBytes_ = 0;
    mutable std::chrono::steady_clock::time_point lastStatisticsSample_;
};

} // namespace rtsa
