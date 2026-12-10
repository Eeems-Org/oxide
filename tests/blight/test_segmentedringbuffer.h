#pragma once
#include <QTest>

class TestSegmentedRingBuffer : public QObject {
  Q_OBJECT

private slots:
  void testWrapFromSlot255ToSlot0();
  void testBoundarySpanningWrite();
  void testCapRefusesOverCapacityWrite();
  void testLazyAllocation();
  void testReclamationReturnsSegmentToPool();
  void testReclamationRequiresOvershoot();
  void testZeroSizeAndOverSizeRejected();
  void testEmptyBufferReadsZero();
  void testInterruptStopsReads();
  void testNewerLapSlotNotReclaimed();
  void testSustainedLoadKeepsMemoryBounded();
  void testPeekThenConsume();
};