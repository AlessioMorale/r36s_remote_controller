#include "AppConfig.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSettings>

namespace {
QString str(const QJsonObject& o, const char* key, const QString& def) {
  const auto v = o.value(QLatin1String(key));
  return v.isString() ? v.toString() : def;
}
int num(const QJsonObject& o, const char* key, int def) {
  const auto v = o.value(QLatin1String(key));
  return v.isDouble() ? v.toInt() : def;
}
bool flag(const QJsonObject& o, const char* key, bool def) {
  const auto v = o.value(QLatin1String(key));
  return v.isBool() ? v.toBool() : def;
}
}  // namespace

AppConfig::AppConfig(QObject* parent) : QObject(parent) {}

bool AppConfig::load(const QString& path) {
  QStringList candidates;
  if (!path.isEmpty()) {
    candidates << path;
  } else {
    const QString env = qEnvironmentVariable("RC_UI_CONFIG");
    if (!env.isEmpty()) candidates << env;
    candidates << QStringLiteral("/etc/rc/ui.json");
  }
  for (const QString& c : candidates) {
    QFile f(c);
    if (!f.exists()) continue;
    if (!f.open(QIODevice::ReadOnly)) {
      m_error = QStringLiteral("cannot open %1").arg(c);
      continue;
    }
    QJsonParseError pe{};
    const auto doc = QJsonDocument::fromJson(f.readAll(), &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
      m_error = QStringLiteral("%1: %2").arg(c, pe.errorString());
      continue;
    }
    loadFromJson(doc.object());
    m_source = c;
    return true;
  }
  if (!path.isEmpty() && m_error.isEmpty()) m_error = QStringLiteral("%1 not found").arg(path);
  return false;
}

void AppConfig::loadFromJson(const QJsonObject& root) {
  const auto ipc = root.value(QLatin1String("ipc")).toObject();
  m_socketPath = str(ipc, "socket_path", m_socketPath);
  m_reconnectMs = num(ipc, "reconnect_ms", m_reconnectMs);
  m_requestTimeoutMs = num(ipc, "request_timeout_ms", m_requestTimeoutMs);

  const auto robot = root.value(QLatin1String("robot")).toObject();
  m_robotHost = str(robot, "host", m_robotHost);
  m_bridgePort = num(robot, "bridge_port", m_bridgePort);
  m_probeIntervalMs = num(robot, "probe_interval_ms", m_probeIntervalMs);
  m_probeTimeoutMs = num(robot, "probe_timeout_ms", m_probeTimeoutMs);

  m_signallerPort = num(robot, "signaller_port", m_signallerPort);

  const auto video = root.value(QLatin1String("video")).toObject();
  m_videoSource = str(video, "source", m_videoSource);
  m_webrtcStun = str(video, "stun_server", m_webrtcStun);
  m_webrtcStallMs = num(video, "stall_ms", m_webrtcStallMs);
  m_webrtcConnectTimeoutMs = num(video, "connect_timeout_ms", m_webrtcConnectTimeoutMs);

  const auto lb = root.value(QLatin1String("lichtblick")).toObject();
  m_lichtblickEnabled = flag(lb, "enabled", m_lichtblickEnabled);
  m_lichtblickUrlTemplate = str(lb, "url", m_lichtblickUrlTemplate);
  m_lichtblickMapUrlTemplate = str(lb, "map_url", m_lichtblickMapUrlTemplate);
  m_chromiumFlags = str(lb, "chromium_flags", m_chromiumFlags);
  m_lbLoadTimeoutMs = num(lb, "load_timeout_ms", m_lbLoadTimeoutMs);
  m_lbPingIntervalMs = num(lb, "ping_interval_ms", m_lbPingIntervalMs);
  m_lbHangTimeoutMs = num(lb, "hang_timeout_ms", m_lbHangTimeoutMs);

  const auto net = root.value(QLatin1String("net")).toObject();
  // net.interfaces: "auto" | "off" | ["eth0", "wlan0", ...]. The older net.wifi_interface is
  // honoured only as "" (= off, used by the screenshot script); a name there no longer limits
  // the UI to WiFi, so an existing /etc/rc/ui.json with "wlan0" also works over Ethernet.
  const QJsonValue ifs = net.value(QLatin1String("interfaces"));
  if (ifs.isArray()) {
    m_netInterfaces.clear();
    for (const auto& v : ifs.toArray())
      if (!v.toString().isEmpty()) m_netInterfaces << v.toString();
    m_netAuto = false;
    m_netOff = m_netInterfaces.isEmpty();
  } else if (ifs.isString()) {
    m_netOff = ifs.toString() == QLatin1String("off");
    m_netAuto = !m_netOff;
  } else if (net.value(QLatin1String("wifi_interface")).toString(QStringLiteral("x")).isEmpty()) {
    m_netOff = true;
    m_netAuto = false;
  }
  m_zerotierCli = str(net, "zerotier_cli", m_zerotierCli);
  m_zerotierNetwork = str(net, "zerotier_network", m_zerotierNetwork);
  m_robotNodeId = str(net, "robot_node_id", m_robotNodeId);
  m_netPollMs = num(net, "poll_ms", m_netPollMs);

  const auto wifi = root.value(QLatin1String("wifi")).toObject();
  m_nmcli = str(wifi, "nmcli", m_nmcli);
  m_apConnection = str(wifi, "ap_connection", m_apConnection);
  m_apRobotHost = str(wifi, "ap_robot_host", m_apRobotHost);
  m_apRetryMs = num(wifi, "retry_ms", m_apRetryMs);

  const auto ui = root.value(QLatin1String("ui")).toObject();
  m_theme = str(ui, "theme", m_theme);
  m_view = str(ui, "view", m_view);

  const auto keys = root.value(QLatin1String("drive_keys")).toObject();
  m_viewKey = str(keys, "view", m_viewKey);
  m_mapModeKey = str(keys, "map_mode", m_mapModeKey);
  m_mapResetKey = str(keys, "map_reset", m_mapResetKey);
  m_layout = str(ui, "layout", m_layout);
  m_fullscreen = flag(ui, "fullscreen", m_fullscreen);
  m_soundEnabled = flag(ui, "sound", m_soundEnabled);
  m_audioSink = str(ui, "audio_sink", m_audioSink);
  m_volumeKeysDevice = str(ui, "volume_keys_device", m_volumeKeysDevice);
  m_staleUiMs = num(ui, "stale_ui_ms", m_staleUiMs);
  m_daemonLostMs = num(ui, "daemon_lost_ms", m_daemonLostMs);
  m_fontFamily = str(ui, "font_family", m_fontFamily);
}

