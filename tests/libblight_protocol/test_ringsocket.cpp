#include "test_ringsocket.h"

#include <cstring>
#include <libblight_protocol/ringsocket.h>

#include <algorithm>
#include <cmath>
#include <ctime>
#include <sys/socket.h>
#include <sys/un.h>
#include <thread>
#include <tuple>
#include <unistd.h>
#include <vector>

using namespace BlightProtocol;

test_RingSocket::test_RingSocket() {}

test_RingSocket::~test_RingSocket() {}

void
test_RingSocket::test_write_read_round_trip() {
  auto socket = RingSocket::create(true);
  const char* data = "hello world";
  QCOMPARE(socket->write(data, 11), 11);
  char buf[64];
  QCOMPARE(socket->read(buf, 11), 11);
  QCOMPARE(memcmp(buf, data, 11), 0);
}

void
test_RingSocket::test_write_splits_large_data() {
  auto socket = RingSocket::create(true);
  char data[500];
  for (int i = 0; i < 500; i++) {
    data[i] = 'A';
  }
  QCOMPARE(socket->write(data, 500), 500);
  char buf[500];
  QCOMPARE(socket->read(buf, 500), 500);
  QCOMPARE(memcmp(buf, data, 500), 0);
}

void
test_RingSocket::test_nonblocking_write_when_full() {
  auto socket = RingSocket::create(false);
  char data[512];
  QCOMPARE(socket->write(data, 512), 512);
  char buf[512];
  QCOMPARE(socket->read(buf, 512), 512);
  QCOMPARE(memcmp(buf, data, 512), 0);
}

void
test_RingSocket::test_nonblocking_read_when_empty() {
  auto socket = RingSocket::create(false);
  char buf[64];
  QCOMPARE(socket->read(buf, 64), -1);
}

void
test_RingSocket::test_eof_sentinel_packet() {
  auto [writer, reader] = RingSocket::create_pair(false);

  const char* data = "hello peer";
  QCOMPARE(writer->write(data, 10), 10);

  char buf[64];
  QCOMPARE(reader->read(buf, 10), 10);
  QCOMPARE(memcmp(buf, data, 10), 0);

  QCOMPARE(writer->close(), 0);
  QCOMPARE(reader->read(buf, 64), 0);
}

void
test_RingSocket::test_close_twice_returns_ebadf() {
  auto socket = RingSocket::create(true);

  QCOMPARE(socket->close(), 0);
  errno = 0;
  QCOMPARE(socket->close(), -1);
  QCOMPARE(errno, EBADF);
  char buf[64];
  errno = 0;
  QCOMPARE(socket->read(buf, 64), -1);
  QCOMPARE(errno, EBADF);
}

void
test_RingSocket::test_blocking_full_then_read_unblocks() {
  auto socket = RingSocket::create(true);

  char data[32];
  for (int i = 0; i < 5; i++) {
    for (int j = 0; j < 32; j++) {
      data[j] = 'a' + i;
    }
    QCOMPARE(socket->write(data, 32), 32);
    char buf[32];
    QCOMPARE(socket->read(buf, 32), 32);
    for (int j = 0; j < 32; j++) {
      QCOMPARE(buf[j], data[j]);
    }
  }
}

void
test_RingSocket::test_read_write_pair() {
  auto [writer, reader] = RingSocket::create_pair(true);
  QVERIFY(writer != nullptr);
  QVERIFY(reader != nullptr);
  char msg[6]{"Hello"};
  QVERIFY(writer->write(msg, sizeof(msg)) == sizeof(msg));
  char data[7]{"xxxxx"};
  reader->read(data, sizeof(msg));
  QVERIFY2(strcmp(data, msg) == 0, data);
}

