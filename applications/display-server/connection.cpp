#include "connection.h"

#include <algorithm>
#include <assert.h>
#include <cstdio>
#include <cstring>
#include <libblight/socket.h>
#include <liboxide/debug.h>
#include <liboxide/signalhandler.h>
#include <liboxide/threading.h>
#include <memory>
#include <signal.h>
#include <sys/cdefs.h>
#include <sys/poll.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include <vector>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QPointer>

#include "dbusinterface.h"

#ifdef EPAPER
#include <fcntl.h>
#include <liboxide/devicesettings.h>
#include <mxcfb.h>

#include "guithread.h"
#endif
#include "surface.h"

#define C_DEBUG(msg) O_DEBUG("[" << id() << "]" << msg)
#define C_WARNING(msg) O_WARNING("[" << id() << "]" << msg)
#define C_INFO(msg) O_INFO("[" << id() << "]" << msg)

#ifndef SYS_pidfd_open
#define SYS_pidfd_open 434
#endif

int
pidfd_open(pid_t pid, unsigned int flags) {
  return syscall(SYS_pidfd_open, pid, flags);
}

bool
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

Connection::Connection(pid_t pid, pid_t pgid)
  : QObject()
  , m_pid{pid}
  , m_pgid{pgid}
  , m_closed{ATOMIC_FLAG_INIT}
  , pingId{0}
  , m_surfaceId{0} {
  m_pidFd = pidfd_open(m_pid, 0);
  if (m_pidFd < 0) {
    O_WARNING(std::strerror(errno));
  } else {
    m_pidNotifier = new QSocketNotifier(m_pidFd, QSocketNotifier::Read, this);
    connect(m_pidNotifier, &QSocketNotifier::activated, this, [this]() {
      close();
    });
  }
  m_buffer = BlightProtocol::DuplexRingSocket::create(
    true, BlightProtocol::PacketSize::Small
  );
  if (m_buffer != nullptr) {
    m_buffer->get(0)->set_writable(false);
    m_buffer->get(1)->set_writable(true);
    m_notifier = new ReadThread(m_buffer->get(0), this);
    m_notifier->start();
    connect(
      this,
      &Connection::staged,
      this,
      &Connection::startFlushThread,
      Qt::QueuedConnection
    );
  }

  m_pingTimer.setParent(this);
  m_pingTimer.setTimerType(Qt::PreciseTimer);
  m_pingTimer.setInterval(1000);
  m_pingTimer.setSingleShot(true);
  connect(&m_pingTimer, &QTimer::timeout, this, &Connection::ping);
  m_pingTimer.start();

  m_notRespondingTimer.setParent(this);
  m_notRespondingTimer.setTimerType(Qt::PreciseTimer);
  m_notRespondingTimer.setInterval(m_pingTimer.interval() * 2);
  m_notRespondingTimer.setSingleShot(true);
  connect(
    &m_notRespondingTimer, &QTimer::timeout, this, &Connection::notResponding
  );
  m_notRespondingTimer.start();
  C_INFO("Connection created");
}

Connection::~Connection() {
  close();
  {
    QWriteLocker _locker(&surfacesLock);
    surfaces.clear();
  }
  if (m_notifier != nullptr) {
    auto* notifier = m_notifier;
    m_notifier = nullptr;
    delete notifier;
  }
  if (m_flush != nullptr) {
    auto* flush = m_flush;
    m_flush = nullptr;
    delete flush;
  }
  for (auto& [device, buf] : m_inputBuffers) {
    if (buf.buffer != nullptr) {
      buf.buffer->interrupt();
      munmap(buf.buffer, sizeof(Blight::EvdevRingBuffer));
      buf.buffer = nullptr;
    }
    if (buf.fd >= 0) {
      ::close(buf.fd);
      buf.fd = -1;
    }
  }
  m_inputBuffers.clear();
  if (m_buffer != nullptr) {
    m_buffer->close();
  }
  ::close(m_pidFd);
  C_INFO("Connection destroyed");
}

