// Wi-Fi connection (for Settings and SD card over Wi-Fi). No clock.
//
// Credentials live in the device's settings memory (NVS),
// never in the source: set them with the `wifi` console command or Settings.
#pragma once

#include <Arduino.h>

#include <vector>

namespace os::net {

void begin();  // loads saved settings
void loop();   // call from the main loop: radio on while needed, reconnects

void setCredentials(const String &ssid, const String &password);

void enable(bool on);  // the Wi-Fi switch (os::features) calls this

// Wi-Fi on demand: with the switch on, the radio runs only while something
// holds it (Settings open, SD card over Wi-Fi). Pair every acquire() with a release().
void acquire();
void release();
void suspend(bool on);  // sleep: radio off whatever holds it

bool connected();
String ssid();

// Choosing a network (Settings > Wi-Fi). Needs the Wi-Fi switch on.
struct Network {
    String ssid;
    int rssi;   // dBm
    bool open;  // no password
};
void startScan();                // also pauses reconnecting while it runs
bool scanning();
std::vector<Network> networks();  // from the last scan, strongest first, one per name
// Saves the network (settings memory only) and connects to it.
void connectTo(const String &ssid, const String &password);
enum class Link : uint8_t { Off, Idle, NoNetwork, Connecting, Connected, Failed };  // Idle: switch on, nothing needs it
Link link();  // Failed: no connection 20 s after connectTo (wrong password?)

}  // namespace os::net
