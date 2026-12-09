#pragma once

#include <libblight/connection.h>
#include <libblight_protocol/ringbuffer.h>
#include <libblight_protocol/ringsocket.h>
#include <linux/input.h>

#include "segmentedringbuffer.h"

#include <QFile>
#include <QImage>
#include <QList>
#include <QMutex>
#include <QObject>
#include <QPointer>
#include <QReadWriteLock>
#include <QRect>
#include <QSocketNotifier>
#include <QString>
#include <QThread>
#include <QTimer>
#include <QWaitCondition>

#include <atomic>
#include <map>
#include <memory>
#include <mutex>

#include "surface.h"
class Surface;

#include "../../shared/liboxide/meta.h"

struct DeviceInputBuffer {
  int fd;
  Blight::EvdevRingBuffer* buffer;
};

class Connection;

class FlushThread;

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

class FlushThread : public QThread {
  Q_OBJECT

public:
  FlushThread(
    SegmentedRingBuffer& staging,
    std::atomic<bool>& flushBusy,
    std::shared_ptr<BlightProtocol::DuplexRingSocket> socket,
    QPointer<Connection> connection
  );

  void stop();

protected:
  void run();

private:
  SegmentedRingBuffer& m_staging;
  std::atomic<bool>& m_flushBusy;
  std::shared_ptr<BlightProtocol::DuplexRingSocket> m_socket;
  QPointer<Connection> m_connection;
  std::atomic<bool> m_stop{false};
};

class Connection : public QObject {
  Q_OBJECT
  Q_CLASSINFO("Version", OXIDE_INTERFACE_VERSION)

public:
  Connection(pid_t pid, pid_t pgid);
  ~Connection();

  QString id();
  pid_t pid() const;
  pid_t pgid() const;
  int socketDescriptor();
  int inputFd(unsigned short device);
  bool isValid();
  bool isRunning();
  bool isStopped();
  bool signal(int signal);
  bool signalGroup(int signal);
  void pause();
  void resume();
  std::shared_ptr<Surface> addSurface(
    int fd,
    QRect geometry,
    int stride,
    QImage::Format format,
    double scale
  );
  void addSurface(std::shared_ptr<Surface> surface);
  void removeSurface(Blight::surface_id_t id);
  std::shared_ptr<Surface> getSurface(QString identifier);
  std::shared_ptr<Surface> getSurface(Blight::surface_id_t id);
  QStringList getSurfaceIdentifiers();
  const QList<std::shared_ptr<Surface>> getSurfaces();
  void inputEvents(unsigned int device, const std::vector<input_event>& events);
  bool has(const QString& flag);
  void set(const QString& flag);
  void unset(const QString& flag);
  void message(Blight::message_ptr_t message);

signals:
  void finished();
  void focused();
  void staged();

public slots:
  void close();
  void disablePing();
  void enablePing();

private slots:
  void notResponding();
  void ping();

private:
  pid_t m_pid;
  pid_t m_pgid;
  int m_pidFd;
  QFile m_process;
  std::shared_ptr<BlightProtocol::DuplexRingSocket> m_buffer;
  ReadThread* m_notifier = nullptr;
  QSocketNotifier* m_pidNotifier;
  QReadWriteLock surfacesLock;
  std::map<Blight::surface_id_t, std::shared_ptr<Surface>> surfaces;
  std::map<unsigned short, DeviceInputBuffer> m_inputBuffers;
  std::atomic_flag m_closed = ATOMIC_FLAG_INIT;
  SegmentedRingBuffer staging;
  std::atomic<bool> m_flushBusy{false};
  std::mutex m_sendMutex;
  FlushThread* m_flush = nullptr;
  QTimer m_notRespondingTimer;
  QTimer m_pingTimer;
  std::atomic_uint pingId;
  std::atomic_ushort m_surfaceId;
  QStringList flags;

  void ack(
    Blight::message_ptr_t message,
    unsigned int size,
    Blight::data_t data,
    std::function<void()> callback = nullptr
  );
  bool send(Blight::header_t header, Blight::data_t data, ssize_t size);
  void startFlushThread();
};
