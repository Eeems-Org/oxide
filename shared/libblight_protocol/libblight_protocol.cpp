#include "libblight_protocol.h"

#include <atomic>
#include <cerrno>
#include <condition_variable>
#include <cstring>
#include <fcntl.h>
#include <ios>
#include <linux/socket.h>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <shared_mutex>
#include <sstream>
#include <sys/mman.h>
#include <sys/poll.h>
#include <sys/prctl.h>
#include <sys/types.h>
#include <thread>
#include <unistd.h>

#include "_concurrentqueue.h"
#include "_debug.h"
#include "ringbuffer.h"
#include "ringsocket.h"
#include "socket.h"

using namespace std::chrono_literals;

#define XCONCATENATE(x, y) x##y
#define CONCATENATE(x, y) XCONCATENATE(x, y)
#define UNIQ_T(x, uniq) CONCATENATE(__unique_prefix_, CONCATENATE(x, uniq))
#define UNIQ __COUNTER__
#define _STRV_FOREACH(s, l, i)                                                 \
  for (typeof(*(l))*s, *i = (l); (s = i) && *i; i++)
#define STRV_FOREACH(s, l) _STRV_FOREACH(s, l, UNIQ_T(i, UNIQ))
#define UNUSED(x)                                                              \
  do {                                                                         \
    (void)x;                                                                   \
  } while (0)

char**
strv_free(char** v) {
  if (!v) {
    return NULL;
  }
  for (char** i = v; *i; i++) {
    if (*i) {
      free(*i);
    }
  }
  free(v);
  return NULL;
}
inline const char*
error_message(const sd_bus_error& err, int return_value) {
  return err.message != nullptr ? err.message : std::strerror(-return_value);
}

std::string
generate_uuid_v4() {
  thread_local std::random_device rd;
  thread_local std::mt19937 gen(rd());
  thread_local std::uniform_int_distribution<> dis(0, 15);
  thread_local std::uniform_int_distribution<> dis2(8, 11);
  std::stringstream ss;
  int i;
  ss << std::hex;
  for (i = 0; i < 8; i++) {
    ss << dis(gen);
  }
  ss << "-";
  for (i = 0; i < 4; i++) {
    ss << dis(gen);
  }
  ss << "-4";
  for (i = 0; i < 3; i++) {
    ss << dis(gen);
  }
  ss << "-";
  ss << dis2(gen);
  for (i = 0; i < 3; i++) {
    ss << dis(gen);
  }
  ss << "-";
  for (i = 0; i < 12; i++) {
    ss << dis(gen);
  };
  return ss.str();
}

static std::atomic_uint ackid = 0;
static std::atomic_uint _marker = 0;

using namespace BlightProtocol;
bool
is_valid_header(const blight_header_t& header) {
  switch (header.type) {
    case BlightMessageType::Ack:
      return true;
    case BlightMessageType::Ping:
      return header.size == 0;
    case BlightMessageType::Repaint:
      return header.size == sizeof(blight_packet_repaint_t);
    case BlightMessageType::Move:
      return header.size == sizeof(blight_packet_move_t);
    case BlightMessageType::Info:
    case BlightMessageType::Delete:
      return header.size == sizeof(blight_surface_id_t);
    case BlightMessageType::List:
      // TODO - validate that res can be evenly divided by blight_surface_id_t
      return true;
    case BlightMessageType::Raise:
    case BlightMessageType::Lower:
      return header.size == sizeof(blight_surface_id_t);
    case BlightMessageType::Wait:
      return header.size == sizeof(unsigned int);
    case BlightMessageType::Focus:
      return header.size == 0;
    case BlightMessageType::GhostControl:
      return header.size == sizeof(BlightGhostControlMode);
    default:
      return false;
  }
}

bool
should_ack(BlightMessageType type) {
  switch (type) {
    case BlightMessageType::Focus:
    case BlightMessageType::Ack:
      return false;
    default:
      return true;
  }
}

