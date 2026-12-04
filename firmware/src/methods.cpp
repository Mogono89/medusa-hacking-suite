#include "common.h"
#include "rf.h"

struct BruceCfg { uint8_t bright = 128; uint8_t rot = 1; uint8_t vol = 180; uint16_t dim = 30; uint8_t theme = 0; } cfg;
static Preferences bprefs;

static void applyCfg() {
    M5Cardputer.Display.setRotation(cfg.rot);
    M5Cardputer.Display.setBrightness(cfg.bright);
    M5Cardputer.Speaker.setVolume(cfg.vol);
}

void hwSetup() {
    bprefs.begin("bruce", false);
    cfg.bright = bprefs.getUChar("bright", 128);
    cfg.rot = bprefs.getUChar("rot", 1);
    cfg.vol = bprefs.getUChar("vol", 180);
    cfg.dim = bprefs.getUShort("dim", 30);
    cfg.theme = bprefs.getUChar("theme", 0);
    applyCfg();
}

static void saveCfg() {
    bprefs.putUChar("bright", cfg.bright);
    bprefs.putUChar("rot", cfg.rot);
    bprefs.putUChar("vol", cfg.vol);
    bprefs.putUShort("dim", cfg.dim);
    bprefs.putUChar("theme", cfg.theme);
}

static volatile int pingOk = 0;
static void onPingOk(esp_ping_handle_t, void*) { pingOk++; }
static void onPingTo(esp_ping_handle_t, void*) {}

static bool bleCall(const String& m, const String& params, String& out) {
    JsonDocument p;
    if (params.length()) deserializeJson(p, params);

    if (m == "ble_gatt") {
        BLEAddress a(String(p["addr"] | "").c_str());
        BLEClient* cl = BLEDevice::createClient();
        if (!cl) { out = errr(500, "cliente"); return true; }
        if (!cl->connect(a)) { out = errr(504, "connect"); return true; }
        String res;
        for (auto& kv : *cl->getServices()) {
            BLERemoteService* sv = kv.second;
            res += "S:" + String(sv->getUUID().toString().c_str()) + ";";
            for (auto& c : *sv->getCharacteristics()) {
                BLERemoteCharacteristic* ch = c.second;
                res += "C:" + String(ch->getUUID().toString().c_str()) + "|" + String(ch->canRead()) + "|" + String(ch->canWrite()) + ";";
            }
        }
        cl->disconnect();
        out = okr(",\"gatt\":\"" + res + "\"");
        return true;
    }
    if (m == "ble_hid_mouse") {
        if (!bleKeyboard.isConnected()) { out = errr(503, "hid"); return true; }
        int x = p["x"] | 0, y = p["y"] | 0;
        int ax = x < 0 ? -x : x, ay = y < 0 ? -y : y;
        for (int i = 0; i < ax; i++) {
            bleKeyboard.press(x > 0 ? KEY_RIGHT_ARROW : KEY_LEFT_ARROW);
            bleKeyboard.releaseAll();
            delay(8);
        }
        for (int i = 0; i < ay; i++) {
            bleKeyboard.press(y > 0 ? KEY_DOWN_ARROW : KEY_UP_ARROW);
            bleKeyboard.releaseAll();
            delay(8);
        }
        if (p["click"].is<int>()) { bleKeyboard.press(KEY_RETURN); bleKeyboard.releaseAll(); }
        out = okr(",\"mode\":\"teclas\"");
        return true;
    }
    if (m == "airtag_scan") {
        BLEScan* s = BLEDevice::getScan();
        s->setActiveScan(true);
        BLEScanResults r = s->start(p["sec"] | 8, false);
        String list; int n = 0;
        for (int i = 0; i < r.getCount(); i++) {
            BLEAdvertisedDevice d = r.getDevice(i);
            uint8_t* pay = d.getPayload();
            size_t plen = d.getPayloadLength();
            if (plen > 3 && pay[0] == 0x12 && pay[1] == 0x19) {
                list += String(d.getAddress().toString().c_str()) + ";";
                n++;
            }
        }
        s->clearResults();
        out = okr(",\"count\":" + String(n) + ",\"tags\":\"" + list + "\"");
        return true;
    }
    return false;
}

