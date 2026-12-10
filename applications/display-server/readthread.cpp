#include "readthread.h"

#include "connection.h"

#include <cstring>
#include <errno.h>
#include <liboxide/debug.h>
#include <sys/poll.h>

static bool
full_read(
  std::shared_ptr<BlightProtocol::RingSocket>& socket,
  Blight::data_t buffer,
  size_t size
) {
  size_t total = 0;
  while (total < size) {
    int res = socket->read(buffer + total, size - total);
    if (res == 0) {
      // Socket closed
      errno = EPIPE;
      return false;
    }
    if (res > 0) {
      total += res;
      continue;
    }
    if (total == 0 && errno != EAGAIN && errno != EINTR) {
      return false;
    }
    if (socket->poll(POLLIN, 0) & POLLIN) {
      continue;
    }
    return false;
  }
  return true;
}

ReadThread::ReadThread(
  std::shared_ptr<BlightProtocol::RingSocket> socket,
  QPointer<Connection> connection
)
  : m_socket{socket}
  , m_connection{connection} {}

void
ReadThread::stop() {
  m_stop = true;
  m_socket->interrupt();
}

void
ReadThread::run() {
  while (!m_stop) {
    if (!(m_socket->poll(POLLIN, 0) & POLLIN)) {
      // Interrupt
      break;
    }
    if (m_stop) {
      break;
    }
    auto message = Blight::message_t::new_ptr();
    if (message == nullptr) {
      break;
    }
    if (!full_read(
          m_socket,
          reinterpret_cast<Blight::data_t>(&message->header),
          sizeof(message->header)
        )) {
      O_DEBUG(strerror(errno));
      break;
    }
    if (!blight_is_valid_header(message->header)) {
      O_WARNING(
        "Recieved invalid message from socket ackid="
        << message->header.ackid << ", type=" << message->header.type
        << ", size=" << message->header.size
      );
      break;
    }
    if (message->header.size) {
      Blight::data_t data;
      try {
        data = new unsigned char[message->header.size];
      } catch (std::bad_alloc&) {
        O_WARNING(
          "Not enough memory to recieve " << message->header.size << " bytes"
        );
        break;
      }
      if (!(m_socket->poll(POLLIN, 0) & POLLIN)) {
        // Interrupt
        break;
      }
      if (!full_read(m_socket, data, message->header.size)) {
        O_DEBUG(strerror(errno));
        break;
      }
      message->data = Blight::shared_data_t(data);
    }
    if (
      message == nullptr || message->header.type == Blight::MessageType::Invalid
    ) {
      break;
    }
    if (m_connection.isNull()) {
      break;
    }
    m_connection->message(message);
  }
}