"""Prepare (never flash) a library-v1 LittleFS image from a legacy device backup."""

import argparse
import hashlib
import json
from pathlib import Path
import re
from littlefs import LittleFS, UserContext
import struct
import zlib



def files(fs):
    result = {}
    for directory, _, names in fs.walk("/"):
        for name in names:
            path = directory.rstrip("/") + "/" + name
            with fs.open(path, "rb") as stream:
                result[path] = hashlib.sha256(stream.read()).hexdigest()
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("backup", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    flash = args.backup.read_bytes()
    if len(flash) != 0x1000000 or args.output.exists():
        parser.error("Expected a full 16 MiB backup and a new output filename.")
    blank = flash == b"\xff" * len(flash)
    if not blank:
        table = flash[0x8000:0x9000]
        entries = {}
        for i in range(0, len(table), 32):
            if table[i:i+2] == b"\xeb\xeb":
                if hashlib.md5(table[:i]).digest() != table[i+16:i+32]:
                    raise ValueError("Partition table checksum mismatch")
                break
            magic, typ, sub, start, size, name, flags = struct.unpack_from("<HBBII16sI", table, i)
            if magic != 0x50aa or flags:
                raise ValueError("Unsupported partition table")
            entries[name.rstrip(b"\0")] = (typ, sub, start, size)
        else:
            raise ValueError("Partition table checksum missing")
        if entries.get(b"spiffs") != (1, 0x82, 0xc90000, 0x360000):
            parser.error("Only build-24-compatible legacy layouts can be migrated.")
    web = Path(__file__).resolve().parents[1] / "web"
    html = (web / "media-editor.js").read_text(encoding="utf-8-sig")
    pins = json.loads(re.search(r"const pinterestTemplates = (\[.*?\n\]);", html, re.S)[1])
    legacy = flash[0xc90000:0xff0000]
    context = UserContext(buffer=bytearray(legacy + b"\xff" * (0xbe0000 - len(legacy))))
    config = dict(context=context, mount=False, block_size=4096, read_size=128,
                  prog_size=128, cache_size=512, lookahead_size=128, block_count=0)
    if legacy == b"\xff" * len(legacy):
        LittleFS(**{**config, "block_count": len(legacy) // 4096}).format()
    fs = LittleFS(**config)
    fs.mount()  # Explicit mount: an unreadable backup must never be reformatted.
    original = files(fs)
    if fs.block_count != len(legacy) // 4096:
        raise ValueError("Unexpected legacy filesystem size")
    fs.fs_grow(0xbe0000 // 4096)
    fs.makedirs("/media", exist_ok=True)
    expected = original.copy()
    for name in ("ota-url.txt", "ota-ca.pem"):
        provision = web.parent / "firmware" / "data" / name
        if provision.is_file() and "/" + name not in original:
            data = provision.read_bytes()
            with fs.open("/" + name, "xb") as out:
                out.write(data)
            expected["/" + name] = hashlib.sha256(data).hexdigest()
    library = []
    for pin in pins:
        key = pin["source"].rstrip("/").split("/")[-1]
        studio = {"pin": key, "kind": pin["kind"], "name": pin["name"]}
        item = {"libraryKey": key, "studio": studio, "statusText": ""}
        assets = {pin["pinMedia"]}
        if pin["kind"] == "animation":
            item["preset"] = key
            assets = {pin["poster"], f"media/pin-{key}.m1v"}
            studio["mediaType"] = pin.get("mediaType", "video" if pin["video"] else "gif")
        for name in assets:
            data = (web / name).read_bytes()
            if name.endswith(".m1v"):
                data = b"DHZV" + struct.pack("<I", len(data)) + zlib.compress(data, 9)
            with fs.open("/" + name, "xb") as out:
                out.write(data)
            expected["/" + name] = hashlib.sha256(data).hexdigest()
        library.append(item)
    defaults = Path(__file__).with_name("library-defaults.json")
    library.extend(json.loads(defaults.read_text(encoding="utf-8")))
    data = json.dumps(library, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
    with fs.open("/library.json", "xb") as out:
        out.write(data)
    expected["/library.json"] = hashlib.sha256(data).hexdigest()
    fs.unmount()
    check = LittleFS(**config)
    check.mount()
    if check.block_count != 0xbe0000 // 4096 or files(check) != expected:
        raise ValueError("Round-trip file verification failed")
    print("Free bytes:", (check.block_count - check.used_block_count) * 4096)
    check.unmount()
    with args.output.open("xb") as out:
        out.write(context.buffer)
    print(f"Verified {len(original)} original files and {len(library)} library entries.")
    print("Backup SHA-256:", hashlib.sha256(flash).hexdigest())
    print("LittleFS SHA-256:", hashlib.sha256(context.buffer).hexdigest())


if __name__ == "__main__":
    main()
