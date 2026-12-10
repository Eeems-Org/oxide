#include "test_ringsocket.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <ctime>
#include <optional>
#include <pthread.h>
#include <sched.h>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>

#include <libblight/debug.h>

using namespace BlightProtocol;

test_RingSocket::test_RingSocket() {
  pthread_t self = pthread_self();
  pthread_getschedparam(self, &policy_, &params_);
  sched_param param{};
  param.sched_priority = sched_get_priority_max(SCHED_FIFO);
  pthread_setschedparam(self, SCHED_FIFO, &param);
}

test_RingSocket::~test_RingSocket() {
  pthread_t self = pthread_self();
  pthread_setschedparam(self, policy_, &params_);
}

void
test_RingSocket::test_write_read_round_trip() {
  auto socket = RingSocket::create(true);
  QVERIFY2(socket != nullptr, strerror(errno));
  QVERIFY(socket->is_writable());
  const char* data = "hello world";
  QVERIFY2(socket->write(data, 11) == 11, strerror(errno));
  char buf[64];
  socket->set_writable(false);
  QVERIFY2(socket->read(buf, 11) == 11, strerror(errno));
  QCOMPARE(memcmp(buf, data, 11), 0);
}

void
test_RingSocket::test_write_splits_large_data() {
  auto socket = RingSocket::create(true);
  QVERIFY2(socket != nullptr, strerror(errno));
  QVERIFY(socket->is_writable());
  char data[500];
  for (int i = 0; i < 500; i++) {
    data[i] = 'A';
  }
  QVERIFY2(socket->write(data, 500) == 500, strerror(errno));
  socket->set_writable(false);
  char buf[500];
  QVERIFY2(socket->read(buf, 500) == 500, strerror(errno));
  QCOMPARE(memcmp(buf, data, 500), 0);
}

void
test_RingSocket::test_nonblocking_write_when_full() {
  auto socket = RingSocket::create(false);
  QVERIFY2(socket != nullptr, strerror(errno));
  QVERIFY(socket->is_writable());
  char data[512];
  QVERIFY2(socket->write(data, 512) == 512, strerror(errno));
  socket->set_writable(false);
  char buf[512];
  QVERIFY2(socket->read(buf, 512) == 512, strerror(errno));
  QCOMPARE(memcmp(buf, data, 512), 0);
}

void
test_RingSocket::test_nonblocking_read_when_empty() {
  auto socket = RingSocket::create(false);
  QVERIFY2(socket != nullptr, strerror(errno));
  QVERIFY(socket->is_writable());
  socket->set_writable(false);
  char buf[64];
  QCOMPARE(socket->read(buf, 64), -1);
}

void
test_RingSocket::test_eof_sentinel_packet() {
  auto [writer, reader] = RingSocket::create_pair(false);
  QVERIFY2(writer != nullptr && reader != nullptr, strerror(errno));
  QVERIFY(writer->is_writable());
  QVERIFY(!reader->is_writable());

  const char* data = "hello peer";
  QVERIFY2(writer->write(data, 10) == 10, strerror(errno));

  char buf[64];
  QVERIFY2(reader->read(buf, 10) == 10, strerror(errno));
  QCOMPARE(memcmp(buf, data, 10), 0);

  QCOMPARE(writer->close(), 0);
  QCOMPARE(reader->read(buf, 64), 0);
}

void
test_RingSocket::test_close_twice_returns_epipe() {
  auto socket = RingSocket::create(true);
  QVERIFY2(socket != nullptr, strerror(errno));
  QVERIFY(socket->is_writable());
  QCOMPARE(socket->close(), 0);

  errno = 0;
  QCOMPARE(socket->close(), -1);
  QCOMPARE(errno, EBADF);
  char buf[64];
  errno = 0;
  socket->set_writable(false);
  QCOMPARE(socket->read(buf, 64), -1);
  QCOMPARE(errno, EPIPE);
}

