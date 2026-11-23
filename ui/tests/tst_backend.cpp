// Unit tests for the UI backend: IPC framing, IpcClient (against a real
// QLocalServer), TelemetryModel / AlarmModel / ParamModel parsing, and the
// zerotier-cli JSON parsers used by NetStatus, and WifiMode against a fake nmcli.
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QFile>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>

#include "AlarmModel.h"
#include "AlarmTone.h"
#include "AppConfig.h"
#include "IpcClient.h"
#include "IpcFraming.h"
#include "NetStatus.h"
#include "ParamModel.h"
#include "TelemetryModel.h"
#include "WifiMode.h"

namespace {
QJsonObject json(const char* s) { return QJsonDocument::fromJson(QByteArray(s)).object(); }

// Example telemetry from docs/ipc.md.
const char* kTelemetry = R"({
  "type": "telemetry", "seq": 1234,
  "link": {"lq": 98, "rssi_dbm": -64, "snr_db": 9, "tx_power_mw": 100, "rf_mode": 7,
           "downlink_lq": 97, "downlink_rssi_dbm": -66, "age_ms": 120, "stale": false},
  "battery": {"voltage": 15.6, "current": 1.2, "used_mah": 450, "percent": 72, "age_ms": 400, "stale": false},
  "status": {"text": "RDY", "age_ms": 300, "stale": false},
  "arm": {"state": "armed", "deadman": true, "aux1": true},
  "input": {"mode": "drive", "device": true, "turbo": false},
  "channels": [1500, 1500, 1500, 1500, 2000, 1000, 1500, 1500, 1500, 1500, 1500, 1500, 1500, 1500, 1500, 1500],
  "tx": {"serial_open": true, "synced": true, "frame_period_us": 4000, "frames": 81234},
  "module": {"name": "ELRS TX 2400", "connected": true},
  "overrides": [{"channel": 2, "value_us": 1600, "expires_in_ms": 300}]
})";

// Example params from docs/ipc.md, plus a float, a hidden entry and gap options.
const char* kParams = R"({
  "type": "params", "complete": true,
  "device": {"name": "ELRS TX 2400", "serial": 1162629715, "firmware": 197891, "parameters_total": 25},
  "params": [
    {"number": 5, "parent": 4, "type": "text_selection", "name": "Max Power", "hidden": false,
     "value": 3, "min": 0, "max": 4, "options": ["10", "25", "50", "100", "250"], "unit": "mW"},
    {"number": 4, "parent": 0, "type": "folder", "name": "TX Power", "hidden": false, "children": [5, 6]},
    {"number": 9, "parent": 0, "type": "command", "name": "Bind", "hidden": false, "status": 0, "info": ""},
    {"number": 1, "parent": 0, "type": "text_selection", "name": "Packet Rate", "hidden": false,
     "value": 1, "min": 0, "max": 3, "options": ["50Hz", "", "150Hz", "250Hz"], "unit": ""},
    {"number": 12, "parent": 0, "type": "float", "name": "Gain", "hidden": false,
     "value": 125, "min": 0, "max": 500, "decimal_point": 2, "step": 5, "unit": "x"},
    {"number": 13, "parent": 0, "type": "info", "name": "Hidden", "hidden": true, "text": "x"}
  ]
})";
}  // namespace

class TstBackend : public QObject {
  Q_OBJECT

 private slots:
  // ---------------------------------------------------------------- framing
  void framingRoundTrip() {
    const QJsonObject msg{{"type", "hello"}, {"version", 1}, {"daemon", "0.1.0"}};
    const QByteArray wire = ipc::encode(msg);
    QCOMPARE(qFromBigEndian<quint32>(reinterpret_cast<const uchar*>(wire.constData())), quint32(wire.size() - 4));
    ipc::FrameDecoder d;
    QList<QJsonObject> out;
    QCOMPARE(d.feed(wire, out), ipc::FrameDecoder::Error::None);
    QCOMPARE(out.size(), 1);
    QCOMPARE(out.first(), msg);
    QCOMPARE(d.buffered(), 0);
  }

  void framingByteByByte() {
    const QByteArray wire = ipc::encode(json(kTelemetry));
    ipc::FrameDecoder d;
    QList<QJsonObject> out;
    for (int i = 0; i < wire.size(); ++i) {
      QCOMPARE(d.feed(wire.mid(i, 1), out), ipc::FrameDecoder::Error::None);
      QCOMPARE(out.size(), i == wire.size() - 1 ? 1 : 0);
    }
    QCOMPARE(out.first().value("seq").toInt(), 1234);
  }

