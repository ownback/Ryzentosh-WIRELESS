// SPDX-License-Identifier: GPL-3.0-only
// Descriptor handling ported from Linux v6.18 drivers/net/wireless/mediatek/mt76/dma.{h,c}
// (mt76_dma_add_rx_buf, mt76_dma_dequeue, mt76_dma_get_buf); the refill policy is ours:
// SPDX-License-Identifier: ISC
// Copyright (C) 2016 Felix Fietkau <nbd@nbd.name>
#include "RxRing.hpp"

namespace rzw {
namespace chip {

namespace {

constexpr uint32_t kDone = 1u << 31;
constexpr uint32_t kLastSegment = 1u << 30;
constexpr uint32_t kLengthShift = 16;
constexpr uint32_t kLengthMask = 0x3fff;
constexpr uint32_t kDropMask = 1u << 12 | 1u << 14; // "to host A", "drop"; mt76's other drop rules are for WED

static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "descriptors are little-endian");
static_assert(!dmaReachable(0, 1) && dmaReachable(1, 1) && dmaReachable(0xffffffff, 1), "the last byte below 4 GB");
static_assert(!dmaReachable(0xffffffff, 2) && !dmaReachable(kDmaEnd, 1) && !dmaReachable(~0ull, 2), "4 GB and up");

} // namespace

bool RxRing::setUp(DmaDescriptor *descriptors, uint64_t descriptorAddress, RxBuffer *buffers, uint32_t count,
                   uint32_t bufferSize, RxBufferSource *source)
{
    if (count_ || !descriptors || !buffers || !source || count < 2 || !bufferSize || bufferSize > kLengthMask)
        return false;
    if (!dmaReachable(descriptorAddress, static_cast<uint64_t>(count) * sizeof(DmaDescriptor)))
        return false;
    base_ = static_cast<uint32_t>(descriptorAddress);
    descriptors_ = descriptors;
    buffers_ = buffers;
    source_ = source;
    count_ = count;
    bufferSize_ = bufferSize;
    head_ = tail_ = posted_ = 0;
    counters_ = {};
    for (uint32_t i = 0; i < count; ++i) {
        descriptors[i] = {0, kDone, 0, 0}; // host-owned until posted
        buffers[i] = {nullptr, 0};
    }
    return true;
}

bool RxRing::usable(const RxBuffer &buffer) const
{
    return buffer.cookie && dmaReachable(buffer.address, bufferSize_);
}

void RxRing::post(const RxBuffer &buffer)
{
    DmaDescriptor &d = descriptors_[head_];
    buffers_[head_] = buffer;
    d.buffer0 = static_cast<uint32_t>(buffer.address);
    d.buffer1 = 0;
    d.info = 0;
    __atomic_store_n(&d.control, bufferSize_ << kLengthShift, __ATOMIC_RELEASE);
    head_ = head_ + 1 == count_ ? 0 : head_ + 1;
    ++posted_;
}

bool RxRing::fill()
{
    if (!count_)
        return false;
    while (posted_ < count_ - 1) {
        RxBuffer fresh = {nullptr, 0};
        if (!source_->allocate(&fresh)) {
            ++counters_.refillFailed;
            return false;
        }
        if (!usable(fresh)) {
            if (fresh.cookie)
                source_->release(fresh);
            ++counters_.refillFailed;
            return false;
        }
        post(fresh);
    }
    return true;
}

RxResult RxRing::take(RxSegment *segment)
{
    *segment = {{nullptr, 0}, 0, 0, false};
    if (!count_)
        return RxResult::Broken;
    if (!posted_)
        return RxResult::Empty;
    const uint32_t control = __atomic_load_n(&descriptors_[tail_].control, __ATOMIC_ACQUIRE);
    if (!(control & kDone))
        return RxResult::Empty;

    const RxBuffer received = buffers_[tail_];
    segment->length = control >> kLengthShift & kLengthMask;
    segment->info = descriptors_[tail_].info;
    segment->last = control & kLastSegment;

    RxResult result = RxResult::Frame;
    RxBuffer next = received;
    if (control & kDropMask) {
        ++counters_.dropped;
        result = RxResult::Dropped;
    } else if (!segment->length || segment->length > bufferSize_) {
        ++counters_.badLength;
        result = RxResult::BadLength;
    } else {
        RxBuffer fresh = {nullptr, 0};
        const bool allocated = source_->allocate(&fresh);
        if (allocated && usable(fresh)) {
            next = fresh;
            segment->buffer = received;
            ++counters_.segments;
        } else {
            if (allocated && fresh.cookie)
                source_->release(fresh);
            ++counters_.refillFailed;
            result = RxResult::RefillFailed;
        }
    }
    buffers_[tail_] = {nullptr, 0};
    tail_ = tail_ + 1 == count_ ? 0 : tail_ + 1;
    --posted_;
    post(next);
    return result;
}

void RxRing::tearDown()
{
    for (uint32_t i = 0; i < count_; ++i) {
        if (buffers_[i].cookie)
            source_->release(buffers_[i]);
        buffers_[i] = {nullptr, 0};
        descriptors_[i] = {0, kDone, 0, 0};
    }
    base_ = count_ = head_ = tail_ = posted_ = 0;
}

} // namespace chip
} // namespace rzw
