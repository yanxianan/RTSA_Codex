#include "sources/ReplaySpectrumSource.h"

#include "core/FrameDumpReader.h"

#include <QDebug>

#include <algorithm>
#include <cmath>
#include <iterator>

namespace rtsa {
namespace {

constexpr double kMinimumPeriodSeconds = 1.0e-6;

std::uint64_t monotonicNanoseconds() noexcept
{
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
}

} // namespace

ReplaySpectrumSource::ReplaySpectrumSource(QObject* parent)
    : ISpectrumSource(parent)
{
    statisticsStart_ = std::chrono::steady_clock::now();
    lastStatisticsSample_ = statisticsStart_;
}

ReplaySpectrumSource::~ReplaySpectrumSource()
{
    stop();
}

void ReplaySpectrumSource::setFrameSink(FrameSink sink)
{
    std::lock_guard<std::mutex> lock(mutex_);
    sink_ = std::move(sink);
}

void ReplaySpectrumSource::setSourcePath(const QString& path)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        path_ = path;
    }
    wakeWorker();
}

QString ReplaySpectrumSource::sourcePath() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return path_;
}

void ReplaySpectrumSource::setPlaybackRate(const double framesPerSecond)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        playbackRate_ = std::isfinite(framesPerSecond)
            ? std::clamp(framesPerSecond, 0.0, 1000.0)
            : 60.0;
    }
    wakeWorker();
}

double ReplaySpectrumSource::playbackRate() const noexcept
{
    std::lock_guard<std::mutex> lock(mutex_);
    return playbackRate_;
}

void ReplaySpectrumSource::setLooping(const bool loop)
{
    std::lock_guard<std::mutex> lock(mutex_);
    looping_ = loop;
}

bool ReplaySpectrumSource::looping() const noexcept
{
    std::lock_guard<std::mutex> lock(mutex_);
    return looping_;
}

bool ReplaySpectrumSource::start(const AcquisitionMode mode)
{
    if (thread_.joinable()) {
        if (state() != SourceState::Stopped && state() != SourceState::Error) {
            return true;
        }
        thread_.join();
    }

    QString path;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        path = path_;
    }
    if (path.trimmed().isEmpty()) {
        emit errorOccurred(QStringLiteral("回放数据源未指定文件。"));
        setState(SourceState::Error);
        return false;
    }

    stopRequested_.store(false, std::memory_order_release);
    paused_.store(false, std::memory_order_release);
    mode_ = mode;
    producedFrames_.store(0, std::memory_order_relaxed);
    producedBytes_.store(0, std::memory_order_relaxed);
    droppedFrames_.store(0, std::memory_order_relaxed);
    statisticsStopNs_.store(0, std::memory_order_relaxed);
    statisticsStart_ = std::chrono::steady_clock::now();
    {
        std::lock_guard<std::mutex> lock(statisticsMutex_);
        lastStatisticsFrames_ = 0;
        lastStatisticsBytes_ = 0;
        lastStatisticsSample_ = statisticsStart_;
    }

    setState(SourceState::Starting);
    try {
        thread_ = std::thread(&ReplaySpectrumSource::runGuarded, this);
    } catch (const std::exception& error) {
        setState(SourceState::Error);
        emit errorOccurred(QString::fromUtf8(error.what()));
        return false;
    }
    return true;
}

void ReplaySpectrumSource::pause()
{
    paused_.store(true, std::memory_order_release);
    wakeWorker();
    setState(SourceState::Paused);
}

void ReplaySpectrumSource::resume()
{
    paused_.store(false, std::memory_order_release);
    wakeWorker();
    setState(SourceState::Running);
}

void ReplaySpectrumSource::stop()
{
    stopRequested_.store(true, std::memory_order_release);
    wakeWorker();
    if (thread_.joinable()) {
        thread_.join();
    }
    setState(SourceState::Stopped);
}

void ReplaySpectrumSource::wakeWorker() noexcept
{
    wake_.notify_all();
}

SourceState ReplaySpectrumSource::state() const noexcept
{
    return state_.load(std::memory_order_acquire);
}

void ReplaySpectrumSource::setState(const SourceState state)
{
    const SourceState previous = state_.exchange(state, std::memory_order_acq_rel);
    if (previous != state) {
        emit stateChanged(static_cast<int>(state));
    }
}

SourceStatistics ReplaySpectrumSource::statistics() const
{
    const auto now = std::chrono::steady_clock::now();
    const auto frames = producedFrames_.load(std::memory_order_relaxed);
    const auto bytes = producedBytes_.load(std::memory_order_relaxed);
    const std::uint64_t stopNs = statisticsStopNs_.load(std::memory_order_relaxed);
    const auto stopTime = stopNs == 0
        ? now
        : std::chrono::steady_clock::time_point(
            std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                std::chrono::nanoseconds(stopNs)));
    const double uptime = std::max(0.0,
        std::chrono::duration<double>(stopTime - statisticsStart_).count());
    const double elapsed = std::max(1.0e-9, uptime);

    double intervalFrameRate = 0.0;
    double intervalBytesPerSecond = 0.0;
    {
        std::lock_guard<std::mutex> lock(statisticsMutex_);
        const double intervalSeconds = std::max(1.0e-9,
            std::chrono::duration<double>(now - lastStatisticsSample_).count());
        if (state() == SourceState::Running) {
            intervalFrameRate = static_cast<double>(frames - lastStatisticsFrames_)
                / intervalSeconds;
            intervalBytesPerSecond = static_cast<double>(bytes - lastStatisticsBytes_)
                / intervalSeconds;
        }
        lastStatisticsFrames_ = frames;
        lastStatisticsBytes_ = bytes;
        lastStatisticsSample_ = now;
    }

    SourceStatistics result;
    result.producedFrames = frames;
    result.producedBytes = bytes;
    result.droppedFrames = droppedFrames_.load(std::memory_order_relaxed);
    result.actualFrameRate = static_cast<double>(frames) / elapsed;
    result.bytesPerSecond = static_cast<double>(bytes) / elapsed;
    result.intervalFrameRate = intervalFrameRate;
    result.intervalBytesPerSecond = intervalBytesPerSecond;
    result.uptimeSeconds = uptime;
    return result;
}

