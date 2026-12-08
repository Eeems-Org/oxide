#pragma once
// This file is missing from the SDK.
// It's a recreation based on the disassembly of the library.
#include <QFlags>
#include <QImage>
#include <QMetaObject>
#include <QRect>
#include <QRegion>
#include <QSize>
#include <QtGlobal>

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <functional>
#include <mutex>
#include <string>
#include <tuple>

/*! Display modes for the framebuffer controller.
    Each value maps to a hardware waveform slot that controls the
    speed-vs-quality trade-off for a region of the screen. */
enum EPScreenMode {
  Pen = 0,            //!< Pen/handwriting overlay (fast, low-artifact)
  Mono = 1,           //!< Fast monochrome text update
  Animation = 2,      //!< Animation-optimized update (no ghost accumulation)
  UI = 3,             //!< User interface (high quality grayscale)
  Content = 4,        //!< General content (text, images, line art)
  Sleep = 5,          //!< Sleep screen / persistent UI
  LastScreenMode = 6, //!< Last screen mode
};

/*! Content type hint for the framebuffer controller. */
enum EPContentType {
  Monochrome = 0, //!< Monochrome content
  Color = 1,      //!< Color content
};

/*! Pixel update mode for EPFramebufferSwtcon::update.*/
enum PixelMode {
  DefaultMode = 7, //!< Default pixel update mode
#if defined(__arm__)
  ClearMode = 6, //!< Residual/cleanup pass for post-animation rest areas
  PenMode = 8,   //!< Pen/handwriting overlay update
  GrayMode = 12, //!< Grayscale pixel update
#elif defined(__aarch64__)
  PenMode = 13,     //!< Pen/handwriting update
  FastPenMode = 14, //!< Alternative pen update
#endif
  MonoMode = 15, //!< Monochrome pixel update
  InitMode = 17, //!< Full initialization update
};

/*!
 * \brief Maps content type hints to screen regions.
 *
 * Tracks which areas of the screen contain each content type. The map
 * stores four internal QRegion slots:
 *   0 = Monochrome content (EPContentType::Monochrome)
 *   1 = Color content (EPContentType::Color)
 *   2 = Reserved (unused)
 *   3 = Unclassified (full screen at construction)
 *
 * When setTypeForRect() is called, the rect is added to the slot
 * corresponding to the content type and subtracted from all other slots,
 * so every pixel belongs to exactly one slot at all times.
 *
 * Used together with EPScreenModeMap to submit a classified display
 * update via EPFramebuffer::swapBuffers().
 */
class EPContentMap {
public:
  /*!
   * \brief Construct a content map covering the full screen.
   * \param size  Pixel dimensions of the display.
   *
   * All pixels are initially assigned to the unclassified slot.
   * Call setTypeForRect() to classify regions as Monochrome or Color.
   */
  EPContentMap(QSize size);

  /*!
   * \brief Mark a rectangle as containing a specific content type.
   * \param rect  Rectangle on screen.
   * \param type  Content type.
   *
   * The rect is added to the slot for a type and subtracted from the
   * other three slots. This is the only way to populate the map; there
   * is no remove/clear.
   */
  void setTypeForRect(QRect rect, EPContentType type);

  /*! \brief Write debug dump to qDebug(). */
  void dump() const;

  static QMetaObject staticMetaObject;
};

/*!
 * \brief Maps EPScreenMode values to screen regions.
 *
 * Associates display modes with the regions of the screen that should be
 * updated using each mode. A translation table remaps EPScreenMode values into
 * internal slots, allowing the system integrator to reassign which mode
 * controls which hardware waveform path.
 *
 * The constructor takes an optional vector of Translation entries that
 * override the default identity mapping (mode N -> slot N).  After building
 * the table the full screen is assigned to the slot indicated by uiScreenMode.
 */