void AppConfig::restorePersistedTheme() {
  QSettings s;
  const QString t = s.value(QStringLiteral("ui/theme")).toString();
  if (t == QLatin1String("dark") || t == QLatin1String("light")) {
    m_theme = t;
    emit themeChanged();
  }
}

void AppConfig::restorePersistedView() {
  const QString v = QSettings().value(QStringLiteral("ui/view")).toString();
  if (views().contains(v) && v != m_view) {
    m_view = v;
    emit viewChanged();
    emit lichtblickUrlChanged();
  }
}

bool AppConfig::mapAvailable() const { return webEngineAvailable() && m_lichtblickEnabled; }

QStringList AppConfig::views() const {
  QStringList v{QStringLiteral("video")};
  if (mapAvailable()) v << QStringLiteral("map");
  return v;
}

QString AppConfig::view() const { return views().contains(m_view) ? m_view : QStringLiteral("video"); }

void AppConfig::setView(const QString& view) {
  if (!views().contains(view)) return;
  if (view == m_view) return;
  QSettings().setValue(QStringLiteral("ui/view"), view);
  overrideView(view);
}

void AppConfig::overrideView(const QString& view) {
  if (!views().contains(view)) return;
  if (view == m_view) return;
  m_view = view;
  emit viewChanged();
  emit lichtblickUrlChanged();
}

void AppConfig::setTheme(const QString& theme) {
  if (theme == m_theme) return;
  m_theme = theme;
  QSettings s;
  s.setValue(QStringLiteral("ui/theme"), theme);
  emit themeChanged();
}

void AppConfig::overrideTheme(const QString& theme) {
  if (theme == m_theme) return;
  m_theme = theme;
  emit themeChanged();
}

QString AppConfig::robotHost() const {
  return m_apActive && !m_apRobotHost.isEmpty() ? m_apRobotHost : m_robotHost;
}

void AppConfig::setApActive(bool on) {
  if (on == m_apActive) return;
  m_apActive = on;
  emit robotHostChanged();
  emit lichtblickUrlChanged();
}

QString AppConfig::lichtblickUrl() const {
  QString u = m_lichtblickUrlTemplate;
  if (view() == QLatin1String("map")) {
    if (!m_lichtblickMapUrlTemplate.isEmpty())
      u = m_lichtblickMapUrlTemplate;
    else
      u.replace(QLatin1String("/index.html"), QLatin1String("/map.html"));
  }
  u.replace(QLatin1String("{host}"), robotHost());
  u.replace(QLatin1String("{port}"), QString::number(m_bridgePort));
  return u;
}

QString AppConfig::videoSource() const {
  if (m_videoSource == QLatin1String("none") || m_videoSource == QLatin1String("lichtblick") ||
      m_videoSource == QLatin1String("webrtc"))
    return m_videoSource;
  return webrtcAvailable() ? QStringLiteral("webrtc") : QStringLiteral("lichtblick");
}

QString AppConfig::signallerUri() const {
  return QStringLiteral("ws://%1:%2").arg(robotHost()).arg(m_signallerPort);
}

int AppConfig::probePort() const {
  // The map is always Lichtblick, so it needs the bridge even when the video is WebRTC.
  return videoSource() == QLatin1String("webrtc") && view() == QLatin1String("video") ? m_signallerPort
                                                                                       : m_bridgePort;
}

bool AppConfig::webrtcAvailable() const { return RC_UI_HAS_WEBRTC; }
bool AppConfig::webEngineAvailable() const { return RC_UI_HAS_WEBENGINE; }
bool AppConfig::soundAvailable() const { return RC_UI_HAS_SOUND; }
QString AppConfig::uiVersion() const { return QStringLiteral(RC_UI_VERSION); }
