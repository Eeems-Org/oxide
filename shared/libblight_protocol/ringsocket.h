#pragma once
#include <memory>

#include "libblight_protocol_global.h"

#include "ringbuffer.h"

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
  using PacketSmall = Packet<256>;
  using PacketMedium = Packet<1024>;
  using PacketLarge = Packet<4096>;
  extern template class LIBBLIGHT_PROTOCOL_EXPORT RingBuffer<PacketSmall, 256>;
  extern template class LIBBLIGHT_PROTOCOL_EXPORT RingBuffer<PacketMedium, 64>;
  extern template class LIBBLIGHT_PROTOCOL_EXPORT RingBuffer<PacketLarge, 16>;

  enum PacketSize { Small = 0, Medium = 1, Large = 2 };

  enum RingSocketFlags : uint32_t {
    None = 0,
    Closed = 1 << 0,
    Blocking = 1 << 1
  };

  constexpr RingSocketFlags operator|(RingSocketFlags a, RingSocketFlags b) {
    return static_cast<RingSocketFlags>(
      static_cast<uint32_t>(a) | static_cast<uint32_t>(b)
    );
  }
  constexpr RingSocketFlags operator&(RingSocketFlags a, RingSocketFlags b) {
    return static_cast<RingSocketFlags>(
      static_cast<uint32_t>(a) & static_cast<uint32_t>(b)
    );
  }
  constexpr RingSocketFlags operator^(RingSocketFlags a, RingSocketFlags b) {
    return static_cast<RingSocketFlags>(
      static_cast<uint32_t>(a) ^ static_cast<uint32_t>(b)
    );
  }
  constexpr RingSocketFlags operator~(RingSocketFlags a) {
    return static_cast<RingSocketFlags>(~static_cast<uint32_t>(a));
  }

  class DuplexRingSocket;

  class RingSocket {
  public:
    static std::shared_ptr<RingSocket>
    create(bool blocking = true, PacketSize size = PacketSize::Small);
    static std::shared_ptr<RingSocket>
    open(int fd, PacketSize size, off_t offset = 0);
    static std::shared_ptr<RingSocket>
    open(int fd, std::shared_ptr<void> buffer, PacketSize size);
    static std::pair<std::shared_ptr<RingSocket>, std::shared_ptr<RingSocket>>
    create_pair(bool blocking = true, PacketSize size = PacketSize::Small);

    ~RingSocket();
    RingSocket(const RingSocket&) = delete;
    RingSocket& operator=(const RingSocket&) = delete;
    RingSocket(RingSocket&&) = delete;
    RingSocket& operator=(RingSocket&&) = delete;

    ssize_t write(const void* data, size_t count);
    ssize_t read(void* buf, size_t count);
    int poll(int events);
    int poll(int events, int timeout);
    int close();
    bool is_blocking() const;
    bool is_closed() const;
    int handle();
    bool is_writable();
    void set_writable(bool writable);
    void interrupt();

  protected:
    explicit RingSocket(
      int fd,
      std::shared_ptr<void> buffer,
      PacketSize size,
      off_t offset
    );
    explicit RingSocket(int fd, std::shared_ptr<void> buffer, PacketSize size);
    RingBufferBase* base();
    RingBufferBase* base() const;

    friend class DuplexRingSocket;

  private:
    bool writable;
    int fd;
    std::shared_ptr<void> buffer;
    PacketSize size;
    PacketLarge unread{};

    bool is_full();
    size_t chunk_size();
    static std::pair<int, std::shared_ptr<void>> createBuffer(PacketSize size);
    static std::shared_ptr<void>
    fromMemory(int fd, PacketSize size, off_t offset);
  };

  class DuplexRingSocket {
  public:
    static std::shared_ptr<DuplexRingSocket> open(int fd, PacketSize size);
    static std::shared_ptr<DuplexRingSocket>
    create(bool blocking = true, PacketSize size = PacketSize::Small);

    ~DuplexRingSocket();
    DuplexRingSocket(const DuplexRingSocket&) = delete;
    DuplexRingSocket& operator=(const DuplexRingSocket&) = delete;
    DuplexRingSocket(DuplexRingSocket&&) = delete;
    DuplexRingSocket& operator=(DuplexRingSocket&&) = delete;

    std::shared_ptr<RingSocket> operator[](size_t index);
    const std::shared_ptr<RingSocket> operator[](size_t index) const;
    std::shared_ptr<RingSocket> get(int index) const;
    int close();
    int handle();

  protected:
    explicit DuplexRingSocket(int fd, PacketSize size);
    explicit DuplexRingSocket(
      int fd,
      std::shared_ptr<void> buffer,
      PacketSize size
    );
    explicit DuplexRingSocket(
      std::pair<int, std::shared_ptr<void>> data,
      PacketSize size
    );

  private:
    PacketSize size;
    std::shared_ptr<void> buffer;
    std::shared_ptr<RingSocket> socket0;
    std::shared_ptr<RingSocket> socket1;
    int fd;

    std::shared_ptr<void> getBuffer(int index) const;
  };
}
#endif