class EPScreenModeMap {
public:
  /*!
   * \brief A single mode-to-slot remapping.
   */
  struct Translation {
    EPScreenMode
      mode;   //!< Screen mode to remap (lookup key into translation table).
    int slot; //!< Target slot index (0-5) that receives the region.
  };

  /*!
   * \brief Construct a screen-mode map.
   * \param size          Pixel dimensions of the display.
   * \param translations  Zero or more Translation entries that
   *                      override default mode-to-slot mappings.
   *
   * The default mapping is identity (each EPScreenMode maps to its own slot).
   * After building the translation table the entire screen is assigned to a
   * uiScreenMode.
   *
   * The liquid-crystal platform string (e.g. "EPFB_UI_SCREEN_MODE") controls
   * which mode is used for the default UI region at construction time.
   */
  EPScreenModeMap(QSize size, std::vector<Translation>&& translations);

  /*!
   * \brief Assign a region to a screen mode.
   * \param region  Screen area to classify.
   * \param mode    Display mode for this area.
   *
   * The region is added to the (possibly translated) slot for a mode and
   * subtracted from all other slots.
   */
  void setModeForRegion(const QRegion& region, EPScreenMode mode);

  /*!
   * \brief Return the region currently assigned to a mode.
   * \param mode  EPScreenMode to query.
   * \return      Region of the screen using this mode (may be empty).
   *
   * The returned QRegion is a handle into the map and becomes invalid if the
   * map is modified.
   */
  QRegion region(EPScreenMode mode) const;

  /*!
   * \brief Check whether only one mode covers the full screen.
   * \param mode  EPScreenMode to test for.
   * \return      true if the entire screen uses a mode and no other mode has
   *              any region assigned.
   */
  bool isOnly(EPScreenMode mode) const;

  /*! \brief Write debug dump to qDebug(). */
  void dump() const;

  /*! \brief Default screen mode used for unclassified UI regions. */
  static const EPScreenMode uiScreenMode;
  static QMetaObject staticMetaObject;
};

/*!
 * \brief Base class for the reMarkable framebuffer abstraction.
 *
 * EPFramebuffer manages a triple of QImages (auxiliary,
 * render target, and shadow copy) and provides swapBuffers() to submit display
 * updates. The library's instance() returns the platform-specific subclass
 * (EPFramebufferFusion).
 */
class EPFramebuffer {
public:
  static QMetaObject staticMetaObject;
  /*! Flags that modify update behaviour. */
  enum UpdateFlag {
    PartialUpdate = 0x00,   //!< Partial update
    FullUpdate = 0x01,      //!< Full refresh
    PenUpdate = 0x02,       //!< Pen update
    AnimationUpdate = 0x04, //!< Animation layer
    UIUpdate = 0x08,        //!< Static content
  };

  /*!
   * \brief Ghost control modes for the display.
   *
   * These modes control how the framebuffer handles ghost-cleanup and
   * deferred-update behaviour.
   */
  enum GhostControlMode {
    BlinkNow = 0,   //!< Show pending content immediately.
    BlinkLater = 1, //!< Hide content and defer ghost removal.
#if defined(__aarch64__)
    BleachNow = 2, //!< Run a bleach/animation pass.
#endif
    FactoryReset = 3, //!< Full-screen clear / factory reset blink
  };

  /*!
   * \brief Show, hide or clear ghosted content on the display.
   *
   * \param mode  The ghost-control action to perform.
   *
   * Behaviour per mode on each platform:
   *   BlinkNow    – full-screen swapBuffers (both ARM32 and Acep2).
   *   BlinkLater  – defer the pending update flag (both platforms).
   *   BleachNow   – run a bleach/animation pass (Acep2 only, no-op on ARM32).
   *   FactoryReset– full-screen swap on ARM32; factory-reset blink on Acep2.
   */
  void ghostControl(GhostControlMode mode);

