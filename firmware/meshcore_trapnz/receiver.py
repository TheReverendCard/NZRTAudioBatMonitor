# SPDX-License-Identifier: GPL-3.0-only
"""Local TN1 HTTPS sink. Keep the directory private and stop serving before rotate or rollback."""
import argparse
import datetime as dt
import hashlib
import hmac
import ipaddress
import json
import os
from pathlib import Path
import re
import secrets
import sqlite3
import ssl
from contextlib import closing
from http.server import BaseHTTPRequestHandler, HTTPServer


def local_address(host):
    ip = ipaddress.IPv4Address(host)
    if not (ip.is_private or ip.is_loopback) or ip.is_unspecified or ip.is_reserved:
        raise ValueError("Choose a specific local IPv4 address")
    return ip


def private_write(path, data):
    with os.fdopen(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL |
                           getattr(os, "O_BINARY", 0), 0o600), "wb") as f:
        f.write(data)
        f.flush()
        os.fsync(f.fileno())


def issue_tls(root, host):
    """Create a unique CA for just this server. Do not retain the CA signing key."""
    from cryptography import x509
    from cryptography.hazmat.primitives import hashes, serialization as ser
    from cryptography.hazmat.primitives.asymmetric import ec

    ip = local_address(host)
    now = dt.datetime.now(dt.timezone.utc)
    ca_key, key = (ec.generate_private_key(ec.SECP256R1()) for _ in range(2))
    issuer = x509.Name([x509.NameAttribute(x509.NameOID.COMMON_NAME, "TN1 local CA")])
    name = x509.Name([x509.NameAttribute(x509.NameOID.COMMON_NAME, str(ip))])

    def certificate(subject, public_key, ca):
        return (x509.CertificateBuilder().subject_name(subject).issuer_name(issuer)
                .public_key(public_key).serial_number(x509.random_serial_number())
                .not_valid_before(now - dt.timedelta(days=1))
                .not_valid_after(now + dt.timedelta(days=1825 if ca else 1095))
                .add_extension(x509.BasicConstraints(ca, 0 if ca else None), critical=True)
                .add_extension(x509.KeyUsage(not ca, False, False, False, False, ca, ca,
                                              False, False), critical=True)
                .add_extension(x509.SubjectKeyIdentifier.from_public_key(public_key), False)
                .add_extension(x509.AuthorityKeyIdentifier.from_issuer_public_key(
                    ca_key.public_key()), False))

    ca = certificate(issuer, ca_key.public_key(), True).sign(ca_key, hashes.SHA256())
    # Include both forms for IP verification by desktop TLS and older ESP32 clients.
    server = (certificate(name, key.public_key(), False)
              .add_extension(x509.SubjectAlternativeName(
                  [x509.IPAddress(ip), x509.DNSName(str(ip))]), False)
              .add_extension(x509.ExtendedKeyUsage([x509.ExtendedKeyUsageOID.SERVER_AUTH]), False)
              .sign(ca_key, hashes.SHA256()))
    root.mkdir(mode=0o700, parents=True, exist_ok=False)
    for filename, data in {
        "ca.pem": ca.public_bytes(ser.Encoding.PEM),
        "server.pem": server.public_bytes(ser.Encoding.PEM),
        "server.key": key.private_bytes(ser.Encoding.PEM, ser.PrivateFormat.PKCS8,
                                        ser.NoEncryption()),
    }.items():
        private_write(root / filename, data)


def setup(root, host):
    issue_tls(root, host)
    private_write(root / "token.txt", secrets.token_hex(32).encode("ascii"))


def read_token(root):
    token = (root / "token.txt").read_bytes()
    if not re.fullmatch(b"[0-9a-f]{64}", token):
        raise ValueError("Invalid receiver token file")
    return token


def exclusive_receiver(root):
    # Hold an OS-backed lock for the lifetime of serve, rotate or rollback.
    # Use a separate empty file so read-only event listing remains available.
    lock = sqlite3.connect(root / ".receiver.lock", timeout=0, check_same_thread=False)
    try:
        lock.execute("BEGIN EXCLUSIVE")
    except sqlite3.Error as exc:
        lock.close()
        raise ValueError("Stop the receiver before changing its certificates") from exc
    return lock


def tls_history(root):
    try:
        names = json.loads((root / "active-tls.json").read_bytes())
    except FileNotFoundError:
        return ["."]
    if (not isinstance(names, list) or names[:1] != ["."] or
            any(not isinstance(name, str) or not re.fullmatch(r"tls-[0-9a-f]{16}", name)
                or (root / name).is_symlink() for name in names[1:])):
        raise ValueError("Invalid TLS history")
    return names


