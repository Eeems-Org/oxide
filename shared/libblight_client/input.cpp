#include "input.h"
#include "fb.h"
#include "libc.h"
#include "state.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <libblight/debug.h>
#include <linux/input-event-codes.h>
#include <linux/prctl.h>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/poll.h>
#include <sys/prctl.h>
#include <sys/select.h>
#include <vector>

#include <cstddef>
#include <cstdio>

static constexpr int RM1_PEN_WIDTH = 20967;
static constexpr int RM1_PEN_HEIGHT = 15725;
static constexpr int RM1_PEN_PRESSURE = 4095;
static constexpr int RM1_PEN_DISTANCE = 255;
static constexpr int RM1_MIN_TILT_X = -9000;
static constexpr int RM1_MAX_TILT_X = 9000;
static constexpr int RM1_MIN_TILT_Y = -9000;
static constexpr int RM1_MAX_TILT_Y = 9000;

static constexpr int RM1_TOUCH_WIDTH = 767;
static constexpr int RM1_TOUCH_HEIGHT = 1023;
static constexpr int RM1_TOUCH_PRESSURE = 255;
static constexpr int RM1_TOUCH_DISTANCE = 255;
static constexpr int RM1_MIN_ORIENTATION = -127;
static constexpr int RM1_MAX_ORIENTATION = 127;
static constexpr int RM1_TOUCH_MAJOR = 255;
static constexpr int RM1_TOUCH_MINOR = 255;

static constexpr float PI = 3.14159265358979323846f;

#define BITS_PER_LONG (sizeof(long) * 8)
#define NBITS(x) ((((x) - 1) / BITS_PER_LONG) + 1)
#define OFF(x) ((x) % BITS_PER_LONG)
#define LONG(x) ((x) / BITS_PER_LONG)
#define test_bit(bit, array) ((array[LONG(bit)] >> OFF(bit)) & 1)

extern "C" void
__chk_fail(void) __attribute__((noreturn));

namespace Input {
  std::map<int, DeviceMap> deviceDescriptors{};
  std::map<unsigned short, DeviceInfo*> devices{};
  std::map<int, std::map<int, struct epoll_event>> epollMap{};
  std::mutex mutex{};
  Transform penTransform;
  Transform touchTransform;

  DeviceInfo::DeviceInfo()
    : DeviceInfo(0, -1, InputType::Unknown, nullptr) {}

  DeviceInfo::DeviceInfo(
    unsigned short device,
    int fd,
    InputType type,
    std::shared_ptr<Blight::input_buffer_t> inputBuffer
  )
    : device{device}
    , fd{fd}
    , eventFd{-1}
    , type{type}
    , state{}
    , minimums{}
    , maximums{}
    , inputBuffer{inputBuffer}
    , ringBuffer{nullptr}
    , thread{nullptr}
    , stopRequested{false} {}

  DeviceInfo::~DeviceInfo() {
    _DEBUG("event%d device info destructor", device);
    stop();
  }
  void DeviceInfo::stop() {
    _DEBUG("Input[%d] Stopping", device);
    stopRequested = true;
    if (inputBuffer != nullptr) {
      _DEBUG("Input[%d] Interrupting buffer", device);
      inputBuffer->ringBuffer->interrupt();
    }
    if (thread != nullptr && thread->joinable()) {
      _DEBUG("Input[%d] Waiting for thread", device);
      thread->join();
    }
    thread = nullptr;
    _DEBUG("Input[%d] Stopped", device);
  }
  std::optional<input_event> DeviceInfo::read(bool blocking) {
    std::optional<input_event> maybe;
    if (blocking) {
      maybe = ringBuffer->wait_for_values();
    } else {
      maybe = ringBuffer->take();
    }
    if (maybe.has_value()) {
      uint64_t val;
      while (Libc::read(eventFd, &val, sizeof(val)) < 0 && errno == EAGAIN) {
        struct pollfd pfd = {eventFd, POLLIN, 0};
        Libc::poll(&pfd, 1, 1);
      }
    }
    return maybe;
  }
  void DeviceInfo::write(const input_event& event) {
    ringBuffer->insert(event);
    uint64_t val = 1;
    while (Libc::write(eventFd, &val, sizeof(val)) < 0 &&
           (errno == EINTR || errno == EAGAIN)) {
    }
  }

  int getEventFd(int fd) {
    if (!deviceDescriptors.contains(fd)) {
      return -1;
    }
    auto info = deviceDescriptors[fd];
    if (!devices.contains(info.device)) {
      return -1;
    }
    return devices.at(info.device)->eventFd;
  }

  int getInputFdByEventFd(int eventFd) {
    for (auto [device, info] : devices) {
      if (info->eventFd != eventFd) {
        continue;
      }
      for (auto& [inputFd, descriptor] : deviceDescriptors) {
        if (descriptor.device == device) {
          return inputFd;
        }
      }
    }
    return -1;
  }

  inline bool checkBitSet(int fd, int type, int i) {
    unsigned long bit[NBITS(KEY_MAX)] = {0};
    Libc::ioctl(fd, EVIOCGBIT(type, KEY_MAX), bit);
    return test_bit(i, bit);
  }

  InputType classify(int fd) {
    int version;
    if (Libc::ioctl(fd, EVIOCGVERSION, &version)) {
      _WARN("Failed to classify fd %d: %s", fd, std::strerror(errno));
      return Invalid;
    }
    unsigned long bit[EV_MAX / sizeof(unsigned long) + 1] = {0};
    Libc::ioctl(fd, EVIOCGBIT(0, EV_MAX), bit);
    if (test_bit(EV_KEY, bit)) {
      if (checkBitSet(fd, EV_KEY, BTN_STYLUS) && test_bit(EV_ABS, bit)) {
        return Wacom;
      }
      if (checkBitSet(fd, EV_KEY, KEY_POWER)) {
        return Buttons;
      }
    }
    if (checkBitSet(fd, EV_ABS, ABS_MT_SLOT)) {
      return Touch;
    }
    return Unknown;
  }

