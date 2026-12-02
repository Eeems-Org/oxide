#include <asm-generic/fcntl.h>
#include <csignal>
#ifdef __aarch64__
#include "drm.h"
#endif
#include "fb.h"
#include "input.h"
#include "libc.h"
#include "state.h"

#include <asm/ioctl.h>
#include <cstring>
#include <dirent.h>
#include <dlfcn.h>
#include <filesystem>
#include <libblight.h>
#include <libblight/clock.h>
#include <libblight/connection.h>
#include <libblight/debug.h>
#include <libblight/socket.h>
#include <libblight/system.h>
#include <linux/fb.h>
#include <linux/fcntl.h>
#include <linux/input.h>
#include <mxcfb.h>
#include <stdio.h>
#include <string>
#include <sys/mman.h>
#include <sys/poll.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <systemd/sd-journal.h>
#include <unistd.h>

#define DEBUG
#ifdef DEBUG
#include <execinfo.h>
#include <iostream>
#include <ucontext.h>
#endif

namespace {
#ifdef DEBUG
#if defined(__arm__) || defined(__aarch64__) || defined(__x86_64__)
  struct sigaction originalSigsegv{};
  struct sigaction originalSigabrt{};
  struct sigaction originalSigbus{};

  static void
  chain_to_original_handler(int signum, siginfo_t* siginfo, void* context) {
    struct sigaction* action;
    switch (signum) {
      case SIGSEGV:
        action = &originalSigsegv;
        break;
      case SIGABRT:
        action = &originalSigabrt;
        break;
      case SIGBUS:
        action = &originalSigbus;
        break;
      default:
        return;
    }
    if ((action->sa_flags & SA_SIGINFO) && action->sa_sigaction) {
      action->sa_sigaction(signum, siginfo, context);
    } else if (
      action->sa_handler && action->sa_handler != SIG_DFL &&
      action->sa_handler != SIG_IGN
    ) {
      action->sa_handler(signum);
    }
  }

  void __signal_handler(int signal, siginfo_t* siginfo, void* context) {
    const char* msg = strsignal(signal);
    ::write(STDERR_FILENO, msg, std::strlen(msg));
    ::write(STDERR_FILENO, "\n", std::strlen("\n"));
    ::write(STDERR_FILENO, "thread=", 7);
    char thread_name[16] = {0};
    prctl(PR_GET_NAME, thread_name);
    ::write(STDERR_FILENO, thread_name, strlen(thread_name));
    ::write(STDERR_FILENO, "\n", std::strlen("\n"));
    auto uc = static_cast<ucontext_t*>(context);
    void* caller_address =
#if defined(__arm__)
      reinterpret_cast<void*>(uc->uc_mcontext.arm_pc);
#elif defined(__aarch64__)
      reinterpret_cast<void*>(uc->uc_mcontext.pc);
#elif defined(__x86_64__)
      (void*)uc->uc_mcontext.gregs[REG_RIP];
#endif
    constexpr int depth = 50;
    void* array[depth];
    size_t size = backtrace(array, depth);
    if (size > 1) {
      array[1] = caller_address;
      backtrace_symbols_fd(array + 1, size - 1, STDERR_FILENO);
    } else {
      const char* msg2 = "Unable to get backtrace\n";
      ::write(STDERR_FILENO, msg2, std::strlen(msg2));
    }
    chain_to_original_handler(signal, siginfo, context);
    _Exit(128 + signal);
  }
#endif
#endif

