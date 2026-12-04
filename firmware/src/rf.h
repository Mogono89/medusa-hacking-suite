#pragma once
#include "common.h"
#define MOD_SCK  5
#define MOD_MISO 6
#define MOD_MOSI 7
#define CC_CS    10
#define CC_GDO0  11
#define NRF_CE   10
#define NRF_CSN  11
#define RFID_CS  10
#define RFID_RST 11
#define RDA_ADDR 0x11

extern SPIClass* modSPI;
extern RF24* nrf;
extern MFRC522* rfid;

bool ccInit();
void ccWrite(uint8_t reg, uint8_t val);
uint8_t ccRead(uint8_t reg);
void ccFreq(float mhz);
void ccSetup();
bool nrfBegin();
bool rfidBegin();
String irPlaySaved(const String& brand, int idx);