extern "C" {
int
blight_bus_connect_system(blight_bus** bus) {
  return sd_bus_default_system(bus);
}
int
blight_bus_connect_user(blight_bus** bus) {
  return sd_bus_default_user(bus);
}
void
blight_bus_deref(blight_bus* bus) {
  sd_bus_unref(bus);
}
bool
blight_service_available(blight_bus* bus) {
  char** names = NULL;
  char** activatable = NULL;
  int res = sd_bus_list_names(bus, &names, &activatable);
  if (res < 0) {
    _WARN(
      "[blight_service_available::sd_bus_list_names] Error: %s",
      std::strerror(-res)
    );
    strv_free(names);
    strv_free(activatable);
    return false;
  }
  STRV_FOREACH(i, names) {
    if (std::string(*i) == BLIGHT_SERVICE) {
      strv_free(names);
      strv_free(activatable);
      return true;
    }
  }
  STRV_FOREACH(i, activatable) {
    if (std::string(*i) == BLIGHT_SERVICE) {
      strv_free(names);
      strv_free(activatable);
      return true;
    }
  }
  strv_free(names);
  strv_free(activatable);
  return false;
}

static std::shared_mutex socketsMutex;
static std::map<int, int> socketAliases;
static std::map<int, std::shared_ptr<DuplexRingSocket>> sockets;

int
blight_service_open(blight_bus* bus) {
  if (!blight_service_available(bus)) {
    errno = EAGAIN;
    return -EAGAIN;
  }
  sd_bus_error error{SD_BUS_ERROR_NULL};
  sd_bus_message* message = nullptr;
  int res = sd_bus_call_method(
    bus, BLIGHT_SERVICE, "/", BLIGHT_INTERFACE, "open", &error, &message, ""
  );
  if (res < 0) {
    _WARN(
      "[blight_service_open::sd_bus_call_method(...)] Error: %s",
      error_message(error, res)
    );
    if (message != nullptr) {
      sd_bus_message_unref(message);
    }
    sd_bus_error_free(&error);
    errno = -res;
    return res;
  }
  int fd;
  res = sd_bus_message_read(message, "h", &fd);
  if (res < 0) {
    _WARN(
      "[blight_service_open::sd_bus_message_read(...)] Error: %s",
      error_message(error, res)
    );
    if (message != nullptr) {
      sd_bus_message_unref(message);
    }
    sd_bus_error_free(&error);
    errno = -res;
    return res;
  }
  int dfd = fcntl(fd, F_DUPFD_CLOEXEC, 3);
  int e = errno;
  if (message != nullptr) {
    sd_bus_message_unref(message);
  }
  sd_bus_error_free(&error);
  if (dfd < 0) {
    _WARN("[blight_service_open::fcntl(...)] Error: %s", std::strerror(e));
    errno = e;
    return -errno;
  }
  auto socket = DuplexRingSocket::open(dfd, PacketSize::Small);
  if (socket == nullptr) {
    e = errno;
    _WARN(
      "[blight_service_open::DuplexRingSocket::open(...)] Error: %s",
      std::strerror(e)
    );
    ::close(dfd);
    errno = e;
    return -errno;
  }
  {
    std::unique_lock lock(socketsMutex);
    UNUSED(lock);
    sockets[dfd] = std::move(socket);
  }
  return dfd;
}
int
blight_service_attach(int fd) {
  std::unique_lock lock(socketsMutex);
  UNUSED(lock);
  if (sockets.contains(fd)) {
    return 0;
  }
  if (socketAliases.contains(fd)) {
    return 0;
  }
  for (auto const& [_fd, _] : sockets) {
    if (BlightProtocol::fd_compare(fd, _fd) >= 0) {
      socketAliases[fd] = _fd;
      return 0;
    }
  }
  auto socket = DuplexRingSocket::open(fd, PacketSize::Small);
  if (socket == nullptr) {
    return -errno;
  }
  sockets[fd] = socket;
  return 0;
}
void
blight_service_deref(int fd) {
  std::shared_ptr<DuplexRingSocket> socket;
  {
    std::unique_lock lock(socketsMutex);
    UNUSED(lock);
    if (socketAliases.contains(fd)) {
      socketAliases.erase(fd);
    }
    for (auto it = socketAliases.begin(); it != socketAliases.end();) {
      if (it->second == fd) {
        it = socketAliases.erase(it);
      } else {
        ++it;
      }
    }
    if (sockets.contains(fd)) {
      socket = std::move(sockets[fd]);
      sockets.erase(fd);
    }
  }
  close(fd);
}
blight_input_buffer_t*
blight_service_input_open(blight_bus* bus, unsigned short device) {
  if (!blight_service_available(bus)) {
    errno = EAGAIN;
    return nullptr;
  }
  sd_bus_error error{SD_BUS_ERROR_NULL};
  sd_bus_message* message = nullptr;
  int res = sd_bus_call_method(
    bus,
    BLIGHT_SERVICE,
    "/",
    BLIGHT_INTERFACE,
    "openInput",
    &error,
    &message,
    "q",
    device
  );
  if (res < 0) {
    _WARN(
      "[blight_service_input_open::sd_bus_call_method(...)] Error: "
      "%s",
      error_message(error, res)
    );
    if (message != nullptr) {
      sd_bus_message_unref(message);
    }
    sd_bus_error_free(&error);
    errno = -res;
    return nullptr;
  }
  int fd;
  res = sd_bus_message_read(message, "h", &fd);
  if (res < 0) {
    _WARN(
      "[blight_service_input_open::sd_bus_message_read(...)] Error: "
      "%s",
      error_message(error, res)
    );
    if (message != nullptr) {
      sd_bus_message_unref(message);
    }
    sd_bus_error_free(&error);
    errno = -res;
    return nullptr;
  }
  int dfd = fcntl(fd, F_DUPFD_CLOEXEC, 3);
  if (message != nullptr) {
    sd_bus_message_unref(message);
  }
  sd_bus_error_free(&error);
  if (dfd < 0) {
    int e = errno;
    _WARN(
      "[blight_service_input_open::fcntl(...)] Error: %s", std::strerror(e)
    );
    errno = e;
    return nullptr;
  }
  void* buffer = mmap(
    nullptr,
    sizeof(EvdevRingBuffer),
    PROT_READ | PROT_WRITE,
    MAP_SHARED_VALIDATE,
    dfd,
    0
  );
  if (buffer == MAP_FAILED) {
    int e = errno;
    close(dfd);
    errno = e;
    return nullptr;
  }
  return new blight_input_buffer_t{
    .device = device, .fd = dfd, .ringBuffer = buffer
  };
}
blight_header_t
blight_header_from_data(blight_data_t data) {
  blight_header_t header;
  memcpy(&header, data, sizeof(blight_header_t));
  return header;
}
blight_message_t*
blight_message_from_data(blight_data_t data) {
  auto message = new blight_message_t;
  message->header = blight_header_from_data(data);
  if (!is_valid_header(message->header)) {
    _WARN(
      "Invalid message type=%d, size=%ld",
      message->header.type,
      (long int)message->header.size
    );
    delete message;
    return nullptr;
  }
  if (message->header.size) {
    message->data = new unsigned char[message->header.size];
    memcpy(message->data, &data[sizeof(message->header)], message->header.size);
  } else {
    message->data = nullptr;
  }
  return message;
}

bool
full_read(
  std::shared_ptr<RingSocket>& socket,
  blight_data_t buffer,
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

std::shared_ptr<RingSocket>
get_socket(int fd, int index) {
  std::shared_lock lock(socketsMutex);
  UNUSED(lock);
  if (socketAliases.contains(fd)) {
    fd = socketAliases[fd];
  }
  if (!sockets.contains(fd)) {
    errno = EBADF;
    return nullptr;
  }
  return sockets[fd]->get(index);
}

int
blight_message_from_socket(int fd, blight_message_t** message) {
  std::shared_ptr<RingSocket> socket = get_socket(fd, 1);
  if (socket == nullptr) {
    errno = EBADF;
    return -errno;
  }
  socket->set_writable(false);
  int flags = fcntl(fd, F_GETFL);
  if (flags < 0) {
    return -errno;
  }
  if (!(flags & O_NONBLOCK)) {
    if (!(socket->poll(POLLIN, 0) & POLLIN)) {
      errno = EPIPE;
      return -errno;
    }
  } else if (!(socket->poll(POLLIN) & POLLIN)) {
    errno = EAGAIN;
    return -errno;
  }
  blight_header_t header;
  int res = socket->read(&header, sizeof(header));
  if (res <= 0) {
    if (errno != EAGAIN && errno != EINTR) {
      _WARN(
        "Failed to read connection message header: %s socket=%d",
        std::strerror(errno),
        fd
      );
    }
    if (res == 0) {
      errno = EPIPE;
    }
    return -errno;
  }
  if (static_cast<ssize_t>(res) < static_cast<ssize_t>(sizeof(header))) {
    if (!(socket->poll(POLLIN, 0) & POLLIN)) {
      errno = EPIPE;
      return -errno;
    }
    if (!full_read(
          socket,
          reinterpret_cast<blight_data_t>(&header) + res,
          sizeof(header) - res
        )) {
      _WARN(
        "Failed to read connection message header: %s socket=%d",
        std::strerror(errno),
        fd
      );
      return -errno;
    }
  }
  if (!is_valid_header(header)) {
    _WARN(
      "Recieved invalid message from socket "
      "socket=%d, "
      "ackid=%u, "
      "type=%d, "
      "size=%ld",
      fd,
      header.ackid,
      header.type,
      (long int)header.size
    );
    errno = EBADMSG;
    return -errno;
  }
  auto m = new blight_message_t{.header = header, .data = nullptr};
  if (!header.size) {
    *message = m;
    return 0;
  }
  try {
    m->data = new unsigned char[m->header.size];
  } catch (std::bad_alloc&) {
    _WARN("Not enough memory to recieve %d bytes", m->header.size);
    delete m;
    errno = ENOMEM;
    return -errno;
  }
  if (!(socket->poll(POLLIN, 0) & POLLIN)) {
    blight_message_deref(m);
    errno = EPIPE;
    return -errno;
  }
  if (!full_read(socket, m->data, m->header.size)) {
    _WARN(
      "Failed to read connection message data: %s "
      "socket=%d, "
      "ackid=%u, "
      "type=%d, "
      "size=%ld",
      std::strerror(errno),
      fd,
      m->header.ackid,
      m->header.type,
      (long int)m->header.size
    );
    blight_message_deref(m);
    return -errno;
  }
  *message = m;
  return m->header.size;
}
void
blight_message_deref(blight_message_t* message) {
  if (message->data != nullptr) {
    if (!message->header.size) {
      _WARN(
        "Freeing blight_message_t with a data pointer but a size "
        "of 0"
      );
    }
    delete[] message->data;
  }
  delete message;
}
}

struct ack_t {
  int fd;
  bool done;
  unsigned int ackid;
  uint32_t size = 0;
  blight_data_t data = nullptr;
  std::condition_variable condition;
  std::mutex mutex;
  ack_t(int fd, unsigned int ackid)
    : fd{fd}
    , done{false}
    , ackid{ackid} {}
  ~ack_t() {
    if (data != nullptr && size > 0) {
      delete[] data;
    }
  }
  bool wait(unsigned int timeout) {
    std::unique_lock lock(mutex);
    if (done) {
      return true;
    }
    if (timeout == 0) {
      condition.wait(lock, [this] { return done; });
      lock.unlock();
      return true;
    }
    bool res = condition.wait_for(lock, timeout * 1ms, [this] { return done; });
    lock.unlock();
    return res;
  }
  void notify_all() { condition.notify_all(); }
};

static std::shared_mutex ackQueuesMutex;
static std::map<int, moodycamel::ConcurrentQueue<std::shared_ptr<ack_t>>*>
  ackQueues;

bool
full_write(
  std::shared_ptr<RingSocket>& socket,
  blight_data_t buffer,
  size_t size
) {
  size_t total = 0;
  while (total < size) {
    int res = socket->write(buffer + total, size - total);
    if (res > 0) {
      total += res;
      continue;
    }
    if (total == 0 && errno != EAGAIN && errno != EINTR) {
      return false;
    }
    if (socket->poll(POLLOUT, 0) & POLLOUT) {
      continue;
    }
    return false;
  }
  return true;
}

extern "C" {
int
blight_send_message(
  int fd,
  BlightMessageType type,
  unsigned int ackid,
  uint32_t size,
  blight_data_t data,
  int timeout,
  blight_data_t* response
) {
  std::shared_ptr<RingSocket> socket = get_socket(fd, 0);
  if (socket == nullptr) {
    errno = EBADF;
    return -errno;
  }
  if (size && data == nullptr) {
    _WARN("[blight_send_message] Data missing when size is not zero");
    errno = EINVAL;
    return -errno;
  }
  int flags = fcntl(fd, F_GETFL);
  if (flags < 0) {
    return -errno;
  }
  socket->set_writable(true);
  bool do_ack;
  std::shared_ptr<ack_t> ack;
  {
    std::shared_lock lock(ackQueuesMutex);
    UNUSED(lock);
    do_ack = ackQueues.contains(fd) && should_ack(type);
    ack = std::make_shared<ack_t>(fd, ackid);
    if (do_ack) {
      ackQueues.at(fd)->enqueue(ack);
    } else {
      timeout = 0;
    }
  }
  if (!(flags & O_NONBLOCK)) {
    if (!(socket->poll(POLLOUT, 0) & POLLOUT)) {
      ack->done = true;
      errno = EPIPE;
      return -errno;
    }
  } else if (!(socket->poll(POLLOUT) & POLLOUT)) {
    ack->done = true;
    errno = EAGAIN;
    return -errno;
  }
  blight_header_t header{.type = type, .ackid = ackid, .size = size};
  if (!full_write(
        socket,
        reinterpret_cast<blight_data_t>(&header),
        sizeof(blight_header_t)
      )) {
    int e = errno;
    _WARN(
      "[blight_send_message] Failed to write connection message "
      "header: "
      "%s",
      std::strerror(e)
    );
    ack->done = true;
    errno = e;
    return -errno;
  }
  if (size) {
    if (!(socket->poll(POLLOUT, 0) & POLLOUT)) {
      errno = EPIPE;
      return -errno;
    }
    if (!full_write(socket, data, size)) {
      auto e = errno;
      _WARN(
        "[blight_send_message] Failed to write connection message "
        "data: %s",
        std::strerror(e)
      );
      ack->done = true;
      errno = e;
      return -errno;
    }
  }
  if (timeout < 0 || !do_ack) {
    return 0;
  }
  if (!ack->wait(timeout)) {
    ack->done = true;
    errno = ETIMEDOUT;
    return -errno;
  }
  if (response == nullptr) {
    _WARN(
      "[blight_send_message] Ignoring response data, no response pointer "
      "provided"
    )
    return 0;
  }
  *response = ack->data;
  ack->data = nullptr;
  return ack->size;
}
blight_buf_t*
blight_create_buffer(
  int x,
  int y,
  unsigned int width,
  unsigned int height,
  unsigned int stride,
  BlightImageFormat format,
  double scale
) {
  if (stride == 0 || width == 0 || height == 0) {
    errno = EOVERFLOW;
    return nullptr;
  }
  int fd = memfd_create(generate_uuid_v4().c_str(), MFD_ALLOW_SEALING);
  if (fd >= 0 && fd < 3) {
    // Someone is doing something funky with with stdin/stdout/stderr
    // Lets force the fd to be 3 or higher
    int oldfd = fd;
    fd = fcntl(fd, F_DUPFD_CLOEXEC, 3);
    int e = errno;
    close(oldfd);
    errno = e;
  }
  if (fd < 0) {
    return nullptr;
  }
  ssize_t size = stride * height;
  if (stride != 0 && size / stride != static_cast<ssize_t>(height)) {
    errno = EOVERFLOW;
    close(fd);
    return nullptr;
  }
  if (ftruncate(fd, size)) {
    int e = errno;
    close(fd);
    errno = e;
    return nullptr;
  }
  void* data =
    mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED_VALIDATE, fd, 0);
  if (data == MAP_FAILED || data == nullptr) {
    int e = errno;
    close(fd);
    errno = e;
    return nullptr;
  }
  return new blight_buf_t{
    .fd = fd,
    .x = x,
    .y = y,
    .width = width,
    .height = height,
    .stride = stride,
    .format = format,
    .scale = scale,
    .data = (blight_data_t)data
  };
}
void
blight_buffer_deref(blight_buf_t* buf) {
  if (buf == nullptr) {
    return;
  }
  if (buf->data != nullptr) {
    ssize_t size = buf->stride * buf->height;
    if (munmap(buf->data, size) != 0) {
      _WARN("Failed to unmap buffer: %s", std::strerror(errno));
    }
    buf->data = nullptr;
  }
  if (buf->fd >= 0) {
    close(buf->fd);
    buf->fd = -1;
  }
  delete buf;
}
blight_surface_id_t
blight_add_surface(blight_bus* bus, blight_buf_t* buf) {
  if (!blight_service_available(bus)) {
    errno = EAGAIN;
    return 0;
  }
  sd_bus_error error{SD_BUS_ERROR_NULL};
  sd_bus_message* message = nullptr;
  int res = sd_bus_call_method(
    bus,
    BLIGHT_SERVICE,
    "/",
    BLIGHT_INTERFACE,
    "addSurface",
    &error,
    &message,
    "hiiiiiid",
    buf->fd,
    buf->x,
    buf->y,
    buf->width,
    buf->height,
    buf->stride,
    buf->format,
    buf->scale
  );
  if (res < 0) {
    _WARN(
      "[blight_add_surface::sd_bus_call_method(...)] Error: %s",
      error_message(error, res)
    );
    if (message != nullptr) {
      sd_bus_message_unref(message);
    }
    sd_bus_error_free(&error);
    errno = -res;
    return 0;
  }
  blight_surface_id_t identifier;
  res = sd_bus_message_read(message, "q", &identifier);
  if (res < 0) {
    _WARN(
      "[blight_add_surface::sd_bus_message_read(...)] Error: %s",
      error_message(error, res)
    );
    if (message != nullptr) {
      sd_bus_message_unref(message);
    }
    sd_bus_error_free(&error);
    errno = -res;
    return 0;
  }
  return identifier;
}
blight_packet_repaint_t*
blight_cast_to_repaint_packet(blight_message_t* message) {
  if (message == nullptr || message->header.type != Repaint) {
    errno = EINVAL;
    return nullptr;
  }
  if (message->data == nullptr) {
    errno = ENODATA;
    return nullptr;
  }
  if (message->header.size != sizeof(blight_packet_repaint_t)) {
    errno = EMSGSIZE;
    return nullptr;
  }
  errno = 0;
  return (blight_packet_repaint_t*)message->data;
}
blight_packet_move_t*
blight_cast_to_move_packet(blight_message_t* message) {
  if (message == nullptr || message->header.type != Move) {
    errno = EINVAL;
    return nullptr;
  }
  if (message->data == nullptr) {
    errno = ENODATA;
    return nullptr;
  }
  if (message->header.size != sizeof(blight_packet_move_t)) {
    errno = EMSGSIZE;
    return nullptr;
  }
  errno = 0;
  return (blight_packet_move_t*)message->data;
}
blight_packet_surface_info_t*
blight_cast_to_surface_info_packet(blight_message_t* message) {
  if (message == nullptr || message->header.type != Info) {
    errno = EINVAL;
    return nullptr;
  }
  if (message->data == nullptr) {
    errno = ENODATA;
    return nullptr;
  }
  if (message->header.size != sizeof(blight_packet_surface_info_t)) {
    errno = EMSGSIZE;
    return nullptr;
  }
  errno = 0;
  return (blight_packet_surface_info_t*)message->data;
}
int
blight_event_from_buffer(
  blight_input_buffer_t* buf,
  struct input_event** event,
  bool blocking
) {
  if (buf == nullptr || buf->ringBuffer == nullptr) {
    return -EINVAL;
  }
  auto ringBuffer = static_cast<EvdevRingBuffer*>(buf->ringBuffer);
  auto maybe = blocking ? ringBuffer->wait_for_values() : ringBuffer->take();
  if (!maybe.has_value()) {
    return -EAGAIN;
  }
  *event = new input_event(maybe.value());
  return 0;
}
void
blight_event_free(struct input_event* event) {
  delete event;
}

void
blight_input_buffer_deref(blight_input_buffer_t* buf) {
  if (buf == nullptr) {
    return;
  }
  if (buf->ringBuffer != nullptr) {
    static_cast<EvdevRingBuffer*>(buf->ringBuffer)->interrupt();
    munmap(buf->ringBuffer, sizeof(EvdevRingBuffer));
    buf->ringBuffer = nullptr;
  }
  if (buf->fd >= 0) {
    close(buf->fd);
    buf->fd = -1;
  }
  delete buf;
}
}
struct surface_t {
  int fd;
  blight_surface_id_t identifier;
  blight_buf_t* buf;
};

