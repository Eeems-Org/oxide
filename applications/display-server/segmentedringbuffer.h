#pragma once

#include <libblight_protocol/ringbuffer.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <vector>

class SegmentedRingBuffer : public BlightProtocol::RingBufferBase {
public:
  static constexpr uint32_t SEGMENT_SHIFT = 12;
  static constexpr uint32_t SEGMENT_SIZE = 1u << SEGMENT_SHIFT;
  static constexpr uint32_t SEGMENT_MASK = SEGMENT_SIZE - 1;
  static constexpr uint32_t SLOT_COUNT = 256;
  static constexpr uint32_t MAX_BYTES = SLOT_COUNT * SEGMENT_SIZE;
  static constexpr uint32_t SLOT_MASK = MAX_BYTES - 1;

  SegmentedRingBuffer();
  ~SegmentedRingBuffer();

  SegmentedRingBuffer(const SegmentedRingBuffer&) = delete;
  SegmentedRingBuffer& operator=(const SegmentedRingBuffer&) = delete;

  bool write(const void* data, size_t count);
  size_t room() const;
  size_t wait_and_read(void* buf, size_t count);
  size_t read(void* buf, size_t count);
  size_t peek(void* buf, size_t count, uint32_t& tail);
  void consume(uint32_t tail, size_t count);
  void interrupt();
  size_t segment_count() const;
  size_t free_count() const;

private:
  static constexpr uint32_t RECLAIM_OVERSHOOT = SEGMENT_SIZE / 2;
  static uint32_t slot_of(uint32_t counter) {
    return (counter & SLOT_MASK) >> SEGMENT_SHIFT;
  }
  static uint32_t offset_of(uint32_t counter) { return counter & SEGMENT_MASK; }
  size_t occupancy() const;
  char* acquire_segment(uint32_t slot);
  void reclaim_after_read(uint32_t tail, uint32_t count);
  size_t copy_out(char* buf, uint32_t start, size_t count) const;

  std::atomic<char*> segments[SLOT_COUNT];
  std::atomic<uint32_t> instanceEnd[SLOT_COUNT];
  std::vector<char*> freeSegments;

  mutable std::mutex m_poolMutex;
  std::atomic<bool> m_interrupted;
};
