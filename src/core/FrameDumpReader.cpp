#include "core/FrameDumpReader.h"

#include "rtsa_dma_uapi.h"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <memory>

namespace rtsa {
namespace {

constexpr std::size_t kSlotBytes = static_cast<std::size_t>(RTSA_SLOT_SIZE);
constexpr std::size_t kProbeBytes = 64U * 1024U;
// dma_benchmark -d 的每槽记录头：index / size / status / sequence
constexpr std::size_t kRecordHeaderBytes = 16U;

std::uint32_t readLe32(const std::uint8_t* data) noexcept
{
    return static_cast<std::uint32_t>(data[0])
        | (static_cast<std::uint32_t>(data[1]) << 8U)
        | (static_cast<std::uint32_t>(data[2]) << 16U)
        | (static_cast<std::uint32_t>(data[3]) << 24U);
}

bool hasMagicAt(const std::vector<std::uint8_t>& data, const std::size_t offset) noexcept
{
    return offset + sizeof(std::uint32_t) <= data.size()
        && readLe32(data.data() + offset) == kSpectrumFrameMagic;
}

} // namespace

bool FrameDumpReader::openFile(const std::string& path,
                               std::string& errorMessage,
                               const std::size_t forcedOffset)
{
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) {
        errorMessage = "cannot open " + path;
        return false;
    }
    const std::streampos end = input.tellg();
    if (end <= 0) {
        errorMessage = path + " is empty";
        return false;
    }
    std::vector<std::uint8_t> data(static_cast<std::size_t>(end), 0U);
    input.seekg(0);
    if (!input.read(reinterpret_cast<char*>(data.data()),
                    static_cast<std::streamsize>(data.size()))) {
        errorMessage = "short read from " + path;
        return false;
    }
    errorMessage.clear();
    return openBuffer(std::move(data), forcedOffset);
}

bool FrameDumpReader::openBuffer(std::vector<std::uint8_t> buffer,
                                 const std::size_t forcedOffset)
{
    close();
    if (buffer.size() < kSpectrumFrameHeaderBytes) {
        return false;
    }
    data_ = std::move(buffer);

    if (forcedOffset != 0U) {
        if (forcedOffset + kSpectrumFrameHeaderBytes > data_.size()) {
            return false;
        }
        start_ = forcedOffset;
    } else if (!hasMagicAt(data_, 0U)) {
        // dma_benchmark -d 的记录格式：偏移 0 是槽号、偏移 16 才是帧头。
        // 必须先认出来，否则 resynchronise() 会把 start_ 推到 16，之后就
        // 只能当成普通帧流，丢失"每条记录对应哪个槽"的信息。
        if (data_.size() < kRecordHeaderBytes + kSpectrumFrameHeaderBytes
            || !hasMagicAt(data_, kRecordHeaderBytes)) {
            if (!resynchronise()) {
                return false;
            }
        }
    }

    detectLayout();
    offset_ = start_;
    open_ = true;
    return true;
}

void FrameDumpReader::close() noexcept
{
    data_.clear();
    data_.shrink_to_fit();
    start_ = 0U;
    offset_ = 0U;
    slotCount_ = 0U;
    layout_ = FrameDumpLayout::FrameStream;
    open_ = false;
}

bool FrameDumpReader::resynchronise() noexcept
{
    // Prefer the slot grid: a dump can start with a corrupt first slot, in
    // which case the next slot boundary is the first intact frame.
    if (data_.size() >= kSlotBytes && data_.size() % kSlotBytes == 0U) {
        for (std::size_t slot = 1U; slot < data_.size() / kSlotBytes; ++slot) {
            if (hasMagicAt(data_, slot * kSlotBytes)) {
                start_ = slot * kSlotBytes;
                return true;
            }
        }
    }
    const std::size_t probe = std::min(data_.size(), kProbeBytes);
    for (std::size_t candidate = 0U; candidate + 4U <= probe; candidate += 4U) {
        if (hasMagicAt(data_, candidate)) {
            start_ = candidate;
            return true;
        }
    }
    return false;
}

