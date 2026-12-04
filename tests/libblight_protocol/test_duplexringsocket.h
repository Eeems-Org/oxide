#pragma once

#include "autotest.h"

class test_DuplexRingSocket : public QObject {
  Q_OBJECT

public:
  test_DuplexRingSocket();
  ~test_DuplexRingSocket();

private slots:
  void test_create_and_handle();
  void test_from_memory();
  void test_operator_access();
  void test_write_read_round_trip();
  void test_bidirectional_communication();
  void test_index_out_of_range();
};
