#include "ringsocket.h"
#include "ringbuffer.h"

#include <cerrno>
#include <cstring>
#include <memory>
#include <unistd.h>

namespace BlightProtocol {

  inline std::pair<int, std::shared_ptr<void>> RingSocket::createBuffer() {
    switch (size) {
      case Small: {
        auto [fd, buffer] = RingBuffer<Packet<256>, 256>::createSharedMemory();
        return {fd, std::shared_ptr<RingBuffer<Packet<256>, 256>>(buffer)};
      }
      case Medium: {
        auto [fd, buffer] = RingBuffer<Packet<1024>, 64>::createSharedMemory();
        return {fd, std::shared_ptr<RingBuffer<Packet<1024>, 64>>(buffer)};
      }
      case Large: {
        auto [fd, buffer] = RingBuffer<Packet<4096>, 16>::createSharedMemory();
        return {fd, std::shared_ptr<RingBuffer<Packet<4096>, 16>>(buffer)};
      }
      default:
        errno = EINVAL;
        return {-1, nullptr};
    }
  }

  inline std::shared_ptr<void> RingSocket::fromMemory(int fd, PacketSize size) {
    switch (size) {
      case Small:
        return std::shared_ptr<RingBuffer<Packet<256>, 256>>(
          RingBuffer<Packet<256>, 256>::fromSharedMemory(fd)
        );
      case Medium:
        return std::shared_ptr<RingBuffer<Packet<1024>, 64>>(
          RingBuffer<Packet<1024>, 64>::fromSharedMemory(fd)
        );
      case Large:
        return std::shared_ptr<RingBuffer<Packet<4096>, 16>>(
          RingBuffer<Packet<4096>, 16>::fromSharedMemory(fd)
        );
      default:
        errno = EINVAL;
        return nullptr;
    }
  }

  RingSocket::RingSocket(int fd, bool blocking, PacketSize size)
    : RingSocket(
        fd,
        std::shared_ptr<void>(fromMemory(fd, size)),
        blocking,
        size
      ) {}

  RingSocket::RingSocket(
    int fd,
    std::shared_ptr<void> buffer,
    bool blocking,
    PacketSize size
  )
    : blocking{blocking}
    , writable{false}
    , fd{fd}
    , buffer{std::move(buffer)}
    , size{size} {}

  RingSocket::RingSocket(bool blocking, PacketSize size)
    : blocking{blocking}
    , writable{true}
    , fd{-1}
    , buffer{nullptr}
    , size{size} {
    auto [fd, buffer] = createBuffer();
    this->fd = fd;
    this->buffer = buffer;
  }

  std::shared_ptr<RingSocket>
  RingSocket::create(bool blocking, PacketSize size) {
    auto socket = new RingSocket(blocking, size);
    if (socket->handle() == -1) {
      auto _errno = errno;
      delete socket;
      errno = _errno;
      return nullptr;
    }
    return std::shared_ptr<RingSocket>(socket);
  }

  std::shared_ptr<RingSocket>
  RingSocket::open(int fd, bool blocking, PacketSize size) {
    auto buffer = fromMemory(fd, size);
    return buffer != nullptr ? std::shared_ptr<RingSocket>(
                                 new RingSocket(fd, buffer, blocking, size)
                               )
                             : nullptr;
  }

  std::pair<std::shared_ptr<RingSocket>, std::shared_ptr<RingSocket>>
  RingSocket::create_pair(bool blocking, PacketSize size) {
    auto socket0 = create(blocking, size);
    if (socket0 == nullptr) {
      return {nullptr, nullptr};
    }
    auto fd = dup(socket0->handle());
    if (fd < 0) {
      auto _errno = errno;
      socket0.reset();
      errno = _errno;
      return {nullptr, nullptr};
    }
    auto socket1 = open(fd, blocking, size);
    if (socket1 == nullptr) {
      auto _errno = errno;
      socket0.reset();
      ::close(fd);
      errno = _errno;
      return {nullptr, nullptr};
    }
    return {socket0, socket1};
  }

  RingSocket::~RingSocket() {
    close();
  }

#define writeBuffer(P, Q)                                                      \
  {                                                                            \
    Packet<P> packet;                                                          \
    packet.set_size(static_cast<uint16_t>(chunk));                             \
    std::memcpy(packet.data(), src + total_written, chunk);                    \
    auto buffer =                                                              \
      reinterpret_cast<RingBuffer<Packet<P>, Q>*>(this->buffer.get());         \
    if (buffer == nullptr) {                                                   \
      errno = EPIPE;                                                           \
      return total_written;                                                    \
    }                                                                          \
    if (!blocking && buffer->full()) {                                         \
      if (total_written > 0) {                                                 \
        errno = 0;                                                             \
        return static_cast<ssize_t>(total_written);                            \
      }                                                                        \
      errno = EWOULDBLOCK;                                                     \
      return -1;                                                               \
    }                                                                          \
    buffer->insert(packet);                                                    \
  }

