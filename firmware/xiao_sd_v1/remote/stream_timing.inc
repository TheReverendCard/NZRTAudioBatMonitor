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

