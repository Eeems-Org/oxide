#include "test_duplexringbuffer.h"

#include <cstdint>
#include <cstring>
#include <pthread.h>
#include <sched.h>
#include <stdexcept>
#include <unistd.h>

#include <libblight/debug.h>
#include <libblight_protocol/ringbuffer.h>

using namespace BlightProtocol;

test_DuplexRingBuffer::test_DuplexRingBuffer() {}

test_DuplexRingBuffer::~test_DuplexRingBuffer() {}

void
test_DuplexRingBuffer::test_create_duplex() {
  auto [fd, duplex] = DuplexRingBuffer<uint8_t, 256>::createSharedMemory(false);
  QVERIFY2(fd >= 0, strerror(errno));
  QVERIFY2(duplex != nullptr, strerror(errno));

  auto& buffer0 = (*duplex)[0];
  auto& buffer1 = (*duplex)[1];

  QCOMPARE(buffer0.empty(), true);
  QCOMPARE(buffer1.empty(), true);

  close(fd);
  delete duplex;
}

void
test_DuplexRingBuffer::test_write_read_round_trip_buffer0() {
  auto [fd, duplex] = DuplexRingBuffer<uint8_t, 256>::createSharedMemory(false);
  QVERIFY2(fd >= 0, strerror(errno));
  QVERIFY2(duplex != nullptr, strerror(errno));

  auto& buffer0 = (*duplex)[0];

  const char* data = "hello buffer0";
  size_t len = strlen(data);

  for (size_t i = 0; i < len; ++i) {
    buffer0.insert(static_cast<uint8_t>(data[i]));
  }

  for (size_t i = 0; i < len; ++i) {
    auto opt = buffer0.take();
    QVERIFY(opt.has_value());
    QCOMPARE(*opt, static_cast<uint8_t>(data[i]));
  }

  close(fd);
  delete duplex;
}

void
test_DuplexRingBuffer::test_write_read_round_trip_buffer1() {
  auto [fd, duplex] = DuplexRingBuffer<uint8_t, 256>::createSharedMemory(false);
  QVERIFY2(fd >= 0, strerror(errno));
  QVERIFY2(duplex != nullptr, strerror(errno));

  auto& buffer1 = (*duplex)[1];

  const char* data = "hello buffer1";
  size_t len = strlen(data);

  for (size_t i = 0; i < len; ++i) {
    buffer1.insert(static_cast<uint8_t>(data[i]));
  }

  for (size_t i = 0; i < len; ++i) {
    auto opt = buffer1.take();
    QVERIFY(opt.has_value());
    QCOMPARE(*opt, static_cast<uint8_t>(data[i]));
  }

  close(fd);
  delete duplex;
}

void
test_DuplexRingBuffer::test_bidirectional_communication() {
  auto [fd, duplex] = DuplexRingBuffer<uint8_t, 256>::createSharedMemory(false);
  QVERIFY2(fd >= 0, strerror(errno));
  QVERIFY2(duplex != nullptr, strerror(errno));

  auto& buffer0 = (*duplex)[0];
  auto& buffer1 = (*duplex)[1];

  const char* msgA = "A to B";
  size_t lenA = strlen(msgA);
  for (size_t i = 0; i < lenA; ++i) {
    buffer0.insert(static_cast<uint8_t>(msgA[i]));
  }

  const char* msgB = "B to A";
  size_t lenB = strlen(msgB);
  for (size_t i = 0; i < lenB; ++i) {
    buffer1.insert(static_cast<uint8_t>(msgB[i]));
  }

  for (size_t i = 0; i < lenB; ++i) {
    auto opt = buffer1.take();
    QVERIFY(opt.has_value());
    QCOMPARE(*opt, static_cast<uint8_t>(msgB[i]));
  }

  for (size_t i = 0; i < lenA; ++i) {
    auto opt = buffer0.take();
    QVERIFY(opt.has_value());
    QCOMPARE(*opt, static_cast<uint8_t>(msgA[i]));
  }

  close(fd);
  delete duplex;
}