  /*!
   * \brief Store the front and back buffer QImages.
   *
   * Called once during initialization. `param_1` is a tuple of
   * (previousBuffer, frameBuffer); `frameBuffer` is an optional pointer to a
   * third QImage used as the render-target buffer for display output.
   */
  void setBuffers(std::tuple<QImage, QImage>, QImage* frameBuffer = nullptr);

  /*!
   * \brief Submit a display update for a region.
   *
   * This writes the content of frameBuffer to frameBuffer before calling
   * update() or sendTConUpdate()
   *
   * \param region  Rectangle to update
   * \param epct    Content type hint
   * \param type    Waveform mode.
   * \param flags   Update flags.
   */
  inline void swapBuffers(
    QRect region,
    EPContentType epct,
    EPScreenMode type,
    QFlags<EPFramebuffer::UpdateFlag> flags
  ) {
    static const auto fn = []() -> std::function<void(
                                  void*,
                                  QRect,
                                  EPContentType,
                                  EPScreenMode,
                                  QFlags<EPFramebuffer::UpdateFlag>
                                )> {
      void* swapBuffers = dlsym(
        RTLD_DEFAULT,
        "_ZN13EPFramebuffer11swapBuffersE5QRect12EPScreenMode6QFlagsINS_10Updat"
        "eFlagEE"
      );
      if (swapBuffers != nullptr) {
        return [swapBuffers](
                 void* self,
                 QRect region,
                 EPContentType epct,
                 EPScreenMode type,
                 QFlags<EPFramebuffer::UpdateFlag> flags
               ) {
          Q_UNUSED(epct);
          reinterpret_cast<void (*)(
            void*, QRect, EPScreenMode, QFlags<EPFramebuffer::UpdateFlag>
          )>(swapBuffers)(self, region, type, flags);
        };
      }
      swapBuffers = dlsym(
        RTLD_DEFAULT,
        "_ZN13EPFramebuffer11swapBuffersE5QRect14EPContentType12EPScreenMode6QF"
        "l"
        "agsINS_10UpdateFlagEE"
      );
      if (swapBuffers != nullptr) {
        return reinterpret_cast<void (*)(
          void*,
          QRect,
          EPContentType,
          EPScreenMode,
          QFlags<EPFramebuffer::UpdateFlag>
        )>(swapBuffers);
      }
      return nullptr;
    }();
    if (fn == nullptr) {
      qFatal("Unable to find EPFramebuffer::swapBuffers()");
    }
    fn(this, region, epct, type, flags);
  }

