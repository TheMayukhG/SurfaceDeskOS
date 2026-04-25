import os
import sys
import time
import json
import threading
import winreg
import serial
import serial.tools.list_ports
import voicemeeterlib
import pystray
from PIL import Image, ImageDraw
import subprocess
import logging
import webbrowser
from flask import Flask, request, jsonify, render_template_string

# ================= Config & Globals =================
CONFIG_FILE = "mixer_config.json"
BAUD_RATE = 115200

DEFAULT_CONFIG = {
    "vm_kind": "potato",
    "startup": False,
    "com_port": "Auto",
    "hardware": {
        "hold_time": 2000,
        "fade_time": 1000,
        "tolerance": 30,
        "scroll_sens": 250
    },
    "analog": {
        "a0": {"target": "strip[7].bass", "label": "Bass", "map_func": "eq"},
        "a1": {"target": "strip[7].mid", "label": "Mid", "map_func": "eq"},
        "a2": {"target": "strip[7].treble", "label": "Treble", "map_func": "eq"},
        "a3": {"target": "strip[5].gain", "label": "MicGain", "map_func": "gain"},
        "a4": {"target": "strip[7].gain", "label": "VAIO3", "map_func": "gain"}
    },
    "touch": {
        "t1": {"target": "strip[7].A2"},
        "t2": {"target": "strip[7].A3"},
        "t3": {"target": "strip[0].B1"},
        "t4": {"target": "command.restart"}
    },
    "categories": [
        {
            "name": "Study",
            "macros": [
                {"name": "PW Live", "type": "URL", "target": "https://pw.live"},
                {"name": "ChatGPT", "type": "URL", "target": "https://chatgpt.com"}
            ]
        }
    ]
}

config = {}
state_lock = threading.Lock()
shutdown_event = threading.Event()
ser = None
vmi = None
last_raw_analog = {}
vm_state_tracker = {}

# NEW: Global state object to stream to the web UI
current_hw_state = {
    "analog": {"a0": 0, "a1": 0, "a2": 0, "a3": 0, "a4": 0},
    "digital": {"t1": 0, "t2": 0, "t3": 0, "t4": 0}
}

# ================= Helper Functions =================
def load_config():
    global config
    if os.path.exists(CONFIG_FILE):
        try:
            with open(CONFIG_FILE, "r") as f:
                config = json.load(f)
            if "macros" in config and "categories" not in config:
                config["categories"] = [{"name": "Custom", "macros": config["macros"]}]
                del config["macros"]
            for key in DEFAULT_CONFIG:
                if key not in config:
                    config[key] = DEFAULT_CONFIG[key]
        except Exception:
            config = DEFAULT_CONFIG.copy()
    else:
        config = DEFAULT_CONFIG.copy()
        save_config()

def save_config():
    with open(CONFIG_FILE, "w") as f:
        json.dump(config, f, indent=4)

def map_gain(val): return (val * 72.0 / 4095.0) - 60.0
def map_eq(val): return (val * 24.0 / 4095.0) - 12.0
MAP_FUNCS = {"gain": map_gain, "eq": map_eq}

def rgetattr(obj, attr):
    current = obj
    for part in attr.split('.'):
        if '[' in part and ']' in part:
            name, idx = part.split('[')
            idx = int(idx.rstrip(']'))
            current = getattr(current, name)[idx]
        else: current = getattr(current, part)
    return current

def rsetattr(obj, attr, val):
    pre, _, post = attr.rpartition('.')
    if not pre: setattr(obj, attr, val)
    else:
        target = rgetattr(obj, pre)
        setattr(target, post, val)

# ================= Core Hardware Logic =================
def auto_connect_serial():
    global ser
    target_port = config.get("com_port", "Auto")
    ports = [p.device for p in serial.tools.list_ports.comports()]
    ports_to_try = [target_port] if (target_port in ports and target_port != "Auto") else ports
    
    for port in ports_to_try:
        try:
            temp_ser = serial.Serial(port, BAUD_RATE, timeout=0.5)
            temp_ser.setDTR(False); temp_ser.setRTS(False); time.sleep(2.5) 
            temp_ser.reset_input_buffer() 
            connected = False
            for _ in range(3):
                temp_ser.write(b"PING\n")
                time.sleep(0.2)
                resp = temp_ser.read_all().decode('utf-8', errors='ignore')
                if "PONG" in resp: connected = True; break
            if connected:
                print(f"Connected to ESP32 on {port}")
                ser = temp_ser; sync_device(); return True
            else: temp_ser.close()
        except Exception: pass
    return False

def sync_device():
    if not ser or not ser.is_open: return
    local_epoch = int(time.mktime(time.localtime()))
    ser.write(f"TIME:{local_epoch}\n".encode())
    
    labels = [config["analog"][f"a{i}"]["label"] for i in range(5)]
    ser.write(("LBL:" + ";".join([f"{i}={lbl}" for i, lbl in enumerate(labels)]) + "\n").encode())
    
    hw = config["hardware"]
    ser.write((f"CFG:hold={int(hw['hold_time'])};fade={int(hw['fade_time'])};tol={int(hw['tolerance'])};sens={int(hw.get('scroll_sens', 250))}\n").encode())

    cats = config.get("categories", [])[:4]
    cat_names = [c["name"][:14] for c in cats]
    if cat_names:
        ser.write(("CAT:" + ";".join([f"{i}={name}" for i, name in enumerate(cat_names)]) + "\n").encode())
        time.sleep(0.1) 
        for i, cat in enumerate(cats):
            mac_names = [m["name"][:14] for m in cat.get("macros", [])[:6]]
            if mac_names:
                ser.write((f"MAC:{i}=" + "|".join(mac_names) + "\n").encode())
                time.sleep(0.05) 

