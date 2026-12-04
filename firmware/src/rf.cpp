#include "rf.h"

SPIClass* modSPI = nullptr;
RF24* nrf = nullptr;
MFRC522* rfid = nullptr;

static void ensureModSPI(uint8_t cs) {
    if (!modSPI) modSPI = new SPIClass(HSPI);
    modSPI->begin(MOD_SCK, MOD_MISO, MOD_MOSI, cs);
}

bool ccInit() {
    ensureModSPI(CC_CS);
    pinMode(CC_CS, OUTPUT); digitalWrite(CC_CS, HIGH);
    pinMode(CC_GDO0, INPUT);
    modSPI->beginTransaction(SPISettings(4000000, MSBFIRST, SPI_MODE0));
    digitalWrite(CC_CS, LOW);
    delay(1);
    modSPI->transfer(0xF0 | 0x80);
    uint8_t part = modSPI->transfer(0);
    digitalWrite(CC_CS, HIGH);
    modSPI->endTransaction();
    return part != 0x00 && part != 0xFF;
}

void ccWrite(uint8_t reg, uint8_t val) {
    if (!modSPI) return;
    modSPI->beginTransaction(SPISettings(4000000, MSBFIRST, SPI_MODE0));
    digitalWrite(CC_CS, LOW);
    modSPI->transfer(reg); modSPI->transfer(val);
    digitalWrite(CC_CS, HIGH);
    modSPI->endTransaction();
}

uint8_t ccRead(uint8_t reg) {
    if (!modSPI) return 0;
    modSPI->beginTransaction(SPISettings(4000000, MSBFIRST, SPI_MODE0));
    digitalWrite(CC_CS, LOW);
    modSPI->transfer(reg | 0x80);
    uint8_t v = modSPI->transfer(0);
    digitalWrite(CC_CS, HIGH);
    modSPI->endTransaction();
    return v;
}

void ccFreq(float mhz) {
    uint32_t f = (uint32_t)((mhz * 1000.0f) / 396.0f);
    ccWrite(0x0D, f >> 16); ccWrite(0x0E, (f >> 8) & 0xFF); ccWrite(0x0F, f & 0xFF);
}

void ccSetup() {
    ccWrite(0x00, 0x0B); ccWrite(0x02, 0x0D);
    ccWrite(0x03, 0x07); ccWrite(0x04, 0x06);
    ccWrite(0x05, 0x10); ccWrite(0x06, 0x1E);
    ccWrite(0x07, 0x18); ccWrite(0x08, 0x18);
    ccWrite(0x09, 0x1C); ccWrite(0x0A, 0x22);
    ccWrite(0x0B, 0x22); ccWrite(0x0C, 0x47);
    ccWrite(0x10, 0x88); ccWrite(0x11, 0x31);
    ccWrite(0x12, 0x2E); ccWrite(0x13, 0x2E);
    ccWrite(0x14, 0x2E); ccWrite(0x15, 0x2C);
    ccWrite(0x17, 0x30); ccWrite(0x18, 0x18);
    ccWrite(0x19, 0x16); ccWrite(0x1A, 0x6C);
    ccWrite(0x1B, 0x03); ccWrite(0x1C, 0x40);
    ccWrite(0x1D, 0x91); ccWrite(0x21, 0x56);
    ccWrite(0x22, 0x10); ccWrite(0x23, 0xE9);
    ccWrite(0x24, 0x2A); ccWrite(0x26, 0x1F);
    ccWrite(0x2C, 0x81); ccWrite(0x2D, 0x35); ccWrite(0x2E, 0x09);
    ccWrite(0x00, 0x0D); ccWrite(0x00, 0x0E);
}

bool nrfBegin() {
    ensureModSPI(NRF_CSN);
    if (!nrf) nrf = new RF24(NRF_CE, NRF_CSN);
    if (!nrf->begin(modSPI)) return false;
    nrf->setPALevel(RF24_PA_MAX);
    nrf->setDataRate(RF24_1MBPS);
    return true;
}

bool rfidBegin() {
    ensureModSPI(RFID_CS);
    if (!rfid) rfid = new MFRC522(RFID_CS, RFID_RST);
    rfid->PCD_Init();
    uint8_t v = rfid->PCD_ReadRegister(MFRC522::VersionReg);
    return v != 0x00 && v != 0xFF;
}

String irPlaySaved(const String& brand, int idx) {
    String path = "/ir/" + brand + ".txt";
    if (!SD.exists(path)) return errr(404, "sin archivo");
    File f = SD.open(path);
    int n = 0; String line;
    while (f.available()) {
        line = f.readStringUntil('\n'); line.trim();
        if (line.length() && n++ == idx) break;
        line = "";
    }
    f.close();
    if (!line.length()) return errr(404, "indice");
    int eq = line.indexOf('=');
    String spec = eq >= 0 ? line.substring(eq + 1) : line;
    int c = spec.indexOf(':');
    if (c < 0) return errr(400, "formato");
    String proto = spec.substring(0, c); proto.toUpperCase();
    String code = spec.substring(c + 1);
    int c2 = code.indexOf(':');
    uint64_t a = strtoull((c2 > 0 ? code.substring(0, c2) : code).c_str(), NULL, 0);
    uint64_t b = c2 > 0 ? strtoull(code.substring(c2 + 1).c_str(), NULL, 0) : 0;
    if (proto == "NEC") irsend.sendNEC(irsend.encodeNEC(a, b));
    else if (proto == "SAMSUNG") irsend.sendSAMSUNG(a);
    else if (proto == "SONY") irsend.sendSony(a, 12);
    else if (proto == "LG") irsend.sendLG(a);
    else return errr(400, "proto");
    return okr(",\"name\":\"" + (eq >= 0 ? line.substring(0, eq) : spec) + "\"");
}
