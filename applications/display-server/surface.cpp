#include "surface.h"

#include "connection.h"
#include "dbusinterface.h"
#include <cstring>
#ifdef EPAPER
#include "guithread.h"
#else
#include "surfacewidget.h"
#endif

#include <liboxide/debug.h>
#include <sys/stat.h>
#include <unistd.h>

#define S_DEBUG(msg) O_DEBUG("[" << id() << "]" << msg)
#define S_WARNING(msg) O_WARNING("[" << id() << "]" << msg)
#define S_INFO(msg) O_INFO("[" << id() << "]" << msg)

Surface::Surface(
  Connection* connection,
  int fd,
  Blight::surface_id_t identifier,
  QRect geometry,
  int stride,
  QImage::Format format,
  double scale
)
  : QObject()
  , m_identifier{identifier}
  , m_geometry(geometry)
  , m_geometryScaled(QRect(geometry.topLeft(), geometry.size() * 2))
  , m_stride(stride)
  , m_format(format)
  , m_fd{fd}
  , m_removed{false}
  , m_scale{scale} {
  m_connection = dbusInterface->getConnection(connection);
  if (m_connection == nullptr) {
    S_WARNING("Failed to get shared pointer to connection");
    return;
  }
  struct stat st;
  if (fstat(fd, &st) != 0) {
    S_WARNING("Failed to inspect buffer" << std::strerror(errno));
    return;
  }
  size_t requiredSize =
    static_cast<size_t>(stride) * static_cast<size_t>(geometry.height());
  if (static_cast<size_t>(st.st_size) < requiredSize) {
    S_WARNING(
      "Buffer too small: fd size" << st.st_size << "required" << requiredSize
    );
    return;
  }
  m_id = QString("%1/surface/%2").arg(connection->id()).arg(identifier);
  data = reinterpret_cast<uchar*>(mmap(
    NULL,
    m_stride * m_geometry.height(),
    PROT_READ | PROT_WRITE,
    MAP_SHARED_VALIDATE,
    fd,
    0
  ));
  if (data == MAP_FAILED) {
    S_WARNING("Failed to map buffer");
    return;
  }
  try {
    m_image = std::shared_ptr<QImage>(
      new QImage(data, geometry.width(), geometry.height(), stride, format)
    );
  } catch (const std::bad_alloc&) {
    S_WARNING("Not enough memory to create QImage");
    return;
  }
#ifndef EPAPER
  component = dynamic_cast<QQuickItem*>(dbusInterface->loadComponent(
    "qrc:/Surface.qml",
    id(),
    QVariantMap{
      {"x",       geometry.x()     },
      {"y",       geometry.y()     },
      {"width",   geometry.width() },
      {"height",  geometry.height()},
      {"visible", true             },
  }
  ));
  if (component == nullptr) {
    S_WARNING("Failed to create surface widget");
    return;
  }
  auto widget = component->findChild<SurfaceWidget*>("Surface");
  if (widget == nullptr) {
    S_WARNING("Failed to get surface widget");
    component->deleteLater();
    component = nullptr;
    return;
  }
  widget->forceActiveFocus();
  connect(this, &Surface::update, widget, &SurfaceWidget::update);
  connect(
    widget,
    &SurfaceWidget::activeFocusChanged,
    this,
    &Surface::activeFocusChanged
  );
#endif
  emit connection->focused();
  setVisible(true);
  setZ(std::numeric_limits<int>::max());
  S_INFO("Surface created");
}

Surface::~Surface() {
  S_INFO("Surface destroyed");
  if (data != MAP_FAILED) {
    ::munmap(data, m_stride * m_geometry.height());
  }
  ::close(m_fd);
  setVisible(false);
#ifdef EPAPER
  repaint();
#else
  if (component != nullptr) {
    component->deleteLater();
    component = nullptr;
  }
#endif
}

QString
Surface::id() {
  return m_id;
}

bool
Surface::isValid() {
  if (m_image == nullptr || m_image->isNull()) {
    return false;
  }
#ifdef EPAPER
  return data != MAP_FAILED;
#else
  return component != nullptr;
#endif
}

std::shared_ptr<QImage>
Surface::image() {
  return m_image;
}

void
Surface::repaint(QRect rect, bool flash) {
  if (rect.isEmpty()) {
    rect = this->rect();
  }
#ifdef EPAPER
  guiThread->enqueue(
    nullptr,
    geometry(),
    Blight::WaveformMode::UI,
    Blight::ContentType::Color,
    flash ? Blight::UpdateMode::FullUpdate : Blight::UpdateMode::PartialUpdate,
    0,
    true
  );
#else
  emit update(rect);
#endif
}

int
Surface::fd() {
  return m_fd;
}

const QRect&
Surface::geometry() {
  return m_geometryScaled;
}

const QRect&
Surface::rawGeometry() {
  return m_geometry;
}

const QSize
Surface::size() {
  return m_geometryScaled.size();
}

const QSize
Surface::rawSize() {
  return m_geometry.size();
}

const QRect
Surface::rect() {
  return QRect(QPoint(0, 0), size());
}

const QRect
Surface::rawRect() {
  return QRect(QPoint(0, 0), rawSize());
}

double
Surface::scale() {
  return m_scale;
}

int
Surface::stride() {
  return m_stride;
}

QImage::Format
Surface::format() {
  return m_format;
}

void
Surface::move(int x, int y) {
  m_geometry.moveTopLeft(QPoint(x, y));
#ifndef EPAPER
  if (component != nullptr) {
    component->setX(x);
    component->setY(y);
  }
#endif
}

void
Surface::setVisible(bool visible) {
#ifdef EPAPER
  setProperty("visible", visible);
#else
  if (component != nullptr) {
    component->setVisible(visible);
  }
#endif
}

bool
Surface::visible() {
#ifdef EPAPER
  return property("visible").toBool();
#else
  if (component == nullptr) {
    return false;
  }
  return component->isVisible();
#endif
}

int
Surface::z() {
#ifdef EPAPER
  return property("z").toInt();
#else
  if (component == nullptr) {
    return -1;
  }
  return component->z();
#endif
}

void
Surface::setZ(int z) {
#ifdef EPAPER
  setProperty("z", z);
#else
  if (component != nullptr) {
    component->setZ(z);
  }
#endif
}

bool
Surface::has(const QString& flag) {
  return flags.contains(flag);
}

void
Surface::set(const QString& flag) {
  if (!has(flag)) {
    flags.append(flag);
  }
}

void
Surface::unset(const QString& flag) {
  flags.removeAll(flag);
}

std::shared_ptr<Connection>
Surface::connection() {
  return m_connection;
}

bool
Surface::isRemoved() {
  return m_removed;
}

void
Surface::removed() {
  m_removed = true;
}

#ifndef EPAPER
void
Surface::activeFocusChanged(bool focus) {
  if (!focus || m_connection == nullptr) {
    return;
  }
  emit m_connection->focused();
}
#endif

#include "moc_surface.cpp"
