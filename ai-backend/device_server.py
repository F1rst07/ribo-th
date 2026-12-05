"""On-board camera and inference service.

Movement commands are written to the UNO Q monitor link for the MCU.
Detections never actuate the relays. A command is successful only after
the MCU acknowledges it.
"""
import base64
import json
import os
import socket
import subprocess
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

os.environ["RIBO_RUNTIME"] = "onnx"
os.environ["RIBO_ORT_THREADS"] = "2"
os.environ.setdefault("OPENBLAS_NUM_THREADS", "1")
os.environ.setdefault("OMP_NUM_THREADS", "1")
from server import LocalTrashDetector, MAX_IMAGE_LENGTH
from device_camera import CameraStreamer

MCU_MONITOR = ("127.0.0.1", 7500)
MOTOR_COMMANDS = {
    "CMD:MOVE:FORWARD",
    "CMD:MOVE:BACK",
    "CMD:MOVE:LEFT",
    "CMD:MOVE:RIGHT",
    "CMD:MOVE:STOP",
    "CMD:ESTOP:ACTIVE",
    "CMD:ESTOP:RESET",
    "CMD:INIT",
    "CMD:DISCONNECT",
    "CMD:MODE:AUTO",
    "CMD:MODE:MANUAL",
    "CMD:OIL:START",
    "CMD:OIL:STOP",
    "CMD:PUMP:ON",
    "CMD:PUMP:OFF",
}
_mcu_lock = threading.Lock()
_mcu_sock: socket.socket | None = None
_gps_lock = threading.Lock()
_latest_gps: dict | None = None
_latest_gps_diag: dict | None = None
_latest_ultrasonic: dict | None = None
_GPS_FIX_PATH = Path(
    os.environ.get("RIBO_GPS_FIX_PATH") or f"/tmp/ribo-gps-{os.getuid()}.json"
)


def _record_gps_line(raw_line: str) -> None:
    global _latest_gps
    line = raw_line.strip()
    if not line.startswith("GPS "):
        return
    coords = line[4:].split(",", 1)
    if len(coords) != 2:
        return
    try:
        lat = float(coords[0].strip())
        lon = float(coords[1].strip())
    except ValueError:
        return
    if not (-90.0 <= lat <= 90.0 and -180.0 <= lon <= 180.0):
        return
    if lat == 0.0 and lon == 0.0:
        return
    fix = {
        "latitude": round(lat, 6),
        "longitude": round(lon, 6),
        "observedAt": int(time.time() * 1000),
    }
    with _gps_lock:
        _latest_gps = fix
    try:
        tmp = _GPS_FIX_PATH.with_suffix(".tmp")
        tmp.write_text(json.dumps(fix), encoding="utf-8")
        tmp.replace(_GPS_FIX_PATH)
    except OSError:
        pass


def _parse_us_val(raw: str | None) -> float | None:
    if not raw:
        return None
    try:
        val = float(raw)
    except ValueError:
        return None
    return None if val < 0 else round(val, 1)


def _record_ultrasonic_line(raw_line: str) -> None:
    global _latest_ultrasonic
    parts = {}
    for item in raw_line.strip().split(" "):
        if "=" in item:
            k, v = item.split("=", 1)
            parts[k] = v
    if not any(k in parts for k in ("fl", "sl", "fr", "sr", "rl", "rr")):
        return
    reading = {
        "fl": _parse_us_val(parts.get("fl")),
        "sl": _parse_us_val(parts.get("sl")),
        "fr": _parse_us_val(parts.get("fr")),
        "sr": _parse_us_val(parts.get("sr")),
        "rl": _parse_us_val(parts.get("rl")),
        "rr": _parse_us_val(parts.get("rr")),
        "auto": parts.get("auto") == "1",
        "avoiding": parts.get("avoid") == "1",
        "plan": int(parts["plan"]) if parts.get("plan", "").lstrip("-").isdigit() else None,
        "dir": int(parts["dir"]) if parts.get("dir", "").lstrip("-").isdigit() else 0,
        "observedAt": int(time.time() * 1000),
    }
    with _gps_lock:
        _latest_ultrasonic = reading


def _record_gps_diag_line(raw_line: str) -> None:
    global _latest_gps_diag
    line = raw_line.strip()
    parts = {}
    for item in line.split(" "):
        if "=" in item:
            k, v = item.split("=", 1)
            parts[k] = v
    bytes_val = int(parts.get("bytes", 0)) if parts.get("bytes", "").isdigit() else 0
    lines_val = int(parts.get("lines", 0)) if parts.get("lines", "").isdigit() else 0
    sats_val = int(parts.get("sats", 0)) if parts.get("sats", "").isdigit() else 0
    diag = {
        "bytes": bytes_val,
        "lines": lines_val,
        "fix": parts.get("fix") == "1",
        "sats": sats_val,
        "raw": parts.get("raw", ""),
        "observedAt": int(time.time() * 1000),
    }
    with _gps_lock:
        _latest_gps_diag = diag
    if any(k in parts for k in ("fl", "sl", "fr", "sr", "rl", "rr")):
        _record_ultrasonic_line(raw_line)


