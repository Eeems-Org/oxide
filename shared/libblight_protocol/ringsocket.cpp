#include "ringsocket.h"
#include "ringbuffer.h"

#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <sys/poll.h>
#include <unistd.h>

namespace BlightProtocol {
  using RingBufferSmall = RingBuffer<PacketSmall, 256>;
  using RingBufferMedium = RingBuffer<PacketMedium, 64>;
  using RingBufferLarge = RingBuffer<PacketLarge, 16>;
  using DuplexRingBufferSmall = DuplexRingBuffer<PacketSmall, 256>;
  using DuplexRingBufferMedium = DuplexRingBuffer<PacketMedium, 64>;
  using DuplexRingBufferLarge = DuplexRingBuffer<PacketLarge, 16>;

  std::pair<int, std::shared_ptr<void>> RingSocket::createBuffer(
    PacketSize size
  ) {
    switch (size) {
      case Small: {
        auto [fd, buffer] = RingBufferSmall::createSharedMemory();
        return {fd, std::shared_ptr<RingBufferSmall>(buffer)};
      }
      case Medium: {
        auto [fd, buffer] = RingBufferMedium::createSharedMemory();
        return {fd, std::shared_ptr<RingBufferMedium>(buffer)};
      }
      case Large: {
        auto [fd, buffer] = RingBufferLarge::createSharedMemory();
        return {fd, std::shared_ptr<RingBufferLarge>(buffer)};
      }
      default:
        errno = EINVAL;
        return {-1, nullptr};
    }
  }

  std::shared_ptr<void>
  RingSocket::fromMemory(int fd, PacketSize size, off_t offset) {
    switch (size) {
      case Small:
        return std::shared_ptr<RingBufferSmall>(
          RingBufferSmall::fromSharedMemory(fd, offset)
        );
      case Medium:
        return std::shared_ptr<RingBufferMedium>(
          RingBufferMedium::fromSharedMemory(fd, offset)
        );
      case Large:
        return std::shared_ptr<RingBufferLarge>(
          RingBufferLarge::fromSharedMemory(fd, offset)
        );
      default:
        errno = EINVAL;
        return nullptr;
    }
  }

  RingSocket::RingSocket(
    int fd,
    std::shared_ptr<void> buffer,
    PacketSize size,
    off_t offset
  )
    : RingSocket(fd, fromMemory(fd, size, offset), size) {}

  RingSocket::RingSocket(int fd, std::shared_ptr<void> buffer, PacketSize size)
    : writable{false}
    , fd{fd}
    , buffer{std::move(buffer)}
    , size{size} {}

  std::shared_ptr<RingSocket>
  RingSocket::create(bool blocking, PacketSize size) {
    auto [fd, buffer] = createBuffer(size);
    auto socket = new RingSocket(fd, buffer, size);
    socket->set_writable(true);
    if (socket->handle() == -1) {
      auto _errno = errno;
      delete socket;
      errno = _errno;
      return nullptr;
    }
    if (blocking) {
      socket->base()->setFlags(RingSocketFlags::Blocking);
    }
    return std::shared_ptr<RingSocket>(socket);
  }

  std::shared_ptr<RingSocket>
  RingSocket::open(int fd, PacketSize size, off_t offset) {
    auto _fd = dup(fd);
    if (_fd < 0) {
      return nullptr;
    }
    auto buffer = fromMemory(_fd, size, offset);
    if (buffer == nullptr) {
      ::close(_fd);
      return nullptr;
    }
    return std::shared_ptr<RingSocket>(new RingSocket(_fd, buffer, size));
  }

  std::shared_ptr<RingSocket>
  RingSocket::open(int fd, std::shared_ptr<void> buffer, PacketSize size) {
    auto _fd = dup(fd);
    if (_fd < 0) {
      return nullptr;
    }
    return std::shared_ptr<RingSocket>(new RingSocket(_fd, buffer, size));
  }

