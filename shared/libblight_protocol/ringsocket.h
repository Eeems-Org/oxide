#pragma once

#include "libblight_protocol_global.h"
#include "ringbuffer.h"
#include <memory>

#ifdef __cplusplus
namespace BlightProtocol {
  struct Packet {
    uint8_t size;
    uint8_t data[255];
  };
  constexpr size_t RING_SOCKET_QUEUE_SIZE = 256;
  using RingSocketBuffer = RingBuffer<Packet, RING_SOCKET_QUEUE_SIZE>;
  extern template class LIBBLIGHT_PROTOCOL_EXPORT
    RingBuffer<Packet, RING_SOCKET_QUEUE_SIZE>;

  class RingSocket {
  public:
    static std::shared_ptr<RingSocket> create(bool blocking = true);
    static std::shared_ptr<RingSocket> open(int fd);
    static std::pair<std::shared_ptr<RingSocket>, std::shared_ptr<RingSocket>>
    create_pair(bool blocking = true);

    ~RingSocket() = default;
    RingSocket(const RingSocket&) = delete;
    RingSocket& operator=(const RingSocket&) = delete;
    RingSocket(RingSocket&&) = delete;
    RingSocket& operator=(RingSocket&&) = delete;

    ssize_t write(const void* data, size_t count);
    ssize_t read(void* buf, size_t count);
    int close();
    inline int handle() { return fd; }
    inline bool is_blocking() {
      return buffer == nullptr || !buffer->can_overflow();
    }

  protected:
    explicit RingSocket(int fd);
    explicit RingSocket(int fd, std::shared_ptr<RingSocketBuffer> buffer);
    explicit RingSocket(bool blocking);

  private:
    int fd;
    std::shared_ptr<RingSocketBuffer> buffer;
    Packet unread{};
  };
}
#endif
