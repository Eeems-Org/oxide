#include "ringsocket.h"

#include <cstring>

namespace BlightProtocol {

  RingSocket::RingSocket(bool blocking)
    : buffer(false)
    , blocking{blocking} {}

  RingSocket::~RingSocket() = default;

  ssize_t RingSocket::write(const void* data, size_t count) {
    if (count == 0) {
      return 0;
    }
    size_t total_written = 0;
    const uint8_t* src = static_cast<const uint8_t*>(data);
    while (total_written < count) {
      size_t chunk = count - total_written;
      if (chunk > 255) {
        chunk = 255;
      }
      Packet packet;
      packet.size = static_cast<uint8_t>(chunk);
      std::memcpy(packet.data, src + total_written, chunk);
      // full check must be as close as possible to insert to reduce accidental
      // blocking on concurrent writes
      if (!blocking && buffer.full()) {
        return (total_written > 0 ? static_cast<ssize_t>(total_written) : -1);
      }
      buffer.insert(packet);
      total_written += chunk;
    }
    return static_cast<ssize_t>(total_written);
  }

  ssize_t RingSocket::read(void* buf, size_t count) {
    if (count == 0) {
      return 0;
    }
    size_t total_read = 0;
    uint8_t* dest = static_cast<uint8_t*>(buf);
    while (total_read < count) {
      auto maybe_packet = blocking ? buffer.wait_for_values() : buffer.take();
      if (!maybe_packet.has_value()) {
        return (total_read > 0 ? static_cast<ssize_t>(total_read) : -1);
      }
      Packet& packet = maybe_packet.value();
      if (packet.size == 0) {
        return 0;
      }
      size_t size = static_cast<size_t>(packet.size);
      if (size > count - total_read) {
        size = count - total_read;
      }
      std::memcpy(dest + total_read, packet.data, size);
      total_read += size;
    }
    return static_cast<ssize_t>(total_read);
  }

}