  /*!
   * \brief Submit a classified display update using content and mode maps.
   *
   * Unlike the simpler swapBuffers(QRect, EPContentType, EPScreenMode, ...)
   * overload, this variant accepts per-pixel classification so the
   * backend can apply different waveforms to different regions of the
   * screen in a single update transaction.
   *
   * The implementation copies frameBuffer to frameBuffer, then builds
   * an internal TCon command from the content and mode maps, and
   * finally submits the update to the display hardware.
   *
   * \param region         Bounding rectangle of the dirty area
   * \param contentMap     Per-rectangle content classification. Dictates which
   *                       hardware waveform slots are used for different
   *                       content types within the update region.
   * \param screenModeMap  Per-region screen mode assignment. Controls the
   *                       quality-vs-speed trade-off for each part of the
   *                       display.
   * \param flags          Update flags.
   *
   * Example usage:
   * auto size = instance->frameBuffer()->size();
   * EPScreenModeMap screenModeMap(size, {});
   * screenModeMap.setModeForRegion(QRegion(rect), screenMode);
   * EPFramebuffer::instance()->swapBuffers(
   *   QRegion(rect), screenModeMap, (EPFramebuffer::UpdateFlag)mode
   * );
   */
  inline void swapBuffers(
    const QRegion& region,
    const EPContentMap& contentMap,
    const EPScreenModeMap& screenModeMap,
    QFlags<UpdateFlag> flags
  ) {
    static const auto fn = []() -> std::function<void(
                                  void*,
                                  const QRegion&,
                                  const EPContentMap&,
                                  const EPScreenModeMap&,
                                  QFlags<EPFramebuffer::UpdateFlag>
                                )> {
      void* swapBuffers = dlsym(
        RTLD_DEFAULT,
        "_ZN13EPFramebuffer11swapBuffersERK7QRegionRK15EPScreenModeMap6QFlagsIN"
        "S_10UpdateFlagEE"
      );
      if (swapBuffers != nullptr) {
        return [swapBuffers](
                 void* self,
                 const QRegion& region,
                 const EPContentMap& contentMap,
                 const EPScreenModeMap& screenModeMap,
                 QFlags<EPFramebuffer::UpdateFlag> flags
               ) {
          Q_UNUSED(contentMap);
          reinterpret_cast<void (*)(
            void*,
            const QRegion&,
            const EPScreenModeMap&,
            QFlags<EPFramebuffer::UpdateFlag>
          )>(swapBuffers)(self, region, screenModeMap, flags);
        };
      }
      swapBuffers = dlsym(
        RTLD_DEFAULT,
        "_ZN13EPFramebuffer11swapBuffersERK7QRegionRK12EPContentMapRK15EPScreen"
        "M"
        "odeMap6QFlagsINS_10UpdateFlagEE"
      );
      if (swapBuffers != nullptr) {
        return reinterpret_cast<void (*)(
          void*,
          const QRegion&,
          const EPContentMap&,
          const EPScreenModeMap&,
          QFlags<EPFramebuffer::UpdateFlag>
        )>(swapBuffers);
      }
      return nullptr;
    }();
    if (fn == nullptr) {
      qFatal("Unable to find EPFramebuffer::swapBuffers()");
    }
    fn(this, region, contentMap, screenModeMap, flags);
  }

  /*!
   * \brief Try to acquire the framebuffer singleton lock.
   * \return  If the lock was acquired.
   *
   * Creates (or replaces) a QLockFile at /tmp/epframebuffer.lock and
   * attempts to lock it. On failure a critical message is logged.
   */
  bool checkLockFile();

  /*!
   * \brief Return the global EPFramebuffer singleton.
   *
   * The returned pointer is to the platform-specific subclass
   * (EPFramebufferFusion) which reflects the actual
   * libqsgepaper EPFramebufferTcon layout.
   */
  static class EPFramebufferFusion* instance();

  /*!
   * \brief Wait for pending updates to complete.
   *
   * Dispatches to the platform-specific sync at runtime using dlsym
   * to avoid a link-time dependency on the library class name.
   *
   * - ARM32 (rM1/rM2): tries EPFramebufferSwtcon::sync() first,
   *   then falls back to EPFramebufferTcon::sync() for older units.
   * - aarch64:   only EPFramebufferSwtcon::sync() exists.
   */
  inline void sync() {
    static auto* fn = []() -> void (*)(void*) {
      void* sync = dlsym(RTLD_DEFAULT, "_ZN19EPFramebufferSwtcon4syncEv");
#ifdef __arm__
      if (sync == nullptr) {
        sync = dlsym(RTLD_DEFAULT, "_ZN19EPFramebufferTcon4syncEv");
      }
      if (sync == nullptr) {
        sync = dlsym(RTLD_DEFAULT, "_ZN17EPFramebufferTcon4syncEv");
      }
#endif
      return reinterpret_cast<void (*)(void*)>(sync);
    }();
    if (fn == nullptr) {
      qFatal("Unable to find EPFramebuffer::sync()");
    }
    fn(this);
  }

