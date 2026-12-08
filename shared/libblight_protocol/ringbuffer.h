#pragma once
#include <array>
#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <linux/input.h>
#include <new>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>

#include "libblight_protocol_global.h"

#ifdef __cplusplus

namespace BlightProtocol {
  class RingBufferBase {
  protected:
    using AtomicWord = std::atomic<uint32_t>;
    static_assert(
      AtomicWord::is_always_lock_free,
      "RingBuffer requires lock-free atomic for shared memory safety"
    );
    static_assert(
      sizeof(AtomicWord) == sizeof(uint32_t),
      "AtomicWord layout must match uint32_t for futex"
    );
    static_assert(
      alignof(AtomicWord) == alignof(uint32_t),
      "AtomicWord alignment must match uint32_t for futex"
    );
    static_assert(
      std::is_standard_layout_v<AtomicWord>,
      "AtomicWord must be standard layout for direct memory access"
    );

    alignas(64) AtomicWord head;
    alignas(64) AtomicWord tail;
    alignas(64) AtomicWord overflow;
    alignas(64) AtomicWord flags;
    std::atomic<bool> head_interrupted;
    std::atomic<bool> tail_interrupted;
    bool allow_overflow;

    RingBufferBase(bool allow_overflow) noexcept;
    ~RingBufferBase();

    RingBufferBase(const RingBufferBase&) = delete;
    RingBufferBase& operator=(const RingBufferBase&) = delete;
    RingBufferBase(RingBufferBase&&) = delete;
    RingBufferBase& operator=(RingBufferBase&&) = delete;

    static bool
    futex_wait(AtomicWord& word, uint32_t expected, int timeout = 0) noexcept;
    static void futex_wake(AtomicWord& word) noexcept;

    bool full(uint32_t size);
    bool wait_for_space(uint32_t size, int timeout = 0);
    uint32_t reserveHead(uint32_t size);
    void commitHead(uint32_t headIndex);
    std::optional<uint32_t> tryConsume();
    std::optional<uint32_t> waitForTail(int timeout = 0);
    std::optional<uint32_t> peekTail();
    void releaseTail(uint32_t tailIndex);

  public:
    bool empty() const;
    bool overflowed() const;
    size_t size() const;
    void interrupt() noexcept;
    bool can_overflow() const;

    uint32_t getFlags() const;
    void setFlags(uint32_t bits);
    bool testFlags(uint32_t mask) const;

    template<typename Enum>
    void setFlags(Enum flag) {
      setFlags(static_cast<uint32_t>(flag));
    }

    template<typename Enum>
    bool testFlags(Enum flag) const {
      return testFlags(static_cast<uint32_t>(flag));
    }

    static int createSharedMemoryInstance(
      size_t size,
      const char* name,
      void** instancePtr
    );
    static void* mapSharedMemoryInstance(int fd, size_t size, off_t offset = 0);
    static void unmapSharedMemoryInstance(void* mem, size_t size);
  };

  template<typename T, size_t Size>
  class DuplexRingBuffer;

  template<typename T, size_t Size>
  class RingBuffer : public RingBufferBase {
    static_assert(
      (Size & (Size - 1)) == 0,
      "RingBuffer size must be a power of 2 for lock-free operation"
    );
    static constexpr size_t MASK = Size - 1;

  private:
    RingBuffer(bool allow_overflow) noexcept
      : RingBufferBase{allow_overflow}
      , values{} {}

    friend class DuplexRingBuffer<T, Size>;

    RingBuffer(const RingBuffer&) = delete;
    RingBuffer& operator=(const RingBuffer&) = delete;
    RingBuffer(RingBuffer&&) = delete;
    RingBuffer& operator=(RingBuffer&&) = delete;

  public:
    static void operator delete(void* ptr) noexcept {
      if (ptr == nullptr) {
        return;
      }
      RingBufferBase::unmapSharedMemoryInstance(
        ptr, sizeof(RingBuffer<T, Size>)
      );
    }

    void insert(const T& event) {
      uint32_t h = reserveHead(Size);
      values[h & MASK] = event;
      commitHead(h);
    }

    std::optional<T> take() {
      std::optional<uint32_t> t = tryConsume();
      if (!t.has_value()) {
        return {};
      }
      T event = values[t.value() & MASK];
      releaseTail(t.value());
      return {event};
    }

