#include "core/NcoFrequency.h"

#include <cmath>

namespace rtsa {
namespace {

constexpr long double kNcoPhaseModulus = 281474976710656.0L; // 2^48

} // namespace

bool ncoFrequencyWord(double frequencyHz,
                      std::uint64_t& word,
                      double sampleRateHz) noexcept
{
    if (!std::isfinite(frequencyHz) || !std::isfinite(sampleRateHz)
        || sampleRateHz <= 0.0) {
        return false;
    }

    // Reject anything outside the representable first Nyquist zone.  A tiny
    // relative slack keeps an exactly-fs/2 request (which lands on 2^47)
    // from failing on floating point rounding.
    const double limit = ncoFrequencyLimitHz(sampleRateHz);
    if (std::fabs(frequencyHz) > limit * (1.0 + 1.0e-12)) {
        return false;
    }

    const long double scaled =
        static_cast<long double>(frequencyHz) / static_cast<long double>(sampleRateHz)
        * kNcoPhaseModulus;
    const long long value = std::llround(scaled);
    word = static_cast<std::uint64_t>(value) & kNcoFrequencyWordMask;
    return true;
}

double ncoFrequencyFromWord(std::uint64_t word, double sampleRateHz) noexcept
{
    // Sign-extend the 48 bit two's complement field.
    const std::int64_t signedWord =
        static_cast<std::int64_t>(word << (64 - kNcoFrequencyWordBits))
        >> (64 - kNcoFrequencyWordBits);
    return static_cast<double>(static_cast<long double>(signedWord)
                               / kNcoPhaseModulus
                               * static_cast<long double>(sampleRateHz));
}

} // namespace rtsa
