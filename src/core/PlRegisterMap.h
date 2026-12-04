#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace rtsa {

inline constexpr std::uint32_t kPlRegCenterLow = 0x100U;
inline constexpr std::uint32_t kPlRegCenterHigh = 0x104U;
inline constexpr std::uint32_t kPlRegSpanLow = 0x108U;
inline constexpr std::uint32_t kPlRegSpanHigh = 0x10CU;
inline constexpr std::uint32_t kPlRegTraceAccum = 0x110U;
inline constexpr std::uint32_t kPlRegWindow = 0x114U;
inline constexpr std::uint32_t kPlRegCalibration = 0x118U;
inline constexpr std::uint32_t kPlRegConfigEpoch = 0x11CU;
inline constexpr std::uint32_t kPlRegCommit = 0x120U;
inline constexpr std::uint32_t kPlRegConfigStatus = 0x130U;
inline constexpr std::uint32_t kPlRegActiveEpoch = 0x134U;

inline constexpr std::uint32_t kPlRegDdsPhaseHigh = 0x200U;
inline constexpr std::uint32_t kPlRegDdsPhaseLow = 0x204U;
// Reserved: DDS resync is generated inside the PL config sequencer.
inline constexpr std::uint32_t kPlRegDdsResync = 0x208U;
inline constexpr std::uint32_t kPlRegCicRate = 0x20CU;
inline constexpr std::uint32_t kPlRegDmaMode = 0x210U;
inline constexpr std::uint32_t kPlRegCicTrunc = 0x214U;
inline constexpr std::uint32_t kPlRegHbLevel = 0x218U;
// Reserved: CIC_VALID is generated inside the PL config sequencer.
inline constexpr std::uint32_t kPlRegCicConfigValid = 0x21CU;
inline constexpr std::uint32_t kPlRegCicConfigBusy = 0x220U;
inline constexpr std::uint32_t kPlRegMaxHoldFrames = 0x224U;
// RFDC fine mixer NCO frequency word (48 bit, two's complement, fs = 5 GSPS).
// Programmed together with the centre frequency so the frame header and the
// datapath always agree.
// 0x228..0x23C are taken by the trigger block, so the NCO word lives at 0x240.
inline constexpr std::uint32_t kPlRegNcoWordLow = 0x240U;
inline constexpr std::uint32_t kPlRegNcoWordHigh = 0x244U;
// Read-only: bit0 = update in flight, bit1 = handshake timeout.
inline constexpr std::uint32_t kPlRegNcoStatus = 0x248U;
// P2 overlap mode: 0=Auto, 1=0%, 2=50%, 3=75% (clamped by PL throughput guard).
inline constexpr std::uint32_t kPlRegOverlapMode = 0x24CU;
// P3 FFT size mode: 0=1024, 1=4096.
inline constexpr std::uint32_t kPlRegFftSizeMode = 0x250U;
inline constexpr std::uint8_t kPlFftSizeMode1024 = 0U;
inline constexpr std::uint8_t kPlFftSizeMode4096 = 1U;

// Read-only data-path health counters.
inline constexpr std::uint32_t kPlRegFrameDropCount = 0x138U;
inline constexpr std::uint32_t kPlRegDataPathStatus = 0x13CU;
inline constexpr std::uint32_t kPlRegFftCount = 0x140U;

// Digital gain profile the -190 dB trim was estimated on.  The CIC has five
// stages (gain R^5), so changing the rate or the truncation moves the datapath
// gain; the absolute dBFS reference only holds for this profile.
struct PlCalibrationProfile {
    std::uint16_t cicRate = 8U;
    std::uint8_t hbLevel = 2U;
    std::uint8_t cicTrunc = 31U;
};
inline constexpr PlCalibrationProfile kPlCalibrationProfile {};

inline constexpr double kPlAdcSampleRateHz = 312.5e6;
inline constexpr double kPlDdsEffectiveSampleRateHz = 1.25e9;
inline constexpr std::int32_t kPlDefaultCalibrationOffsetQ16_16 = -12451840; // -190.0 dB
// In dec_filter_bank.v, CIC bypass outputs {poly_data_out, 16'd0} (gain 2^16),
// while the reference CIC=8, trunc=31 profile has gain 8^5 = 2^15 (+6.0206 dB).
inline constexpr double kPlCicBypassGainDeltaDb = 6.0205999132796240;

std::uint32_t ddsPhaseStepWord(double frequencyHz) noexcept;
double ddsFrequencyFromPhaseStep(std::uint32_t phaseStep) noexcept;
std::uint16_t normalizeCicRate(std::uint16_t cicRate) noexcept;
// Recommended 5-stage CIC truncation bit index to keep digital gain aligned
// with the reference profile (CIC=8 -> 31) and prevent fixed-point saturation.
std::uint8_t recommendedCicTruncForRate(std::uint16_t cicRate) noexcept;
// Exact digital gain difference (in dB) relative to the reference CIC=8/trunc=31
// profile, including the +6.0206 dB bypass step when cicRate==1 and any residual
// gain when cicRate is non-power-of-two or hits the trunc<=80 ceiling (CIC=8192).
double datapathGainDeltaDb(std::uint16_t cicRate, std::uint8_t cicTrunc) noexcept;
// Calibration offset (Q16.16) to write into PL register 0x118 so every Span/CIC
//档位 maintains 0.00 dB relative digital gain drift.
std::int32_t compensatedCalibrationOffsetQ16_16(
    std::uint16_t cicRate,
    std::uint8_t cicTrunc,
    std::int32_t baseOffsetQ16_16 = kPlDefaultCalibrationOffsetQ16_16) noexcept;