  void getAbsInfo(int fd, DeviceInfo& info) {
    switch (info.type) {
      case Wacom: {
        input_absinfo absInfo = {};
        if (Libc::ioctl(fd, EVIOCGABS(ABS_X), &absInfo) >= 0) {
          info.minimums.x = absInfo.minimum;
          info.maximums.x = absInfo.maximum;
        } else {
          _WARN(
            "Unable to get ABS_X range for event%d: %s",
            info.device,
            std::strerror(errno)
          );
        }
        if (Libc::ioctl(fd, EVIOCGABS(ABS_Y), &absInfo) >= 0) {
          info.minimums.y = absInfo.minimum;
          info.maximums.y = absInfo.maximum;
        } else {
          _WARN(
            "Unable to get ABS_Y range for event%d: %s",
            info.device,
            std::strerror(errno)
          );
        }
        if (Libc::ioctl(fd, EVIOCGABS(ABS_PRESSURE), &absInfo) >= 0) {
          info.minimums.pressure = absInfo.minimum;
          info.maximums.pressure = absInfo.maximum;
        } else {
          _WARN(
            "Unable to get ABS_PRESSURE range for event%d: %s",
            info.device,
            std::strerror(errno)
          );
        }
        if (Libc::ioctl(fd, EVIOCGABS(ABS_DISTANCE), &absInfo) >= 0) {
          info.minimums.distance = absInfo.minimum;
          info.maximums.distance = absInfo.maximum;
        } else {
          _WARN(
            "Unable to get ABS_DISTANCE range for event%d: %s",
            info.device,
            std::strerror(errno)
          );
        }
        if (Libc::ioctl(fd, EVIOCGABS(ABS_TILT_X), &absInfo) >= 0) {
          info.minimums.tiltX = absInfo.minimum;
          info.maximums.tiltX = absInfo.maximum;
        } else {
          _WARN(
            "Unable to get ABS_TILT_X range for event%d: %s",
            info.device,
            std::strerror(errno)
          );
        }
        if (Libc::ioctl(fd, EVIOCGABS(ABS_TILT_Y), &absInfo) >= 0) {
          info.minimums.tiltY = absInfo.minimum;
          info.maximums.tiltY = absInfo.maximum;
        } else {
          _WARN(
            "Unable to get ABS_TILT_Y range for event%d: %s",
            info.device,
            std::strerror(errno)
          );
        }
        break;
      }
      case Touch: {
        input_absinfo absInfo = {};
        if (Libc::ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &absInfo) >= 0) {
          info.minimums.x = absInfo.minimum;
          info.maximums.x = absInfo.maximum;
        } else {
          _WARN(
            "Unable to get ABS_MT_POSITION_X range for event%d: %s",
            info.device,
            std::strerror(errno)
          );
        }
        if (Libc::ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &absInfo) >= 0) {
          info.minimums.y = absInfo.minimum;
          info.maximums.y = absInfo.maximum;
        } else {
          _WARN(
            "Unable to get ABS_MT_POSITION_Y range for event%d: %s",
            info.device,
            std::strerror(errno)
          );
        }
        if (Libc::ioctl(fd, EVIOCGABS(ABS_MT_ORIENTATION), &absInfo) >= 0) {
          info.minimums.orientation = absInfo.minimum;
          info.maximums.orientation = absInfo.maximum;
        } else {
          _WARN(
            "Unable to get ABS_MT_ORIENTATION range for event%d: %s",
            info.device,
            std::strerror(errno)
          );
        }
        if (Libc::ioctl(fd, EVIOCGABS(ABS_MT_TOUCH_MAJOR), &absInfo) >= 0) {
          info.minimums.major = absInfo.minimum;
          info.maximums.major = absInfo.maximum;
        } else {
          _WARN(
            "Unable to get ABS_MT_TOUCH_MAJOR range for event%d: %s",
            info.device,
            std::strerror(errno)
          );
        }
        if (Libc::ioctl(fd, EVIOCGABS(ABS_MT_TOUCH_MINOR), &absInfo) >= 0) {
          info.minimums.minor = absInfo.minimum;
          info.maximums.minor = absInfo.maximum;
        } else {
          _WARN(
            "Unable to get ABS_MT_TOUCH_MINOR range for event%d: %s",
            info.device,
            std::strerror(errno)
          );
        }
        break;
      }
      default:
        break;
    }
  }
  const std::string typeName(InputType type) {
    switch (type) {
      case Unknown:
        return "Unknown";
      case Touch:
        return "Touch";
      case Wacom:
        return "Wacom";
      case Buttons:
        return "Buttons";
      default:
        return "Invalid";
    }
  }

  bool init() {
    _DEBUG("Initializing input");
    if (!Client::isFakeRM1Input()) {
      _DEBUG("Not faking rM1 input, continuing");
      return true;
    }
    switch (Client::deviceType) {
      case Client::DeviceType::RM1:
        touchTransform = {.invertX = false, .invertY = false, .rotation = 0.0f};
        penTransform = {.invertX = false, .invertY = false, .rotation = 0.0f};
        break;
      case Client::DeviceType::RM2:
        touchTransform = {.invertX = true, .invertY = false, .rotation = 0.0f};
        penTransform = {.invertX = false, .invertY = false, .rotation = 0.0f};
        break;
      case Client::DeviceType::RMPP:
        touchTransform = {
          .invertX = false, .invertY = false, .rotation = 180.0f
        };
        penTransform = {.invertX = false, .invertY = false, .rotation = 90.0f};
        break;
      case Client::DeviceType::RMPPM:
        touchTransform = {
          .invertX = false, .invertY = false, .rotation = 180.0f
        };
        penTransform = {.invertX = false, .invertY = false, .rotation = 90.0f};
        break;
      case Client::DeviceType::RMPPURE:
        touchTransform = {
          .invertX = false, .invertY = false, .rotation = 180.0f
        };
        penTransform = {.invertX = false, .invertY = false, .rotation = 90.0f};
        break;
      default:
        _WARN("Unknown device type, unable to force rM1 input")
        return false;
    }
    if (Client::forceInvertTouchX()) {
      touchTransform.invertX = true;
    }
    _DEBUG(
      "pen: invertX=%s, invertY=%s, rotation=%f",
      penTransform.invertX ? "true" : "false",
      penTransform.invertY ? "true" : "false",
      penTransform.rotation
    );
    _DEBUG(
      "touch: invertX=%s, invertY=%s, rotation=%f",
      touchTransform.invertX ? "true" : "false",
      touchTransform.invertY ? "true" : "false",
      touchTransform.rotation
    );
    _DEBUG("Remapping input devices");
    DIR* dir = opendir("/dev/input");
    if (dir == nullptr) {
      _WARN("Unable to open /dev/input: %s", std::strerror(errno));
      return false;
    }
    dirent* entry;
    while ((entry = Libc::readdir(dir)) != nullptr) {
      std::string name(entry->d_name);
      if (name.rfind("event", 0) != 0) {
        continue;
      }
      std::string path = "/dev/input/" + name;
      int fd = Libc::open(path.c_str(), O_RDONLY);
      if (fd < 0) {
        _WARN("Failed to open %s: %s", name.c_str(), std::strerror(errno));
        continue;
      }
      InputType type = classify(fd);
      unsigned short device;
      switch (type) {
        case Wacom:
          device = 0;
          break;
        case Buttons:
          device = 1;
          break;
        case Touch:
          device = 2;
          break;
        default:
          _WARN(
            "Incorrect type for %s: %s", name.c_str(), typeName(type).c_str()
          );
          Libc::close(fd);
          continue;
      }
      if (devices.contains(device)) {
        Libc::close(fd);
        _WARN("Already mapped: %s", name.c_str());
        continue;
      }
      unsigned short actualDevice;
      try {
        actualDevice = static_cast<unsigned short>(std::stoi(name.substr(5)));
      } catch (std::invalid_argument&) {
        _WARN("Resolved event device name invalid: %s", name.c_str());
        continue;
      } catch (std::out_of_range&) {
        _WARN("Resolved event device number out of range: %s", name.c_str());
        continue;
      }
      _DEBUG(
        "event%d -> event%d: %s", actualDevice, device, typeName(type).c_str()
      );
      auto& info =
        *new DeviceInfo(device, fd, type, Blight::open_input(actualDevice));
      if (info.inputBuffer == nullptr) {
        _WARN("Failed to open input buffer for event%d", actualDevice);
      }
      devices[device] = &info;
      getAbsInfo(fd, info);
      if (info.type == Wacom || info.type == Touch) {
        _DEBUG("x:  min=%d, max=%d", info.minimums.x, info.maximums.x);
        _DEBUG("y:  min=%d, max=%d", info.minimums.y, info.maximums.y);
        _DEBUG(
          "pressure:  min=%d, max=%d",
          info.minimums.pressure,
          info.maximums.pressure
        );
      }
      if (info.type == Wacom) {
        _DEBUG(
          "distance:  min=%d, max=%d",
          info.minimums.distance,
          info.maximums.distance
        );
      }
    }
    closedir(dir);
    return true;
  }

  inline int range(int max, int min) {
    int range = max - min;
    if (range <= 0) {
      return 1;
    }
    return range;
  }

  inline int scaleValue(int value, int minimum, int maximum) {
    return (value - minimum) * maximum / range(maximum, minimum);
  }

  void
  applyTransform(const DeviceInfo& info, input_event* outX, input_event* outY) {
    int targetWidth;
    int targetHeight;
    Transform transform;
    switch (info.type) {
      case Wacom:
        targetWidth = RM1_PEN_WIDTH;
        targetHeight = RM1_PEN_HEIGHT;
        transform = penTransform;
        break;
      case Touch:
        targetWidth = RM1_TOUCH_WIDTH;
        targetHeight = RM1_TOUCH_HEIGHT;
        transform = touchTransform;
        break;
      default:
        return;
    }
    int widthRange = range(info.maximums.x, info.minimums.x);
    int heightRange = range(info.maximums.y, info.minimums.y);
    float xNorm = static_cast<float>(info.state.x - info.minimums.x) /
                  static_cast<float>(widthRange);
    float yNorm = static_cast<float>(info.state.y - info.minimums.y) /
                  static_cast<float>(heightRange);
    if (FB::visibleYRatio < 1.0f) {
      if (yNorm > FB::visibleYRatio) {
        if (outX != nullptr) {
          outX->value = -1;
        }
        if (outY != nullptr) {
          outY->value = -1;
        }
        return;
      }
      yNorm /= FB::visibleYRatio;
    }
    if (FB::visibleXRatio < 1.0f) {
      if (xNorm > FB::visibleXRatio) {
        if (outX != nullptr) {
          outX->value = -1;
        }
        if (outY != nullptr) {
          outY->value = -1;
        }
        return;
      }
      xNorm /= FB::visibleXRatio;
    }
    switch (static_cast<int>(transform.rotation + 0.5f) % 360) {
      case 0:
        if (transform.invertX) {
          xNorm = 1.0f - xNorm;
        }
        if (transform.invertY) {
          yNorm = 1.0f - yNorm;
        }
        if (outX != nullptr) {
          outX->value = static_cast<int>(xNorm * targetWidth + 0.5f);
        }
        if (outY != nullptr) {
          outY->value = static_cast<int>(yNorm * targetHeight + 0.5f);
        }
        break;
      case 90: {
        float origX = xNorm;
        xNorm = 1.0f - yNorm;
        yNorm = origX;
        if (transform.invertX) {
          xNorm = 1.0f - xNorm;
        }
        if (transform.invertY) {
          yNorm = 1.0f - yNorm;
        }
        if (outX != nullptr) {
          outX->value = static_cast<int>(xNorm * targetWidth + 0.5f);
        }
        if (outY != nullptr) {
          outY->value = static_cast<int>(yNorm * targetHeight + 0.5f);
        }
        break;
      }
      case 180:
        xNorm = 1.0f - xNorm;
        yNorm = 1.0f - yNorm;
        if (transform.invertX) {
          xNorm = 1.0f - xNorm;
        }
        if (transform.invertY) {
          yNorm = 1.0f - yNorm;
        }
        if (outX != nullptr) {
          outX->value = static_cast<int>(xNorm * targetWidth + 0.5f);
        }
        if (outY != nullptr) {
          outY->value = static_cast<int>(yNorm * targetHeight + 0.5f);
        }
        break;
      case 270: {
        float origX = xNorm;
        xNorm = yNorm;
        yNorm = 1.0f - origX;
        if (transform.invertX) {
          xNorm = 1.0f - xNorm;
        }
        if (transform.invertY) {
          yNorm = 1.0f - yNorm;
        }
        if (outX != nullptr) {
          outX->value = static_cast<int>(xNorm * targetWidth + 0.5f);
        }
        if (outY != nullptr) {
          outY->value = static_cast<int>(yNorm * targetHeight + 0.5f);
        }
        break;
      }
      default: {
        float angleRadius = transform.rotation * PI / 180.0f;
        float xScaled = xNorm * static_cast<float>(targetWidth);
        float yScaled = yNorm * static_cast<float>(targetHeight);
        if (outX != nullptr) {
          outX->value = static_cast<int>(
            xScaled * cosf(angleRadius) - yScaled * sinf(angleRadius) + 0.5f
          );
          if (transform.invertX) {
            outX->value = targetWidth - outX->value;
          }
        }
        if (outY != nullptr) {
          outY->value = static_cast<int>(
            xScaled * sinf(angleRadius) + yScaled * cosf(angleRadius) + 0.5f
          );
          if (transform.invertY) {
            outY->value = targetHeight - outY->value;
          }
        }
        break;
      }
    }
  }

  void readEvents(unsigned short device) {
    char name[16];
    snprintf(name, sizeof(name), "Input[%u]", device);
    _INFO("%s thread starting", name);
    prctl(PR_SET_NAME, name, 0, 0, 0);
    nice(-10);
    cpu_set_t cpuset;
    CPU_ZERO(&cpuset);
    CPU_SET(0, &cpuset);
    pthread_setaffinity_np(pthread_self(), sizeof(cpu_set_t), &cpuset);
    bool allow_power_button = Client::isPowerButtonEnabled();
    std::vector<input_event> pending;
    auto& info = *devices.at(device);
    auto& inputBuffer = info.inputBuffer;
    auto& state = info.state;
    _DEBUG(
      "%s reading input buffer for event%d on fd %d",
      name,
      inputBuffer->device,
      inputBuffer->fd
    );
    while (info.stopRequested == false) {
      if (inputBuffer->ringBuffer->overflowed()) {
        _WARN("%s overflowed", name);
        inputBuffer->read();
        info.write({.type = EV_SYN, .code = SYN_DROPPED, .value = 1});
        pending.clear();
      }
      auto maybe = inputBuffer->read(true);
      if (!maybe.has_value()) {
        _DEBUG(
          "%s interrupted: %s", name, info.stopRequested ? "stop" : "continue"
        );
        continue;
      }
      input_event event = maybe.value();
      if (
        !allow_power_button && event.type == EV_KEY && event.code == KEY_POWER
      ) {
        event.value = 0;
      }
      if (!Client::isFakeRM1Input()) {
        info.write(event);
        continue;
      }
      pending.push_back(event);
      if (!(event.type == EV_SYN && event.code == SYN_REPORT)) {
        continue;
      }
      switch (info.type) {
        case Wacom: {
          input_event* xEvent = nullptr;
          input_event* yEvent = nullptr;
          for (auto& previousEvent : pending) {
            switch (previousEvent.type) {
              case EV_ABS:
                switch (previousEvent.code) {
                  case ABS_PRESSURE:
                    state.pressure = previousEvent.value;
                    previousEvent.value = scaleValue(
                      previousEvent.value,
                      info.minimums.pressure,
                      info.maximums.pressure
                    );
                    break;
                  case ABS_DISTANCE:
                    state.distance = previousEvent.value;
                    previousEvent.value = scaleValue(
                      previousEvent.value,
                      info.minimums.distance,
                      info.maximums.distance
                    );
                    break;
                  case ABS_TILT_X:
                    state.tiltX = previousEvent.value;
                    previousEvent.value = scaleValue(
                      previousEvent.value,
                      info.minimums.tiltX,
                      info.maximums.tiltX
                    );
                    break;
                  case ABS_TILT_Y:
                    state.tiltY = previousEvent.value;
                    previousEvent.value = scaleValue(
                      previousEvent.value,
                      info.minimums.tiltY,
                      info.maximums.tiltY
                    );
                    break;
                  case ABS_X:
                    state.x = previousEvent.value;
                    xEvent = &previousEvent;
                    break;
                  case ABS_Y:
                    state.y = previousEvent.value;
                    yEvent = &previousEvent;
                    break;
                  default:
                    break;
                }
              default:
                break;
            }
          }
          if (xEvent == nullptr && yEvent == nullptr) {
            break;
          }
          applyTransform(info, xEvent, yEvent);
          _DEBUG(
            "pen (%d,  %d) -> (%d, %d)",
            state.x,
            state.y,
            xEvent == nullptr ? state.x : xEvent->value,
            yEvent == nullptr ? state.y : yEvent->value
          );
          break;
        }
        case Touch: {
          input_event* xEvent = nullptr;
          input_event* yEvent = nullptr;
          for (auto& previousEvent : pending) {
            switch (previousEvent.type) {
#ifdef __aarch64__
              case EV_KEY:
                switch (previousEvent.code) {
                  case BTN_TOUCH:
                    state.pressure = previousEvent.value
                                       ? info.maximums.pressure
                                       : info.minimums.pressure;
                    previousEvent.value =
                      previousEvent.value ? RM1_TOUCH_PRESSURE : 0;
                    previousEvent.type = EV_ABS;
                    previousEvent.code = ABS_MT_PRESSURE;
                    break;
                  default:
                    break;
                }
                break;
#endif
              case EV_ABS:
                switch (previousEvent.code) {
                  case ABS_MT_PRESSURE:
                    state.pressure = previousEvent.value;
                    previousEvent.value = scaleValue(
                      previousEvent.value,
                      info.minimums.pressure,
                      info.maximums.pressure
                    );
                    break;
                  case ABS_MT_DISTANCE:
                    state.distance = previousEvent.value;
                    previousEvent.value = scaleValue(
                      previousEvent.value,
                      info.minimums.distance,
                      info.maximums.distance
                    );
                    break;
                  case ABS_MT_ORIENTATION:
                    state.orientation = previousEvent.value;
                    previousEvent.value = scaleValue(
                      previousEvent.value,
                      info.minimums.orientation,
                      info.maximums.orientation
                    );
                    break;
                  case ABS_MT_TOUCH_MAJOR:
                    state.major = previousEvent.value;
                    previousEvent.value = scaleValue(
                      previousEvent.value,
                      info.minimums.major,
                      info.maximums.major
                    );
                    break;
                  case ABS_MT_TOUCH_MINOR:
                    state.minor = previousEvent.value;
                    previousEvent.value = scaleValue(
                      previousEvent.value,
                      info.minimums.minor,
                      info.maximums.minor
                    );
                    break;
                  case ABS_MT_POSITION_X:
                    state.x = previousEvent.value;
                    xEvent = &previousEvent;
                    break;
                  case ABS_MT_POSITION_Y:
                    state.y = previousEvent.value;
                    yEvent = &previousEvent;
                    break;
                  default:
                    break;
                }
                break;
              default:
                break;
            }
          }
          if (xEvent == nullptr && yEvent == nullptr) {
            break;
          }
          applyTransform(info, xEvent, yEvent);
          _DEBUG(
            "touch (%d, %d) -> (%d, %d)",
            state.x,
            state.y,
            xEvent == nullptr ? state.x : xEvent->value,
            yEvent == nullptr ? state.y : yEvent->value
          );
          break;
        }
        default:
          break;
      }
      for (auto& pendingEvent : pending) {
        if (
          pendingEvent.type == EV_ABS &&
          (pendingEvent.code == ABS_X || pendingEvent.code == ABS_Y ||
           pendingEvent.code == ABS_MT_POSITION_X ||
           pendingEvent.code == ABS_MT_POSITION_Y) &&
          pendingEvent.value == -1
        ) {
          continue;
        }
        info.write(pendingEvent);
      }
      pending.clear();
    }
    _INFO("%s thread exiting", name);
  }

  bool isInputFd(int fd) {
    std::scoped_lock lock(mutex);
    return deviceDescriptors.contains(fd);
  }

  int open(const std::string& path, int flags) {
    std::string basePath(basename(path.c_str()));
    unsigned short device;
    try {
      device = static_cast<unsigned short>(stoi(basePath.substr(5)));
    } catch (std::invalid_argument&) {
      _WARN("Resolved event device name invalid: %s", basePath.c_str());
      errno = EIO;
      return -1;
    } catch (std::out_of_range&) {
      _WARN("Resolved event device number out of range: %s", basePath.c_str());
      errno = EIO;
      return -1;
    }
    if (Client::isFakeRM1Input() && device > 2) {
      errno = ENOENT;
      return -1;
    }
    int fd = Libc::open(path.c_str(), O_RDONLY);
    if (fd < 0) {
      return -1;
    }
    if (!devices.contains(device)) {
      InputType type = classify(fd);
      auto& info =
        *new DeviceInfo(device, fd, type, Blight::open_input(device));
      if (info.inputBuffer == nullptr) {
        _WARN(
          "Failed to open server buffer for device %d: %s",
          device,
          std::strerror(errno)
        );
        auto _errno = errno;
        ::close(fd);
        errno = _errno;
        return -1;
      }
      devices[device] = &info;
      getAbsInfo(fd, info);
      _DEBUG("event%d: %s", device, typeName(info.type).c_str());
      _DEBUG("x:  min=%d, max=%d", info.minimums.x, info.maximums.x);
      _DEBUG("y:  min=%d, max=%d", info.minimums.y, info.maximums.y);
      _DEBUG(
        "pressure:  min=%d, max=%d",
        info.minimums.pressure,
        info.maximums.pressure
      );
      _DEBUG(
        "distance:  min=%d, max=%d",
        info.minimums.distance,
        info.maximums.distance
      );
    }
    auto& info = *devices.at(device);
    if (info.ringBuffer == nullptr) {
      auto [_fd, buffer] = Blight::EvdevRingBuffer::createSharedMemory(true);
      if (buffer == nullptr) {
        auto _errno = errno;
        ::close(fd);
        errno = _errno;
        return -1;
      }
      close(_fd);
      info.ringBuffer = std::shared_ptr<Blight::EvdevRingBuffer>(buffer);
    }
    if (info.eventFd == -1) {
      int eventFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC | EFD_SEMAPHORE);
      if (eventFd < 0) {
        _WARN("Failed to create eventfd: %s", std::strerror(errno));
        auto _errno = errno;
        ::close(fd);
        errno = _errno;
        return -1;
      }
      info.eventFd = eventFd;
    }
    if (info.thread == nullptr) {
      info.stopRequested = false;
      info.thread = std::make_shared<std::thread>(readEvents, device);
    }
    {
      std::scoped_lock lock{mutex};
      deviceDescriptors[fd] = {device, flags};
    }
    return fd;
  }

  int close(int fd) {
    _DEBUG("Closing input fd %d", fd);
    bool stop = false;
    unsigned short device;
    {
      std::scoped_lock lock(mutex);
      if (!deviceDescriptors.contains(fd)) {
        return Libc::close(fd);
      }
      device = deviceDescriptors[fd].device;
      if (devices.contains(device)) {
        int eventFd = devices.at(device)->eventFd;
        for (auto& [epfd, track] : epollMap) {
          Libc::epollCtl(epfd, EPOLL_CTL_DEL, eventFd, nullptr);
          track.erase(eventFd);
        }
      }
      deviceDescriptors.erase(fd);
      if (
        std::none_of(
          deviceDescriptors.begin(),
          deviceDescriptors.end(),
          [device](const auto& entry) { return entry.second.device == device; }
        )
      ) {
        stop = true;
      }
    }
    if (stop && devices.contains(device)) {
      devices.at(device)->stop();
    }
    return Libc::close(fd);
  }

  inline int
  rm1AbsInfo(int fd, unsigned long request, char* ptr, int min, int max) {
    auto abs = reinterpret_cast<struct input_absinfo*>(ptr);
    memset(abs, 0, sizeof(*abs));
    Libc::ioctl(fd, request, ptr);
    abs->minimum = min;
    abs->maximum = max;
    abs->value = scaleValue(abs->value, min, max);
    return 0;
  }

