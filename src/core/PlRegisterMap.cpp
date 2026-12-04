#include "core/PlRegisterMap.h"

#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstring>
#include <limits>
#include <thread>

#ifdef __linux__
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <filesystem>
#include <fstream>
#endif

namespace rtsa {
namespace {

constexpr std::size_t kRegisterWindowBytes = 8192U;
constexpr double kPhaseAccumulatorModulus = 4294967296.0;

// Physical base of the PL register window (axi_bram_ctrl_0 = 0xA0000000 on the
// ZU47DR design).  Only used when no usable UIO device is present: some
// PetaLinux images ship a uio_pdrv_genirq that never matches the "generic-uio"
// compatible string, so /sys/class/uio has no entry for the BRAM controller.
constexpr std::uint64_t kPlRegisterBasePhys = 0xA0000000ULL;

bool rangeAllowed(const std::uint32_t offset) noexcept
{
    return (offset % 4U) == 0U
        && (static_cast<std::size_t>(offset) + sizeof(std::uint32_t)
            <= kRegisterWindowBytes);
}

} // namespace

std::uint32_t ddsPhaseStepWord(const double frequencyHz) noexcept
{
    if (!std::isfinite(frequencyHz)) {
        return 0U;
    }
    const double clamped = std::clamp(
        frequencyHz, 0.0, kPlDdsEffectiveSampleRateHz * 0.5);
    const double word = clamped * kPhaseAccumulatorModulus
        / kPlDdsEffectiveSampleRateHz;
    return static_cast<std::uint32_t>(std::llround(word));
}

double ddsFrequencyFromPhaseStep(const std::uint32_t phaseStep) noexcept
{
    return static_cast<double>(phaseStep)
        * kPlDdsEffectiveSampleRateHz / kPhaseAccumulatorModulus;
}

std::uint16_t normalizeCicRate(const std::uint16_t cicRate) noexcept
{
    if (cicRate <= 1U) {
        return 1U;
    }
    return std::clamp<std::uint16_t>(cicRate, 4U, 8192U);
}

std::uint8_t recommendedCicTruncForRate(const std::uint16_t cicRate) noexcept
{
    const std::uint16_t normalized = normalizeCicRate(cicRate);
    if (normalized <= 1U) {
        return kPlCalibrationProfile.cicTrunc;
    }
    const double ratio = static_cast<double>(normalized)
        / static_cast<double>(kPlCalibrationProfile.cicRate);
    const long long recommended = static_cast<long long>(kPlCalibrationProfile.cicTrunc)
        + std::llround(5.0 * std::log2(ratio));
    return static_cast<std::uint8_t>(std::clamp<long long>(recommended, 0LL, 80LL));
}

double datapathGainDeltaDb(const std::uint16_t cicRate,
                           const std::uint8_t cicTrunc) noexcept
{
    const std::uint16_t normalized = normalizeCicRate(cicRate);
    if (normalized <= 1U) {
        return kPlCicBypassGainDeltaDb;
    }
    const double rate = static_cast<double>(normalized);
    const double referenceRate =
        static_cast<double>(normalizeCicRate(kPlCalibrationProfile.cicRate));
    const double cicDb = 100.0 * std::log10(rate / referenceRate);
    const double truncDb = -6.0205999132796240
        * (static_cast<double>(std::min<std::uint8_t>(cicTrunc, 80U))
           - static_cast<double>(kPlCalibrationProfile.cicTrunc));
    return cicDb + truncDb;
}

std::int32_t compensatedCalibrationOffsetQ16_16(
    const std::uint16_t cicRate,
    const std::uint8_t cicTrunc,
    const std::int32_t baseOffsetQ16_16) noexcept
{
    const double gainDeltaDb = datapathGainDeltaDb(cicRate, cicTrunc);
    const double compensated = static_cast<double>(baseOffsetQ16_16)
        - gainDeltaDb * 65536.0;
    const double clamped = std::clamp(
        compensated,
        static_cast<double>(std::numeric_limits<std::int32_t>::min()),
        static_cast<double>(std::numeric_limits<std::int32_t>::max()));
    return static_cast<std::int32_t>(std::llround(clamped));
}

double plDecimatedSampleRateHz(const std::uint16_t cicRate,
                               const std::uint8_t hbLevel) noexcept
{
    const double rate = static_cast<double>(normalizeCicRate(cicRate));
    const double halfbandDecimation = static_cast<double>(
        1ULL << std::min<std::uint8_t>(hbLevel, 6U));
    return kPlAdcSampleRateHz / (rate * halfbandDecimation);
}

std::uint8_t plFftSizeModeForBins(const std::uint32_t binCount) noexcept
{
    return (binCount >= 4096U) ? kPlFftSizeMode4096 : kPlFftSizeMode1024;
}

std::uint32_t plBinsForFftSizeMode(const std::uint8_t mode) noexcept
{
    return (mode == kPlFftSizeMode4096) ? 4096U : 1024U;
}

bool matchesCalibrationProfile(const PlConfig& config) noexcept
{
    return normalizeCicRate(config.cicRate)
               == normalizeCicRate(kPlCalibrationProfile.cicRate)
        && std::min<std::uint8_t>(config.hbLevel, 6U)
               == std::min<std::uint8_t>(kPlCalibrationProfile.hbLevel, 6U)
        && config.cicTrunc == kPlCalibrationProfile.cicTrunc;
}

double digitalGainDeltaDb(const PlConfig& config) noexcept
{
    // The CIC bypass path replaces the CIC with a fixed 16-bit shift, so the
    // two configurations are not comparable on a dB scale.
    if (config.cicRate <= 1U || kPlCalibrationProfile.cicRate <= 1U) {
        return 0.0;
    }
    const double rate = static_cast<double>(normalizeCicRate(config.cicRate));
    const double referenceRate =
        static_cast<double>(normalizeCicRate(kPlCalibrationProfile.cicRate));
    // Five CIC stages at unity differential delay: gain = R^5.
    const double cicDb = 100.0 * std::log10(rate / referenceRate);
    // Each truncation bit removes 6.0206 dB from the datapath.
    const double truncDb = -6.0205999132796240
        * (static_cast<double>(config.cicTrunc)
           - static_cast<double>(kPlCalibrationProfile.cicTrunc));
    return cicDb + truncDb;
}

PlRegisterMap::~PlRegisterMap()
{
    close();
}

bool PlRegisterMap::openDevMemFallback()
{
#ifdef __linux__
    const int fd = ::open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) {
        return false;
    }

