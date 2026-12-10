#include "segmentedringbuffer.h"

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>

SegmentedRingBuffer::SegmentedRingBuffer()
  : RingBufferBase(false)
  , m_interrupted{false} {
  for (std::atomic<char*>& slot : segments) {
    slot.store(nullptr, std::memory_order_relaxed);
  }
  for (std::atomic<uint32_t>& end : instanceEnd) {
    end.store(0, std::memory_order_relaxed);
  }
}

SegmentedRingBuffer::~SegmentedRingBuffer() {
  for (std::atomic<char*>& slot : segments) {
    char* segment = slot.load();
    if (segment != nullptr) {
      std::free(segment);
    }
  }
  for (char* segment : freeSegments) {
    std::free(segment);
  }
  freeSegments.clear();
}

char*
SegmentedRingBuffer::acquire_segment(uint32_t slot) {
  char* segment = segments[slot].load(std::memory_order_acquire);
  if (segment != nullptr) {
    return segment;
  }
  if (!freeSegments.empty()) {
    segment = freeSegments.back();
    freeSegments.pop_back();
  } else {
    segment = static_cast<char*>(std::malloc(SEGMENT_SIZE));
  }
  if (segment == nullptr) {
    return nullptr;
  }
  segments[slot].store(segment, std::memory_order_release);
  return segment;
}

void
SegmentedRingBuffer::reclaim_after_read(uint32_t tail, uint32_t count) {
  if (count <= RECLAIM_OVERSHOOT) {
    return;
  }
  const uint32_t newTail = tail + count;
  const uint32_t threshold = newTail - RECLAIM_OVERSHOOT;
  uint32_t slot = slot_of(tail);
  const uint32_t steps = count / SEGMENT_SIZE + 1;
  std::lock_guard<std::mutex> pool(m_poolMutex);
  for (uint32_t i = 0; i < steps; ++i) {
    if (
      segments[slot].load(std::memory_order_acquire) != nullptr &&
      static_cast<int32_t>(
        instanceEnd[slot].load(std::memory_order_relaxed) - threshold
      ) <= 0
    ) {
      freeSegments.push_back(
        segments[slot].exchange(nullptr, std::memory_order_acq_rel)
      );
    }
    slot = (slot + 1) % SLOT_COUNT;
  }
}

size_t
SegmentedRingBuffer::occupancy() const {
  uint32_t h = head.load(std::memory_order_relaxed);
  uint32_t t = tail.load(std::memory_order_acquire);
  return static_cast<size_t>(h - t);
}

bool
SegmentedRingBuffer::write(const void* data, size_t count) {
  if (count == 0 || count > MAX_BYTES) {
    return false;
  }
  if (occupancy() + count > MAX_BYTES) {
    return false;
  }

  const uint32_t start = head.load(std::memory_order_relaxed);
  const char* bytes = static_cast<const char*>(data);

  std::vector<char*> slotSegments(SLOT_COUNT, nullptr);
  uint32_t cursor = start;
  size_t remaining = count;
  while (remaining > 0) {
    uint32_t slot = slot_of(cursor);
    size_t room = SEGMENT_SIZE - offset_of(cursor);
    size_t chunk = remaining < room ? remaining : room;
    char* segment = slotSegments[slot];
    if (segment == nullptr) {
      // Hold the pool lock from the segment load through the instanceEnd
      // store so a concurrent reclaim cannot detach the segment mid-write.
      std::lock_guard<std::mutex> pool(m_poolMutex);
      segment = segments[slot].load(std::memory_order_acquire);
      if (segment == nullptr) {
        segment = acquire_segment(slot);
      }
      if (segment == nullptr) {
        return false;
      }
      std::memcpy(segment + offset_of(cursor), bytes, chunk);
      instanceEnd[slot].store(
        cursor + static_cast<uint32_t>(chunk) - 1, std::memory_order_relaxed
      );
      slotSegments[slot] = segment;
    }
    cursor += static_cast<uint32_t>(chunk);
    bytes += chunk;
    remaining -= chunk;
  }

  commitHead(start + static_cast<uint32_t>(count) - 1);
  return true;
}

