#include "test_segmentedringbuffer.h"
#include "segmentedringbuffer.h"

#include <algorithm>
#include <cstring>
#include <vector>

namespace {

  std::vector<uint8_t> makePattern(size_t count) {
    std::vector<uint8_t> data(count);
    for (size_t i = 0; i < count; i++) {
      data[i] = static_cast<uint8_t>(i & 0xFF);
    }
    return data;
  }

}

void
TestSegmentedRingBuffer::testWrapFromSlot255ToSlot0() {
  SegmentedRingBuffer buffer;
  const size_t fill =
    SegmentedRingBuffer::MAX_BYTES - SegmentedRingBuffer::SEGMENT_SIZE;

  std::vector<uint8_t> first = makePattern(fill);
  QVERIFY(buffer.write(first.data(), first.size()));
  QCOMPARE(buffer.room(), SegmentedRingBuffer::SEGMENT_SIZE);
  QCOMPARE(buffer.segment_count(), SegmentedRingBuffer::SLOT_COUNT - 1);

  std::vector<uint8_t> drained(fill);
  QCOMPARE(buffer.read(drained.data(), drained.size()), fill);
  QVERIFY(std::equal(first.begin(), first.end(), drained.begin()));
  QCOMPARE(buffer.segment_count(), static_cast<size_t>(1));

  std::vector<uint8_t> second = makePattern(SegmentedRingBuffer::SEGMENT_SIZE);
  QVERIFY(buffer.write(second.data(), second.size()));

  std::vector<uint8_t> out(SegmentedRingBuffer::SEGMENT_SIZE);
  QCOMPARE(
    buffer.read(out.data(), out.size()), SegmentedRingBuffer::SEGMENT_SIZE
  );
  QVERIFY(std::equal(second.begin(), second.end(), out.begin()));
}

void
TestSegmentedRingBuffer::testBoundarySpanningWrite() {
  SegmentedRingBuffer buffer;
  const size_t size = SegmentedRingBuffer::SEGMENT_SIZE + 1000;

  std::vector<uint8_t> frame = makePattern(size);
  QVERIFY(buffer.write(frame.data(), frame.size()));

  QCOMPARE(buffer.segment_count(), static_cast<size_t>(2));

  std::vector<uint8_t> out(size);
  QCOMPARE(buffer.read(out.data(), out.size()), size);
  QVERIFY(std::equal(frame.begin(), frame.end(), out.begin()));
}

void
TestSegmentedRingBuffer::testCapRefusesOverCapacityWrite() {
  SegmentedRingBuffer buffer;

  std::vector<uint8_t> frame = makePattern(SegmentedRingBuffer::MAX_BYTES);
  QVERIFY(buffer.write(frame.data(), frame.size()));
  QCOMPARE(buffer.room(), static_cast<size_t>(0));
  QCOMPARE(buffer.segment_count(), SegmentedRingBuffer::SLOT_COUNT);

  std::vector<uint8_t> extra = makePattern(1);
  QVERIFY(!buffer.write(extra.data(), extra.size()));
  QCOMPARE(buffer.room(), static_cast<size_t>(0));

  std::vector<uint8_t> huge(SegmentedRingBuffer::MAX_BYTES + 1);
  QVERIFY(!buffer.write(huge.data(), huge.size()));

  SegmentedRingBuffer fresh;
  std::vector<uint8_t> exact = makePattern(SegmentedRingBuffer::MAX_BYTES);
  QVERIFY(fresh.write(exact.data(), exact.size()));
  QCOMPARE(fresh.room(), static_cast<size_t>(0));

  std::vector<uint8_t> out(SegmentedRingBuffer::MAX_BYTES);
  QCOMPARE(buffer.read(out.data(), out.size()), SegmentedRingBuffer::MAX_BYTES);
  QVERIFY(std::equal(frame.begin(), frame.end(), out.begin()));
}

void
TestSegmentedRingBuffer::testLazyAllocation() {
  SegmentedRingBuffer buffer;
  QCOMPARE(buffer.segment_count(), static_cast<size_t>(0));
  QCOMPARE(buffer.room(), SegmentedRingBuffer::MAX_BYTES);

  const size_t size = 1024;
  std::vector<uint8_t> frame = makePattern(size);
  QVERIFY(buffer.write(frame.data(), frame.size()));

  QCOMPARE(buffer.segment_count(), static_cast<size_t>(1));
  QCOMPARE(buffer.room(), SegmentedRingBuffer::MAX_BYTES - size);

  for (int i = 0; i < 200; i++) {
    QVERIFY(buffer.write(frame.data(), frame.size()));
  }
  QVERIFY(buffer.segment_count() <= SegmentedRingBuffer::SLOT_COUNT);
  QVERIFY(buffer.room() > 0);
}

