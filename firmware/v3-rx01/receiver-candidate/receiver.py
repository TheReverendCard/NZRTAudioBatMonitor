"""Acknowledged Stream field receiver, alongside the existing SD/RT service."""
import argparse
import hashlib
import hmac
import json
import os
import re
import socket
import struct
import threading
import uuid
import zlib
from datetime import datetime, timezone
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from tempfile import NamedTemporaryFile

IDENTITY = re.compile(r"([0-9a-f]{12})-([0-9A-F]{8})-([1-9][0-9]{0,9})")
KINDS = {"event", "test", "pulse"}
RATE = 192000
MAX_WAV = 768044
MODEL = "f9f857b24d21666831e3d5eaa145904003fc2cb0a93a64e59d0f68f4eb69588e"


def publish(path, data):
    if path.exists():
        if path.read_bytes() != data:
            raise FileExistsError(path)
        return
    with NamedTemporaryFile(dir=path.parent, delete=False) as f:
        tmp = Path(f.name)
        try:
            f.write(data)
            f.flush()
            os.fsync(f.fileno())
        except BaseException:
            f.close()
            tmp.unlink(missing_ok=True)
            raise
    try:
        if tmp.read_bytes() != data:
            raise OSError("readback mismatch")
        os.replace(tmp, path)
    finally:
        tmp.unlink(missing_ok=True)


def as_json(obj):
    return (json.dumps(obj, sort_keys=True, indent=2) + "\n").encode()


def parse_meta(headers):
    ident = headers["X-Event-ID"] or ""
    match = IDENTITY.fullmatch(ident)
    if not match or headers["X-Model"] != MODEL:
        raise ValueError("identity")
    up = int(headers["X-Uptime-Ms"])
    pre = int(headers["X-Pre-Samples"])
    score = int(headers["X-Score"])
    kind = headers["X-Kind"]
    source = headers["X-Clock"]
    utc = int(headers["X-Trigger-UTC-Ms"])
    if (not 0 <= up < 2**53 or kind not in KINDS or not 0 <= pre <= 48128
            or pre % 512 or not -2**31 <= score < 2**31):
        raise ValueError("trigger metadata")
    if (source == "UNSYNCED" and utc == 0):
        timing = None
    elif source in {"WIFI_NTP", "LORA_OTD"} and 1735689600000 <= utc < 4102444800000:
        timing = dict(trigger_utc_ms=utc, clock=source,
                      estimated_clip_start_utc_us=utc*1000-round(pre*1000000/RATE) if pre else None)
    else:
        raise ValueError("clock")
    firmware = headers.get("X-Firmware", "XIAO-STREAM-03")
    if firmware not in {"XIAO-STREAM-03", "XIAO-STREAM-04"}:
        raise ValueError("firmware")
    meta = dict(schema="xiao-stream-03", event_id=ident, device=match[1], boot=match[2],
                sequence=int(match[3]), kind=kind, trigger_uptime_ms=up, pre_samples=pre,
                score_acc=score, threshold=1404, model_sha256=MODEL, sample_rate=RATE, firmware=firmware,
                label="equipment_test" if kind == "test" else "unreviewed")
    if kind == "pulse":
        meta.update(threshold=702, trigger_rule="pulse_train_v1", required_onsets=3,
                    release_frames=8, window_frames=187)
    return ident, meta, timing


def validate_wav(data):
    n = len(data)-44
    header = struct.pack("<4sI4s4sIHHIIHH4sI", b"RIFF", n+36, b"WAVE", b"fmt ", 16, 1, 1,
                         RATE, RATE*2, 2, 16, b"data", n)
    if n != MAX_WAV-44 or data[:44] != header:
        raise ValueError("WAV format")


