#include "WifiMode.h"

#include <QLoggingCategory>
#include <QSettings>

#include <memory>

#include "AppConfig.h"

Q_LOGGING_CATEGORY(lcWifi, "rc.wifi")

namespace {
const char* kSettingsKey = "wifi/mode";
constexpr int kPollTimeoutMs = 3000;
constexpr int kUpWaitS = 30;    // AP start: the driver, then DHCP (dnsmasq) for the shared network
constexpr int kDownWaitS = 15;
}  // namespace

QStringList WifiMode::splitTerse(const QString& line) {
  QStringList out;
  QString cur;
  for (int i = 0; i < line.size(); ++i) {
    const QChar c = line.at(i);
    if (c == QLatin1Char('\\') && i + 1 < line.size()) {
      cur += line.at(++i);
    } else if (c == QLatin1Char(':')) {
      out << cur;
      cur.clear();
    } else {
      cur += c;
    }
  }
  out << cur;
  return out;
}

QList<WifiMode::Conn> WifiMode::parseConnections(const QByteArray& terse) {
  QList<Conn> out;
  for (const QByteArray& raw : terse.split('\n')) {
    const QString line = QString::fromUtf8(raw).trimmed();
    if (line.isEmpty()) continue;
    const QStringList f = splitTerse(line);
    if (f.size() < 3) continue;
    Conn c;
    c.name = f.at(0);
    c.active = f.at(1) == QLatin1String("yes");
    c.device = f.at(2) == QLatin1String("--") ? QString() : f.at(2);
    out << c;
  }
  return out;
}

QString WifiMode::errorLine(const QByteArray& stderrOut) {
  for (const QByteArray& raw : stderrOut.split('\n')) {
    QString l = QString::fromUtf8(raw).trimmed();
    if (l.isEmpty()) continue;
    if (l.startsWith(QLatin1String("Error: "))) l = l.mid(7);
    return l;
  }
  return {};
}

WifiMode::WifiMode(const AppConfig* cfg, QObject* parent) : QObject(parent), m_cfg(cfg) {
  m_pollTimer.setInterval(cfg->netPollMs());
  connect(&m_pollTimer, &QTimer::timeout, this, &WifiMode::poll);
  const QString saved = QSettings().value(QLatin1String(kSettingsKey)).toString();
  if (saved == QLatin1String("ap")) m_wanted = saved;
}

void WifiMode::start() {
  if (m_cfg->apConnection().isEmpty()) {
    m_unavailableReason = QStringLiteral("off in config");
    emit changed();
    return;
  }
  m_pollTimer.start();
  poll();
}

void WifiMode::run(const QStringList& args, int timeoutMs, Done done, QPointer<QProcess>* slot) {
  auto* p = new QProcess(this);
  p->setProcessChannelMode(QProcess::SeparateChannels);
  // Untranslated messages: errorLine() and the menu expect English.
  auto env = QProcessEnvironment::systemEnvironment();
  env.insert(QStringLiteral("LC_ALL"), QStringLiteral("C"));
  p->setProcessEnvironment(env);
  auto finished = std::make_shared<bool>(false);
  auto timedOut = std::make_shared<bool>(false);
  auto finish = [p, done, finished, slot](bool ok, const QByteArray& err) {
    if (*finished) return;
    *finished = true;
    if (slot && *slot == p) *slot = nullptr;
    const QByteArray out = p->readAllStandardOutput();
    p->deleteLater();
    done(ok, out, err);
  };
  connect(p, &QProcess::errorOccurred, this, [this, p, finish, timedOut](QProcess::ProcessError e) {
    if (e == QProcess::FailedToStart)
      finish(false, QByteArray("Error: ") + m_cfg->nmcli().toUtf8() + " not found");
    else if (*timedOut)
      finish(false, "Error: timed out");
    else if (e == QProcess::Crashed)
      finish(false, p->readAllStandardError());
  });
  connect(p, &QProcess::finished, this, [p, finish, timedOut](int code, QProcess::ExitStatus st) {
    if (*timedOut) return finish(false, "Error: timed out");
    const QByteArray err = p->readAllStandardError();
    finish(st == QProcess::NormalExit && code == 0,
           err.isEmpty() ? QByteArray("Error: nmcli exit status ") + QByteArray::number(code) : err);
  });
  QTimer::singleShot(timeoutMs, p, [p, timedOut] {
    *timedOut = true;
    p->kill();
  });
  if (slot) *slot = p;
  p->start(m_cfg->nmcli(), args, QIODevice::ReadOnly);
}

