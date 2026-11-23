#include "VolumeKeys.h"

#include <QDir>
#include <QLoggingCategory>
#include <QSocketNotifier>

#ifdef __linux__
#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <cerrno>
#endif

Q_LOGGING_CATEGORY(lcVol, "rc.volume")

VolumeKeys::VolumeKeys(const QString& namePattern, QObject* parent) : QObject(parent), m_pattern(namePattern) {
  m_rescan.setInterval(3000);
  connect(&m_rescan, &QTimer::timeout, this, &VolumeKeys::scan);
}

VolumeKeys::~VolumeKeys() { close(); }

void VolumeKeys::start() {
#ifdef __linux__
  scan();
  if (m_fd < 0) m_rescan.start();
#endif
}

void VolumeKeys::close() {
  delete m_notifier;
  m_notifier = nullptr;
#ifdef __linux__
  if (m_fd >= 0) ::close(m_fd);
#endif
  const bool was = m_fd >= 0;
  m_fd = -1;
  m_device.clear();
  if (was) emit availableChanged();
}

#ifdef __linux__
namespace {
bool hasKey(int fd, int code) {
  unsigned long bits[KEY_MAX / (8 * sizeof(unsigned long)) + 1] = {};
  if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(bits)), bits) < 0) return false;
  const size_t width = 8 * sizeof(unsigned long);
  return (bits[code / width] >> (code % width)) & 1UL;
}
}  // namespace
#endif

void VolumeKeys::scan() {
#ifdef __linux__
  if (m_fd >= 0) return;
  const QStringList nodes = QDir(QStringLiteral("/dev/input")).entryList({QStringLiteral("event*")}, QDir::System);
  for (const QString& node : nodes) {
    const QString path = QStringLiteral("/dev/input/") + node;
    const int fd = ::open(path.toLocal8Bit().constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) continue;
    char name[256] = {};
    ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
    const QString devName = QString::fromLocal8Bit(name);
    const bool match = m_pattern.isEmpty() ? hasKey(fd, KEY_VOLUMEUP) : devName.contains(m_pattern);
    if (!match) {
      ::close(fd);
      continue;
    }
    m_fd = fd;
    m_device = QStringLiteral("%1 (%2)").arg(devName, path);
    m_notifier = new QSocketNotifier(fd, QSocketNotifier::Read, this);
    connect(m_notifier, &QSocketNotifier::activated, this, &VolumeKeys::readEvents);
    m_rescan.stop();
    qCInfo(lcVol) << "volume keys:" << m_device;
    emit availableChanged();
    return;
  }
#endif
}

void VolumeKeys::readEvents() {
#ifdef __linux__
  input_event ev[32];
  for (;;) {
    const ssize_t n = ::read(m_fd, ev, sizeof(ev));
    if (n < 0 && errno == EAGAIN) return;
    if (n <= 0) {
      // ENODEV: the device went away. Look for it again.
      qCWarning(lcVol) << "volume keys lost:" << m_device;
      close();
      m_rescan.start();
      return;
    }
    for (size_t i = 0; i < size_t(n) / sizeof(input_event); ++i) {
      if (ev[i].type != EV_KEY || ev[i].value == 0) continue;  // presses (1) and repeats (2)
      if (ev[i].code == KEY_VOLUMEUP) emit pressed(QStringLiteral("up"), ev[i].value == 2);
      else if (ev[i].code == KEY_VOLUMEDOWN) emit pressed(QStringLiteral("down"), ev[i].value == 2);
    }
  }
#endif
}
