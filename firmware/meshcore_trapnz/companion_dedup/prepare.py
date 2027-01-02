#!/usr/bin/env python3
"""Opt-in companion-v1.19.0 overlay; no flashing, no gateway changes.
Run --self-test for portable cache tests; --check to validate a pristine
upstream checkout; default applies only the two verified companion files.
"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile

HEADER = "#pragma once\n#include <stdint.h>\n#include <stddef.h>\n#include <string.h>\n\n// Deliberately separate from MeshCore's routing/ACK duplicate cache.\ntemplate <size_t N, uint32_t WindowMs = 600000>\nclass RecentTextPackets {\n  struct Entry { uint8_t key[8]; uint32_t at; };\n  Entry entries_[N]{};\n  size_t next_ = 0, count_ = 0;\npublic:\n  bool contains(const uint8_t key[8], uint32_t now) const {\n    for (size_t i = 0; i < count_; ++i)\n      if (uint32_t(now - entries_[i].at) < WindowMs &&\n          memcmp(entries_[i].key, key, 8) == 0) return true;\n    return false;\n  }\n  void remember(const uint8_t key[8], uint32_t now) {\n    if (contains(key, now)) return;\n    memcpy(entries_[next_].key, key, 8);\n    entries_[next_].at = now;\n    next_ = (next_ + 1) % N;\n    if (count_ < N) ++count_;\n  }\n};\n"
TEST = "#include \"RecentTextPackets.h\"\n#include <cassert>\n#include <cstdio>\nint main() {\n  RecentTextPackets<3, 100> cache;\n  uint8_t a[8]={1}, b[8]={2}, c[8]={3}, d[8]={4};\n  assert(!cache.contains(a,0));\n  cache.remember(a,0);\n  assert(cache.contains(a,1));\n  assert(!cache.contains(b,1));\n  cache.remember(a,50); // repeated copy doesn't extend the suppression window\n  assert(!cache.contains(a,100));\n  cache.remember(b,101); cache.remember(c,102); cache.remember(d,103);\n  assert(!cache.contains(a,103));\n  assert(cache.contains(b,103));\n  RecentTextPackets<2,100> wrap;\n  wrap.remember(a,0xfffffff0u);\n  assert(wrap.contains(a,0x10u));\n  assert(!wrap.contains(a,0x80u));\n  std::puts(\"Recent text cache tests passed\");\n}\n"
PATCHES = {
    "MyMesh.h": ("28694b8c1ea124d9b318b4fa1b8707c881d502b5", json.loads("[{\"old\":\"#include \\\"DataStore.h\\\"\",\"new\":\"#include \\\"DataStore.h\\\"\\n#include \\\"RecentTextPackets.h\\\"\",\"scope\":null},{\"old\":\"  void addToOfflineQueue(const uint8_t frame[], int len);\",\"new\":\"  bool addToOfflineQueue(const uint8_t frame[], int len, const uint8_t* text_hash = nullptr);\\n  bool seenTextPacket(const uint8_t hash[8]) const;\",\"scope\":null},{\"old\":\"    uint8_t buf[MAX_FRAME_SIZE];\",\"new\":\"    uint8_t buf[MAX_FRAME_SIZE];\\n    bool has_text_hash;\\n    uint8_t text_hash[8];\",\"scope\":null},{\"old\":\"  Frame offline_queue[OFFLINE_QUEUE_SIZE];\",\"new\":\"  Frame offline_queue[OFFLINE_QUEUE_SIZE];\\n  RecentTextPackets<256> delivered_text_;\",\"scope\":null}]")),
    "MyMesh.cpp": ("2ca0c97c5fb7d1fa0c0956380a481b845735b845", json.loads("[{\"old\":\"void MyMesh::addToOfflineQueue(const uint8_t frame[], int len) {\",\"new\":\"bool MyMesh::seenTextPacket(const uint8_t hash[8]) const {\\n  if (delivered_text_.contains(hash, millis())) return true;\\n  for (int i = 0; i < offline_queue_len; ++i) {\\n    if (offline_queue[i].has_text_hash && memcmp(offline_queue[i].text_hash, hash, 8) == 0)\\n      return true;\\n  }\\n  return false;\\n}\\n\\nbool MyMesh::addToOfflineQueue(const uint8_t frame[], int len, const uint8_t* text_hash) {\\n  auto save = [&](Frame& dst) {\\n    dst.len = len;\\n    memcpy(dst.buf, frame, len);\\n    dst.has_text_hash = text_hash != nullptr;\\n    if (text_hash) memcpy(dst.text_hash, text_hash, 8);\\n  };\",\"scope\":null},{\"old\":\"        offline_queue[offline_queue_len - 1].len = len;\\n        memcpy(offline_queue[offline_queue_len - 1].buf, frame, len);\\n        return;\",\"new\":\"        save(offline_queue[offline_queue_len - 1]);\\n        return true;\",\"scope\":null},{\"old\":\"    MESH_DEBUG_PRINTLN(\\\"INFO: no channel messages to remove from queue.\\\");\\n  } else {\\n    offline_queue[offline_queue_len].len = len;\\n    memcpy(offline_queue[offline_queue_len].buf, frame, len);\\n    offline_queue_len++;\\n  }\\n}\",\"new\":\"    MESH_DEBUG_PRINTLN(\\\"INFO: no channel messages to remove from queue.\\\");\\n    return false;\\n  } else {\\n    save(offline_queue[offline_queue_len]);\\n    offline_queue_len++;\\n    return true;\\n  }\\n}\",\"scope\":null},{\"old\":\"    memcpy(frame, offline_queue[0].buf, len);\\n\\n    offline_queue_len--;\",\"new\":\"    memcpy(frame, offline_queue[0].buf, len);\\n    if (offline_queue[0].has_text_hash) delivered_text_.remember(offline_queue[0].text_hash, millis());\\n\\n    offline_queue_len--;\",\"scope\":null},{\"old\":\"                          uint32_t sender_timestamp, const uint8_t *extra, int extra_len, const char *text) {\\n  int i = 0;\",\"new\":\"                          uint32_t sender_timestamp, const uint8_t *extra, int extra_len, const char *text) {\\n  uint8_t text_hash[8];\\n  const bool track = txt_type == TXT_TYPE_PLAIN;\\n  if (track) {\\n    static_assert(MAX_HASH_SIZE == 8, \\\"packet hash size changed\\\");\\n    pkt->calculatePacketHash(text_hash);\\n    if (seenTextPacket(text_hash)) return;\\n  }\\n  int i = 0;\",\"scope\":null},{\"old\":\"  i += tlen;\\n  addToOfflineQueue(out_frame, i);\\n\\n  if (_serial->isConnected()) {\",\"new\":\"  i += tlen;\\n  if (!addToOfflineQueue(out_frame, i, track ? text_hash : nullptr) && track) return;\\n\\n  if (_serial->isConnected()) {\",\"scope\":\"queueMessage\"},{\"old\":\"                                  const char *text) {\\n  int i = 0;\",\"new\":\"                                  const char *text) {\\n  uint8_t text_hash[8];\\n  static_assert(MAX_HASH_SIZE == 8, \\\"packet hash size changed\\\");\\n  pkt->calculatePacketHash(text_hash);\\n  if (seenTextPacket(text_hash)) return;\\n  int i = 0;\",\"scope\":null},{\"old\":\"  i += tlen;\\n  addToOfflineQueue(out_frame, i);\\n\\n  if (_serial->isConnected()) {\",\"new\":\"  i += tlen;\\n  if (!addToOfflineQueue(out_frame, i, text_hash)) return;\\n\\n  if (_serial->isConnected()) {\",\"scope\":\"onChannelMessageRecv\"}]")),
}

def blob_sha(data):
    return hashlib.sha1(f"blob {len(data)}\0".encode() + data).hexdigest()

def patch_text(text, changes):
    for change in changes:
        start, end = 0, len(text)
        if change["scope"]:
            start = text.index("void MyMesh::" + change["scope"] + "(")
            end = text.index("\n}\n", start) + 3
        part = text[start:end]
        if part.count(change["old"]) != 1:
            raise ValueError("Ambiguous or missing source anchor: " + change["old"][:80])
        text = text[:start] + part.replace(change["old"], change["new"], 1) + text[end:]
    return text

def self_test():
    with tempfile.TemporaryDirectory() as tmp:
        d = Path(tmp)
        (d / "RecentTextPackets.h").write_text(HEADER, encoding="utf-8")
        (d / "test.cpp").write_text(TEST, encoding="utf-8")
        subprocess.run(["c++", "-std=c++11", "-Wall", "-Wextra", "-Werror",
                        "-pedantic", "-fsanitize=undefined", str(d/"test.cpp"),
                        "-o", str(d/"test")], check=True)
        subprocess.run([str(d/"test")], check=True)

def apply(root, check):
    d = root / "examples" / "companion_radio"
    new_header = d / "RecentTextPackets.h"
    if new_header.exists():
        raise ValueError("Use a fresh checkout; overlay already present")
    outputs = {}
    # Validate every source before any writes. Git blobs pin exact upstream content.
    for name, (expected, changes) in PATCHES.items():
        raw = (d / name).read_bytes()
        # Allow CRLF working tree conversion of the exact LF source.
        lf = raw.replace(b"\r\n", b"\n")
        if blob_sha(lf) != expected:
            raise ValueError(f"{name}: expected pristine companion-v1.19.0")
        outputs[name] = patch_text(lf.decode("utf-8"), changes)
    if check:
        print("Verified exact companion-v1.19.0 sources and all patch anchors")
        return
    for name, content in outputs.items():
        (d / name).write_bytes(content.encode("utf-8"))
    new_header.write_bytes(HEADER.encode("utf-8"))
    print("Companion-only duplicate-delivery overlay installed; no devices touched")

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("root", type=Path, nargs="?")
    p.add_argument("--check", action="store_true")
    p.add_argument("--self-test", action="store_true")
    a = p.parse_args()
    if a.self_test:
        self_test()
    if a.root:
        apply(a.root, a.check)
    elif not a.self_test:
        p.error("provide a pristine checkout or --self-test")

if __name__ == "__main__":
    main()