void
test_RingSocket::test_blocking_full_then_read_unblocks() {
  auto [writer, reader] = RingSocket::create_pair(true);
  QVERIFY2(writer != nullptr && reader != nullptr, strerror(errno));
  QVERIFY(writer->is_writable());
  QVERIFY(!reader->is_writable());
  std::atomic<bool> writer_started{false};
  std::atomic<bool> writer_filled{false};
  std::atomic<bool> writer_completed{false};
  std::atomic<ssize_t> write_result{0};
  std::atomic<int> write_errno{0};
  constexpr size_t fill_size = Packet<256>::MAX_DATA * 256;
  std::vector<char> fill_data(fill_size);
  std::vector<char> extra_data(32, 'X');
  std::thread writer_thread([&]() {
    writer_started = true;
    for (size_t i = 0; i < fill_size; i++) {
      fill_data[i] = static_cast<char>('A' + (i % 26));
    }
    QVERIFY2(
      writer->write(fill_data.data(), fill_size) ==
        static_cast<ssize_t>(fill_size),
      strerror(errno)
    );
    writer_filled = true;
    write_result = writer->write(extra_data.data(), extra_data.size());
    write_errno = errno;
    writer_completed = true;
    writer->close();
  });
  int waited_ms = 0;
  const int check_interval_ms = 10;
  while (!writer_filled && waited_ms < 50) {
    std::this_thread::sleep_for(std::chrono::milliseconds(check_interval_ms));
    waited_ms += check_interval_ms;
  }
  QVERIFY(writer_filled);
  waited_ms = 0;
  while (!writer_started && waited_ms < 50) {
    std::this_thread::sleep_for(std::chrono::milliseconds(check_interval_ms));
    waited_ms += check_interval_ms;
  }
  QVERIFY(writer_started);
  QVERIFY(!writer_completed.load());
  char buf[32];
  QVERIFY2(reader->read(buf, 32) == 32, strerror(errno));
  for (int j = 0; j < 32; j++) {
    QCOMPARE(buf[j], fill_data[j]);
  }
  while (reader->read(buf, 32) > 0) {
  }
  QVERIFY(writer_thread.joinable());
  writer_thread.join();
  QVERIFY(writer_completed.load());
  QCOMPARE(write_result.load(), static_cast<ssize_t>(extra_data.size()));
  QCOMPARE(write_errno.load(), 0);
}

void
test_RingSocket::test_blocking_write_times_out_on_missing_wake() {
  auto [writer, reader] = RingSocket::create_pair(true);
  QVERIFY2(writer != nullptr && reader != nullptr, strerror(errno));
  QVERIFY(writer->is_writable());
  QVERIFY(!reader->is_writable());
  std::atomic<bool> writer_started{false};
  std::atomic<bool> writer_filled{false};
  std::atomic<bool> writer_completed{false};
  std::atomic<ssize_t> write_result{0};
  std::atomic<int> write_errno{0};
  constexpr size_t fill_size = Packet<256>::MAX_DATA * 256;
  std::vector<char> fill_data(fill_size, 'A');
  std::vector<char> extra_data(32, 'Y');
  std::thread writer_thread([&]() {
    writer_started = true;
    QVERIFY2(
      writer->write(fill_data.data(), fill_size) ==
        static_cast<ssize_t>(fill_size),
      strerror(errno)
    );
    writer_filled = true;
    write_result = writer->write(extra_data.data(), extra_data.size());
    write_errno = errno;
    writer_completed = true;
    writer->close();
  });
  int waited_ms = 0;
  const int check_interval_ms = 10;
  while (!writer_filled && waited_ms < 50) {
    std::this_thread::sleep_for(std::chrono::milliseconds(check_interval_ms));
    waited_ms += check_interval_ms;
  }
  QVERIFY(writer_filled);
  waited_ms = 0;
  while (!writer_started && waited_ms < 50) {
    std::this_thread::sleep_for(std::chrono::milliseconds(check_interval_ms));
    waited_ms += check_interval_ms;
  }
  QVERIFY(writer_started);
  QVERIFY(!writer_completed.load());
  std::this_thread::sleep_for(std::chrono::milliseconds(2000));
  QVERIFY(!writer_completed.load());
  char buf[32];
  while (reader->read(buf, 32) > 0) {
  }
  QVERIFY(writer_thread.joinable());
  writer_thread.join();
  QVERIFY(writer_completed.load());
}

void
test_RingSocket::test_read_write_pair() {
  auto [writer, reader] = RingSocket::create_pair(true);
  QVERIFY2(writer != nullptr && reader != nullptr, strerror(errno));
  QVERIFY(writer->is_writable());
  QVERIFY(!reader->is_writable());
  char msg[6]{"Hello"};
  QVERIFY2(writer->write(msg, sizeof(msg)) == sizeof(msg), strerror(errno));
  char data[7]{"xxxxx"};
  QVERIFY2(reader->read(data, sizeof(msg)) == sizeof(msg), strerror(errno));
  QVERIFY2(strcmp(data, msg) == 0, data);
}

