"""build_release.py - build the files of a release into build\\release\\.

Usage (from the repository root):  py tools\\build_release.py [--allow-dirty]

Builds the firmware extension, the setup program for current Windows and
everything for Windows XP, runs the XP image check and the shim's test
against its reference model, and collects:
  usb2lt48_setup.exe      setup for current Windows
  usb2lt48_setup_xp.exe   the same, built for Windows XP SP3 and later
  usb2lt48_tools.zip      usb2lpt_probe, usb2lt48_run with usb2lt48.dll and
                          lt48_extract (the XP builds, which run on every
                          version, also under Wine), and usb2lt48.hex, the
                          firmware extension the LT48 server on Linux loads
  SHA256SUMS.txt
Refuses to run with uncommitted changes, so that the version in the files
names a commit; --allow-dirty is for trying it out. Nothing is uploaded.
"""
import hashlib
import os
import re
import shutil
import subprocess
import sys
import zipfile

OUT = os.path.join("build", "release")
BUILDS = [
    ["tools\\build_firmware.cmd"],
    ["tools\\build_setup.cmd"],
    ["tools\\build_xp.cmd"],            # ends with tools\check_xp.py
]
FILES = [
    ("build\\usb2lt48_setup.exe", "usb2lt48_setup.exe"),
    ("build\\xp\\usb2lt48_setup.exe", "usb2lt48_setup_xp.exe"),
]
TOOLS = ["build\\xp\\usb2lpt_probe.exe", "build\\xp\\usb2lt48_run.exe", "build\\xp\\usb2lt48.dll",
         "build\\xp\\lt48_extract.exe", "build\\usb2lt48.hex", "LICENSE"]


def run(command):
    print(">", " ".join(command), flush=True)
    done = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
    if done.returncode != 0:
        print(done.stdout)
        sys.exit("%s failed (exit code %d)" % (command[-1], done.returncode))
    return done.stdout


def main(argv):
    if argv[1:] not in ([], ["--allow-dirty"]):
        sys.exit(__doc__)
    if run(["git", "status", "--porcelain"]).strip() and not argv[1:]:
        sys.exit("There are uncommitted changes: commit them first (or --allow-dirty to try it out).")
    for command in BUILDS:
        run(["cmd", "/c"] + command)
    print(run(["build\\test_shim.exe"]).strip().splitlines()[-1])

    shutil.rmtree(OUT, ignore_errors=True)
    os.makedirs(OUT)
    names = [name for _, name in FILES]
    for source, name in FILES:
        shutil.copy2(source, os.path.join(OUT, name))
    with zipfile.ZipFile(os.path.join(OUT, "usb2lt48_tools.zip"), "w", zipfile.ZIP_DEFLATED) as z:
        for path in TOOLS:
            name = os.path.basename(path)
            z.write(path, "LICENSE.txt" if name == "LICENSE" else name)
    names.append("usb2lt48_tools.zip")
    with open(os.path.join(OUT, "SHA256SUMS.txt"), "w", newline="\n") as sums:
        for name in names:
            with open(os.path.join(OUT, name), "rb") as f:
                sums.write("%s  %s\n" % (hashlib.sha256(f.read()).hexdigest(), name))
    with open("build\\shim\\u48_version.h") as f:
        print("%s: version %s" % (OUT, re.search(r'U48_VER_FULL "(.*)"', f.read()).group(1)))


if __name__ == "__main__":
    main(sys.argv)