void ReplaySpectrumSource::runGuarded() noexcept
{
    try {
        run();
    } catch (const std::exception& error) {
        emit errorOccurred(QString::fromUtf8(error.what()));
        setState(SourceState::Error);
    } catch (...) {
        emit errorOccurred(QStringLiteral("回放线程发生未知异常。"));
        setState(SourceState::Error);
    }
}

void ReplaySpectrumSource::run()
{
    QString path;
    double rate = 60.0;
    bool loop = true;
    FrameSink sink;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        path = path_;
        rate = playbackRate_;
        loop = looping_;
        sink = sink_;
    }

    FrameDumpReader reader;
    std::string error;
    if (!reader.openFile(path.toStdString(), error)) {
        emit errorOccurred(QStringLiteral("无法打开回放文件 %1：%2")
                               .arg(path, QString::fromStdString(error)));
        setState(SourceState::Error);
        return;
    }

    setState(SourceState::Running);
    const auto period = rate > 0.0
        ? std::chrono::duration_cast<std::chrono::steady_clock::duration>(
              std::chrono::duration<double>(1.0 / rate))
        : std::chrono::steady_clock::duration::zero();
    auto nextFrameTime = std::chrono::steady_clock::now();
    bool sawAnyFrame = false;

    while (!stopRequested_.load(std::memory_order_acquire)) {
        if (paused_.load(std::memory_order_acquire)) {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait_for(lock, std::chrono::milliseconds(5), [this] {
                return stopRequested_.load(std::memory_order_acquire)
                    || !paused_.load(std::memory_order_acquire);
            });
            nextFrameTime = std::chrono::steady_clock::now();
            continue;
        }

        FrameDumpEntry entry;
        if (!reader.next(entry)) {
            if (loop && sawAnyFrame) {
                reader.rewind();
                continue;
            }
            break;
        }
        if (!entry.frame) {
            // Keep scanning: a dump usually has a few corrupt slots.
            droppedFrames_.fetch_add(1, std::memory_order_relaxed);
            continue;
        }

        entry.frame->metadata.publicationSequence = 0U; // assigned by the pipeline
        entry.frame->metadata.timestampNs = monotonicNanoseconds();
        entry.frame->metadata.completionTimestampNs = entry.frame->metadata.timestampNs;

        if (!sawAnyFrame) {
            const auto peak = std::max_element(entry.frame->logBins.begin(),
                                               entry.frame->logBins.end());
            const std::size_t peakBin = peak == entry.frame->logBins.end()
                ? 0U
                : static_cast<std::size_t>(
                      std::distance(entry.frame->logBins.begin(), peak));
            qInfo("[REPLAY] 首帧解码成功: seq=%llu, bin_count=%u, span=%.3f MHz, "
                  "peak_bin=%zu, peak=%.2f dBFS",
                  static_cast<unsigned long long>(entry.header.sequence),
                  entry.header.binCount,
                  entry.frame->metadata.spanHz / 1.0e6,
                  peakBin,
                  static_cast<double>(entry.frame->binDb(peakBin)));
        }
        sawAnyFrame = true;

        if (sink) {
            static_cast<void>(sink(entry.frame));
            producedFrames_.fetch_add(1, std::memory_order_relaxed);
            producedBytes_.fetch_add(entry.header.frameBytes, std::memory_order_relaxed);
        } else {
            droppedFrames_.fetch_add(1, std::memory_order_relaxed);
        }

        if (mode_ == AcquisitionMode::SingleFrame) {
            stopRequested_.store(true, std::memory_order_release);
            break;
        }

        if (period != std::chrono::steady_clock::duration::zero()) {
            nextFrameTime += period;
            const auto now = std::chrono::steady_clock::now();
            if (nextFrameTime > now) {
                std::unique_lock<std::mutex> lock(mutex_);
                wake_.wait_until(lock, nextFrameTime, [this] {
                    return stopRequested_.load(std::memory_order_acquire)
                        || paused_.load(std::memory_order_acquire);
                });
            } else if (now - nextFrameTime > period * 8) {
                // Do not try to catch up after a long stall.
                nextFrameTime = now;
            }
        }
    }

    statisticsStopNs_.store(monotonicNanoseconds(), std::memory_order_relaxed);
    if (!sawAnyFrame && !stopRequested_.load(std::memory_order_acquire)) {
        emit errorOccurred(QStringLiteral("回放文件 %1 中没有可解码的 V1 帧。").arg(path));
        setState(SourceState::Error);
        return;
    }
    setState(SourceState::Stopped);
}

} // namespace rtsa
