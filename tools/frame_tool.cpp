// Offline V1 spectrum-frame inspector.
//
// Purpose: turn a raw DMA dump into a readable report without a board. Two
// shapes are accepted:
//   * "frame stream": frames concatenated back to back (frame_bytes each)
//   * "slot dump":    a byte-for-byte copy of the mmap'ed ring, i.e. N slots of
//                     RTSA_SLOT_SIZE with one frame at the start of each slot
//
// The tool links only rtsa_core, so it builds on Windows and on the target
// rootfs with a plain g++ invocation.

#include "core/FrequencyMapper.h"
#include "core/SpectrumFrame.h"
#include "core/SpectrumFrameCodec.h"
#include "rtsa_dma_uapi.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace {

using rtsa::SpectrumFrameHeader;
using rtsa::SpectrumFrameParseError;

constexpr std::size_t kSlotBytes = static_cast<std::size_t>(RTSA_SLOT_SIZE);
constexpr std::size_t kMaxReportedFrames = 8U;
constexpr std::size_t kLayoutProbeBytes = 64U * 1024U;

enum class Layout {
    FrameStream,
    SlotDump
};

const char* layoutName(const Layout layout)
{
    return layout == Layout::SlotDump ? "slot dump" : "frame stream";
}

const char* parseErrorName(const SpectrumFrameParseError error)
{
    switch (error) {
    case SpectrumFrameParseError::None:
        return "none";
    case SpectrumFrameParseError::BufferTooSmall:
        return "buffer-too-small";
    case SpectrumFrameParseError::BadMagic:
        return "bad-magic";
    case SpectrumFrameParseError::BadVersion:
        return "bad-version";
    case SpectrumFrameParseError::BadHeaderBytes:
        return "bad-header-bytes";
    case SpectrumFrameParseError::BadFrameBytes:
        return "bad-frame-bytes";
    case SpectrumFrameParseError::BadBinCount:
        return "bad-bin-count";
    case SpectrumFrameParseError::BadSpan:
        return "bad-span";
    case SpectrumFrameParseError::UnsupportedDataFormat:
        return "unsupported-data-format";
    case SpectrumFrameParseError::PayloadSizeMismatch:
        return "payload-size-mismatch";
    }
    return "unknown";
}

std::uint32_t readLe32(const std::uint8_t* data)
{
    return static_cast<std::uint32_t>(data[0])
        | (static_cast<std::uint32_t>(data[1]) << 8U)
        | (static_cast<std::uint32_t>(data[2]) << 16U)
        | (static_cast<std::uint32_t>(data[3]) << 24U);
}

bool hasMagicAt(const std::vector<std::uint8_t>& data, const std::size_t offset)
{
    return offset + sizeof(std::uint32_t) <= data.size()
        && readLe32(data.data() + offset) == rtsa::kSpectrumFrameMagic;
}

// ---------------------------------------------------------------------------
// Frame construction (used by `gen` and by `selftest`)
// ---------------------------------------------------------------------------

void writeLe16(std::uint8_t* out, const std::uint16_t value)
{
    out[0] = static_cast<std::uint8_t>(value & 0xFFU);
    out[1] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
}

void writeLe32(std::uint8_t* out, const std::uint32_t value)
{
    for (unsigned index = 0; index < 4U; ++index) {
        out[index] = static_cast<std::uint8_t>((value >> (index * 8U)) & 0xFFU);
    }
}

void writeLe64(std::uint8_t* out, const std::uint64_t value)
{
    for (unsigned index = 0; index < 8U; ++index) {
        out[index] = static_cast<std::uint8_t>((value >> (index * 8U)) & 0xFFU);
    }
}

struct FrameSpec {
    std::uint16_t version = rtsa::kSpectrumFrameVersionV1;
    std::uint32_t binCount = 1024U;
    std::uint64_t sequence = 1U;
    std::uint64_t timestampTicks = 0U;
    std::int64_t centerFrequencyHz = 1000000000LL;
    std::uint64_t spanHz = 9765625U;
    std::uint8_t traceMode = 1U;
    std::uint16_t accumulationFrames = 80U;
    std::uint8_t windowType = 4U;
    std::int32_t calibrationOffsetQ16_16 = -12451840;
    std::uint8_t dataFormat = 0U;
    std::uint8_t unit = 0U;
    std::uint16_t configEpoch = 1U;
    std::uint32_t flags = 0U;
    // V2 extension fields
    std::uint32_t fftCount = 80U;
    std::uint16_t overlapPercent = 75U;
    std::uint32_t gapCount = 0U;
    float floorDbfs = -110.0F;
    float toneDbfs = -20.0F;
    std::uint32_t toneBin = 300U;
    std::uint32_t toneWidthBins = 3U;
    bool corruptMagic = false;
};