void
draw(struct _fbg* fbg) {
  auto surface = static_cast<surface_t*>(fbg->user_context);
  assert(fbg->size == (ssize_t)(surface->buf->stride * surface->buf->height));
  memcpy(surface->buf->data, fbg->disp_buffer, fbg->size);
}
void
flip(struct _fbg* fbg) {
  auto surface = static_cast<surface_t*>(fbg->user_context);
  blight_surface_repaint(
    surface->fd,
    surface->identifier,
    0,
    0,
    surface->buf->width,
    surface->buf->height,
    BlightWaveformMode::UI,
    BlightContentType::Color,
    BlightUpdateMode::PartialUpdate
  );
}
void
deref(struct _fbg* fbg) {
  auto surface = static_cast<surface_t*>(fbg->user_context);
  blight_remove_surface(surface->fd, surface->identifier);
  blight_buffer_deref(surface->buf);
  delete surface;
}
extern "C" {
struct _fbg*
blight_surface_to_fbg(
  int fd,
  blight_surface_id_t identifier,
  blight_buf_t* buf
) {
  if (buf->format != Format_RGB32) {
    errno = EINVAL;
    return nullptr;
  }
  surface_t* surface =
    new surface_t{.fd = fd, .identifier = identifier, .buf = buf};
  _fbg* fbg = fbg_customSetup(
    buf->width,
    buf->height,
    4,
    true,
    true,
    reinterpret_cast<void*>(surface),
    draw,
    flip,
    nullptr,
    deref
  );
  return fbg;
}

int
blight_move_surface(
  int fd,
  blight_surface_id_t identifier,
  blight_buf_t* buf,
  int x,
  int y
) {
  blight_packet_move_t packet{.identifier = identifier, .x = x, .y = y};
  int res = blight_send_message(
    fd,
    BlightMessageType::Move,
    0,
    sizeof(blight_packet_move_t),
    (blight_data_t)&packet,
    -1,
    nullptr
  );
  if (res >= 0) {
    buf->x = x;
    buf->y = y;
  }
  return res;
}
}