  void framingSeveralInOneChunk() {
    QByteArray wire;
    for (int i = 0; i < 3; ++i) wire += ipc::encode(QJsonObject{{"type", "ack"}, {"id", i}, {"ok", true}});
    const QByteArray partial = ipc::encode(QJsonObject{{"type", "ack"}, {"id", 99}});
    wire += partial.left(6);
    ipc::FrameDecoder d;
    QList<QJsonObject> out;
    QCOMPARE(d.feed(wire, out), ipc::FrameDecoder::Error::None);
    QCOMPARE(out.size(), 3);
    QCOMPARE(out.at(2).value("id").toInt(), 2);
    QCOMPARE(d.buffered(), 6);
    QCOMPARE(d.feed(partial.mid(6), out), ipc::FrameDecoder::Error::None);
    QCOMPARE(out.size(), 4);
    QCOMPARE(out.last().value("id").toInt(), 99);
  }

  void framingRejectsOversize() {
    QByteArray hdr(4, 0);
    qToBigEndian<quint32>(ipc::kMaxMessageBytes + 1, reinterpret_cast<uchar*>(hdr.data()));
    ipc::FrameDecoder d;
    QList<QJsonObject> out;
    QCOMPARE(d.feed(hdr, out), ipc::FrameDecoder::Error::TooLarge);
    // Exactly the maximum is fine (it just waits for the body).
    ipc::FrameDecoder d2;
    qToBigEndian<quint32>(ipc::kMaxMessageBytes, reinterpret_cast<uchar*>(hdr.data()));
    QCOMPARE(d2.feed(hdr, out), ipc::FrameDecoder::Error::None);
  }

  void framingRejectsBadJson() {
    QByteArray bad = "{not json";
    QByteArray hdr(4, 0);
    qToBigEndian<quint32>(quint32(bad.size()), reinterpret_cast<uchar*>(hdr.data()));
    ipc::FrameDecoder d;
    QList<QJsonObject> out;
    QCOMPARE(d.feed(hdr + bad, out), ipc::FrameDecoder::Error::BadJson);
    // A JSON array is not an object either.
    ipc::FrameDecoder d2;
    QByteArray arr = "[1,2]";
    qToBigEndian<quint32>(quint32(arr.size()), reinterpret_cast<uchar*>(hdr.data()));
    QCOMPARE(d2.feed(hdr + arr, out), ipc::FrameDecoder::Error::BadJson);
  }

  // -------------------------------------------------------------- telemetry
  void telemetryParsesIpcExample() {
    TelemetryModel t(1000);
    QSignalSpy spy(&t, &TelemetryModel::updated);
    QVERIFY(t.update(json(kTelemetry)));
    QCOMPARE(spy.count(), 1);
    QVERIFY(t.valid());
    QVERIFY(t.fresh());
    QCOMPARE(t.seq(), 1234);
    QCOMPARE(t.link().value("lq").toInt(), 98);
    QCOMPARE(t.link().value("rssi_dbm").toInt(), -64);
    QCOMPARE(t.battery().value("voltage").toDouble(), 15.6);
    QCOMPARE(t.status().value("text").toString(), QString("RDY"));
    QCOMPARE(t.arm().value("state").toString(), QString("armed"));
    QCOMPARE(t.overrides().size(), 1);
    QCOMPARE(t.overrides().first().toMap().value("value_us").toInt(), 1600);
    QCOMPARE(t.channels().size(), 16);
    QVERIFY(!t.menuMode());
    QVERIFY(t.isLive("link"));
    QVERIFY(!t.update(json(R"({"type":"alarm"})")));
  }

