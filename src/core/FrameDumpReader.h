#pragma once

#include "core/SpectrumFrame.h"
#include "core/SpectrumFrameCodec.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace rtsa {

enum class FrameDumpLayout : std::uint8_t {
    FrameStream,   // 帧首尾相接
    SlotDump,      // 整环槽位，每槽一帧（RTSA_SLOT_SIZE）
    RecordStream   // dma_benchmark -d：每条 16 字节记录头 + 帧
};

struct FrameDumpEntry {
    SpectrumFramePtr frame;   // null when this slot/frame could not be decoded
    SpectrumFrameHeader header {};
    SpectrumFrameParseError error = SpectrumFrameParseError::None;
    std::size_t fileOffset = 0U;
};

// Sequential reader for a captured DMA dump. Accepts three shapes:
//   * frame stream:  frames concatenated back to back
//   * slot dump:     whole ring slots (RTSA_SLOT_SIZE each), one frame per slot
//   * record stream: what `dma_benchmark -d` writes (16 B header per slot with
//                    index/size/status/sequence, then the frame). Accepting it
//                    keeps the forensic dump directly replayable.
// Shared by the offline tool and the replay source so both agree on layout
// detection and on how a frame is decoded.
class FrameDumpReader final {
public:
    // forcedOffset == 0 means "detect automatically". A dump that starts
    // mid-slot or with a corrupt first slot is resynchronised on the slot grid,
    // then on a 4-byte grid inside the first 64 KiB.
    bool openFile(const std::string& path,
                  std::string& errorMessage,
                  std::size_t forcedOffset = 0U);
    bool openBuffer(std::vector<std::uint8_t> buffer,
                    std::size_t forcedOffset = 0U);
    void close() noexcept;

    bool isOpen() const noexcept { return open_; }
    FrameDumpLayout layout() const noexcept { return layout_; }
    std::size_t slotCount() const noexcept { return slotCount_; }
    std::size_t byteSize() const noexcept { return data_.size(); }
    std::size_t startOffset() const noexcept { return start_; }

    // Returns false when the dump is exhausted. A failed decode still returns
    // true with entry.frame == nullptr so callers can report the reason.
    bool next(FrameDumpEntry& entry);
    void rewind() noexcept { offset_ = start_; }

private:
    void detectLayout() noexcept;
    bool resynchronise() noexcept;

    std::vector<std::uint8_t> data_;
    std::size_t start_ = 0U;
    std::size_t offset_ = 0U;
    std::size_t slotCount_ = 0U;
    FrameDumpLayout layout_ = FrameDumpLayout::FrameStream;
    bool open_ = false;
};

// Read the first decodable frame's metadata without leaving a reader open.
// Used to pre-fill the UI (centre/span/bin count) when replaying a dump.
bool probeFrameDump(const std::string& path,
                    SpectrumMetadata& metadata,
                    std::size_t& frameCount,
                    std::string& errorMessage);

} // namespace rtsa
