"""Attach Stream to the receiver already launched by the Windows scheduled task."""
import argparse
import ast
import hashlib
import http.client
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
from tempfile import NamedTemporaryFile
import time


MODULE = "nzrt_stream_receiver.py"
HOOK = '''# NZRT combined receiver startup v1
import runpy as _stream_runpy
try:
    _stream_path = Path(__file__).with_name("nzrt_stream_receiver.py")
    _ReceiverBase = _stream_runpy.run_path(str(_stream_path))["CombinedReceiverBase"]
except Exception as _stream_error:
    print(f"Could not load Stream receiver: {_stream_error}", flush=True)
    _ReceiverBase = ThreadingHTTPServer

class Server(_ReceiverBase):'''


def replace_file(path, data):
    if path.is_file() and path.read_bytes() == data:
        return
    with NamedTemporaryFile(dir=path.parent, delete=False) as temp:
        name = Path(temp.name)
    try:
        with name.open("wb") as out:
            out.write(data)
            out.flush()
            os.fsync(out.fileno())
        os.replace(name, path)
    finally:
        name.unlink(missing_ok=True)


def install(target):
    old = target.read_bytes()
    template = Path(__file__).with_name("receiver.py")
    module = template.read_bytes()
    compile(module, str(template), "exec")
    newline = b"\r\n" if b"\r\n" in old else b"\n"
    hook = HOOK.encode().replace(b"\n", newline)
    if hook in old:
        updated = old
    else:
        tree = ast.parse(old, str(target))
        classes = [c for c in tree.body if isinstance(c, ast.ClassDef) and c.name == "Server"]
        decl = b"class Server(ThreadingHTTPServer):"
        attrs = {n.attr for c in classes for n in ast.walk(c)
                 if isinstance(n, ast.Attribute) and isinstance(n.ctx, ast.Store)}
        if (len(classes) != 1 or old.count(decl) != 1 or not {"root", "tokens"} <= attrs
                or b"# NZRT combined receiver startup" in old):
            raise ValueError(f"Unrecognized receiver layout in {target}. Original file is intact.")
        updated = old.replace(decl, hook, 1)
        compile(updated, str(target), "exec")
    if updated != old:
        digest = hashlib.sha256(old).hexdigest()[:16]
        backup = target.with_name(f"{target.name}.pre-stream-{digest}.bak")
        if backup.exists() and backup.read_bytes() != old:
            raise ValueError(f"Backup content mismatch: {backup}")
        replace_file(backup, old)
        print(f"Original receiver backed up to {backup}", flush=True)
    replace_file(target.with_name(MODULE), module)
    if target.read_bytes() != old:
        raise RuntimeError("The installed receiver changed during installation. Please rerun.")
    replace_file(target, updated)
    print(f"Combined startup installed in {target}", flush=True)


def stream_ready():
    conn = http.client.HTTPConnection("127.0.0.1", 8769, timeout=6)
    try:
        conn.request("POST", "/stream-event", body=b"")
        reply = conn.getresponse()
        if reply.status != 401 or reply.read(13) != b"unauthorized":
            raise RuntimeError("Another service answered on TCP 8769. Check the listening process.")
        return True
    except ConnectionRefusedError:
        return False
    finally:
        conn.close()


def start_for_current_session(target, root):
    if stream_ready():
        print("Stream receiver is already answering on TCP 8769.")
        return
    try:
        with socket.create_connection(("127.0.0.1", 8765), timeout=6):
            pass
    except ConnectionRefusedError:
        print("Start your existing scheduled receiver task to bring both listeners online.")
        return
    # The running receiver has already loaded its old code. Bridge this boot
    # without stopping a recording transfer. The next task launch uses both ports.
    log = target.with_name("nzrt_stream_session.log")
    with log.open("ab") as out:
        proc = subprocess.Popen(
            [sys.executable, "-u", str(target.with_name(MODULE)), "--bat-root", str(root),
             "--config", str(target.with_name("receiver_config.json"))],
            cwd=target.parent, stdin=subprocess.DEVNULL, stdout=out, stderr=subprocess.STDOUT,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    for _ in range(8):
        if stream_ready():
            print("TCP 8765 and Stream TCP 8769 are online. The current receiver stayed running.")
            return
        if proc.poll() is not None:
            break
        time.sleep(0.25)
    raise RuntimeError(f"Could not verify the Stream listener. See {log}")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--bat-root", type=Path, default=Path.home() / "Documents" / "Bat")
    p.add_argument("--start-now", action="store_true")
    args = p.parse_args()
    root = args.bat_root.resolve()
    cfg = json.loads((root / "bat_config.json").read_text(encoding="utf-8-sig"))
    target = (root / cfg["receiver"]["script"]).resolve()
    if target == Path(__file__).with_name("receiver.py").resolve():
        raise ValueError("The receiver configuration points to the standalone Stream receiver.")
    if not target.with_name("receiver_config.json").is_file():
        raise ValueError(f"Could not find receiver_config.json next to {target}")
    install(target)
    if args.start_now:
        start_for_current_session(target, root)


if __name__ == "__main__":
    try:
        main()
    except (KeyError, OSError, ValueError, RuntimeError, http.client.HTTPException) as exc:
        sys.exit(f"Receiver setup: {exc}")
