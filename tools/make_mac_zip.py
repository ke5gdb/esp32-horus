"""Packs the built WebHorus page and a start script for a Mac: make_mac_zip.py <output.zip>"""
import pathlib, sys, zipfile

root = pathlib.Path(__file__).resolve().parent.parent
site = root / "webhorus/web/src/dist"
with zipfile.ZipFile(sys.argv[1], "w", zipfile.ZIP_DEFLATED) as z:
    def add(name, data, mode=0o644):
        info = zipfile.ZipInfo("webhorus-esp32/" + name, (2026, 1, 1, 0, 0, 0))
        info.create_system = 3  # Unix, so that the modes count
        info.external_attr = (0o100000 | mode) << 16
        info.compress_type = zipfile.ZIP_DEFLATED
        z.writestr(info, data)
    for f in sorted((root / "tools/webhorus-mac").iterdir()):
        add(f.name, f.read_bytes().replace(b"\r\n", b"\n"), 0o755 if f.suffix == ".command" else 0o644)
    for f in sorted(site.rglob("*")):
        if f.is_file() and f.suffix != ".map":
            add("site/" + f.relative_to(site).as_posix(), f.read_bytes())
print(sys.argv[1], pathlib.Path(sys.argv[1]).stat().st_size // 1000000, "MB")