  std::pair<std::shared_ptr<RingSocket>, std::shared_ptr<RingSocket>>
  RingSocket::create_pair(bool blocking, PacketSize size) {
    auto socket0 = create(blocking, size);
    if (socket0 == nullptr) {
      return {nullptr, nullptr};
    }
    auto socket1 = open(socket0->handle(), size);
    if (socket1 == nullptr) {
      auto _errno = errno;
      socket0.reset();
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
    auto _buffer = reinterpret_cast<RingBuffer<Packet<P>, Q>*>(buffer.get());  \
    if (_buffer == nullptr) {                                                  \
      errno = EPIPE;                                                           \
      return total_written;                                                    \
    }                                                                          \
    if (!blocking && _buffer->full()) {                                        \
      if (total_written > 0) {                                                 \
        errno = 0;                                                             \
        return static_cast<ssize_t>(total_written);                            \
      }                                                                        \
      errno = EWOULDBLOCK;                                                     \
      return -1;                                                               \
    }                                                                          \
    _buffer->insert(packet);                                                   \
  }

  ssize_t RingSocket::write(const void* data, size_t count) {
    std::shared_ptr<void> buffer = this->buffer;
    if (buffer == nullptr || is_closed()) {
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
    bool blocking = is_blocking();
    while (total_written < count && !is_closed()) {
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
    auto _buffer = reinterpret_cast<RingBuffer<Packet<P>, Q>*>(buffer.get());  \
    if (_buffer->empty() && total_read > 0) {                                  \
      errno = 0;                                                               \
      return static_cast<ssize_t>(total_read);                                 \
    }                                                                          \
    auto maybe = blocking ? _buffer->wait_for_values() : _buffer->take();      \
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
    std::shared_ptr<void> buffer = this->buffer;
    if (buffer == nullptr || unread.size() == 0 && is_closed()) {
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
    bool blocking = is_blocking();
    while (total_read < count && !is_closed()) {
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

  int RingSocket::poll(int events) {
    if (handle() < 0 || is_closed()) {
      return POLLHUP;
    }
    int revents = 0;
    if (events & POLLIN && unread.size() > 0) {
      revents |= POLLIN;
    }
    switch (size) {
      case Small: {
        auto buffer = reinterpret_cast<RingBufferSmall*>(this->buffer.get());
        if (events & POLLIN && !buffer->empty()) {
          revents |= POLLIN;
        }
        if (events & POLLOUT && !buffer->full()) {
          revents |= POLLOUT;
        }
        break;
      }
      case Medium: {
        auto buffer = reinterpret_cast<RingBufferMedium*>(this->buffer.get());
        if (events & POLLIN && !buffer->empty()) {
          revents |= POLLIN;
        }
        if (events & POLLOUT && !buffer->full()) {
          revents |= POLLOUT;
        }
        break;
      }
      case Large: {
        auto buffer = reinterpret_cast<RingBufferLarge*>(this->buffer.get());
        if (events & POLLIN && !buffer->empty()) {
          revents |= POLLIN;
        }
        if (events & POLLOUT && !buffer->full()) {
          revents |= POLLOUT;
        }
        break;
      }
      default:
        revents |= POLLERR;
        errno = EBADF;
        return -1;
    }
    return revents;
  }

  int RingSocket::poll(int events, int timeout) {
    if (handle() < 0 || is_closed()) {
      return POLLHUP;
    }
    int revents = poll(events);
    if (revents != 0) {
      return revents;
    }
    switch (events) {
      case POLLIN:
        switch (size) {
          case Small: {
            reinterpret_cast<RingBufferSmall*>(buffer.get())
              ->wait_for_insert(timeout);
            break;
          }
          case Medium: {
            reinterpret_cast<RingBufferMedium*>(buffer.get())
              ->wait_for_insert(timeout);
            break;
          }
          case Large: {
            reinterpret_cast<RingBufferLarge*>(buffer.get())
              ->wait_for_insert(timeout);
            break;
          }
        }
        return poll(events);
      case POLLOUT:
        switch (size) {
          case Small: {
            reinterpret_cast<RingBufferSmall*>(buffer.get())
              ->wait_for_space(timeout);
            break;
          }
          case Medium: {
            reinterpret_cast<RingBufferMedium*>(buffer.get())
              ->wait_for_space(timeout);
            break;
          }
          case Large: {
            reinterpret_cast<RingBufferLarge*>(buffer.get())
              ->wait_for_space(timeout);
            break;
          }
        }
        return poll(events);
      default: {
        int revents = 0;
        if (timeout == 0) {
          while (true) {
            int revents = poll(events);
            if (revents != 0) {
              break;
            }
            struct timespec args{
              .tv_sec = 0,
              .tv_nsec = 10,
            },
              res;
            nanosleep(&args, &res);
          }
          return revents;
        }
        int remaining = timeout;
        auto start = std::chrono::steady_clock::now();
        while (remaining > 0) {
          revents = poll(events);
          if (revents != 0) {
            break;
          }
          remaining =
            timeout - std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - start
                      )
                        .count();
          if (remaining <= 0) {
            return revents;
          }
          struct timespec args{
            .tv_sec = 0,
            .tv_nsec = 10,
          },
            res;
          nanosleep(&args, &res);
        }
        return revents;
      }
    }
  }

  int RingSocket::close() {
    auto base = this->base();
    std::shared_ptr<void> buffer = std::move(this->buffer);
    if (buffer == nullptr) {
      errno = EBADF;
      return -1;
    }
    if (base != nullptr) {
      base->setFlags(RingSocketFlags::Closed);
      interrupt();
    }
    this->buffer = nullptr;
    if (writable) {
      switch (size) {
        case Small: {
          PacketSmall packet{};
          reinterpret_cast<RingBufferSmall*>(buffer.get())->insert(packet);
          break;
        }
        case Medium: {
          PacketMedium packet{};
          reinterpret_cast<RingBufferMedium*>(buffer.get())->insert(packet);
          break;
        }
        case Large: {
          PacketLarge packet{};
          reinterpret_cast<RingBufferLarge*>(buffer.get())->insert(packet);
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

  bool RingSocket::is_blocking() const {
    auto base = this->base();
    return base != nullptr && base->testFlags(RingSocketFlags::Blocking);
  }

  bool RingSocket::is_closed() const {
    auto base = this->base();
    return base == nullptr || base->testFlags(RingSocketFlags::Closed);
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

  RingBufferBase* RingSocket::base() {
    return static_cast<RingBufferBase*>(buffer.get());
  }
  RingBufferBase* RingSocket::base() const {
    return static_cast<RingBufferBase*>(buffer.get());
  }

  void RingSocket::interrupt() {
    auto base = this->base();
    if (base != nullptr) {
      base->interrupt();
    }
  }

  bool RingSocket::is_full() {
    if (buffer == nullptr) {
      return true;
    }
    switch (size) {
      case Small:
        return reinterpret_cast<RingBufferSmall*>(buffer.get())->full();
      case Medium:
        return reinterpret_cast<RingBufferMedium*>(buffer.get())->full();
      case Large:
        return reinterpret_cast<RingBufferLarge*>(buffer.get())->full();
      default:
        return true;
    }
  }

  size_t RingSocket::chunk_size() {
    switch (size) {
      case Small:
        return PacketSmall::MAX_DATA;
      case Medium:
        return PacketMedium::MAX_DATA;
      case Large:
        return PacketLarge::MAX_DATA;
      default:
        return -1;
    }
  }

  std::shared_ptr<DuplexRingSocket>
  DuplexRingSocket::open(int fd, PacketSize size) {
    auto _fd = dup(fd);
    if (_fd < 0) {
      return nullptr;
    }
    try {
      return std::shared_ptr<DuplexRingSocket>(new DuplexRingSocket(_fd, size));
    } catch (...) {
      ::close(_fd);
      return nullptr;
    }
  }

  std::shared_ptr<DuplexRingSocket>
  DuplexRingSocket::create(bool blocking, PacketSize size) {
    auto [fd, buffer] = ([size]() -> std::pair<int, std::shared_ptr<void>> {
      int fd = -1;
      void* buffer = nullptr;
      size_t buffer_size = 0;
      switch (size) {
        case Small: {
          std::tie(fd, buffer) = DuplexRingBufferSmall::createSharedMemory();
          buffer_size = sizeof(DuplexRingBufferSmall);
          break;
        }
        case Medium: {
          std::tie(fd, buffer) = DuplexRingBufferMedium::createSharedMemory();
          buffer_size = sizeof(DuplexRingBufferMedium);
          break;
        }
        case Large: {
          std::tie(fd, buffer) = DuplexRingBufferLarge::createSharedMemory();
          buffer_size = sizeof(DuplexRingBufferLarge);
          break;
        }
        default:
          errno = EINVAL;
          return {-1, std::shared_ptr<void>{nullptr}};
      }
      return {fd, std::shared_ptr<void>(buffer, [buffer_size](void* ptr) {
                if (ptr != nullptr) {
                  RingBufferBase::unmapSharedMemoryInstance(ptr, buffer_size);
                }
              })};
    })();
    if (fd < 0) {
      return nullptr;
    }
    try {
      auto socket = new DuplexRingSocket(fd, buffer, size);
      if (blocking) {
        socket->socket0->base()->setFlags(RingSocketFlags::Blocking);
        socket->socket1->base()->setFlags(RingSocketFlags::Blocking);
      }
      return std::shared_ptr<DuplexRingSocket>(socket);
    } catch (...) {
      ::close(fd);
      return nullptr;
    }
  }

  std::shared_ptr<void> DuplexRingSocket::getBuffer(int index) const {
    switch (size) {
      case Small:
        return std::shared_ptr<void>(
          buffer,
          &reinterpret_cast<DuplexRingBufferSmall*>(buffer.get())->get(index)
        );
      case Medium:
        return std::shared_ptr<void>(
          buffer,
          &reinterpret_cast<DuplexRingBufferMedium*>(buffer.get())->get(index)
        );
      case Large:
        return std::shared_ptr<void>(
          buffer,
          &reinterpret_cast<DuplexRingBufferLarge*>(buffer.get())->get(index)
        );
      default:
        throw std::out_of_range("Invalid PacketSize");
    }
  }

  DuplexRingSocket::DuplexRingSocket(int fd, PacketSize size)
    : DuplexRingSocket(
        fd,
        ([size, fd]() {
          void* buffer = nullptr;
          size_t buffer_size = 0;
          switch (size) {
            case Small:
              buffer = DuplexRingBufferSmall::fromSharedMemory(fd);
              buffer_size = sizeof(DuplexRingBufferSmall);
              break;
            case Medium:
              buffer = DuplexRingBufferMedium::fromSharedMemory(fd);
              buffer_size = sizeof(DuplexRingBufferMedium);
              break;
            case Large:
              buffer = DuplexRingBufferLarge::fromSharedMemory(fd);
              buffer_size = sizeof(DuplexRingBufferLarge);
              break;
            default:
              throw std::out_of_range("Invalid PacketSize");
          }
          if (buffer == nullptr) {
            return std::shared_ptr<void>{nullptr};
          }
          return std::shared_ptr<void>(buffer, [buffer_size](void* ptr) {
            if (ptr != nullptr) {
              RingBufferBase::unmapSharedMemoryInstance(ptr, buffer_size);
            }
          });
        })(),
        size
      ) {}

  DuplexRingSocket::DuplexRingSocket(
    int fd,
    std::shared_ptr<void> buffer,
    PacketSize size
  )
    : fd{fd}
    , size{size}
    , buffer{buffer} {
    if (buffer == nullptr) {
      throw std::runtime_error(strerror(errno));
    }
    socket0 = RingSocket::open(fd, getBuffer(0), size);
    if (socket0 == nullptr) {
      throw std::runtime_error(strerror(errno));
    }
    socket1 = RingSocket::open(fd, getBuffer(1), size);
    if (socket1 == nullptr) {
      throw std::runtime_error(strerror(errno));
    }
  }

  DuplexRingSocket::DuplexRingSocket(
    std::pair<int, std::shared_ptr<void>> data,
    PacketSize size
  )
    : DuplexRingSocket(data.first, data.second, size) {}

  DuplexRingSocket::~DuplexRingSocket() {
    auto _errno = errno;
    close();
    errno = _errno;
  }

  int DuplexRingSocket::handle() {
    if (fd >= 0) {
      return fd;
    }
    if (socket0 != nullptr && socket0->handle() >= 0) {
      return socket0->handle();
    }
    if (socket1 != nullptr && socket1->handle() >= 0) {
      return socket1->handle();
    }
    return -1;
  }

  int DuplexRingSocket::close() {
    if (
      socket0 == nullptr && socket1 == nullptr && buffer == nullptr && fd < 0
    ) {
      errno = EBADF;
      return -1;
    }
    if (socket0 != nullptr) {
      int res = socket0->close();
      if (res != 0 && errno != EBADF) {
        return res;
      }
      socket0 = nullptr;
    }
    if (socket1 != nullptr) {
      int res = socket1->close();
      if (res != 0 && errno != EBADF) {
        return res;
      }
      socket1 = nullptr;
    }
    if (buffer != nullptr) {
      buffer = nullptr;
    }
    if (fd < 0) {
      return 0;
    }
    ::close(fd);
    fd = -1;
    return 0;
  }

  std::shared_ptr<RingSocket> DuplexRingSocket::get(int index) const {
    switch (index) {
      case 0:
        return socket0;
      case 1:
        return socket1;
      default:
        throw std::out_of_range("DuplexRingSocket index out of range");
    }
  }

  std::shared_ptr<RingSocket> DuplexRingSocket::operator[](size_t index) {
    return get(index);
  }

  const std::shared_ptr<RingSocket> DuplexRingSocket::operator[](
    size_t index
  ) const {
    return const_cast<DuplexRingSocket*>(this)->operator[](index);
  }

  template class LIBBLIGHT_PROTOCOL_EXPORT RingBuffer<PacketSmall, 256>;
  template class LIBBLIGHT_PROTOCOL_EXPORT RingBuffer<PacketMedium, 64>;
  template class LIBBLIGHT_PROTOCOL_EXPORT RingBuffer<PacketLarge, 16>;
}