  void telemetryNullsAndStale() {
    TelemetryModel t(1000);
    QVERIFY(t.update(json(R"({"type":"telemetry","seq":1,"link":null,
        "battery":{"voltage":15.1,"percent":null,"age_ms":5000,"stale":true},
        "status":{"text":"FLT:MOTOR_L","age_ms":10,"stale":false},
        "input":{"mode":"menu","device":false,"turbo":false},"overrides":[]})")));
    QVERIFY(t.link().isEmpty());
    QVERIFY(!t.link().contains("lq"));
    QVERIFY(!t.battery().contains("percent"));  // null field -> absent -> "n/a"
    QVERIFY(t.battery().value("stale").toBool());
    QVERIFY(!t.isLive("link"));
    QVERIFY(!t.isLive("battery"));
    QVERIFY(t.isLive("status"));
    QVERIFY(t.menuMode());
    QVERIFY(t.arm().isEmpty());
  }

  void telemetryGoesStaleWithoutSnapshots() {
    TelemetryModel t(100);
    QSignalSpy spy(&t, &TelemetryModel::freshChanged);
    QVERIFY(t.update(json(kTelemetry)));
    QVERIFY(t.fresh());
    QTRY_VERIFY_WITH_TIMEOUT(!t.fresh(), 1000);
    QVERIFY(!t.isLive("link"));
    QVERIFY(t.update(json(kTelemetry)));
    QVERIFY(t.fresh());
    t.connectionLost();
    QVERIFY(!t.fresh());
  }

  // ----------------------------------------------------------------- alarms
  void alarms() {
    AlarmModel a;
    QVERIFY(a.apply(json(R"({"type":"alarm","id":"elrs_lost","level":"loud","active":true,"message":"ELRS link lost"})")));
    QVERIFY(a.apply(json(R"({"type":"alarm","id":"battery_stale","level":"visible","active":true,"message":"x"})")));
    QVERIFY(a.loud());
    QVERIFY(a.elrsLost());
    QCOMPARE(a.loudAlarms().size(), 1);
    QCOMPARE(a.activeIds().size(), 2);
    a.setLocal(AlarmModel::kDaemonLost, "loud", "daemon", true);
    a.clearDaemonAlarms();
    QCOMPARE(a.activeIds(), QStringList{AlarmModel::kDaemonLost});
    a.setLocal(AlarmModel::kDaemonLost, "loud", "daemon", false);
    QVERIFY(!a.loud());
    QVERIFY(a.apply(json(R"({"type":"alarm","id":"status_stale","level":"visible","active":true})")));
    QVERIFY(a.isActive("status_stale"));
    QVERIFY(!a.loud());
    QVERIFY(a.apply(json(R"({"type":"alarm","id":"status_stale","level":"visible","active":false})")));
    QVERIFY(a.activeIds().isEmpty());
  }

  // ----------------------------------------------------------------- params
  void paramsTree() {
    ParamModel p;
    QVERIFY(p.setTree(json(kParams)));
    QVERIFY(p.complete());
    QCOMPARE(p.device().value("name").toString(), QString("ELRS TX 2400"));
    const auto root = p.childrenOf(0);
    QStringList names;
    for (const auto& v : root) names << v.toMap().value("name").toString();
    QCOMPARE(names, (QStringList{"Packet Rate", "TX Power", "Bind", "Gain"}));  // hidden skipped
    const auto tx = p.childrenOf(4);  // children [5, 6]; only 5 has parent 4
    QCOMPARE(tx.size(), 1);
    QCOMPARE(p.displayValue(5), QString("100 mW"));
    QCOMPARE(p.displayValue(5, 4), QString("250 mW"));
    QCOMPARE(p.displayValue(12), QString("1.25 x"));
    QCOMPARE(p.displayValue(9), QString("Run"));
    QVERIFY(p.isEditable(5));
    QVERIFY(!p.isEditable(9));
    // Stepping clamps at max and skips ELRS' empty (unavailable) options.
    QCOMPARE(p.stepValue(5, 4, +1).toInt(), 4);
    QCOMPARE(p.stepValue(5, 3, +1).toInt(), 4);
    QCOMPARE(p.stepValue(1, 0, +1).toInt(), 2);
    QCOMPARE(p.stepValue(1, 2, -1).toInt(), 0);
    QCOMPARE(p.stepValue(12, 125, +1).toLongLong(), 130);
    QCOMPARE(p.stepValue(12, 498, +1).toLongLong(), 500);
  }

  // A folder's contents come from the entries' `parent`, whatever the folder's own `children`
  // says: a real module may send no list (empty), a wrong one, or none at all.
  void folderChildrenFollowParent() {
    ParamModel p;
    QVERIFY(p.setTree(json(R"({"type":"params","complete":true,"device":{"name":"x"},"params":[
      {"number":1,"parent":0,"type":"folder","name":"Empty list","hidden":false,"children":[]},
      {"number":2,"parent":1,"type":"text_selection","name":"A","hidden":false,"value":0,"min":0,"max":1,"options":["a","b"],"unit":""},
      {"number":3,"parent":1,"type":"info","name":"B","hidden":false,"text":"b"},
      {"number":4,"parent":0,"type":"folder","name":"Wrong list","hidden":false,"children":[9,10]},
      {"number":5,"parent":4,"type":"info","name":"C","hidden":false,"text":"c"},
      {"number":6,"parent":4,"type":"info","name":"Hidden","hidden":true,"text":"h"},
      {"number":7,"parent":0,"type":"folder","name":"No list","hidden":false},
      {"number":8,"parent":7,"type":"info","name":"D","hidden":false,"text":"d"},
      {"number":9,"parent":8,"type":"info","name":"Nested","hidden":false,"text":"n"}
    ]})")));
    auto names = [&](int folder) {
      QStringList out;
      for (const auto& v : p.childrenOf(folder)) out << v.toMap().value("name").toString();
      return out;
    };
    QCOMPARE(names(0), (QStringList{"Empty list", "Wrong list", "No list"}));
    QCOMPARE(names(1), (QStringList{"A", "B"}));  // empty children list
    QCOMPARE(names(4), (QStringList{"C"}));       // wrong list, one hidden entry
    QCOMPARE(names(7), (QStringList{"D"}));       // no list at all
    QCOMPARE(names(8), (QStringList{"Nested"}));  // a non-folder parent is still followed
  }

  // ------------------------------------------------------------- IpcClient
  void ipcClientEndToEnd() {
    QTemporaryDir dir;
    const QString path = dir.filePath("c.sock");
    QLocalServer server;
    QVERIFY(server.listen(path));

    IpcClient c(path, 100, 2000);
    QSignalSpy conn(&c, &IpcClient::connectedChanged);
    QSignalSpy tele(&c, &IpcClient::telemetryReceived);
    QSignalSpy menu(&c, &IpcClient::menuInput);
    QSignalSpy acks(&c, &IpcClient::ackReceived);
    c.start();
    QTRY_VERIFY(server.hasPendingConnections() || c.isConnected());
    QVERIFY(server.waitForNewConnection(1000) || true);
    QLocalSocket* s = server.nextPendingConnection();
    QVERIFY(s);
    QTRY_VERIFY(c.isConnected());

    s->write(ipc::encode(json(R"({"type":"hello","version":1,"daemon":"0.1.0"})")));
    s->write(ipc::encode(json(kTelemetry)));
    s->write(ipc::encode(json(R"({"type":"menu_input","button":"up"})")));
    s->flush();
    QTRY_COMPARE(tele.count(), 1);
    QTRY_COMPARE(menu.count(), 1);
    QCOMPARE(menu.first().first().toString(), QString("up"));
    QCOMPARE(c.daemonVersion(), QString("0.1.0"));
    QCOMPARE(c.protocolVersion(), 1);

    // Request -> framed JSON with id -> ack routed back with the request type.
    const int id = c.request("param_write", {{"number", 5}, {"value", 2}});
    ipc::FrameDecoder d;
    QList<QJsonObject> got;
    QTRY_VERIFY((s->bytesAvailable() > 0 && (d.feed(s->readAll(), got), true) && !got.isEmpty()) || !got.isEmpty());
    QCOMPARE(got.first().value("type").toString(), QString("param_write"));
    QCOMPARE(got.first().value("id").toInt(), id);
    QCOMPARE(got.first().value("number").toInt(), 5);
    QCOMPARE(got.first().value("value").toInt(), 2);
    s->write(ipc::encode(QJsonObject{{"type", "ack"}, {"id", id}, {"ok", false}, {"error", "nope"}}));
    s->flush();
    QTRY_COMPARE(acks.count(), 1);
    QCOMPARE(acks.first().at(0).toInt(), id);
    QCOMPARE(acks.first().at(1).toBool(), false);
    QCOMPARE(acks.first().at(2).toString(), QString("nope"));
    QCOMPARE(acks.first().at(3).toString(), QString("param_write"));
    QCOMPARE(c.pendingRequests(), 0);

    // Server drops the client -> client reconnects on its own.
    s->disconnectFromServer();
    QTRY_VERIFY(!c.isConnected());
    QTRY_VERIFY_WITH_TIMEOUT(server.waitForNewConnection(50), 3000);
    QLocalSocket* s2 = server.nextPendingConnection();
    QVERIFY(s2);
    QTRY_VERIFY(c.isConnected());

    // An oversized length prefix makes the client drop the connection (and reconnect).
    QByteArray hdr(4, 0);
    qToBigEndian<quint32>(ipc::kMaxMessageBytes + 10, reinterpret_cast<uchar*>(hdr.data()));
    s2->write(hdr);
    s2->flush();
    QTRY_VERIFY(!c.isConnected());
    QCOMPARE(c.lastError(), QString("oversized frame"));
    QTRY_VERIFY_WITH_TIMEOUT(server.waitForNewConnection(50), 3000);
    QVERIFY(server.nextPendingConnection());
    QTRY_VERIFY(c.isConnected());
  }

  void ipcClientTimeoutsAndOffline() {
    QTemporaryDir dir;
    const QString path = dir.filePath("t.sock");
    IpcClient offline(path, 100, 200);
    QSignalSpy offAcks(&offline, &IpcClient::ackReceived);
    offline.start();
    const int id0 = offline.request("get_state");
    QTRY_COMPARE(offAcks.count(), 1);
    QCOMPARE(offAcks.first().at(0).toInt(), id0);
    QCOMPARE(offAcks.first().at(2).toString(), QString("daemon not connected"));

    QLocalServer server;
    QVERIFY(server.listen(path));
    QTRY_VERIFY_WITH_TIMEOUT(offline.isConnected(), 2000);  // auto-reconnect picked the server up
    QVERIFY(server.nextPendingConnection());
    const int id1 = offline.request("param_refresh");
    QTRY_COMPARE_WITH_TIMEOUT(offAcks.count(), 2, 2000);
    QCOMPARE(offAcks.last().at(0).toInt(), id1);
    QCOMPARE(offAcks.last().at(2).toString(), QString("timeout"));
  }

  // -------------------------------------------------------------- zerotier
  void zerotierParsers() {
    const QByteArray nets = R"([{"id":"8056c2e21c000001","name":"kvn","status":"OK",
        "assignedAddresses":["10.147.17.20/24"]},
       {"id":"aaaaaaaaaaaaaaaa","status":"REQUESTING_CONFIGURATION","assignedAddresses":[]}])";
    QCOMPARE(NetStatus::parseNetworks(nets, "").vpn, QString("ok"));
    QCOMPARE(NetStatus::parseNetworks(nets, "8056C2E21C000001").vpn, QString("ok"));
    QCOMPARE(NetStatus::parseNetworks(nets, "aaaaaaaaaaaaaaaa").vpn, QString("down"));
    QCOMPARE(NetStatus::parseNetworks("[]", "").vpn, QString("down"));
    QCOMPARE(NetStatus::parseNetworks("zerotier-cli: missing authtoken", "").vpn, QString("unknown"));

    const QByteArray peers = R"([
      {"address":"778cde7190","latency":461,"role":"PLANET","tunneled":false,
       "paths":[{"active":true,"expired":false,"address":"103.195.103.66/9993","preferred":true}]},
      {"address":"abcdef0123","latency":23,"role":"LEAF","tunneled":false,
       "paths":[{"active":true,"expired":false,"address":"192.168.1.40/9993","preferred":true}]},
      {"address":"1111111111","latency":180,"role":"LEAF","tunneled":false,"paths":[]},
      {"address":"2222222222","latency":200,"role":"LEAF","tunneled":true,
       "paths":[{"active":true,"expired":false}]}])";
    auto r = NetStatus::parsePeers(peers, "abcdef0123");
    QCOMPARE(r.path, QString("direct"));
    QCOMPARE(r.latencyMs, 23);
    QCOMPARE(NetStatus::parsePeers(peers, "1111111111").path, QString("relayed"));
    QCOMPARE(NetStatus::parsePeers(peers, "2222222222").path, QString("relayed"));
    QCOMPARE(NetStatus::parsePeers(peers, "9999999999").path, QString("relayed"));
    QCOMPARE(NetStatus::parsePeers(peers, "").path, QString("unknown"));
  }

  // -------------------------------------------------------------- link (WiFi or Ethernet)
  void linkSelection() {
    using I = NetStatus::Iface;
    const I eth{"enx00e04c361458", false, true, {"192.168.8.70"}};
    const I wlan{"wlan0", true, true, {"10.0.0.5"}};
    const I wlanDown{"wlan0", true, false, {}};
    const I ethNoIp{"eth0", false, true, {}};

    // Ethernet only (the current R36S): a full link, with its address.
    auto r = NetStatus::pickLink({eth, wlanDown}, {}, "");
    QCOMPARE(r.link, QString("ethernet"));
    QCOMPARE(r.ifname, QString("enx00e04c361458"));
    QCOMPARE(r.address, QString("192.168.8.70"));
    QCOMPARE(r.addresses, QString("enx00e04c361458 192.168.8.70"));

    // WiFi only.
    r = NetStatus::pickLink({I{"eth0", false, false, {}}, wlan}, {}, "");
    QCOMPARE(r.link, QString("wifi"));
    QCOMPARE(r.address, QString("10.0.0.5"));

    // Both: the default route decides; without one, wired wins. Both are listed.
    r = NetStatus::pickLink({eth, wlan}, {}, "wlan0");
    QCOMPARE(r.link, QString("wifi"));
    QCOMPARE(r.addresses, QString("enx00e04c361458 192.168.8.70 · wlan0 10.0.0.5"));
    QCOMPARE(NetStatus::pickLink({wlan, eth}, {}, "").link, QString("ethernet"));

    // A cable with no DHCP lease loses to WiFi with an address, but still shows.
    r = NetStatus::pickLink({ethNoIp, wlan}, {}, "");
    QCOMPARE(r.link, QString("wifi"));
    QCOMPARE(r.addresses, QString("eth0 no IPv4 · wlan0 10.0.0.5"));

    // Nothing connected.
    QCOMPARE(NetStatus::pickLink({wlanDown}, {}, "").link, QString("down"));
    QCOMPARE(NetStatus::pickLink({}, {}, "").link, QString("down"));

    // Explicit list: only those names, in that order.
    r = NetStatus::pickLink({eth, wlan}, {"wlan0", "enx00e04c361458"}, "");
    QCOMPARE(r.link, QString("wifi"));
    QCOMPARE(NetStatus::pickLink({eth}, {"wlan0"}, "").link, QString("down"));

    QVERIFY(NetStatus::isVirtualName("zt3jnkd5xd"));
    QVERIFY(NetStatus::isVirtualName("docker0"));
    QVERIFY(NetStatus::isVirtualName("lo"));
    QVERIFY(!NetStatus::isVirtualName("enx00e04c361458"));
    QVERIFY(!NetStatus::isVirtualName("wlan0"));
    QVERIFY(!NetStatus::isVirtualName("eth0"));
  }

  void defaultRoute() {
    const QByteArray route =
        "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\tMTU\tWindow\tIRTT\n"
        "zt3jnkd5xd\t0011930A\t00000000\t0001\t0\t0\t0\t00FFFFFF\t0\t0\t0\n"
        "enx00e04c361458\t00000000\t0108A8C0\t0003\t0\t0\t100\t00000000\t0\t0\t0\n"
        "enx00e04c361458\t0008A8C0\t00000000\t0001\t0\t0\t100\t00FFFFFF\t0\t0\t0\n";
    QCOMPARE(NetStatus::parseDefaultRoute(route), QString("enx00e04c361458"));
    QCOMPARE(NetStatus::parseDefaultRoute("Iface\tDestination\n"), QString());
  }

  // -------------------------------------------------------------- WiFi client / access point
  void nmcliParsers() {
    QCOMPARE(WifiMode::splitTerse("a\\:b:yes:wlan0"), QStringList({"a:b", "yes", "wlan0"}));
    QCOMPARE(WifiMode::splitTerse("back\\\\slash::"), QStringList({"back\\slash", "", ""}));
    const auto c = WifiMode::parseConnections(
        "Wired connection 1:yes:enx00e04c361458\nrover-wifi:no:\nrc-ap:yes:wlx1cbfce000001\n\nbad\n");
    QCOMPARE(c.size(), 3);
    QCOMPARE(c[0].name, QString("Wired connection 1"));
    QVERIFY(c[0].active);
    QVERIFY(!c[1].active);
    QCOMPARE(c[1].device, QString());
    QCOMPARE(c[2].device, QString("wlx1cbfce000001"));
    QCOMPARE(WifiMode::parseConnections("x:no:--").value(0).device, QString());
    QCOMPARE(WifiMode::errorLine("\nError: Connection activation failed: No suitable device found.\nmore\n"),
             QString("Connection activation failed: No suitable device found."));
  }

  void apRobotHost() {
    AppConfig cfg;
    cfg.loadFromJson(json(R"({"robot": {"host": "10.147.17.10", "signaller_port": 8443},
                              "wifi": {"ap_robot_host": "10.42.0.10"}})"));
    QSignalSpy spy(&cfg, &AppConfig::robotHostChanged);
    QCOMPARE(cfg.robotHost(), QString("10.147.17.10"));
    cfg.setApActive(true);
    QCOMPARE(cfg.robotHost(), QString("10.42.0.10"));
    QCOMPARE(cfg.signallerUri(), QString("ws://10.42.0.10:8443"));
    cfg.setApActive(true);
    QCOMPARE(spy.size(), 1);
    cfg.setApActive(false);
    QCOMPARE(cfg.robotHost(), QString("10.147.17.10"));
    QCOMPARE(spy.size(), 2);
  }

  void alarmToneGstreamer() {
#if RC_UI_HAS_GST_SOUND
    if (!qEnvironmentVariableIsSet("RC_TEST_GST_SOUND")) QSKIP("set RC_TEST_GST_SOUND=1 (needs wavparse and alsasink)");
    {
      // Loops: still playing after more than one pass of the 1 s tone.
      AlarmTone tone(QStringLiteral("fakesink sync=true"));
      tone.setActive(true);
      QTRY_VERIFY(tone.playing());
      QTest::qWait(2500);
      QVERIFY(tone.playing());
      QCOMPARE(tone.error(), QString());
      tone.setActive(false);
      QVERIFY(!tone.playing());
    }
    {
      // A sound card that cannot be opened is reported, not silent.
      AlarmTone tone(QStringLiteral("alsasink device=hw:99"));
      tone.setActive(true);
      QTRY_VERIFY(!tone.error().isEmpty());
      QVERIFY(!tone.playing());
      qInfo() << "reported:" << tone.error();
    }
#else
    QSKIP("built without the GStreamer alarm tone");
#endif
  }

  void mapView() {
    QCoreApplication::setOrganizationName(QStringLiteral("pizzarobotics-tests"));
    QSettings().remove(QStringLiteral("ui/view"));
    AppConfig cfg;
    // (No raw strings with "//" here: moc reads them as comments and drops the class.)
    cfg.loadFromJson(QJsonObject{
        {"robot", QJsonObject{{"host", "10.1.2.3"}, {"bridge_port", 8765}, {"signaller_port", 8443}}},
        {"video", QJsonObject{{"source", "webrtc"}}},
        {"lichtblick", QJsonObject{{"url", "file:" "///lb/index.html?ds.url=ws%3A%2F%2F{host}%3A{port}"}}}});
    QCOMPARE(cfg.view(), QString("video"));
    QCOMPARE(cfg.lichtblickUrl(), QString("file:///lb/index.html?ds.url=ws%3A%2F%2F10.1.2.3%3A8765"));
    QCOMPARE(cfg.probePort(), 8443);
    if (!cfg.mapAvailable()) {
      cfg.setView("map");
      QCOMPARE(cfg.view(), QString("video"));  // built without WebEngine: no map
      QSettings().remove(QStringLiteral("ui/view"));
      return;
    }
    QSignalSpy views(&cfg, &AppConfig::viewChanged);
    QSignalSpy urls(&cfg, &AppConfig::lichtblickUrlChanged);
    cfg.setView("map");
    QCOMPARE(cfg.view(), QString("map"));
    QCOMPARE(cfg.lichtblickUrl(), QString("file:///lb/map.html?ds.url=ws%3A%2F%2F10.1.2.3%3A8765"));
    QCOMPARE(cfg.probePort(), 8765);  // the map is Lichtblick: probe the bridge, not the signaller
    cfg.setView("map");
    cfg.setView("bogus");
    QCOMPARE(views.size(), 1);
    QCOMPARE(urls.size(), 1);
    cfg.setApActive(true);  // the robot moves: so does the page
    QCOMPARE(urls.size(), 2);

    // Persisted, and lichtblick.map_url wins over the derived page.
    AppConfig next;
    next.loadFromJson(QJsonObject{{"lichtblick", QJsonObject{{"map_url", "file:" "///m.html?h={host}"}}}});
    next.restorePersistedView();
    QCOMPARE(next.view(), QString("map"));
    QCOMPARE(next.lichtblickUrl(), QString("file:///m.html?h=10.147.17.10"));

    // Lichtblick off: no map, whatever was chosen.
    AppConfig off;
    off.loadFromJson(json(R"({"lichtblick": {"enabled": false}, "ui": {"view": "map"}})"));
    QVERIFY(!off.mapAvailable());
    QCOMPARE(off.view(), QString("video"));
    QSettings().remove(QStringLiteral("ui/view"));
  }

  void wifiModeAgainstFakeNmcli() {
    QCoreApplication::setOrganizationName(QStringLiteral("pizzarobotics-tests"));
    QSettings().remove(QStringLiteral("wifi/mode"));
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    // A fake nmcli with the AP profile's state ("yes"/"no") in a file; "fail" makes `up` fail.
    const QString script = dir.filePath("nmcli");
    {
      QFile f(script);
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write(R"(#!/bin/sh
d=$(dirname "$0")
a=$(cat "$d/state")
case "$*" in
  "-t -f NAME,ACTIVE,DEVICE connection show")
    dev=; [ "$a" = yes ] && dev=wlx1cbfce000001
    printf 'Wired connection 1:yes:enx00e04c361458\nrover-wifi:no:\nrc-ap:%s:%s\n' "$a" "$dev" ;;
  "-g 802-11-wireless.ssid connection show id rc-ap") echo 'kvn\:rc' ;;
  "--wait 30 connection up id rc-ap")
    if [ -e "$d/fail" ]; then echo "Error: Connection activation failed: No suitable device found." >&2; exit 4; fi
    echo yes > "$d/state" ;;
  "--wait 15 connection down id rc-ap") echo no > "$d/state" ;;
  *) echo "Error: unexpected arguments: $*" >&2; exit 2 ;;