size_t
SegmentedRingBuffer::room() const {
  size_t used = occupancy();
  return used >= MAX_BYTES ? 0 : static_cast<size_t>(MAX_BYTES) - used;
}

size_t
SegmentedRingBuffer::copy_out(char* buf, uint32_t start, size_t count) const {
  char* out = buf;
  uint32_t cursor = start;
  size_t remaining = count;
  while (remaining > 0) {
    uint32_t slot = slot_of(cursor);
    char* segment = segments[slot].load(std::memory_order_acquire);
    if (segment == nullptr) {
      return static_cast<size_t>(cursor - start);
    }
    size_t room = SEGMENT_SIZE - offset_of(cursor);
    size_t chunk = remaining < room ? remaining : room;
    std::memcpy(out, segment + offset_of(cursor), chunk);
    out += chunk;
    cursor += static_cast<uint32_t>(chunk);
    remaining -= chunk;
  }
  return count;
}

size_t
SegmentedRingBuffer::wait_and_read(void* buf, size_t count) {
  if (count == 0 || count > MAX_BYTES) {
    return 0;
  }
  while (!m_interrupted.load(std::memory_order_acquire)) {
    std::optional<uint32_t> t = peekTail();
    if (t.has_value() && occupancy() >= count) {
      uint32_t tail = *t;
      size_t copied = copy_out(static_cast<char*>(buf), tail, count);
      if (copied == count) {
        const uint32_t new_tail = tail + static_cast<uint32_t>(count);
        releaseTail(new_tail - 1);
        reclaim_after_read(tail, static_cast<uint32_t>(count));
        return copied;
      }
      return 0;
    }
    uint32_t h = head.load(std::memory_order_acquire);
    while (head.load(std::memory_order_acquire) == h) {
      if (head_interrupted.exchange(false)) {
        return 0;
      }
      if (!futex_wait(head, h, 0)) {
        return 0;
      }
    }
  }
  return 0;
}

size_t
SegmentedRingBuffer::read(void* buf, size_t count) {
  if (
    count == 0 || count > MAX_BYTES ||
    m_interrupted.load(std::memory_order_acquire)
  ) {
    return 0;
  }
  std::optional<uint32_t> t = tryConsume();
  if (!t.has_value()) {
    return 0;
  }
  uint32_t tail = *t;
  if (occupancy() < count) {
    return 0;
  }
  size_t copied = copy_out(static_cast<char*>(buf), tail, count);
  if (copied == count) {
    const uint32_t new_tail = tail + static_cast<uint32_t>(count);
    releaseTail(new_tail - 1);
    reclaim_after_read(tail, static_cast<uint32_t>(count));
    return copied;
  }
  return 0;
}

size_t
SegmentedRingBuffer::peek(void* buf, size_t count, uint32_t& tail) {
  if (
    count == 0 || count > MAX_BYTES ||
    m_interrupted.load(std::memory_order_acquire)
  ) {
    return 0;
  }
  std::optional<uint32_t> t = peekTail();
  if (!t.has_value()) {
    return 0;
  }
  uint32_t start = *t;
  size_t avail = occupancy();
  size_t n = count < avail ? count : avail;
  if (copy_out(static_cast<char*>(buf), start, n) != n) {
    return 0;
  }
  tail = start;
  return n;
}

void
SegmentedRingBuffer::consume(uint32_t tail, size_t count) {
  if (count == 0) {
    return;
  }
  releaseTail(tail + static_cast<uint32_t>(count) - 1);
  reclaim_after_read(tail, static_cast<uint32_t>(count));
}

void
SegmentedRingBuffer::interrupt() {
  m_interrupted.store(true, std::memory_order_release);
  RingBufferBase::interrupt();
}

size_t
SegmentedRingBuffer::segment_count() const {
  std::lock_guard<std::mutex> pool(m_poolMutex);
  size_t live = 0;
  for (const std::atomic<char*>& slot : segments) {
    if (slot.load(std::memory_order_acquire) != nullptr) {
      live++;
    }
  }
  return live;
}

size_t
SegmentedRingBuffer::free_count() const {
  std::lock_guard<std::mutex> pool(m_poolMutex);
  return freeSegments.size();
}
