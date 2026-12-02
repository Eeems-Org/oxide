#pragma once
#include <libblight/types.h>

#include <cstdint>
#include <cstring>

namespace Qt {
  typedef struct {
    int32_t left;
    int32_t top;
    int32_t right;
    int32_t bottom;
  } QRectLayout;
  typedef struct {
    double x;
    double y;
    double width;
    double height;
  } QRectFLayout;
  typedef const QRectLayout* (*qregion_begin_t)(const void* this_ptr);
  typedef const QRectLayout* (*qregion_end_t)(const void* this_ptr);
  qregion_begin_t qregion_begin();
  qregion_end_t qregion_end();
  bool region_rect_overlaps(const QRectLayout* rect, const void* region);
  bool rect_overlaps(const QRectLayout* rect1, const QRectLayout* rect2);
  std::string repr_qrect(const QRectLayout* rect);
  std::string repr_qregion(const void* region);
  const std::vector<QRectLayout>
  qregion_intersects(const void* region, const QRectLayout* rect);
}

extern "C" {
__attribute__((visibility("default"))) void
_ZN13EPFramebuffer12ghostControlENS_16GhostControlModeE(
  void* this_ptr,
  int mode
);

#if defined(__aarch64__)
__attribute__((visibility("default"))) void
_ZN18EPFramebufferAcep212ghostControlEN13EPFramebuffer16GhostControlModeE(
  void* this_ptr,
  int mode
);
#endif

__attribute__((visibility("default"))) void
_ZN19EPFramebufferSwtcon6updateE5QRecti9PixelModei(
  void* this_ptr,
  Qt::QRectLayout rect,
  int waveform,
  int pixelMode,
  int flags
);

__attribute__((visibility("default"))) void
_ZN19EPFramebufferSwtcon4syncEv(void* this_ptr);

__attribute__((visibility("default"))) void*
_ZN13EPFramebuffer8instanceEv();

__attribute__((visibility("default"))) void
_ZN7QObjectC2EPS_(void* this_ptr, void* parent);
__asm__(".symver _ZN7QObjectC2EPS_, _ZN7QObjectC2EPS_@Qt_6");

__attribute__((visibility("default"))) void
_ZN7QObjectC1EPS_(void* this_ptr, void* parent);
__asm__(".symver _ZN7QObjectC1EPS_, _ZN7QObjectC1EPS_@Qt_6");

__attribute__((visibility("default"))) void
_ZN6QImageC1Ev(void* this_ptr);
__asm__(".symver _ZN6QImageC1Ev, _ZN6QImageC1Ev@Qt_6");

__attribute__((visibility("default"))) void*
__PREVIOUS_BUFFER();

__attribute__((visibility("default"))) void*
__RENDER_TARGET();
}
