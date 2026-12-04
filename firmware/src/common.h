#pragma once
#include <BleKeyboard.h>
#include <M5Cardputer.h>
#include "keycompat.h"
#include <Arduino.h>
#include <ArduinoJson.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <IRremoteESP8266.h>
#include <IRsend.h>
#include <SPI.h>
#include <SD.h>
#include <Wire.h>
#include <BLEDevice.h>
#include <BLEScan.h>
#include <BLEClient.h>
#include <BLERemoteService.h>
#include <BLERemoteCharacteristic.h>
#include <BLEAdvertisedDevice.h>
#include <BLEAdvertising.h>
#include <esp_wifi.h>
#include <esp_wifi_types.h>
#include <esp_sleep.h>
#include <ping/ping_sock.h>
#include <nvs.h>
#include <nvs_flash.h>
#include <RF24.h>
#include <MFRC522.h>

extern IRsend irsend;
extern BleKeyboard bleKeyboard;
extern WebServer server;
extern Preferences prefs;
extern String savedSSID, savedPass, serverIP, rpcToken;
extern int serverPort;
extern bool sdMounted, wifiConnected, bleActive;
extern int (*bNextJob)(const String&, const String&);

bool keyExit();
void restoreWifi();
void setOut(String t);
void drawUI();
void scanNetworks();
bool connectToWiFi(String ssid, String pass);
void syncRemoteMenu();
void enableBleHid();
void captureAndSendVoice(int sec);
void sendCommandToAssistant(String command);
bool downloadAndPlayMp3(String audioUrl);
String rpcCall(const String& method, const String& params);
void jobFinish(const String& res);
bool jobBusy();
int bridgeEnqueue(const String& method, const String& params);
void bridgeTick();
void setupEndpoints();
void handleSerial();
bool recordMicToSD(const char* path, int seconds);
bool playMp3FromSD(const char* path);

void hwSetup();
bool hwCall(const String& method, const String& params, String& out);
bool hwIsJob(const String& m);
bool hwJobStart(const String& m, const String& p);
bool hwJobTick();
String hwJobResult();

static inline String okr(const String& extra = "") { return "{\"ok\":true" + extra + "}"; }
static inline String errr(int c, const char* m) { return "{\"ok\":false,\"code\":" + String(c) + ",\"error\":\"" + String(m) + "\"}"; }