  ssize_t RingSocket::write(const void* data, size_t count) {
    if (buffer == nullptr) {
      errno = EPIPE;
      return -1;
    }
    if (!writable) {
      errno = EBADF;
      return -1;
    }
    if (count == 0) {
      return 0;
    }
    size_t total_written = 0;
    auto chunk_size = this->chunk_size();
    const uint8_t* src = static_cast<const uint8_t*>(data);
    while (total_written < count) {
      size_t chunk = count - total_written;
      if (chunk > chunk_size) {
        chunk = chunk_size;
      }
      switch (size) {
        case Small:
          writeBuffer(256, 256);
          break;
        case Medium:
          writeBuffer(1024, 64);
          break;
        case Large:
          writeBuffer(4096, 16);
          break;
        default:
          errno = EINVAL;
          return -1;
      }
      total_written += chunk;
    }
    errno = 0;
    return static_cast<ssize_t>(total_written);
  }

#undef writeBuffer

#define readBuffer(P, Q)                                                       \
  {                                                                            \
    auto buffer =                                                              \
      reinterpret_cast<RingBuffer<Packet<P>, Q>*>(this->buffer.get());         \
    if (buffer->empty() && total_read > 0) {                                   \
      errno = 0;                                                               \
      return static_cast<ssize_t>(total_read);                                 \
    }                                                                          \
    auto maybe = blocking ? buffer->wait_for_values() : buffer->take();        \
    if (!maybe.has_value()) {                                                  \
      if (total_read == 0) {                                                   \
        if (errno != EINTR && !blocking) {                                     \
          errno = EWOULDBLOCK;                                                 \
        }                                                                      \
        return -1;                                                             \
      }                                                                        \
      errno = 0;                                                               \
      return static_cast<ssize_t>(total_read);                                 \
    }                                                                          \
    const auto& packet = *maybe;                                               \
    if (packet.size() == 0) {                                                  \
      close();                                                                 \
      errno = 0;                                                               \
      return static_cast<ssize_t>(total_read);                                 \
    }                                                                          \
    if (packet.size() <= count - total_read) {                                 \
      std::memcpy(dest + total_read, packet.data(), packet.size());            \
      total_read += packet.size();                                             \
      continue;                                                                \
    }                                                                          \
    size_t to_copy = count - total_read;                                       \
    std::memcpy(dest + total_read, packet.data(), to_copy);                    \
    total_read += to_copy;                                                     \
    if (packet.size() <= to_copy) {                                            \
      errno = 0;                                                               \
      return static_cast<ssize_t>(total_read);                                 \
    }                                                                          \
    unread.set_size(packet.size() - to_copy);                                  \
    std::memcpy(unread.data(), packet.data() + to_copy, unread.size());        \
    errno = 0;                                                                 \
    return static_cast<ssize_t>(total_read);                                   \
  }

  ssize_t RingSocket::read(void* buf, size_t count) {
    if (buffer == nullptr) {
      errno = EPIPE;
      return -1;
    }
    if (writable) {
      errno = EBADF;
      return -1;
    }
    if (count == 0) {
      errno = 0;
      return 0;
    }
    size_t total_read = 0;
    uint8_t* dest = static_cast<uint8_t*>(buf);
    if (unread.size() > 0) {
      size_t unread_available = static_cast<size_t>(unread.size());
      size_t to_copy = unread_available;
      if (to_copy > count - total_read) {
        to_copy = count - total_read;
      }
      if (to_copy > 0) {
        std::memcpy(dest + total_read, unread.data(), to_copy);
        total_read += to_copy;
      }
      if (to_copy < unread_available) {
        std::memmove(
          unread.data(), unread.data() + to_copy, unread.size() - to_copy
        );
      }
      unread.set_size(unread.size() - to_copy);
    }
    while (total_read < count) {
      switch (this->size) {
        case Small:
          readBuffer(256, 256);
          break;
        case Medium:
          readBuffer(1024, 64);
          break;
        case Large:
          readBuffer(4096, 16);
          break;
        default:
          errno = EINVAL;
          return -1;
      }
    }
    errno = 0;
    return static_cast<ssize_t>(total_read);
  }
#undef readBuffer

  int RingSocket::close() {
    std::shared_ptr<void> buffer = std::move(this->buffer);
    if (buffer == nullptr) {
      errno = EBADF;
      return -1;
    }
    this->buffer = nullptr;
    if (writable) {
      switch (size) {
        case Small: {
          Packet<256> packet{};
          reinterpret_cast<RingBuffer<Packet<256>, 256>*>(buffer.get())
            ->insert(packet);
          break;
        }
        case Medium: {
          Packet<1024> packet{};
          reinterpret_cast<RingBuffer<Packet<1024>, 64>*>(buffer.get())
            ->insert(packet);
          break;
        }
        case Large: {
          Packet<4096> packet{};
          reinterpret_cast<RingBuffer<Packet<4096>, 16>*>(buffer.get())
            ->insert(packet);
          break;
        }
        default:
          errno = EBADF;
          return -1;
      }
    }
    if (fd >= 0) {
      ::close(fd);
      fd = -1;
    }
    return 0;
  }

  bool RingSocket::is_blocking() {
    return blocking;
  }

  void RingSocket::set_blocking(bool blocking) {
    this->blocking = blocking;
  }

  int RingSocket::handle() {
    return fd;
  }
  bool RingSocket::is_writable() {
    return writable;
  }
  void RingSocket::set_writable(bool writable) {
    this->writable = writable;
  }

  bool RingSocket::is_full() {
    if (buffer == nullptr) {
      return true;
    }
    switch (size) {
      case Small:
        return reinterpret_cast<RingBuffer<Packet<256>, 256>*>(buffer.get())
          ->full();
      case Medium:
        return reinterpret_cast<RingBuffer<Packet<1024>, 64>*>(buffer.get())
          ->full();
      case Large:
        return reinterpret_cast<RingBuffer<Packet<4096>, 16>*>(buffer.get())
          ->full();
      default:
        return true;
    }
  }

  template class LIBBLIGHT_PROTOCOL_EXPORT RingBuffer<Packet<256>, 256>;
  template class LIBBLIGHT_PROTOCOL_EXPORT RingBuffer<Packet<1024>, 64>;
  template class LIBBLIGHT_PROTOCOL_EXPORT RingBuffer<Packet<4096>, 16>;

}