void
TestSegmentedRingBuffer::testReclamationReturnsSegmentToPool() {
  SegmentedRingBuffer buffer;
  const size_t fill = SegmentedRingBuffer::SEGMENT_SIZE * 2;

  std::vector<uint8_t> frame = makePattern(fill);
  QVERIFY(buffer.write(frame.data(), frame.size()));
  QCOMPARE(buffer.segment_count(), static_cast<size_t>(2));

  std::vector<uint8_t> drained(fill);
  QCOMPARE(buffer.read(drained.data(), drained.size()), fill);
  QCOMPARE(buffer.free_count(), static_cast<size_t>(1));
  QCOMPARE(buffer.segment_count(), static_cast<size_t>(1));

  std::vector<uint8_t> pad = makePattern(SegmentedRingBuffer::SEGMENT_SIZE);
  QVERIFY(buffer.write(pad.data(), pad.size()));
  QCOMPARE(buffer.free_count(), static_cast<size_t>(0));
  QCOMPARE(buffer.segment_count(), static_cast<size_t>(2));

  std::vector<uint8_t> out(SegmentedRingBuffer::SEGMENT_SIZE);
  QCOMPARE(
    buffer.read(out.data(), out.size()), SegmentedRingBuffer::SEGMENT_SIZE
  );
  QVERIFY(std::equal(pad.begin(), pad.end(), out.begin()));
}

void
TestSegmentedRingBuffer::testReclamationRequiresOvershoot() {
  SegmentedRingBuffer buffer;
  const size_t size = SegmentedRingBuffer::SEGMENT_SIZE;

  std::vector<uint8_t> frame = makePattern(size);
  QVERIFY(buffer.write(frame.data(), frame.size()));

  std::vector<uint8_t> out(size);
  QCOMPARE(buffer.read(out.data(), out.size()), size);
  QVERIFY(std::equal(frame.begin(), frame.end(), out.begin()));

  QCOMPARE(buffer.free_count(), static_cast<size_t>(0));
  QCOMPARE(buffer.segment_count(), static_cast<size_t>(1));
}

void
TestSegmentedRingBuffer::testZeroSizeAndOverSizeRejected() {
  SegmentedRingBuffer buffer;

  const uint8_t zero = 0;
  QVERIFY(!buffer.write(&zero, 0));
  QCOMPARE(buffer.room(), SegmentedRingBuffer::MAX_BYTES);
  QCOMPARE(buffer.segment_count(), static_cast<size_t>(0));

  std::vector<uint8_t> huge(SegmentedRingBuffer::MAX_BYTES + 1);
  QVERIFY(!buffer.write(huge.data(), huge.size()));
  QCOMPARE(buffer.room(), SegmentedRingBuffer::MAX_BYTES);
  QCOMPARE(buffer.segment_count(), static_cast<size_t>(0));

  std::vector<uint8_t> frame = makePattern(64);
  QVERIFY(buffer.write(frame.data(), frame.size()));
  std::vector<uint8_t> out(64);
  QCOMPARE(buffer.read(out.data(), 0), static_cast<size_t>(0));
  QVERIFY(!buffer.read(out.data(), SegmentedRingBuffer::MAX_BYTES + 1));
  QCOMPARE(buffer.read(out.data(), out.size()), frame.size());
  QVERIFY(std::equal(frame.begin(), frame.end(), out.begin()));
}

void
TestSegmentedRingBuffer::testEmptyBufferReadsZero() {
  SegmentedRingBuffer buffer;
  QVERIFY(buffer.empty());

  std::vector<uint8_t> out(SegmentedRingBuffer::SEGMENT_SIZE);
  QCOMPARE(buffer.read(out.data(), out.size()), static_cast<size_t>(0));
  QCOMPARE(buffer.segment_count(), static_cast<size_t>(0));
  QCOMPARE(buffer.free_count(), static_cast<size_t>(0));
  QCOMPARE(buffer.room(), SegmentedRingBuffer::MAX_BYTES);
}

