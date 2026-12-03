#pragma once

#include "libblight_protocol_global.h"
#include "ringbuffer.h"
#include <memory>

#ifdef __cplusplus
namespace BlightProtocol {
  constexpr size_t bits_for_max(size_t max) {
    return max <= 1 ? 1 : 64 - __builtin_clzll(max - 1);
  }
  constexpr size_t bytes_for_bits(size_t bits) {
    return (bits + 7) / 8;
  }
  template<size_t RawSize>
  struct Packet {
    static constexpr size_t HEADER_BITS = bits_for_max(RawSize - 2);
    static constexpr size_t HEADER_BYTES = bytes_for_bits(HEADER_BITS);
    static constexpr size_t MAX_DATA = RawSize - HEADER_BYTES;
    static constexpr size_t SIZE_BITS = bits_for_max(MAX_DATA);
    static constexpr size_t SIZE_BYTES = bytes_for_bits(SIZE_BITS);
    static constexpr size_t PADDING = SIZE_BYTES * 8 - SIZE_BITS;

    uint8_t raw[RawSize];
    uint16_t size() const {
      uint16_t v = 0;
      for (size_t i = 0; i < SIZE_BYTES; ++i) {
        v = (v << 8) | raw[i];
      }
      return v >> PADDING;
    }
    void set_size(uint16_t size) {
      uint16_t v = size << PADDING;
      for (size_t i = SIZE_BYTES; i-- > 0;) {
        raw[i] = v & 0xFF;
        v >>= 8;
      }
    }
    uint8_t* data() { return &raw[SIZE_BYTES]; }
    const uint8_t* data() const { return &raw[SIZE_BYTES]; }
  };
  extern template class LIBBLIGHT_PROTOCOL_EXPORT RingBuffer<Packet<256>, 256>;
  extern template class LIBBLIGHT_PROTOCOL_EXPORT RingBuffer<Packet<1024>, 64>;
  extern template class LIBBLIGHT_PROTOCOL_EXPORT RingBuffer<Packet<4096>, 16>;

  enum PacketSize { Small = 0, Medium = 1, Large = 2 };

  class RingSocket {
  public:
    static std::shared_ptr<RingSocket>
    create(bool blocking = true, PacketSize size = PacketSize::Small);
    static std::shared_ptr<RingSocket>
    open(int fd, bool blocking = true, PacketSize size = PacketSize::Small);
    static std::pair<std::shared_ptr<RingSocket>, std::shared_ptr<RingSocket>>
    create_pair(bool blocking = true, PacketSize size = PacketSize::Small);

    ~RingSocket();
    RingSocket(const RingSocket&) = delete;
    RingSocket& operator=(const RingSocket&) = delete;
    RingSocket(RingSocket&&) = delete;
    RingSocket& operator=(RingSocket&&) = delete;

    ssize_t write(const void* data, size_t count);
    ssize_t read(void* buf, size_t count);
    int close();
    bool is_blocking();
    void set_blocking(bool blocking);
    int handle();
    bool is_writable();
    void set_writable(bool writable);

  protected:
    explicit RingSocket(int fd, bool blocking, PacketSize size);
    explicit RingSocket(
      int fd,
      std::shared_ptr<void> buffer,
      bool blocking,
      PacketSize size
    );
    explicit RingSocket(bool blocking, PacketSize size);

  private:
    bool blocking;
    bool writable;
    int fd;
    std::shared_ptr<void> buffer;
    PacketSize size;
    Packet<4096> unread{};

    bool is_full();
    inline size_t chunk_size() {
      switch (size) {
        case Small:
          return Packet<256>::MAX_DATA;
        case Medium:
          return Packet<1024>::MAX_DATA;
        case Large:
          return Packet<4096>::MAX_DATA;
        default:
          return -1;
      }
    }
    inline std::pair<int, std::shared_ptr<void>> createBuffer();
    static std::shared_ptr<void> fromMemory(int fd, PacketSize size);
  };
}
#endif