std::vector<std::uint8_t> buildFrame(const FrameSpec& spec)
{
    const std::uint16_t headerBytes = rtsa::spectrumFrameHeaderBytesForVersion(spec.version);
    const std::size_t frameBytes =
        rtsa::spectrumFrameBytesForVersion(spec.binCount, spec.dataFormat, spec.version);
    std::vector<std::uint8_t> frame(frameBytes, 0U);

    writeLe32(frame.data() + 0x00U, spec.corruptMagic ? 0U : rtsa::kSpectrumFrameMagic);
    writeLe16(frame.data() + 0x04U, spec.version);
    writeLe16(frame.data() + 0x06U, headerBytes);
    writeLe32(frame.data() + 0x08U, static_cast<std::uint32_t>(frameBytes));
    writeLe32(frame.data() + 0x0CU, spec.flags);
    writeLe64(frame.data() + 0x10U, spec.sequence);
    writeLe64(frame.data() + 0x18U, spec.timestampTicks);
    writeLe64(frame.data() + 0x20U, static_cast<std::uint64_t>(spec.centerFrequencyHz));
    writeLe64(frame.data() + 0x28U, spec.spanHz);
    writeLe32(frame.data() + 0x30U, spec.binCount);
    frame[0x34U] = spec.traceMode;
    writeLe16(frame.data() + 0x35U, spec.accumulationFrames);
    frame[0x37U] = spec.windowType;
    writeLe32(frame.data() + 0x38U,
              static_cast<std::uint32_t>(spec.calibrationOffsetQ16_16));
    frame[0x3CU] = spec.dataFormat;
    frame[0x3DU] = spec.unit;
    writeLe16(frame.data() + 0x3EU, spec.configEpoch);

    // Deterministic pseudo-noise so two runs produce identical files.
    std::uint32_t state = 0x1234ABCDU;
    const auto nextNoise = [&state]() {
        state = state * 1664525U + 1013904223U;
        return static_cast<float>((state >> 8U) & 0xFFFFU) / 65535.0F;
    };

    const double toneSigma = std::max(1.0, static_cast<double>(spec.toneWidthBins));
    auto* payload = reinterpret_cast<std::int16_t*>(frame.data() + headerBytes);
    std::int16_t peakRaw = -32768;
    std::uint16_t peakBin = 0U;
    for (std::uint32_t bin = 0; bin < spec.binCount; ++bin) {
        float dbfs = spec.floorDbfs + (nextNoise() - 0.5F) * 1.5F;
        const double distance = (static_cast<double>(bin) - static_cast<double>(spec.toneBin))
            / toneSigma;
        if (std::abs(distance) < 4.0) {
            dbfs = std::max(dbfs, spec.toneDbfs
                - static_cast<float>(3.0 * distance * distance));
        }
        // The wire format is dBFS relative to full scale, before calibration
        // and before the PS-side RBW normalisation.
        const float totalOffset =
            static_cast<float>(spec.calibrationOffsetQ16_16) / 65536.0F
            + static_cast<float>(rtsa::normalizationOffsetDb(spec.binCount, spec.windowType));
        const float raw = (dbfs - totalOffset) / 0.01F;
        const auto quantized = static_cast<std::int16_t>(std::lround(raw));
        payload[bin] = quantized;
        if (bin == 0U || quantized > peakRaw) {
            peakRaw = quantized;
            peakBin = static_cast<std::uint16_t>(bin);
        }
    }

    if (spec.version == rtsa::kSpectrumFrameVersionV2) {
        writeLe32(frame.data() + 0x40U, spec.fftCount);
        writeLe16(frame.data() + 0x44U, spec.overlapPercent);
        writeLe16(frame.data() + 0x46U, peakBin);
        writeLe32(frame.data() + 0x48U, spec.gapCount);
        writeLe16(frame.data() + 0x4CU, static_cast<std::uint16_t>(peakRaw));
        writeLe16(frame.data() + 0x4EU, 0U);
    }
    return frame;
}

// ---------------------------------------------------------------------------
// Analysis
// ---------------------------------------------------------------------------

struct FrameRecord {
    SpectrumFrameHeader header {};
    std::size_t fileOffset = 0U;
    std::size_t payloadBytes = 0U;
    bool ok = false;
    SpectrumFrameParseError error = SpectrumFrameParseError::None;
    float minDb = 0.0F;
    float maxDb = 0.0F;
    float meanDb = 0.0F;
    float peakDb = 0.0F;
    double peakHz = 0.0;
    std::size_t peakBin = 0U;
};

struct Analysis {
    Layout layout = Layout::FrameStream;
    std::size_t frameStride = 0U;
    std::size_t slotCount = 0U;
    std::vector<FrameRecord> records;
    std::size_t rejected = 0U;
};

// A ring dump is a whole number of slots. Do not require every slot to carry a
// valid magic: the whole point of the tool is to look at dumps where some slots
// are corrupt, so one intact slot boundary is enough to identify the layout.
bool looksLikeSlotDump(const std::vector<std::uint8_t>& data, const std::size_t startOffset)
{
    if (startOffset >= data.size() || data.size() - startOffset < kSlotBytes) {
        return false;
    }
    if ((data.size() - startOffset) % kSlotBytes != 0U) {
        return false;
    }
    const std::size_t slots = (data.size() - startOffset) / kSlotBytes;
    if (slots == 1U) {
        return true;
    }
    for (std::size_t index = 1U; index < slots; ++index) {
        if (hasMagicAt(data, startOffset + index * kSlotBytes)) {
            return true;
        }
    }
    return false;
}

