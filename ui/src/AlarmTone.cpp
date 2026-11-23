#include "AlarmTone.h"

#include <QDir>
#include <QFile>
#include <QLoggingCategory>
#include <QSettings>
#include <algorithm>
#include <cmath>
#include <QTemporaryFile>
#include <QUrl>

#if RC_UI_HAS_GST_SOUND
#include <gst/gst.h>
#elif RC_UI_HAS_SOUND
#include <QSoundEffect>
#endif

Q_LOGGING_CATEGORY(lcTone, "rc.tone")

namespace {
const char* kWav = ":/qt/qml/RcUi/resources/alarm.wav";
}

AlarmTone::AlarmTone(const QString& sink, QObject* parent)
    : QObject(parent), m_sink(sink.isEmpty() ? QStringLiteral("alsasink") : sink) {
  bool ok = false;
  const double saved = QSettings().value(QStringLiteral("ui/alarm_volume")).toDouble(&ok);
  if (ok) m_volume = std::clamp(saved, 0.1, 1.0);
  m_busPoll.setInterval(50);
  connect(&m_busPoll, &QTimer::timeout, this, &AlarmTone::pollBus);
}

AlarmTone::~AlarmTone() { stop(); }

void AlarmTone::setActive(bool on) {
  if (on == m_active) return;
  m_active = on;
  qCInfo(lcTone) << "alarm tone" << (on ? "on" : "off");
  emit activeChanged();
  on ? start() : stop();
}

void AlarmTone::test(int ms) {
  if (m_active) return;
  start();
  QTimer::singleShot(ms, this, [this] {
    if (!m_active) stop();
  });
}

void AlarmTone::setVolume(double v) {
  v = std::clamp(std::round(v * 10.0) / 10.0, 0.1, 1.0);
  if (v == m_volume) return;
  m_volume = v;
  QSettings().setValue(QStringLiteral("ui/alarm_volume"), v);
#if RC_UI_HAS_GST_SOUND
  if (m_pipeline) {
    if (GstElement* vol = gst_bin_get_by_name(GST_BIN(m_pipeline), "vol")) {
      g_object_set(vol, "volume", m_volume, nullptr);
      gst_object_unref(vol);
    }
  }
#elif RC_UI_HAS_SOUND
  if (m_effect) m_effect->setVolume(m_volume);
#endif
  emit volumeChanged();
}

void AlarmTone::setState(bool playing, const QString& error) {
  if (playing == m_playing && error == m_error) return;
  m_playing = playing;
  m_error = error;
  emit stateChanged();
}

#if RC_UI_HAS_GST_SOUND

void AlarmTone::start() {
  if (m_pipeline) return;
  gst_init(nullptr, nullptr);
  if (!m_wav) {
    // filesrc needs a real file; the resource is copied out once, to $TMPDIR (default /tmp; a
    // relative template would use the working directory, "/" under systemd, not writable by rc).
    m_wav = std::make_unique<QTemporaryFile>(QDir::tempPath() + QStringLiteral("/rc-alarm-XXXXXX.wav"));
    QFile res(QString::fromLatin1(kWav));
    if (!m_wav->open() || !res.open(QIODevice::ReadOnly) || m_wav->write(res.readAll()) <= 0 || !m_wav->flush()) {
      m_wav.reset();
      setState(false, QStringLiteral("cannot write the alarm tone to a temporary file"));
      qCWarning(lcTone) << "alarm tone:" << m_error;
      return;
    }
  }
  const QString desc =
      QStringLiteral("filesrc location=\"%1\" ! wavparse ! audioconvert ! volume name=vol volume=%2 ! audioconvert ! audioresample ! %3")
          .arg(m_wav->fileName(), QString::number(m_volume, 'f', 1), m_sink);
  GError* err = nullptr;
  m_pipeline = gst_parse_launch(desc.toUtf8().constData(), &err);
  if (err) {
    const QString msg = QString::fromUtf8(err->message);
    g_error_free(err);
    if (m_pipeline) gst_object_unref(m_pipeline);
    m_pipeline = nullptr;
    setState(false, msg);
    qCWarning(lcTone) << "alarm tone: cannot build" << desc << ":" << msg;
    return;
  }
  if (gst_element_set_state(m_pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
    // The bus carries the reason (e.g. the ALSA device cannot be opened); pollBus logs it.
    qCWarning(lcTone) << "alarm tone: pipeline did not start:" << desc;
  }
  m_busPoll.start();
  pollBus();
}

void AlarmTone::stop() {
  m_busPoll.stop();
  if (m_pipeline) {
    gst_element_set_state(m_pipeline, GST_STATE_NULL);
    gst_object_unref(m_pipeline);
    m_pipeline = nullptr;
  }
  setState(false, m_error);
}

void AlarmTone::pollBus() {
  if (!m_pipeline) return;
  GstBus* bus = gst_element_get_bus(m_pipeline);
  while (GstMessage* msg = gst_bus_pop_filtered(
             bus, GstMessageType(GST_MESSAGE_EOS | GST_MESSAGE_ERROR | GST_MESSAGE_STATE_CHANGED))) {
    switch (GST_MESSAGE_TYPE(msg)) {
      case GST_MESSAGE_EOS:
        // Loop: back to the start of the file.
        gst_element_seek_simple(m_pipeline, GST_FORMAT_TIME,
                                GstSeekFlags(GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_KEY_UNIT), 0);
        break;
      case GST_MESSAGE_ERROR: {
        GError* err = nullptr;
        gchar* dbg = nullptr;
        gst_message_parse_error(msg, &err, &dbg);
        const QString text = QString::fromUtf8(err ? err->message : "unknown error");
        qCWarning(lcTone) << "alarm tone:" << text << "(" << (dbg ? dbg : "") << ") sink:" << m_sink;
        if (err) g_error_free(err);
        g_free(dbg);
        gst_message_unref(msg);
        gst_object_unref(bus);
        // Torn down; the next activation tries again (e.g. after the codec appears).
        stop();
        setState(false, text);
        return;
      }
      case GST_MESSAGE_STATE_CHANGED:
        if (GST_MESSAGE_SRC(msg) == GST_OBJECT(m_pipeline)) {
          GstState old, cur, pending;
          gst_message_parse_state_changed(msg, &old, &cur, &pending);
          if (cur == GST_STATE_PLAYING) setState(true, QString());
        }
        break;
      default:
        break;
    }
    gst_message_unref(msg);
  }
  gst_object_unref(bus);
}

#elif RC_UI_HAS_SOUND

void AlarmTone::start() {
  if (!m_effect) {
    m_effect = new QSoundEffect(this);
    m_effect->setSource(QUrl(QStringLiteral("qrc") + QString::fromLatin1(kWav)));
    m_effect->setLoopCount(QSoundEffect::Infinite);
    m_effect->setVolume(m_volume);
    connect(m_effect, &QSoundEffect::statusChanged, this, [this] {
      if (m_effect->status() == QSoundEffect::Error) {
        setState(false, QStringLiteral("QSoundEffect error"));
        qCWarning(lcTone) << "alarm tone: QSoundEffect error (Qt Multimedia needs a PulseAudio server)";
      }
    });
    connect(m_effect, &QSoundEffect::playingChanged, this,
            [this] { setState(m_effect->isPlaying(), m_error); });
  }
  m_effect->play();
}

void AlarmTone::stop() {
  if (m_effect) m_effect->stop();
}

void AlarmTone::pollBus() {}

#else

void AlarmTone::start() { setState(false, QStringLiteral("built without sound")); }
void AlarmTone::stop() {}
void AlarmTone::pollBus() {}

#endif
