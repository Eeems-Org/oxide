#pragma once
#include "autotest.h"

class test_RingSocket : public QObject {
  Q_OBJECT

public:
  test_RingSocket();
  ~test_RingSocket();

private slots:
  void test_write_read_round_trip();
  void test_write_splits_large_data();
  void test_nonblocking_write_when_full();
  void test_nonblocking_read_when_empty();
  void test_eof_sentinel_packet();
  void test_close_twice_returns_ebadf();
  void test_blocking_full_then_read_unblocks();
  void test_read_write_pair();
  void test_ringsocket_vs_socketpair_speed();
};
