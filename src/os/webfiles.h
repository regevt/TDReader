// SD card over Wi-Fi: the SD card in a web browser (browse, upload, download,
// rename, delete, new folder).
//
// Switched on from Settings, only while Wi-Fi is connected (it then holds
// Wi-Fi on: see net::acquire). Each time it
// starts it picks a new random password (user "tdeck"), shown in Settings,
// so other people on the network can't open the card. The device stays
// awake while it runs; it stops when switched off, when Wi-Fi drops, or
// after 15 minutes without a request.
//
// The server runs in the main loop, so card access never overlaps with the
// apps' (the card shares the SPI bus with the display and LoRa).
#pragma once

#include <Arduino.h>

namespace os::webfiles {

bool start();   // false if Wi-Fi is not connected
void stop();
bool active();
void loop();    // call from the main loop

String address();   // "http://tdeck.local"
String ip();        // "http://192.168.1.23"
String password();

}  // namespace os::webfiles