QString
Connection::id() {
  return QString("connection/%1").arg(m_pid);
}

pid_t
Connection::pid() const {
  return m_pid;
}

pid_t
Connection::pgid() const {
  return m_pgid;
}

int
Connection::socketDescriptor() {
  return m_buffer != nullptr ? m_buffer->handle() : -1;
}

int
Connection::inputFd(unsigned short device) {
  if (m_inputBuffers.contains(device)) {
    return m_inputBuffers[device].fd;
  }
  if (!QFile::exists(QStringLiteral("/dev/input/event%1").arg(device))) {
    return -1;
  }
  auto [fd, buffer] = Blight::EvdevRingBuffer::createSharedMemory(true);
  if (fd < 0 || buffer == nullptr) {
    C_WARNING("Failed to create input buffer for event" << device)
    return -1;
  }
  m_inputBuffers[device] = {fd, buffer};
  buffer->insert({.type = EV_SYN, .code = SYN_DROPPED});
  C_DEBUG("Created input buffer for event" << device << " (fd=" << fd << ")");
  return fd;
}

bool
Connection::isValid() {
  return socketDescriptor() >= 0 && isRunning();
}

bool
Connection::isRunning() {
  return getpgid(m_pid) != -1;
}

bool
Connection::isStopped() {
  QFile file(QString("/proc/%1/stat").arg(m_pid));
  if (!file.open(QFile::ReadOnly)) {
    O_WARNING("Failed checking process status" << file.errorString());
    return false;
  }
  auto data = file.readAll();
  int idx = data.lastIndexOf(')');
  if (idx < 0 || idx + 2 >= data.size()) {
    return false;
  }
  return data.at(idx + 2) == 'T';
}

bool
Connection::signal(int signal) {
  if (!isRunning()) {
    errno = ESRCH;
    return false;
  }
  return ::kill(m_pid, signal) != -1;
}

bool
Connection::signalGroup(int signal) {
  if (!isRunning()) {
    errno = ESRCH;
    return false;
  }
  return ::kill(-m_pgid, signal) != -1;
}

void
Connection::pause() {
  // TODO - Send pause request over socket instead
  QElapsedTimer timer;
  bool replied = false;
  auto conn =
    connect(signalHandler, &Oxide::SignalHandler::sigUsr2, [&timer, &replied] {
      replied = true;
      timer.invalidate();
    });
  signalGroup(SIGUSR2);
  timer.start();
  while (timer.isValid() && !timer.hasExpired(1000)) {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 100);
  }
  signalHandler->disconnect(conn);
  if (replied) {
    return;
  }
  signalGroup(SIGSTOP);
  siginfo_t info;
  waitid(P_PID, m_pid, &info, WSTOPPED);
}

void
Connection::resume() {
  // TODO - Send resume request over socket instead
  QElapsedTimer timer;
  bool replied = false;
  auto conn =
    connect(signalHandler, &Oxide::SignalHandler::sigUsr1, [&timer, &replied] {
      replied = true;
      timer.invalidate();
    });
  signalGroup(SIGUSR1);
  timer.start();
  while (timer.isValid() && !timer.hasExpired(1000)) {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 100);
  }
  signalHandler->disconnect(conn);
  if (replied) {
    return;
  }
  signalGroup(SIGCONT);
  siginfo_t info;
  waitid(P_PID, m_pid, &info, WCONTINUED);
}