    void* mapping = ::mmap(nullptr, kRegisterWindowBytes,
                           PROT_READ | PROT_WRITE, MAP_SHARED, fd,
                           static_cast<off_t>(kPlRegisterBasePhys));
    if (mapping == MAP_FAILED) {
        ::close(fd);
        return false;
    }

    fd_ = fd;
    memory_ = static_cast<volatile std::uint32_t*>(mapping);
    mappedBytes_ = kRegisterWindowBytes;
    words_ = mappedBytes_ / sizeof(std::uint32_t);
    ownsMemory_ = true;
    devicePath_ = "/dev/mem @ 0xA0000000";
    return true;
#else
    return false;
#endif
}

bool PlRegisterMap::open(const std::string& name)
{
    close();
#ifdef __linux__
    namespace fs = std::filesystem;
    std::string uioPath;
    std::string uioFallbackPath;
    std::error_code error;
    for (const auto& entry : fs::directory_iterator("/sys/class/uio", error)) {
        const std::string candidate = entry.path().string();
        std::ifstream nameFile(candidate + "/name");
        std::string candidateName;
        if (!nameFile || !std::getline(nameFile, candidateName)) {
            continue;
        }
        if (candidateName == name) {
            uioPath = candidate;
            break;
        }
        // mainline uio_pdrv_genirq ignores the "uio-name" DT property and
        // reports the node name instead (e.g. "axi_bram_ctrl").  Accept that
        // form too, so an image that does bind the node still works.
        if (uioFallbackPath.empty()
            && candidateName.find("bram") != std::string::npos) {
            uioFallbackPath = candidate;
        }
    }
    if (uioPath.empty()) {
        uioPath = uioFallbackPath;
    }
    if (error || uioPath.empty()) {
        // No UIO entry at all: talk to the PL window through /dev/mem.
        return openDevMemFallback();
    }

    const std::string device = "/dev/" + fs::path(uioPath).filename().string();
    const int fd = ::open(device.c_str(), O_RDWR | O_SYNC);
    if (fd < 0) {
        return false;
    }

    std::size_t mapBytes = kRegisterWindowBytes;
    std::ifstream sizeFile(uioPath + "/maps/map0/size");
    std::string sizeText;
    if (sizeFile && std::getline(sizeFile, sizeText)) {
        try {
            const auto reported = static_cast<std::size_t>(
                std::stoull(sizeText, nullptr, 0));
            if (reported >= sizeof(std::uint32_t)) {
                mapBytes = std::min(reported, kRegisterWindowBytes);
            }
        } catch (...) {
            // Keep the historical 8 KiB mapping when the attribute is not
            // present or is not parseable.
        }
    }

    void* mapping = ::mmap(nullptr, mapBytes,
                           PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mapping == MAP_FAILED) {
        ::close(fd);
        return false;
    }

    fd_ = fd;
    memory_ = static_cast<volatile std::uint32_t*>(mapping);
    mappedBytes_ = mapBytes;
    words_ = mappedBytes_ / sizeof(std::uint32_t);
    ownsMemory_ = true;
    devicePath_ = device;
    return true;
#else
    (void)name;
    return false;
#endif
}