  /*!
   * \brief Queue a screen update
   *
   * This will not actually cause the scren to be updated, but it will queue a
   * change. swapBuffers uses this, and then flushes the queue to the screen.
   *
   * \param rect      Rectangle to update in pixels.
   * \param waveform  EPScreenMode value. sendTConUpdate uses raw codes: 0x18
   *                  for GC16 0x1000 for DU.
   * \param pixelMode  Pixel update mode.
   */
  inline void update(
    QRect rect,
    int waveform,
    PixelMode pixelMode,
    QFlags<EPFramebuffer::UpdateFlag> flags
  ) {
    static const auto fn = []()
      -> std::function<
        void(void*, QRect, int, PixelMode, QFlags<EPFramebuffer::UpdateFlag>)> {
#ifdef __arm__
      auto sendTConUpdate = reinterpret_cast<
        void (*)(void*, const QRect&, int, QFlags<EPFramebuffer::UpdateFlag>)>(
        dlsym(
          RTLD_DEFAULT,
          "_ZN17EPFramebufferTcon14sendTConUpdateERK5QRecti6QFlagsIN13EPFramebu"
          "ffer10UpdateFlagEE"
        )
      );
      if (sendTConUpdate != nullptr) {
        return [sendTConUpdate](
                 void* this_ptr,
                 QRect rect,
                 int waveform,
                 PixelMode pixelMode,
                 QFlags<EPFramebuffer::UpdateFlag> flags
               ) {
          Q_UNUSED(pixelMode);
          sendTConUpdate(this_ptr, rect, waveform, flags);
        };
      }
#endif
      return reinterpret_cast<void (*)(
        void*, QRect, int, PixelMode, QFlags<EPFramebuffer::UpdateFlag>
      )>(
        dlsym(
          RTLD_DEFAULT, "_ZN19EPFramebufferSwtcon6updateE5QRecti9PixelModei"
        )
      );
    }();
    if (fn == nullptr) {
      qFatal(
        "Unable to find EPFramebuffer::update()"
#ifdef __arm__
        " or EPFramebuffer::sendTConUpdate()"
#endif
      );
    }
    fn(this, rect, waveform, pixelMode, flags);
  }

  /*!
   * \brief Perform crash-recovery cleanup.
   *
   * Calls a platform-specific handler that may, for example, reset the
   * display controller or release the lock file.
   */
  void handleCrash();

signals:
  /*!
   * \brief Signal emitted when a framebuffer update has been submitted.
   *
   * \param rect  Bounding rectangle that was updated, in pixel coordinates.
   */
  void framebufferUpdated(const QRect& rect);
};

/*!
 * \brief Intermediate subclass (stand-in for the library's internal
 *        EPFramebufferSwtcon).
 *
 * Swtcon functions like initialize() are called during startup but
 * are not needed by consumers after instance() has returned.
 */
class EPFramebufferSwtcon : public EPFramebuffer {
public:
  /*! Open /dev/fb0 and set up the framebuffer controller. */
  void initialize(void);
};

/*!
 * \brief EPFramebuffer subclass matching the libqsgepaper
 *        EPFramebufferTcon binary layout.
 *
 * Layout:
 * \code
 *   +0x00  QObject / vtable
 *   +0x20  EPContentMap
 *   +0x30  EPScreenModeMap
 *   +0x60  QImage frameBuffer
 *   +0x6c  QImage* frameBuffer
 *   +0x70  QImage previousBuffer
 *   +0x7c  pending-full-update flag
 *   +0x80  reserved
 *   +0x84  update-marker counter
 *   +0x88  swtcon-field / constants
 *   +0x98  QRegion  (pending region)
 *   +0xa0  QFile    (/dev/fb0)
 *   +0xa8  QImage (TCon frame-buffer copy)
 *   +0xb8  end
 * \endcode
 */
class EPFramebufferFusion : public EPFramebufferSwtcon {
public:
  EPFramebufferFusion();