Analysis analyzeBuffer(const std::vector<std::uint8_t>& data, const std::size_t startOffset)
{
    Analysis result;

    if (looksLikeSlotDump(data, startOffset)) {
        result.layout = Layout::SlotDump;
        result.frameStride = kSlotBytes;
        result.slotCount = (data.size() - startOffset) / kSlotBytes;
    } else {
        result.layout = Layout::FrameStream;
        result.frameStride = 0U;
    }

    std::size_t offset = startOffset;
    while (offset + rtsa::kSpectrumFrameHeaderBytes <= data.size()) {
        FrameRecord record;
        record.fileOffset = offset;
        const std::size_t available = std::min(kSlotBytes, data.size() - offset);
        const bool parsed = rtsa::parseSpectrumFrameHeader(
            data.data() + offset, available, record.header, record.error);

        if (!parsed) {
            ++result.rejected;
            result.records.push_back(record);
            if (result.layout == Layout::SlotDump) {
                offset += kSlotBytes;
                continue;
            }
            // In a stream there is no way to resynchronise reliably; stop at
            // the first frame that does not parse so the report stays honest.
            break;
        }

        const std::size_t payloadBytes =
            static_cast<std::size_t>(record.header.frameBytes) - record.header.headerBytes;
        std::vector<std::int16_t> bins;
        // Follow the same centring rule as the application: when the header
        // says the payload is still in natural order, rotate it so the reported
        // bin index and peak frequency match what the operator sees on screen.
        if (!rtsa::copyInt16LogBins(data.data() + offset + record.header.headerBytes,
                                    payloadBytes,
                                    record.header.binCount,
                                    record.header.fftShift(),
                                    bins,
                                    record.error)) {
            ++result.rejected;
            result.records.push_back(record);
            if (result.layout == Layout::SlotDump) {
                offset += kSlotBytes;
                continue;
            }
            break;
        }

        rtsa::SpectrumMetadata metadata;
        metadata.centerFrequencyHz = static_cast<double>(record.header.centerFrequencyHz);
        metadata.spanHz = static_cast<double>(record.header.spanHz);
        metadata.binCount = record.header.binCount;
        metadata.calibrationOffsetDb =
            static_cast<double>(record.header.calibrationOffsetDbQ16_16) / 65536.0;
        metadata.normalizationDb =
            rtsa::normalizationOffsetDb(record.header.binCount, record.header.windowType);
        metadata.unit = rtsa::AmplitudeUnit::Dbfs;
        metadata.calibrated = record.header.calibrated();
        metadata.fftShift = record.header.fftShift();

        const float offsetDb = static_cast<float>(
            metadata.calibrationOffsetDb + metadata.normalizationDb);
        float minimum = bins.empty() ? 0.0F : bins[0] * 0.01F + offsetDb;
        float maximum = minimum;
        double sum = 0.0;
        for (std::size_t bin = 0; bin < bins.size(); ++bin) {
            const float dbfs = bins[bin] * 0.01F + offsetDb;
            minimum = std::min(minimum, dbfs);
            maximum = std::max(maximum, dbfs);
            sum += static_cast<double>(dbfs);
            if (bin == 0U || dbfs > record.peakDb) {
                record.peakDb = dbfs;
                record.peakBin = bin;
            }
        }
        record.minDb = minimum;
        record.maxDb = maximum;
        record.meanDb = bins.empty() ? 0.0F
            : static_cast<float>(sum / static_cast<double>(bins.size()));
        record.peakHz = rtsa::FrequencyMapper::frequencyForBin(metadata, record.peakBin);
        record.payloadBytes = payloadBytes;
        record.ok = true;
        record.error = SpectrumFrameParseError::None;
        result.records.push_back(record);

        offset += (result.layout == Layout::SlotDump) ? kSlotBytes
                                                      : static_cast<std::size_t>(record.header.frameBytes);
    }

    return result;
}

void printUnit(const double hz, char* buffer, const std::size_t size)
{
    const double absHz = std::abs(hz);
    if (absHz >= 1.0e9) {
        std::snprintf(buffer, size, "%.6f GHz", hz / 1.0e9);
    } else if (absHz >= 1.0e6) {
        std::snprintf(buffer, size, "%.3f MHz", hz / 1.0e6);
    } else if (absHz >= 1.0e3) {
        std::snprintf(buffer, size, "%.3f kHz", hz / 1.0e3);
    } else {
        std::snprintf(buffer, size, "%.1f Hz", hz);
    }
}