def receive_pass(self):
    if not any(hmac.compare_digest(self.headers.get("Authorization","").encode(), b"Bearer "+t)
               for t in self.server.tokens):
        return self.reply(401,"unauthorized")
    try:
        self.connection.settimeout(20)
        device=self.headers.get("X-Device","")
        segment=self.headers.get("X-Segment","")
        m=re.fullmatch(r"([0-9A-F]{8})_([0-9]{1,16})_pre([0-9]{1,5})_(pass|test)\.wav",segment)
        if not re.fullmatch(r"[0-9a-f]{12}",device) or not m:
            raise ValueError("segment identity")
        boot,up,pre,kind=m.groups()
        n=int(self.headers["Content-Length"])
        if n<=44 or n>5760044 or (n-44)%1024 or int(pre)>48128 or int(pre)%512 or int(pre)*2>n-44:
            raise ValueError("segment length")
        utc=int(self.headers.get("X-Segment-UTC-Ms","0"))
        clock=self.headers.get("X-Clock","UNSYNCED")
        if not ((clock=="UNSYNCED" and utc==0) or (clock in ("WIFI_NTP","LORA_OTD") and 1735689600000<=utc<4102444800000)):
            raise ValueError("segment clock")
        data=self.rfile.read(n)
        crc=f"{zlib.crc32(data):08x}"
        expected=struct.pack("<4sI4s4sIHHIIHH4sI",b"RIFF",n-8,b"WAVE",b"fmt ",16,1,1,192000,384000,2,16,b"data",n-44)
        if len(data)!=n or data[:44]!=expected or crc!=self.headers.get("X-WAV-CRC32"):
            raise ValueError("segment integrity")
        folder=self.server.root/device/boot/"Passes"
        path=folder/segment
        with self.server.commit_lock:
            folder.mkdir(parents=True,exist_ok=True)
            publish(path,data)
            publish(path.with_suffix(".wav.json"),as_json(dict(device=device,boot=boot,segment=segment,kind=kind,
                segment_uptime_ms=int(up),pre_samples=int(pre),samples=(n-44)//2,bytes=n,
                sha256=hashlib.sha256(data).hexdigest(),wav_crc32=crc)))
            timing=path.with_suffix(".time.json")
            if utc and not timing.exists():
                publish(timing,as_json(dict(clock=clock,segment_utc_ms=utc,estimated_start_utc_us=utc*1000-round(int(pre)*1000000/192000))))
        return self.reply(200,f"OK {device} {segment} {n} {crc}")
    except FileExistsError:
        return self.reply(409,"segment conflict")
    except (TypeError,ValueError):
        return self.reply(400,"invalid segment")
    except OSError:
        return self.reply(503,"segment transfer incomplete")


def health_route(handler):
    if not any(hmac.compare_digest(handler.headers.get("Authorization", "").encode(), b"Bearer "+token)
               for token in handler.server.tokens):
        return handler.reply(401, "unauthorized")
    try:
        handler.connection.settimeout(20)
        device = handler.headers.get("X-Device", "")
        if not re.fullmatch("[0-9a-f]{12}", device):
            raise ValueError("device")
        control = handler.server.root / device / "HealthRequests"
        length = int(handler.headers.get("Content-Length", ""))
        if handler.path == "/stream-health-request":
            if length != 0:
                raise ValueError("poll length")
            with handler.server.commit_lock:
                for p in sorted(control.glob("*.pending")):
                    if re.fullmatch("[0-9a-f]{32}", p.stem) and not p.with_suffix(".done").exists():
                        return handler.reply(200, "HEALTH "+p.stem)
            return handler.reply(200, "NONE")
        boot = handler.headers.get("X-Boot", "")
        digest = handler.headers.get("X-Health-SHA256", "")
        request = handler.headers.get("X-Health-Request", "")
        if (not re.fullmatch("[0-9A-F]{8}", boot) or not re.fullmatch("[0-9a-f]{64}", digest)
                or not 0 < length <= 1048576 or (request and not re.fullmatch("[0-9a-f]{32}", request))):
            raise ValueError("snapshot headers")
        data = handler.rfile.read(length)
        if len(data) != length or hashlib.sha256(data).hexdigest()!=digest:
            raise ValueError("snapshot checksum")
        # The recorder deliberately inserts blank lines between complete checkpoints.
        rows = [row for row in data.splitlines() if row.strip()]
        if not rows or not all(re.fullmatch(rb"(?:-?[0-9]{1,20},){24}END", row) for row in rows):
            raise ValueError("checkpoint format")
        uptime = int(rows[-1].split(b",",1)[0])
        if uptime < 0:
            raise ValueError("checkpoint time")
        folder = handler.server.root / device / boot / "Health"
        receipt = dict(device=device, boot=boot, sha256=digest, bytes=length,
                       checkpoints=len(rows), last_uptime_ms=uptime)
        with handler.server.commit_lock:
            if request and not (control/(request+".pending")).is_file():
                raise ValueError("unknown request")
            folder.mkdir(parents=True, exist_ok=True)
            publish(folder/f"{uptime}.csv", data)
            publish(folder/f"{uptime}.json", as_json(receipt))
            if request:
                publish(control/(request+".done"), as_json(receipt))
        return handler.reply(200, f"OK {device} {boot} {length} {digest}")
    except FileExistsError:
        return handler.reply(409, "conflicting health snapshot")
    except (ValueError, TypeError):
        return handler.reply(422, "invalid health request or snapshot")
    except OSError:
        return handler.reply(503, "health transfer incomplete")


