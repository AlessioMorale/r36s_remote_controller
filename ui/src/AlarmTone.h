#pragma once

#include <QObject>
#include <QString>
#include <QTimer>
#include <memory>

class QSoundEffect;
class QTemporaryFile;
typedef struct _GstElement GstElement;

// The loud-alarm tone (design §3.2): resources/alarm.wav, looped while `active`.
//
// With GStreamer (the handheld) it plays through `filesrc ! wavparse ! audioconvert !
// audioresample ! <sink>`, sink = ui.audio_sink (default "alsasink"). That reaches the sound card
// directly: noble's Qt Multimedia 6.4 only plays through PulseAudio, and the UI service has no
// sound server, so QSoundEffect was silent without a warning. Pipeline errors are logged once per
// start and shown in `error`. Without GStreamer it falls back to QSoundEffect (desktop builds).
class AlarmTone : public QObject {
  Q_OBJECT
  Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
  Q_PROPERTY(bool playing READ playing NOTIFY stateChanged)
  Q_PROPERTY(QString error READ error NOTIFY stateChanged)
  // 0.1 .. 1.0 of the tone's full level, in steps of 0.1; persisted (QSettings ui/alarm_volume).
  // Never below 0.1: an alarm is silenced per alarm (Main.qml), not by turning it all the way down.
  Q_PROPERTY(double volume READ volume WRITE setVolume NOTIFY volumeChanged)
  // Set by Main.qml: the active loud alarms were muted with a volume button (for the banners).
  Q_PROPERTY(bool muted MEMBER m_muted NOTIFY mutedChanged)

 public:
  // `sink`: a gst-launch style sink description, e.g. "alsasink device=hw:0" (GStreamer only).
  explicit AlarmTone(const QString& sink, QObject* parent = nullptr);
  ~AlarmTone() override;

  bool active() const { return m_active; }
  void setActive(bool on);
  // Plays the tone for `ms` (menu: "Test alarm tone"); does nothing while an alarm sounds.
  Q_INVOKABLE void test(int ms);
  bool playing() const { return m_playing; }
  QString error() const { return m_error; }
  double volume() const { return m_volume; }
  void setVolume(double v);
  Q_INVOKABLE void stepVolume(int steps) { setVolume(m_volume + 0.1 * steps); }

 signals:
  void activeChanged();
  void stateChanged();
  void volumeChanged();
  void mutedChanged();

 private:
  void start();
  void stop();
  void pollBus();
  void setState(bool playing, const QString& error);

  QString m_sink;
  bool m_active = false;
  bool m_playing = false;
  QString m_error;
  double m_volume = 1.0;
  bool m_muted = false;

  std::unique_ptr<QTemporaryFile> m_wav;  // the qrc resource, as a file for filesrc
  GstElement* m_pipeline = nullptr;
  QTimer m_busPoll;                       // no GLib main loop needed
  QSoundEffect* m_effect = nullptr;
};