  int __open(const char* pathname, int flags) {
    if (!Client::INITIALIZED) {
      return -2;
    }
    std::string actualpath(pathname);
    if (std::filesystem::exists(actualpath)) {
      Client::realpath(pathname, actualpath);
    }
    int res = -2;
    if (
      (Client::isFakeRM1Name() || Client::isFakeRM2Name()) &&
      actualpath == "/sys/devices/soc0/machine"
    ) {
      _DEBUG("Forcing rM%d machine name", Client::isFakeRM1Name() ? 1 : 2);
      int fd = memfd_create("machine", MFD_ALLOW_SEALING);
      std::string data(
        Client::isFakeRM1Name() ? "reMarkable 1.0" : "reMarkable 2.0"
      );
      // Don't include trailing null
      Libc::write(fd, data.data(), data.size());
      Libc::fcntl(
        fd,
        F_ADD_SEALS,
        F_SEAL_SEAL | F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE |
          F_SEAL_FUTURE_WRITE
      );
      lseek(fd, 0, SEEK_SET);
      return fd;
    } else if (actualpath == "/tmp/epframebuffer.lock") {
      if (FB::epframebufferLockFd > 0) {
        return FB::epframebufferLockFd;
      }
      res = FB::epframebufferLockFd = Libc::open(
        ("/tmp/epframebuffer." + std::to_string(getpid()) + ".lock").c_str(),
        flags
      );
    } else if (actualpath == "/tmp/epd.lock") {
      if (FB::epdLockFd > 0) {
        return FB::epdLockFd;
      }
      res = FB::epdLockFd = Libc::open(
        ("/tmp/epd." + std::to_string(getpid()) + ".lock").c_str(), flags
      );
    } else if (
      Client::isFbEnabled() &&
      (actualpath == "/dev/fb0" || actualpath == "/dev/shm/swtfb.01")
    ) {
      return FB::createBuffer();
#ifdef __aarch64__
    } else if (Client::isFbEnabled() && actualpath == "/dev/dri/card0") {
      FB::createBuffer();
      if (DRM::card0 <= 0) {
        DRM::card0 = Libc::open(actualpath.c_str(), flags);
      }
      return DRM::card0;
#endif
    } else if (
      Client::isInputEnabled() && actualpath.starts_with("/dev/input/event")
    ) {
      _INFO("Opening event device: %s", actualpath.c_str());
      return Input::open(actualpath, flags);
    }
    if (res == -1) {
      errno = EIO;
    }
    return res;
  }

  inline static void safe_stderr_write(const char* message) {
    ::syscall(SYS_write, 2, message, std::strlen(message));
  }

  void __attribute__((constructor)) static init(void) {
    if (!Libc::init()) {
      return;
    }
#ifdef DEBUG
#if defined(__arm__) || defined(__aarch64__) || defined(__x86_64__)
    struct sigaction intercept_sigaction{};
    intercept_sigaction.sa_flags = SA_SIGINFO;
    intercept_sigaction.sa_sigaction = __signal_handler;
    Libc::sigaction(SIGSEGV, &intercept_sigaction, NULL);
    intercept_sigaction.sa_sigaction = __signal_handler;
    Libc::sigaction(SIGABRT, &intercept_sigaction, NULL);
    intercept_sigaction.sa_sigaction = __signal_handler;
    Libc::sigaction(SIGBUS, &intercept_sigaction, NULL);
#endif
#endif
    if (!Client::init() || !FB::init() || !Input::init()) {
      return;
    }
    Client::FAILED_INIT = false;
    Client::INITIALIZED = true;
    FB::connection->focused();
    _DEBUG("blight_client initialized");
  }
}

