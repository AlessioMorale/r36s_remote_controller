#pragma once

#include <QObject>
#include <QString>
#include <QTimer>

class QSocketNotifier;

// The side volume buttons (R36S: the "gpio-keys-vol" input device, KEY_VOLUMEDOWN/UP). They are
// not a gamepad control, so the control daemon neither needs nor grabs them: the UI reads them
// itself (rc is in the input group), without a grab.
//
// The device is the first /dev/input/event* whose name contains ui.volume_keys_device, or, when
// that is empty (default), the first one with KEY_VOLUMEUP. Rescanned every few seconds while
// none is open, so a late or re-probed device is picked up. Linux only; elsewhere it stays idle.
class VolumeKeys : public QObject {
  Q_OBJECT
  Q_PROPERTY(bool available READ available NOTIFY availableChanged)
  Q_PROPERTY(QString device READ device NOTIFY availableChanged)

 public:
  explicit VolumeKeys(const QString& namePattern, QObject* parent = nullptr);
  ~VolumeKeys() override;

  void start();
  bool available() const { return m_fd >= 0; }
  QString device() const { return m_device; }

 signals:
  // `button` is "up" or "down"; `repeat` is true for the kernel's auto-repeat while held.
  void pressed(const QString& button, bool repeat);
  void availableChanged();

 private:
  void scan();
  void readEvents();
  void close();

  QString m_pattern;
  int m_fd = -1;
  QString m_device;
  QSocketNotifier* m_notifier = nullptr;
  QTimer m_rescan;
};
