#pragma once
#include "autotest.h"

class test_DuplexRingBuffer : public QObject {
  Q_OBJECT

public:
  test_DuplexRingBuffer();
  ~test_DuplexRingBuffer();

private slots:
  void test_create_duplex();
  void test_write_read_round_trip_buffer0();
  void test_write_read_round_trip_buffer1();
  void test_bidirectional_communication();
  void test_operator_access();
  void test_from_shared_memory();
  void test_is_full();
  void test_close_sentinel();
};