void printReport(const Analysis& analysis, const std::size_t fileBytes, const bool printAll)
{
    std::size_t okCount = 0U;
    std::size_t rejected = 0U;
    std::uint64_t firstSequence = 0U;
    std::uint64_t previousSequence = 0U;
    std::uint64_t sequenceGaps = 0U;
    std::uint64_t sequenceResets = 0U;
    std::uint64_t sequenceDuplicates = 0U;
    std::uint32_t minBins = 0U;
    std::uint32_t maxBins = 0U;
    std::uint32_t minFrameBytes = 0U;
    std::uint32_t maxFrameBytes = 0U;
    std::uint16_t lastEpoch = 0U;
    std::uint64_t epochTransitions = 0U;
    float globalMin = 0.0F;
    float globalMax = 0.0F;
    bool firstOk = true;

    for (const auto& record : analysis.records) {
        if (!record.ok) {
            ++rejected;
            continue;
        }
        ++okCount;
        if (firstOk) {
            firstSequence = record.header.sequence;
            previousSequence = record.header.sequence;
            lastEpoch = record.header.configEpoch;
            minBins = record.header.binCount;
            maxBins = record.header.binCount;
            minFrameBytes = record.header.frameBytes;
            maxFrameBytes = record.header.frameBytes;
            globalMin = record.minDb;
            globalMax = record.maxDb;
            firstOk = false;
            continue;
        }
        if (record.header.sequence == previousSequence) {
            ++sequenceDuplicates;
        } else if (record.header.sequence > previousSequence) {
            sequenceGaps += record.header.sequence - previousSequence - 1U;
        } else {
            ++sequenceResets;
        }
        previousSequence = record.header.sequence;
        minBins = std::min(minBins, record.header.binCount);
        maxBins = std::max(maxBins, record.header.binCount);
        minFrameBytes = std::min(minFrameBytes, record.header.frameBytes);
        maxFrameBytes = std::max(maxFrameBytes, record.header.frameBytes);
        globalMin = std::min(globalMin, record.minDb);
        globalMax = std::max(globalMax, record.maxDb);
        if (record.header.configEpoch != lastEpoch) {
            ++epochTransitions;
            lastEpoch = record.header.configEpoch;
        }
    }

    char spanText[32] = { 0 };
    char centerText[32] = { 0 };
    char peakText[32] = { 0 };

    std::printf("file bytes      : %zu\n", fileBytes);
    std::printf("layout          : %s", layoutName(analysis.layout));
    if (analysis.layout == Layout::SlotDump) {
        std::printf(" (%zu bytes/slot, %zu slots)", kSlotBytes, analysis.slotCount);
    }
    std::printf("\n");
    std::printf("frames parsed   : %zu\n", okCount);
    std::printf("frames rejected : %zu\n", rejected);
    if (okCount > 0U) {
        std::printf("sequence        : first=%s last=%s gaps=%s resets=%s duplicates=%s\n",
                    std::to_string(firstSequence).c_str(),
                    std::to_string(previousSequence).c_str(),
                    std::to_string(sequenceGaps).c_str(),
                    std::to_string(sequenceResets).c_str(),
                    std::to_string(sequenceDuplicates).c_str());
        std::printf("epoch           : last=%u transitions=%s\n",
                    static_cast<unsigned>(lastEpoch),
                    std::to_string(epochTransitions).c_str());
        std::printf("bin count       : %u", static_cast<unsigned>(minBins));
        if (maxBins != minBins) {
            std::printf(" .. %u", static_cast<unsigned>(maxBins));
        }
        std::printf("\n");
        std::printf("frame bytes     : %u", static_cast<unsigned>(minFrameBytes));
        if (maxFrameBytes != minFrameBytes) {
            std::printf(" .. %u", static_cast<unsigned>(maxFrameBytes));
        }
        std::printf("\n");
        const FrameRecord* sample = nullptr;
        for (const auto& record : analysis.records) {
            if (record.ok) {
                sample = &record;
                break;
            }
        }
        if (sample) {
            printUnit(static_cast<double>(sample->header.spanHz), spanText, sizeof(spanText));
            printUnit(static_cast<double>(sample->header.centerFrequencyHz),
                      centerText, sizeof(centerText));
            std::printf("span / center   : %s / %s\n", spanText, centerText);
            std::printf("trace / window  : %u / %u\n",
                        static_cast<unsigned>(sample->header.traceMode),
                        static_cast<unsigned>(sample->header.windowType));
            std::printf("calibration     : %.2f dB (calibrated=%s)\n",
                        static_cast<double>(sample->header.calibrationOffsetDbQ16_16) / 65536.0,
                        sample->header.calibrated() ? "yes" : "no");
            const double normalization = rtsa::normalizationOffsetDb(
                sample->header.binCount, sample->header.windowType);
            std::printf("normalization   : %+.2f dB (RBW power reference)\n",
                        normalization);
            std::printf("wire order      : %s\n",
                        sample->header.fftShift()
                            ? "centred (fftShift=1)"
                            : "natural, rotated for the report (fftShift=0)");
        }
        std::printf("amplitude range : %.2f .. %.2f dBFS\n",
                    static_cast<double>(globalMin), static_cast<double>(globalMax));
    }

    const std::size_t limit = printAll
        ? analysis.records.size()
        : std::min(analysis.records.size(), kMaxReportedFrames);
    if (!analysis.records.empty()) {
        std::printf("\n%4s %10s %8s %7s %6s %9s %14s %8s  %s\n",
                    "#", "offset", "seq", "bytes", "bins", "peak_dB", "peak_freq", "floor", "flags");
        for (std::size_t index = 0; index < limit; ++index) {
            const auto& record = analysis.records[index];
            if (!record.ok) {
                std::printf("%4zu %10zu %8s %7s %6s %9s %14s %8s  rejected:%s\n",
                            index,
                            record.fileOffset,
                            "-", "-", "-", "-", "-", "-",
                            parseErrorName(record.error));
                continue;
            }
            printUnit(record.peakHz, peakText, sizeof(peakText));
            std::printf("%4zu %10zu %8llu %7u %6u %9.2f %14s %8.2f %s%s%s%s\n",
                        index,
                        record.fileOffset,
                        static_cast<unsigned long long>(record.header.sequence),
                        static_cast<unsigned>(record.header.frameBytes),
                        static_cast<unsigned>(record.header.binCount),
                        static_cast<double>(record.peakDb),
                        peakText,
                        static_cast<double>(record.minDb),
                        record.header.fftShift() ? "fftShift " : "",
                        record.header.overrange() ? "overrange " : "",
                        record.header.fifoOverflow() ? "fifoOverflow " : "",
                        record.header.frameValid() ? "valid" : "");
            if (record.header.hasV2Extension) {
                std::printf("      v2: fft=%u ovl=%u%% gap=%u hw_peak_bin=%u (%.2f dB raw)\n",
                            static_cast<unsigned>(record.header.fftCount),
                            static_cast<unsigned>(record.header.overlapPercent),
                            static_cast<unsigned>(record.header.gapCount),
                            static_cast<unsigned>(record.header.peakBin),
                            static_cast<double>(record.header.peakLogDb001) * 0.01);
            }
        }
        if (limit < analysis.records.size()) {
            std::printf("... %zu more frame(s); use --all to print every frame\n",
                        analysis.records.size() - limit);
        }
    }

    if (okCount == 0U) {
        std::printf("\nNo valid V1/V2 frame found. Check the dump offset and that the bitstream\n"
                    "actually emits the 64-byte (V1) or 80-byte (V2) header (magic 0x%08X).\n",
                    rtsa::kSpectrumFrameMagic);
    }
}