void
test_DuplexRingBuffer::test_operator_access() {
  auto [fd, duplex] = DuplexRingBuffer<uint8_t, 256>::createSharedMemory(false);
  QVERIFY2(fd >= 0, strerror(errno));
  QVERIFY2(duplex != nullptr, strerror(errno));

  auto& buffer0 = (*duplex)[0];
  auto& buffer1 = (*duplex)[1];

  uint8_t data = 42;
  buffer0.insert(data);
  QCOMPARE(buffer0.empty(), false);
  QCOMPARE(buffer1.empty(), true);

  const auto& constDuplex = *duplex;
  QCOMPARE(constDuplex[0].empty(), false);
  QCOMPARE(constDuplex[1].empty(), true);

  bool threw = false;
  try {
    (*duplex)[2];
  } catch (const std::out_of_range&) {
    threw = true;
  }
  QVERIFY(threw);

  threw = false;
  try {
    constDuplex[2];
  } catch (const std::out_of_range&) {
    threw = true;
  }
  QVERIFY(threw);

  close(fd);
  delete duplex;
}

void
test_DuplexRingBuffer::test_from_shared_memory() {
  auto [fd, duplex1] =
    DuplexRingBuffer<uint8_t, 256>::createSharedMemory(false);
  QVERIFY2(fd >= 0, strerror(errno));
  QVERIFY2(duplex1 != nullptr, strerror(errno));

  auto& b0 = (*duplex1)[0];
  auto& b1 = (*duplex1)[1];

  const char* data0 = "test";
  const char* data1 = "data";
  for (size_t i = 0; i < 4; ++i) {
    b0.insert(static_cast<uint8_t>(data0[i]));
    b1.insert(static_cast<uint8_t>(data1[i]));
  }

  auto* duplex2 = DuplexRingBuffer<uint8_t, 256>::fromSharedMemory(fd);
  QVERIFY2(duplex2 != nullptr, strerror(errno));

  auto& b0_2 = (*duplex2)[0];
  auto& b1_2 = (*duplex2)[1];

  for (size_t i = 0; i < 4; ++i) {
    auto opt = b0_2.take();
    QVERIFY(opt.has_value());
    QCOMPARE(*opt, static_cast<uint8_t>(data0[i]));
  }

  for (size_t i = 0; i < 4; ++i) {
    auto opt = b1_2.take();
    QVERIFY(opt.has_value());
    QCOMPARE(*opt, static_cast<uint8_t>(data1[i]));
  }

  close(fd);
  delete duplex1;
  delete duplex2;
}

void
test_DuplexRingBuffer::test_is_full() {
  auto [fd, duplex] = DuplexRingBuffer<uint8_t, 256>::createSharedMemory(false);
  QVERIFY2(fd >= 0, strerror(errno));
  QVERIFY2(duplex != nullptr, strerror(errno));

  auto& buffer0 = (*duplex)[0];
  auto& buffer1 = (*duplex)[1];

  for (size_t i = 0; i < 256; ++i) {
    buffer0.insert(static_cast<uint8_t>(i));
  }
  QVERIFY(buffer0.full());

  QVERIFY(!buffer1.full());

  close(fd);
  delete duplex;
}

void
test_DuplexRingBuffer::test_close_sentinel() {
  auto [fd, duplex] = DuplexRingBuffer<uint8_t, 256>::createSharedMemory(false);
  QVERIFY2(fd >= 0, strerror(errno));
  QVERIFY2(duplex != nullptr, strerror(errno));

  auto& buffer0 = (*duplex)[0];

  auto opt = buffer0.take();
  QVERIFY(!opt.has_value());

  close(fd);
  delete duplex;
}

DECLARE_TEST(test_DuplexRingBuffer)
