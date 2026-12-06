#include "test_connection.h"

#include <libblight/connection.h>
#include <libblight/debug.h>
#include <libblight_protocol/ringsocket.h>

#include <fcntl.h>
#include <thread>

test_Connection::test_Connection() {}
test_Connection::~test_Connection() {}

void
test_Connection::test_surfaces_data_parsing() {
  auto socket = BlightProtocol::DuplexRingSocket::create(
    true, BlightProtocol::PacketSize::Small
  );
  QVERIFY(socket != nullptr);

  int fd = socket->handle();
  int flags = fcntl(fd, F_GETFL);
  QVERIFY(flags >= 0);
  QVERIFY(fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0);

  std::vector<Blight::surface_id_t> surfaces;
  std::thread thread([fd, &surfaces]() {
    surfaces = Blight::Connection(fd).surfaces();
  });

  auto server = socket->get(0);
  server->set_writable(false);
  auto client = socket->get(1);
  client->set_writable(true);

  BlightProtocol::blight_header_t req;
  QVERIFY(server->read(&req, sizeof(req)) == (int)sizeof(req));
  QCOMPARE(req.type, (uint16_t)BlightProtocol::BlightMessageType::List);
  QCOMPARE(req.size, 0);

  Blight::surface_id_t expected[] = {1, 1000, 65535};
  BlightProtocol::blight_header_t resp{
    .type = BlightProtocol::BlightMessageType::Ack,
    .ackid = req.ackid,
    .size = (uint32_t)sizeof(expected)
  };
  QVERIFY(client->write(&resp, sizeof(resp)) == (int)sizeof(resp));
  QVERIFY(client->write(expected, sizeof(expected)) == (int)sizeof(expected));

  thread.join();

  QCOMPARE(surfaces.size(), 3);
  QCOMPARE(surfaces[0], 1);
  QCOMPARE(surfaces[1], 1000);
  QCOMPARE(surfaces[2], 65535);
}

DECLARE_TEST(test_Connection)