void
TestSegmentedRingBuffer::testInterruptStopsReads() {
  SegmentedRingBuffer buffer;

  std::vector<uint8_t> frame = makePattern(64);
  QVERIFY(buffer.write(frame.data(), frame.size()));

  buffer.interrupt();

  std::vector<uint8_t> out(64);
  QCOMPARE(buffer.read(out.data(), out.size()), static_cast<size_t>(0));
  QCOMPARE(
    buffer.wait_and_read(out.data(), out.size()), static_cast<size_t>(0)
  );
}

void
TestSegmentedRingBuffer::testSustainedLoadKeepsMemoryBounded() {
  SegmentedRingBuffer buffer;
  const size_t size = SegmentedRingBuffer::SEGMENT_SIZE;
  std::vector<uint8_t> frame = makePattern(size);

  for (int i = 0; i < 600; i++) {
    QVERIFY(buffer.write(frame.data(), frame.size()));
    QVERIFY(buffer.segment_count() <= SegmentedRingBuffer::SLOT_COUNT);
    QVERIFY(buffer.free_count() <= SegmentedRingBuffer::SLOT_COUNT);

    std::vector<uint8_t> out(size);
    QCOMPARE(buffer.read(out.data(), out.size()), size);
    QVERIFY(std::equal(frame.begin(), frame.end(), out.begin()));
    QVERIFY(buffer.segment_count() <= SegmentedRingBuffer::SLOT_COUNT);
    QVERIFY(buffer.free_count() <= SegmentedRingBuffer::SLOT_COUNT);
  }

  QVERIFY(buffer.write(frame.data(), frame.size()));
  std::vector<uint8_t> out(size);
  QCOMPARE(buffer.read(out.data(), out.size()), size);
  QVERIFY(std::equal(frame.begin(), frame.end(), out.begin()));
}

void
TestSegmentedRingBuffer::testNewerLapSlotNotReclaimed() {
  SegmentedRingBuffer buffer;
  const size_t size = SegmentedRingBuffer::SEGMENT_SIZE;

  std::vector<uint8_t> frame = makePattern(SegmentedRingBuffer::MAX_BYTES);
  QVERIFY(buffer.write(frame.data(), frame.size()));
  QCOMPARE(buffer.segment_count(), SegmentedRingBuffer::SLOT_COUNT);

  std::vector<uint8_t> head(size);
  QCOMPARE(buffer.read(head.data(), head.size()), size);

  std::vector<uint8_t> extra = makePattern(1);
  QVERIFY(buffer.write(extra.data(), extra.size()));
  QCOMPARE(buffer.segment_count(), SegmentedRingBuffer::SLOT_COUNT);
  QCOMPARE(buffer.free_count(), static_cast<size_t>(0));

  std::vector<uint8_t> rest(SegmentedRingBuffer::MAX_BYTES - size);
  QCOMPARE(
    buffer.read(rest.data(), rest.size()), SegmentedRingBuffer::MAX_BYTES - size
  );
  QVERIFY(std::equal(frame.begin() + size, frame.end(), rest.begin()));
  QCOMPARE(buffer.segment_count(), static_cast<size_t>(2));
  QCOMPARE(
    buffer.free_count(),
    static_cast<size_t>(SegmentedRingBuffer::SLOT_COUNT - 2)
  );

  std::vector<uint8_t> lastByte(1);
  QCOMPARE(buffer.read(lastByte.data(), 1), static_cast<size_t>(1));
  QCOMPARE(lastByte[0], extra[0]);
}

void
TestSegmentedRingBuffer::testPeekThenConsume() {
  SegmentedRingBuffer buffer;
  const size_t size = 1024;
  std::vector<uint8_t> frame = makePattern(size);
  QVERIFY(buffer.write(frame.data(), frame.size()));

  std::vector<uint8_t> out(size);
  uint32_t tail = 0;
  QCOMPARE(buffer.peek(out.data(), size, tail), size);
  QVERIFY(std::equal(frame.begin(), frame.end(), out.begin()));

  QCOMPARE(buffer.size(), size);

  buffer.consume(tail, size);
  QCOMPARE(buffer.size(), static_cast<size_t>(0));
  QCOMPARE(buffer.room(), SegmentedRingBuffer::MAX_BYTES);
}