class Receiver(BaseHTTPRequestHandler):
    def reply(self, code, body):
        body = body.encode()
        self.send_response(code)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if self.path != "/stream-upload-timing":
            return self.reply(404, "unknown route")
        if not any(hmac.compare_digest(self.headers.get("Authorization", "").encode(), b"Bearer "+t)
                   for t in self.server.tokens):
            return self.reply(401, "unauthorized")
        device = self.headers.get("X-Device", "")
        if not re.fullmatch(r"[0-9a-f]{12}", device):
            return self.reply(422, "invalid device")
        control = self.server.root / "UploadTiming"
        try:
            mode = (control / (device+".mode")).read_bytes()
        except FileNotFoundError:
            return self.reply(404, "no override")
        except OSError:
            return self.reply(503, "control unavailable")
        if mode not in (b"morning", b"near-event"):
            return self.reply(422, "invalid mode")
        applied = self.headers.get("X-Upload-Applied", "")
        if applied in ("morning", "near-event"):
            try:
                with self.server.commit_lock:
                    import tempfile
                    with tempfile.NamedTemporaryFile(dir=control, delete=False) as temp:
                        tmp = Path(temp.name)
                        temp.write(as_json(dict(mode=applied, desired=mode.decode(),
                                                checked_utc=datetime.now(timezone.utc).isoformat())))
                    try:
                        os.replace(tmp, control / (device+".applied.json"))
                    finally:
                        tmp.unlink(missing_ok=True)
            except OSError:
                # Receipt is diagnostic; a held file must not block the desired mode.
                pass
        return self.reply(200, mode.decode())

    def do_POST(self):
        if self.path in ("/stream-health", "/stream-health-request"):
            return health_route(self)
        if self.path == "/stream-pass":
            return receive_pass(self)
        if self.path not in ("/stream-event", "/stream-clip"):
            return self.reply(404, "unknown route")
        if not any(hmac.compare_digest(self.headers.get("Authorization","").encode(), b"Bearer "+t)
                   for t in self.server.tokens):
            return self.reply(401, "unauthorized")
        try:
            self.connection.settimeout(12)
            ident, meta, timing = parse_meta(self.headers)
            n = int(self.headers["Content-Length"])
            is_clip = self.path == "/stream-clip"
            if n != (MAX_WAV if is_clip else 0):
                raise ValueError("length")
            data = self.rfile.read(n)
            crc = f"{zlib.crc32(data):08x}"
            if is_clip:
                if len(data) != n or crc != self.headers["X-WAV-CRC32"] or not meta["pre_samples"]:
                    raise ValueError("clip integrity")
                validate_wav(data)
                pulse_evidence = self.headers.get("X-Pulse-Evidence")
                if pulse_evidence not in (None, "train-v1"):
                    raise ValueError("pulse evidence")
            folder = self.server.root / meta["device"] / meta["boot"]
            with self.server.commit_lock:
                folder.mkdir(parents=True, exist_ok=True)
                base = folder / ident
                publish(base.with_suffix(".event.json"), as_json(meta))
                # Keep first valid clock mapping; later retries can supply a first fix.
                if timing and not base.with_suffix(".time.json").exists():
                    publish(base.with_suffix(".time.json"), as_json(timing))
                receipt = base.with_suffix(".received.json")
                if not receipt.exists():
                    publish(receipt, as_json(dict(first_received_utc=datetime.now(timezone.utc).isoformat())))
                    print(f"{meta['kind']} {ident} score={meta['score_acc']} trigger_utc_ms={timing and timing['trigger_utc_ms']}", flush=True)
                if is_clip:
                    publish(base.with_suffix(".wav"), data)
                    if pulse_evidence == "train-v1" or meta["kind"] == "pulse":
                        publish(base.with_suffix(".pulse.json"), as_json(dict(trigger_rule="pulse_train_v1",
                                supported=True, required_onsets=3, score_floor=702, release_frames=8, window_frames=187)))
                    publish(base.with_suffix(".wav.json"), as_json(dict(wav_crc32=crc, sha256=hashlib.sha256(data).hexdigest(), bytes=n)))
            return self.reply(200, "OK "+ident+(" "+crc if is_clip else ""))
        except (ValueError, TypeError, KeyError, OverflowError):
            return self.reply(422, "invalid metadata or payload")
        except FileExistsError:
            return self.reply(409, "conflicting event or audio")
        except OSError:
            return self.reply(503, "transfer or storage failure")