def active_tls(root):
    """Directory containing the active ca.pem, server.pem and server.key."""
    root = Path(root)
    return root / tls_history(root)[-1]


def tls_context(folder):
    tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    tls.minimum_version = ssl.TLSVersion.TLSv1_2
    tls.load_cert_chain(folder / "server.pem", folder / "server.key")
    return tls


def change_tls(root, host=None):
    """Offline rotation. Without a host restore the preceding certificate set."""
    with closing(exclusive_receiver(root)):
        read_token(root)
        names = tls_history(root)
        if host is None:
            if len(names) == 1:
                raise ValueError("No prior certificates to restore")
            names.pop()
        else:
            names.append("tls-" + secrets.token_hex(8))
            issue_tls(root / names[-1], host)
        target = root / names[-1]
        tls_context(target)
        ssl.create_default_context(cafile=str(target / "ca.pem"))
        tmp = root / (".active-" + secrets.token_hex(8))
        private_write(tmp, json.dumps(names).encode("ascii"))
        os.replace(tmp, root / "active-tls.json")
        return target


def unique_keys(pairs):
    obj = dict(pairs)
    if len(obj) != len(pairs):
        raise ValueError
    return obj


def validate(body):
    """Accept the non-bait subset of BridgeCore.h payload()."""
    obj = json.loads(body.decode("ascii"), object_pairs_hook=unique_keys)
    required = {"sensor_id", "date", "sequence", "network", "event"}
    if not isinstance(obj, dict) or not required <= obj.keys() <= required | {"status", "battery_voltage"}:
        raise ValueError
    sensor, seq, date = obj["sensor_id"], obj["sequence"], obj["date"]
    if not re.fullmatch(r"[a-zA-Z0-9_.-]{1,48}", sensor) or obj["network"] != "MeshCore":
        raise ValueError
    if type(seq) is not int or not 1 <= seq <= 4294967295:
        raise ValueError
    stamp = dt.datetime.strptime(date, "%Y-%m-%dT%H:%M:%SZ")
    if not 2024 <= stamp.year <= 2037 or stamp.isoformat() + "Z" != date:
        raise ValueError
    event = obj["event"]
    if event not in ("Set", "Sprung", "Heartbeat", "Vibration"):
        raise ValueError
    if event in ("Set", "Sprung") and obj.get("status") != event:
        raise ValueError
    if "status" in obj and (event == "Vibration" or obj["status"] not in ("Set", "Sprung")):
        raise ValueError
    if "battery_voltage" in obj:
        v = obj["battery_voltage"]
        if type(v) not in (float, int) or not 1 <= v <= 6 or round(v, 3) != v:
            raise ValueError
    return sensor, seq, date


def persist(database, sensor, seq, date, body):
    # Compare original bytes. This gateway retries the identical wire representation.
    with closing(sqlite3.connect(database, timeout=3)) as db:
        db.execute("PRAGMA synchronous=FULL")
        with db:
            db.execute("BEGIN IMMEDIATE")
            prev = db.execute("SELECT body FROM events WHERE sensor_id=? AND sequence=?",
                              (sensor, seq)).fetchone()
            if prev is None:
                db.execute("INSERT INTO events(sensor_id,sequence,date,body) VALUES(?,?,?,?)",
                           (sensor, seq, date, body))
                status = 201
            else:
                status = 200 if prev[0] == body else 409
        return status  # SQLite transaction has committed before the receipt is sent.


def probe_proof(token, nonce, ca_pem, host, port):
    """Bind the proof to the active trust anchor and actual listening address."""
    canonical = ca_pem.replace(b"\r\n", b"\n").rstrip(b"\n") + b"\n"
    digest = hashlib.sha256(canonical).hexdigest().encode("ascii")
    message = (b"D5-01-r4 receiver " + nonce + b" " + digest + b" " +
               f"{host}:{port}".encode("ascii"))
    return hmac.new(token, message, "sha256").hexdigest().encode("ascii")


