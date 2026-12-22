"""Build the native decoder and the optional offline browser encoder."""
import gzip
import hashlib
from pathlib import Path
import tarfile
from urllib.request import urlopen

Import("env")

cache = Path(env.subst("$PROJECT_DIR")) / ".pio"
cache.mkdir(exist_ok=True)


def verified_archive(name, url, digest):
    path = cache / name
    if path.exists():
        data = path.read_bytes()
    else:
        with urlopen(url, timeout=60) as response:
            data = response.read()
    if hashlib.sha256(data).hexdigest() != digest:
        raise ValueError("Invalid archive checksum for " + str(path))
    if not path.exists():
        path.write_bytes(data)
    return path


def write_changed(path, data):
    if not path.exists() or path.read_bytes() != data:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)


version = "libwebp-1.6.0"
archive = verified_archive(version + ".tar.gz",
    "https://storage.googleapis.com/downloads.webmproject.org/releases/webp/libwebp-1.6.0.tar.gz",
    "e4ab7009bf0629fd11982d4c2aa83964cf244cffba7347ecd39019a9e38c4564")
root = cache / version
with tarfile.open(archive) as bundle:
    for member in bundle:
        path = Path(member.name)
        if not member.isfile() or path.parts[:2] != (version, "src") or path.suffix not in (".c", ".h"):
            continue
        if not (cache / path).resolve().is_relative_to(root.resolve()):
            raise ValueError("Invalid libwebp source path")
        write_changed(cache / path, bundle.extractfile(member).read())

env.Append(CPPPATH=[str(root)])
sources = ["+<dec/*.c>"]
for folder, names in {
    "dsp": "alpha_processing cpu dec dec_clip_tables filters lossless rescaler upsampling yuv",
    "utils": "bit_reader_utils color_cache_utils filters_utils huffman_utils palette "
             "quant_levels_dec_utils rescaler_utils random_utils thread_utils utils",
}.items():
    sources.extend("+<%s/%s.c>" % (folder, stem) for stem in names.split())
env.BuildSources("$BUILD_DIR/webp", str(root / "src"), src_filter=sources)

# Only the encoder travels to the phone. Keep gzip data in flash, outside the
# main editor response, so native WebP browsers never fetch these resources.
package = verified_archive("jsquash-webp-1.5.0.tgz",
    "https://registry.npmjs.org/@jsquash/webp/-/webp-1.5.0.tgz",
    "b543cb1fc17e99c31e992a71d70da570d1bc1871ce3a88440df067e5b2e6ee9e")
with tarfile.open(package) as bundle:
    js = bundle.extractfile("package/codec/enc/webp_enc.js").read()
    js += b"\n" + bundle.extractfile("package/meta.js").read()
    wasm = bundle.extractfile("package/codec/enc/webp_enc.wasm").read()

generated = cache / "generated"
header = []
for name, ext, data in [("WebpScript", "js", js), ("WebpWasm", "wasm", wasm)]:
    write_changed(generated / ("webp_enc." + ext), data)
    compressed = gzip.compress(data, compresslevel=9, mtime=0)
    header.append("const unsigned char %s[] PROGMEM = {\n" % name)
    for start in range(0, len(compressed), 32):
        header.append(",".join(str(c) for c in compressed[start:start+32]) + ",\n")
    header.append("};\n")
write_changed(generated / "webp_encoder.h", "".join(header).encode("ascii"))
