#include "flushthread.h"

#include "connection.h"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <liboxide/debug.h>
#include <sys/poll.h>
#include <vector>

FlushThread::FlushThread(
  SegmentedRingBuffer& clientBuffer,
  std::shared_ptr<BlightProtocol::DuplexRingSocket> socket,
  QPointer<Connection> connection
)
  : m_clientBuffer{clientBuffer}
  , m_socket{socket}
  , m_connection{connection} {}

void
FlushThread::stop() {
  m_stop = true;
  m_clientBuffer.interrupt();
  auto socket = m_socket != nullptr ? m_socket->get(1) : nullptr;
  if (socket != nullptr) {
    socket->interrupt();
  }
  if (!wait(500)) {
    O_WARNING("FlushThread did not exit in time, terminating");
    terminate();
    wait();
  }
}

void
FlushThread::queueConnectionClose() {
  if (!m_connection.isNull()) {
    if (!QMetaObject::invokeMethod(
          m_connection.data(), "close", Qt::QueuedConnection
        )) {
      O_WARNING("Failed to queue the connection close");
    }
  }
}

void
FlushThread::run() {
  auto socket = m_socket != nullptr ? m_socket->get(1) : nullptr;
  if (socket == nullptr) {
    return;
  }

  std::vector<unsigned char> frame;

  while (!m_stop) {
    if (m_connection.isNull()) {
      break;
    }

    const size_t occupied = m_clientBuffer.size();
    if (occupied == 0) {
      break;
    }

    const size_t want =
      std::min(occupied, BlightProtocol::PacketSmall::MAX_DATA);
    frame.resize(want);
    uint32_t tail = 0;
    const size_t count = m_clientBuffer.peek(frame.data(), want, tail);
    if (count == 0) {
      break;
    }

    const int revents = socket->poll(POLLOUT, 0);
    if (revents & POLLHUP) {
      O_WARNING("Socket closed while draining the client buffer");
      queueConnectionClose();
      break;
    }
    if (!(revents & POLLOUT)) {
      continue;
    }

    if (socket->write(frame.data(), count) != static_cast<ssize_t>(count)) {
      O_WARNING(
        "Failed to drain " << count << " bytes from the client buffer: "
                           << strerror(errno)
      );
      queueConnectionClose();
      break;
    }
    m_clientBuffer.consume(tail, count);
  }
}
