# ------------------------------------------------------------------------------
#  presets_sync.py - WLED-Presets beim Flashen automatisch mitnehmen
#
#  Einbinden in platformio_override.ini (im eigenen env):
#    extra_scripts = ${scripts_defaults.extra_scripts}
#                    post:pio-scripts/presets_sync.py
#    custom_wled_host = 192.168.2.199
#
#  Ablauf bei "Upload":
#   1. VOR dem Flashen: presets.json vom ESP holen und im Projekt unter presets/presets.json sichern
#      (nur echte Presets; leere Dateien oder versehentlich hochgeladene Konfigurationen werden ignoriert).
#   2. NACH dem Flashen: warten, bis der ESP wieder erreichbar ist. Fehlen dort gueltige Presets
#      (z.B. nach dem Loeschen des Flash oder bei einem neuen Geraet), wird presets/presets.json hochgeladen.
#      Gibt es keine Sicherung, wird eine ungueltige presets.json auf dem ESP entfernt (keine falschen Presets).
#  Ohne custom_wled_host passiert nichts. Fehler hier brechen den Upload nie ab.
# ------------------------------------------------------------------------------
Import("env")

import json
import os
import time
import urllib.request
import urllib.error

HOST = env.GetProjectOption("custom_wled_host", "").strip()
LOCAL_DIR = os.path.join(env.subst("$PROJECT_DIR"), "presets")
LOCAL_FILE = os.path.join(LOCAL_DIR, "presets.json")


def log(msg):
    print("[Presets] " + msg)


def http_get(path, timeout=4):
    with urllib.request.urlopen("http://%s%s" % (HOST, path), timeout=timeout) as r:
        return r.read()


def parse_presets(raw):
    """Gibt das Preset-Objekt zurueck, wenn raw eine echte WLED-Preset-Datei ist, sonst None."""
    try:
        data = json.loads(raw.decode("utf-8"))
    except Exception:
        return None
    if not isinstance(data, dict):
        return None
    # Konfigurationsdatei (cfg.json) statt Presets?  -> hat Schluessel wie "rev", "hw", "nw"
    if any(k in data for k in ("rev", "hw", "nw", "ap", "light")):
        return None
    # Preset-Dateien haben nur numerische Schluessel ("0" ist der leere Platzhalter)
    if not all(str(k).isdigit() for k in data.keys()):
        return None
    return data


def count_presets(data):
    return sum(1 for k, v in data.items() if k != "0" and isinstance(v, dict) and v)


def backup_from_device(source, target, env):
    if not HOST:
        return
    try:
        raw = http_get("/presets.json")
    except urllib.error.HTTPError as e:
        log("ESP hat keine presets.json (HTTP %d) - nichts zu sichern" % e.code)
        return
    except Exception as e:
        log("ESP %s nicht erreichbar (%s) - Sicherung uebersprungen" % (HOST, e))
        return
    data = parse_presets(raw)
    if data is None:
        log("presets.json auf dem ESP ist ungueltig (keine Presets) - Sicherung uebersprungen")
        return
    n = count_presets(data)
    if n == 0:
        log("keine Presets auf dem ESP - Sicherung uebersprungen")
        return
    os.makedirs(LOCAL_DIR, exist_ok=True)
    old = None
    if os.path.exists(LOCAL_FILE):
        with open(LOCAL_FILE, "rb") as f:
            old = f.read()
    if old == raw:
        log("%d Presets gesichert (unveraendert)" % n)
        return
    with open(LOCAL_FILE, "wb") as f:
        f.write(raw)
    log("%d Presets vom ESP gesichert -> presets/presets.json" % n)


def wait_for_device(seconds=90):
    end = time.time() + seconds
    while time.time() < end:
        try:
            http_get("/json/info", timeout=3)
            return True
        except Exception:
            time.sleep(3)
    return False


def upload_presets(raw):
    boundary = "----wledpresets%d" % int(time.time())
    body = (
        ("--%s\r\nContent-Disposition: form-data; name=\"data\"; filename=\"/presets.json\"\r\n"
         "Content-Type: application/json\r\n\r\n" % boundary).encode("utf-8")
        + raw + ("\r\n--%s--\r\n" % boundary).encode("utf-8")
    )
    req = urllib.request.Request("http://%s/upload" % HOST, data=body, method="POST",
                                 headers={"Content-Type": "multipart/form-data; boundary=" + boundary})
    with urllib.request.urlopen(req, timeout=15) as r:
        return r.status


def restore_to_device(source, target, env):
    if not HOST:
        return
    log("warte auf den ESP (%s) ..." % HOST)
    time.sleep(5)
    if not wait_for_device():
        log("ESP nach dem Flashen nicht erreichbar - Presets nicht geprueft")
        return
    try:
        raw = http_get("/presets.json")
        status = parse_presets(raw)
        missing = False
    except urllib.error.HTTPError:
        raw, status, missing = None, None, True
    except Exception as e:
        log("Pruefung fehlgeschlagen (%s)" % e)
        return

    if status is not None and count_presets(status) > 0:
        log("%d Presets auf dem ESP vorhanden - nichts zu tun" % count_presets(status))
        return

    local = None
    if os.path.exists(LOCAL_FILE):
        with open(LOCAL_FILE, "rb") as f:
            local = f.read()
        if parse_presets(local) is None or count_presets(parse_presets(local)) == 0:
            log("presets/presets.json ist ungueltig oder leer - wird nicht hochgeladen")
            local = None

    if local is not None:
        try:
            code = upload_presets(local)
            log("%d Presets aus presets/presets.json auf den ESP uebertragen (HTTP %d)"
                % (count_presets(parse_presets(local)), code))
        except Exception as e:
            log("Upload der Presets fehlgeschlagen (%s)" % e)
        return

    if not missing and status is None:
        # ungueltige Datei (z.B. versehentlich hochgeladene Konfiguration) entfernen
        try:
            http_get("/edit?func=delete&path=/presets.json")
            log("ungueltige presets.json auf dem ESP entfernt")
        except Exception as e:
            log("ungueltige presets.json konnte nicht entfernt werden (%s)" % e)
    else:
        log("keine Presets vorhanden und keine Sicherung - nichts zu tun")


if HOST:
    env.AddPreAction("upload", backup_from_device)
    env.AddPostAction("upload", restore_to_device)
