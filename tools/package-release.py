#!/usr/bin/env python3
"""Check a release build for private data, then copy it and a manifest to the web flasher."""
import hashlib
import json
import pathlib
import re
import shutil
import sys

root = pathlib.Path(__file__).resolve().parent.parent
build, out = root / sys.argv[1], root / sys.argv[2]
info = json.loads((build / "flasher_args.json").read_text())
desc = json.loads((build / "project_description.json").read_text())
files = sorted((int(offset, 0), build / name) for offset, name in info["flash_files"].items())

# Anything that must not appear: every credential in the local dataset, and the home folder.
secrets = {"home folder path": str(pathlib.Path.home()).encode()}
header = root / "main" / "thread_dataset.h"
if header.exists():
    match = re.search(r'THREAD_DATASET_HEX\s+"([0-9a-fA-F]+)"', header.read_text())
    if not match:
        sys.exit("REFUSED: main/thread_dataset.h exists but I can't read it, so I can't scan for it")
    data, i = bytes.fromhex(match[1]), 0
    names = {2: "extended PAN ID", 3: "network name", 4: "PSKc", 5: "network key", 7: "mesh-local prefix"}
    secrets["dataset"] = data
    while i + 2 <= len(data):
        kind, length = data[i], data[i + 1]
        if kind in names:
            secrets[names[kind]] = data[i + 2:i + 2 + length]
        i += 2 + length
else:
    print("note: no main/thread_dataset.h here, so there are no local credentials to scan for")

for _, path in files:
    blob = path.read_bytes()
    for name, value in secrets.items():
        if value in blob or value.hex().encode() in blob.lower():
            sys.exit(f"REFUSED: {path.name} contains your {name}. Nothing was published.")

out.mkdir(parents=True, exist_ok=True)
for old in out.glob("*.bin"):   # a renamed file would otherwise stay public
    old.unlink()
parts = []
for offset, path in files:
    shutil.copyfile(path, out / path.name)
    blob = path.read_bytes()
    parts.append({"path": path.name, "offset": offset, "size": len(blob),
                  "sha256": hashlib.sha256(blob).hexdigest()})
settings = info["flash_settings"]
(out / "manifest.json").write_text(json.dumps({
    "version": desc["project_version"], "chip": "ESP32-C6",
    "flashMode": settings["flash_mode"], "flashFreq": settings["flash_freq"],
    "flashSize": settings["flash_size"], "parts": parts}, indent=2) + "\n")
print(f"Published {desc['project_version']} to {out.relative_to(root)}; scanned clean for: {', '.join(secrets)}")