void FrameDumpReader::detectLayout() noexcept
{
    layout_ = FrameDumpLayout::FrameStream;
    slotCount_ = 0U;

    if (start_ >= data_.size()) {
        return;
    }

    const std::size_t remaining = data_.size() - start_;
    // 记录格式（dma_benchmark -d）：偏移 0 是槽号，偏移 16 才是帧头。
    // 必须放在"小于一个槽就返回"之前，否则短 dump 永远识别不到。
    if (remaining >= kRecordHeaderBytes + kSpectrumFrameHeaderBytes
        && !hasMagicAt(data_, start_)
        && hasMagicAt(data_, start_ + kRecordHeaderBytes)) {
        layout_ = FrameDumpLayout::RecordStream;
        return;
    }

    if (remaining < kSlotBytes) {
        return;
    }
    if ((data_.size() - start_) % kSlotBytes != 0U) {
        return;
    }
    const std::size_t slots = (data_.size() - start_) / kSlotBytes;
    // One intact slot boundary is enough: the tool exists to inspect dumps
    // where some slots are corrupt, so requiring all of them to be valid would
    // misclassify exactly the cases that matter.
    bool confirmed = slots == 1U;
    for (std::size_t index = 1U; !confirmed && index < slots; ++index) {
        confirmed = hasMagicAt(data_, start_ + index * kSlotBytes);
    }
    if (confirmed) {
        layout_ = FrameDumpLayout::SlotDump;
        slotCount_ = slots;
        return;
    }

}

bool FrameDumpReader::next(FrameDumpEntry& entry)
{
    entry = FrameDumpEntry {};
    if (!open_ || offset_ + kSpectrumFrameHeaderBytes > data_.size()) {
        return false;
    }

    const bool record = layout_ == FrameDumpLayout::RecordStream;
    std::size_t advanceBytes = 0U;
    const std::size_t frameOffset = offset_ + (record ? kRecordHeaderBytes : 0U);
    if (frameOffset + kSpectrumFrameHeaderBytes > data_.size()) {
        return false;
    }
    entry.fileOffset = frameOffset;

    if (record) {
        // 记录头里的 size 决定下一步走到哪里，即使这一帧解不出来也不会卡住。
        const std::uint32_t payloadSize = readLe32(data_.data() + offset_ + 4U);
        advanceBytes = kRecordHeaderBytes
            + (payloadSize != 0U ? payloadSize : kSpectrumFrameHeaderBytes);
    } else {
        advanceBytes = 0U;   // 由帧头或槽位大小决定
    }

    const std::size_t available = std::min(kSlotBytes, data_.size() - frameOffset);
    if (!parseSpectrumFrameHeader(data_.data() + frameOffset, available,
                                  entry.header, entry.error)) {
        if (layout_ == FrameDumpLayout::SlotDump) {
            offset_ += kSlotBytes;
            return true;
        }
        if (record) {
            offset_ += advanceBytes;
            return true;
        }
        offset_ = data_.size();
        return true;
    }

    auto frame = std::make_shared<SpectrumFrame>();
    const std::size_t payloadBytes =
        static_cast<std::size_t>(entry.header.frameBytes) - entry.header.headerBytes;
    if (!decodeFrame(entry.header,
                     data_.data() + frameOffset + entry.header.headerBytes,
                     payloadBytes,
                     *frame,
                     entry.error)) {
        if (layout_ == FrameDumpLayout::SlotDump) {
            offset_ += kSlotBytes;
            return true;
        }
        if (record) {
            offset_ += advanceBytes;
            return true;
        }
        offset_ = data_.size();
        return true;
    }

    entry.frame = std::move(frame);
    entry.error = SpectrumFrameParseError::None;
    if (layout_ == FrameDumpLayout::SlotDump) {
        offset_ += kSlotBytes;
    } else if (record) {
        offset_ += advanceBytes;
    } else {
        offset_ += static_cast<std::size_t>(entry.header.frameBytes);
    }
    return true;
}

bool probeFrameDump(const std::string& path,
                    SpectrumMetadata& metadata,
                    std::size_t& frameCount,
                    std::string& errorMessage)
{
    frameCount = 0U;
    FrameDumpReader reader;
    if (!reader.openFile(path, errorMessage)) {
        return false;
    }

    FrameDumpEntry entry;
    SpectrumMetadata first;
    bool haveFirst = false;
    while (reader.next(entry)) {
        if (!entry.frame) {
            continue;
        }
        ++frameCount;
        if (!haveFirst) {
            first = entry.frame->metadata;
            haveFirst = true;
        }
    }
    if (!haveFirst) {
        errorMessage = path + " contains no decodable V1 frame";
        return false;
    }
    metadata = first;
    errorMessage.clear();
    return true;
}

} // namespace rtsa
