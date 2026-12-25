#!/usr/bin/env python3
"""Refuse to publish a folder that holds this network's credentials, a home path, or firmware that
doesn't match its manifest."""
import hashlib
import json
import pathlib
import re
import sys

root, site = pathlib.Path(__file__).resolve().parent.parent, pathlib.Path(sys.argv[1])
secrets = {"home folder path": str(pathlib.Path.home()).encode()}
header = root / "main" / "thread_dataset.h"
if header.exists():
    match = re.search(r'THREAD_DATASET_HEX\s+"([0-9a-fA-F]+)"', header.read_text())
    if not match:
        sys.exit("REFUSED: can't read main/thread_dataset.h, so I can't scan for it")
    data, i = bytes.fromhex(match[1]), 0
    names = {2: "extended PAN ID", 3: "network name", 4: "PSKc", 5: "network key", 7: "mesh-local prefix"}
    while i + 2 <= len(data):
        if data[i] in names:
            secrets[names[data[i]]] = data[i + 2:i + 2 + data[i + 1]]
        i += 2 + data[i + 1]
    if "network key" not in secrets:
        sys.exit("REFUSED: no network key found in main/thread_dataset.h, so the scan would be empty")
else:
    print("note: no main/thread_dataset.h here, so there are no local credentials to scan for")

files = [p for p in site.rglob("*") if p.is_file()]
for path in files:
    blob = path.read_bytes()
    for name, value in secrets.items():
        if value in blob or value.hex().encode() in blob.lower():
            sys.exit(f"REFUSED: {path.relative_to(site)} contains your {name}. Nothing was published.")

manifest = json.loads((site / "firmware" / "manifest.json").read_text())
for part in manifest["parts"]:
    if hashlib.sha256((site / "firmware" / part["path"]).read_bytes()).hexdigest() != part["sha256"]:
        sys.exit(f"REFUSED: firmware/{part['path']} doesn't match its manifest")
print(f"{len(files)} files scanned clean for: {', '.join(secrets)}. Firmware {manifest['version']} matches its manifest.")