void
connection_thread(
  int fd,
  std::atomic_bool* stop,
  std::mutex& mutex,
  std::condition_variable& condition
) {
  prctl(PR_SET_NAME, "BlightWorker\0", 0, 0, 0);
  cpu_set_t cpuset;
  CPU_ZERO(&cpuset);
  CPU_SET(0, &cpuset);
  int res = pthread_setaffinity_np(pthread_self(), sizeof(cpu_set_t), &cpuset);
  if (res != 0) {
    _WARN(
      "[connection_thread] Failed to set thread affinity: %s",
      std::strerror(res)
    );
  }
  std::vector<blight_message_t*> completed;
  std::map<unsigned int, std::shared_ptr<ack_t>> waiting;
  moodycamel::ConcurrentQueue<std::shared_ptr<ack_t>> queue;
  {
    std::lock_guard lock(ackQueuesMutex);
    UNUSED(lock);
    ackQueues[fd] = &queue;
  }
  int dfd = blight_dup(fd);
  if (dfd < 0) {
    _WARN("[connection_thread] Failed to dup fd: %s", std::strerror(errno));
    dfd = fd;
  } else {
    blight_service_attach(dfd);
  }
  {
    std::lock_guard lock(mutex);
    UNUSED(lock);
    condition.notify_all();
    // mutex and condition are no longer safe to access after this
  }
  while (!*stop) {
    std::shared_ptr<ack_t> ptr;
    while (queue.try_dequeue(ptr)) {
      waiting[ptr->ackid] = ptr;
    }
    if (!completed.empty()) {
      auto iter = completed.begin();
      // TODO add timeout to acks
      while (iter != completed.end()) {
        auto message = *iter;
        auto ackid = message->header.ackid;
        if (!waiting.contains(ackid)) {
          ++iter;
          continue;
        }
        auto& ack = waiting[ackid];
        assert(ack->data == nullptr);
        if (message->header.size) {
          assert(message->data != nullptr);
          ack->size = message->header.size;
          ack->data = message->data;
          // prevent double-free when message is dereferenced
          message->data = nullptr;
        } else {
          assert(message->data == nullptr);
        }
        {
          std::lock_guard<std::mutex> lock(ack->mutex);
          UNUSED(lock);
          ack->done = true;
        }
        ack->notify_all();
        iter = completed.erase(iter);
        blight_message_deref(message); // Free the message after use
        waiting.erase(ackid);
      }
    }
    auto iter = waiting.begin();
    while (iter != waiting.end()) {
      auto& ack = *iter;
      if (!ack->done) {
        iter++;
        continue;
      }
      iter = waiting.erase(iter);
    }
    blight_message_t* message;
    int res = blight_message_from_socket(dfd, &message);
    if (res < 0) {
      if (errno == EAGAIN) {
        continue;
      }
      _WARN(
        "[blight_start_connection_thread::connection_thread(...)] "
        "Error: %s",
        std::strerror(errno)
      );
      break;
    }
    switch (message->header.type) {
      case BlightMessageType::Ping: {
        int res = blight_send_message(
          fd,
          BlightMessageType::Ack,
          message->header.ackid,
          0,
          nullptr,
          -1,
          nullptr
        );
        if (res < 0) {
          _WARN("Failed to ack ping: %s", std::strerror(errno));
        }
        blight_message_deref(message);
        break;
      }
      case BlightMessageType::Ack: {
        completed.push_back(message);
        break;
      }
      case BlightMessageType::Delete: {
        // TODO expose to client that a surface was removed
        blight_message_deref(message);
        break;
      }
      default:
        _WARN("Unexpected message type: %d", message->header.type);
        blight_message_deref(message);
    }
  }
  blight_service_deref(dfd);
  {
    std::lock_guard lock(ackQueuesMutex);
    UNUSED(lock);
    ackQueues.erase(fd);
  }
}