void PlRegisterMap::close()
{
#ifdef __linux__
    if (ownsMemory_ && memory_ != nullptr && mappedBytes_ != 0U) {
        ::munmap(const_cast<std::uint32_t*>(memory_), mappedBytes_);
    }
    if (fd_ >= 0) {
        ::close(fd_);
    }
#endif
    memory_ = nullptr;
    words_ = 0U;
    mappedBytes_ = 0U;
    fd_ = -1;
    ownsMemory_ = false;
    devicePath_.clear();
}

bool PlRegisterMap::isOpen() const noexcept
{
    return memory_ != nullptr && words_ > 0U;
}

bool PlRegisterMap::attachMemoryForTest(std::uint32_t* memory,
                                        const std::size_t words) noexcept
{
    close();
    if (memory == nullptr || words == 0U) {
        return false;
    }
    memory_ = memory;
    words_ = std::min<std::size_t>(
        words, kRegisterWindowBytes / sizeof(std::uint32_t));
    mappedBytes_ = words_ * sizeof(std::uint32_t);
    ownsMemory_ = false;
    devicePath_.clear();
    return true;
}

bool PlRegisterMap::writeRegister(const std::uint32_t offset,
                                  const std::uint32_t value) noexcept
{
    if (!isOpen() || !rangeAllowed(offset)
        || (offset / sizeof(std::uint32_t)) >= words_) {
        return false;
    }
    memory_[offset / sizeof(std::uint32_t)] = value;
    return true;
}

bool PlRegisterMap::writeFrameFields(const PlConfig& config) noexcept
{
    bool ok = writeRegister(kPlRegCenterLow,
                            static_cast<std::uint32_t>(config.centerFrequencyHz));
    ok = writeRegister(kPlRegCenterHigh,
                       static_cast<std::uint32_t>(config.centerFrequencyHz >> 32U)) && ok;
    ok = writeRegister(kPlRegSpanLow,
                       static_cast<std::uint32_t>(config.spanHz)) && ok;
    ok = writeRegister(kPlRegSpanHigh,
                       static_cast<std::uint32_t>(config.spanHz >> 32U)) && ok;
    ok = writeRegister(kPlRegTraceAccum,
                       (static_cast<std::uint32_t>(config.accumulationFrames) << 8U)
                       | static_cast<std::uint32_t>(config.traceMode)) && ok;
    ok = writeRegister(kPlRegWindow,
                       static_cast<std::uint32_t>(config.windowType)) && ok;
    ok = writeRegister(kPlRegCalibration,
                       static_cast<std::uint32_t>(config.calibrationOffsetQ16_16)) && ok;
    ok = writeRegister(kPlRegConfigEpoch,
                       static_cast<std::uint32_t>(config.configEpoch)) && ok;
    // Centre frequency and NCO word travel together: the span the user sees and
    // the band the ADC actually down-converts must never disagree.
    ok = writeRegister(kPlRegNcoWordLow,
                       static_cast<std::uint32_t>(config.ncoFrequencyWord)) && ok;
    ok = writeRegister(kPlRegNcoWordHigh,
                       static_cast<std::uint32_t>(config.ncoFrequencyWord >> 32U)) && ok;
    return ok;
}