// ---------------------------------------------------------------------------
// Subcommands
// ---------------------------------------------------------------------------

bool readFile(const std::string& path, std::vector<std::uint8_t>& data, std::string& error)
{
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) {
        error = "cannot open " + path;
        return false;
    }
    const std::streampos end = input.tellg();
    if (end <= 0) {
        error = path + " is empty";
        return false;
    }
    data.assign(static_cast<std::size_t>(end), 0U);
    input.seekg(0);
    if (!input.read(reinterpret_cast<char*>(data.data()),
                    static_cast<std::streamsize>(data.size()))) {
        error = "short read from " + path;
        return false;
    }
    return true;
}

bool writeFile(const std::string& path, const std::vector<std::uint8_t>& data, std::string& error)
{
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) {
        error = "cannot create " + path;
        return false;
    }
    output.write(reinterpret_cast<const char*>(data.data()),
                 static_cast<std::streamsize>(data.size()));
    if (!output) {
        error = "short write to " + path;
        return false;
    }
    return true;
}

int runAnalyze(const std::vector<std::string>& args)
{
    if (args.empty()) {
        std::fprintf(stderr, "analyze: missing file path\n");
        return 2;
    }
    const std::string path = args[0];
    std::size_t offset = 0U;
    bool printAll = false;
    for (std::size_t index = 1; index < args.size(); ++index) {
        if (args[index] == "--offset" && index + 1U < args.size()) {
            offset = static_cast<std::size_t>(std::stoull(args[++index]));
        } else if (args[index] == "--all") {
            printAll = true;
        } else {
            std::fprintf(stderr, "analyze: unknown argument %s\n", args[index].c_str());
            return 2;
        }
    }

    std::vector<std::uint8_t> data;
    std::string error;
    if (!readFile(path, data, error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    if (offset == 0U && !hasMagicAt(data, 0U)) {
        // A dump can start mid-slot or with a corrupt first slot. Try the slot
        // grid first (cheap and exact), then fall back to a 4-byte scan.
        bool resynced = false;
        if (data.size() >= kSlotBytes && data.size() % kSlotBytes == 0U) {
            for (std::size_t slot = 1U; slot < data.size() / kSlotBytes; ++slot) {
                if (hasMagicAt(data, slot * kSlotBytes)) {
                    std::printf("note: no magic at offset 0; resynced at slot %zu (byte %zu)\n",
                                slot, slot * kSlotBytes);
                    offset = slot * kSlotBytes;
                    resynced = true;
                    break;
                }
            }
        }
        if (!resynced) {
            const std::size_t probe = std::min(data.size(), kLayoutProbeBytes);
            for (std::size_t candidate = 0U; candidate + 4U <= probe; candidate += 4U) {
                if (hasMagicAt(data, candidate)) {
                    std::printf("note: no magic at offset 0; resynced at byte %zu\n", candidate);
                    offset = candidate;
                    break;
                }
            }
        }
    }

    const Analysis analysis = analyzeBuffer(data, offset);
    printReport(analysis, data.size(), printAll);
    const bool anyParsed = std::any_of(analysis.records.cbegin(), analysis.records.cend(),
                                       [](const FrameRecord& record) { return record.ok; });
    // Non-zero when the dump contains no usable frame, so shell scripts can
    // branch on "did the PL actually produce a V1 frame".
    return anyParsed ? 0 : 1;
}

int runGen(const std::vector<std::string>& args)
{
    if (args.empty()) {
        std::fprintf(stderr, "gen: missing output path\n");
        return 2;
    }
    const std::string path = args[0];
    FrameSpec spec;
    std::size_t frames = 1U;
    bool slotLayout = false;
    bool injectGap = false;
    bool injectCorrupt = false;
    std::uint64_t gapAt = 2U;
    std::uint64_t corruptAt = 1U;
    std::uint64_t epochSwitchAt = 0U;

    for (std::size_t index = 1; index < args.size(); ++index) {
        const std::string& arg = args[index];
        const auto next = [&args, &index]() -> std::string {
            return index + 1U < args.size() ? args[++index] : std::string();
        };
        if (arg == "--frames") {
            frames = static_cast<std::size_t>(std::stoull(next()));
        } else if (arg == "--bins") {
            spec.binCount = static_cast<std::uint32_t>(std::stoul(next()));
        } else if (arg == "--slots") {
            slotLayout = true;
        } else if (arg == "--gap-at") {
            injectGap = true;
            gapAt = static_cast<std::uint64_t>(std::stoull(next()));
        } else if (arg == "--corrupt-at") {
            injectCorrupt = true;
            corruptAt = static_cast<std::uint64_t>(std::stoull(next()));
        } else if (arg == "--epoch-switch-at") {
            epochSwitchAt = static_cast<std::uint64_t>(std::stoull(next()));
        } else if (arg == "--center") {
            spec.centerFrequencyHz = static_cast<std::int64_t>(std::stoll(next()));
        } else if (arg == "--span") {
            spec.spanHz = static_cast<std::uint64_t>(std::stoull(next()));
        } else if (arg == "--tone-bin") {
            spec.toneBin = static_cast<std::uint32_t>(std::stoul(next()));
        } else if (arg == "--tone-db") {
            spec.toneDbfs = std::stof(next());
        } else if (arg == "--floor-db") {
            spec.floorDbfs = std::stof(next());
        } else if (arg == "--cal-db") {
            const float calibration = std::stof(next());
            spec.calibrationOffsetQ16_16 = static_cast<std::int32_t>(calibration * 65536.0F);
        } else {
            std::fprintf(stderr, "gen: unknown argument %s\n", arg.c_str());
            return 2;
        }
    }

    if (frames == 0U) {
        std::fprintf(stderr, "gen: --frames must be >= 1\n");
        return 2;
    }

    std::vector<std::uint8_t> output;
    std::uint64_t sequence = 0U;
    for (std::size_t index = 0; index < frames; ++index) {
        FrameSpec current = spec;
        sequence += 1U;
        if (injectGap && static_cast<std::uint64_t>(index) == gapAt) {
            sequence += 3U; // 模拟 PL 丢帧造成的序号跳变
        }
        current.sequence = sequence;
        current.timestampTicks = sequence * 3200U; // 312.5 MHz -> 3.2 ns/tick
        if (epochSwitchAt != 0U && static_cast<std::uint64_t>(index) >= epochSwitchAt) {
            current.configEpoch = static_cast<std::uint16_t>(spec.configEpoch + 1U);
        }
        current.corruptMagic = injectCorrupt
            && static_cast<std::uint64_t>(index) == corruptAt;
        std::vector<std::uint8_t> frame = buildFrame(current);
        if (slotLayout) {
            frame.resize(kSlotBytes, 0U);
        }
        output.insert(output.end(), frame.begin(), frame.end());
    }

    std::string error;
    if (!writeFile(path, output, error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    std::printf("wrote %zu bytes to %s (%zu frame(s), %s layout, %u bins/frame)\n",
                output.size(), path.c_str(), frames,
                slotLayout ? "slot" : "stream", spec.binCount);
    return 0;
}

int runSelftest()
{
    int failures = 0;
    const auto check = [&failures](const bool condition, const char* what) {
        if (!condition) {
            std::printf("FAIL %s\n", what);
            ++failures;
        }
    };

    // 1. Stream layout with a sequence gap.
    {
        std::vector<std::uint8_t> stream;
        for (std::uint64_t sequence : { 1U, 2U, 5U }) {
            FrameSpec spec;
            spec.sequence = sequence;
            spec.toneBin = 300U;
            const auto frame = buildFrame(spec);
            stream.insert(stream.end(), frame.begin(), frame.end());
        }
        const Analysis analysis = analyzeBuffer(stream, 0U);
        check(analysis.layout == Layout::FrameStream, "stream layout detected");
        check(analysis.records.size() == 3U, "stream frame count");
        check(analysis.rejected == 0U, "stream has no rejections");
        std::uint64_t gaps = 0U;
        for (std::size_t index = 1U; index < analysis.records.size(); ++index) {
            const auto current = analysis.records[index].header.sequence;
            const auto previous = analysis.records[index - 1U].header.sequence;
            if (current > previous) {
                gaps += current - previous - 1U;
            }
        }
        check(gaps == 2U, "sequence gap detection");
        // The generator writes natural order (DC at bin 0) and leaves fftShift
        // clear, so the report must show the centred index: 300 + 1024/2.
        check(analysis.records[0].peakBin == 812U, "peak bin is reported in centred order");
    }

    // 2. Slot dump layout, including a corrupt slot that must not confuse the
    //    layout detector.
    {
        std::vector<std::uint8_t> dump;
        for (std::uint64_t sequence : { 7U, 8U }) {
            FrameSpec spec;
            spec.sequence = sequence;
            auto frame = buildFrame(spec);
            frame.resize(kSlotBytes, 0U);
            dump.insert(dump.end(), frame.begin(), frame.end());
        }
        FrameSpec corrupt;
        corrupt.corruptMagic = true;
        auto corruptFrame = buildFrame(corrupt);
        corruptFrame.resize(kSlotBytes, 0U);
        dump.insert(dump.end(), corruptFrame.begin(), corruptFrame.end());

        const Analysis analysis = analyzeBuffer(dump, 0U);
        check(analysis.layout == Layout::SlotDump, "slot layout detected despite corrupt slot");
        check(analysis.records.size() == 3U, "slot frame count");
        check(analysis.records[0].fileOffset == 0U, "slot 0 offset");
        check(analysis.records[1].fileOffset == kSlotBytes, "slot 1 offset");
        check(analysis.rejected == 1U, "corrupt slot counted as rejected");
    }

    // 3. Corrupted magic is reported, not silently skipped.
    {
        FrameSpec spec;
        spec.corruptMagic = true;
        const auto frame = buildFrame(spec);
        const Analysis analysis = analyzeBuffer(frame, 0U);
        check(analysis.rejected == 1U, "bad magic counted as rejected");
        check(!analysis.records.empty()
              && analysis.records[0].error == SpectrumFrameParseError::BadMagic,
              "bad magic reason");
    }

    // 4. Calibration offset is applied to the reported amplitudes.
    {
        FrameSpec spec;
        spec.calibrationOffsetQ16_16 = static_cast<std::int32_t>(-190.0F * 65536.0F);
        spec.floorDbfs = -110.0F;
        spec.toneDbfs = -20.0F;
        const auto frame = buildFrame(spec);
        const Analysis analysis = analyzeBuffer(frame, 0U);
        check(!analysis.records.empty(), "calibrated frame parsed");
        if (!analysis.records.empty()) {
            const float peak = analysis.records[0].peakDb;
            const float floorDb = analysis.records[0].minDb;
            const float topDb = analysis.records[0].maxDb;
            check(peak > -25.0F && peak < -15.0F, "calibrated peak stays near -20 dBFS");
            // The floor and the reported maximum must both carry the offset;
            // forgetting it shows up as a max about 190 dB too high.
            check(floorDb > -115.0F && floorDb < -100.0F, "calibrated floor stays near -110 dBFS");
            check(topDb > -25.0F && topDb < -15.0F, "calibrated maximum stays near the tone");
        }
    }

    // 5. Peak frequency uses the bin-centre contract.
    {
        FrameSpec spec;
        spec.binCount = 1024U;
        spec.spanHz = 9765625U;
        spec.centerFrequencyHz = 1000000000LL;
        spec.toneBin = 512U;
        const auto frame = buildFrame(spec);
        const Analysis analysis = analyzeBuffer(frame, 0U);
        check(!analysis.records.empty(), "frequency frame parsed");
        if (!analysis.records.empty()) {
            const double binWidth = static_cast<double>(spec.spanHz)
                / static_cast<double>(spec.binCount);
            const std::uint32_t centredBin =
                (spec.toneBin + spec.binCount / 2U) % spec.binCount;
            const double expected = static_cast<double>(spec.centerFrequencyHz)
                - static_cast<double>(spec.spanHz) * 0.5
                + (static_cast<double>(centredBin) + 0.5) * binWidth;
            const double delta = std::abs(analysis.records[0].peakHz - expected);
            check(delta < binWidth * 1.01, "peak frequency follows bin-centre contract");
        }
    }

    // 6. V2 frame header with 80 B header, overlap, gap_count and hardware peak.
    {
        FrameSpec spec;
        spec.version = rtsa::kSpectrumFrameVersionV2;
        spec.binCount = 1024U;
        spec.fftCount = 80U;
        spec.overlapPercent = 50U;
        spec.gapCount = 12U;
        spec.toneBin = 200U;
        const auto frame = buildFrame(spec);
        check(frame.size() == 2128U, "V2 1024-bin frame is 2128 bytes");
        const Analysis analysis = analyzeBuffer(frame, 0U);
        check(analysis.records.size() == 1U && analysis.records[0].ok,
              "V2 frame parsed cleanly");
        if (!analysis.records.empty()) {
            const auto& h = analysis.records[0].header;
            check(h.hasV2Extension && h.version == 2U && h.headerBytes == 80U,
                  "V2 header fields populated");
            check(h.fftCount == 80U && h.overlapPercent == 50U && h.gapCount == 12U,
                  "V2 realtime counters round-trip");
            check(h.peakBin == 200U, "V2 hardware peak_bin matches tone");
        }
    }

    // 7. V2 4096-bin frame (8272 B) with P3 +12.0412 dB PL cal_offset compensation.
    {
        FrameSpec spec;
        spec.version = rtsa::kSpectrumFrameVersionV2;
        spec.binCount = 4096U;
        spec.fftCount = 80U;
        spec.overlapPercent = 75U;
        spec.gapCount = 0U;
        spec.toneBin = 3456U;
        spec.toneDbfs = -30.0F;
        spec.calibrationOffsetQ16_16 = -12451840 + 789131; // -190 dB + 12.0412 dB (PL P3 comp)
        const auto frame = buildFrame(spec);
        check(frame.size() == 8272U, "V2 4096-bin frame is 8272 bytes");
        const Analysis analysis = analyzeBuffer(frame, 0U);
        check(analysis.records.size() == 1U && analysis.records[0].ok,
              "V2 4096-bin frame parsed cleanly");
        if (!analysis.records.empty()) {
            const auto& rec = analysis.records[0];
            check(rec.header.binCount == 4096U && rec.header.frameBytes == 8272U,
                  "V2 4096-bin header geometry matches");
            check(rec.header.peakBin == 3456U && rec.header.overlapPercent == 75U,
                  "V2 4096-bin peak_bin and overlap round-trip");
            // PL +12.0412 dB cal_offset cancels PS normalizationOffsetDb(4096) = -12.0412 dB,
            // so decoded peakDb == -30.0 dBFS AND raw peakLogDb001 == 16000 (same as 1024-pt).
            check(std::abs(rec.peakDb - (-30.0F)) < 0.05F,
                  "V2 4096-bin decoded amplitude matches -30.0 dBFS");
            check(std::abs(static_cast<int>(rec.header.peakLogDb001) - 16000) <= 2,
                  "V2 4096-bin raw peak matches 1024-pt wire level");
        }
    }

    if (failures == 0) {
        std::printf("selftest: OK (7 groups)\n");
        return 0;
    }
    std::printf("selftest: %d failure(s)\n", failures);
    return 1;
}

void printUsage()
{
    std::printf(
        "rtsa_frame_tool - offline inspector for V1/V2 spectrum frames (1024/4096+ bins)\n"
        "\n"
        "usage:\n"
        "  rtsa_frame_tool analyze <file> [--offset N] [--all]\n"
        "      Parse a frame stream or a ring-slot dump and print header fields,\n"
        "      amplitude statistics, sequence gaps and epoch transitions.\n"
        "  rtsa_frame_tool gen <file> [--frames N] [--bins N] [--slots]\n"
        "                            [--gap-at N] [--corrupt-at N]\n"
        "                            [--epoch-switch-at N] [--tone-bin N]\n"
        "                            [--tone-db dB] [--floor-db dB] [--cal-db dB]\n"
        "                            [--center Hz] [--span Hz]\n"
        "      Write synthetic frames for testing the parser or the UI offline.\n"
        "  rtsa_frame_tool selftest\n"
        "      Run the built-in checks (no files touched).\n"
        "\n"
        "typical board workflow:\n"
        "  dd if=/dev/rtsa_dma of=slot.bin bs=135168 count=1\n"
        "  rtsa_frame_tool analyze slot.bin\n");
}

} // namespace

int main(int argc, char** argv)
{
    std::vector<std::string> args;
    for (int index = 1; index < argc; ++index) {
        args.emplace_back(argv[index]);
    }
    if (args.empty()) {
        printUsage();
        return 2;
    }

    const std::string command = args[0];
    const std::vector<std::string> rest(args.begin() + 1, args.end());
    if (command == "analyze") {
        return runAnalyze(rest);
    }
    if (command == "gen") {
        return runGen(rest);
    }
    if (command == "selftest") {
        return runSelftest();
    }
    if (command == "--help" || command == "-h" || command == "help") {
        printUsage();
        return 0;
    }
    std::fprintf(stderr, "unknown command: %s\n", command.c_str());
    printUsage();
    return 2;
}