def _consume_mcu_lines(buf: bytes) -> None:
    for line in buf.decode("utf-8", errors="ignore").splitlines():
        line = line.strip()
        if not line:
            continue
        if line.startswith("GPS "):
            _record_gps_line(line)
        elif line.startswith("GPS_DIAG"):
            _record_gps_diag_line(line)
        elif line.startswith("US_DIST"):
            _record_ultrasonic_line(line)


def _gps_monitor_loop() -> None:
    global _mcu_sock
    leftover = b""
    while True:
        time.sleep(0.05)
        with _mcu_lock:
            try:
                if _mcu_sock is None:
                    _mcu_sock = socket.create_connection(MCU_MONITOR, timeout=1.0)
                _mcu_sock.settimeout(0.03)
                chunk = b""
                while len(chunk) < 4096:
                    try:
                        part = _mcu_sock.recv(1024)
                    except (socket.timeout, TimeoutError):
                        break
                    if not part:
                        if not chunk:
                            raise ConnectionError("monitor closed")
                        break
                    chunk += part
                if not chunk:
                    continue
                data = leftover + chunk
                if b"\n" in data:
                    head, leftover = data.rsplit(b"\n", 1)
                    _consume_mcu_lines(head)
                else:
                    leftover = data[-256:]
            except (OSError, ConnectionError):
                leftover = b""
                if _mcu_sock is not None:
                    try:
                        _mcu_sock.close()
                    except OSError:
                        pass
                    _mcu_sock = None


def send_motor_command(command: str) -> None:
    global _mcu_sock
    line = command.strip()
    if line not in MOTOR_COMMANDS:
        raise ValueError(line)
    payload = (line + "\n").encode()
    ack = f"ACK {line}".encode()
    last_error: Exception | None = None
    with _mcu_lock:
        for _ in range(2):
            try:
                if _mcu_sock is None:
                    _mcu_sock = socket.create_connection(MCU_MONITOR, timeout=1.5)
                    _mcu_sock.settimeout(1.5)
                _mcu_sock.sendall(payload)
                buf = b""
                deadline = time.monotonic() + 1.5
                while time.monotonic() < deadline:
                    chunk = _mcu_sock.recv(256)
                    if not chunk:
                        raise ConnectionError("monitor closed")
                    buf += chunk
                    if ack in buf:
                        _consume_mcu_lines(buf)
                        return
                raise TimeoutError("no ack")
            except (OSError, TimeoutError) as error:
                last_error = error
                if _mcu_sock is not None:
                    try:
                        _mcu_sock.close()
                    except OSError:
                        pass
                    _mcu_sock = None
        raise last_error if last_error else ConnectionError("mcu")


