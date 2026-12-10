#include "threading.h"

#include "debug.h"

#include <sys/resource.h>
#include <unistd.h>

namespace Oxide {
  void startThreadWithPriority(QThread* thread, QThread::Priority priority) {
    O_DEBUG(thread << "Starting thread");
#ifndef QT_HAS_THREAD_PRIORITY_SCHEDULING
    QObject::connect(
      thread,
      &QThread::started,
      thread,
      [priority] {
        switch (priority) {
          case QThread::IdlePriority:
            setpriority(PRIO_PROCESS, gettid(), 19); // 19 is the max
            break;
          case QThread::LowestPriority:
            setpriority(PRIO_PROCESS, gettid(), 10);
            break;
          case QThread::LowPriority:
            setpriority(PRIO_PROCESS, gettid(), 5);
            break;
          case QThread::InheritPriority:
            break;
          case QThread::NormalPriority:
            setpriority(PRIO_PROCESS, gettid(), 0);
            break;
          case QThread::HighPriority:
            setpriority(PRIO_PROCESS, gettid(), -5);
            break;
          case QThread::HighestPriority:
            setpriority(PRIO_PROCESS, gettid(), -10);
            break;
          case QThread::TimeCriticalPriority:
            setpriority(PRIO_PROCESS, gettid(), -20);
            break;
        }
      },
      Qt::QueuedConnection
    );
#endif
    thread->start(priority);
  }

  void dispatchToMainThread(std::function<void()> callback) {
    dispatchToThread(qApp->thread(), std::move(callback));
  }

  void invokeOnMainThread(std::function<void()> callback) {
    invokeOnThread(qApp, std::move(callback));
  }

  void dispatchToThread(QThread* thread, std::function<void()> callback) {
    if (QThread::currentThread() == thread) {
      // Already on the correct thread
      return callback();
    }
    // We are on a different thread
    Q_ASSERT(!QCoreApplication::startingUp());
    O_DEBUG("Dispatching to thread" << thread);
    QTimer* timer = new QTimer();
    timer->setSingleShot(true);
    timer->moveToThread(thread);
    bool finished = false;
    QObject::connect(
      timer, &QTimer::timeout, thread, [callback, thread, &finished] {
        Q_ASSERT(QThread::currentThread() == thread);
        // This runs on the correct thread
        callback();
        finished = true;
      }
    );
    QMetaObject::invokeMethod(
      timer, "start", Qt::BlockingQueuedConnection, Q_ARG(int, 0)
    );
    while (!finished) {
      QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }
    timer->deleteLater();
    O_DEBUG("Thread dispatch finished" << thread);
  }

  void invokeOnThread(QObject* parent, std::function<void()> callback) {
    auto* thread = parent->thread();
    if (QThread::currentThread() == thread) {
      // Already on the correct thread
      return callback();
    }
    // We are on a different thread
    Q_ASSERT(!QCoreApplication::startingUp());
    O_DEBUG("Dispatching to thread" << thread);
    QMetaObject::invokeMethod(
      parent, std::move(callback), Qt::BlockingQueuedConnection
    );
    O_DEBUG("Thread dispatch finished" << thread);
  }

  void runLater(QThread* thread, std::function<void()> callback) {
#ifdef DEBUG_RUN_LATER
    O_DEBUG("Run later on thread" << thread);
#endif
    QTimer* timer = new QTimer();
    timer->moveToThread(thread);
    runLater(
      timer,
      [timer,
       callback = std::move(callback)
#ifdef DEBUG_RUN_LATER
         ,
       thread
#endif
    ] {
        callback();
        timer->deleteLater();
#ifdef DEBUG_RUN_LATER
        O_DEBUG("Ran on thread" << thread);
#endif
      }
    );
  }

  void runLater(QObject* parent, std::function<void()> callback) {
#ifdef DEBUG_RUN_LATER
    O_DEBUG("Run later on thread" << parent->thread());
#endif
    QMetaObject::invokeMethod(
      parent, std::move(callback), Qt::QueuedConnection
    );
  }

  void runLaterInMainThread(std::function<void()> callback) {
    runLater(qApp->thread(), callback);
  }

  void runInEventLoop(std::function<void(std::function<void()>)> callback) {
    QEventLoop loop;
    QTimer timer;
    O_DEBUG("Running in event loop");
    QObject::connect(&timer, &QTimer::timeout, qApp, [&loop, &timer, callback] {
      if (!loop.isRunning()) {
        return;
      }
      timer.stop();
      callback([&loop] {
        loop.quit();
        O_DEBUG("Finished running in event loop");
      });
    });
    timer.start(0);
    loop.exec();
  }
} // namespace Oxide
