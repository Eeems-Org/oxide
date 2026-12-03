#include "ringsocket.h"
#include "ringbuffer.h"

#include <cerrno>
#include <cstring>
#include <memory>
#include <unistd.h>

namespace BlightProtocol {

  RingSocket::RingSocket(int fd)
    : RingSocket(
        fd,
        std::make_shared<RingSocketBuffer>(
          RingSocketBuffer::fromSharedMemory(fd)
        )
      ) {}

  RingSocket::RingSocket(int fd, std::shared_ptr<RingSocketBuffer> buffer)
    : fd{fd}
    , buffer{std::move(buffer)} {}

  RingSocket::RingSocket(bool blocking) {
    auto [fd, buffer] = RingSocketBuffer::createSharedMemory(!blocking);
    this->fd = fd;
    this->buffer = std::shared_ptr<RingSocketBuffer>(buffer);
  }

  std::shared_ptr<RingSocket> RingSocket::create(bool blocking) {
    return std::shared_ptr<RingSocket>(new RingSocket(blocking));
  }

  std::shared_ptr<RingSocket> RingSocket::open(int fd) {
    auto* buffer = RingSocketBuffer::fromSharedMemory(fd);
    return buffer != nullptr
             ? std::shared_ptr<RingSocket>(
                 new RingSocket(fd, std::shared_ptr<RingSocketBuffer>(buffer))
               )
             : nullptr;
  }

  std::pair<std::shared_ptr<RingSocket>, std::shared_ptr<RingSocket>>
  RingSocket::create_pair(bool blocking) {
    auto socket0 = create(blocking);
    if (socket0 == nullptr) {
      return {nullptr, nullptr};
    }
    auto socket1 = open(socket0->handle());
    if (socket1 == nullptr) {
      return {nullptr, nullptr};
    }
    return {socket0, socket1};
  }

  ssize_t RingSocket::write(const void* data, size_t count) {
    if (buffer == nullptr) {
      errno = EPIPE;
      return -1;
    }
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
      if (!is_blocking() && buffer->full()) {
        errno = EWOULDBLOCK;
        break;
      }
      buffer->insert(packet);
      total_written += chunk;
    }
    return total_written > 0 ? static_cast<ssize_t>(total_written) : -1;
  }

  ssize_t RingSocket::read(void* buf, size_t count) {
    if (buffer == nullptr) {
      errno = EBADF;
      return -1;
    }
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
      auto maybe = is_blocking() ? buffer->wait_for_values() : buffer->take();
      if (!maybe.has_value()) {
        if (total_read == 0) {
          if (is_blocking()) {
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

  int RingSocket::close() {
    std::shared_ptr<RingSocketBuffer> buffer = std::move(this->buffer);
    if (buffer == nullptr) {
      errno = EBADF;
      return -1;
    }
    this->buffer = nullptr;
    Packet packet{};
    buffer->insert(packet);
    return 0;
  }

  template class LIBBLIGHT_PROTOCOL_EXPORT
    RingBuffer<Packet, RING_SOCKET_QUEUE_SIZE>;

}
