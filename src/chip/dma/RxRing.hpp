// SPDX-License-Identifier: GPL-3.0-only
// Descriptor layout ported from Linux v6.18 drivers/net/wireless/mediatek/mt76/dma.{h,c}:
// SPDX-License-Identifier: ISC
// Copyright (C) 2016 Felix Fietkau <nbd@nbd.name>
//
// One WFDMA receive ring. Pure logic over memory the caller owns: host tests build this file.
//
// A slot never goes back to the hardware empty (RB-W2 R7): the replacement buffer is
// allocated first, and if that fails the frame is given up and its own buffer is posted
// again. The ring therefore can't drain, however long allocation keeps failing.
// A frame can have several segments. If take gives up one (RefillFailed, Dropped,
// BadLength), the caller releases the segments it holds and discards the rest up to and
// including the one with `last`.
// The caller serialises all calls.
#ifndef RZW_RX_RING_HPP
#define RZW_RX_RING_HPP

#include <stddef.h>
#include <stdint.h>

namespace rzw {
namespace chip {

struct DmaDescriptor {
    uint32_t buffer0;
    uint32_t control;
    uint32_t buffer1;
    uint32_t info;
};
static_assert(sizeof(DmaDescriptor) == 16, "hardware layout");

// The chip gets 32-bit DMA addresses (mt7921/pci.c sets a 32-bit mask). Memory that reaches
// 4 GB is refused here, whatever the caller's allocator promised; so is address 0, which is
// an address nobody set.
constexpr uint64_t kDmaEnd = 1ull << 32;

constexpr bool dmaReachable(uint64_t address, uint64_t size)
{
    return address && size && size <= kDmaEnd && address <= kDmaEnd - size;
}

struct RxBuffer {
    void *cookie; // the caller's handle; never null for a valid buffer
    uint64_t address; // the whole buffer lies below 4 GB
};

class RxBufferSource {
public:
    virtual bool allocate(RxBuffer *buffer) = 0;
    virtual void release(const RxBuffer &buffer) = 0;

protected:
    ~RxBufferSource() = default;
};

enum class RxResult : uint8_t {
    Empty,        // nothing received
    Frame,        // segment.buffer now belongs to the caller
    RefillFailed, // a segment was given up: no replacement buffer
    Dropped,      // the hardware marked the segment as dropped
    BadLength,    // length 0 or longer than the buffer
    Broken,       // ring not set up
};

struct RxSegment {
    RxBuffer buffer;
    uint32_t length;
    uint32_t info;
    bool last; // last segment of the frame; valid for every result except Empty and Broken
};

struct RxRingCounters {
    uint64_t segments;
    uint64_t refillFailed;
    uint64_t dropped;
    uint64_t badLength;
};

class RxRing {
public:
    // Starts at index 0: the caller resets the ring's hardware indices as well.
    // descriptors and buffers have count entries; descriptorAddress is the DMA address of
    // descriptors. bufferSize is what the hardware may write. False: nothing was changed.
    bool setUp(DmaDescriptor *descriptors, uint64_t descriptorAddress, RxBuffer *buffers, uint32_t count, uint32_t bufferSize,
               RxBufferSource *source);

    // Posts buffers until the ring is full. True if it is full. Call before enabling the
    // ring; a false result is an error the caller must report, and may be retried.
    bool fill();

    // Takes one received segment and posts a buffer in its place.
    RxResult take(RxSegment *segment);

    // Returns every posted buffer to the source. Only with the hardware stopped.
    void tearDown();

    // The value for the ring's CPU index register, after fill or take. Write it after a
    // store barrier.
    uint32_t cpuIndex() const { return head_; }
    // The value for the ring's base register.
    uint32_t baseAddress() const { return base_; }
    uint32_t posted() const { return posted_; }
    const RxRingCounters &counters() const { return counters_; }

private:
    bool usable(const RxBuffer &buffer) const;
    void post(const RxBuffer &buffer);

    DmaDescriptor *descriptors_ = nullptr;
    RxBuffer *buffers_ = nullptr;
    RxBufferSource *source_ = nullptr;
    uint32_t base_ = 0;
    uint32_t count_ = 0;
    uint32_t bufferSize_ = 0;
    uint32_t head_ = 0; // next slot to post
    uint32_t tail_ = 0; // next slot to take
    uint32_t posted_ = 0;
    RxRingCounters counters_ = {};
};

} // namespace chip
} // namespace rzw

#endif
