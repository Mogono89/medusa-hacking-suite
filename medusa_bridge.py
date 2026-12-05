#!/usr/bin/env python3
"""
medusa_bridge.py - Módulo 15 para medusa_station.py (Alineado con bridge-3.1-unified / make_bin.sh)
- Speaker Cardputer: genera MP3 en Mac -> sirve /speaker/last.mp3 -> dispara RPC play_url.
- Micrófono Cardputer: dispara RPC mic_record -> lee /rec.wav -> transcribe con Whisper -> ejecuta en medusa_station.py.
- Control Remoto 100% desde Cardputer: /command (con navegación interactiva 'menu' y '1..15'), /remote/menu y /remote/exec.
"""
import base64
import glob
import http.server
import json
import os
import re
import shlex
import socket
import socketserver
import subprocess
import threading
import time
import urllib.error
import urllib.request

try:
    import serial
except ImportError:
    serial = None

CARDPUTER_HOST = os.environ.get("CARDPUTER_IP", "192.168.1.101")
CARDPUTER_RPC_PORT = int(os.environ.get("CARDPUTER_RPC_PORT", "5001"))
BRIDGE_LISTEN_PORT = int(os.environ.get("CARDPUTER_BRIDGE_PORT", "5050"))
USB_BAUD = 115200

_servidor_activo = False
_servidor_httpd = None
_ultimo_resultado_remoto = "Listo."
_tarea_remota_en_curso = False
_audio_out_cardputer_activo = True


# ===========================================================================
# 1. TRANSPORTE RPC NATIVO (/rpc + POLLING DE /job)
# ===========================================================================
def detectar_puerto_usb_cardputer():
    for pat in ("/dev/cu.usbmodem*", "/dev/tty.usbmodem*", "/dev/cu.wchusbserial*", "/dev/ttyACM*", "/dev/ttyUSB*"):
        encontrados = sorted(glob.glob(pat))
        if encontrados:
            return encontrados[0]
    return ""


def enviar_rpc_cardputer(action, params=None, timeout=15):
    payload = {"action": action, "params": params or {}}
    raw_json = json.dumps(payload, ensure_ascii=False)

    url = f"http://{CARDPUTER_HOST}:{CARDPUTER_RPC_PORT}/rpc"
    req = urllib.request.Request(
        url,
        data=raw_json.encode("utf-8"),
        headers={"Content-Type": "application/json"},
        method="POST",
    )
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            cuerpo = resp.read().decode("utf-8", errors="replace").strip()
            try:
                outer = json.loads(cuerpo)
                res = outer.get("result", outer)
                if isinstance(res, str):
                    try:
                        return json.loads(res)
                    except json.JSONDecodeError:
                        return res
                return res
            except json.JSONDecodeError:
                return cuerpo
    except Exception as err_wifi:
        puerto_usb = detectar_puerto_usb_cardputer()
        if puerto_usb and serial is not None:
            try:
                with serial.Serial(puerto_usb, USB_BAUD, timeout=timeout) as ser:
                    time.sleep(0.15)
                    ser.reset_input_buffer()
                    ser.write((raw_json + "\n").encode("utf-8"))
                    ser.flush()
                    linea = ser.readline().decode("utf-8", errors="replace").strip()
                    if linea:
                        return linea
            except Exception as err_usb:
                return {"ok": False, "error": f"Wi-Fi ({err_wifi}) y USB ({err_usb})"}
        return {"ok": False, "error": f"Sin enlace con {CARDPUTER_HOST}:{CARDPUTER_RPC_PORT} ({err_wifi})"}


def ejecutar_job_cardputer(method, params, esperar_seg=10):
    res = enviar_rpc_cardputer(method, params, timeout=12)
    if not isinstance(res, dict) or not res.get("ok"):
        return res
    job_id = res.get("job")
    if not job_id:
        return res

    print(f"[⏳ Job #{job_id} ({method}) corriendo en Cardputer por ~{esperar_seg}s...]")
    deadline = time.time() + esperar_seg + 12
    while time.time() < deadline:
        time.sleep(1.5)
        st = enviar_rpc_cardputer("job", {"id": job_id}, timeout=8)
        if isinstance(st, dict) and st.get("state") == "done":
            return st.get("result", st)
    return {"ok": False, "error": f"Timeout esperando job #{job_id}"}