#define IS_IOCTL(expected) expected == (request & ~(0x3FFFUL << 16))

  int ioctlv(int fd, unsigned long request, char* ptr) {
    switch (request) {
      case EVIOCGRAB:
        _DEBUG("input ioctl %d EVIOCGRAB", fd);
        return 0;
      case EVIOCREVOKE:
        _DEBUG("input ioctl %d EVIOCREVOKE", fd);
        return 0;
      default:
        break;
    }
    if (!Client::isFakeRM1Input()) {
      _DEBUG("input ioctl %d %lu", fd, request);
      return Libc::ioctl(fd, request, ptr);
    }
    unsigned short device;
    {
      std::scoped_lock lock{mutex};
      if (!deviceDescriptors.contains(fd)) {
        errno = EBADF;
        return -1;
      }
      device = deviceDescriptors[fd].device;
      if (!devices.contains(device)) {
        errno = EBADF;
        return -1;
      }
      fd = devices.at(device)->fd;
    }
    if (IS_IOCTL(EVIOCGNAME(0))) {
      _DEBUG("input ioctl %d EVIOCGNAME", fd);
      size_t bufSize = (request >> 16) & 0x3FFF;
      const char* name = nullptr;
      switch (device) {
        case 0:
          name = "Wacom I2C Digitizer";
          break;
        case 1:
          name = "gpio-keys";
          break;
        case 2:
          name = "cyttsp5_mt";
          break;
        default:
          name = "(none)";
          break;
      }
      size_t nameLen = strlen(name);
      size_t copyLen = nameLen;
      if (bufSize > 0 && copyLen >= bufSize) {
        copyLen = bufSize - 1;
      }
      memcpy(ptr, name, copyLen);
      ptr[copyLen] = '\0';
      return 0;
    }
    switch (device) {
      case 0:
        if (IS_IOCTL(EVIOCGBIT(0, 0))) {
          _DEBUG("input ioctl /dev/input/event0 EVIOCGBIT");
          memset(ptr, 0, NBITS(EV_MAX));
          auto bits = reinterpret_cast<unsigned long*>(ptr);
          bits[LONG(EV_ABS)] |= (1UL << OFF(EV_ABS));
          bits[LONG(EV_KEY)] |= (1UL << OFF(EV_KEY));
          bits[LONG(EV_SYN)] |= (1UL << OFF(EV_SYN));
          return 0;
        }
        if (IS_IOCTL(EVIOCGBIT(EV_ABS, 0))) {
          _DEBUG("input ioctl /dev/input/event0 EVIOCGBIT(EV_ABS)");
          memset(ptr, 0, NBITS(ABS_MAX));
          auto bits = reinterpret_cast<unsigned long*>(ptr);
          bits[LONG(ABS_X)] |= (1UL << OFF(ABS_X));
          bits[LONG(ABS_Y)] |= (1UL << OFF(ABS_Y));
          bits[LONG(ABS_PRESSURE)] |= (1UL << OFF(ABS_PRESSURE));
          bits[LONG(ABS_DISTANCE)] |= (1UL << OFF(ABS_DISTANCE));
          bits[LONG(ABS_TILT_X)] |= (1UL << OFF(ABS_TILT_X));
          bits[LONG(ABS_TILT_Y)] |= (1UL << OFF(ABS_TILT_Y));
          return 0;
        }
        if (IS_IOCTL(EVIOCGBIT(EV_KEY, 0))) {
          _DEBUG("input ioctl /dev/input/event0 EVIOCGBIT(EV_KEY)");
          memset(ptr, 0, NBITS(KEY_MAX));
          auto bits = reinterpret_cast<unsigned long*>(ptr);
          bits[LONG(BTN_TOOL_PEN)] |= (1UL << OFF(BTN_TOOL_PEN));
          bits[LONG(BTN_TOOL_RUBBER)] |= (1UL << OFF(BTN_TOOL_RUBBER));
          bits[LONG(BTN_TOUCH)] |= (1UL << OFF(BTN_TOUCH));
          bits[LONG(BTN_STYLUS)] |= (1UL << OFF(BTN_STYLUS));
          bits[LONG(BTN_STYLUS2)] |= (1UL << OFF(BTN_STYLUS2));
          return 0;
        }
        switch (request) {
          case EVIOCGABS(ABS_X):
            _DEBUG("input ioctl /dev/input/event0 EVIOCGABS(ABS_X)");
            return rm1AbsInfo(fd, request, ptr, 0, RM1_PEN_WIDTH);
          case EVIOCGABS(ABS_Y):
            _DEBUG("input ioctl /dev/input/event0 EVIOCGABS(ABS_Y)");
            return rm1AbsInfo(fd, request, ptr, 0, RM1_PEN_HEIGHT);
          case EVIOCGABS(ABS_PRESSURE):
            _DEBUG("input ioctl /dev/input/event0 EVIOCGABS(ABS_PRESSURE)");
            return rm1AbsInfo(fd, request, ptr, 0, RM1_PEN_PRESSURE);
          case EVIOCGABS(ABS_DISTANCE):
            _DEBUG("input ioctl /dev/input/event0 EVIOCGABS(ABS_DISTANCE)");
            return rm1AbsInfo(fd, request, ptr, 0, RM1_PEN_DISTANCE);
          case EVIOCGABS(ABS_TILT_X):
            _DEBUG("input ioctl /dev/input/event0 EVIOCGABS(ABS_TILT_X)");
            return rm1AbsInfo(fd, request, ptr, RM1_MIN_TILT_X, RM1_MAX_TILT_X);
          case EVIOCGABS(ABS_TILT_Y):
            _DEBUG("input ioctl /dev/input/event0 EVIOCGABS(ABS_TILT_Y)");
            return rm1AbsInfo(fd, request, ptr, RM1_MIN_TILT_Y, RM1_MAX_TILT_Y);
          default:
            _DEBUG("input ioctl /dev/input/event0 %lu", request);
            return Libc::ioctl(fd, request, ptr);
        }
        break;
      case 1:
        if (IS_IOCTL(EVIOCGBIT(0, 0))) {
          _DEBUG("input ioctl /dev/input/event1 EVIOCGBIT(0)");
          memset(ptr, 0, NBITS(EV_MAX));
          auto bits = reinterpret_cast<unsigned long*>(ptr);
          bits[LONG(EV_KEY)] |= (1UL << OFF(EV_KEY));
          bits[LONG(EV_SYN)] |= (1UL << OFF(EV_SYN));
          return 0;
        }
        if (IS_IOCTL(EVIOCGBIT(EV_KEY, 0))) {
          _DEBUG("input ioctl /dev/input/event1 EVIOCGBIT(EV_KEY)");
          memset(ptr, 0, NBITS(KEY_MAX));
          auto bits = reinterpret_cast<unsigned long*>(ptr);
          bits[LONG(KEY_POWER)] |= (1UL << OFF(KEY_POWER));
          bits[LONG(KEY_LEFT)] |= (1UL << OFF(KEY_LEFT));
          bits[LONG(KEY_RIGHT)] |= (1UL << OFF(KEY_RIGHT));
          bits[LONG(KEY_HOME)] |= (1UL << OFF(KEY_HOME));
          bits[LONG(KEY_WAKEUP)] |= (1UL << OFF(KEY_WAKEUP));
          return 0;
        }
        _DEBUG("input ioctl /dev/input/event1 %lu", request);
        return Libc::ioctl(fd, request, ptr);
      case 2:
        if (IS_IOCTL(EVIOCGBIT(0, 0))) {
          _DEBUG("input ioctl /dev/input/event2 EVIOCGBIT");
          memset(ptr, 0, NBITS(EV_MAX));
          auto bits = reinterpret_cast<unsigned long*>(ptr);
          bits[LONG(EV_ABS)] |= (1UL << OFF(EV_ABS));
          bits[LONG(EV_REL)] |= (1UL << OFF(EV_REL));
          bits[LONG(EV_KEY)] |= (1UL << OFF(EV_KEY));
          bits[LONG(EV_SYN)] |= (1UL << OFF(EV_SYN));
          return 0;
        }
        if (IS_IOCTL(EVIOCGBIT(EV_ABS, 0))) {
          _DEBUG("input ioctl /dev/input/event2 EVIOCGBIT(EV_ABS)");
          memset(ptr, 0, NBITS(ABS_MAX));
          auto bits = reinterpret_cast<unsigned long*>(ptr);
          bits[LONG(ABS_DISTANCE)] |= (1UL << OFF(ABS_DISTANCE));
          bits[LONG(ABS_MT_SLOT)] |= (1UL << OFF(ABS_MT_SLOT));
          bits[LONG(ABS_MT_TOUCH_MAJOR)] |= (1UL << OFF(ABS_MT_TOUCH_MAJOR));
          bits[LONG(ABS_MT_TOUCH_MINOR)] |= (1UL << OFF(ABS_MT_TOUCH_MINOR));
          bits[LONG(ABS_MT_ORIENTATION)] |= (1UL << OFF(ABS_MT_ORIENTATION));
          bits[LONG(ABS_MT_POSITION_X)] |= (1UL << OFF(ABS_MT_POSITION_X));
          bits[LONG(ABS_MT_POSITION_Y)] |= (1UL << OFF(ABS_MT_POSITION_Y));
          bits[LONG(ABS_MT_TOOL_TYPE)] |= (1UL << OFF(ABS_MT_TOOL_TYPE));
          bits[LONG(ABS_MT_TRACKING_ID)] |= (1UL << OFF(ABS_MT_TRACKING_ID));
          bits[LONG(ABS_MT_PRESSURE)] |= (1UL << OFF(ABS_MT_PRESSURE));
          return 0;
        }
        if (IS_IOCTL(EVIOCGBIT(EV_KEY, 0))) {
          _DEBUG("input ioctl /dev/input/event2 EVIOCGBIT(EV_KEY)");
          memset(ptr, 0, NBITS(KEY_MAX));
          return 0;
        }
        if (IS_IOCTL(EVIOCGBIT(EV_REL, 0))) {
          _DEBUG("input ioctl /dev/input/event2 EVIOCGBIT(EV_REL)");
          memset(ptr, 0, NBITS(REL_MAX));
          return 0;
        }
        if (IS_IOCTL(EVIOCGBIT(EV_SYN, 0))) {
          _DEBUG("input ioctl /dev/input/event2 EVIOCGBIT(EV_SYN)");
          memset(ptr, 0, NBITS(SYN_MAX));
          return 0;
        }
        switch (request) {
          case EVIOCGABS(ABS_MT_POSITION_X):
            _DEBUG(
              "input ioctl /dev/input/event2 EVIOCGABS(ABS_MT_POSITION_X)"
            );
            return rm1AbsInfo(fd, request, ptr, 0, RM1_TOUCH_WIDTH);
          case EVIOCGABS(ABS_MT_POSITION_Y):
            _DEBUG(
              "input ioctl /dev/input/event2 EVIOCGABS(ABS_MT_POSITION_Y)"
            );
            return rm1AbsInfo(fd, request, ptr, 0, RM1_TOUCH_HEIGHT);
          case EVIOCGABS(ABS_MT_PRESSURE):
            _DEBUG("input ioctl /dev/input/event2 EVIOCGABS(ABS_MT_PRESSURE)");
            return rm1AbsInfo(fd, request, ptr, 0, RM1_TOUCH_PRESSURE);
          case EVIOCGABS(ABS_DISTANCE):
            _DEBUG("input ioctl /dev/input/event2 EVIOCGABS(ABS_DISTANCE)");
            return rm1AbsInfo(fd, request, ptr, 0, RM1_TOUCH_DISTANCE);
          case EVIOCGABS(ABS_MT_ORIENTATION):
            _DEBUG(
              "input ioctl /dev/input/event2 EVIOCGABS(ABS_MT_ORIENTATION)"
            );
            return rm1AbsInfo(
              fd, request, ptr, RM1_MIN_ORIENTATION, RM1_MAX_ORIENTATION
            );
          default:
            _DEBUG("input ioctl /dev/input/event2 %lu", request);
            return Libc::ioctl(fd, request, ptr);
        }
        break;
      default:
        if (IS_IOCTL(EVIOCGBIT(0, 0))) {
          _DEBUG(
            "input ioctl /dev/input/event%d "
            "EVIOCGBIT(0)",
            device
          );
          memset(ptr, 0, NBITS(EV_MAX));
          return 0;
        }
        if (IS_IOCTL(EVIOCGBIT(EV_ABS, 0))) {
          _DEBUG(
            "input ioctl /dev/input/event%d "
            "EVIOCGBIT(EV_ABS)",
            device
          );
          memset(ptr, 0, NBITS(ABS_MAX));
          return 0;
        }
        if (IS_IOCTL(EVIOCGBIT(EV_KEY, 0))) {
          _DEBUG(
            "input ioctl /dev/input/event%d "
            "EVIOCGBIT(EV_KEY)",
            device
          );
          memset(ptr, 0, NBITS(KEY_MAX));
          return 0;
        }
        if (IS_IOCTL(EVIOCGBIT(EV_REL, 0))) {
          _DEBUG(
            "input ioctl /dev/input/event%d "
            "EVIOCGBIT(EV_REL)",
            device
          );
          memset(ptr, 0, NBITS(REL_MAX));
          return 0;
        }
        if (IS_IOCTL(EVIOCGBIT(EV_SYN, 0))) {
          _DEBUG(
            "input ioctl /dev/input/event%d "
            "EVIOCGBIT(EV_SYN)",
            device
          );
          memset(ptr, 0, NBITS(SYN_MAX));
          return 0;
        }
        if (IS_IOCTL(EVIOCGPROP(0))) {
          _DEBUG("input ioctl /dev/input/event%d EVIOCGPROP", device);
          memset(ptr, 0, NBITS(INPUT_PROP_MAX));
          return 0;
        }
        break;
    }
    _DEBUG("input ioctl /dev/input/event%d %lu", device, request);
    return Libc::ioctl(fd, request, ptr);
  }

  ssize_t read(int fd, void* buf, size_t size, size_t buflen) {
    _DEBUG("read %d %d", fd, size);
    if (size < sizeof(input_event)) {
      _WARN("Trying to read too small of an amount from an input fd: %d", size)
      errno = EINVAL;
      return -1;
    }
    if (size > buflen) {
      __chk_fail();
    }
    int device;
    int flags;
    {
      std::scoped_lock lock(mutex);
      auto& info = deviceDescriptors[fd];
      device = info.device;
      flags = info.flags;
    }
    auto* events = static_cast<input_event*>(buf);
    size_t count = 0;
    auto& info = *devices.at(device);
    auto& ringBuffer = info.ringBuffer;
    if (ringBuffer->overflowed()) {
      info.read();
      events[count] = {};
      events[count].type = EV_SYN;
      events[count].code = SYN_DROPPED;
      events[count].value = 1;
      count++;
    }
    while (count < size / sizeof(input_event)) {
      if (flags & O_NONBLOCK) {
        auto maybe = info.read();
        if (!maybe.has_value()) {
          break;
        }
        events[count] = *maybe;
      } else {
        auto maybe = info.read(true);
        if (!maybe.has_value()) {
          break;
        }
        events[count] = *maybe;
      }
      count++;
      if (ringBuffer->empty()) {
        break;
      }
    }
    if (count == 0) {
      errno = EAGAIN;
      return -1;
    }
    return count * sizeof(input_event);
  }

  int fcntl(int fd, int cmd, void* ptr) {
    std::scoped_lock lock(mutex);
    auto& info = deviceDescriptors[fd];
    switch (cmd) {
      case F_GETFD:
        return 0;
      case F_SETFD:
        return 0;
      case F_GETFL:
        return info.flags;
      case F_SETFL: {
        info.flags = static_cast<int>(reinterpret_cast<intptr_t>(ptr));
        return 0;
      }
      default:
        errno = EINVAL;
        return -1;
    }
  }

  struct pollfd* translatePollfds(struct pollfd* fds, nfds_t nfds) {
    std::scoped_lock lock(mutex);
    auto size = sizeof(pollfd) * nfds;
    auto* backup = (pollfd*)malloc(size);
    memcpy(backup, fds, size);
    for (nfds_t i = 0; i < nfds; i++) {
      int fd = getEventFd(fds[i].fd);
      if (fd > 0) {
        fds[i].fd = fd;
      }
    }
    return backup;
  }

  void restorePollfds(struct pollfd* fds, nfds_t nfds, struct pollfd* backup) {
    for (nfds_t i = 0; i < nfds; i++) {
      fds[i].fd = backup[i].fd;
    }
    free(backup);
  }

  int translateSelectFds(
    int& nfds,
    fd_set* readfds,
    fd_set* writefds,
    fd_set* exceptfds
  ) {
    std::scoped_lock lock(mutex);
    int orig_nfds = nfds;
    for (int fd = 0; fd < orig_nfds; fd++) {
      if (readfds && FD_ISSET(fd, readfds) && deviceDescriptors.contains(fd)) {
        FD_CLR(fd, readfds);
        int eventFd = getEventFd(fd);
        FD_SET(eventFd, readfds);
        if (eventFd >= nfds) {
          nfds = eventFd + 1;
        }
      }
      if (
        writefds && FD_ISSET(fd, writefds) && deviceDescriptors.contains(fd)
      ) {
        FD_CLR(fd, writefds);
        int eventFd = getEventFd(fd);
        FD_SET(eventFd, writefds);
        if (eventFd >= nfds) {
          nfds = eventFd + 1;
        }
      }
      if (
        exceptfds && FD_ISSET(fd, exceptfds) && deviceDescriptors.contains(fd)
      ) {
        FD_CLR(fd, exceptfds);
        int eventFd = getEventFd(fd);
        FD_SET(eventFd, exceptfds);
        if (eventFd >= nfds) {
          nfds = eventFd + 1;
        }
      }
    }
    return orig_nfds;
  }

  void restoreSelectFds(
    int nfds,
    fd_set* readfds,
    fd_set* writefds,
    fd_set* exceptfds,
    int backup
  ) {
    std::scoped_lock lock(mutex);
    for (int fd = 0; fd < nfds; fd++) {
      if (readfds && FD_ISSET(fd, readfds)) {
        int _fd = getInputFdByEventFd(fd);
        if (_fd > 0) {
          FD_CLR(fd, readfds);
          FD_SET(_fd, readfds);
        }
      }
      if (writefds && FD_ISSET(fd, writefds)) {
        int _fd = getInputFdByEventFd(fd);
        if (_fd > 0) {
          FD_CLR(fd, writefds);
          FD_SET(_fd, writefds);
        }
      }
      if (exceptfds && FD_ISSET(fd, exceptfds)) {
        int _fd = getInputFdByEventFd(fd);
        if (_fd > 0) {
          FD_CLR(fd, exceptfds);
          FD_SET(_fd, exceptfds);
        }
      }
    }
    for (int fd = backup; fd < nfds; fd++) {
      if (readfds) {
        FD_CLR(fd, readfds);
      }
      if (writefds) {
        FD_CLR(fd, writefds);
      }
      if (exceptfds) {
        FD_CLR(fd, exceptfds);
      }
    }
  }

  int epollCtl(int epfd, int op, int fd, struct epoll_event* ev) {
    int eventFd;
    {
      std::scoped_lock lock(mutex);
      if (!deviceDescriptors.contains(fd)) {
        return Libc::epollCtl(epfd, op, fd, ev);
      }
      eventFd = getEventFd(fd);
      if (eventFd < 0) {
        errno = EBADF;
        return -1;
      }
    }
    if (op == EPOLL_CTL_ADD || op == EPOLL_CTL_MOD) {
      struct epoll_event modified_ev;
      memset(&modified_ev, 0, sizeof(modified_ev));
      modified_ev.events = ev->events;
      modified_ev.data.fd = eventFd;
      {
        std::scoped_lock lock(mutex);
        epollMap[epfd][eventFd] = *ev;
      }
      int res = Libc::epollCtl(epfd, op, eventFd, &modified_ev);
      if (res < 0 && op == EPOLL_CTL_ADD && errno == EEXIST) {
        errno = 0;
        return 0;
      }
      return res;
    } else if (op == EPOLL_CTL_DEL) {
      std::scoped_lock lock(mutex);
      epollMap[epfd].erase(eventFd);
      return Libc::epollCtl(epfd, op, eventFd, nullptr);
    }
    return Libc::epollCtl(epfd, op, fd, ev);
  }

  int restoreEpollfds(int epfd, struct epoll_event* events, int res) {
    std::scoped_lock lock(mutex);
    if (!epollMap.contains(epfd)) {
      return res;
    }
    auto& trackByEventFd = epollMap[epfd];
    for (int i = 0; i < res; i++) {
      int eventFd = events[i].data.fd;
      auto it = trackByEventFd.find(eventFd);
      if (it != trackByEventFd.end()) {
        events[i].data = it->second.data;
      }
    }
    return res;
  }

  bool isDevInputDir(unsigned int fd) {
    char procFdPath[64];
    char resolvedPath[512];
    snprintf(procFdPath, sizeof(procFdPath), "/proc/self/fd/%u", fd);
    ssize_t linkLength =
      readlink(procFdPath, resolvedPath, sizeof(resolvedPath) - 1);
    if (linkLength <= 0) {
      return false;
    }
    resolvedPath[linkLength] = '\0';
    return strcmp(resolvedPath, "/dev/input") == 0;
  }

  bool shouldHideEvent(const char* entryName) {
    if (strncmp(entryName, "event", 5) != 0) {
      return false;
    }
    char* end;
    long num = strtol(entryName + 5, &end, 10);
    return *end == '\0' && num > 2;
  }

  int compactDirents(void* inBuffer, int size, void* outBuffer, int offset) {
    int dstLength = 0;
    void* lastDirentDOff = nullptr;
    auto* srcPos = static_cast<char*>(inBuffer);
    auto* srcEnd = srcPos + size;
    while (srcPos < srcEnd) {
      auto entryLength = *reinterpret_cast<uint16_t*>(srcPos + 16);
      if (!shouldHideEvent(srcPos + offset)) {
        memcpy(static_cast<char*>(outBuffer) + dstLength, srcPos, entryLength);
        lastDirentDOff = static_cast<char*>(outBuffer) + dstLength + 8;
        dstLength += entryLength;
      } else if (lastDirentDOff) {
        memcpy(lastDirentDOff, srcPos + 8, 8);
      }
      srcPos += entryLength;
    }
    if (lastDirentDOff) {
      uint64_t zero = 0;
      memcpy(lastDirentDOff, &zero, 8);
    }
    return dstLength;
  }

}
