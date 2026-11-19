#pragma once

#include <cstdint>

namespace rtsa {

// The RFDC's fine mixer NCO runs in the ADC sample-rate domain before the
// decimation stage, so the phase increment is referenced to the full 5 GSPS
// rate regardless of the configured decimation.
inline constexpr double kRfdcNcoSampleRateHz = 5.0e9;

// NCO frequency word is 48 bit, two's complement, covering +/- fs/2.
inline constexpr std::uint64_t kNcoFrequencyWordMask = 0x0000FFFFFFFFFFFFULL;
inline constexpr int kNcoFrequencyWordBits = 48;

// f_word = round(f / fs * 2^48)
//
// Returns false for non-finite input or when |frequencyHz| exceeds fs/2, which
// the NCO cannot represent (the first Nyquist zone is the only usable one).
bool ncoFrequencyWord(double frequencyHz,
                      std::uint64_t& word,
                      double sampleRateHz = kRfdcNcoSampleRateHz) noexcept;

// Inverse of ncoFrequencyWord; sign-extends the 48 bit field.
double ncoFrequencyFromWord(std::uint64_t word,
                            double sampleRateHz = kRfdcNcoSampleRateHz) noexcept;

// Largest |frequency| the NCO can represent at the given sample rate.
inline constexpr double ncoFrequencyLimitHz(
    double sampleRateHz = kRfdcNcoSampleRateHz) noexcept
{
    return sampleRateHz * 0.5;
}

} // namespace rtsa