def connect_vm():
    global vmi
    while not shutdown_event.is_set():
        try:
            vmi = voicemeeterlib.api(config["vm_kind"])
            vmi.login()
            print("Voicemeeter Connected")
            return
        except Exception: time.sleep(5)

def controller_loop():
    global ser
    connect_vm()
    
    while not shutdown_event.is_set():
        if not ser or not ser.is_open:
            if auto_connect_serial(): time.sleep(1) 
            else: time.sleep(3) 
            continue

        try:
            if ser.in_waiting > 0:
                raw = ser.readline().decode('utf-8', errors='ignore').strip()
                if raw.startswith("ANALOG:"):
                    parts = raw[7:].split(';')
                    for p in parts:
                        if "=" not in p: continue
                        k, v = p.split("=")
                        val_int = int(v)
                        last_raw_analog[k] = val_int 
                        current_hw_state["analog"][k] = val_int  # Update UI state
                        cfg = config["analog"].get(k)
                        if cfg and vmi:
                            try: rsetattr(vmi, cfg["target"], MAP_FUNCS.get(cfg["map_func"], map_gain)(val_int))
                            except Exception: pass
                            
                elif raw.startswith("TOUCH:"):
                    parts = raw[6:].split(';')
                    for p in parts:
                        if "=" not in p: continue
                        k, v = p.split("=")
                        if int(v) == 1:
                            target = config["touch"].get(k, {}).get("target")
                            if not target: continue
                            if target == "command.restart":
                                try: vmi.command.restart()
                                except: pass
                            else:
                                with state_lock:
                                    try:
                                        curr = rgetattr(vmi, target)
                                        rsetattr(vmi, target, not curr)
                                        vm_state_tracker[target] = not curr
                                    except: pass
                            
                            # Sync digital states to ESP32 LEDS and to the UI
                            leds = []
                            for i in range(1, 5):
                                t_target = config["touch"].get(f"t{i}", {}).get("target")
                                st = 1 if vm_state_tracker.get(t_target, False) else 0
                                leds.append(f"t{i}={st}")
                                current_hw_state["digital"][f"t{i}"] = st # Update UI state
                            ser.write(("LED:" + ";".join(leds) + "\n").encode())
                
                elif raw.startswith("CMD:"):
                    cmd = raw[4:]
                    if cmd == "sleep": os.system("rundll32.exe powrprof.dll,SetSuspendState 0,1,0")
                    elif cmd == "open_config": webbrowser.open("http://localhost:5000")
                    elif cmd.startswith("mac_"):
                        try:
                            _, cat_idx, mac_idx = cmd.split("_")
                            mac = config.get("categories", [])[int(cat_idx)].get("macros", [])[int(mac_idx)]
                            m_type, m_target = mac.get("type", "URL"), mac.get("target", "")
                            if m_type == "URL": webbrowser.open(m_target)
                            elif m_type == "App": subprocess.Popen(m_target, shell=True)
                            elif m_type == "Command": 
                                flags = subprocess.CREATE_NEW_CONSOLE if mac.get("show_cmd", False) else subprocess.subprocess.CREATE_NO_WINDOW
                                subprocess.Popen(m_target, shell=True, creationflags=flags)
                        except Exception as e: print(f"Execution Failed: {e}")

        except serial.SerialException:
            ser.close(); ser = None
        except Exception: pass
        time.sleep(0.005)

# ================= Flask Web Server =================
app = Flask(__name__)
log = logging.getLogger('werkzeug')
log.setLevel(logging.ERROR)

@app.route('/')
def index():
    try:
        with open('ui.html', 'r', encoding='utf-8') as f:
            return render_template_string(f.read())
    except FileNotFoundError:
        return "Error: ui.html not found. Please ensure it is in the same directory as this script."

@app.route('/api/config', methods=['GET'])
def get_config(): return jsonify(config)

@app.route('/api/state', methods=['GET'])
def get_hw_state(): return jsonify(current_hw_state)

@app.route('/api/save', methods=['POST'])
def save_config_api():
    global config
    new_data = request.json
    config["categories"] = new_data["categories"]
    for k, v in new_data["analog"].items():
        if k in config["analog"]:
            config["analog"][k]["label"] = v["label"]
            config["analog"][k]["target"] = v["target"]
    for k, v in new_data["touch"].items():
        if k in config["touch"]:
            config["touch"][k]["target"] = v["target"]
    config["hardware"] = new_data["hardware"]
    config["com_port"] = new_data["com_port"]
    
    save_config()
    sync_device()
    
    global ser
    if ser and ser.is_open and ser.port != config.get("com_port", "Auto") and config.get("com_port", "Auto") != "Auto":
        ser.close()
        ser = None
    return jsonify({"status": "success"})

# ================= System Tray & Boot =================
def run_flask(): app.run(port=5000, debug=False, use_reloader=False)

def quit_app(icon=None, item=None):
    shutdown_event.set(); icon.stop(); os._exit(0)

def setup_tray():
    image = Image.new('RGB', (64, 64), color=(20, 20, 20))
    d = ImageDraw.Draw(image)
    d.rectangle([16, 16, 48, 48], fill=(0, 120, 215))
    menu = pystray.Menu(
        pystray.MenuItem("Open Configuration", lambda *a: webbrowser.open("http://localhost:5000"), default=True),
        pystray.MenuItem("Exit", quit_app)
    )
    pystray.Icon("Mixer", image, "ESP32 Mixer Server", menu).run()

if __name__ == "__main__":
    load_config()
    threading.Thread(target=controller_loop, daemon=True).start()
    threading.Thread(target=run_flask, daemon=True).start()
    print("Background service started. Go to http://localhost:5000")
    setup_tray()