bool PlRegisterMap::writeFrameConfig(const PlConfig& config) noexcept
{
    if (!isOpen()) {
        return false;
    }

    bool ok = writeFrameFields(config);
    ok = writeRegister(kPlRegMaxHoldFrames,
                       static_cast<std::uint32_t>(config.maxHoldFrames)) && ok;
    std::uint32_t barrier = 0U;
    ok = readRegister(kPlRegConfigEpoch, barrier) && ok;
    if (!ok) {
        return false;
    }
    ok = writeRegister(kPlRegCommit, 0U) && ok;
    ok = writeRegister(kPlRegCommit, 1U) && ok;
    return ok;
}

bool PlRegisterMap::writeConfig(const PlConfig& config) noexcept
{
    if (!isOpen()) {
        return false;
    }

    const std::uint32_t dmaMode =
        static_cast<std::uint32_t>(std::clamp<std::uint8_t>(config.dmaMode, 1U, 3U));
    const std::uint32_t cicRate =
        static_cast<std::uint32_t>(normalizeCicRate(config.cicRate));
    const std::uint32_t cicTrunc =
        static_cast<std::uint32_t>(std::clamp<std::uint8_t>(
            config.cicTrunc, 0U, 80U));
    const std::uint32_t hbLevel =
        static_cast<std::uint32_t>(std::clamp<std::uint8_t>(
            config.hbLevel, 0U, 6U));
    const std::uint32_t phaseStep = ddsPhaseStepWord(config.ddsFrequencyHz);

    // Stage every datapath/header value first. The PL takes an atomic snapshot
    // only when COMMIT is written, then applies it at the next frame boundary.
    // DDS_RESYNC and CIC_VALID are PL-owned and are never written by the PS.
    bool ok = writeFrameFields(config);
    ok = writeRegister(kPlRegDdsPhaseHigh, phaseStep >> 16U) && ok;
    ok = writeRegister(kPlRegDdsPhaseLow, phaseStep & 0xFFFFU) && ok;
    ok = writeRegister(kPlRegCicRate, cicRate) && ok;
    ok = writeRegister(kPlRegDmaMode, dmaMode) && ok;
    ok = writeRegister(kPlRegCicTrunc, cicTrunc) && ok;
    ok = writeRegister(kPlRegHbLevel, hbLevel) && ok;
    ok = writeRegister(kPlRegMaxHoldFrames,
                       static_cast<std::uint32_t>(config.maxHoldFrames)) && ok;
    ok = writeRegister(kPlRegOverlapMode,
                       static_cast<std::uint32_t>(config.overlapMode & 0x03U)) && ok;
    ok = writeRegister(kPlRegFftSizeMode,
                       static_cast<std::uint32_t>(config.fftSizeMode & 0x03U)) && ok;

    // Flush posted UIO writes before the commit snapshot. The read also turns
    // a failed staging transaction into a visible error instead of committing
    // a partially written configuration.
    std::uint32_t barrier = 0U;
    ok = readRegister(kPlRegConfigEpoch, barrier) && ok;
    if (!ok) {
        return false;
    }

    // A fresh commit transaction always starts from 0. The PL snapshots the
    // staging bank on the following 0->1 write. This method is safe while DMA
    // is streaming: no ioctl, descriptor or ring-buffer operation is involved.
    ok = writeRegister(kPlRegCommit, 0U) && ok;
    ok = writeRegister(kPlRegCommit, 1U) && ok;
    return ok;
}

