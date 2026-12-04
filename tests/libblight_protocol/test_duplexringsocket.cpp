#include "test_duplexringsocket.h"

#include <chrono>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <libblight/debug.h>
#include <libblight_protocol/ringsocket.h>

using namespace BlightProtocol;

test_DuplexRingSocket::test_DuplexRingSocket() {}

test_DuplexRingSocket::~test_DuplexRingSocket() {}

void
test_DuplexRingSocket::test_create_and_handle() {
  auto socket = DuplexRingSocket::create(true, PacketSize::Small);
  QVERIFY2(socket != nullptr, strerror(errno));
  int fd = socket->handle();
  QVERIFY2(fd >= 0, std::to_string(fd).c_str());
  QVERIFY2(socket->close() != -1, strerror(errno));
  QCOMPARE(socket->handle(), -1);
}

void
test_DuplexRingSocket::test_from_memory() {
  auto socket0 = DuplexRingSocket::create(true, PacketSize::Small);
  auto socket1 =
    DuplexRingSocket::fromMemory(socket0->handle(), true, PacketSize::Small);

  QVERIFY2(socket0 != nullptr, strerror(errno));
  QVERIFY2(socket1 != nullptr, strerror(errno));

  int fd = socket0->handle();
  QVERIFY2(fd >= 0, std::to_string(fd).c_str());
  fd = socket1->handle();
  QVERIFY2(fd >= 0, std::to_string(fd).c_str());

  QVERIFY2(socket0->close() != -1, strerror(errno));
  QVERIFY2(socket1->close() != -1, strerror(errno));

  QCOMPARE(socket0->handle(), -1);
  QCOMPARE(socket1->handle(), -1);
}

void
test_DuplexRingSocket::test_operator_access() {
  auto socket = DuplexRingSocket::create(true, PacketSize::Small);
  QVERIFY2(socket != nullptr, strerror(errno));
  QVERIFY_THROWS_NO_EXCEPTION((*socket)[0]);
  QVERIFY_THROWS_NO_EXCEPTION((*socket)[1]);
}

void
test_DuplexRingSocket::test_write_read_round_trip() {
  auto socket = DuplexRingSocket::create(true, PacketSize::Small);
  QVERIFY2(socket != nullptr, strerror(errno));

  std::string data = "hello socket";

  int fd = socket->get(0)->handle();
  QVERIFY2(fd >= 0, std::to_string(fd).c_str());

  socket->get(0)->set_writable(true);
  ssize_t written = socket->get(0)->write(data.data(), data.size());
  QVERIFY2(written == (ssize_t)data.size(), std::to_string(written).c_str());

  std::string back(data.size(), '\0');
  socket->get(0)->set_writable(false);
  ssize_t read = socket->get(0)->read(back.data(), back.size());
  QVERIFY2(read == (ssize_t)back.size(), std::to_string(read).c_str());
  QCOMPARE(back, data);
}

void
test_DuplexRingSocket::test_bidirectional_communication() {
  auto socket = DuplexRingSocket::create(true, PacketSize::Small);
  QVERIFY2(socket != nullptr, strerror(errno));

  std::string data = "bidirectional";

  int fd = socket->get(0)->handle();
  QVERIFY2(fd >= 0, std::to_string(fd).c_str());
  fd = socket->get(1)->handle();
  QVERIFY2(fd >= 0, std::to_string(fd).c_str());

  socket->get(0)->set_writable(true);
  ssize_t written = socket->get(0)->write(data.data(), data.size());
  QVERIFY2(written == (ssize_t)data.size(), std::to_string(written).c_str());

  socket->get(0)->set_writable(false);
  std::string back(data.size(), '\0');
  ssize_t read = socket->get(0)->read(back.data(), back.size());
  QCOMPARE(read, (ssize_t)back.size());
  QCOMPARE(back, data);

  socket->get(1)->set_writable(true);
  written = socket->get(1)->write(data.data(), data.size());
  QCOMPARE(written, (ssize_t)data.size());
  socket->get(1)->set_writable(false);
  read = socket->get(1)->read(back.data(), back.size());
  QCOMPARE(read, (ssize_t)back.size());
  QCOMPARE(back, data);
}

