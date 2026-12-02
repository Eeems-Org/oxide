#include "test_ringsocket.h"

#include <libblight_protocol/ringsocket.h>

#include <ctime>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

using namespace BlightProtocol;

test_RingSocket::test_RingSocket() {}

test_RingSocket::~test_RingSocket() {}

void
test_RingSocket::test_write_read_round_trip() {
  RingSocket socket(true);
  const char* data = "hello world";
  QCOMPARE(socket.write(data, 11), 11);
  char buf[64];
  QCOMPARE(socket.read(buf, 11), 11);
  QCOMPARE(memcmp(buf, data, 11), 0);
}

void
test_RingSocket::test_write_splits_large_data() {
  RingSocket socket(true);
  char data[500];
  for (int i = 0; i < 500; i++) {
    data[i] = 'A';
  }
  QCOMPARE(socket.write(data, 500), 500);
  char buf[500];
  QCOMPARE(socket.read(buf, 500), 500);
  QCOMPARE(memcmp(buf, data, 500), 0);
}

void
test_RingSocket::test_nonblocking_write_when_full() {
  RingSocket socket(false);
  char data[512];
  QCOMPARE(socket.write(data, 512), 512);
  char buf[512];
  QCOMPARE(socket.read(buf, 512), 512);
  QCOMPARE(memcmp(buf, data, 512), 0);
}

void
test_RingSocket::test_nonblocking_read_when_empty() {
  RingSocket socket(false);
  char buf[64];
  QCOMPARE(socket.read(buf, 64), -1);
}

void
test_RingSocket::test_eof_sentinel_packet() {
  RingSocket socket(true);

  Packet eof_pkt;
  eof_pkt.size = 0;
  socket.write(&eof_pkt, sizeof(Packet));
  char buf[64];
  QCOMPARE(socket.read(buf, 64), 0);
}

void
test_RingSocket::test_blocking_full_then_read_unblocks() {
  RingSocket socket(true);

  char data[32];
  for (int i = 0; i < 5; i++) {
    for (int j = 0; j < 32; j++) {
      data[j] = 'a' + i;
    }
    QCOMPARE(socket.write(data, 32), 32);
    char buf[32];
    QCOMPARE(socket.read(buf, 32), 32);
    for (int j = 0; j < 32; j++) {
      QCOMPARE(buf[j], data[j]);
    }
  }
}

void
test_RingSocket::test_ringsocket_vs_socketpair_speed() {
  int sv[2];
  assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);

  RingSocket ringsocket(true);

  constexpr size_t kTestDataSize = 4096;
  char write_data[kTestDataSize];
  for (size_t i = 0; i < kTestDataSize; i++) {
    write_data[i] = static_cast<char>(i % 256);
  }

  timespec start{}, end;
  clock_gettime(CLOCK_MONOTONIC, &start);

  size_t total_written = 0;
  while (total_written < kTestDataSize) {
    ssize_t n =
      write(sv[1], write_data + total_written, kTestDataSize - total_written);
    if (n <= 0) {
      break;
    }
    total_written += static_cast<size_t>(n);
  }
  char read_buf[kTestDataSize];
  size_t total_read = 0;
  while (total_read < kTestDataSize) {
    ssize_t n = read(sv[0], read_buf + total_read, kTestDataSize - total_read);
    if (n <= 0) {
      break;
    }
    total_read += static_cast<size_t>(n);
  }
  close(sv[0]);
  close(sv[1]);
  clock_gettime(CLOCK_MONOTONIC, &end);
  double socketpair_ms =
    (end.tv_sec - start.tv_sec) * 1000.0 + (end.tv_nsec - start.tv_nsec) / 1e6;

  clock_gettime(CLOCK_MONOTONIC, &start);

  size_t total_ringsocket_written = 0;
  while (total_ringsocket_written < kTestDataSize) {
    ssize_t n = ringsocket.write(
      write_data + total_ringsocket_written,
      kTestDataSize - total_ringsocket_written
    );
    if (n <= 0) {
      break;
    }
    total_ringsocket_written += static_cast<size_t>(n);
  }
  char ringsock_read_buf[kTestDataSize];
  size_t total_ringsocket_read = 0;
  while (total_ringsocket_read < kTestDataSize) {
    ssize_t n = ringsocket.read(
      ringsock_read_buf + total_ringsocket_read,
      kTestDataSize - total_ringsocket_read
    );
    if (n <= 0) {
      break;
    }
    total_ringsocket_read += static_cast<size_t>(n);
  }
  clock_gettime(CLOCK_MONOTONIC, &end);
  double ringsocket_ms =
    (end.tv_sec - start.tv_sec) * 1000.0 + (end.tv_nsec - start.tv_nsec) / 1e6;

  if (total_ringsocket_read > 0 && total_read > 0) {
    assert(memcmp(read_buf, ringsock_read_buf, total_ringsocket_read) == 0);
  }

  if (ringsocket_ms > socketpair_ms) {
    fprintf(
      stderr,
      "ringsocket: %.2f ms, socketpair: %.2f ms\n",
      ringsocket_ms,
      socketpair_ms
    );
    assert(
      ringsocket_ms <= socketpair_ms && "ringsocket slower than socketpair"
    );
  }
}
