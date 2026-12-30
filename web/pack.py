"""Puts the web page and built firmware together: pack.py <output folder> <build folder of firmware> <build folder of receiver>

Each part is written at its own address, never as one merged image: that would wipe
the settings stored between them."""
import json, os, pathlib, shutil, subprocess, sys

IMAGES = [
    ("tracker", "Tracker", "Sends Horus Binary v3 on two bands. GPS and settings below.", True),
    ("receiver", "Receiver (experimental)", "For a second ESP32-C5, used with WebHorus. Does not transmit.", False),
]
here = pathlib.Path(__file__).resolve().parent


def git(*args):
    return subprocess.run(["git", *args], cwd=here, capture_output=True, text=True, check=True).stdout.strip()


def pack(out, builds, version, source):
    shutil.copytree(here, out, dirs_exist_ok=True, ignore=shutil.ignore_patterns("test", "package.json", "*.py", "__pycache__"))
    images = []
    for (name, title, description, transmits), build in zip(IMAGES, builds, strict=True):
        args = json.loads((build / "flasher_args.json").read_text())
        if args["extra_esptool_args"]["chip"] != "esp32c5":
            sys.exit(f"{build} is not for the ESP32-C5")
        (out / "firmware" / name).mkdir(parents=True, exist_ok=True)
        parts = []
        for offset, file in sorted(args["flash_files"].items(), key=lambda item: int(item[0], 0)):
            path = f"firmware/{name}/{pathlib.Path(file).name}"
            shutil.copyfile(build / file, out / path)
            parts.append({"path": path, "offset": int(offset, 0)})
        images.append({"id": name, "name": title, "description": description, "transmits": transmits, "parts": parts})
    manifest = {"version": version, "chip": "ESP32-C5", "source": source, "images": images}
    (out / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")


if __name__ == "__main__":
    out, *builds = map(pathlib.Path, sys.argv[1:])
    repository = os.environ.get("GITHUB_REPOSITORY")
    source = f"https://github.com/{repository}/tree/{git('rev-parse', 'HEAD')}" if repository else None
    version = git("describe", "--always", "--tags", "--dirty")
    pack(out, builds, version, source)
    print(f"{out}: version {version}")