class EventHandler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass  # Never log user-controlled request text, headers or credentials.

    def reply(self, status, data=b""):
        self.send_response(status)
        self.send_header("Content-Type", "text/plain")
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(data)

    def do_POST(self):
        # Consume bounded bodies before replying to prevent a TCP reset on close.
        lengths = self.headers.get_all("Content-Length", [])
        if ("Transfer-Encoding" in self.headers or len(lengths) != 1 or
                not re.fullmatch("[0-9]{1,3}", lengths[0])):
            return self.reply(400)
        size = int(lengths[0])
        body = self.rfile.read(size)
        if len(body) != size:
            return self.reply(400)
        if not 0 < size <= 512:
            return self.reply(413)
        if self.path == "/mesh-check":
            if self.headers.get_all("Content-Type") != ["text/plain"]:
                return self.reply(415)
            if "Authorization" in self.headers or not re.fullmatch(rb"[0-9a-f]{32}", body):
                return self.reply(400)
            proof = probe_proof(self.server.token, body, self.server.ca_pem,
                                *self.server.server_address)
            return self.reply(200, proof)
        if self.path != "/mesh-event":
            return self.reply(404)
        auth = self.headers.get_all("Authorization", [])
        if len(auth) != 1 or not secrets.compare_digest(auth[0].encode(), self.server.auth):
            return self.reply(401)
        if len(self.headers.get_all("Content-Type", [])) != 1 or self.headers.get_content_type() != "application/json":
            return self.reply(415)
        try:
            sensor, seq, date = validate(body)
        except (ValueError, TypeError):
            return self.reply(400)
        try:
            status = persist(self.server.database, sensor, seq, date, body)
        except sqlite3.Error:
            return self.reply(503)
        if status == 409:
            return self.reply(409)
        self.reply(status, f"STORED {sensor} {seq}".encode("ascii"))


class Receiver(HTTPServer):
    """One gateway at a time. Keep the listener on a trusted, firewalled LAN."""
    def __init__(self, root, host, port=8771):
        ip = local_address(host)
        self.lock = exclusive_receiver(root)
        try:
            self.load_receiver(root)
            super().__init__((str(ip), port), EventHandler)
        except BaseException:
            self.lock.close()
            raise

    def load_receiver(self, root):
        self.token = read_token(root)
        self.auth = b"Bearer " + self.token
        folder = active_tls(root)
        self.tls = tls_context(folder)
        self.ca_pem = (folder / "ca.pem").read_bytes()
        self.database = root / "events.sqlite3"
        with closing(sqlite3.connect(self.database)) as db:
            db.execute("PRAGMA journal_mode=DELETE")
            db.execute("PRAGMA synchronous=FULL")
            db.execute("""CREATE TABLE IF NOT EXISTS events(
               sensor_id TEXT NOT NULL, sequence INTEGER NOT NULL, date TEXT NOT NULL,
               body BLOB NOT NULL, received_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,
               PRIMARY KEY(sensor_id,sequence))""")

    def server_close(self):
        try:
            super().server_close()
        finally:
            self.lock.close()

    def get_request(self):
        sock, addr = super().get_request()
        sock.settimeout(6)
        return self.tls.wrap_socket(sock, server_side=True), addr

    def handle_error(self, request, client_address):
        # A sender can disconnect after commit. Its next identical retry is safe.
        pass


def list_events(root):
    """Print one JSON event per line in arrival order without opening any secrets."""
    uri = (root / "events.sqlite3").resolve().as_uri() + "?mode=ro"
    with closing(sqlite3.connect(uri, uri=True)) as db:
        for (body,) in db.execute("SELECT body FROM events ORDER BY rowid"):
            print(json.dumps(json.loads(body), allow_nan=False))


def main(argv=None):
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("action", choices=["setup", "serve", "list", "rotate", "rollback"])
    cli.add_argument("--dir", type=Path, required=True, help="Private, new directory for setup")
    cli.add_argument("--host", help="Stable LAN IPv4 address for setup, serve and rotate")
    cli.add_argument("--port", type=int, default=8771)
    args = cli.parse_args(argv)
    if args.action == "list":
        try:
            return list_events(args.dir)
        except sqlite3.Error:
            cli.error("Cannot read events.sqlite3. Check the directory and start the receiver first.")
    if args.action != "rollback" and not args.host:
        cli.error("--host is required for setup, serve and rotate")
    if args.action in ("rotate", "rollback"):
        try:
            active = change_tls(args.dir, args.host if args.action == "rotate" else None)
        except (OSError, sqlite3.Error, ValueError) as exc:
            cli.error(str(exc))
        print(f"Active CA is {active / 'ca.pem'}. Restart using its matching address.")
        return
    if args.action == "setup":
        setup(args.dir, args.host)
        print("Created private receiver files. Share only ca.pem and token.txt with your gateway.")
    else:
        with Receiver(args.dir, args.host, args.port) as server:
            print("Listening for gateway events. Press Ctrl+C to stop.", flush=True)
            try:
                server.serve_forever()
            except KeyboardInterrupt:
                pass


if __name__ == "__main__":
    main()
