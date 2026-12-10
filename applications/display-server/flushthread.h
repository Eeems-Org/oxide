#pragma once

#include <libblight_protocol/ringsocket.h>

#include <QPointer>
#include <QThread>

#include <atomic>
#include <memory>

#include "segmentedringbuffer.h"

class Connection;

class FlushThread : public QThread {
  Q_OBJECT

public:
  FlushThread(
    SegmentedRingBuffer& clientBuffer,
    std::shared_ptr<BlightProtocol::DuplexRingSocket> socket,
    QPointer<Connection> connection
  );

  void stop();

protected:
  void run();

private:
  void queueConnectionClose();

  SegmentedRingBuffer& m_clientBuffer;
  std::shared_ptr<BlightProtocol::DuplexRingSocket> m_socket;
  QPointer<Connection> m_connection;
  std::atomic<bool> m_stop{false};
};