    std::optional<T> wait_for_values(int timeout = 0) {
      auto t = waitForTail(timeout);
      if (!t.has_value()) {
        return {};
      }
      T event = values[t.value() & MASK];
      releaseTail(t.value());
      return {event};
    }

    bool wait_for_insert(int timeout = 0) {
      return waitForTail(timeout).has_value();
    }

    bool wait_for_space(int timeout = 0) {
      return RingBufferBase::wait_for_space(Size, timeout);
    }

    bool full() { return RingBufferBase::full(Size); }

    std::optional<T> next() {
      auto t = peekTail();
      return t.has_value() ? std::optional<T>(values[t.value() & MASK])
                           : std::nullopt;
    }

    static std::pair<int, RingBuffer<T, Size>*> createSharedMemory(
      bool allow_overflow = false
    ) {
      char name[64];
      std::snprintf(name, sizeof(name), "RingBuffer<%zu,%zu>", sizeof(T), Size);
      void* mem;
      int fd =
        createSharedMemoryInstance(sizeof(RingBuffer<T, Size>), name, &mem);
      if (fd < 0) {
        return {-1, nullptr};
      }
      return {fd, new (mem) RingBuffer<T, Size>(allow_overflow)};
    }

    static RingBuffer<T, Size>* fromSharedMemory(int fd, off_t offset = 0) {
      return static_cast<RingBuffer<T, Size>*>(
        mapSharedMemoryInstance(fd, sizeof(RingBuffer<T, Size>), offset)
      );
    }

  private:
    std::array<T, Size> values;
  };

  template<typename T, size_t Size>
  class DuplexRingBuffer {
    static_assert(
      (Size & (Size - 1)) == 0,
      "DuplexRingBuffer size must be a power of 2 for lock-free operation"
    );

  private:
    DuplexRingBuffer(bool allow_overflow) noexcept
      : buffer0{allow_overflow}
      , buffer1{allow_overflow} {}

    DuplexRingBuffer(const DuplexRingBuffer&) = delete;
    DuplexRingBuffer& operator=(const DuplexRingBuffer&) = delete;
    DuplexRingBuffer(DuplexRingBuffer&&) = delete;
    DuplexRingBuffer& operator=(DuplexRingBuffer&&) = delete;

  public:
    static void operator delete(void* ptr) noexcept {
      if (ptr == nullptr) {
        return;
      }
      RingBufferBase::unmapSharedMemoryInstance(
        ptr, sizeof(DuplexRingBuffer<T, Size>)
      );
    }

    RingBuffer<T, Size>& get(size_t index) {
      switch (index) {
        case 0:
          return buffer0;
        case 1:
          return buffer1;
        default:
          throw std::out_of_range("DuplexRingBuffer index out of range");
      }
    }

    RingBuffer<T, Size>& operator[](size_t index) { return get(index); }

    const RingBuffer<T, Size>& operator[](size_t index) const {
      return const_cast<DuplexRingBuffer*>(this)->get(index);
    }

    static DuplexRingBuffer<T, Size>* fromSharedMemory(int fd) {
      return static_cast<DuplexRingBuffer<T, Size>*>(
        RingBufferBase::mapSharedMemoryInstance(
          fd, sizeof(DuplexRingBuffer<T, Size>)
        )
      );
    }

    static std::pair<int, DuplexRingBuffer<T, Size>*> createSharedMemory(
      bool allow_overflow = false
    ) {
      char name[64];
      std::snprintf(
        name, sizeof(name), "DuplexRingBuffer<%zu,%zu>", sizeof(T), Size
      );
      void* mem;
      int fd = RingBufferBase::createSharedMemoryInstance(
        sizeof(DuplexRingBuffer<T, Size>), name, &mem
      );
      if (fd < 0) {
        return {-1, nullptr};
      }
      return {fd, new (mem) DuplexRingBuffer<T, Size>(allow_overflow)};
    }

  private:
    RingBuffer<T, Size> buffer0;
    alignas(4096) RingBuffer<T, Size> buffer1;
  };

  constexpr size_t EVDEV_RING_BUFFER_SIZE = 64;
  using EvdevRingBuffer = RingBuffer<input_event, EVDEV_RING_BUFFER_SIZE>;
  extern template class LIBBLIGHT_PROTOCOL_EXPORT
    RingBuffer<input_event, EVDEV_RING_BUFFER_SIZE>;
}
#endif
