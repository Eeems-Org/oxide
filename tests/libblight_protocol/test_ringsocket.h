#pragma once
#include "autotest.h"

#include <libblight_protocol/ringsocket.h>

#include <optional>
#include <pthread.h>
#include <sched.h>
#include <string>
#include <utility>

using namespace BlightProtocol;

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
  void test_close_twice_returns_epipe();
  void test_blocking_full_then_read_unblocks();
  void test_blocking_write_times_out_on_missing_wake();
  void test_read_write_pair();
  void test_ringsocket_vs_socketpair_speed_small();
  void test_ringsocket_vs_socketpair_speed_medium();
  void test_ringsocket_vs_socketpair_speed_large();

private:
  int policy_;
  sched_param params_;
  std::
    pair<std::optional<std::pair<double, double>>, std::optional<std::string>>
    run_speed_test(PacketSize size, size_t kTestDataSize);
};