void
test_DuplexRingSocket::test_index_out_of_range() {
  auto socket = DuplexRingSocket::create(true, PacketSize::Small);
  QVERIFY2(socket != nullptr, strerror(errno));
  QVERIFY_THROWS_EXCEPTION(std::out_of_range, socket->operator[](2));
}

std::pair<std::optional<std::pair<double, double>>, std::optional<std::string>>
test_DuplexRingSocket::run_speed_test(PacketSize size, size_t data_size) {
  constexpr int test_duration_ms = 1000;
  const char* name = [size] {
    switch (size) {
      case PacketSize::Small:
        return "Small";
      case PacketSize::Medium:
        return "Medium";
      case PacketSize::Large:
        return "Large";
    }
    return "Unknown";
  }();
  std::vector<char> write_data(data_size);
  for (size_t i = 0; i < data_size; i++) {
    write_data[i] = static_cast<char>(i % 256);
  }
  size_t sp_bytes = ([&]() -> size_t {
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) {
      return static_cast<size_t>(-1);
    }
    int flags = fcntl(sv[0], F_GETFL, 0);
    fcntl(sv[0], F_SETFL, flags | O_NONBLOCK);
    fcntl(sv[1], F_SETFL, flags | O_NONBLOCK);
    std::atomic<bool> stop{false};
    std::atomic<size_t> total_read{0};
    auto writer = std::thread([sv, &write_data, &stop] {
      while (!stop.load()) {
        ssize_t n = write(sv[1], write_data.data(), write_data.size());
        if (n <= 0) {
          if (n < 0 && errno == EAGAIN) {
            continue;
          }
          stop.store(true);
          break;
        }
      }
      close(sv[1]);
    });
    sched_param sp_param{};
    sp_param.sched_priority = sched_get_priority_max(SCHED_FIFO);
    pthread_setschedparam(writer.native_handle(), SCHED_FIFO, &sp_param);
    std::vector<char> read_buf(data_size);
    auto reader = std::thread([sv, &stop, &read_buf, &total_read] {
      while (true) {
        ssize_t n = read(sv[0], read_buf.data(), read_buf.size());
        if (n > 0) {
          total_read += n;
          continue;
        }
        if (n == 0) {
          break;
        }
        if (errno != EAGAIN) {
          break;
        }
      }
    });
    pthread_setschedparam(reader.native_handle(), SCHED_FIFO, &sp_param);
    std::this_thread::sleep_for(std::chrono::milliseconds(test_duration_ms));
    size_t bytes = total_read.load();
    stop.store(true);
    writer.join();
    close(sv[1]);
    close(sv[0]);
    reader.join();
    return bytes;
  })();
  if (sp_bytes == static_cast<size_t>(-1)) {
    return {
      std::optional<std::pair<double, double>>{},
      std::optional<std::string>{"socketpair failed"}
    };
  }
  size_t rs_bytes = ([&]() -> size_t {
    auto socket0 = DuplexRingSocket::create(false, size);
    if (socket0 == nullptr) {
      return static_cast<size_t>(-1);
    }
    auto socket1 = DuplexRingSocket::fromMemory(socket0->handle(), false, size);
    if (socket1 == nullptr) {
      return static_cast<size_t>(-1);
    }
    std::atomic<bool> stop{false};
    std::atomic<size_t> total_read{0};
    auto writer = std::thread([socket0, &write_data, &stop] {
      socket0->get(0)->set_writable(true);
      while (!stop.load()) {
        ssize_t n =
          socket0->get(0)->write(write_data.data(), write_data.size());
        if (n <= 0) {
          if (n < 0 && errno == EAGAIN) {
            continue;
          }
          stop.store(true);
          break;
        }
      }
      socket0->get(0)->set_writable(false);
    });
    sched_param sp_param{};
    sp_param.sched_priority = sched_get_priority_max(SCHED_FIFO);
    pthread_setschedparam(writer.native_handle(), SCHED_FIFO, &sp_param);
    std::vector<char> read_buf(data_size);
    auto reader = std::thread([socket1, &stop, &read_buf, &total_read] {
      socket1->get(0)->set_writable(false);
      while (true) {
        ssize_t n = socket1->get(0)->read(read_buf.data(), read_buf.size());
        if (n > 0) {
          total_read += n;
          continue;
        }
        if (n == 0) {
          break;
        }
        if (errno != EAGAIN) {
          break;
        }
      }
    });
    pthread_setschedparam(reader.native_handle(), SCHED_FIFO, &sp_param);
    std::this_thread::sleep_for(std::chrono::milliseconds(test_duration_ms));
    size_t bytes = total_read.load();
    stop.store(true);
    writer.join();
    socket0->close();
    socket1->close();
    reader.join();
    return bytes;
  })();
  if (rs_bytes == static_cast<size_t>(-1)) {
    return {
      std::optional<std::pair<double, double>>{},
      std::optional<std::string>{"duplexring failed"}
    };
  }
  auto to_human = [](size_t bytes, int duration_ms) -> std::string {
    double bps = (bytes * 1000.0) / duration_ms;
    char buf[64];
    if (bps >= 1024 * 1024 * 1024) {
      snprintf(buf, sizeof(buf), "%.2f GB/s", bps / (1024.0 * 1024.0 * 1024.0));
    } else if (bps >= 1024 * 1024) {
      snprintf(buf, sizeof(buf), "%.2f MB/s", bps / (1024.0 * 1024.0));
    } else if (bps >= 1024) {
      snprintf(buf, sizeof(buf), "%.2f KB/s", bps / 1024.0);
    } else {
      snprintf(buf, sizeof(buf), "%.2f B/s", bps);
    }
    return std::string(buf);
  };
  fprintf(
    stderr,
    "%s Packet (%zu bytes):\n  socketpair=%s\n  duplexring=%s\n",
    name,
    data_size,
    to_human(sp_bytes, test_duration_ms).c_str(),
    to_human(rs_bytes, test_duration_ms).c_str()
  );

  return {
    std::pair<double, double>(rs_bytes, sp_bytes), std::optional<std::string>{}
  };
}