  static inline int compareOSVersion(
    int targetMajor,
    int targetMinor,
    int targetPatch,
    int targetBuild
  ) {
    static long long actualVersion = 0;
    static std::mutex versionMutex;
    std::lock_guard<std::mutex> versionLock(versionMutex);
    if (!actualVersion) {
      int actualMajor = 0;
      int actualMinor = 0;
      int actualPatch = 0;
      int actualBuild = 0;
      FILE* pipe = popen(
        "sh -c 'set -a; . /etc/os-release >/dev/null 2>&1; "
        "printf %s \"$IMG_VERSION\"'",
        "r"
      );
      if (pipe == nullptr) {
        qFatal("EPFramebuffer: /etc/os-release IMG_VERSION missing");
        std::exit(EXIT_FAILURE);
      }
      char buffer[128];
      std::size_t length = fread(buffer, 1, sizeof(buffer) - 1, pipe);
      int status = pclose(pipe);
      if (status != 0 || length == 0) {
        qFatal("EPFramebuffer: /etc/os-release failed to read IMG_VERSION");
        std::exit(EXIT_FAILURE);
      }
      std::string value(buffer, length);
      int count = sscanf(
        value.c_str(),
        "%d.%d.%d.%d",
        &actualMajor,
        &actualMinor,
        &actualPatch,
        &actualBuild
      );
      if (count < 1) {
        actualMajor = 0;
      }
      if (count < 2) {
        actualMinor = 0;
      }
      if (count < 3) {
        actualPatch = 0;
      }
      if (count < 4) {
        actualBuild = 0;
      }
      actualVersion = ((long long)actualMajor * 1000LL * 1000LL * 1000LL) +
                      (actualMinor * 1000LL * 1000LL) + (actualPatch * 1000LL) +
                      actualBuild;
    }
    long long targetVersion =
      ((long long)targetMajor * 1000LL * 1000LL * 1000LL) +
      (targetMinor * 1000LL * 1000LL) + (targetPatch * 1000LL) + targetBuild;
    if (actualVersion > targetVersion) {
      return 1;
    }
    if (actualVersion < targetVersion) {
      return -1;
    }
    return 0;
  }

  inline QImage* frameBuffer() {
    static const int offset = []() {
#if defined(__aarch64__)
      if (compareOSVersion(3, 29, 0, 0) >= 0) {
        return 0x98;
      } else if (compareOSVersion(3, 28, 0, 0) >= 0) {
        return 0x88;
      } else {
        return 0xa8;
      }
#else
      if (compareOSVersion(3, 29, 0, 0) >= 0) {
        return 0x58;
      } else if (compareOSVersion(3, 28, 0, 0) >= 0) {
        return 0x50;
      } else {
        return 0x60;
      }
#endif
    }();
    return reinterpret_cast<QImage*>(reinterpret_cast<char*>(this) + offset);
  }

  inline QImage* previousBuffer() {
    static const int offset = []() {
#if defined(__aarch64__)
      if (compareOSVersion(3, 29, 0, 0) >= 0) {
        return 0xb8;
      } else if (compareOSVersion(3, 28, 0, 0) >= 0) {
        return 0xa8;
      } else {
        return 0xc8;
      }
#else
      if (compareOSVersion(3, 29, 0, 0) >= 0) {
        return 0x68;
      } else if (compareOSVersion(3, 28, 0, 0) >= 0) {
        return 0x60;
      } else {
        return 0x70;
      }
#endif
    }();
    return reinterpret_cast<QImage*>(reinterpret_cast<char*>(this) + offset);
  }

  inline QImage** renderTarget() {
    static const int offset = []() {
#if defined(__aarch64__)
      if (compareOSVersion(3, 29, 0, 0) >= 0) {
        return 0xb0;
      } else if (compareOSVersion(3, 28, 0, 0) >= 0) {
        return 0xa0;
      } else {
        return 0xc0;
      }
#else
      if (compareOSVersion(3, 29, 0, 0) >= 0) {
        return 0x64;
      } else if (compareOSVersion(3, 28, 0, 0) >= 0) {
        return 0x5c;
      } else {
        return 0x6c;
      }
#endif
    }();
    return reinterpret_cast<QImage**>(reinterpret_cast<char*>(this) + offset);
  }
};
