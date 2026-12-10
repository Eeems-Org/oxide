#pragma once

#include <libblight_protocol/ringsocket.h>

#include <QPointer>
#include <QThread>

#include <atomic>
#include <memory>

class Connection;

class ReadThread : public QThread {
  Q_OBJECT

public:
  ReadThread(
    std::shared_ptr<BlightProtocol::RingSocket> socket,
    QPointer<Connection> connection
  );

  void stop();

protected:
  void run();

private:
  std::shared_ptr<BlightProtocol::RingSocket> m_socket;
  QPointer<Connection> m_connection;
  std::atomic<bool> m_stop{false};
};