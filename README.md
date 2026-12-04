# MEDUSA HACKING SUITE v4.0 (M5Stack Cardputer ADV + 9Router AI Core)

Ecosistema abierto de auditoria inalambrica, hardware hacking y operaciones asistidas por IA para **M5Stack Cardputer ADV (ESP32-S3)** conectado a `medusa_station.py`, `medusa_bridge.py` y **9Router / Ollama**.

> **Uso Legal:** Exclusivo para laboratorios propios, investigacion y auditorias autorizadas.

## Configuracion Rapida
1. Clona el repositorio y crea tu archivo de credenciales:
   `cp .env.example .env`
2. Agrega tu `NINEROUTER_API_KEY` y la IP de tu Cardputer en `.env`.
3. Instala dependencias: `pip3 install -r requirements.txt`
4. Flashea `Medusa_Hacking_Suite_v4_Public.bin` via **M5Launcher** (o compila `firmware/` con PlatformIO).
5. Ejecuta la estacion: `python3 medusa_station.py`

## Modos del Firmware
1. **Medusa AI & Comms Link:** Enlace de voz y texto con 9Router desde el Cardputer.
2. **Medusa Tactical Ops:** Wi-Fi Scan, Handshake Capture (.pcap), Evil Portal, Raw 802.11 TX, Beacon Flood, BLE Scanner/Spoofing, BadUSB HID, IR Blaster (GPIO 44), RF24 y MFRC522.
3. **Medusa Cyber Agent:** Modo autonomo estilo Pwnagotchi (`ALERTA`, `CAZA`, `EXCITADO`).
4. **Medusa RPC Slave & Ops:** API REST (`/rpc`, `/job`) y Serial JSON para control desde la IA (`cardputer_9router_tools.json`).
5. **Medusa System Prefs:** Configuracion Wi-Fi/Token, apagado de pantalla a los 30s y LED RGB tactico en GPIO 21.