PlConfig PlRegisterMap::readConfig() const noexcept
{
    PlConfig config;
    if (!isOpen()) {
        return config;
    }

    const auto read = [this](const std::uint32_t offset) -> std::uint32_t {
        if (!rangeAllowed(offset) || (offset / sizeof(std::uint32_t)) >= words_) {
            return 0U;
        }
        return memory_[offset / sizeof(std::uint32_t)];
    };

    config.centerFrequencyHz =
        static_cast<std::uint64_t>(read(kPlRegCenterLow))
        | (static_cast<std::uint64_t>(read(kPlRegCenterHigh)) << 32U);
    config.spanHz =
        static_cast<std::uint64_t>(read(kPlRegSpanLow))
        | (static_cast<std::uint64_t>(read(kPlRegSpanHigh)) << 32U);
    const std::uint32_t traceAccum = read(kPlRegTraceAccum);
    config.traceMode = static_cast<std::uint8_t>(traceAccum & 0xFFU);
    config.accumulationFrames =
        static_cast<std::uint16_t>((traceAccum >> 8U) & 0xFFFFU);
    config.windowType = static_cast<std::uint8_t>(read(kPlRegWindow) & 0xFFU);
    config.calibrationOffsetQ16_16 =
        static_cast<std::int32_t>(read(kPlRegCalibration));
    config.configEpoch =
        static_cast<std::uint16_t>(read(kPlRegConfigEpoch) & 0xFFFFU);
    config.dmaMode = static_cast<std::uint8_t>(read(kPlRegDmaMode) & 0x0FU);
    config.cicRate =
        static_cast<std::uint16_t>(read(kPlRegCicRate) & 0xFFFFU);
    config.cicTrunc =
        static_cast<std::uint8_t>(read(kPlRegCicTrunc) & 0xFFU);
    config.hbLevel =
        static_cast<std::uint8_t>(read(kPlRegHbLevel) & 0x07U);
    config.maxHoldFrames =
        static_cast<std::uint16_t>(read(kPlRegMaxHoldFrames) & 0xFFFFU);
    config.ncoFrequencyWord =
        static_cast<std::uint64_t>(read(kPlRegNcoWordLow))
        | (static_cast<std::uint64_t>(read(kPlRegNcoWordHigh)) << 32U);
    config.overlapMode =
        static_cast<std::uint8_t>(read(kPlRegOverlapMode) & 0x03U);
    config.fftSizeMode =
        static_cast<std::uint8_t>(read(kPlRegFftSizeMode) & 0x03U);
    const std::uint32_t phaseStep =
        (read(kPlRegDdsPhaseHigh) << 16U)
        | (read(kPlRegDdsPhaseLow) & 0xFFFFU);
    config.ddsFrequencyHz = ddsFrequencyFromPhaseStep(phaseStep);
    return config;
}

bool PlRegisterMap::readRegister(const std::uint32_t offset,
                                 std::uint32_t& value) const noexcept
{
    if (!isOpen() || !rangeAllowed(offset)
        || (offset / sizeof(std::uint32_t)) >= words_) {
        return false;
    }
    value = memory_[offset / sizeof(std::uint32_t)];
    return true;
}

bool PlRegisterMap::readConfigBusy(bool& busy) const noexcept
{
    std::uint32_t value = 0U;
    if (!readRegister(kPlRegConfigStatus, value)) {
        return false;
    }
    busy = (value & 1U) != 0U;
    return true;
}

bool PlRegisterMap::readActiveEpoch(std::uint16_t& epoch) const noexcept
{
    std::uint32_t value = 0U;
    if (!readRegister(kPlRegActiveEpoch, value)) {
        return false;
    }
    epoch = static_cast<std::uint16_t>(value & 0xFFFFU);
    return true;
}

PlRegisterMap::Diagnostics PlRegisterMap::readDiagnostics() const noexcept
{
    Diagnostics diagnostics;
    std::uint32_t drops = 0U;
    std::uint32_t status = 0U;
    std::uint32_t fftCount = 0U;
    if (!readRegister(kPlRegFrameDropCount, drops)
        || !readRegister(kPlRegDataPathStatus, status)) {
        return diagnostics;
    }
    readRegister(kPlRegFftCount, fftCount);
    diagnostics.frameDropCount = drops;
    diagnostics.fftCount = fftCount;
    diagnostics.fftFifoOverflow = (status & 0x1U) != 0U;
    diagnostics.rfdcValidMismatch = (status & 0x2U) != 0U;
    diagnostics.valid = true;
    return diagnostics;
}

bool PlRegisterMap::waitForActiveEpoch(const std::uint16_t epoch,
                                       const int timeoutMs) const noexcept
{
    const auto deadline = std::chrono::steady_clock::now()
        + std::chrono::milliseconds(std::max(0, timeoutMs));
    do {
        std::uint16_t active = 0U;
        if (readActiveEpoch(active) && active == epoch) {
            return true;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (true);
    return false;
}

std::string PlRegisterMap::devicePath() const
{
    return devicePath_;
}

} // namespace rtsa
