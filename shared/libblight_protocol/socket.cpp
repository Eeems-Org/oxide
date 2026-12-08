#include "socket.h"

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <linux/kcmp.h>
#include <sys/poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "_debug.h"

void
short_pause() {
  timespec remaining;
  timespec requested{.tv_sec = 0, .tv_nsec = 5000};
  nanosleep(&requested, &remaining);
}

namespace BlightProtocol {
  std::optional<blight_data_t>
  recv(int fd, ssize_t size, unsigned int attempts, unsigned int timeout) {
    if (size <= 0) {
      _WARN(
        "[BlightProtocol::recv(%d, %d, %d, %d)] Invalid size",
        fd,
        size,
        attempts,
        timeout
      );
      errno = EINVAL;
      return {};
    }
    blight_data_t data;
    try {
      data = new unsigned char[size];
    } catch (std::bad_alloc&) {
      _WARN(
        "[BlightProtocol::recv(%d, %d, %d, %d)] Not enough memory to "
        "recieve",
        fd,
        size,
        attempts,
        timeout
      );
      errno = ENOMEM;
      return {};
    }
    ssize_t res = -1;
    unsigned int count = 0;
    while (res < 0 && count < attempts) {
      if (!wait_for_read(fd, timeout)) {
        if (errno == EAGAIN || errno == EINTR) {
          count++;
          continue;
        }
        delete[] data;
        return {};
      }
      // Recieve the data
      res = ::recv(fd, data, size, MSG_DONTWAIT);
      if (res > -1) {
        break;
      }
      // We got an unexpected error
      if (errno != EAGAIN && errno != EINTR) {
        delete[] data;
        return {};
      }
      // Temporary error, try again
      count++;
    }
    // We retried too many times
    if (count == attempts) {
      delete[] data;
      errno = EAGAIN;
      return {};
    }
    // We started getting data, but didn't get all of it, try getting some
    // more
    if (res && res < size) {
      _WARN(
        "Partial read (%d), waiting for the rest of the data (%d)",
        res,
        size - res
      );
      // TODO this should be in the main loop
      auto maybe = recv_blocking(fd, size - res);
      if (maybe.has_value()) {
        memcpy(&data[res], maybe.value(), size - res);
        delete[] maybe.value();
        return data;
      }
    }
    // The data we recieved isn't the same size as what we expected
    if (res != size) {
      _WARN("recv %d != %d", size, res);
      delete[] data;
      errno = EBADMSG;
      return {};
    }
    return data;
  }

  std::optional<blight_data_t> recv_blocking(int fd, ssize_t size) {
    blight_data_t data;
    try {
      data = new unsigned char[size];
    } catch (std::bad_alloc&) {
      _WARN(
        "[BlightProtocol::recv_blocking(%d, %d)] Not enough memory to "
        "recieve",
        fd,
        size
      );
      errno = ENOMEM;
      return {};
    }
    ssize_t res = -1;
    ssize_t total = 0;
    while (total < size) {
      res = ::recv(fd, data, size, MSG_WAITALL);
      // connection was closed
      if (res == 0) {
        break;
      }
      // Something was recieved
      if (res > -1) {
        total += res;
        continue;
      }
      // We had an unexpected error
      if (errno != EAGAIN && errno != EINTR) {
        delete[] data;
        return {};
      }
      // Temporary error, try again
      short_pause();
    }
    // The data we recieved isn't the same size as what we expected
    if (total != size) {
      _WARN("recv_blocking %d != %d", size, res);
      delete[] data;
      errno = EBADMSG;
      return {};
    }
    return data;
  }