esac
)");
      f.close();
      QVERIFY(f.setPermissions(f.permissions() | QFileDevice::ExeOwner));
    }
    auto writeFile = [&](const char* name, const QByteArray& content) {
      QFile f(dir.filePath(name));
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write(content);
    };
    writeFile("state", "no\n");

    AppConfig cfg;
    cfg.loadFromJson(QJsonObject{{"net", QJsonObject{{"poll_ms", 100}}},
                                 {"wifi", QJsonObject{{"nmcli", script}, {"retry_ms", 300}}}});
    {
      WifiMode w(&cfg);
      w.start();
      QTRY_VERIFY(w.available());
      QCOMPARE(w.mode(), QString("client"));
      QCOMPARE(w.wanted(), QString("client"));
      QTRY_COMPARE(w.apSsid(), QString("kvn:rc"));

      // Client -> AP.
      QSignalSpy done(&w, &WifiMode::finished);
      w.setMode("ap");
      QVERIFY(w.busy());
      QTRY_COMPARE(done.size(), 1);
      QVERIFY(done[0][0].toBool());
      QTRY_COMPARE(w.mode(), QString("ap"));
      QCOMPARE(w.apDevice(), QString("wlx1cbfce000001"));
      QCOMPARE(QSettings().value("wifi/mode").toString(), QString("ap"));

      // AP -> client.
      w.setMode("client");
      QTRY_COMPARE(done.size(), 2);
      QVERIFY(done[1][0].toBool());
      QTRY_COMPARE(w.mode(), QString("client"));

      // A failed start reports nmcli's reason.
      writeFile("fail", "");
      w.setMode("ap");
      QTRY_COMPARE(done.size(), 3);
      QVERIFY(!done[2][0].toBool());
      QCOMPARE(w.error(), QString("Connection activation failed: No suitable device found."));
      QCOMPARE(w.mode(), QString("client"));
      QFile::remove(dir.filePath("fail"));
      // ... and the persisted choice is retried on its own (retry_ms), without a toast.
      QTRY_COMPARE(w.mode(), QString("ap"));
      QCOMPARE(done.size(), 3);
      QCOMPARE(w.error(), QString());
    }

    // The choice survives a restart: a new instance brings the AP back up by itself.
    writeFile("state", "no\n");
    {
      WifiMode w(&cfg);
      QCOMPARE(w.wanted(), QString("ap"));
      w.start();
      QTRY_COMPARE(w.mode(), QString("ap"));
    }
    QSettings().remove(QStringLiteral("wifi/mode"));

    // No nmcli: not available, with the reason.
    AppConfig none;
    none.loadFromJson(QJsonObject{{"wifi", QJsonObject{{"nmcli", dir.filePath("missing")}}}});
    WifiMode w(&none);
    w.start();
    QTRY_VERIFY(w.unavailableReason().contains("not found"));
    QVERIFY(!w.available());
    QSignalSpy done(&w, &WifiMode::finished);
    w.setMode("ap");
    QCOMPARE(done.size(), 1);
    QVERIFY(!done[0][0].toBool());
    QSettings().remove(QStringLiteral("wifi/mode"));
  }
};

QTEST_GUILESS_MAIN(TstBackend)
#include "tst_backend.moc"
