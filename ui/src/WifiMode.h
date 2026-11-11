#pragma once

#include <QByteArray>
#include <QElapsedTimer>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QStringList>
#include <QTimer>

#include <functional>

class AppConfig;

// Switches the handheld's WiFi between client and access point, so the rover can be used where
// there is no WiFi network to join (the robot joins the handheld instead).
//
// * client: NetworkManager joins whichever known network it finds (its own autoconnect).
// * ap:     the provisioned NetworkManager profile wifi.ap_connection ("rc-ap": mode ap,
//           ipv4.method shared, so NetworkManager runs DHCP on 10.42.0.0/24) is active.
//
// Everything goes through `nmcli`; the rc user may only activate and deactivate connections
// (polkit network-control, installed by provision.sh). The choice is persisted in QSettings and
// re-applied at start and whenever the AP drops (e.g. the dongle was replugged), at most every
// wifi.retry_ms. Choosing client only takes the AP down; it never forces a particular network.
//
// Like NetStatus this is informational and comfort only: switching never touches ELRS (R1, R2)
// and nothing waits on it (R3).
class WifiMode : public QObject {
  Q_OBJECT
  // nmcli runs and the AP profile exists
  Q_PROPERTY(bool available READ available NOTIFY changed)
  // "client" / "ap", or "unknown" before the first answer from nmcli
  Q_PROPERTY(QString mode READ mode NOTIFY changed)
  // the persisted choice: "client" / "ap"
  Q_PROPERTY(QString wanted READ wanted NOTIFY changed)
  Q_PROPERTY(bool busy READ busy NOTIFY changed)
  Q_PROPERTY(QString error READ error NOTIFY changed)
  Q_PROPERTY(QString apSsid READ apSsid NOTIFY changed)
  Q_PROPERTY(QString apDevice READ apDevice NOTIFY changed)
  Q_PROPERTY(QString unavailableReason READ unavailableReason NOTIFY changed)

 public:
  struct Conn {
    QString name;
    bool active = false;
    QString device;
  };
  // `nmcli -t -f NAME,ACTIVE,DEVICE connection show`: one connection per line, fields split on
  // ':' with ':' and '\' inside a value escaped by a backslash.
  static QList<Conn> parseConnections(const QByteArray& terse);
  static QStringList splitTerse(const QString& line);
  // The first line of nmcli's error output without the "Error: " prefix.
  static QString errorLine(const QByteArray& stderrOut);

  explicit WifiMode(const AppConfig* cfg, QObject* parent = nullptr);
  void start();

  bool available() const { return m_available; }
  QString mode() const { return m_mode; }
  QString wanted() const { return m_wanted; }
  bool busy() const { return m_action != nullptr; }
  QString error() const { return m_error; }
  QString apSsid() const { return m_apSsid; }
  QString apDevice() const { return m_apDevice; }
  QString unavailableReason() const { return m_unavailableReason; }

  // "client" or "ap": persisted, then applied. finished() reports the result.
  Q_INVOKABLE void setMode(const QString& mode);

 signals:
  void changed();
  void finished(bool ok, const QString& message);

 private:
  using Done = std::function<void(bool ok, const QByteArray& out, const QByteArray& err)>;
  // `slot` (optional) holds the process while it runs; it is set before the process starts, as a
  // failure to start can be reported synchronously.
  void run(const QStringList& args, int timeoutMs, Done done, QPointer<QProcess>* slot = nullptr);
  void poll();
  void reconcile();
  void apply(const QString& mode, bool automatic);
  void setError(const QString& e);

  const AppConfig* m_cfg;
  QTimer m_pollTimer;
  QPointer<QProcess> m_poll;
  QPointer<QProcess> m_action;
  QElapsedTimer m_lastAttempt;

  bool m_available = false;
  bool m_ssidRead = false;
  QString m_mode = QStringLiteral("unknown");
  QString m_wanted = QStringLiteral("client");
  QString m_error;
  QString m_apSsid;
  QString m_apDevice;
  QString m_unavailableReason = QStringLiteral("checking…");
};
