#include "test_duplexringsocket.h"

#include <cstring>
#include <string>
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

DECLARE_TEST(test_DuplexRingSocket)