static bool irCall(const String& m, const String& params, String& out) {
    JsonDocument p;
    if (params.length()) deserializeJson(p, params);

    if (m == "ir_list") {
        if (!sdMounted) { out = errr(503, "sin sd"); return true; }
        File d = SD.open("/ir");
        String list;
        if (d && d.isDirectory()) {
            File f = d.openNextFile();
            while (f) { list += String(f.name()) + ";"; f = d.openNextFile(); }
        }
        out = okr(",\"brands\":\"" + list + "\"");
        return true;
    }
    if (m == "ir_send_saved") {
        if (!sdMounted) { out = errr(503, "sin sd"); return true; }
        out = irPlaySaved(String(p["brand"] | ""), p["idx"] | 0);
        return true;
    }
    if (m == "ir_rx") {
        out = okr(",\"note\":\"G44 es solo TX; usar receptor IR en Grove G2\"");
        return true;
    }
    return false;
}

static bool rfCall(const String& m, const String& params, String& out) {
    JsonDocument p;
    if (params.length()) deserializeJson(p, params);

    if (m == "beep") {
        int freq = p["freq"] | 1000;
        int ms = p["ms"] | 180;
        M5Cardputer.Speaker.tone(freq, ms);
        out = okr();
        return true;
    }
    if (m == "ping") {
        IPAddress ip;
        ip.fromString(String(p["ip"] | "1.1.1.1"));
        pingOk = 0;
        esp_ping_config_t cfgp = ESP_PING_DEFAULT_CONFIG();
        cfgp.count = 4;
        cfgp.interval_ms = 500;
        cfgp.timeout_ms = 1000;
        ip_addr_set_ip4_u32(&cfgp.target_addr, (uint32_t)ip);
        esp_ping_callbacks_t cbs = {};
        cbs.on_ping_success = onPingOk;
        cbs.on_ping_timeout = onPingTo;
        esp_ping_handle_t h;
        if (esp_ping_new_session(&cfgp, &cbs, &h) != ESP_OK) { out = errr(500, "ping"); return true; }
        esp_ping_start(h);
        delay(4200);
        esp_ping_stop(h);
        esp_ping_delete_session(h);
        out = okr(",\"ok_replies\":" + String(pingOk));
        return true;
    }
    if (m == "cc_set_freq") {
        if (!ccInit()) { out = errr(503, "sin cc1101"); return true; }
        ccSetup(); ccFreq(p["mhz"] | 433.92f);
        out = okr();
        return true;
    }
    if (m == "cc_rssi") {
        if (!ccInit()) { out = errr(503, "sin cc1101"); return true; }
        ccSetup(); ccFreq(p["mhz"] | 433.92f);
        out = okr(",\"rssi\":" + String(ccRead(0x34)));
        return true;
    }
    if (m == "nrf_carrier") {
        if (!nrfBegin()) { out = errr(503, "sin nrf24"); return true; }
        nrf->startConstCarrier(RF24_PA_MAX, p["ch"] | 45);
        out = okr();
        return true;
    }
    if (m == "nrf_stop") { if (nrf) nrf->stopConstCarrier(); out = okr(); return true; }
    if (m == "rfid_read") {
        if (!rfidBegin()) { out = errr(503, "sin mfrc522"); return true; }
        if (!rfid->PICC_IsNewCardPresent() || !rfid->PICC_ReadCardSerial()) { out = errr(404, "sin tarjeta"); return true; }
        String u;
        for (byte i = 0; i < rfid->uid.size; i++) { char h[4]; snprintf(h, sizeof(h), "%02X", rfid->uid.uidByte[i]); u += h; }
        out = okr(",\"uid\":\"" + u + "\"");
        return true;
    }
    if (m == "fm_tune") {
        Wire.begin(2, 1);
        uint16_t f = (uint16_t)((p["mhz"] | 100.0f) * 10 - 870);
        Wire.beginTransmission(RDA_ADDR);
        Wire.write(0x02); Wire.write(0xC0); Wire.write(0x05);
        Wire.write(0x02); Wire.write(f >> 2); Wire.write(((f & 3) << 6) | 0x10);
        bool e = Wire.endTransmission() == 0;
        Wire.end();
        out = e ? okr() : errr(500, "fm");
        return true;
    }
    return false;
}