  bool send_blocking(int fd, const blight_data_t data, ssize_t size) {
    ssize_t total = 0;
    while (total < size) {
      ssize_t res =
        ::send(fd, data + total, size - total, MSG_EOR | MSG_NOSIGNAL);
      // We sent something
      if (res > -1) {
        total += res;
        continue;
      }
      // We had an unexpected error
      if (errno != EAGAIN && errno != EINTR) {
        return false;
      }
      // Temporary error, try again
      short_pause();
    }
    // The data we sent isn't the same size as what we expected
    if (total != size) {
      _WARN("send_blocking %d != %d", size, total);
      errno = EMSGSIZE;
      return false;
    }
    return true;
  }
  namespace {
    bool wait_for(int fd, int timeout, int event) {
      int remaining = timeout;
      auto start = std::chrono::steady_clock::now();
      while (true) {
        pollfd pfd;
        pfd.fd = fd;
        pfd.events = event;
        auto res = poll(&pfd, 1, remaining);
        // We timed out
        if (res == 0) {
          errno = EAGAIN;
          return false;
        }
        if (res < 0) {
          // Temporary error, try again
          if (errno != EAGAIN && errno != EINTR) {
            return false;
          }
          if (timeout > 0) {
            remaining =
              timeout - std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now() - start
                        )
                          .count();
            // We timed out
            if (remaining <= 0) {
              return false;
            }
          }
          continue;
        }
        // Socket disconnected
        if (pfd.revents & POLLHUP) {
          errno = ECONNRESET;
          return false;
        }
        // Invalid request
        if (pfd.revents & POLLNVAL) {
          errno = EINVAL;
          return false;
        }
        // Event triggered
        if (pfd.revents & event) {
          return true;
        }
        // This should never happen
        int error = 0;
        socklen_t errorsize = sizeof(error);
        getsockopt(fd, SOL_SOCKET, SO_ERROR, (void*)&error, &errorsize);
        errno = error;
        return false;
      }
    }
  }
  bool wait_for_send(int fd, int timeout) {
    return wait_for(fd, timeout, POLLOUT);
  }

  bool wait_for_read(int fd, int timeout) {
    return wait_for(fd, timeout, POLLIN);
  }
  int dup_fd(int fd) {
    int flags = fcntl(fd, F_GETFL);
    if (flags < 0) {
      return -1;
    }
    int acc_mode = flags & O_ACCMODE;
    char path[64];
    snprintf(path, sizeof(path), "/proc/self/fd/%d", fd);
    int new_fd = open(path, acc_mode);
    return new_fd;
  }
  int fd_compare(int fd1, int fd2) {
    if (fd1 == fd2) {
      return 0;
    }
    pid_t pid = getpid();
    int res = syscall(SYS_kcmp, pid, pid, KCMP_FILE, fd1, fd2);
    if (res == -1 && errno != ENOSYS) {
      return -2;
    }
    if (res == 0) {
      return 0;
    }
    struct stat st1, st2;
    if (fstat(fd1, &st1) != 0 || fstat(fd2, &st2) != 0) {
      return -2;
    }
    if (st1.st_dev == st2.st_dev && st1.st_ino == st2.st_ino) {
      return 0;
    }
    return -1;
  }
} // namespace BlightProtocol

extern "C" {
int
blight_recv(int fd, BlightProtocol::blight_data_t* data, ssize_t size) {
  auto maybe = BlightProtocol::recv(fd, size);
  if (!maybe.has_value()) {
    return -errno;
  }
  *data = maybe.value();
  return 0;
}
int
blight_recv_blocking(
  int fd,
  BlightProtocol::blight_data_t* data,
  ssize_t size
) {
  auto maybe = BlightProtocol::recv_blocking(fd, size);
  if (!maybe.has_value()) {
    return -errno;
  }
  *data = maybe.value();
  return 0;
}
int
blight_send_blocking(
  int fd,
  const BlightProtocol::blight_data_t data,
  ssize_t size
) {
  if (!BlightProtocol::send_blocking(fd, data, size)) {
    return -errno;
  }
  return 0;
}
int
blight_wait_for_send(int fd, int timeout) {
  int res = BlightProtocol::wait_for_send(fd, timeout);
  if (res) {
    return 0;
  }
  return -errno;
}
int
blight_wait_for_read(int fd, int timeout) {
  int res = BlightProtocol::wait_for_read(fd, timeout);
  if (res) {
    return 0;
  }
  return -errno;
}
int
blight_dup(int fd) {
  return BlightProtocol::dup_fd(fd);
}
int
blight_fd_compare(int fd1, int fd2) {
  return BlightProtocol::fd_compare(fd1, fd2);
}
}
