#!/usr/bin/env python3
"""Host helper for the real A4000: deploy to PI0: and drive tfpi-mcp over SSH.

Works when the `amiga` MCP server is disconnected; every call goes through
`ssh mirek@a314.local tfpi-mcp call <tool> '<json>'`.

  amiga.py deploy <local-dir> <share-subdir>   copy a tree to PI0:<subdir>
  amiga.py install <dist-dir>                  Execute Install from PI0:evg, then
                                               check the SYS: copies by size
  amiga.py run "<AmigaDOS command>" [-t SEC]   run, print output, exit rc
  amiga.py serial [--tail N]                   tail of the serial log
  amiga.py mem <addr> <len> [-w 1|2|4]         memory read (force)
  amiga.py status | agent-start [--readonly] | agent-stop | reboot
  amiga.py call <tool> '<json>'                raw tool call
"""
import argparse
import json
import os
import shlex
import subprocess
import time
import sys

PI = "mirek@192.168.100.60"  # the TF Pi (a314.local by mDNS, which drops out at times)
SHARE = "/home/mirek/a314shared"
SSH = ["ssh", "-o", "BatchMode=yes", "-o", "ConnectTimeout=8", PI]


def call(tool, args=None, timeout=120):
    cmd = SSH + ["tfpi-mcp call %s %s" % (tool, shlex.quote(json.dumps(args or {})))]
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
    out = r.stdout.strip()
    try:
        return json.loads(out)
    except ValueError:
        return {"error": (out + r.stderr).strip()}


def deploy(local, subdir):
    dest = "%s/%s" % (SHARE, subdir.strip("/"))
    subprocess.run(SSH + ["mkdir -p %s" % shlex.quote(dest)], check=True)
    subprocess.run(["scp", "-q", "-r", "-o", "BatchMode=yes"] +
                   ["%s/%s" % (local.rstrip("/"), "."), "%s:%s/" % (PI, dest)],
                   check=True)
    # sync: the Pi shares the Amiga's power socket; a hard power cycle right
    # after a deploy otherwise loses the new files from the SD write cache
    subprocess.run(SSH + ["chmod -R a+rwX %s && sync" % shlex.quote(dest)], check=True)
    print("deployed %s -> PI0:%s" % (local, subdir))


# installed path on the Amiga -> path inside the dist tree
INSTALLED = {
    "SYS:Libs/Picasso96/Evergreen.chip": "Libs/Picasso96/Evergreen.chip",
    "SYS:Libs/Picasso96/Prometheus.card": "Libs/Picasso96/Prometheus.card",
    "SYS:Libs/prometheus.library": "Libs/prometheus.library",
}


def amiga_size(path):
    out = call("amiga_run", {"command": 'List %s LFORMAT "%%l"' % path, "timeout": 20}).get("output", "")
    return int(out.split()[0]) if out.split() and out.split()[0].isdigit() else -1