static bool fileCall(const String& m, const String& params, String& out) {
    JsonDocument p;
    if (params.length()) deserializeJson(p, params);

    if (m == "file_mkdir") { if (!sdMounted) { out = errr(503, "sin sd"); return true; } out = SD.mkdir(String(p["path"] | "")) ? okr() : errr(500, "mkdir"); return true; }
    if (m == "file_delete") { if (!sdMounted) { out = errr(503, "sin sd"); return true; } out = SD.remove(String(p["path"] | "")) ? okr() : errr(500, "rm"); return true; }
    if (m == "file_rename") { if (!sdMounted) { out = errr(503, "sin sd"); return true; } out = SD.rename(String(p["from"] | ""), String(p["to"] | "")) ? okr() : errr(500, "mv"); return true; }
    if (m == "file_copy") {
        if (!sdMounted) { out = errr(503, "sin sd"); return true; }
        File s = SD.open(String(p["from"] | ""));
        if (!s) { out = errr(404, "origen"); return true; }
        File d = SD.open(String(p["to"] | ""), FILE_WRITE);
        if (!d) { s.close(); out = errr(500, "destino"); return true; }
        uint8_t buf[512];
        while (s.available()) { size_t n = s.read(buf, sizeof(buf)); d.write(buf, n); }
        s.close(); d.close();
        out = okr();
        return true;
    }
    if (m == "file_hexdump") {
        if (!sdMounted || !SD.exists(String(p["path"] | ""))) { out = errr(404, "no existe"); return true; }
        File f = SD.open(String(p["path"] | ""));
        int off = p["off"] | 0, len = min((int)(p["len"] | 256), 1024);
        f.seek(off);
        String s; char b[4]; int n = 0;
        while (f.available() && n < len) { snprintf(b, sizeof(b), "%02X ", f.read()); s += b; n++; }
        f.close();
        out = okr(",\"hex\":\"" + s + "\"");
        return true;
    }
    if (m == "file_bmp") {
        if (!sdMounted || !SD.exists(String(p["path"] | ""))) { out = errr(404, "no existe"); return true; }
        File f = SD.open(String(p["path"] | ""));
        uint8_t h[54];
        if (f.read(h, 54) != 54) { f.close(); out = errr(400, "bmp"); return true; }
        int w = h[18] | (h[19] << 8), ht = h[22] | (h[23] << 8);
        if (w <= 0 || ht <= 0 || w > 240 || ht > 135) { f.close(); out = errr(400, "tamano"); return true; }
        int row = ((w * 3 + 3) / 4) * 4;
        uint8_t* buf = (uint8_t*)malloc(row);
        f.seek(54);
        for (int y = ht - 1; y >= 0; y--) {
            f.read(buf, row);
            for (int x = 0; x < w; x++)
                M5Cardputer.Display.drawPixel(x, y, M5Cardputer.Display.color565(buf[x*3+2], buf[x*3+1], buf[x*3]));
        }
        free(buf); f.close();
        out = okr();
        return true;
    }
    if (m == "script_run") {
        if (!sdMounted || !SD.exists(String(p["path"] | ""))) { out = errr(404, "script"); return true; }
        File f = SD.open(String(p["path"] | ""));
        int n = 0, fails = 0;
        while (f.available()) {
            String l = f.readStringUntil('\n'); l.trim();
            if (!l.length() || l.startsWith("#")) continue;
            int sp = l.indexOf(' ');
            String meth = sp > 0 ? l.substring(0, sp) : l;
            String par = sp > 0 ? l.substring(sp + 1) : "";
            if (rpcCall(meth, par).indexOf("\"ok\":false") >= 0) fails++;
            n++;
        }
        f.close();
        out = okr(",\"lines\":" + String(n) + ",\"fails\":" + String(fails));
        return true;
    }
    return false;
}

