#pragma once

#include "autotest.h"

#include <libblight_protocol/ringsocket.h>

#include <optional>
#include <string>
#include <utility>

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
  void test_duplexringsocket_vs_socketpair_speed_small();
  void test_duplexringsocket_vs_socketpair_speed_medium();
  void test_duplexringsocket_vs_socketpair_speed_large();

private:
  std::
    pair<std::optional<std::pair<double, double>>, std::optional<std::string>>
    run_speed_test(BlightProtocol::PacketSize size, size_t data_size);
};