class Handler(BaseHTTPRequestHandler):
    detector = None
    streamer = None
    latest = None
    latest_at = 0.0
    latest_ready = threading.Event()
    flags_lock = threading.Lock()
    enable_trash = True
    enable_oil = True

    def json(self, status, payload):
        body = json.dumps(payload, ensure_ascii=False).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        if status == 429:
            self.send_header("Retry-After", "1")
        self.end_headers()
        self.wfile.write(body)

    def camera_status(self):
        active = self.streamer.current_jpeg is not None and time.time() - self.streamer.last_frame_time < 3
        return {"active": active, "deviceName": self.streamer.device_name, "fps": self.streamer.fps if active else 0,
                "width": 640, "height": 480, "streamUrl": "/camera/stream"}

    def connect_wifi(self, ssid: str, password: str | None = None):
        ssid = (ssid or "").strip()
        if not ssid:
            return self.json(400, {"success": False, "error": "SSID required"})
        pwd = (password or "").strip()
        attempts = [
            ["nmcli", "device", "wifi", "connect", ssid] + (["password", pwd] if pwd else []),
            ["sudo", "-n", "nmcli", "device", "wifi", "connect", ssid] + (["password", pwd] if pwd else []),
        ]
        last = ""
        for cmd in attempts:
            try:
                proc = subprocess.run(cmd, capture_output=True, text=True, timeout=30, check=False)
                out = (proc.stdout or proc.stderr or "").strip()
                if proc.returncode == 0:
                    wlan_ip = ""
                    try:
                        ip_proc = subprocess.run(
                            ["bash", "-lc", "ip -4 -o addr show wlan0 2>/dev/null | awk '{print $4}' | cut -d/ -f1 | head -1"],
                            capture_output=True,
                            text=True,
                            timeout=5,
                            check=False,
                        )
                        wlan_ip = (ip_proc.stdout or "").strip()
                    except Exception:
                        pass
                    return self.json(200, {
                        "success": True,
                        "message": out or f"Connected to {ssid}",
                        "wlanIp": wlan_ip or None,
                    })
                last = out or f"exit {proc.returncode}"
            except Exception as error:
                last = str(error)
        return self.json(502, {"success": False, "error": last or "Wi-Fi connect failed"})

    def gps_status(self):
        with _gps_lock:
            fix = dict(_latest_gps) if _latest_gps else None
            diag = dict(_latest_gps_diag) if _latest_gps_diag else None
        if not fix:
            status = "waiting"
            if diag:
                if diag.get("bytes", 0) > 0:
                    status = "connected_no_fix"
                else:
                    status = "no_data"
            return {"status": status, "position": None, "hardware": diag}
        age_ms = int(time.time() * 1000) - fix["observedAt"]
        if age_ms > 5000:
            return {"status": "stale", "position": None, "hardware": diag}
        return {"status": "live", "position": fix, "hardware": diag}

    def ultrasonic_status(self):
        with _gps_lock:
            data = dict(_latest_ultrasonic) if _latest_ultrasonic else None
        if not data:
            return {"status": "waiting", "fl": None, "sl": None, "fr": None, "sr": None, "rl": None, "rr": None, "auto": False, "avoiding": False}
        age_ms = int(time.time() * 1000) - data["observedAt"]
        status = "stale" if age_ms > 3000 else "live"
        return {"status": status, **data}

    def do_GET(self):
        path = self.path.split("?")[0]
        if path in ("/health", "/api/health", "/api/status"):
            payload = {**self.detector.health(), "platform": "Arduino UNO Q ARM64", "runtime": "onnx",
                       "ort_threads": int(os.environ["RIBO_ORT_THREADS"]),
                       "bridge": "unavailable", "control_ready": False,
                       "control_error": "MCU control is not configured or verified",
                       "camera": self.camera_status(),
                       "gps": self.gps_status(),
                       "ultrasonic": self.ultrasonic_status()}
            if Handler.latest is not None:
                payload["last_detect_age_ms"] = round((time.monotonic() - Handler.latest_at) * 1000, 1)
            return self.json(200, payload)
        if path in ("/camera/status", "/api/camera/status"):
            return self.json(200, self.camera_status())
        if path == "/api/gps":
            return self.json(200, self.gps_status())
        if path == "/api/ultrasonic":
            return self.json(200, self.ultrasonic_status())
        if path in ("/camera/snapshot", "/api/snapshot"):
            with self.streamer.lock:
                frame = self.streamer.current_jpeg if self.camera_status()["active"] else None
            if not frame:
                return self.json(503, {"error": "No fresh camera frame"})
            self.send_response(200)
            self.send_header("Content-Type", "image/jpeg")
            self.send_header("Content-Length", str(len(frame)))
            self.end_headers()
            self.wfile.write(frame)
            return
        if path in ("/camera/stream", "/api/stream"):
            self.send_response(200)
            self.send_header("Content-Type", "multipart/x-mixed-replace; boundary=frame")
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.connection.settimeout(3)
            sequence = -1
            try:
                while True:
                    with self.streamer.frame_ready:
                        self.streamer.frame_ready.wait_for(lambda: self.streamer.frame_sequence != sequence, timeout=1)
                        if not self.camera_status()["active"]:
                            break
                        if self.streamer.frame_sequence == sequence:
                            continue
                        sequence = self.streamer.frame_sequence
                        frame = self.streamer.current_jpeg
                    self.wfile.write(b"--frame\r\nContent-Type: image/jpeg\r\nContent-Length: " + str(len(frame)).encode() + b"\r\n\r\n" + frame + b"\r\n")
                    self.wfile.flush()
            except (OSError, TimeoutError):
                pass
            return
        if path in ("/detect", "/api/detect"):
            return self.serve_latest(wait_s=0.05)
        self.json(404, {"error": "Not found"})

    def do_POST(self):
        path = self.path.split("?")[0]
        if path in ("/api/network/wifi", "/api/wifi/connect"):
            length = int(self.headers.get("Content-Length", "0") or "0")
            raw = self.rfile.read(length).decode("utf-8") if length > 0 else "{}"
            try:
                data = json.loads(raw or "{}")
            except json.JSONDecodeError:
                return self.json(400, {"success": False, "error": "Invalid JSON"})
            return self.connect_wifi(data.get("ssid", ""), data.get("password"))
        if path == "/api/command":
            length = int(self.headers.get("Content-Length", "0") or "0")
            raw = self.rfile.read(length).decode("utf-8") if length > 0 else "{}"
            try:
                data = json.loads(raw or "{}")
            except json.JSONDecodeError:
                data = {}
            command = str(data.get("command", "") or "").strip()
            if command.startswith("WIFI:CONNECT:"):
                ssid = command.split(":", 2)[-1].strip() or str(data.get("ssid", "")).strip()
                return self.connect_wifi(ssid, data.get("password"))
            if command not in MOTOR_COMMANDS:
                return self.json(501, {"success": False, "error": "This firmware drives the motor relays and the pin 8 pump"})
            try:
                send_motor_command(command)
            except (OSError, TimeoutError, ConnectionError) as error:
                print(f"[device] mcu command failed: {type(error).__name__}", flush=True)
                return self.json(503, {"success": False, "error": "MCU did not acknowledge the command"})
            return self.json(200, {"success": True, "command": command})
        if path != "/detect":
            return self.json(404, {"error": "Not found"})
        length = int(self.headers.get("Content-Length", "0") or "0")
        if length > MAX_IMAGE_LENGTH:
            return self.json(413, {"error": "Invalid image size"})
        remaining = max(0, length)
        while remaining > 0:
            chunk = self.rfile.read(min(65536, remaining))
            if not chunk:
                break
            remaining -= len(chunk)
        with Handler.flags_lock:
            Handler.enable_trash = self.headers.get("X-Enable-Trash", "1") != "0"
            Handler.enable_oil = self.headers.get("X-Enable-Oil", "1") != "0"
        return self.serve_latest(wait_s=0.55)

    def serve_latest(self, wait_s: float = 0.55):
        if Handler.latest is None or (time.monotonic() - Handler.latest_at) > 1.2:
            Handler.latest_ready.clear()
            Handler.latest_ready.wait(timeout=max(0.05, wait_s))
        if Handler.latest is None:
            return self.json(503, {"error": "Vision warming up"})
        return self.json(200, Handler.latest)


