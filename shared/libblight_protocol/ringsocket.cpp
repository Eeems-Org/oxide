#include "ringsocket.h"

#include <cerrno>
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
      errno = 0;
      return 0;
    }
    size_t total_read = 0;
    uint8_t* dest = static_cast<uint8_t*>(buf);

    if (unread.size > 0) {
      size_t unread_available = static_cast<size_t>(unread.size);
      size_t to_copy = unread_available;
      if (to_copy > count - total_read) {
        to_copy = count - total_read;
      }
      if (to_copy > 0) {
        std::memcpy(dest + total_read, unread.data, to_copy);
        total_read += to_copy;
      }
      if (to_copy < unread_available) {
        std::memmove(unread.data, unread.data + to_copy, unread.size - to_copy);
      }
      unread.size -= to_copy;
    }

    while (total_read < count) {
      auto maybe = blocking ? buffer.wait_for_values() : buffer.take();
      if (!maybe.has_value()) {
        if (total_read == 0) {
          if (blocking) {
            errno = EAGAIN;
          }
          return -1;
        }
        return static_cast<ssize_t>(total_read);
      }
      Packet& packet = maybe.value();
      if (packet.size == 0) {
        break;
      }
      size_t size = static_cast<size_t>(packet.size);
      if (size <= count - total_read) {
        std::memcpy(dest + total_read, packet.data, size);
        total_read += size;
        continue;
      }
      size_t to_copy = count - total_read;
      std::memcpy(dest + total_read, packet.data, to_copy);
      total_read += to_copy;
      if (packet.size <= to_copy) {
        unread.size = 0;
        break;
      }
      unread.size = packet.size - to_copy;
      std::memcpy(unread.data, packet.data + to_copy, unread.size);
      break;
    }
    return static_cast<ssize_t>(total_read);
  }

}
