#include "configuration.h"

#if HAS_TFT && defined(ARCH_ESP32) && !MESHTASTIC_EXCLUDE_BLUETOOTH && defined(CONFIG_BT_NIMBLE_ROLE_CENTRAL) &&               \
    defined(CONFIG_BT_NIMBLE_ROLE_OBSERVER)

#include "comms/BtShare.h"
#include "concurrency/OSThread.h"
#include "main.h"
#include "mesh/Throttle.h"
#include <BLEAdvertising.h>
#include <BLEClient.h>
#include <BLEDevice.h>
#include <BLEScan.h>
#include <BLESecurity.h>
#include <BLEServer.h>
#include <atomic>
#include <deque>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <map>
#include <mutex>

#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"
#include "host/ble_hs_mbuf.h"
#include "services/gap/ble_svc_gap.h"

/*
  The Bluetooth files app's radio (see comms/BtShare.h in device-ui): while the app is open, Meshtastic's
  NimBLE stack is shut down (its memory kept) and this one runs instead, with the file service as a GATT
  server and a client for other T-Decks. Bringing the stacks up and down happens on the main task (an
  OSThread), connecting out on a task of its own (it blocks); the rest is called from the UI task. The
  NimBLE host task's callbacks only fill queues.
*/

namespace
{
constexpr size_t kQueueMax = 48; // packets waiting for the UI task, each way
constexpr uint32_t kScanRoundSecs = 5;
constexpr uint32_t kPeerForgetMs = 15000;

struct Queue {
    std::mutex lock;
    std::deque<std::vector<uint8_t>> q;

    void push(const uint8_t *data, size_t len)
    {
        std::lock_guard<std::mutex> g(lock);
        if (q.size() < kQueueMax) // full: dropped, the protocol asks again
            q.emplace_back(data, data + len);
    }
    bool pop(std::vector<uint8_t> &out)
    {
        std::lock_guard<std::mutex> g(lock);
        if (q.empty())
            return false;
        out = std::move(q.front());
        q.pop_front();
        return true;
    }
    void clear(void)
    {
        std::lock_guard<std::mutex> g(lock);
        q.clear();
    }
};

struct Seen {
    std::string name;
    uint8_t type;
    int rssi;
    uint32_t at;
};

class EspLink;
EspLink *self = nullptr;

class EspLink : public bts::Link, public concurrency::OSThread
{
  public:
    EspLink() : OSThread("BtShareLink") { self = this; }

    // ------------------------------------------------------------------ UI task

    void begin(const char *name) override
    {
        if (st != eOff && st != eFailed)
            return;
        myName = name;
        st = eStarting;
        want = eWantUp;
        setIntervalFromNow(0);
    }

    void end(void) override
    {
        if (st == eOff)
            return;
        cancelConnect = true;
        st = eStopping;
        want = eWantDown;
        setIntervalFromNow(0);
    }

    State state(void) override { return st; }

    bool serverConnected(void) override { return st == eReady && serverConn.load() != BLE_HS_CONN_HANDLE_NONE; }
    bool serverRecv(std::vector<uint8_t> &pkt) override { return fromClient.pop(pkt); }

    bool serverSend(const uint8_t *data, size_t len) override
    {
        uint16_t conn = serverConn.load();
        if (st != eReady || conn == BLE_HS_CONN_HANDLE_NONE || !tx)
            return false;
        os_mbuf *om = ble_hs_mbuf_from_flat(data, len);
        if (!om)
            return false; // no buffers now
        return ble_gatts_notify_custom(conn, tx->getHandle(), om) == 0; // consumes om either way
    }

    size_t serverMaxPacket(void) override
    {
        uint16_t conn = serverConn.load();
        uint16_t mtu = conn == BLE_HS_CONN_HANDLE_NONE ? 23 : ble_att_mtu(conn);
        return mtu > 3 ? mtu - 3 : 20;
    }

    void serverKick(void) override
    {
        uint16_t conn = serverConn.load();
        if (st == eReady && conn != BLE_HS_CONN_HANDLE_NONE)
            ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
    }