void
Connection::close() {
  if (m_closed.test_and_set()) {
    return;
  }
  m_pingTimer.stop();
  m_notRespondingTimer.stop();
  if (m_notifier != nullptr) {
    m_notifier->stop();
    qApp->processEvents(QEventLoop::ExcludeUserInputEvents, 100);
    if (!m_notifier->wait(500)) {
      C_WARNING("m_notifier did not exit in time, terminating");
      m_notifier->terminate();
      m_notifier->wait();
    }
  }
  if (m_flush != nullptr) {
    m_flush->stop();
  }
  QList<std::shared_ptr<Surface>> allSurfaces;
  {
    QReadLocker _locker(&surfacesLock);
    for (auto& [id, surface] : surfaces) {
      allSurfaces.append(surface);
    }
  }
  if (has("unified") && dbusInterface->hasRunningConnection(m_pgid)) {
    const auto& connections = dbusInterface->getConnections();
    allSurfaces.erase(
      std::remove_if(
        allSurfaces.begin(),
        allSurfaces.end(),
        [this, connections](std::shared_ptr<Surface> surface) {
          auto identifier = surface->id();
          return std::any_of(
            connections.begin(),
            connections.end(),
            [this, identifier](auto& connection) {
              return connection != nullptr && connection.get() != this &&
                     connection->getSurface(identifier) != nullptr;
            }
          );
        }
      ),
      allSurfaces.end()
    );
  }
  for (auto& surface : allSurfaces) {
    surface->removed();
  }
  {
    QWriteLocker _locker(&surfacesLock);
    surfaces.clear();
  }
  emit finished();
}

void
Connection::disablePing() {
  m_pingTimer.stop();
  m_notRespondingTimer.stop();
}

void
Connection::enablePing() {
  m_pingTimer.start();
  m_notRespondingTimer.start();
}

std::shared_ptr<Surface>
Connection::addSurface(
  int fd,
  QRect geometry,
  int stride,
  QImage::Format format,
  double scale
) {
  // TODO - add validation that id is never 0, and that it doesn't point to an
  // existsing surface
  auto surfaceId = ++m_surfaceId;
  std::shared_ptr<Surface> surface;
  try {
    surface = std::shared_ptr<Surface>(
      new Surface(this, fd, surfaceId, geometry, stride, format, scale),
      [](Surface* s) { s->deleteLater(); }
    );
  } catch (const std::bad_alloc&) {
    C_WARNING("Unable to add surface, out of memory");
    return surface;
  }
  if (!surface->isValid()) {
    return surface;
  }
  {
    QWriteLocker _locker(&surfacesLock);
    surfaces.insert_or_assign(surfaceId, surface);
  }
  dbusInterface->sortZ();
  surface->repaint();
  return surface;
}

void
Connection::addSurface(std::shared_ptr<Surface> surface) {
  auto identifier = surface->identifier();
  {
    QWriteLocker _locker(&surfacesLock);
    surfaces.insert_or_assign(identifier, surface);
  }
}

void
Connection::removeSurface(Blight::surface_id_t id) {
  std::shared_ptr<Surface> surface;
  {
    QWriteLocker _locker(&surfacesLock);
    auto it = surfaces.find(id);
    if (it == surfaces.end()) {
      return;
    }
    surface = it->second;
    surfaces.erase(it);
  }
  surface->removed();
  {
    Blight::header_t header{
      {.type = Blight::MessageType::Delete, .ackid = 0, .size = sizeof(id)}
    };
    send(header, reinterpret_cast<Blight::data_t>(&id), sizeof(id));
  }
}

std::shared_ptr<Surface>
Connection::getSurface(QString identifier) {
  QReadLocker _locker(&surfacesLock);
  for (auto& item : surfaces) {
    auto& surface = item.second;
    if (surface == nullptr) {
      continue;
    }
    if (surface->id() == identifier) {
      return surface;
    }
  }
  return nullptr;
}

std::shared_ptr<Surface>
Connection::getSurface(Blight::surface_id_t id) {
  QReadLocker _locker(&surfacesLock);
  if (!surfaces.contains(id)) {
    return nullptr;
  }
  return surfaces[id];
}

QStringList
Connection::getSurfaceIdentifiers() {
  QStringList identifiers;
  QReadLocker _locker(&surfacesLock);
  for (auto& item : surfaces) {
    auto& surface = item.second;
    if (surface == nullptr) {
      continue;
    }
    identifiers.append(surface->id());
  }
  return identifiers;
}

