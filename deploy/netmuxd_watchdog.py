#!/usr/bin/env python3
"""Restart netmuxd when the phone advertises itself but netmuxd has lost it.

netmuxd removes a phone when its heartbeat fails (the phone slept, or closed the connection) and adds it
again only when it sees a new mDNS announcement. Sometimes it stops seeing them: avahi shows the phone,
netmuxd lists nothing, and AltServer answers every install with "could not find the device" until
netmuxd restarts. This script, run every minute by netmuxd-watchdog.timer, does that restart.

It restarts netmuxd only when, for NETMUXD_WATCHDOG_RUNS checks in a row, the phone advertises
_apple-mobdev2._tcp and netmuxd lists no device. A restart can't break an install: with no device
listed, no install can run. After a restart that doesn't bring a device back, the wait before the next
one doubles (10, 20, 40, ... minutes, at most 2 hours), so a phone that avahi still shows from its cache
while it sleeps can't make netmuxd restart all night. It logs only when it restarts or recovers.

Settings (environment):
  USBMUXD_SOCKET_ADDRESS          netmuxd's address, default 127.0.0.1:27015
  NETMUXD_WATCHDOG_HOST           the phone's mDNS host name (avahi-browse -rpt _apple-mobdev2._tcp,
                                  7th field, e.g. iPhone.local); empty = any phone that advertises
  NETMUXD_WATCHDOG_RUNS           checks in a row before a restart, default 3
  NETMUXD_WATCHDOG_MIN_INTERVAL   seconds between restarts at first, default 600
  NETMUXD_WATCHDOG_STATE          state file, default /run/netmuxd-watchdog.json
"""

import json
import os
import shutil
import subprocess
import sys
import time

MAX_INTERVAL = 7200


def run(cmd, timeout=15, env=None):
    """(exit code, stdout+stderr), or (None, reason) if the command couldn't run. Never raises."""
    if shutil.which(cmd[0]) is None:
        return None, "%s is not installed" % cmd[0]
    try:
        process = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout,
                                 env=dict(os.environ, **(env or {})))
        return process.returncode, (process.stdout or "") + (process.stderr or "")
    except subprocess.TimeoutExpired:
        return None, "%s timed out after %ss" % (cmd[0], timeout)
    except OSError as exc:
        return None, "%s could not be run: %s" % (cmd[0], exc)


def phone_advertised(host="", run=run):
    """True or False, or None if avahi couldn't be asked."""
    rc, out = run(["avahi-browse", "-rpt", "_apple-mobdev2._tcp"])
    if rc != 0:
        return None
    rows = [line.split(";") for line in out.splitlines() if line.startswith("=")]
    rows = [row for row in rows if len(row) > 8]
    if host:
        rows = [row for row in rows if row[6].lower() == host.lower()]
    return bool(rows)


def netmuxd_devices(address, run=run):
    """UDIDs netmuxd lists, or None if netmuxd couldn't be asked (systemd restarts a dead netmuxd)."""
    rc, out = run(["idevice_id", "-n"], env={"USBMUXD_SOCKET_ADDRESS": address})
    if rc != 0 or "Unable to retrieve device list" in out:
        return None
    return [line.split()[0] for line in out.splitlines() if line.strip()]


def decide(state, advertised, devices, now, runs=3, min_interval=600):
    """Return (new state, action); action is "restart", "recovered" or None.

    state: {"streak": stale checks in a row, "last_restart": time, "interval": wait before the next
    restart, "pending": a restart happened and no device has come back yet}.
    """
    state = {"streak": 0, "last_restart": 0, "interval": min_interval, "pending": False, **state}
    if devices:
        recovered = state["pending"]
        return dict(state, streak=0, interval=min_interval, pending=False), ("recovered" if recovered else None)
    if devices is None or not advertised:
        return dict(state, streak=0), None
    streak = state["streak"] + 1
    if streak < runs or now - state["last_restart"] < state["interval"]:
        return dict(state, streak=streak), None
    # The previous restart brought nothing back: wait longer before the next one.
    interval = min(state["interval"] * 2, MAX_INTERVAL) if state["pending"] else state["interval"]
    return dict(state, streak=0, last_restart=now, interval=interval, pending=True), "restart"


def load(path):
    try:
        with open(path) as handle:
            data = json.load(handle)
        return data if isinstance(data, dict) else {}
    except (OSError, ValueError):
        return {}


def save(path, state):
    tmp = path + ".tmp"
    with open(tmp, "w") as handle:
        json.dump(state, handle)
    os.replace(tmp, path)


def main():
    env = os.environ
    address = env.get("USBMUXD_SOCKET_ADDRESS") or "127.0.0.1:27015"
    path = env.get("NETMUXD_WATCHDOG_STATE") or "/run/netmuxd-watchdog.json"
    runs = int(env.get("NETMUXD_WATCHDOG_RUNS") or 3)
    min_interval = int(env.get("NETMUXD_WATCHDOG_MIN_INTERVAL") or 600)

    advertised = phone_advertised(env.get("NETMUXD_WATCHDOG_HOST", ""))
    devices = netmuxd_devices(address)
    state, action = decide(load(path), advertised, devices, time.time(), runs, min_interval)
    if action == "restart":
        rc, out = run(["systemctl", "restart", "netmuxd"], timeout=60)
        print("The phone advertises itself but netmuxd lists no device; restarted netmuxd%s. "
              "Next restart no sooner than %d min." % ("" if rc == 0 else " (failed: %s)" % out.strip()[:200],
                                                         state["interval"] // 60))
    elif action == "recovered":
        print("netmuxd lists the phone again.")
    save(path, state)
    return 0


if __name__ == "__main__":
    sys.exit(main())