    void scan(bool on) override
    {
        scanWanted = on;
        if (!on && st == eReady && scanner && scanner->isScanning())
            scanner->stop();
        if (on) {
            std::lock_guard<std::mutex> g(seenLock);
            seen.clear();
        }
    }

    std::vector<bts::Peer> peers(void) override
    {
        // the scan in rounds, its results cleared each time (the library keeps every device it saw)
        if (st == eReady && scanWanted && scanner && !scanner->isScanning() && cs == eIdle) {
            scanner->clearResults();
            scanner->start(kScanRoundSecs, nullptr, false);
        }
        std::vector<bts::Peer> out;
        std::lock_guard<std::mutex> g(seenLock);
        for (auto it = seen.begin(); it != seen.end();) {
            if (Throttle::isWithinTimespanMs(it->second.at, kPeerForgetMs)) {
                out.push_back({it->first, it->second.name.empty() ? it->first.substr(0, 17) : it->second.name, it->second.rssi});
                ++it;
            } else {
                it = seen.erase(it);
            }
        }
        return out;
    }

    void connect(const std::string &id) override
    {
        if (st != eReady || cs == eConnecting || connectTask)
            return;
        uint8_t type = BLE_ADDR_PUBLIC;
        {
            std::lock_guard<std::mutex> g(seenLock);
            auto it = seen.find(id);
            if (it != seen.end())
                type = it->second.type;
        }
        if (scanner && scanner->isScanning())
            scanner->stop();
        BLEDevice::getAdvertising()->stop(); // one connection at a time: nobody connects to us meanwhile
        target = id;
        targetType = type;
        cancelConnect = false;
        fromServer.clear();
        cs = eConnecting;
        if (xTaskCreatePinnedToCore(connectTaskMain, "btsConnect", 6144, this, 2, &connectTask, 0) != pdPASS) {
            connectTask = nullptr;
            cs = eLost;
        }
    }

    void disconnect(void) override
    {
        cancelConnect = true;
        if (cs == eConnected && client && client->isConnected())
            client->disconnect();
        if (cs != eConnecting) {
            cs = eIdle;
            restartAdvertising();
        }
    }

    ClientState clientState(void) override
    {
        if (cs == eConnected && (!client || !client->isConnected())) {
            cs = eLost;
            restartAdvertising();
        }
        return cs;
    }

    bool clientRecv(std::vector<uint8_t> &pkt) override { return fromServer.pop(pkt); }

    bool clientSend(const uint8_t *data, size_t len) override
    {
        if (cs != eConnected || !rx || !client || !client->isConnected())
            return false;
        return rx->writeValue(const_cast<uint8_t *>(data), len, false);
    }

    size_t clientMaxPacket(void) override
    {
        uint16_t mtu = cs == eConnected && client ? ble_att_mtu(client->getConnId()) : 23;
        return mtu > 3 ? mtu - 3 : 20;
    }

    // ------------------------------------------------------------------ NimBLE host task

    void onWrite(const uint8_t *data, size_t len) { fromClient.push(data, len); }
    void onNotify(const uint8_t *data, size_t len) { fromServer.push(data, len); }

    void onConnect(uint16_t conn)
    {
        fromClient.clear();
        serverConn = conn;
    }

    void onDisconnect(void) { serverConn = BLE_HS_CONN_HANDLE_NONE; }

    void onAdvertised(BLEAdvertisedDevice &dev)
    {
        static const BLEUUID service(BTS_SERVICE_UUID);
        std::string id = dev.getAddress().toString().c_str();
        std::lock_guard<std::mutex> g(seenLock);
        auto it = seen.find(id);
        // the service is in the advertisement, the name in the scan response: both end up here
        if (it == seen.end() && !(dev.haveServiceUUID() && dev.isAdvertisingService(service)))
            return;
        Seen &s = seen[id];
        if (dev.haveName() && dev.getName().length())
            s.name = dev.getName().c_str();
        s.type = dev.getAddressType();
        s.rssi = dev.getRSSI();
        s.at = millis();
    }