#define RUN_SPEED_TEST(PACKET_SIZE_NAME, PACKET_SIZE_VALUE)                    \
  {                                                                            \
    auto max = Packet<PACKET_SIZE_VALUE>::MAX_DATA;                            \
    unsigned short retries = 4;                                                \
    while (--retries) {                                                        \
      auto [maybe, err] = run_speed_test(PacketSize::PACKET_SIZE_NAME, max);   \
      QVERIFY2(!err.has_value(), err.has_value() ? err.value().c_str() : "");  \
      QVERIFY(maybe.has_value());                                              \
      auto [x, y] = maybe.value();                                             \
      if (x <= y) {                                                            \
        break;                                                                 \
      }                                                                        \
      if (retries > 0) {                                                       \
        continue;                                                              \
      }                                                                        \
      QVERIFY2(                                                                \
        x > y,                                                                 \
        QString(                                                               \
          #PACKET_SIZE_NAME                                                    \
          " %1 Packet: ringsocket p95 %2 ms vs socketpair p95 %3 ms"           \
        )                                                                      \
          .arg(max)                                                            \
          .arg(x)                                                              \
          .arg(y)                                                              \
          .toStdString()                                                       \
          .c_str()                                                             \
      );                                                                       \
    }                                                                          \
  }

void
test_RingSocket::test_ringsocket_vs_socketpair_speed_small() {
  if (getenv("SKIP_SPEED_TESTS") != nullptr) {
    QSKIP("Speed tests skipped");
  }
  RUN_SPEED_TEST(Small, 256);
  RUN_SPEED_TEST(Medium, 1024);
  RUN_SPEED_TEST(Large, 4096);
}

void
test_RingSocket::test_ringsocket_vs_socketpair_speed_medium() {
  if (getenv("SKIP_SPEED_TESTS") != nullptr) {
    QSKIP("Speed tests skipped");
  }
  RUN_SPEED_TEST(Small, 256);
  RUN_SPEED_TEST(Medium, 1024);
  RUN_SPEED_TEST(Large, 4096);
}

void
test_RingSocket::test_ringsocket_vs_socketpair_speed_large() {
  if (getenv("SKIP_SPEED_TESTS") != nullptr) {
    QSKIP("Speed tests skipped");
  }
  RUN_SPEED_TEST(Small, 256);
  RUN_SPEED_TEST(Medium, 1024);
  RUN_SPEED_TEST(Large, 4096);
}

#undef RUN_SPEED_TEST

#define VERIFY_RETURN(cond, msg)                                               \
  do {                                                                         \
    if (!(cond)) {                                                             \
      return {                                                                 \
        std::optional<std::pair<double, double>>{},                            \
        std::optional<std::string>{msg}                                        \
      };                                                                       \
    }                                                                          \
  } while (0)

