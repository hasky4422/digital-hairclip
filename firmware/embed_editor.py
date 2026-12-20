from pathlib import Path
import hashlib
import json
import os
import re
import subprocess

Import("env")

# __FILE__ appears in framework diagnostics inside the distributed app.
# Keep developer home paths out of public releases, including Windows builds.
home = str(Path.home())
for prefix in {home, Path.home().as_posix()}:
    env.AppendUnique(CCFLAGS=["-fmacro-prefix-map=" + prefix + "=."])

editor = Path(env.subst("$PROJECT_DIR")).parent / "web" / "index.html"
build = Path(env.subst("$PROJECT_DIR")) / ".pio" / "generated"
build.mkdir(parents=True, exist_ok=True)
header = build / "embedded_editor.h"
html = editor.read_text(encoding="utf-8-sig")
# Inline the editor modules to avoid extra Wi-Fi round trips on the ESP32.
for script in ("media-editor.js", "settings.js", "feeds.js"):
    marker = f'<script src="{script}"></script>'
    if html.count(marker) != 1:
        raise ValueError(f"Missing editor module {script}")
    html = html.replace(marker, "<script>\n" + (editor.parent / script).read_text(encoding="utf-8") + "</script>")
delimiter = "HairClipEditor"
if f'){delimiter}"' in html:
    raise ValueError("The editor contains the embedded string delimiter.")
parts = [f'const char EmbeddedEditor[] PROGMEM = R"{delimiter}({html}){delimiter}";\n']
media_types = {".jpg": "image/jpeg", ".gif": "image/gif", ".mp4": "video/mp4", ".m1v": "video/mpeg"}
# The media library is seeded once over USB. OTA contains only code and the editor.
routes = sorted(set(re.findall(r'media/pin-[0-9]+\.(?:jpg|gif|mp4)', html)))
routes += sorted({str(Path(route).with_suffix(".m1v")).replace("\\", "/")
                  for route in routes if route.endswith((".gif", ".mp4"))})
decoder = (editor.parent / "gif-decoder.js").read_text(encoding="utf-8")
parts.append(f'const char GifDecoder[] PROGMEM = R"{delimiter}({decoder}){delimiter}";\n')
parts.append("struct EditorAsset { const char* path; const char* mime; };\nconst EditorAsset EditorAssets[] = {\n")
for route in routes:
    parts.append(f'{{"/{route}", "{media_types[Path(route).suffix]}"}},\n')
parts.append("};\n")
preview_js = (editor.parent / "mpeg-preview.js").read_text(encoding="utf-8")
parts.append(f'const char MpegPreview[] PROGMEM = R"{delimiter}({preview_js}){delimiter}";\n')
encoder_js = (editor.parent / "mpeg-encoder.js").read_text(encoding="utf-8")
parts.append(f'const char MpegEncoder[] PROGMEM = R"{delimiter}({encoder_js}){delimiter}";\n')
parts.append("struct PresetPair { const char* movie; const char* preview; const char* movieMd5; const char* previewMd5; };\n")
parts.append("const PresetPair PresetPairs[] = {\n")
for route in routes:
    if not route.endswith((".mp4", ".gif")):
        continue
    source = editor.parent / route
    movie = source.with_suffix(".m1v")
    if movie.exists() and source.exists():
        digests = [hashlib.md5(p.read_bytes()).hexdigest() for p in (movie, source)]
        parts.append(f'{{"/media/{movie.name}", "/{route}", "{digests[0]}", "{digests[1]}"}},\n')
parts.append("};\n")
encoded = "".join(parts).encode("utf-8")
if not header.exists() or header.read_bytes() != encoded:
    header.write_bytes(encoded)
env.AppendUnique(CPPPATH=[str(build)])


def record_image(source, target, env):
    image = Path(str(target[0]))
    defines = dict(item for item in env["CPPDEFINES"] if isinstance(item, (tuple, list)) and len(item) == 2)
    metadata = {"build": int(defines["HAIRCLIP_BUILD"]),
                "sha256": hashlib.sha256(image.read_bytes()).hexdigest()}
    image.with_suffix(".build.json").write_text(json.dumps(metadata), encoding="utf-8")


env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", record_image)


def verify_usb_layout(source, target, env):
    port = env.subst("$UPLOAD_PORT")
    if not port:
        raise ValueError("Specify the COM port of the hairclip.")
    package = Path(env.PioPlatform().get_package_dir("tool-esptool"))
    tool = package / ("esptool.exe" if os.name == "nt" else "esptool")
    table = Path(env.subst("$BUILD_DIR")) / "partitions.bin"
    subprocess.run([str(tool), "--chip", "esp32s3", "--port", port,
                    "verify-flash", "0x8000", str(table)], check=True)


env.AddPreAction("upload", verify_usb_layout)