class StreamHTTPServer(ThreadingHTTPServer):
    # Windows SO_REUSEADDR can allow two listeners to take each other's requests.
    if os.name == "nt":
        allow_reuse_address = False

        def server_bind(self):
            self.socket.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
            super().server_bind()


def server(address, root, tokens):
    if not tokens or any(not isinstance(t,str) or not t.strip() for t in tokens):
        raise ValueError("receiver tokens required")
    srv = StreamHTTPServer(address, Receiver)
    srv.tokens = [t.encode() for t in tokens]
    srv.root = Path(root) / "Stream"
    srv.commit_lock = threading.Lock()
    return srv


class CombinedReceiverBase(ThreadingHTTPServer):
    """Keep the original SD/RT handler and host the Stream listener in its process."""
    legacy_port = 8765
    stream_port = 8769
    stream_retry_seconds = 15
    _stream_thread = None

    def service_actions(self):
        super().service_actions()
        if self.server_port == self.legacy_port and self._stream_thread is None:
            self._stream_stop = threading.Event()
            self._stream_thread = threading.Thread(target=self._serve_stream,
                                                   name="Stream receiver", daemon=True)
            self._stream_thread.start()

    def _serve_stream(self):
        address = (self.server_address[0], self.stream_port)
        reported_failure = False
        while not self._stream_stop.is_set():
            try:
                with server(address, self.root, self.tokens) as stream:
                    stream.timeout = 0.25
                    print(f"Stream receiver ready on TCP {stream.server_port}. Archive: {stream.root}", flush=True)
                    reported_failure = False
                    while not self._stream_stop.is_set():
                        stream.handle_request()
            except OSError as exc:
                if not reported_failure:
                    print(f"Stream TCP {self.stream_port}: {exc}. Retrying in {self.stream_retry_seconds}s.", flush=True)
                    reported_failure = True
                self._stream_stop.wait(self.stream_retry_seconds)

    def server_close(self):
        if self._stream_thread is not None:
            self._stream_stop.set()
            self._stream_thread.join()
        super().server_close()


def settings(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--bat-root", type=Path, default=Path.home()/"Documents"/"Bat")
    p.add_argument("--config", type=Path, help="existing receiver_config.json")
    p.add_argument("--root", type=Path, help="WiFi_Backup directory")
    p.add_argument("--port",type=int,default=8769)
    p.add_argument("--queue-health", metavar="DEVICE", help="Queue a health snapshot for the next Wi-Fi check-in and exit")
    args = p.parse_args()
    cfg_file = args.bat_root/"bat_config.json"
    cfg = settings(cfg_file).get("receiver", {}) if cfg_file.is_file() else {}
    backup = args.root or Path(cfg.get("backup_root") or "WiFi_Backup")
    if args.queue_health:
        if not re.fullmatch("[0-9a-f]{12}", args.queue_health):
            p.error("Expected a lowercase 12-digit hex device ID")
        folder = args.bat_root / backup / "Stream" / args.queue_health / "HealthRequests"
        folder.mkdir(parents=True, exist_ok=True)
        request = uuid.uuid4().hex
        publish(folder/(request+".pending"), b"")
        print("Queued health snapshot", request, "for", args.queue_health)
        return
    config = args.config or (args.bat_root / (cfg.get("script") or "receiver.py")).with_name("receiver_config.json")
    private = settings(config)
    with server(("",args.port), args.bat_root/backup, [private["token"], *private.get("additional_tokens",[])]) as srv:
        print(f"Stream receiver ready on TCP {args.port}. Archive: {srv.root}",flush=True)
        srv.serve_forever()


if __name__ == "__main__":
    main()