def _existing(path: Path) -> Path | None:
    return path if path.is_file() else None


def _infer_loop() -> None:
    import numpy as np

    detector = Handler.detector
    dummy = np.zeros((360, 480, 3), dtype=np.uint8)
    try:
        detector.detect_frame(dummy, enable_trash=True, enable_oil=False)
        print("[device] trash warmup done", flush=True)
    except Exception as error:
        print(f"[device] warmup skipped: {type(error).__name__}", flush=True)
    while True:
        with Handler.streamer.lock:
            frame = None if Handler.streamer.current_frame is None else Handler.streamer.current_frame.copy()
        if frame is None:
            time.sleep(0.03)
            continue
        with Handler.flags_lock:
            enable_trash = Handler.enable_trash
            enable_oil = Handler.enable_oil
        started = time.monotonic()
        try:
            result = detector.detect_frame(frame, enable_trash=enable_trash, enable_oil=enable_oil)
            Handler.latest = result
            Handler.latest_at = time.monotonic()
            Handler.latest_ready.set()
        except Exception as error:
            print(f"[device] infer loop: {type(error).__name__}", flush=True)
        # พักซีพียูระหว่างเฟรม — คงรอบ ~4.5 fps ให้จับปั๊บ/หายปั๊บเหมือนเดิม
        spent = time.monotonic() - started
        time.sleep(max(0.04, 0.22 - spent))


if __name__ == "__main__":
    root = Path(__file__).resolve().parent.parent / "models"
    Handler.detector = LocalTrashDetector(
        _existing(root / "trash_new.onnx"),
        oil_model_path=_existing(root / "oil_best.onnx"),
        secondary_model_path=None,
        oil_fallback_path=None,
        confidence=0.40,
        oil_confidence=0.42,
        image_size=320,
        hold_timeout=0.32,
        max_targets=1,
        max_oil_targets=5,
        oil_hold_timeout=0.32,
        confirmation_hits=1,
        oil_confirmation_hits=1,
        parallel_inference=False,
    )
    if Handler.detector.oil_model is None:
        print("[device] oil model not loaded — trash-only until a new oil set is installed", flush=True)
    Handler.streamer = CameraStreamer()
    Handler.streamer.start()
    threading.Thread(target=_infer_loop, name="ribo-infer", daemon=True).start()
    threading.Thread(target=_gps_monitor_loop, name="ribo-gps", daemon=True).start()
    ThreadingHTTPServer(("127.0.0.1", int(os.environ.get("RIBO_AI_PORT", "8000"))), Handler).serve_forever()