void
test_RingSocket::test_ringsocket_vs_socketpair_speed() {
  constexpr int kIterations = 100;
  constexpr size_t kTestDataSize = 255;

  char write_data[kTestDataSize];
  for (size_t i = 0; i < kTestDataSize; i++) {
    write_data[i] = static_cast<char>(i % 256);
  }

  std::vector<double> socketpair_times;
  std::vector<double> ringsocket_times;
  socketpair_times.reserve(kIterations);
  ringsocket_times.reserve(kIterations);

  for (int iter = 0; iter < kIterations; iter++) {
    int sv[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);

    auto sp_writer_thread = std::thread([sv, kTestDataSize, write_data] {
      size_t total_written = 0;
      while (total_written < kTestDataSize) {
        ssize_t size = kTestDataSize - total_written;
        ssize_t n = write(sv[1], write_data + total_written, size);
        if (n < 0) {
          QVERIFY2(false, strerror(errno));
        }
        QVERIFY2(
          n == size,
          QString("%0 != %1, %2")
            .arg(n)
            .arg(size)
            .arg(strerror(errno))
            .toStdString()
            .c_str()
        );
        total_written += static_cast<size_t>(n);
      }
      close(sv[1]);
    });

    char read_buf[kTestDataSize];
    size_t total_read = 0;
    timespec start{}, end;
    clock_gettime(CLOCK_MONOTONIC, &start);
    while (total_read < kTestDataSize) {
      ssize_t n =
        read(sv[0], read_buf + total_read, kTestDataSize - total_read);
      if (n <= 0) {
        break;
      }
      total_read += static_cast<size_t>(n);
    }
    clock_gettime(CLOCK_MONOTONIC, &end);
    sp_writer_thread.join();
    close(sv[0]);
    double socketpair_ms = (end.tv_sec - start.tv_sec) * 1000.0 +
                           (end.tv_nsec - start.tv_nsec) / 1e6;
    socketpair_times.push_back(socketpair_ms);
  }
  for (int iter = 0; iter < kIterations; iter++) {
    auto [writer, reader] = RingSocket::create_pair(true);
    QVERIFY(writer != nullptr);
    QVERIFY(reader != nullptr);

    auto writer_thread = std::thread([writer, kTestDataSize, write_data] {
      size_t total_written = 0;
      while (total_written < kTestDataSize) {
        ssize_t size = kTestDataSize - total_written;
        ssize_t n = writer->write(write_data + total_written, size);
        if (n < 0) {
          QVERIFY2(false, strerror(errno));
        }
        QVERIFY2(
          n == size,
          QString("%0 != %1, %2")
            .arg(n)
            .arg(size)
            .arg(strerror(errno))
            .toStdString()
            .c_str()
        );
        total_written += static_cast<size_t>(n);
      }
      writer->close();
    });

    char ringsock_read_buf[kTestDataSize];
    size_t total_read = 0;
    timespec start{}, end;
    clock_gettime(CLOCK_MONOTONIC, &start);
    while (total_read < kTestDataSize) {
      ssize_t n = reader->read(
        ringsock_read_buf + total_read, kTestDataSize - total_read
      );
      if (n <= 0) {
        break;
      }
      total_read += static_cast<size_t>(n);
    }
    clock_gettime(CLOCK_MONOTONIC, &end);
    writer_thread.join();
    reader->close();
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
    double variance = 0.0;
    for (double t : times) {
      double diff = t - mean;
      variance += diff * diff;
    }
    variance /= times.size();
    double stddev = std::sqrt(variance);
    return std::make_tuple(min, max, mean, median, stddev);
  };

  auto [sp_min, sp_max, sp_mean, sp_median, sp_stddev] =
    compute_stats(socketpair_times);
  auto [rs_min, rs_max, rs_mean, rs_median, rs_stddev] =
    compute_stats(ringsocket_times);

  fprintf(stderr, "\n=== Performance Statistics (ms) ===\n");
  fprintf(
    stderr,
    "               %s      %s     %s    %s    %s\n",
    "min",
    "max",
    "mean",
    "median",
    "stddev"
  );
  fprintf(
    stderr,
    "socketpair %8.2f %8.2f %8.2f %8.2f %8.2f\n",
    sp_min,
    sp_max,
    sp_mean,
    sp_median,
    sp_stddev
  );
  fprintf(
    stderr,
    "ringsocket %8.2f %8.2f %8.2f %8.2f %8.2f\n",
    rs_min,
    rs_max,
    rs_mean,
    rs_median,
    rs_stddev
  );
  fprintf(stderr, "ratio (rs/sp) %8.2f%%\n", (rs_mean / sp_mean) * 100.0);
  fprintf(stderr, "==================================\n\n");

  QVERIFY2(
    rs_mean <= sp_mean * 1.1,
    QString("ringsocket mean %0 ms vs socketpair %1 ms (ratio: %2)")
      .arg(rs_mean)
      .arg(sp_mean)
      .arg((rs_mean / sp_mean) * 100.0)
      .toStdString()
      .c_str()
  );
}
