#include <libblight.h>
#include <libblight/dbus.h>
#include <libblight/debug.h>

#include <QCoreApplication>
#include <QDebug>
#include <QProcess>
#include <QThread>
#include <QTimer>

#include <cstring>
#include <map>
#include <mutex>
#include <sys/mman.h>

#include "autotest.h"
#include "test.h"

static std::mutex socketsMutex;
static std::map<int, std::shared_ptr<BlightProtocol::DuplexRingSocket>> sockets;

extern "C" BlightProtocol::blight_input_buffer_t*
create_test_input_buffer() {
  size_t ringSize = sizeof(BlightProtocol::EvdevRingBuffer);
  void* mem = mmap(
    NULL, ringSize, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0
  );
  if (mem == MAP_FAILED) {
    return NULL;
  }
  auto [fd, rb] = BlightProtocol::EvdevRingBuffer::createSharedMemory(false);
  close(fd);
  struct input_event ev;
  std::memset(&ev, 0, sizeof(ev));
  ev.type = EV_KEY;
  ev.code = 42;
  ev.value = 1;
  rb->insert(ev);
  auto buf = new BlightProtocol::blight_input_buffer_t();
  buf->device = 0;
  buf->fd = -1;
  buf->ringBuffer = rb;
  return buf;
}

extern "C" int
create_test_connection_fd() {
  auto socket = BlightProtocol::DuplexRingSocket::create(
    true, BlightProtocol::PacketSize::Small
  );
  if (!socket) {
    return -1;
  }
  int fd = socket->handle();
  blight_service_attach(fd);
  socket->get(1)->set_writable(true);
  {
    std::lock_guard<std::mutex> lock(socketsMutex);
    sockets[fd] = socket;
  }
  return fd;
}

extern "C" int
test_ring_socket_write(int fd, const void* data, size_t size) {
  std::shared_ptr<BlightProtocol::DuplexRingSocket> socket;
  {
    std::lock_guard<std::mutex> lock(socketsMutex);
    if (!sockets.contains(fd)) {
      return -1;
    }
    socket = sockets[fd];
  }
  return socket->get(1)->write(data, size);
}

extern "C" void
test_ring_socket_close(int fd) {
  std::lock_guard<std::mutex> lock(socketsMutex);
  sockets.erase(fd);
  blight_service_deref(fd);
}

int
wait_for_service(QProcess* blight, QCoreApplication* app) {
  qDebug() << "Checking to see if blight is running...";
  std::unique_ptr<Blight::DBus> dbus = std::make_unique<Blight::DBus>(
#ifdef EPAPER
    true
#else
    false
#endif
  );
  if (!dbus->has_service(BLIGHT_SERVICE)) {
    if (getenv("DEBUG") != nullptr) {
      blight->setProcessChannelMode(QProcess::ForwardedChannels);
    }
    blight->start("blight", QStringList());
    qDebug() << "Waiting for blight to start...";
    if (!blight->waitForStarted()) {
      qDebug() << "Failed to start: " << blight->exitCode();
      return 1;
    }
    qDebug() << "Waiting for blight dbus service...";
    while (!dbus->has_service(BLIGHT_SERVICE)) {
      app->processEvents(QEventLoop::AllEvents, 1000);
      if (blight->state() == QProcess::NotRunning) {
        qDebug() << "Blight failed to start:" << blight->exitCode();
        return blight->exitCode() || 1;
      }
    }
  }
  return 0;
}

int
run_c_tests(QCoreApplication* app) {
  QProcess blight;
  int res = wait_for_service(&blight, app);
  if (res) {
    return res;
  }
  res = test_c();
  if (blight.state() != QProcess::NotRunning) {
    qDebug() << "Waiting for blight to stop...";
    blight.kill();
    blight.waitForFinished();
  }
  return res;
}

int
main(int argc, char* argv[]) {
  QThread::currentThread()->setObjectName("main");
  QCoreApplication app(argc, argv);
  app.setAttribute(Qt::AA_Use96Dpi, true);
  if (getenv("DEBUG") != nullptr) {
    set_blight_debug_level(7);
  }
  QTimer::singleShot(0, [&app, &argc, &argv] {
    int res = 0;
    if (getenv("SKIP_C_TESTS") == nullptr) {
      res = run_c_tests(&app);
    }
    res += AutoTest::run(argc, argv);
    app.exit(res);
  });
  return app.exec();
}