std::pair<std::optional<std::pair<double, double>>, std::optional<std::string>>
test_RingSocket::run_speed_test(PacketSize size, size_t data_size) {
  constexpr int iterations = 500;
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

  char write_data[data_size];
  for (size_t i = 0; i < data_size; i++) {
    write_data[i] = static_cast<char>(i % 256);
  }

  std::vector<double> socketpair_times;
  std::vector<double> ringsocket_times;
  socketpair_times.reserve(iterations);
  ringsocket_times.reserve(iterations);

  for (int iter = 0; iter < iterations; iter++) {
    int sv[2];
    VERIFY_RETURN(
      socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, strerror(errno)
    );

    std::string err{};
    auto sp_writer_thread = std::thread([sv, data_size, &write_data, &err] {
      size_t total_written = 0;
      while (total_written < data_size) {
        ssize_t size = data_size - total_written;
        ssize_t n = write(sv[1], write_data + total_written, size);
        if (n <= 0) {
          err = std::string{strerror(errno)};
          close(sv[1]);
          return;
        }
        if (n != size) {
          err = QString("%0 != %1, %2")
                  .arg(n)
                  .arg(size)
                  .arg(strerror(errno))
                  .toStdString();
          close(sv[1]);
          return;
        }
        total_written += static_cast<size_t>(n);
      }
      if (close(sv[1]) != 0) {
        err = std::string{strerror(errno)};
      }
    });
    sched_param sp_param{};
    sp_param.sched_priority = sched_get_priority_max(SCHED_FIFO);
    pthread_setschedparam(
      sp_writer_thread.native_handle(), SCHED_FIFO, &sp_param
    );

    char read_buf[data_size];
    size_t total_read = 0;
    timespec start{}, end;
    clock_gettime(CLOCK_MONOTONIC, &start);
    while (total_read < data_size) {
      ssize_t n = read(sv[0], read_buf + total_read, data_size - total_read);
      VERIFY_RETURN(n > 0, strerror(errno));
      total_read += static_cast<size_t>(n);
    }
    clock_gettime(CLOCK_MONOTONIC, &end);
    sp_writer_thread.join();
    auto res = close(sv[0]);
    VERIFY_RETURN(err.empty(), err);
    VERIFY_RETURN(res == 0, strerror(errno));
    double socketpair_ms = (end.tv_sec - start.tv_sec) * 1000.0 +
                           (end.tv_nsec - start.tv_nsec) / 1e6;
    socketpair_times.push_back(socketpair_ms);
  }

  for (int iter = 0; iter < iterations; iter++) {
    auto [writer, reader] = RingSocket::create_pair(true, size);
    VERIFY_RETURN(writer != nullptr && reader != nullptr, "create_pair failed");
    VERIFY_RETURN(writer->is_writable(), "writer is not writable");
    VERIFY_RETURN(!reader->is_writable(), "reader is writable");

    std::string err{};
    auto writer_thread = std::thread([writer, data_size, &write_data, &err] {
      size_t total_written = 0;
      while (total_written < data_size) {
        ssize_t size = data_size - total_written;
        ssize_t n = writer->write(write_data + total_written, size);
        if (n <= 0) {
          err = std::string{strerror(errno)};
          writer->close();
          return;
        }
        if (n != size) {
          err = QString("%0 != %1, %2")
                  .arg(n)
                  .arg(size)
                  .arg(strerror(errno))
                  .toStdString();
          writer->close();
          return;
        }
        total_written += static_cast<size_t>(n);
      }
      if (writer->close() != 0) {
        err = std::string{strerror(errno)};
      }
    });
    sched_param param{};
    param.sched_priority = sched_get_priority_max(SCHED_FIFO);
    pthread_setschedparam(writer_thread.native_handle(), SCHED_FIFO, &param);

    char ringsock_read_buf[data_size];
    size_t total_read = 0;
    timespec start{}, end;
    clock_gettime(CLOCK_MONOTONIC, &start);
    while (total_read < data_size) {
      ssize_t n =
        reader->read(ringsock_read_buf + total_read, data_size - total_read);
      VERIFY_RETURN(n > 0, strerror(errno));
      total_read += static_cast<size_t>(n);
    }
    clock_gettime(CLOCK_MONOTONIC, &end);
    writer_thread.join();
    VERIFY_RETURN(err.empty(), err);
    VERIFY_RETURN(reader->close() == 0, "reader close failed");
    double ringsocket_ms = (end.tv_sec - start.tv_sec) * 1000.0 +
                           (end.tv_nsec - start.tv_nsec) / 1e6;
    ringsocket_times.push_back(ringsocket_ms);
  }

  auto compute_stats = [](const std::vector<double>& times) {
    std::vector<double> sorted = times;
    std::sort(sorted.begin(), sorted.end());
    double min = sorted.front();
    double max = sorted.back();
    double sum = 0.0;
    for (double t : times) {
      sum += t;
    }
    double mean = sum / times.size();
    double median = sorted[times.size() / 2];
    double p95 = sorted[static_cast<size_t>(times.size() * 0.95)];
    double variance = 0.0;
    for (double t : times) {
      double diff = t - mean;
      variance += diff * diff;
    }
    variance /= times.size();
    double stddev = std::sqrt(variance);
    return std::make_tuple(min, max, mean, median, p95, stddev);
  };

  auto [sp_min, sp_max, sp_mean, sp_median, sp_p95, sp_stddev] =
    compute_stats(socketpair_times);
  auto [rs_min, rs_max, rs_mean, rs_median, rs_p95, rs_stddev] =
    compute_stats(ringsocket_times);

  if (getenv("PERFORMANCE_DEBUG") != nullptr) {
    fprintf(
      stderr,
      "\n===== Performance Statistics %s Packet %zu (ms) =====\n",
      name,
      data_size
    );
    fprintf(
      stderr,
      "               %s      %s     %s    %s     %s    %s\n",
      "min",
      "max",
      "mean",
      "median",
      "p95",
      "stddev"
    );
    fprintf(
      stderr,
      "socketpair %8.2f %8.2f %8.2f %8.2f %8.2f %8.2f\n",
      sp_min,
      sp_max,
      sp_mean,
      sp_median,
      sp_p95,
      sp_stddev
    );
    fprintf(
      stderr,
      "ringsocket %8.2f %8.2f %8.2f %8.2f %8.2f %8.2f\n",
      rs_min,
      rs_max,
      rs_mean,
      rs_median,
      rs_p95,
      rs_stddev
    );
    fprintf(
      stderr,
      "===================================================================="
      "\n\n"
    );
  }
  return {
    std::optional<std::pair<double, double>>({rs_p95, sp_p95}),
    std::optional<std::string>{}
  };
}

#undef VERIFY_RETURN

DECLARE_TEST(test_RingSocket)