  protected:
    // ------------------------------------------------------------------ main task

    int32_t runOnce() override
    {
        if (want == eWantUp) {
            want = eWantNone;
            if (!esp32BluetoothLend()) {
                LOG_WARN("Bluetooth files: Bluetooth can't be lent (memory released?)");
                st = eFailed;
            } else {
                up();
                st = eReady;
            }
        } else if (want == eWantDown) {
            want = eWantNone;
            down();
            esp32BluetoothReturn();
            st = eOff;
        }
        return INT32_MAX;
    }

  private:
    enum Want { eWantNone, eWantUp, eWantDown };

    void up(void);
    void down(void);
    void restartAdvertising(void)
    {
        if (st == eReady && serverConn.load() == BLE_HS_CONN_HANDLE_NONE)
            BLEDevice::startAdvertising();
    }
    static void connectTaskMain(void *arg);

    std::atomic<State> st{eOff};
    std::atomic<ClientState> cs{eIdle};
    std::atomic<Want> want{eWantNone};
    std::atomic<uint16_t> serverConn{BLE_HS_CONN_HANDLE_NONE};
    std::atomic<bool> scanWanted{false}, cancelConnect{false};
    std::string myName, target;
    uint8_t targetType = 0;
    BLEServer *server = nullptr;
    BLECharacteristic *tx = nullptr;
    BLEScan *scanner = nullptr;
    BLEClient *client = nullptr;
    BLERemoteCharacteristic *rx = nullptr;
    TaskHandle_t connectTask = nullptr;
    Queue fromClient, fromServer;
    std::mutex seenLock;
    std::map<std::string, Seen> seen;
};

class ServerCallbacks : public BLEServerCallbacks
{
    void onConnect(BLEServer *s, ble_gap_conn_desc *desc) override
    {
        LOG_INFO("Bluetooth files: connection from %s", BLEAddress(desc->peer_id_addr).toString().c_str());
        s->updateConnParams(desc->conn_handle, 6, 12, 0, 300);
        if (self)
            self->onConnect(desc->conn_handle);
    }
    void onDisconnect(BLEServer *, ble_gap_conn_desc *) override
    {
        LOG_INFO("Bluetooth files: disconnected");
        if (self)
            self->onDisconnect();
    }
};

class RxCallbacks : public BLECharacteristicCallbacks
{
    void onWrite(BLECharacteristic *c) override
    {
        if (self)
            self->onWrite(c->getData(), c->getLength());
    }
};

class ScanCallbacks : public BLEAdvertisedDeviceCallbacks
{
    void onResult(BLEAdvertisedDevice dev) override
    {
        if (self)
            self->onAdvertised(dev);
    }
};

class ClientCallbacks : public BLEClientCallbacks
{
    void onConnect(BLEClient *) override {}
    void onDisconnect(BLEClient *) override { LOG_INFO("Bluetooth files: client disconnected"); }
};

void EspLink::up(void)
{
    LOG_INFO("Bluetooth files: NimBLE up as %s", myName.c_str());
    fromClient.clear();
    fromServer.clear();
    serverConn = BLE_HS_CONN_HANDLE_NONE;
    cs = eIdle;
    BLEDevice::init(myName.c_str());
    BLEDevice::setPower(ESP_PWR_LVL_P9);
    BLEDevice::setMTU(BLE_ATT_MTU_MAX > 517 ? 517 : BLE_ATT_MTU_MAX);
    // no pairing: the code on the screen is the login
    BLESecurity security;
    security.setCapability(ESP_IO_CAP_NONE);
    security.setAuthenticationMode(false, false, false);

    static ServerCallbacks serverCallbacks;
    static RxCallbacks rxCallbacks;
    server = BLEDevice::createServer();
    server->setCallbacks(&serverCallbacks);
    server->advertiseOnDisconnect(true);
    ble_svc_gap_device_name_set(myName.c_str());
    BLEService *service = server->createService(BTS_SERVICE_UUID);
    BLECharacteristic *rxc =
        service->createCharacteristic(BTS_RX_UUID, BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
    rxc->setCallbacks(&rxCallbacks);
    tx = service->createCharacteristic(BTS_TX_UUID, BLECharacteristic::PROPERTY_NOTIFY);
    service->start();

    BLEAdvertising *adv = BLEDevice::getAdvertising();
    adv->reset();
    adv->addServiceUUID(BTS_SERVICE_UUID);
    BLEAdvertisementData scanData;
    scanData.setName(myName.c_str());
    adv->setScanResponseData(scanData);
    adv->setMinPreferred(0x06);
    adv->setMaxPreferred(0x12);
    if (!adv->start(0))
        LOG_ERROR("Bluetooth files: advertising can't start");

    static ScanCallbacks scanCallbacks;
    scanner = BLEDevice::getScan();
    scanner->setAdvertisedDeviceCallbacks(&scanCallbacks, true);
    scanner->setActiveScan(true);
    scanner->setInterval(100);
    scanner->setWindow(60);

    static ClientCallbacks clientCallbacks;
    client = BLEDevice::createClient();
    if (client)
        client->setClientCallbacks(&clientCallbacks);
}

void EspLink::down(void)
{
    LOG_INFO("Bluetooth files: NimBLE down");
    scanWanted = false;
    cancelConnect = true;
    // the connecting task is let finish (its waits are bounded)
    for (uint32_t start = millis(); connectTask && Throttle::isWithinTimespanMs(start, 12000);)
        delay(20);
    if (scanner && scanner->isScanning())
        scanner->stop();
    if (client && client->isConnected())
        client->disconnect();
    // deinit deletes the server: with a live connection that crashes (see NimbleBluetooth::deinit)
    uint16_t conn = serverConn.load();
    if (conn != BLE_HS_CONN_HANDLE_NONE)
        ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
    for (uint32_t start = millis();
         (serverConn.load() != BLE_HS_CONN_HANDLE_NONE || (client && client->isConnected())) && Throttle::isWithinTimespanMs(start, 2000);)
        delay(10);
    delay(50);
    tx = nullptr;
    rx = nullptr;
    BLEDevice::deinit(false); // keeps the memory, so that Meshtastic's stack can come back
    server = nullptr;
    scanner = nullptr;
    client = nullptr;
    serverConn = BLE_HS_CONN_HANDLE_NONE;
    cs = eIdle;
    fromClient.clear();
    fromServer.clear();
}

// connects to target, finds the service and subscribes to TX; the result in cs
void EspLink::connectTaskMain(void *arg)
{
    EspLink *l = (EspLink *)arg;
    bool ok = false;
    BLEClient *c = l->client;
    if (c && !l->cancelConnect) {
        LOG_INFO("Bluetooth files: connecting to %s", l->target.c_str());
        BLEAddress addr(String(l->target.c_str()), l->targetType);
        if (c->connect(addr, l->targetType, 8000)) {
            BLERemoteService *svc = l->cancelConnect ? nullptr : c->getService(BTS_SERVICE_UUID);
            BLERemoteCharacteristic *rxc = svc ? svc->getCharacteristic(BTS_RX_UUID) : nullptr;
            BLERemoteCharacteristic *txc = svc ? svc->getCharacteristic(BTS_TX_UUID) : nullptr;
            if (rxc && txc && !l->cancelConnect &&
                txc->subscribe(true, [](BLERemoteCharacteristic *, uint8_t *data, size_t len, bool) {
                    if (self)
                        self->onNotify(data, len);
                })) {
                l->rx = rxc;
                ok = true;
            }
            if (!ok)
                c->disconnect();
        }
        LOG_INFO("Bluetooth files: %s", ok ? "connected" : "can't connect");
    }
    if (ok && l->cancelConnect) {
        c->disconnect();
        ok = false;
    }
    l->cs = ok ? eConnected : eLost;
    if (!ok)
        l->restartAdvertising();
    l->connectTask = nullptr;
    vTaskDelete(nullptr);
}

} // namespace

bts::Link *bts::firmwareLink(void)
{
    static EspLink *link = new EspLink();
    return link;
}

#endif