const QList<std::shared_ptr<Surface>>
Connection::getSurfaces() {
  QList<std::shared_ptr<Surface>> values;
  QReadLocker _locker(&surfacesLock);
  for (auto& item : surfaces) {
    auto& surface = item.second;
    if (surface != nullptr) {
      values.append(surface);
    }
  }
  return values;
}

void
Connection::inputEvents(
  unsigned int device,
  const std::vector<input_event>& events
) {
  if (!isRunning() || isStopped()) {
    dbusInterface->sortZ();
    return;
  }
  if (!events.size()) {
    return;
  }
  if (!m_inputBuffers.contains(device)) {
    return;
  }
  auto* buffer = m_inputBuffers[device].buffer;
  if (buffer == nullptr) {
    C_WARNING("event" << device << " buffer is nullptr");
    return;
  }
  C_DEBUG("Writing" << events.size() << "input events to device" << device);
  for (const auto& ev : events) {
    buffer->insert(ev);
  }
}

bool
Connection::has(const QString& flag) {
  return flags.contains(flag);
}

void
Connection::set(const QString& flag) {
  if (!has(flag)) {
    flags.append(flag);
  }
}

void
Connection::unset(const QString& flag) {
  flags.removeAll(flag);
}

void
Connection::message(Blight::message_ptr_t message) {
  if (m_notifier == nullptr) {
    C_DEBUG("Connection already closed, discarding data");
    return;
  }
#ifdef ACK_DEBUG
  C_DEBUG("Data received");
#endif
  int fd = socketDescriptor();
  if (fd < 0) {
    C_DEBUG("Connection already closed, discarding data");
    return;
  }
#ifndef ACK_DEBUG
  if (
    message->header.type != Blight::MessageType::Ping &&
    message->header.type != Blight::MessageType::Ack
  ) {
#endif
    C_DEBUG(
      "Handling message:" << "type=" << message->header.type
                          << ", ackid=" << message->header.ackid << ", size="
                          << message->header.size << ", socket=" << fd
    );
#ifndef ACK_DEBUG
  }
#endif
  switch (message->header.type) {
    case Blight::MessageType::Repaint: {
      auto repaint = Blight::repaint_t::from_message(message.get());
      C_DEBUG(
        "Repaint requested:" << QString("%1 (%2,%3) %4x%5 %6 %7 %8 %9")
                                  .arg(repaint.identifier)
                                  .arg(repaint.x)
                                  .arg(repaint.y)
                                  .arg(repaint.width)
                                  .arg(repaint.height)
                                  .arg(repaint.waveform)
                                  .arg(repaint.contenttype)
                                  .arg(repaint.mode)
                                  .arg(repaint.marker)
                                  .toStdString()
                                  .c_str()
      );
      auto surface = getSurface(repaint.identifier);
      if (surface == nullptr) {
        C_WARNING("Could not find surface" << repaint.identifier);
        ack(message, 0, nullptr);
        break;
      }
      QRect rect(repaint.x, repaint.y, repaint.width, repaint.height);
#ifdef EPAPER
      guiThread->enqueue(
        surface,
        rect,
        repaint.waveform,
        repaint.contenttype,
        repaint.mode,
        repaint.marker,
        false,
        [message, self = QPointer<Connection>(this)] {
          if (!self.isNull()) {
            self->ack(message, 0, nullptr);
          }
        }
      );
#else
      Oxide::invokeOnMainThread([this, message, surface, rect]() {
        emit surface->update(rect);
      });
      ack(message, 0, nullptr);
#endif
      break;
    }
    case Blight::MessageType::Move: {
      auto move = Blight::move_t::from_message(message.get());
      C_DEBUG(
        "Move requested:" << QString("%3 (%1,%2)")
                               .arg(move.x)
                               .arg(move.y)
                               .arg(move.identifier)
                               .toStdString()
                               .c_str()
      );
      auto surface = getSurface(move.identifier);
      if (surface == nullptr) {
        C_WARNING("Could not find surface" << move.identifier);
        ack(message, 0, nullptr);
        break;
      }
#ifdef EPAPER
      auto rect = surface->geometry();
#endif
      Oxide::invokeOnMainThread([this, surface, move]() {
        surface->move(move.x, move.y);
      });
#ifdef EPAPER
      guiThread->enqueue(
        surface,
        surface->rawRect(),
        Blight::WaveformMode::UI,
        Blight::ContentType::Color,
        Blight::UpdateMode::PartialUpdate,
        message->header.ackid,
        false,
        nullptr
      );
      guiThread->enqueue(
        nullptr,
        rect,
        Blight::WaveformMode::UI,
        Blight::ContentType::Color,
        Blight::UpdateMode::PartialUpdate,
        message->header.ackid,
        true,
        [message, self = QPointer<Connection>(this)] {
          if (!self.isNull()) {
            self->ack(message, 0, nullptr);
          }
        }
      );
#else
      ack(message, 0, nullptr);
#endif
      break;
    }
    case Blight::MessageType::Info: {
      auto identifier =
        Blight::scalar_cast<Blight::surface_id_t>(message).value();
      C_DEBUG("Info requested:" << identifier);
      auto surface = getSurface(identifier);
      if (surface == nullptr) {
        C_WARNING("Could not find surface" << identifier);
        ack(message, 0, nullptr);
        break;
      }
      auto geometry = surface->rawGeometry();
      try {
        auto* data = new Blight::surface_info_t{
          {.x = geometry.x(),
           .y = geometry.y(),
           .width = (unsigned int)geometry.width(),
           .height = (unsigned int)geometry.height(),
           .stride = surface->stride(),
           .format = (Blight::Format)surface->format(),
           .scale = surface->scale()}
        };
        ack(
          message,
          sizeof(Blight::surface_info_t),
          reinterpret_cast<Blight::data_t>(data),
          [data]() { delete data; }
        );
      } catch (const std::bad_alloc&) {
        C_WARNING("Could not allocate surface_info_t, not enough memory");
        ack(message, 0, nullptr);
      }
      break;
    }
    case Blight::MessageType::Delete: {
      auto surfaceId =
        Blight::scalar_cast<Blight::surface_id_t>(message).value();
      C_DEBUG("Delete requested:" << surfaceId);
      auto surface = getSurface(surfaceId);
      if (surface == nullptr) {
        C_WARNING("Could not find surface" << surfaceId);
        ack(message, 0, nullptr);
        break;
      }
      Oxide::invokeOnMainThread([this, surface]() {
        dbusInterface->removeSurface(surface->id());
      });
#ifdef EPAPER
      guiThread->enqueue(
        nullptr,
        surface->geometry(),
        Blight::WaveformMode::UI,
        Blight::ContentType::Color,
        Blight::UpdateMode::PartialUpdate,
        message->header.ackid,
        true
      );
#endif
      ack(message, 0, nullptr);
      break;
    }
    case Blight::MessageType::List: {
      C_DEBUG("List requested");
      std::vector<Blight::surface_id_t> list;
      {
        QReadLocker _locker(&surfacesLock);
        for (auto& item : surfaces) {
          if (item.second != nullptr) {
            list.push_back(item.first);
          }
        }
      }
      unsigned int ack_size = list.size() * sizeof(decltype(list)::value_type);
      Blight::data_t ack_data = (Blight::data_t)malloc(ack_size);
      memcpy(ack_data, list.data(), ack_size);
      if (ack_size != 0 && ack_data == nullptr) {
        C_WARNING("Could not allocate ack_data, not enough memory");
        ack(message, 0, nullptr);
        break;
      }
      ack(message, ack_size, ack_data, [ack_data]() { free(ack_data); });
      break;
    }
    case Blight::MessageType::Raise: {
      auto identifier =
        Blight::scalar_cast<Blight::surface_id_t>(message).value();
      C_DEBUG("Raise requested:" << identifier);
      auto surface = getSurface(identifier);
      if (surface == nullptr) {
        C_WARNING("Could not find surface" << identifier);
        ack(message, 0, nullptr);
        break;
      }
      Oxide::invokeOnMainThread([this, surface]() {
        surface->setVisible(true);
        surface->setZ(std::numeric_limits<int>::max());
        dbusInterface->sortZ();
      });
#ifdef EPAPER
      guiThread->enqueue(
        surface,
        surface->rawRect(),
        Blight::WaveformMode::UI,
        Blight::ContentType::Color,
        Blight::UpdateMode::PartialUpdate,
        message->header.ackid,
        false,
        [message, self = QPointer<Connection>(this)] {
          if (!self.isNull()) {
            self->ack(message, 0, nullptr);
          }
        }
      );
#else
      ack(message, 0, nullptr);
#endif
      break;
    }
    case Blight::MessageType::Lower: {
      auto identifier =
        Blight::scalar_cast<Blight::surface_id_t>(message).value();
      C_DEBUG("Lower requested:" << identifier);
      auto surface = getSurface(identifier);
      if (surface == nullptr) {
        C_WARNING("Could not find surface" << identifier);
        ack(message, 0, nullptr);
        break;
      }
      Oxide::invokeOnMainThread([this, surface]() {
        surface->setVisible(false);
        dbusInterface->sortZ();
      });
#ifdef EPAPER
      guiThread->enqueue(
        nullptr,
        surface->geometry(),
        Blight::WaveformMode::UI,
        Blight::ContentType::Color,
        Blight::UpdateMode::PartialUpdate,
        message->header.ackid,
        true,
        [message, self = QPointer<Connection>(this)] {
          if (!self.isNull()) {
            self->ack(message, 0, nullptr);
          }
        }
      );
#else
      ack(message, 0, nullptr);
#endif
      break;
    }
    case Blight::MessageType::Wait: {
#ifdef EPAPER
      C_DEBUG("Wait requested");
#ifdef __arm__
      if (
        deviceSettings.getDeviceType() == Oxide::DeviceSettings::DeviceType::RM1
      ) {
        auto marker = Blight::scalar_cast<unsigned int>(message);
        if (marker.has_value()) {
          int fb = open("/dev/fb0", O_RDWR);
          if (fb >= 0) {
            mxcfb_update_marker_data data{marker.value(), 0};
            if (::ioctl(fb, MXCFB_WAIT_FOR_UPDATE_COMPLETE, &data) == 0) {
              ::close(fb);
            }
          }
        }
      }
#endif
      EPFramebuffer::instance()->sync();
#endif
      ack(message, 0, nullptr);
      break;
    }
    case Blight::MessageType::Focus: {
      C_DEBUG("Focus requested");
      Oxide::invokeOnMainThread([this]() {
        auto connection = dbusInterface->getConnection(this);
        if (connection != nullptr) {
          dbusInterface->setFocus(connection);
        }
      });
      ack(message, 0, nullptr);
      break;
    }
    case Blight::MessageType::GhostControl: {
      C_DEBUG("GhostControl requested");
#ifdef EPAPER
      EPFramebuffer::instance()->ghostControl(
        static_cast<EPFramebuffer::GhostControlMode>(
          Blight::scalar_cast<Blight::GhostControlMode>(message).value()
        )
      );
#endif
      ack(message, 0, nullptr);
      break;
    }
    case Blight::MessageType::Ping: {
#ifdef ACK_DEBUG
      O_DEBUG("Pong" << message->header.ackid);
#endif
      ack(message, 0, nullptr);
      break;
    }
    case Blight::MessageType::Ack:
      if (message->header.ackid == pingId) {
#ifdef ACK_DEBUG
        O_DEBUG("Pong recieved" << message->header.ackid);
#endif
        Oxide::runLaterInMainThread([this] {
          m_notRespondingTimer.stop();
          m_pingTimer.stop();
          m_pingTimer.start();
          m_notRespondingTimer.start();
        });
        break;
      }
      C_WARNING("Unexpected ack from client" << message->header.ackid);
      break;
    default:
      C_WARNING("Unexpected message type" << message->header.type);
      ack(message, 0, nullptr);
  }
}