static bool sysCall(const String& m, const String& params, String& out) {
    JsonDocument p;
    if (params.length()) deserializeJson(p, params);

    if (m == "settings_get") {
        JsonDocument o;
        o["bright"] = cfg.bright; o["rot"] = cfg.rot; o["vol"] = cfg.vol; o["dim"] = cfg.dim; o["theme"] = cfg.theme;
        String s; serializeJson(o, s);
        out = okr(",\"data\":" + s);
        return true;
    }
    if (m == "settings_set") {
        if (p["bright"].is<int>()) cfg.bright = constrain(p["bright"].as<int>(), 8, 255);
        if (p["rot"].is<int>()) cfg.rot = constrain(p["rot"].as<int>(), 0, 3);
        if (p["vol"].is<int>()) cfg.vol = constrain(p["vol"].as<int>(), 0, 255);
        if (p["dim"].is<int>()) cfg.dim = p["dim"].as<int>();
        if (p["theme"].is<int>()) cfg.theme = p["theme"].as<int>();
        applyCfg(); saveCfg();
        out = okr();
        return true;
    }
    if (m == "storage_info") {
        if (!sdMounted) { out = errr(503, "sin sd"); return true; }
        out = okr(",\"total\":" + String(SD.totalBytes()) + ",\"used\":" + String(SD.usedBytes()));
        return true;
    }
    if (m == "mac_change") {
        uint8_t mac[6];
        String macs = String(p["mac"] | "");
        if (macs.length() < 11) {
            for (int i = 0; i < 6; i++) mac[i] = random(256);
            mac[0] = (mac[0] | 0x02) & 0xFE;
        } else {
            int v[6];
            sscanf(macs.c_str(), "%x:%x:%x:%x:%x:%x", &v[0],&v[1],&v[2],&v[3],&v[4],&v[5]);
            for (int i = 0; i < 6; i++) mac[i] = v[i];
        }
        WiFi.disconnect(); WiFi.mode(WIFI_STA); delay(150);
        esp_wifi_set_mac(WIFI_IF_STA, mac);
        char b[20];
        snprintf(b, sizeof(b), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0],mac[1],mac[2],mac[3],mac[4],mac[5]);
        restoreWifi();
        out = okr(",\"mac\":\"" + String(b) + "\"");
        return true;
    }
    if (m == "nvs_dump") {
        nvs_stats_t st;
        nvs_get_stats("nvs", &st);
        String keys = "";
        nvs_iterator_t it = nvs_entry_find("nvs", NULL, NVS_TYPE_ANY);
        int n = 0;
        while (it != NULL && n++ < 60) {
            nvs_entry_info_t info; nvs_entry_info(it, &info);
            keys += String(info.namespace_name) + "/" + String(info.key) + ";";
            it = nvs_entry_next(it);
        }
        if (it) nvs_release_iterator(it);
        out = okr(",\"used\":" + String(st.used_entries) + ",\"keys\":\"" + keys + "\"");
        return true;
    }
    if (m == "i2c_read") {
        Wire.begin(2, 1);
        Wire.beginTransmission(p["addr"] | 0);
        Wire.write(p["reg"] | 0);
        Wire.endTransmission(false);
        Wire.requestFrom((uint8_t)(p["addr"] | 0), (uint8_t)(p["len"] | 1));
        String s; char b[4];
        while (Wire.available()) { snprintf(b, sizeof(b), "%02X", Wire.read()); s += b; }
        Wire.end();
        out = okr(",\"hex\":\"" + s + "\"");
        return true;
    }
    if (m == "i2c_write") {
        Wire.begin(2, 1);
        Wire.beginTransmission(p["addr"] | 0);
        Wire.write(p["reg"] | 0);
        Wire.write(p["val"] | 0);
        bool e = Wire.endTransmission() == 0;
        Wire.end();
        out = e ? okr() : errr(500, "i2c");
        return true;
    }
    if (m == "gpio_pwm") {
        int pin = p["pin"] | -1;
        if (pin <= 0) { out = errr(400, "pin"); return true; }
        int ch = p["ch"] | 0;
        ledcSetup(ch, p["freq"] | 1000, p["res"] | 8);
        ledcAttachPin(pin, ch);
        ledcWrite(ch, p["duty"] | 128);
        out = okr();
        return true;
    }
    if (m == "ntp_sync") {
        configTime(0, 0, "pool.ntp.org", "time.google.com");
        struct tm t;
        out = getLocalTime(&t, 8000) ? okr() : errr(504, "ntp");
        return true;
    }
    if (m == "sleep") {
        M5Cardputer.Display.setBrightness(0);
        delay(200);
        esp_light_sleep_start();
        applyCfg();
        out = okr();
        return true;
    }
    if (m == "power_off") {
        M5Cardputer.Display.setBrightness(0);
        delay(300);
        esp_deep_sleep_start();
        out = okr();
        return true;
    }
    if (m == "factory_reset") {
        prefs.clear();
        bprefs.clear();
        nvs_flash_erase();
        delay(200);
        ESP.restart();
        out = okr();
        return true;
    }
    return false;
}

bool hwCall(const String& m, const String& params, String& out) {
    if (hwIsJob(m)) {
        if (!bNextJob) return false;
        out = okr(",\"job\":" + String(bNextJob(m, params)));
        return true;
    }
    if (bleCall(m, params, out)) return true;
    if (irCall(m, params, out)) return true;
    if (rfCall(m, params, out)) return true;
    if (fileCall(m, params, out)) return true;
    if (sysCall(m, params, out)) return true;
    return false;
}