// cicRate==1 means CIC bypass; HB still applies 2^hbLevel decimation.
double plDecimatedSampleRateHz(std::uint16_t cicRate,
                               std::uint8_t hbLevel) noexcept;
std::uint8_t plFftSizeModeForBins(std::uint32_t binCount) noexcept;
std::uint32_t plBinsForFftSizeMode(std::uint8_t mode) noexcept;

struct PlConfig {
    std::uint64_t centerFrequencyHz = 0U;
    std::uint64_t spanHz = 9765625U;
    std::uint8_t traceMode = 1U;              // 0=Raw, 1=Max, 2=Avg, 3=Min
    std::uint16_t accumulationFrames = 80U;
    std::uint8_t windowType = 4U;             // Blackman-Harris
    std::int32_t calibrationOffsetQ16_16 = -12451840; // -190.0 dB
    std::uint16_t configEpoch = 1U;
    std::uint8_t dmaMode = 1U;                // 1=DDS, 2=RFADC0, 3=RFADC1
    std::uint16_t cicRate = 8U;               // 1=bypass, 4..8192 normal
    std::uint8_t cicTrunc = 31U;              // 0..80
    std::uint8_t hbLevel = 2U;                // 0..6, decimation = 2^level
    std::uint16_t maxHoldFrames = 80U;
    double ddsFrequencyHz = 1.5e6;
    // NCO word implied by centerFrequencyHz.  Defaults to 1.7 GHz so a PL that
    // has never been configured keeps the IP's original centre frequency.
    std::uint64_t ncoFrequencyWord = 95701492081623ULL;
    // P2 overlap mode: 0=Auto, 1=0%, 2=50%, 3=75%.
    std::uint8_t overlapMode = 0U;
    // P3 FFT size mode: 0=1024, 1=4096.
    std::uint8_t fftSizeMode = kPlFftSizeMode1024;
};

// True when the digital gain matches the profile the dBFS trim was estimated
// on.  HB level does not change the gain (each halfband has unity passband
// gain), but it is part of the profile for traceability.
bool matchesCalibrationProfile(const PlConfig& config) noexcept;

// Gain offset of the current configuration relative to the calibration
// profile, in dB.  Informational: it is reported, not applied, because the
// truncation knob is the operator's manual gain trim.
double digitalGainDeltaDb(const PlConfig& config) noexcept;

class PlRegisterMap final {
public:
    PlRegisterMap() = default;
    ~PlRegisterMap();

    PlRegisterMap(const PlRegisterMap&) = delete;
    PlRegisterMap& operator=(const PlRegisterMap&) = delete;

    bool open(const std::string& name = "rtsa_regs");
    void close();
    bool isOpen() const noexcept;

    // Stage and commit frame-header/Max-Hold fields only. Safe to call while
    // acquisition is running; the PL applies them at the next frame boundary.
    bool writeFrameConfig(const PlConfig& config) noexcept;

    // Stage and commit the full datapath configuration including DDS/CIC/HB.
    // Safe to call while acquisition is running: the PL resets only its own
    // datapath if needed, while the DMA and descriptor ring keep running.
    bool writeConfig(const PlConfig& config) noexcept;
    PlConfig readConfig() const noexcept;
    bool readRegister(std::uint32_t offset, std::uint32_t& value) const noexcept;
    bool readConfigBusy(bool& busy) const noexcept;
    bool readActiveEpoch(std::uint16_t& epoch) const noexcept;

    // Data-path health reported by the PL: frames the formatter refused to
    // start (whole-frame admission failed) and sticky overflow/skew flags.
    struct Diagnostics {
        std::uint32_t frameDropCount = 0U;
        std::uint32_t fftCount = 0U;
        bool fftFifoOverflow = false;
        bool rfdcValidMismatch = false;
        bool valid = false;
    };
    Diagnostics readDiagnostics() const noexcept;

    bool waitForActiveEpoch(std::uint16_t epoch,
                            int timeoutMs = 200) const noexcept;

    // Test hook: attach a plain memory buffer instead of /dev/uioX.
    bool attachMemoryForTest(std::uint32_t* memory, std::size_t words) noexcept;
    std::string devicePath() const;

private:
    bool writeRegister(std::uint32_t offset, std::uint32_t value) noexcept;
    bool writeFrameFields(const PlConfig& config) noexcept;
    // Last-resort access path when /sys/class/uio has no usable entry for the
    // PL register window: map /dev/mem at the BRAM controller's physical base.
    bool openDevMemFallback();

    volatile std::uint32_t* memory_ = nullptr;
    std::size_t words_ = 0U;
    std::size_t mappedBytes_ = 0U;
    int fd_ = -1;
    bool ownsMemory_ = false;
    std::string devicePath_;
};

} // namespace rtsa
