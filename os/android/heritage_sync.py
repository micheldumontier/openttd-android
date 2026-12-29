#!/usr/bin/env python3
"""Exchange the newest timestamped Heritage Junction save with a connected Android device."""
import argparse
import filecmp
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import tempfile
import uuid

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("direction", choices=["push", "pull", "status"], nargs="?", default="status")
parser.add_argument("--serial", help="adb device serial if more than one device is attached")
parser.add_argument("--mac", type=Path, default=Path.home() / "Documents/OpenTTD/save")
parser.add_argument("--device", default="/sdcard/Android/data/local.openttd.diorama/files/openttd/save")
args = parser.parse_args()
sdk = Path(os.environ.get("ANDROID_HOME", Path.home() / "Library/Android/sdk"))
local = Path(__file__).resolve().parents[2] / "build/droid/sdk/platform-tools/adb"
adb = [shutil.which("adb") or str(local if local.is_file() else sdk / "platform-tools/adb")]
if args.serial:
    adb.extend(["-s", args.serial])

def shell(*parts):
    return subprocess.check_output(adb + ["shell", shlex.join(parts)], text=True).strip()

def latest(files):
    return max((name for name in files if re.fullmatch(r"Heritage Junction \d{4}-\d\d-\d\d \d\d\.\d\d\.\d\d\.sav", name)), default="")

if not args.mac.is_dir():
    raise SystemExit("Select the Mac save directory with --mac")
mac = latest(f.name for f in args.mac.iterdir() if f.is_file() and not f.is_symlink())
remote = latest(shell("ls", "-1", args.device).splitlines())
print("Mac:", mac or "none", "\nAndroid:", remote or "none")
if args.direction == "status":
    raise SystemExit(0)

def run(*parts):
    subprocess.run(adb + list(parts), check=True)

upload = args.direction == "push"
name = mac if upload else remote
if not name:
    raise SystemExit("No timestamped Heritage Junction save at the source")
if name < (remote if upload else mac):
    raise SystemExit("Destination has newer progress. No files changed.")
target = args.mac / name
device = args.device.rstrip("/") + "/" + name
with tempfile.TemporaryDirectory(dir=args.mac) as tmp:
    check = Path(tmp) / "check.sav"
    if mac == remote or not upload:
        run("pull", device, str(check))
        if target.exists():
            if not filecmp.cmp(target, check, shallow=False):
                raise SystemExit("Same filename, different progress. Neither save was overwritten.")
            print("Already in sync.")
        else:
            os.link(check, target)
            print("Copied to", target)
    else:
        stage = args.device.rstrip("/") + "/.sync-" + uuid.uuid4().hex
        try:
            run("push", str(target), stage)
            run("pull", stage, str(check))
            if not filecmp.cmp(target, check, shallow=False):
                raise SystemExit("Copy did not verify")
            shell("mv", "-n", stage, device)
            if shell("sh", "-c", 'if test -e "$1"; then echo conflict; fi', "check", stage):
                raise SystemExit("Destination already exists")
            print("Copied to", device)
        finally:
            shell("rm", "-f", stage)
