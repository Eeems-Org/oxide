#pragma once

#include "libblight_protocol_global.h"
#include "ringbuffer.h"

#ifdef __cplusplus
namespace BlightProtocol {
  struct Packet {
    uint8_t size;
    uint8_t data[255];
  };
  class RingSocket {
  public:
    explicit RingSocket(bool blocking = true);
    ~RingSocket();
    RingSocket(const RingSocket&) = delete;
    RingSocket& operator=(const RingSocket&) = delete;
    ssize_t write(const void* data, size_t count);
    ssize_t read(void* buf, size_t count);

  private:
    RingBuffer<Packet, 256> buffer;
    bool blocking;
    Packet unread{};
  };
}
#endif