#define RUN_SPEED_TEST(PACKET_SIZE_NAME, PACKET_SIZE_VALUE)                    \
  {                                                                            \
    if (std::getenv("PERFORMANCE_DEBUG") == nullptr) {                         \
      QSKIP("Speed tests skipped");                                            \
    }                                                                          \
    auto max = Packet<PACKET_SIZE_VALUE>::MAX_DATA;                            \
    auto [maybe, err] = run_speed_test(PacketSize::PACKET_SIZE_NAME, max);     \
    QVERIFY2(!err.has_value(), err.has_value() ? err.value().c_str() : "");    \
    QVERIFY(maybe.has_value());                                                \
    auto [rs_avg, sp_avg] = maybe.value();                                     \
    QVERIFY2(                                                                  \
      rs_avg >= sp_avg,                                                        \
      QString("%1 %2 Packet: duplexring %3 vs socketpair %4")                  \
        .arg(#PACKET_SIZE_NAME)                                                \
        .arg(max)                                                              \
        .arg(rs_avg)                                                           \
        .arg(sp_avg)                                                           \
        .toStdString()                                                         \
        .c_str()                                                               \
    );                                                                         \
  }

void
test_DuplexRingSocket::test_duplexringsocket_vs_socketpair_speed_small() {
  RUN_SPEED_TEST(Small, 256);
}

void
test_DuplexRingSocket::test_duplexringsocket_vs_socketpair_speed_medium() {
  RUN_SPEED_TEST(Medium, 1024);
}

void
test_DuplexRingSocket::test_duplexringsocket_vs_socketpair_speed_large() {
  RUN_SPEED_TEST(Large, 4096);
}

DECLARE_TEST(test_DuplexRingSocket)
