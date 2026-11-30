#include "oxidebackingstore.h"

#include <QtCore/qdebug.h>
#include <dlfcn.h>
#include <libblight.h>
#include <libblight/types.h>
#include <liboxide/debug.h>
#include <liboxide/meta.h>
#include <liboxide/oxideqml.h>
#include <private/qguiapplication_p.h>
#include <qpa/qplatformscreen.h>

#include <QPainter>
#include <QScreen>

#include "oxideintegration.h"

QT_BEGIN_NAMESPACE

OxideBackingStore::OxideBackingStore(QWindow* window)
  : QPlatformBackingStore(window) {
  if (debug()) {
    qDebug() << "OxideBackingStore::OxideBackingStore:" << (quintptr)this;
  }
  if (window != nullptr && window->handle()) {
    (static_cast<OxideWindow*>(window->handle()))->setBackingStore(this);
  }
}

OxideBackingStore::~OxideBackingStore() {
  Blight::connection()->remove(mBuffer);
}

QPaintDevice*
OxideBackingStore::paintDevice() {
  return &image;
}

void
OxideBackingStore::flush(
  QWindow* window,
  const QRegion& region,
  const QPoint& offset
) {
  Q_UNUSED(window);
  if (mBuffer == nullptr || region.isEmpty()) {
    return;
  }
  if (debug()) {
    qDebug() << "OxideBackingStore::repaint:" << mBuffer->surface << offset
             << region;
  }
  for (auto rect : region) {
    Blight::connection()->repaint(
      mBuffer,
      rect.x(),
      rect.y(),
      rect.width(),
      rect.height(),
      Oxide::QML::getSingleton()->waveform(),
      Oxide::QML::getSingleton()->contentType(),
      Oxide::QML::getSingleton()->updateMode()
    );
  }
  if (!shareBackingStore()) {
    return;
  }
  static QImage* (*previousBuffer)() =
    (QImage * (*)()) dlsym(RTLD_DEFAULT, "__PREVIOUS_BUFFER");
  if (
    previousBuffer != nullptr && previousBuffer() != nullptr &&
    !previousBuffer()->isNull()
  ) {
    QPainter(previousBuffer()).drawImage(image.rect(), image);
  }
}

void
OxideBackingStore::resize(const QSize& size, const QRegion& region) {
  Q_UNUSED(region)
  if (image.size() == size) {
    return;
  }
  if (debug()) {
    qDebug() << "OxideBackingStore::resize:"
             << (mBuffer == nullptr ? 0 : mBuffer->surface) << size << region;
  }
  auto connection = Blight::connection();
  if (shareBackingStore()) {
    if (debug()) {
      qDebug() << "OxideBackingStore::rezize shareBackingStore enabled";
    }
    static Blight::shared_buf_t (*blightBuffer)() =
      (Blight::shared_buf_t (*)())dlsym(RTLD_DEFAULT, "__BLIGHT_BUFFER");
    if (blightBuffer != nullptr) {
      if (debug()) {
        qDebug() << "OxideBackingStore::rezize buffer missing, getting";
      }
      mBuffer = blightBuffer();
      image = QImage(
        mBuffer->data,
        mBuffer->width,
        mBuffer->height,
        (QImage::Format)mBuffer->format
      );
      if (!mBuffer->surface) {
        Blight::addSurface(mBuffer);
      }
    }
    if (
      mBuffer == nullptr || mBuffer->format == Blight::Format::Format_Invalid
    ) {
      if (debug()) {
        qDebug() << "OxideBackingStore::rezize looking for existing surface";
      }
      for (auto& identifier : connection->surfaces()) {
        auto maybe = connection->getBuffer(identifier);
        if (!maybe.has_value()) {
          continue;
        }
        mBuffer = maybe.value();
        image = QImage(
          mBuffer->data,
          mBuffer->width,
          mBuffer->height,
          (QImage::Format)mBuffer->format
        );
        if (debug()) {
          qDebug() << "OxideBackingStore::resized" << mBuffer->surface;
        }
        return;
      }
    }
  }
  bool ok;
  auto format = (QImage::Format)window()->property("WA_FORMAT").toInt(&ok);
  if (!ok || !format) {
    format = QImage::Format_ARGB32_Premultiplied;
  }
  QImage blankImage(size, format);
  if (mBuffer == nullptr) {
    if (debug()) {
      qDebug() << "OxideBackingStore::rezize creating new buffer";
    }
    auto maybe = Blight::createBuffer(
      window()->x(),
      window()->y(),
      blankImage.width(),
      blankImage.height(),
      blankImage.bytesPerLine(),
      (Blight::Format)blankImage.format(),
      1.0
    );
    if (!maybe.has_value()) {
      qWarning() << "Failed to create buffer:" << strerror(errno);
      return;
    }
    auto buffer = maybe.value();
    QImage bufferImage(
      buffer->data,
      buffer->width,
      buffer->height,
      (QImage::Format)buffer->format
    );
    bufferImage.fill(
      bufferImage.hasAlphaChannel() ? Qt::transparent : Qt::white
    );
    Blight::addSurface(buffer);
    if (!buffer->surface) {
      qWarning() << "Failed to create surface:" << strerror(errno);
      return;
    }
    mBuffer = buffer;
  } else {
    if (debug()) {
      qDebug() << "OxideBackingStore::rezize updating buffer";
    }
    blankImage.fill(blankImage.hasAlphaChannel() ? Qt::transparent : Qt::white);
    QPainter p(&blankImage);
    p.drawImage(blankImage.rect(), image, image.rect());
    p.end();
    auto maybe = connection->resize(
      mBuffer,
      blankImage.width(),
      blankImage.height(),
      blankImage.bytesPerLine(),
      (Blight::data_t)blankImage.constBits()
    );
    if (!maybe.has_value()) {
      qWarning() << "Failed to resize surface:" << strerror(errno);
      return;
    }
    mBuffer = maybe.value();
  }
  image = QImage(
    mBuffer->data,
    mBuffer->width,
    mBuffer->height,
    (QImage::Format)mBuffer->format
  );
  if (debug()) {
    qDebug() << "OxideBackingStore::resized" << mBuffer->surface;
  }
}

bool
OxideBackingStore::scroll(const QRegion& area, int dx, int dy) {
  Q_UNUSED(area)
  Q_UNUSED(dx)
  Q_UNUSED(dy)
  if (debug()) {
    qDebug() << "OxideBackingStore::scroll";
  }
  return false;
}

QImage
OxideBackingStore::toImage() const {
  return image;
}

const QImage&
OxideBackingStore::getImageRef() const {
  return image;
}

QPlatformGraphicsBuffer*
OxideBackingStore::graphicsBuffer() const {
  return nullptr;
}

Blight::shared_buf_t
OxideBackingStore::buffer() {
  return mBuffer;
}

bool
OxideBackingStore::debug() {
  return OxideIntegration::instance()->options().testFlag(
    OxideIntegration::DebugQPA
  );
}

bool
OxideBackingStore::shareBackingStore() {
  return OxideIntegration::instance()->options().testFlag(
    OxideIntegration::ShareBackingStore
  );
}

QT_END_NAMESPACE
