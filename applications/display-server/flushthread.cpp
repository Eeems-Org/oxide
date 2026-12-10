#include "flushthread.h"

#include "connection.h"

#include <cstring>
#include <liboxide/debug.h>
#include <memory>
#include <sys/poll.h>

FlushThread::FlushThread(
  SegmentedRingBuffer& staging,
  std::atomic<bool>& flushBusy,
  std::shared_ptr<BlightProtocol::DuplexRingSocket> socket,
  QPointer<Connection> connection
)
  : m_staging{staging}
  , m_flushBusy{flushBusy}
  , m_socket{socket}
  , m_connection{connection} {}

void
FlushThread::stop() {
  m_stop = true;
  m_staging.interrupt();
  if (!wait(500)) {
    O_WARNING("FlushThread did not exit in time, terminating");
    terminate();
    wait();
  }
}

void
FlushThread::run() {
  auto socket = m_socket != nullptr ? m_socket->get(1) : nullptr;
  if (socket == nullptr) {
    return;
  }

  while (!m_stop) {
    if (m_connection.isNull()) {
      break;
    }

    m_flushBusy.store(true, std::memory_order_release);
    struct BusyReset {
      std::atomic<bool>& busy;
      ~BusyReset() { busy.store(false, std::memory_order_release); }
    } busyReset{m_flushBusy};

    Blight::header_t header{};
    if (m_staging.read(&header, sizeof(header)) == 0) {
      break;
    }

    std::unique_ptr<unsigned char[]> payload;
    if (header.size > 0) {
      try {
        payload = std::make_unique<unsigned char[]>(header.size);
      } catch (const std::bad_alloc&) {
        O_WARNING(
          "Not enough memory to drain " << header.size << " staged bytes"
        );
        break;
      }
      if (m_staging.read(payload.get(), header.size) == 0) {
        break;
      }
    }

    if (m_stop) {
      break;
    }

    const int revents = socket->poll(POLLOUT, 500);
    if (revents & POLLHUP) {
      O_WARNING("Socket closed while draining staging buffer");
      break;
    }
    if (!(revents & POLLOUT)) {
      continue;
    }

    if (
      socket->write(
        reinterpret_cast<Blight::data_t>(&header), sizeof(header)
      ) != sizeof(header)
    ) {
      O_WARNING("Failed to drain staged header:" << strerror(errno));
      break;
    }
    if (header.size > 0) {
      if (
        socket->write(
          reinterpret_cast<Blight::data_t>(payload.get()), header.size
        ) != header.size
      ) {
        O_WARNING(
          "Failed to drain staged payload of " << header.size
                                               << " bytes: " << strerror(errno)
        );
        break;
      }
    }
  }
}