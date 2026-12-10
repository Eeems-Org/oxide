#include "test_socket.h"

#include <libblight/socket.h>
#include <libblight/types.h>

#include <sys/socket.h>
#include <unistd.h>

#include <cstring>

test_Socket::test_Socket() {}
test_Socket::~test_Socket() {}

namespace {
  bool pair(int fds[2]) {
    return socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0;
  }
  void close_pair(int fds[2]) {
    close(fds[0]);
    close(fds[1]);
  }
}

void
test_Socket::test_recv() {
  int fds[2];
  QVERIFY(pair(fds));
  static char msg[] = "hello socket";
  QVERIFY(
    Blight::send_blocking(
      fds[0], reinterpret_cast<Blight::data_t>(msg), sizeof(msg)
    )
  );
  auto maybe = Blight::recv(fds[1], sizeof(msg));
  QVERIFY(maybe.has_value());
  QVERIFY(memcmp(maybe.value(), msg, sizeof(msg)) == 0);
  delete[] maybe.value();
  QVERIFY(!Blight::recv(fds[1], sizeof(msg), 1, 0).has_value());
  close_pair(fds);
}

void
test_Socket::test_recv_blocking() {
  int fds[2];
  QVERIFY(pair(fds));
  static char msg[] = "blocking hello";
  QVERIFY(
    Blight::send_blocking(
      fds[0], reinterpret_cast<Blight::data_t>(msg), sizeof(msg)
    )
  );
  auto maybe = Blight::recv_blocking(fds[1], sizeof(msg));
  QVERIFY(maybe.has_value());
  QVERIFY(memcmp(maybe.value(), msg, sizeof(msg)) == 0);
  delete[] maybe.value();
  close_pair(fds);
}

void
test_Socket::test_send_blocking() {
  int fds[2];
  QVERIFY(pair(fds));
  static char msg[] = "send me back";
  QVERIFY(
    Blight::send_blocking(
      fds[0], reinterpret_cast<Blight::data_t>(msg), sizeof(msg)
    )
  );
  auto maybe = Blight::recv_blocking(fds[1], sizeof(msg));
  QVERIFY(maybe.has_value());
  QVERIFY(memcmp(maybe.value(), msg, sizeof(msg)) == 0);
  delete[] maybe.value();
  close_pair(fds);
}

void
test_Socket::test_wait_for_send() {
  int fds[2];
  QVERIFY(pair(fds));
  QVERIFY(Blight::wait_for_send(fds[0], -1));
  close_pair(fds);
}

void
test_Socket::test_wait_for_read() {
  int fds[2];
  QVERIFY(pair(fds));
  QVERIFY(!Blight::wait_for_read(fds[1], 0));
  static char msg[] = "ready to read";
  QVERIFY(
    Blight::send_blocking(
      fds[0], reinterpret_cast<Blight::data_t>(msg), sizeof(msg)
    )
  );
  QVERIFY(Blight::wait_for_read(fds[1], -1));
  close_pair(fds);
}

DECLARE_TEST(test_Socket)
