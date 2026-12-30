"""Build the receiver setup or USB spare inspection page.  No site settings are included."""
# SPDX-License-Identifier: GPL-3.0-only
import argparse
import base64
import hashlib
import html
import io
from pathlib import Path
import re
from urllib.request import urlopen
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parent
REVISION = "af77cb02e7e089ec0ac9258a069a8fa2457b2255"  # MeshCore.js 1.15.1
# Only browser modules, in dependency order.  Hash normalised LF and one final LF.
PINS = {
    "src/constants.js": "e163dc0769bfdbd0a3bc7c33714995655cc996773b2881d314f0a017e22feb05",
    "src/events.js": "bbae46da0ca52382b3ef06e93cce3244d76d9932cf4ee3783b0181ec22fadf1e",
    "src/buffer_reader.js": "34807e3333c6d58af415952af1fc9d559e0aa17d6e5dec79cd38a6a49d604e04",
    "src/buffer_writer.js": "f2c20b2cc0bdab111de34963ebb844cae34017c8dcb657d8936918551dad4282",
    "src/buffer_utils.js": "655c4b2e05c7b1a280ed55c9cf36c18aa7de635dcb66fee0b1ed1a7d36e579fa",
    "src/hex_util.js": "938327ad7e04d2f74aba84614218842d633fc424fb4bb5ca7cf05e2aa2548f30",
    "src/meshcore_path.js": "7c265af0b8600454b0ead1d4013a1fdd314b908dcb766ceaaa52032597e97e06",
    "src/advert.js": "0a5dadde1a897e6a5da4464237868dcabc90965e33b16ffcc8d8f37522c7dbc9",
    "src/packet.js": "ed3436db9b03077e8075d2a5b18e6d53123d32e30f60b4cfee85a6e46c498c68",
    "src/random_utils.js": "26f09dcfb09ae839d32420569ebca9a588b07d04105e2e85d7fe52d5cc1d45d8",
    "src/connection/connection.js": "07d593d4b6c9f22cf7f1ebc03dc970f5e5420f05d2816f6b247d548e0bc9a25a",
    "src/connection/web_ble_connection.js": "2132b23b5344bd67207631bab460f15efcd7c2ef13835c67f606ea7cb7c1e7ab",
    "LICENSE": "53523b0fbea19a7f23721cc02a320fc5c30c2dc99b01a86ed218be26a6034109"
}


def get_client(source, pins=PINS):
    if source:
        return {name: (source / name).read_bytes() for name in pins}
    url = "https://codeload.github.com/meshcore-dev/meshcore.js/zip/" + REVISION
    with urlopen(url, timeout=40) as req:
        data = req.read(8000001)
    if len(data) > 8000000:
        raise ValueError("Unexpected MeshCore.js archive size")
    with ZipFile(io.BytesIO(data)) as archive:
        files = {}
        for name in pins:
            info = archive.getinfo("meshcore.js-" + REVISION + "/" + name)
            if info.file_size > 500000:
                raise ValueError("Unexpected module size")
            files[name] = archive.read(info)
        return files


SERIAL_PINS = {k: v for k, v in PINS.items() if not k.endswith("web_ble_connection.js")}
SERIAL_PINS.update({
    "src/connection/serial_connection.js": "f2d344e24df4eb0a67e610ccb4d7b36a6c091d931f991d8e15dceef7770ffbf7",
    "src/connection/web_serial_connection.js": "8f5b96622f6db11ebff43993cd77a5bc1a5a8f7734939d099a69bb4f0e0f68c6",
})


def assemble(files, spare=False, nz=False):
    spare = spare or nz
    pins = SERIAL_PINS if spare else PINS
    modules = ("spare.mjs",) if spare else ("flow.mjs","radio.mjs","ui.mjs")
    if nz:
        modules += ("nz.mjs",)
    chunks = []
    for name, expected in pins.items():
        raw = files[name].replace(b"\r\n", b"\n").rstrip(b"\n") + b"\n"
        if hashlib.sha256(raw).hexdigest() != expected:
            raise ValueError("MeshCore.js version mismatch: " + name)
        if name != "LICENSE":
            chunks.append(raw.decode("utf-8"))
    chunks += [(ROOT / f).read_text(encoding="utf-8") for f in modules]
    # All pinned modules use named declarations and simple one-line imports.
    # Keep them module-scoped, with no runtime dependency on an external site.
    script = "\n".join(chunks)
    script = re.sub(r'^(?:import .+|export default \w+);[ \t]*$', '', script, flags=re.M)
    script = re.sub(r'^export ', '', script, flags=re.M)
    # MeshCore.js has a lazy npm import for Advert.isVerified.  This view
    # only uses existing contacts and never calls that optional method.
    optional = 'await import("@noble/curves/ed25519")'
    review = script.replace(optional, "", 1)
    if ".isVerified(" in script or re.search(r'</script|\bimport\s*\(|^(?:export|import)\s', review, re.I|re.M):
        raise ValueError("Review module format")
    digest = base64.b64encode(hashlib.sha256(script.encode()).digest()).decode()
    page = (ROOT / ("nz.html" if nz else "spare.html" if spare else "page.html")).read_text(encoding="utf-8")
    return (page.replace("@HASH@", digest)
            .replace("@LICENSE@", html.escape(files["LICENSE"].decode("utf-8")))
            .replace("@SCRIPT@", script))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, help="Offline MeshCore.js checkout at " + REVISION)
    target = parser.add_mutually_exclusive_group()
    target.add_argument("--nz", action="store_true", help="Build separate XIAO NZ Narrow configuration page")
    target.add_argument("--spare", action="store_true", help="Build the read-only XIAO USB companion page")
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    if args.output is None:
        args.output = Path("XIAO-NZ.html" if args.nz else "Spare-XIAO.html" if args.spare else "Receiver-Setup.html")
    result = assemble(get_client(args.source, SERIAL_PINS if args.spare or args.nz else PINS), args.spare, args.nz)
    if args.output.suffix.lower() != ".html":
        parser.error("Use a new .html output file")
    with args.output.open("x", encoding="utf-8", newline="\n") as out:
        out.write(result)
    print("Open in Chrome or Edge:", args.output.resolve())


if __name__ == "__main__":
    main()