# ===========================================================================
# 2. AUDIO BIDIRECCIONAL: MICRÓFONO CARDPUTER <-> MAC <-> SPEAKER CARDPUTER
# ===========================================================================
def generar_mp3_para_speaker_cardputer(cli, texto):
    limpio = re.sub(r"```.*?```", " código en pantalla. ", texto, flags=re.DOTALL)
    limpio = re.sub(r"\[(?:EJECUTAR|INTERACTIVO|ABRIR_MENU|CARDPUTER_RPC):[^\]]+\]", "", limpio)
    limpio = re.sub(r"[#*`_>|]", " ", limpio)
    limpio = re.sub(r"\s+", " ", limpio).strip()
    if not limpio:
        return ""
    if len(limpio) > 420:
        limpio = limpio[:420] + ". Revisa los detalles en pantalla."

    os.makedirs(cli.CARPETA_OPS, exist_ok=True)
    mp3_out = os.path.join(cli.CARPETA_OPS, "cp_speaker_out.mp3")
    if os.path.exists(mp3_out):
        try:
            os.remove(mp3_out)
        except Exception:
            pass

    if not cli.en_local:
        url = f"{cli.BASE_URL_NUBE.rstrip('/')}/audio/speech"
        payload = json.dumps({"model": cli.MODELO_TTS, "input": limpio, "voice": "nova"}).encode("utf-8")
        req = urllib.request.Request(
            url,
            data=payload,
            headers={"Content-Type": "application/json", "Authorization": f"Bearer {cli.clave_actual()}"},
            method="POST",
        )
        try:
            with urllib.request.urlopen(req, timeout=20) as resp:
                with open(mp3_out, "wb") as f:
                    f.write(resp.read())
            if os.path.isfile(mp3_out) and os.path.getsize(mp3_out) > 400:
                return mp3_out
        except Exception:
            pass

    if cli.PLATAFORMA == "macos" and cli.resolver_binario("say"):
        aiff_tmp = os.path.join(cli.CARPETA_OPS, "cp_tts_raw.aiff")
        subprocess.run(["say", "-v", "Paulina", "-o", aiff_tmp, limpio], stderr=subprocess.DEVNULL)
        if not os.path.isfile(aiff_tmp):
            subprocess.run(["say", "-o", aiff_tmp, limpio], stderr=subprocess.DEVNULL)
        ffmpeg_bin = cli.resolver_binario("ffmpeg")
        if os.path.isfile(aiff_tmp) and ffmpeg_bin:
            subprocess.run(
                [ffmpeg_bin, "-y", "-i", aiff_tmp, "-ar", "22050", "-ac", "1", "-b:a", "32k", mp3_out],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
            if os.path.isfile(mp3_out) and os.path.getsize(mp3_out) > 400:
                return mp3_out
    return ""


def hablar_en_speaker_cardputer(cli, texto):
    iniciar_servidor_remoto(cli, silencioso=True)
    mp3_path = generar_mp3_para_speaker_cardputer(cli, texto)
    if not mp3_path:
        return "[!] No se pudo generar MP3 (verifica 9Router TTS o say+ffmpeg)."
    ip_mac = obtener_ip_local_mac()
    url_mp3 = f"http://{ip_mac}:{BRIDGE_LISTEN_PORT}/speaker/last.mp3?t={int(time.time())}"
    res = enviar_rpc_cardputer("play_url", {"url": url_mp3}, timeout=20)
    return f"[🔊 Speaker Cardputer (play_url)]: {res}"


def grabar_desde_mic_cardputer(cli, segundos=5):
    print(f"\n[📟🎙️ MICRÓFONO CARDPUTER ACTIVO ({segundos}s)... Habla cerca del Cardputer]")
    enviar_rpc_cardputer("display", {"text": f"GRABANDO VOZ ({segundos}s)..."}, timeout=5)
    enviar_rpc_cardputer("beep", {"freq": 1500, "ms": 120}, timeout=5)

    res = enviar_rpc_cardputer("mic_record", {"sec": int(segundos)}, timeout=int(segundos) + 10)
    if not isinstance(res, dict) or not res.get("ok"):
        print(f"[!] Error en mic_record: {res}")
        return ""

    os.makedirs(cli.CARPETA_OPS, exist_ok=True)
    wav_local = os.path.join(cli.CARPETA_OPS, "mic_desde_cardputer.wav")
    for url_cand in (
        f"http://{CARDPUTER_HOST}:{CARDPUTER_RPC_PORT}/sd?path=/rec.wav",
        f"http://{CARDPUTER_HOST}:{CARDPUTER_RPC_PORT}/rec.wav",
    ):
        try:
            with urllib.request.urlopen(url_cand, timeout=10) as r:
                raw = r.read()
                if len(raw) > 500:
                    with open(wav_local, "wb") as f:
                        f.write(raw)
                    texto = cli.transcribir_audio(wav_local)
                    if texto:
                        print(f"[🗣️ Voz desde Cardputer]: {texto}")
                        return texto
        except Exception:
            pass

    print("[!] /rec.wav grabado en la microSD del Cardputer; falta añadir /rec.wav HTTP en make_bin.sh para descargarlo.")
    return ""


# ===========================================================================
# 3. CATÁLOGO Y CONTROL REMOTO 100% DESDE LA PANTALLA DEL CARDPUTER
# ===========================================================================
MENU_LCD_TEXTO = (
    "=== PANEL IA_CLI REMOTO ===\n"
    "1: OSINT User (ej: 1 target_user)\n"
    "2: OSINT IP/Shodan (ej: 2 8.8.8.8)\n"
    "3: Nmap Scan (ej: 3 192.168.1.1)\n"
    "4: KillChain Sub+Nuclei (ej: 4 dom.com)\n"
    "5: Diccionarios Wi-Fi (escribe: 5)\n"
    "12: Tor ON/OFF (12 on | 12 off | 12 ip)\n"
    "15: Cardputer WiFi Scan (escribe: 15)\n"
    "O escribe cualquier pregunta directa."
)


def construir_catalogo_remoto_ia_cli(cli):
    return {
        "estado": {
            "plataforma": cli.PLATAFORMA,
            "modo_ia": "LOCAL_OLLAMA" if cli.en_local else "NUBE_9ROUTER",
            "modelo": cli.MODELO_LOCAL if cli.en_local else cli.MODELO_DEFAULT,
            "tor_anon": cli.anon_activo,
            "ocupado": _tarea_remota_en_curso,
        },
        "modulos": [
            {"id": "1", "nombre": "1. OSINT User", "items": [{"id": "osint_user", "label": "Sherlock User", "requiere_input": "Usuario:"}]},
            {"id": "2", "nombre": "2. Shodan IP", "items": [{"id": "shodan_ip", "label": "InternetDB IP", "requiere_input": "IPv4:"}]},
            {"id": "3", "nombre": "3. Nmap Scan", "items": [{"id": "hack_nmap", "label": "Nmap -sV -sC", "requiere_input": "IP/Host:"}]},
            {"id": "4", "nombre": "4. Kill Chain", "items": [{"id": "kc_02", "label": "Subfinder->Nuclei", "requiere_input": "Dominio:"}]},
            {"id": "5", "nombre": "5. Wi-Fi Dics", "items": [{"id": "wifi_dics", "label": "Listar Diccionarios", "requiere_input": ""}]},
            {"id": "12", "nombre": "12. Sigilo Tor", "items": [
                {"id": "anon_on", "label": "Activar TOR", "requiere_input": ""},
                {"id": "anon_off", "label": "Desactivar TOR", "requiere_input": ""},
                {"id": "anon_ip", "label": "Ver IP Salida", "requiere_input": ""},
            ]},
            {"id": "15", "nombre": "15. Cardputer HW", "items": [
                {"id": "cp_wifi", "label": "WiFi Scan", "requiere_input": ""},
                {"id": "cp_ble", "label": "BLE Scan", "requiere_input": ""},
            ]},
        ],
    }


def ejecutar_accion_remota_menu(cli, action_id, target=""):
    global _ultimo_resultado_remoto, _tarea_remota_en_curso
    target = (target or "").strip()
    q = shlex.quote(target) if target else ""
    _tarea_remota_en_curso = True
    try:
        if action_id == "anon_on":
            cli.anon_proxy_tipo, cli.anon_proxy_host, cli.anon_proxy_port = "socks5", "127.0.0.1", 9050
            if cli.asegurar_tor_activo():
                cli.anon_activo = True
                res = f"TOR ACTIVO. IP: {cli.obtener_ip_publica(usar_proxy=True)}"
            else:
                res = "Error iniciando Tor en 9050."
        elif action_id == "anon_off":
            cli.anon_activo = False
            res = "Modo Sigilo DESACTIVADO."
        elif action_id == "anon_ip":
            res = f"IP ({'TOR' if cli.anon_activo else 'DIR'}): {cli.obtener_ip_publica(usar_proxy=cli.anon_activo)}"
        elif action_id == "wifi_dics":
            dics = cli.listar_diccionarios()
            res = "\n".join(os.path.basename(d) for d in dics[:12]) or "Sin diccionarios."
        elif action_id in ("osint_ip", "shodan_ip") and target:
            res = cli.consultar_internetdb_ip(target)
        elif action_id == "osint_user" and target:
            res = cli.ejecutar_comando(f"sherlock {q} --print-found")
        elif action_id == "hack_nmap" and target:
            res = cli.ejecutar_comando(f"nmap -sV -T4 {q}")
        elif action_id == "kc_02" and target:
            res = cli.ejecutar_comando(f"subfinder -d {q} -silent | {cli.cmd_httpx()} -silent | nuclei -severity critical,high")
        elif action_id == "cp_wifi":
            res = json.dumps(enviar_rpc_cardputer("wifi_scan", {}), ensure_ascii=False)
        elif action_id == "cp_ble":
            res = json.dumps(enviar_rpc_cardputer("ble_scan", {"sec": 5}), ensure_ascii=False)
        elif action_id == "sys_cmd" and target:
            res = cli.ejecutar_comando(target)
        else:
            res = f"[!] Acción '{action_id}' requiere parámetro o no existe."
        _ultimo_resultado_remoto = res
        return res
    finally:
        _tarea_remota_en_curso = False


def procesar_atajo_numerico_desde_cardputer(cli, cmd_txt):
    """
    Permite controlar los módulos desde el teclado del Cardputer escribiendo:
    'menu', '1 target_user', '2 8.8.8.8', '3 192.168.1.1', '4 dominio.com', '5', '12 on/off/ip', '15'
    """
    low = cmd_txt.strip().lower()
    if low in ("menu", "/menu", "ayuda", "help"):
        return MENU_LCD_TEXTO
    if low == "5":
        return ejecutar_accion_remota_menu(cli, "wifi_dics")
    if low == "15":
        return ejecutar_accion_remota_menu(cli, "cp_wifi")
    if low.startswith("12 "):
        sub = low.split(None, 1)[1].strip()
        if sub in ("on", "tor", "activar"):
            return ejecutar_accion_remota_menu(cli, "anon_on")
        if sub in ("off", "desactivar"):
            return ejecutar_accion_remota_menu(cli, "anon_off")
        return ejecutar_accion_remota_menu(cli, "anon_ip")
    m = re.match(r"^(1|2|3|4)\s+(.+)$", cmd_txt.strip())
    if m:
        num, arg = m.group(1), m.group(2).strip()
        mapa = {"1": "osint_user", "2": "shodan_ip", "3": "hack_nmap", "4": "kc_02"}
        return ejecutar_accion_remota_menu(cli, mapa[num], arg)
    return None


def procesar_prompt_desde_cardputer(cli, prompt_usuario, hablar_en_cardputer=True):
    global _ultimo_resultado_remoto
    # 1. ¿Es un comando directo del menú numérico (ej. "menu", "2 8.8.8.8", "12 on")?
    atajo = procesar_atajo_numerico_desde_cardputer(cli, prompt_usuario)
    if atajo is not None:
        _ultimo_resultado_remoto = atajo
        if hablar_en_cardputer and _audio_out_cardputer_activo and prompt_usuario.strip().lower() != "menu":
            hablar_en_speaker_cardputer(cli, atajo[:280])
        return atajo

    # 2. Consulta completa a la IA de medusa_station.py
    from datetime import datetime
    ahora_str = datetime.now().strftime("%Y-%m-%d %H:%M:%S (%A)")
    sys_bridge = (
        cli.obtener_system_prompt()
        + f"\nFecha y hora actual del sistema macOS: {ahora_str}."
        + "\n\nCONTROL HARDWARE M5STACK CARDPUTER (bridge-3.1-unified):\n"
        "REGLA ESTRICTA DE COMUNICACIÓN:\n"
        "- Para saludos (ej. 'hola', 'qué tal'), preguntas generales o chat normal: responde DIRECTO y conversacional. NO emitas etiquetas [CARDPUTER_RPC] ni hagas pings de estado.\n"
        "- SOLO emite [CARDPUTER_RPC: accion | {\"param\": \"valor\"}] en una línea aparte cuando el usuario pida explícitamente ejecutar una acción física o de red en el Cardputer.\n"
        "Acciones exactas disponibles: wifi_scan, deauth, beacon, pktmon, ble_scan, ble_spam, sweep, portscan, "
        "ir, ir_tvbgone, hid_type, sd_list, sd_read, hardware, display, beep, mac_change.\n"
        "Responde claro y conciso para la pantalla LCD del Cardputer."
    )
    historial = cli.cargar_historial_disco()
    historial[0]["content"] = sys_bridge
    historial.append({"role": "user", "content": f"[Cardputer] {prompt_usuario}"})

    print(f"\n[📟 CARDPUTER -> IA]: {prompt_usuario}")
    mensajes = cli.recortar_historial(historial, cli.MAX_CHARS_CONTEXTO_LOCAL if cli.en_local else cli.MAX_CHARS_CONTEXTO)
    resp = cli.consultar_ia_inteligente(mensajes, prompt_usuario)

    m_rpc = re.search(r"\[CARDPUTER_RPC:\s*([^\|\]]+?)(?:\|\s*(\{.*?\}))?\]", resp)
    if m_rpc:
        accion_hw = m_rpc.group(1).strip()
        params_hw = json.loads(m_rpc.group(2)) if m_rpc.group(2) else {}
        hw_out = enviar_rpc_cardputer(accion_hw, params_hw)
        resp = f"{resp}\n[HW]: {hw_out}"

    m_cmd = cli.PATRON_EJECUTAR.search(resp)
    if m_cmd:
        cmd_mac = m_cmd.group(1).strip()
        mac_out = cli.ejecutar_comando(cmd_mac)
        resp = f"{resp}\n[MAC]: {mac_out[-1000:]}"

    historial.append({"role": "assistant", "content": resp})
    cli.guardar_historial_disco(historial)
    _ultimo_resultado_remoto = resp

    if hablar_en_cardputer and _audio_out_cardputer_activo:
        hablar_en_speaker_cardputer(cli, resp)

    return resp


# ===========================================================================
# 4. ATAQUES ORQUESTADOS Y MENÚ DE PERIFERIA EN MAC
# ===========================================================================
def orquestar_ataque(cli, ataque_id):
    os.makedirs(cli.CARPETA_OPS, exist_ok=True)
    print("\n" + "=" * 78)
    if ataque_id == "1":
        print(" [ORQ-01] 📡 RECONOCIMIENTO WI-FI EN CAMPO (wifi_scan) + ANÁLISIS TÁCTICO IA")
        print("=" * 78)
        redes = enviar_rpc_cardputer("wifi_scan", {}, timeout=15)
        print(f"[📟 Cardputer wifi_scan]:\n{json.dumps(redes, indent=2, ensure_ascii=False)}")
        prompt = (
            f"El sensor Wi-Fi del M5Stack Cardputer acaba de escanear estas redes:\n{json.dumps(redes, ensure_ascii=False)}\n\n"
            "Analiza las potencias RSSI y canales, identifica objetivos prioritarios y sugiere parámetros para `deauth`, `beacon` o `pktmon`."
        )
        return (prompt, True)
    elif ataque_id == "2":
        print(" [ORQ-02] 💥 AUDITORÍA WI-FI EN CAMPO: DEAUTH + PKTMON SNIFFER + IA")
        print("=" * 78)
        sec_d = int(input("Segundos de ráfaga Deauth [10]: ").strip() or "10")
        sec_p = int(input("Segundos de captura promiscua pktmon [15]: ").strip() or "15")
        r_d = ejecutar_job_cardputer("deauth", {"sec": sec_d}, esperar_seg=sec_d)
        r_p = ejecutar_job_cardputer("pktmon", {"sec": sec_p}, esperar_seg=sec_p)
        print(f"[⚡ Deauth]: {r_d}\n[📡 PktMon]: {r_p}")
        return cli.preguntar_enviar_a_ia("Cardputer Deauth + PktMon", json.dumps({"deauth": r_d, "pktmon": r_p}))
    elif ataque_id == "3":
        print(" [ORQ-03] 🛰️ BEACON SPAM / HOST SWEEP / PORTSCAN DESDE CARDPUTER")
        print("=" * 78)
        sub = input("[1] Beacon Spam Wi-Fi | [2] Host Sweep subred | [3] Portscan a IP: ").strip() or "1"
        if sub == "1":
            sec = int(input("Segundos [20]: ").strip() or "20")
            print(ejecutar_job_cardputer("beacon", {"sec": sec}, esperar_seg=sec))
        elif sub == "2":
            pref = input("Prefijo /24 [192.168.31]: ").strip() or "192.168.31"
            res = ejecutar_job_cardputer("sweep", {"prefix": pref}, esperar_seg=15)
            print(res)
            return cli.preguntar_enviar_a_ia(f"Cardputer Sweep {pref}", json.dumps(res))
        elif sub == "3":
            ip_obj = input("IP objetivo: ").strip()
            if ip_obj:
                res = ejecutar_job_cardputer("portscan", {"ip": ip_obj}, esperar_seg=15)
                print(res)
                return cli.preguntar_enviar_a_ia(f"Cardputer Portscan {ip_obj}", json.dumps(res))
    elif ataque_id == "4":
        print(" [ORQ-04] ⌨️ TECLADO BLE HID (hid_type) -> INYECCIÓN HACIA TU MAC")
        print("=" * 78)
        ip_mac = obtener_ip_local_mac()
        txt = input(f"Comando [curl -s http://{ip_mac}:{BRIDGE_LISTEN_PORT}/ping]: ").strip() or f"curl -s http://{ip_mac}:{BRIDGE_LISTEN_PORT}/ping"
        print(enviar_rpc_cardputer("hid_type", {"text": txt, "enter": True}))
    elif ataque_id == "5":
        print(" [ORQ-05] 📺 AUDITORÍA INFRARROJA (ir_tvbgone + Códigos IR)")
        print("=" * 78)
        sub = input("[1] TV-B-Gone Universal | [2] Código IR específico: ").strip() or "1"
        if sub == "1":
            sec = int(input("Segundos [20]: ").strip() or "20")
            print(enviar_rpc_cardputer("ir_tvbgone", {"sec": sec}, timeout=sec + 8))
        else:
            proto = input("Protocolo [NEC/SAMSUNG/SONY/LG]: ").strip().upper() or "NEC"
            addr = input("Address Hex [0x04]: ").strip() or "0x04"
            cmd_ir = input("Command Hex [0x08]: ").strip() or "0x08"
            print(enviar_rpc_cardputer("ir", {"proto": proto, "addr": addr, "cmd": cmd_ir}))
    elif ataque_id == "6":
        print(" [ORQ-06] 🔵 BLE RADAR (ble_scan) + FINGERPRINTING IA + BLE SPAM")
        print("=" * 78)
        sec = int(input("Segundos escaneo BLE [5]: ").strip() or "5")
        ble_res = enviar_rpc_cardputer("ble_scan", {"sec": sec}, timeout=sec + 8)
        print(json.dumps(ble_res, indent=2, ensure_ascii=False))
        if input("¿Lanzar BLE Spam 15s? [s/N]: ").strip().lower() in ("s", "si", "sí"):
            print(ejecutar_job_cardputer("ble_spam", {"sec": 15}, esperar_seg=15))
        return cli.preguntar_enviar_a_ia("Cardputer BLE Scan", json.dumps(ble_res))
    elif ataque_id == "7":
        print(" [ORQ-07] 🛡️ IDENTIDAD & HARDWARE (mac_change + hardware)")
        print("=" * 78)
        print("[1] Hardware Status:", enviar_rpc_cardputer("hardware", {}))
        if input("¿Aleatorizar MAC Wi-Fi ahora? [s/N]: ").strip().lower() in ("s", "si", "sí"):
            print("[🔄 mac_change]:", enviar_rpc_cardputer("mac_change", {}))
    elif ataque_id == "8":
        print(" [ORQ-08] 🎙️ CONSOLA DE VOZ REMOTA (MIC CARDPUTER -> IA MAC -> SPEAKER CARDPUTER)")
        print("=" * 78)
        seg = int(input("Segundos de grabación [5]: ").strip() or "5")
        texto_voz = grabar_desde_mic_cardputer(cli, seg)
        if texto_voz:
            resp = procesar_prompt_desde_cardputer(cli, texto_voz, hablar_en_cardputer=True)
            print(f"\n[🤖 Respuesta IA]:\n{resp}")
    return ("", False)


def menu_periferia_cardputer(cli):
    validas = {"0", "1", "2", "3", "4", "5", "6", "7", "8"}
    while True:
        print("\n" + "=" * 78)
        print(" [MÓDULO 15.B] 🎛️ PERIFERIA DIRECTA CARDPUTER (bridge-3.1-unified)")
        print("=" * 78)
        print(" [1] 📡 Wi-Fi    (wifi_scan / wifi_status / deauth / beacon / pktmon / cancel)")
        print(" [2] 📺 IR       (ir NEC/SAMSUNG/SONY/LG | ir_tvbgone)")
        print(" [3] 🔵 BLE      (ble_scan | ble_spam | hid_type)")
        print(" [4] 🔌 GPIO     (gpio_write / gpio_read)")
        print(" [5] 🎙️  Mic      (mic_record -> grabar /rec.wav en SD)")
        print(" [6] 🔊 Speaker  (play_url TTS hablado / play_mp3 / beep)")
        print(" [7] 💾 MicroSD  (sd_list / sd_read / sd_write)")
        print(" [8] 🖥️  Sistema  (hardware / display texto en LCD / ping / reboot)")
        print(" [0] 🔙 Volver al Módulo 15")
        print("=" * 78)
        opc = cli.pedir_opcion_menu("Selecciona periférico [0-8]: ", validas, rango_ayuda="1-8 o 0")
        if opc == "0":
            break
        elif opc == "1":
            sub = input("[1] wifi_scan | [2] wifi_status | [3] deauth | [4] beacon | [5] pktmon | [6] cancel: ").strip()
            if sub == "1":
                print(enviar_rpc_cardputer("wifi_scan", {}))
            elif sub == "2":
                print(enviar_rpc_cardputer("wifi_status", {}))
            elif sub == "3":
                sec = int(input("Segundos [10]: ").strip() or "10")
                print(ejecutar_job_cardputer("deauth", {"sec": sec}, esperar_seg=sec))
            elif sub == "4":
                sec = int(input("Segundos [15]: ").strip() or "15")
                print(ejecutar_job_cardputer("beacon", {"sec": sec}, esperar_seg=sec))
            elif sub == "5":
                sec = int(input("Segundos [15]: ").strip() or "15")
                print(ejecutar_job_cardputer("pktmon", {"sec": sec}, esperar_seg=sec))
            elif sub == "6":
                print(enviar_rpc_cardputer("cancel", {}))
        elif opc == "2":
            sub = input("[1] ir (NEC/SAMSUNG/SONY/LG) | [2] ir_tvbgone: ").strip()
            if sub == "2":
                sec = int(input("Segundos [20]: ").strip() or "20")
                print(enviar_rpc_cardputer("ir_tvbgone", {"sec": sec}, timeout=sec + 8))
            else:
                proto = input("Protocolo [NEC]: ").strip().upper() or "NEC"
                addr = input("Addr [0x04]: ").strip() or "0x04"
                cmd_ir = input("Cmd [0x08]: ").strip() or "0x08"
                print(enviar_rpc_cardputer("ir", {"proto": proto, "addr": addr, "cmd": cmd_ir}))
        elif opc == "3":
            sub = input("[1] ble_scan | [2] ble_spam | [3] hid_type: ").strip()
            if sub == "1":
                sec = int(input("Segundos [5]: ").strip() or "5")
                print(enviar_rpc_cardputer("ble_scan", {"sec": sec}, timeout=sec + 8))
            elif sub == "2":
                sec = int(input("Segundos [15]: ").strip() or "15")
                print(ejecutar_job_cardputer("ble_spam", {"sec": sec}, esperar_seg=sec))
            elif sub == "3":
                txt = input("Texto a escribir por BLE HID: ").strip()
                if txt:
                    print(enviar_rpc_cardputer("hid_type", {"text": txt, "enter": True}))
        elif opc == "4":
            sub = input("[1] gpio_write | [2] gpio_read: ").strip()
            pin = int(input("Pin GPIO [1]: ").strip() or "1")
            if sub == "1":
                val = int(input("Valor [0 o 1]: ").strip() or "1")
                print(enviar_rpc_cardputer("gpio_write", {"pin": pin, "val": val}))
            else:
                print(enviar_rpc_cardputer("gpio_read", {"pin": pin}))
        elif opc == "5":
            sec = int(input("Segundos a grabar [4]: ").strip() or "4")
            print(enviar_rpc_cardputer("mic_record", {"sec": sec}, timeout=sec + 8))
        elif opc == "6":
            print("  [1] Hablar texto por Speaker (TTS -> play_url)")
            print("  [2] Beep tono")
            print("  [3] Reproducir MP3 de SD (play_mp3)")
            sub = input("Elige subopción Speaker [1/2/3]: ").strip()
            if sub == "1":
                frase = input("Escribe la frase que dirá el Cardputer: ").strip()
                if frase:
                    print(hablar_en_speaker_cardputer(cli, frase))
            elif sub == "2":
                freq = int(input("Frecuencia Hz [1200]: ").strip() or "1200")
                ms = int(input("Duración ms [200]: ").strip() or "200")
                print(enviar_rpc_cardputer("beep", {"freq": freq, "ms": ms}))
            elif sub == "3":
                ruta = input("Ruta MP3 en SD [/tts.mp3]: ").strip() or "/tts.mp3"
                print(enviar_rpc_cardputer("play_mp3", {"path": ruta}))
        elif opc == "7":
            sub = input("[1] sd_list | [2] sd_read | [3] sd_write: ").strip()
            if sub == "1":
                print(enviar_rpc_cardputer("sd_list", {"dir": input("Dir [/]: ").strip() or "/"}))
            elif sub == "2":
                print(enviar_rpc_cardputer("sd_read", {"path": input("Archivo [/rec.wav]: ").strip() or "/"}))
            elif sub == "3":
                p = input("Ruta [/nota.txt]: ").strip() or "/nota.txt"
                print(enviar_rpc_cardputer("sd_write", {"path": p, "data": input("Contenido: ").strip(), "append": False}))
        elif opc == "8":
            sub = input("[1] hardware | [2] display texto en LCD | [3] ping | [4] reboot: ").strip()
            if sub == "1":
                print(enviar_rpc_cardputer("hardware", {}))
            elif sub == "2":
                print(enviar_rpc_cardputer("display", {"text": input("Texto LCD: ").strip()}))
            elif sub == "3":
                print(enviar_rpc_cardputer("ping", {}))
            elif sub == "4":
                print(enviar_rpc_cardputer("reboot", {}))


# ===========================================================================
# 5. SERVIDOR HTTP EN SEGUNDO PLANO (PUERTO 5050)
# ===========================================================================
class ThreadedHTTPServer(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
    allow_reuse_address = True


def crear_handler_remoto(cli):
    class CardputerBridgeHandler(http.server.BaseHTTPRequestHandler):
        def log_message(self, fmt, *args):
            pass

        def _send_json(self, code, obj):
            data = json.dumps(obj, ensure_ascii=False).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", "application/json; charset=utf-8")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

        def do_GET(self):
            ruta = self.path.split("?")[0]
            if ruta == "/info":
                self._send_json(200, {
                    "status": "online",
                    "response": "Bridge ONLINE | Puerto 5050 | MP3 24k | 9Router Link OK",
                    "bridge": "ia_cli_mod15",
                    "cardputer": CARDPUTER_HOST
                })
                return
            elif ruta == "/cli/logs":
                log_txt = _ultimo_resultado_remoto or "Sin actividad reciente en ia_cli."
                self._send_json(200, {"response": log_txt, "logs": log_txt, "busy": _tarea_remota_en_curso})
                return
            elif ruta == "/ping":
                self._send_json(200, {"status": "ok", "bridge": "ia_cli_mod15", "cardputer": CARDPUTER_HOST})
            elif ruta == "/remote/menu":
                self._send_json(200, construir_catalogo_remoto_ia_cli(cli))
            elif ruta == "/remote/last":
                self._send_json(200, {"response": _ultimo_resultado_remoto, "busy": _tarea_remota_en_curso})
            elif ruta == "/speaker/last.mp3":
                mp3_path = os.path.join(cli.CARPETA_OPS, "cp_speaker_out.mp3")
                if os.path.isfile(mp3_path):
                    with open(mp3_path, "rb") as f:
                        audio = f.read()
                    self.send_response(200)
                    self.send_header("Content-Type", "audio/mpeg")
                    self.send_header("Content-Length", str(len(audio)))
                    self.end_headers()
                    self.wfile.write(audio)
                else:
                    self._send_json(404, {"error": "Sin MP3 generado"})
            else:
                self._send_json(404, {"error": "Endpoint no encontrado"})

        def do_POST(self):
            global CARDPUTER_HOST
            length = int(self.headers.get("Content-Length", "0"))
            raw_body = self.rfile.read(length) if length > 0 else b""
            ruta = self.path.split("?")[0]

            if ruta == "/command":
                try:
                    data = json.loads(raw_body.decode("utf-8", errors="replace"))
                except Exception:
                    self._send_json(400, {"response": "JSON inválido"})
                    return
                if data.get("device_ip"):
                    CARDPUTER_HOST = str(data["device_ip"]).strip()
                cmd_txt = str(data.get("cmd", "")).strip()
                if not cmd_txt:
                    self._send_json(400, {"response": "Prompt vacío"})
                    return
                hablar_flag = bool(data.get("tts", True))
                try:
                    reply = procesar_prompt_desde_cardputer(cli, cmd_txt, hablar_en_cardputer=hablar_flag)
                    self._send_json(200, {"response": reply})
                except Exception as e:
                    self._send_json(500, {"response": f"Error IA: {e}"})
            elif ruta == "/voice":
                if not raw_body or len(raw_body) < 100:
                    self._send_json(400, {"response": "Audio WAV vacío o inválido"})
                    return
                os.makedirs(cli.CARPETA_OPS, exist_ok=True)
                wav_in = os.path.join(cli.CARPETA_OPS, "cp_voice_in.wav")
                with open(wav_in, "wb") as fw:
                    fw.write(raw_body)
                texto_stt = cli.transcribir_audio(wav_in)
                if not texto_stt:
                    self._send_json(200, {"response": "[!] No se detectó voz clara en el audio."})
                    return
                text_only = "text_only=1" in self.path
                try:
                    reply = procesar_prompt_desde_cardputer(cli, texto_stt, hablar_en_cardputer=False)
                    res_obj = {"response": f"🎙️ {texto_stt}\n----------------\n{reply}"}
                    if not text_only:
                        mp3_file = generar_mp3_para_speaker_cardputer(cli, reply)
                        if mp3_file:
                            ip_mac = obtener_ip_local_mac()
                            res_obj["mp3_url"] = f"http://{ip_mac}:{BRIDGE_LISTEN_PORT}/speaker/last.mp3?t={int(time.time())}"
                    self._send_json(200, res_obj)
                except Exception as e:
                    self._send_json(500, {"response": f"Error procesando voz: {e}"})
            elif ruta == "/remote/exec":
                try:
                    data = json.loads(raw_body.decode("utf-8", errors="replace"))
                except Exception:
                    self._send_json(400, {"response": "JSON inválido"})
                    return
                res = ejecutar_accion_remota_menu(cli, str(data.get("action_id", "")), str(data.get("target", "")))
                self._send_json(200, {"response": res})
            else:
                self._send_json(404, {"error": "Endpoint POST no encontrado"})

    return CardputerBridgeHandler


def iniciar_servidor_remoto(cli, silencioso=False):
    global _servidor_activo, _servidor_httpd
    if _servidor_activo:
        return True
    try:
        handler = crear_handler_remoto(cli)
        _servidor_httpd = ThreadedHTTPServer(("0.0.0.0", BRIDGE_LISTEN_PORT), handler)
        hilo = threading.Thread(target=_servidor_httpd.serve_forever, daemon=True)
        hilo.start()
        _servidor_activo = True
        if not silencioso:
            print(f"[✅] Módulo 15 Puente Cardputer ACTIVO en http://{obtener_ip_local_mac()}:{BRIDGE_LISTEN_PORT}")
        return True
    except Exception as e:
        if not silencioso:
            print(f"[!] No se pudo abrir el puerto {BRIDGE_LISTEN_PORT}: {e}")
        return False


def obtener_ip_local_mac():
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.connect(("8.8.8.8", 80))
        ip = s.getsockname()[0]
        s.close()
        return ip
    except Exception:
        return "127.0.0.1"


# ===========================================================================
# 6. MENÚ PRINCIPAL DEL MÓDULO 15 EN medusa_station.py
# ===========================================================================
def menu_cardputer(cli):
    global CARDPUTER_HOST, _audio_out_cardputer_activo
    ctx_acumulado = ""
    validas = {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11"}
    while True:
        usb_dev = detectar_puerto_usb_cardputer() or "No conectado"
        srv_badge = f"🟢 PUERTO {BRIDGE_LISTEN_PORT}" if _servidor_activo else "🔴 APAGADO"
        spk_badge = "🟢 SPEAKER CARDPUTER ON" if _audio_out_cardputer_activo else "⚪ SOLO TEXTO"
        print("\n" + "=" * 78)
        print(f" [MÓDULO 15] 📟 CARDPUTER ORQUESTADOR & VOZ BIDIRECCIONAL ({CARDPUTER_HOST})")
        print("=" * 78)
        print(f" Puente Remoto Mac: {srv_badge} (IP Mac: {obtener_ip_local_mac()}) | Audio: {spk_badge}")
        print(f" Enlace Hardware  : Wi-Fi {CARDPUTER_HOST}:{CARDPUTER_RPC_PORT} | USB: {usb_dev}")
        print("-" * 78)
        print("  --- ATAQUES ORQUESTADOS (HARDWARE CARDPUTER + POTENCIA MAC) ---")
        print(" [1]  📡 ORQ-01: Reconocimiento Wi-Fi (wifi_scan) + Análisis táctico IA")
        print(" [2]  💥 ORQ-02: Auditoría Wi-Fi en campo (Deauth + PktMon Sniffer + IA)")
        print(" [3]  🛰️  ORQ-03: Beacon Spam / Host Sweep / Portscan desde Cardputer")
        print(" [4]  ⌨️  ORQ-04: Teclado BLE HID (hid_type) -> Inyección hacia tu Mac")
        print(" [5]  📺 ORQ-05: Auditoría Infrarroja (TV-B-Gone Universal / Códigos IR)")
        print(" [6]  🔵 ORQ-06: BLE Radar (ble_scan) + Fingerprinting IA + BLE Spam")
        print(" [7]  🛡️  ORQ-07: Telemetría Hardware & Cambio de MAC (mac_change)")
        print("  --- VOZ BIDIRECCIONAL Y CONTROL DE PERIFERIA ---")
        print(" [8]  🎙️  Grabar en Micrófono del Cardputer -> IA -> Speaker del Cardputer")
        print(" [9]  🎛️  Control Granular de Periferia (Wi-Fi / IR / BLE / GPIO / SD / Speaker)")
        print(" [10] 🔌 Configurar IP del Cardputer & Probar Enlace (hardware + ping)")
        print(" [11] 🔊 Activar/Desactivar Salida de Voz hacia el Speaker del Cardputer")
        print(" [0]  🔙 Volver al Panel Táctico")
        print("=" * 78)
        opc = cli.pedir_opcion_menu("Selecciona operación Módulo 15 [0-11]: ", validas, rango_ayuda="1-11 o 0")
        if opc == "0":
            break
        elif opc in ("1", "2", "3", "4", "5", "6", "7", "8"):
            txt, auto = orquestar_ataque(cli, opc)
            ctx_acumulado += txt
            if auto:
                return (ctx_acumulado, True)
        elif opc == "9":
            menu_periferia_cardputer(cli)
        elif opc == "10":
            nuevo = input(f"IP o hostname del Cardputer [{CARDPUTER_HOST}]: ").strip()
            if nuevo:
                CARDPUTER_HOST = nuevo
            iniciar_servidor_remoto(cli, silencioso=False)
            print(f"[📟 Hardware]: {enviar_rpc_cardputer('hardware', {})}")
        elif opc == "11":
            _audio_out_cardputer_activo = not _audio_out_cardputer_activo
            print(f"[🔊 Audio hacia Speaker Cardputer]: {'ACTIVADO 🟢' if _audio_out_cardputer_activo else 'DESACTIVADO 🔴'}")
    return (ctx_acumulado, False)