extern "C" {
struct blight_thread_t {
  std::atomic_bool* stop;
  std::thread handle;
};

blight_thread_t*
blight_start_connection_thread(int fd) {
  std::shared_lock lock(ackQueuesMutex);
  if (ackQueues.contains(fd)) {
    errno = EINVAL;
    return nullptr;
  }
  auto stop = new std::atomic_bool{false};
  blight_thread_t* thread;
  {
    std::mutex mutex;
    std::unique_lock ulock(mutex);
    std::condition_variable condition;
    thread = new blight_thread_t{
      .stop = stop,
      .handle = std::thread(
        connection_thread, fd, stop, std::ref(mutex), std::ref(condition)
      )
    };
    lock.unlock(); // Allow ackQueuesMutex to be modified by thread
    condition.wait(ulock);
  }
  return thread;
}
int
blight_join_connection_thread(blight_thread_t* thread) {
  if (thread == nullptr) {
    errno = EINVAL;
    return -errno;
  }
  if (!thread->handle.joinable()) {
    errno = EBADFD;
    return -errno;
  }
  thread->handle.join();
  return 0;
}
int
blight_detach_connection_thread(blight_thread_t* thread) {
  if (thread == nullptr) {
    errno = EINVAL;
    return -errno;
  }
  thread->handle.detach();
  return 0;
}
int
blight_stop_connection_thread(struct blight_thread_t* thread) {
  if (thread == nullptr) {
    errno = EINVAL;
    return -errno;
  }
  *thread->stop = true;
  return 0;
}
int
blight_connection_thread_deref(blight_thread_t* thread) {
  int res = blight_stop_connection_thread(thread);
  if (res != 0) {
    return res;
  }
  res = blight_join_connection_thread(thread);
  if (res != 0) {
    return res;
  }
  delete thread->stop;
  delete thread;
  return 0;
}
int
blight_remove_surface(int fd, BlightProtocol::blight_surface_id_t identifier) {
  blight_data_t response = nullptr;
  int res = blight_send_message(
    fd,
    BlightMessageType::Delete,
    ackid++,
    sizeof(blight_surface_id_t),
    (blight_data_t)&identifier,
    0,
    &response
  );
  if (res < 0) {
    _WARN("[blight_remove_surface(...)] Error: %s", std::strerror(errno));
  }
  if (response != nullptr) {
    _WARN("[blight_remove_surface(...)] Surface delete returned data");
    delete[] response;
  }
  if (res > 0) {
    _WARN("[blight_remove_surface(...)] Invalid response size %d", res);
    errno = EBADMSG;
    return -errno;
  }
  return 0;
}
struct blight_surface_id_list_t {
  unsigned int count;
  blight_surface_id_t* data;
};
int
blight_list_surfaces(int fd, blight_surface_id_list_t** list) {
  blight_data_t response;
  int res = blight_send_message(fd, List, ackid++, 0, NULL, 0, &response);
  if (res < 0) {
    return res;
  }
  if (res % sizeof(blight_surface_id_t) != 0) {
    _WARN("[blight_list_surfaces(...)] Invalid response size %d", res);
    delete[] response;
    errno = EBADMSG;
    return -errno;
  }
  // TODO - validate that res can be evenly divided by blight_surface_id_t
  // and error if not
  *list = new blight_surface_id_list_t{
    .count = static_cast<unsigned int>(res / sizeof(blight_surface_id_t)),
    .data = reinterpret_cast<blight_surface_id_t*>(response)
  };
  return 0;
}
int
blight_surface_id_list_deref(blight_surface_id_list_t* list) {
  if (list == nullptr) {
    errno = EINVAL;
    return -errno;
  }
  if (list->data != nullptr) {
    delete[] list->data;
  }
  delete list;
  return 0;
}
unsigned int
blight_surface_id_list_count(blight_surface_id_list_t* list) {
  if (list == nullptr) {
    return 0;
  }
  return list->count;
}
blight_surface_id_t*
blight_surface_id_list_data(blight_surface_id_list_t* list) {
  if (list == nullptr) {
    return nullptr;
  }
  return list->data;
}
unsigned int
blight_surface_repaint(
  int fd,
  blight_surface_id_t identifier,
  int x,
  int y,
  unsigned int width,
  unsigned int height,
  BlightWaveformMode waveform,
  BlightContentType contenttype,
  BlightUpdateMode mode
) {
  unsigned int marker = ++_marker;
  if (marker == 0) {
    marker = _marker = 1;
  }
  blight_packet_repaint_t repaint{
    .x = x,
    .y = y,
    .width = width,
    .height = height,
    .waveform = waveform,
    .contenttype = contenttype,
    .mode = mode,
    .marker = marker,
    .identifier = identifier
  };
  int res = blight_send_message(
    fd,
    BlightMessageType::Repaint,
    0,
    sizeof(blight_packet_repaint_t),
    (blight_data_t)&repaint,
    -1,
    nullptr
  );
  if (res < 0) {
    _WARN(
      "[blight_surface_repaint::flip(...)] Error: %s", std::strerror(errno)
    );
    return 0;
  }
  return repaint.marker;
}
int
blight_raise(int fd, blight_surface_id_t identifier) {
  return blight_send_message(
    fd,
    BlightMessageType::Raise,
    0,
    sizeof(blight_surface_id_t),
    (blight_data_t)&identifier,
    -1,
    nullptr
  );
}
int
blight_lower(int fd, blight_surface_id_t identifier) {
  return blight_send_message(
    fd,
    BlightMessageType::Lower,
    0,
    sizeof(blight_surface_id_t),
    (blight_data_t)&identifier,
    -1,
    nullptr
  );
}
int
blight_focus(int fd) {
  return blight_send_message(
    fd, BlightMessageType::Focus, 0, 0, nullptr, -1, nullptr
  );
}
int
blight_ghost_control(int fd, BlightGhostControlMode mode) {
  return blight_send_message(
    fd,
    BlightMessageType::GhostControl,
    0,
    sizeof(BlightGhostControlMode),
    (blight_data_t)&mode,
    -1,
    nullptr
  );
}
bool
blight_is_valid_header(const blight_header_t header) {
  return is_valid_header(header);
}
}