def install(local):
    """Execute Install onto SYS: from a fresh directory on PI0:, then check
    the SYS: copies by size. PI0: served stale contents for files overwritten
    under the same name (2026-12-18, three builds in a row), so every install
    reads from a new name, which is removed afterwards."""
    stage = ".install-%d" % int(time.time())
    deploy(local, stage)
    try:
        res = call("amiga_run", {"command": "Execute Install", "cwd": "PI0:" + stage,
                                 "timeout": 60}, timeout=120)
        if "error" in res or res.get("rc"):
            print(res.get("output", "") + res.get("error", ""))
            return 20
        bad = 0
        for dest, rel in INSTALLED.items():
            want = os.path.getsize(os.path.join(local, rel))
            got = amiga_size(dest)
            print("%-40s %s (%d bytes)" % (dest, "ok" if got == want else "WRONG, has %d" % got, want))
            bad += got != want
        # the size cannot tell two builds of the same length apart: compare
        # the version string too (Version FILE reads the file, not the
        # library in memory)
        want_ver = ""
        with open(os.path.join(local, INSTALLED["SYS:Libs/Picasso96/Evergreen.chip"]), "rb") as f:
            data = f.read()
            i = data.find(b"$VER: ")
            if i >= 0:
                want_ver = data[i + 6:data.index(b"\0", i)].decode("latin-1").split(" (")[0]
        out = call("amiga_run", {"command": "Version FILE SYS:Libs/Picasso96/Evergreen.chip",
                                 "timeout": 20}).get("output", "")
        if want_ver and want_ver not in out:
            print("Evergreen.chip version on SYS: is %r, the build is %r" % (out.strip(), want_ver))
            bad += 1
        if bad:
            print("INSTALL FAILED: SYS: does not hold this build")
            return 20
        # the filesystem keeps the new blocks in its buffers; a reboot right
        # away lost whole installs (2026-12-18, even after waiting 8 s).
        # Write-protecting the volume makes it write everything out.
        call("amiga_run", {"command": "Lock SYS: ON\nLock SYS: OFF", "timeout": 30}, timeout=60)
        print("flushed (Lock SYS: ON/OFF): safe to reboot")
        return 0
    finally:
        subprocess.run(SSH + ["rm -rf %s" % shlex.quote("%s/%s" % (SHARE, stage))])


def main():
    p = argparse.ArgumentParser()
    sub = p.add_subparsers(dest="cmd", required=True)
    d = sub.add_parser("deploy"); d.add_argument("local"); d.add_argument("subdir")
    r = sub.add_parser("run"); r.add_argument("command"); r.add_argument("-t", type=float, default=60)
    s = sub.add_parser("serial"); s.add_argument("--tail", type=int, default=4000)
    m = sub.add_parser("mem"); m.add_argument("addr"); m.add_argument("length", type=int)
    m.add_argument("-w", type=int, default=4)
    i = sub.add_parser("install"); i.add_argument("local")
    sub.add_parser("status")
    a = sub.add_parser("agent-start"); a.add_argument("--readonly", action="store_true")
    sub.add_parser("agent-stop")
    sub.add_parser("reboot")
    c = sub.add_parser("call"); c.add_argument("tool"); c.add_argument("json", nargs="?", default="{}")
    o = p.parse_args()

    if o.cmd == "deploy":
        deploy(o.local, o.subdir)
        return 0
    if o.cmd == "install":
        return install(o.local)
    if o.cmd == "run":
        res = call("amiga_run", {"command": o.command, "timeout": o.t}, timeout=o.t + 60)
        sys.stdout.write(res.get("output", "") or "")
        if "error" in res:
            print(res["error"])
            return 20
        rc = res.get("rc", res.get("return_code", 0)) or 0
        print("[rc=%s via=%s]" % (rc, res.get("via")))
        return min(int(rc), 255)
    if o.cmd == "serial":
        res = call("serial_read", {"tail": o.tail})
        sys.stdout.write(res.get("text", json.dumps(res)))
        return 0
    if o.cmd == "mem":
        res = call("mem_read", {"address": o.addr, "length": o.length, "width": o.w, "force": True})
        print(res.get("hex", json.dumps(res)))
        return 0
    if o.cmd == "status":
        print(json.dumps(call("amiga_status"), indent=1))
        return 0
    if o.cmd == "agent-start":
        print(json.dumps(call("agent_start", {"readonly": o.readonly, "wait": 25}), indent=1))
        return 0
    if o.cmd == "agent-stop":
        print(json.dumps(call("agent_stop"), indent=1))
        return 0
    if o.cmd == "reboot":
        print(json.dumps(call("amiga_reboot", {"confirm": True}), indent=1))
        return 0
    if o.cmd == "call":
        print(json.dumps(call(o.tool, json.loads(o.json)), indent=1))
        return 0
    return 1


if __name__ == "__main__":
    sys.exit(main())