void WifiMode::poll() {
  if (m_poll || m_action) return;  // still polling, or switching (state in flux)
  run({QStringLiteral("-t"), QStringLiteral("-f"), QStringLiteral("NAME,ACTIVE,DEVICE"),
                QStringLiteral("connection"), QStringLiteral("show")},
               kPollTimeoutMs, [this](bool ok, const QByteArray& out, const QByteArray& err) {
                 bool available = false;
                 QString mode = QStringLiteral("unknown");
                 QString reason;
                 QString device;
                 if (!ok) {
                   reason = errorLine(err);
                 } else {
                   mode = QStringLiteral("client");
                   reason = QStringLiteral("no %1 profile (provision.sh)").arg(m_cfg->apConnection());
                   for (const Conn& c : parseConnections(out)) {
                     if (c.name != m_cfg->apConnection()) continue;
                     available = true;
                     reason.clear();
                     if (c.active) {
                       mode = QStringLiteral("ap");
                       device = c.device;
                     }
                   }
                 }
                 if (available != m_available || mode != m_mode || reason != m_unavailableReason ||
                     device != m_apDevice) {
                   if (mode != m_mode) qCInfo(lcWifi) << "mode" << mode << device;
                   m_available = available;
                   m_mode = mode;
                   m_unavailableReason = reason;
                   m_apDevice = device;
                   emit changed();
                 }
                 if (m_available && !m_ssidRead) {
                   m_ssidRead = true;
                   run({QStringLiteral("-g"), QStringLiteral("802-11-wireless.ssid"), QStringLiteral("connection"),
                        QStringLiteral("show"), QStringLiteral("id"), m_cfg->apConnection()},
                       kPollTimeoutMs, [this](bool ok2, const QByteArray& out2, const QByteArray&) {
                         if (!ok2) return;
                         const QString ssid = splitTerse(QString::fromUtf8(out2).trimmed()).value(0);
                         if (ssid != m_apSsid) {
                           m_apSsid = ssid;
                           emit changed();
                         }
                       });
                 }
                 reconcile();
               },
               &m_poll);
}

void WifiMode::reconcile() {
  if (m_wanted != QLatin1String("ap") || !m_available || m_mode != QLatin1String("client") || m_action) return;
  if (m_lastAttempt.isValid() && m_lastAttempt.elapsed() < m_cfg->apRetryMs()) return;
  apply(QStringLiteral("ap"), true);
}

void WifiMode::setMode(const QString& mode) {
  if (mode != QLatin1String("client") && mode != QLatin1String("ap")) return;
  if (mode != m_wanted) {
    m_wanted = mode;
    QSettings().setValue(QLatin1String(kSettingsKey), mode);
    emit changed();
  }
  if (!m_available) {
    emit finished(false, QStringLiteral("Access point not available: ") + m_unavailableReason);
    return;
  }
  if (m_action) return;  // the running switch is followed by a poll, which reconciles
  if (mode == QLatin1String("client") && m_mode != QLatin1String("ap")) {
    emit finished(true, QStringLiteral("WiFi client: joining known networks"));
    return;
  }
  if (mode == QLatin1String("ap") && m_mode == QLatin1String("ap")) {
    emit finished(true, QStringLiteral("Access point already on"));
    return;
  }
  apply(mode, false);
}

void WifiMode::apply(const QString& mode, bool automatic) {
  const bool up = mode == QLatin1String("ap");
  m_lastAttempt.start();
  qCInfo(lcWifi) << (up ? "starting access point" : "stopping access point") << m_cfg->apConnection()
                 << (automatic ? "(automatic)" : "");
  const int waitS = up ? kUpWaitS : kDownWaitS;
  run({QStringLiteral("--wait"), QString::number(waitS), QStringLiteral("connection"),
                  up ? QStringLiteral("up") : QStringLiteral("down"), QStringLiteral("id"), m_cfg->apConnection()},
                 (waitS + 5) * 1000, [this, up, automatic](bool ok, const QByteArray&, const QByteArray& err) {
                   QString msg;
                   if (ok) {
                     setError({});
                     msg = up ? QStringLiteral("Access point on") + (m_apSsid.isEmpty() ? QString() : QStringLiteral(": ") + m_apSsid)
                              : QStringLiteral("WiFi client: joining known networks");
                   } else {
                     setError(errorLine(err));
                     msg = (up ? QStringLiteral("Access point failed: ") : QStringLiteral("Stopping access point failed: ")) + m_error;
                     qCWarning(lcWifi) << msg;
                   }
                   emit changed();
                   if (!automatic) emit finished(ok, msg);
                   poll();
                 },
                 &m_action);
  emit changed();
}

void WifiMode::setError(const QString& e) {
  if (e == m_error) return;
  m_error = e;
  emit changed();
}
