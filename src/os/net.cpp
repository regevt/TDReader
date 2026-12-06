#include "net.h"

#include <Preferences.h>
#include <WiFi.h>

#include <algorithm>

#include "power.h"

namespace os::net {

namespace {

String savedSsid, savedPass;
bool wanted = false;      // the Wi-Fi switch
bool suspended = false;   // asleep
int demand = 0;           // acquire() minus release()
bool radioOn = false;
uint32_t lastAttemptMs = 0;
bool scanRunning = false;
uint32_t connectToMs = 0;  // when connectTo() last ran (0 = not waiting)

void connect() {
    if (savedSsid.isEmpty()) return;
    WiFi.begin(savedSsid.c_str(), savedPass.c_str());
    lastAttemptMs = millis();
    Serial.printf("wifi: connecting to \"%s\"\n", savedSsid.c_str());
}

void radioUp() {
    radioOn = true;
    power::holdFast(true);  // the CPU clock must not change while Wi-Fi runs
    WiFi.mode(WIFI_STA);
    connect();
}

void radioDown() {
    radioOn = false;
    scanRunning = false;
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    power::holdFast(false);
    Serial.println("wifi: radio off");
}

}  // namespace

void begin() {
    Preferences p;
    p.begin("net", true);
    savedSsid = p.getString("ssid", "");
    savedPass = p.getString("pass", "");
    p.end();
}

void loop() {
    // Only while something needs it: Settings open, or SD card over Wi-Fi.
    const bool active = wanted && !suspended && demand > 0;
    if (active != radioOn) {
        if (active) radioUp();
        else radioDown();
    }
    if (!radioOn) return;
    if (scanRunning) {
        if (WiFi.scanComplete() == WIFI_SCAN_RUNNING) return;  // don't reconnect mid-scan
        scanRunning = false;
        lastAttemptMs = millis() - 25000;  // reconnect soon after
    }
    if (WiFi.status() == WL_CONNECTED) return;
    if (millis() - lastAttemptMs > 30000) connect();
}

void acquire() { demand++; }
void release() {
    if (demand > 0) demand--;
}
void suspend(bool on) {
    suspended = on;
    loop();  // apply now (the radio goes off before sleeping)
}

void setCredentials(const String &ssid, const String &password) {
    savedSsid = ssid;
    savedPass = password;
    Preferences p;
    p.begin("net", false);
    p.putString("ssid", ssid);
    p.putString("pass", password);
    p.end();
    if (radioOn) {
        WiFi.disconnect();
        connect();
    }
}

void enable(bool on) {
    wanted = on;
    loop();
}

void startScan() {
    if (!radioOn || scanRunning) return;
    if (WiFi.status() != WL_CONNECTED) WiFi.disconnect();  // a pending attempt would block the scan
    WiFi.scanDelete();
    scanRunning = WiFi.scanNetworks(true) == WIFI_SCAN_RUNNING;
}

bool scanning() { return scanRunning && WiFi.scanComplete() == WIFI_SCAN_RUNNING; }

std::vector<Network> networks() {
    std::vector<Network> out;
    const int n = WiFi.scanComplete();
    for (int i = 0; i < n; i++) {
        const String name = WiFi.SSID(i);
        if (name.isEmpty()) continue;  // hidden
        bool seen = false;
        for (Network &e : out) {
            if (e.ssid == name) {
                if (WiFi.RSSI(i) > e.rssi) e.rssi = WiFi.RSSI(i);
                seen = true;
            }
        }
        if (!seen) out.push_back({name, WiFi.RSSI(i), WiFi.encryptionType(i) == WIFI_AUTH_OPEN});
    }
    std::sort(out.begin(), out.end(), [](const Network &a, const Network &b) { return a.rssi > b.rssi; });
    return out;
}

void connectTo(const String &ssid, const String &password) {
    scanRunning = false;
    connectToMs = millis();
    setCredentials(ssid, password);
}

Link link() {
    if (!wanted) return Link::Off;
    if (!radioOn) return Link::Idle;
    if (WiFi.status() == WL_CONNECTED) {
        connectToMs = 0;
        return Link::Connected;
    }
    if (savedSsid.isEmpty()) return Link::NoNetwork;
    if (connectToMs && millis() - connectToMs > 20000) return Link::Failed;
    return Link::Connecting;
}

bool connected() { return radioOn && WiFi.status() == WL_CONNECTED; }

String ssid() { return savedSsid; }

}  // namespace os::net