void
Connection::notResponding() {
  if (!isRunning()) {
    close();
    m_pingTimer.stop();
    return;
  }
  if (!isStopped()) {
    C_WARNING("Connection failed to respond to ping in time:" << id());
  } else if (this == dbusInterface->focused().get()) {
    dbusInterface->sortZ();
  }
  m_notRespondingTimer.start();
}

void
Connection::ack(
  Blight::message_ptr_t message,
  unsigned int size,
  Blight::data_t data,
  std::function<void()> callback
) {
  Oxide::runLaterInMainThread(
    [message, size, data, callback, connection = QPointer<Connection>(this)] {
      if (connection.isNull()) {
        if (callback != nullptr) {
          callback();
        }
        return;
      }
      auto ack = Blight::message_t::create_ack(message.get(), size);
      if (connection->send(ack, data, size)) {
        O_DEBUG("[" << connection->id() << "]" << "Acked:" << ack.ackid << size)
      }
      if (callback != nullptr) {
        callback();
      }
    }
  );
}

void
Connection::ping() {
  if (!isRunning()) {
    return;
  }
  if (!isStopped()) {
    Blight::header_t ping{
      {.type = Blight::MessageType::Ping, .ackid = ++pingId, .size = 0}
    };
    if (send(ping, nullptr, 0)) {
#ifdef ACK_DEBUG
      C_DEBUG("Ping" << ping.ackid);
#endif
    }
  }
}