extern "C" {
__attribute__((visibility("default"))) int
msgget(key_t key, int msgflg) {
  if (!Client::INITIALIZED) {
    Libc::init();
  }
  if (!Client::INITIALIZED || !Client::isFbEnabled()) {
    return Libc::msgget(key, msgflg);
  }
  // Catch rm2fb ipc
  if (key == 0x2257c) {
    // inject our own ipc here
    if (FB::msgq == -1) {
      FB::msgq = Libc::msgget(0x2257d, msgflg);
    }
    return FB::msgq;
  }
  return Libc::msgget(key, msgflg);
}

__attribute__((visibility("default"))) int
msgsnd(int msqid, const void* msgp, size_t msgsz, int msgflg) {
  if (!Client::INITIALIZED) {
    Libc::init();
  }
  if (!Client::INITIALIZED || !Client::isFbEnabled() || msqid != FB::msgq) {
    return Libc::msgsnd(msqid, msgp, msgsz, msgflg);
  }
  auto buf = static_cast<const swtfb::swtfb_update*>(msgp);
  int waveform, top, left, width, height;
  switch (buf->mtype) {
    case swtfb::MSG_TYPE::INIT_t:
      return 0;
    case swtfb::MSG_TYPE::UPDATE_t: {
      auto& update = buf->mdata.update;
      auto& region = update.update_region;
      waveform = update.waveform_mode;
      left = region.left;
      top = region.top;
      width = region.width;
      height = region.height;
      break;
    }
    case swtfb::MSG_TYPE::XO_t: {
      auto& update = buf->mdata.xochitl_update;
      waveform = update.waveform;
      left = update.x1;
      top = update.y1;
      width = update.x2 - left;
      height = update.y2 - top;
      break;
    }
    case swtfb::MSG_TYPE::WAIT_t: {
      Blight::waitForNoRepaints();
      sem_t* sem = sem_open(buf->mdata.wait_update.sem_name, O_CREAT, 0644, 0);
      if (sem != NULL) {
        sem_post(sem);
        sem_close(sem);
      }
      return 0;
    }
    default:
      return 0;
  }
  FB::ensure_surface();
  _DEBUG("%s", "rm2fb ipc repaint");
  FB::repaint(
    left,
    top,
    width,
    height,
    FB::mxcfb_to_blight_waveform(waveform),
    Blight::ContentType::Color,
    (Blight::UpdateMode)buf->mdata.update.flags,
    0
  );
  return 0;
}

#define _open(func)                                                            \
  va_list args;                                                                \
  va_start(args, flags);                                                       \
  int mode = ((flags & O_CREAT) || ((flags & O_TMPFILE) == O_TMPFILE))         \
               ? va_arg(args, int)                                             \
               : 0;                                                            \
  va_end(args);                                                                \
  fd = Libc::func(pathname, flags, mode);

__attribute__((visibility("default"))) int
open(const char* pathname, int flags, ...) {
  int fd;
  if (!Client::INITIALIZED) {
    Libc::init();
    _open(open);
    return fd;
  }
  _DEBUG("open %s %d", pathname, flags);
  fd = __open(pathname, flags);
  if (fd == -2) {
    _open(open);
  }
  _DEBUG("opened %s with fd %d", pathname, fd);
  return fd;
}

__attribute__((visibility("default"))) int
open64(const char* pathname, int flags, ...) {
  int fd;
  if (!Client::INITIALIZED) {
    Libc::init();
    _open(open64);
    return fd;
  }
  _DEBUG("open64 %s %d", pathname, flags);
  fd = __open(pathname, flags);
  if (fd == -2) {
    _open(open64);
  }
  _DEBUG("opened %s with fd %d", pathname, fd);
  return fd;
}

#undef _open
#define _open(func)                                                            \
  va_list args;                                                                \
  va_start(args, flags);                                                       \
  int mode = ((flags & O_CREAT) || ((flags & O_TMPFILE) == O_TMPFILE))         \
               ? va_arg(args, int)                                             \
               : 0;                                                            \
  va_end(args);                                                                \
  fd = Libc::func(dirfd, pathname, flags, mode);

__attribute__((visibility("default"))) int
openat(int dirfd, const char* pathname, int flags, ...) {
  int fd;
  if (!Client::INITIALIZED) {
    Libc::init();
    _open(openat);
    return fd;
  }
  _DEBUG("openat %s %d", pathname, flags);
  fd = __open(pathname, flags);
  if (fd == -2) {
    DIR* save = opendir(".");
    fchdir(dirfd);
    char path[PATH_MAX + 1];
    getcwd(path, PATH_MAX);
    fchdir(::dirfd(save));
    closedir(save);
    std::string fullpath(path);
    fullpath += "/";
    fullpath += pathname;
    fd = __open(fullpath.c_str(), flags);
  }
  if (fd == -2) {
    _open(openat);
  }
  _DEBUG("opened %s with fd %d", pathname, fd);
  return fd;
}

__attribute__((visibility("default"))) int
openat64(int dirfd, const char* pathname, int flags, ...) {
  int fd;
  if (!Client::INITIALIZED) {
    Libc::init();
    _open(openat64);
    return fd;
  }
  _DEBUG("openat64 %s %d", pathname, flags);
  fd = __open(pathname, flags);
  if (fd == -2) {
    DIR* save = opendir(".");
    fchdir(dirfd);
    char path[PATH_MAX + 1];
    getcwd(path, PATH_MAX);
    fchdir(::dirfd(save));
    closedir(save);
    std::string fullpath(path);
    fullpath += "/";
    fullpath += pathname;
    fd = __open(fullpath.c_str(), flags);
  }
  if (fd == -2) {
    _open(openat64);
  }
  _DEBUG("opened %s with fd %d", pathname, fd);
  return fd;
}

#undef _open

__attribute__((visibility("default"))) int
close(int fd) {
  if (Client::INITIALIZED) {
    _DEBUG("close %d", fd);
#ifdef __aarch64__
    if (DRM::is_drm(fd)) {
      int res = Libc::close(DRM::card0);
      if (res == 0) {
        DRM::card0 = -1;
      }
      return res;
    }
#endif
    if (FB::is_fb(fd)) {
      // Maybe actually close it?
      return 0;
    }
    if (Client::isInputEnabled() && Input::isInputFd(fd)) {
      return Input::close(fd);
    }
    if (fd == FB::epframebufferLockFd) {
      int res = Libc::close(FB::epframebufferLockFd);
      if (res == 0) {
        FB::epframebufferLockFd = -1;
        unlink(
          ("/tmp/epframebuffer." + std::to_string(getpid()) + ".lock").c_str()
        );
      }
      return res;
    }
    if (fd == FB::epdLockFd) {
      int res = Libc::close(FB::epdLockFd);
      if (res == 0) {
        FB::epdLockFd = -1;
        unlink(("/tmp/epd." + std::to_string(getpid()) + ".lock").c_str());
      }
      return res;
    }
  } else {
    Libc::init();
  }
  return Libc::close(fd);
}

__attribute__((visibility("default"))) int
fcntl(int fd, int cmd, ...) {
  if (!Client::INITIALIZED) {
    Libc::init();
  }
  va_list args;
  va_start(args, cmd);
  void* ptr = va_arg(args, void*);
  _DEBUG("fcntl %d %d %p", fd, cmd, ptr);
  int res;
  if (Client::INITIALIZED && Client::isInputEnabled() && Input::isInputFd(fd)) {
    res = Input::fcntl(fd, cmd, ptr);
  } else {
    res = Libc::fcntl(fd, cmd, ptr);
  }
  va_end(args);
  return res;
}

__attribute__((visibility("default"))) int
fcntl64(int fd, int cmd, ...) {
  if (!Client::INITIALIZED) {
    Libc::init();
  }
  va_list args;
  va_start(args, cmd);
  void* ptr = va_arg(args, void*);
  _DEBUG("fcntl %d %d %p", fd, cmd, ptr);
  int res;
  if (Client::INITIALIZED && Client::isInputEnabled() && Input::isInputFd(fd)) {
    res = Input::fcntl(fd, cmd, ptr);
  } else {
    res = Libc::fcntl64(fd, cmd, ptr);
  }
  va_end(args);
  return res;
}

__attribute__((visibility("default"))) ssize_t
read(int fd, void* buf, size_t count) {
  _DEBUG("read %d %p %d", fd, buf, count);
  if (Client::INITIALIZED && Client::isInputEnabled() && Input::isInputFd(fd)) {
    return Input::read(fd, buf, count);
  }
  return Libc::read(fd, buf, count);
}

__attribute__((visibility("default"))) ssize_t
__read_chk(int fd, void* buf, size_t count, size_t buflen) {
  _DEBUG("__read_chk %d %p %d %zu", fd, buf, count, buflen);
  if (Client::INITIALIZED && Client::isInputEnabled() && Input::isInputFd(fd)) {
    return Input::read(fd, buf, count, buflen);
  }
  return Libc::__read_chk(fd, buf, count, buflen);
}

__attribute__((visibility("default"))) int
ioctl(int fd, unsigned long request, ...) {
  if (!Client::INITIALIZED) {
    Libc::init();
  }
  va_list args;
  va_start(args, request);
  char* ptr = va_arg(args, char*);
  if (Client::INITIALIZED) {
    if (FB::is_fb(fd) && Client::isFbEnabled()) {
      int res = FB::ioctl(request, ptr);
      va_end(args);
      return res;
    }
#ifdef __aarch64__
    if (DRM::is_drm(fd) && Client::isFbEnabled()) {
      int res = DRM::ioctl(request, ptr);
      va_end(args);
      return res;
    }
#endif
    if (Client::isInputEnabled() && Input::isInputFd(fd)) {
      int res = Input::ioctlv(fd, request, ptr);
      va_end(args);
      return res;
    }
  }
  _DEBUG("unhandled ioctl %d %lu", fd, request);
  int res = Libc::ioctl(fd, request, ptr);
  va_end(args);
  return res;
}
#ifdef __arm__
__asm__(".globl  ioctl\n"
        ".type   ioctl, %function\n"
        "ioctl   = __ioctl_time64\n");
#endif

__attribute__((visibility("default"))) int
setenv(const char* name, const char* value, int overwrite) {
  if (!Client::INITIALIZED) {
    Libc::init();
  }
  if (
    Client::forceQt() &&
    (strcmp(name, "QMLSCENE_DEVICE") == 0 ||
     strcmp(name, "QT_QUICK_BACKEND") == 0 ||
     strcmp(name, "QT_QPA_PLATFORM") == 0 ||
     strcmp(name, "QT_QPA_EVDEV_TOUCHSCREEN_PARAMETERS") == 0 ||
     strcmp(name, "QT_QPA_GENERIC_PLUGINS") == 0 ||
     strcmp(name, "QT_QPA_EVDEV_TOUCHSCREEN_PARAMETERS") == 0 ||
     strcmp(name, "QT_QPA_EVDEV_MOUSE_PARAMETERS") == 0 ||
     strcmp(name, "QT_QPA_EVDEV_KEYBOARD_PARAMETERS") == 0 ||
     strcmp(name, "QT_PLUGIN_PATH") == 0)
  ) {
    _DEBUG("IGNORED setenv %s=%s", name, value);
    return 0;
  }
  if (strcmp(name, "OXIDE_PRELOAD_DEBUG") == 0) {
    try {
      set_blight_debug_level(std::stoi(value));
    } catch (std::invalid_argument&) {
    } catch (std::out_of_range&) {
      _WARN("OXIDE_PRELOAD_DEBUG invalid value");
      return 1;
    }
  }
  _DEBUG("setenv %s=%s", name, value);
  return Libc::setenv(name, value, overwrite);
}

__attribute__((visibility("default"))) int
unsetenv(const char* name) {
  if (!Client::INITIALIZED) {
    Libc::init();
  }
  if (
    strcmp(name, "OXIDE_PRELOAD_DEBUG") == 0 ||
    (Client::forceQt() &&
     (strcmp(name, "QMLSCENE_DEVICE") == 0 ||
      strcmp(name, "QT_QUICK_BACKEND") == 0 ||
      strcmp(name, "QT_QPA_PLATFORM") == 0 ||
      strcmp(name, "QT_QPA_EVDEV_TOUCHSCREEN_PARAMETERS") == 0 ||
      strcmp(name, "QT_QPA_GENERIC_PLUGINS") == 0 ||
      strcmp(name, "QT_QPA_EVDEV_TOUCHSCREEN_PARAMETERS") == 0 ||
      strcmp(name, "QT_QPA_EVDEV_MOUSE_PARAMETERS") == 0 ||
      strcmp(name, "QT_QPA_EVDEV_KEYBOARD_PARAMETERS") == 0 ||
      strcmp(name, "QT_PLUGIN_PATH") == 0))
  ) {
    _DEBUG("IGNORED unsetenv %s", name);
    return 0;
  }
  _DEBUG("unsetenv %s", name);
  return Libc::unsetenv(name);
}

__attribute__((visibility("default"))) int
flock(int fd, int op) {
  if (!Client::INITIALIZED) {
    Libc::init();
    return Libc::flock(fd, op);
  }
  _DEBUG("flock %d %d", fd, op);
  if (fd == FB::epframebufferLockFd) {
    switch (op) {
      case LOCK_SH:
      case LOCK_EX:
      case LOCK_UN:
        return 0;
      default:
        break;
    }
  }
  return Libc::flock(fd, op);
}

__attribute__((visibility("default"))) int
poll(struct pollfd* fds, nfds_t nfds, int timeout) {
  if (!Client::INITIALIZED) {
    Libc::init();
  }
  struct pollfd* backup = nullptr;
  if (Client::INITIALIZED && Client::isInputEnabled()) {
    backup = Input::translatePollfds(fds, nfds);
  }
  int res = Libc::poll(fds, nfds, timeout);
  if (res == 0 && nfds > 0 && timeout < 0) {
    _WARN("poll exited early with no revents");
  }
  if (backup != nullptr) {
    Input::restorePollfds(fds, nfds, backup);
  }
  return res;
}

#ifdef __aarch64__
__attribute__((visibility("default"))) int
ppoll(
  struct pollfd* fds,
  nfds_t nfds,
  const struct timespec* tmo,
  const sigset_t* sigmask
) {
  if (!Client::INITIALIZED) {
    Libc::init();
  }
  struct pollfd* backup = nullptr;
  if (Client::INITIALIZED && Client::isInputEnabled()) {
    backup = Input::translatePollfds(fds, nfds);
  }
  int res = Libc::ppoll(fds, nfds, tmo, sigmask);
  if (res == 0 && nfds > 0 && tmo == nullptr) {
    _WARN("ppoll exited early with no revents");
  }
  if (backup != nullptr) {
    Input::restorePollfds(fds, nfds, backup);
  }
  return res;
}
#endif

__attribute__((visibility("default"))) int
__ppoll64(
  struct pollfd* fds,
  nfds_t nfds,
  const struct timespec* tmo,
  const sigset_t* sigmask
) {
  if (!Client::INITIALIZED) {
    Libc::init();
  }
  struct pollfd* backup = nullptr;
  if (Client::INITIALIZED && Client::isInputEnabled()) {
    backup = Input::translatePollfds(fds, nfds);
  }
  int res = Libc::__ppoll64(fds, nfds, tmo, sigmask);
  if (res == 0 && nfds > 0 && tmo == nullptr) {
    _WARN("__ppoll64 exited early with no revents");
  }
  if (backup != nullptr) {
    Input::restorePollfds(fds, nfds, backup);
  }
  return res;
}

__attribute__((visibility("default"))) int
select(
  int nfds,
  fd_set* readfds,
  fd_set* writefds,
  fd_set* exceptfds,
  struct timeval* timeout
) {
  if (!Client::INITIALIZED) {
    Libc::init();
  }
  int backup = 0;
  if (Client::INITIALIZED && Client::isInputEnabled()) {
    backup = Input::translateSelectFds(nfds, readfds, writefds, exceptfds);
  }
  int res = Libc::select(nfds, readfds, writefds, exceptfds, timeout);
  if (Client::INITIALIZED && Client::isInputEnabled()) {
    Input::restoreSelectFds(nfds, readfds, writefds, exceptfds, backup);
  }
  return res;
}

__attribute__((visibility("default"))) int
pselect(
  int nfds,
  fd_set* readfds,
  fd_set* writefds,
  fd_set* exceptfds,
  const struct timespec* ntimeout,
  const sigset_t* sigmask
) {
  if (!Client::INITIALIZED) {
    Libc::init();
  }
  int backup = 0;
  if (Client::INITIALIZED && Client::isInputEnabled()) {
    backup = Input::translateSelectFds(nfds, readfds, writefds, exceptfds);
  }
  int res =
    Libc::pselect(nfds, readfds, writefds, exceptfds, ntimeout, sigmask);
  if (Client::INITIALIZED && Client::isInputEnabled()) {
    Input::restoreSelectFds(nfds, readfds, writefds, exceptfds, backup);
  }
  return res;
}

__attribute__((visibility("default"))) int
epoll_ctl(int epfd, int op, int fd, struct epoll_event* ev) {
  if (!Client::INITIALIZED) {
    Libc::init();
  }
  if (Client::INITIALIZED && Client::isInputEnabled() && Input::isInputFd(fd)) {
    return Input::epollCtl(epfd, op, fd, ev);
  }
  return Libc::epollCtl(epfd, op, fd, ev);
}

__attribute__((visibility("default"))) int
epoll_wait(int epfd, struct epoll_event* events, int maxevents, int timeout) {
  if (!Client::INITIALIZED) {
    Libc::init();
  }
  int res = Libc::epoll_wait(epfd, events, maxevents, timeout);
  if (res <= 0) {
    return res;
  }
  if (Client::INITIALIZED && Client::isInputEnabled()) {
    return Input::restoreEpollfds(epfd, events, res);
  }
  return res;
}

__attribute__((visibility("default"))) int
system(const char* command) {
  if (!Client::INITIALIZED) {
    Libc::init();
  }
  if (strcmp(command, "systemctl start suspend-then-hibernate.target") == 0) {
    return Libc::system("systemctl suspend-then-hibernate");
  }
  if (strcmp(command, "systemctl start hybrid-sleep.target") == 0) {
    return Libc::system("systemctl hybrid-sleep");
  }
  if (strcmp(command, "systemctl start hibernate.target") == 0) {
    return Libc::system("systemctl hibernate");
  }
  if (strcmp(command, "systemctl start suspend.target") == 0) {
    return Libc::system("systemctl suspend");
  }
  return Libc::system(command);
}

#ifdef DEBUG
#if defined(__arm__) || defined(__aarch64__) || defined(__x86_64__)
__attribute__((visibility("default"))) sighandler_t
signal(int signum, sighandler_t handler) {
  if (!Client::INITIALIZED) {
    Libc::init();
  }
  struct sigaction* originalAction;
  switch (signum) {
    case SIGSEGV:
      originalAction = &originalSigsegv;
      break;
    case SIGABRT:
      originalAction = &originalSigabrt;
      break;
    case SIGBUS:
      originalAction = &originalSigbus;
      break;
    default:
      return Libc::signal(signum, handler);
  }
  struct sigaction newAction{};
  newAction.sa_handler = handler;
  auto previousHandler = originalAction->sa_flags & SA_SIGINFO
                           ? SIG_DFL
                           : originalAction->sa_handler;
  *originalAction = newAction;
  struct sigaction action{};
  action.sa_sigaction = __signal_handler;
  action.sa_flags = SA_SIGINFO;
  sigemptyset(&action.sa_mask);
  if (Libc::sigaction(signum, &action, nullptr)) {
    return SIG_ERR;
  }
  return previousHandler;
}

__attribute__((visibility("default"))) int
sigaction(
  int signum,
  const struct sigaction* newAction,
  struct sigaction* oldAction
) {
  if (!Client::INITIALIZED) {
    Libc::init();
  }
  switch (signum) {
    case SIGSEGV:
    case SIGABRT:
    case SIGBUS:
      break;
    default:
      return Libc::sigaction(signum, newAction, oldAction);
  }
  if (oldAction != nullptr) {
    int result = Libc::sigaction(signum, nullptr, oldAction);
    if (result) {
      return result;
    }
  }
  if (newAction == nullptr) {
    return 0;
  }
  switch (signum) {
    case SIGSEGV:
      originalSigsegv = *newAction;
      break;
    case SIGABRT:
      originalSigabrt = *newAction;
      break;
    case SIGBUS:
      originalSigbus = *newAction;
      break;
  }
  struct sigaction action{};
  action.sa_sigaction = __signal_handler;
  action.sa_flags = SA_SIGINFO;
  sigemptyset(&action.sa_mask);
  return Libc::sigaction(signum, &action, nullptr);
}
#endif
#endif

__attribute__((visibility("default"))) int
__libc_start_main(
  int (*_main)(int, char**, char**),
  int argc,
  char** argv,
  int (*init)(int, char**, char**),
  void (*fini)(void),
  void (*rtld_fini)(void),
  void* stack_end
) {
  if (Client::FAILED_INIT) {
    safe_stderr_write("blight_client failed init\n");
    return EXIT_FAILURE;
  }
  auto func_main =
    (decltype(&__libc_start_main))dlsym(RTLD_NEXT, "__libc_start_main");
  _DEBUG("Starting main(%d, ...)", argc);
  auto res = func_main(_main, argc, argv, init, fini, rtld_fini, stack_end);
  _DEBUG("Main exit code: %d", res);
  if (!Client::isFbEnabled()) {
    Blight::exitExclusiveMode();
  }
  return res;
}
}