void
Connection::startFlushThread() {
  if (m_buffer == nullptr || m_closed.test()) {
    return;
  }
  auto socket = m_buffer->get(1);
  if (socket == nullptr) {
    return;
  }
  if (m_flush != nullptr) {
    return;
  }
  FlushThread* flush = new FlushThread(staging, m_flushBusy, m_buffer, this);
  connect(flush, &QThread::finished, this, [this, flush]() {
    m_flush = nullptr;
    flush->deleteLater();
    if (!staging.empty()) {
      startFlushThread();
    }
  });
  m_flush = flush;
  flush->start();
}

bool
Connection::send(Blight::header_t header, Blight::data_t data, ssize_t size) {
  if (m_buffer == nullptr) {
    return false;
  }
  if (m_closed.test()) {
    return false;
  }
  auto socket = m_buffer->get(1);
  if (socket == nullptr) {
    return false;
  }

  std::vector<uint8_t> frame(
    sizeof(Blight::header_t) + (data != nullptr && size > 0 ? size : 0)
  );
  std::memcpy(frame.data(), &header, sizeof(Blight::header_t));
  if (data != nullptr && size > 0) {
    std::memcpy(frame.data() + sizeof(Blight::header_t), data, size);
  }
  const size_t frameSize = frame.size();

  bool forceClose = false;

  {
    std::lock_guard<std::mutex> send(m_sendMutex);

    const bool hasRoom = (socket->poll(POLLOUT) & POLLOUT) != 0;

    if (
      !staging.empty() || m_flushBusy.load(std::memory_order_acquire) ||
      !hasRoom
    ) {
      if (!staging.write(frame.data(), frameSize)) {
        C_WARNING(
          "Staging buffer full ("
          << staging.size() << " bytes staged, " << frameSize
          << " byte frame refused, cap " << SegmentedRingBuffer::MAX_BYTES
          << " bytes), force-closing connection " << id()
        );
        forceClose = true;
      } else {
        emit staged();
        return true;
      }
    } else {
      if (
        socket->write(
          reinterpret_cast<Blight::data_t>(&header), sizeof(Blight::header_t)
        ) != sizeof(Blight::header_t)
      ) {
        C_WARNING("Failed to write message header:" << strerror(errno));
        return false;
      }
      if (data != nullptr && size && socket->write(data, size) != size) {
        C_WARNING("Failed to write message data:" << strerror(errno));
        return false;
      }
      return true;
    }
  }

  if (forceClose) {
    close();
  }
  return false;
}
