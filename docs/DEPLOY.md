# Deploying AltServer-Linux-NG

From a fresh Ubuntu host to apps that refresh over Wi-Fi. The example files are in
[`deploy/`](../deploy). "Fix N" in this guide refers to a section of [README-NG.md](../README-NG.md).

```
iPhone ──Wi-Fi (mDNS _apple-mobdev2)──> netmuxd (root, 127.0.0.1:27015) <── AltServer (your user)
   │                                                                         │      │
   └── AltStore ──Wi-Fi (mDNS _altserver._tcp, TCP)──────────────────────────┘      ├── anisette v3 server
                                                                                    └── Apple
```

- **netmuxd** finds the phone on the network and offers it to AltServer as if it were plugged in.
- **AltServer** signs and installs apps, and answers AltStore when it refreshes.
- **The anisette v3 server** provisions one Mac identity for this host. The identity is kept in a
  file, so Apple sees the same device at every sign-in (Fix 8).

**Use a separate Apple ID for sideloading.** Repeated failed sign-ins make Apple lock the account, and
unlocking can take days. After one or two failures, stop and find the cause
(see [Troubleshooting](#troubleshooting)) before you try again.

## 1. Prerequisites

- Ubuntu 24.04 or newer (tested on 26.04), x86_64 or arm64, on the same network as the phone. Wired
  Ethernet or Wi-Fi both work; mDNS must reach the phone.
- An iPhone with a passcode, unlocked when you pair it, and a USB cable for the one-time pairing.
- Packages:

  ```bash
  sudo apt install avahi-daemon avahi-utils libavahi-compat-libdnssd1 usbmuxd libimobiledevice-utils python3
  ```

  - `avahi-daemon` publishes AltServer and finds the phone.
  - `libavahi-compat-libdnssd1` is the Bonjour library AltServer loads at run time.
  - `usbmuxd` and `libimobiledevice-utils` are for the USB pairing and for checks.
  - `python3` runs the monitor.
- If `ufw` is active, allow the local network in: mDNS (UDP 5353) and AltServer's TCP port, which it
  picks at random at each start. For example: `sudo ufw allow from 192.168.1.0/24`.

## 2. Binaries

AltServer, from the [Releases](https://github.com/jaakkopalvaila/AltServer-Linux/releases) page
(`AltServer-x86_64` or `AltServer-aarch64`):

```bash
mkdir -p ~/AltServer && cd ~/AltServer
curl -LO https://github.com/jaakkopalvaila/AltServer-Linux/releases/download/ng-2027-01-01/AltServer-x86_64
chmod +x AltServer-x86_64
```

netmuxd, from [jkcoxson/netmuxd](https://github.com/jkcoxson/netmuxd/releases). On arm64, use
`aarch64` in place of `x86_64`:

```bash
curl -L https://github.com/jkcoxson/netmuxd/releases/latest/download/netmuxd-x86_64-unknown-linux-gnu.tar.gz | tar xz
sudo install -m 755 netmuxd /usr/local/bin/netmuxd
```

Get the example files: `git clone -b ng https://github.com/jaakkopalvaila/AltServer-Linux` or download
the `deploy/` directory. Run the commands that use `deploy/...` from the directory that contains
`deploy/`.

## 3. Journal limits

Cap the journal first, so a runaway service cannot fill the disk:

```bash
sudo mkdir -p /etc/systemd/journald.conf.d
sudo cp deploy/journald-altserver.conf /etc/systemd/journald.conf.d/altserver.conf
sudo systemctl restart systemd-journald
```

The file caps the journal at 1 GB and rate-limits floods. `altserver.service` also limits its own
output to 500 lines per 30 s. If rsyslog also writes `/var/log/syslog`, give it a size cap in
`/etc/logrotate.d/rsyslog` (`maxsize 500M`).

## 4. netmuxd as a system service

```bash
sudo cp deploy/netmuxd.service /etc/systemd/system/
sudo systemctl enable --now netmuxd
```

The unit starts netmuxd with two flags that matter
(details in [`deploy/netmuxd.service`](../deploy/netmuxd.service)):

- **`--disable-unix`**: netmuxd listens only on TCP `127.0.0.1:27015`. Its default socket,
  `/var/run/usbmuxd`, is the one Ubuntu's usbmuxd needs for the USB pairing.
- **`--plist-storage /var/lib/lockdown`**: netmuxd uses the pairing records usbmuxd writes there.

## 5. Pair the phone once over USB, then use Wi-Fi

1. Connect the phone with the cable, unlock it, and pair through Ubuntu's usbmuxd:

   ```bash
   idevicepair pair          # tap Trust on the phone and enter the passcode, then run it again if asked
   idevicepair validate      # SUCCESS: Validated pairing with device <UDID>
   idevice_id -l             # prints the UDID; you need it in step 6
   ```

   The pairing record is saved in `/var/lib/lockdown/<UDID>.plist`.

2. The phone must offer itself over Wi-Fi. Check it:

   ```bash
   avahi-browse -rt _apple-mobdev2._tcp      # a record from the phone
   ```

   If nothing appears, turn on Wi-Fi connections once while the cable is connected. On a Mac, use
   Finder: "Show this iPhone when on Wi-Fi". On Linux, use pymobiledevice3 (not in Ubuntu's
   packages; `pipx run` gets it for one run):

   ```bash
   sudo apt install pipx
   pipx run pymobiledevice3 lockdown wifi-connections on
   ```

3. Unplug the cable and restart netmuxd so it reads the new record. Then check that AltServer will
   find the phone through netmuxd:

   ```bash
   sudo systemctl restart netmuxd
   USBMUXD_SOCKET_ADDRESS=127.0.0.1:27015 idevice_id -n              # the UDID
   USBMUXD_SOCKET_ADDRESS=127.0.0.1:27015 idevicepair -n validate    # SUCCESS
   ```

## 6. First sign-in from the command line

Sign in once from the command line, with an app to install (for example AltStore Classic's `.ipa` from
altstore.io). This provisions the anisette identity and asks for the two-factor code once. `read`
keeps the password out of the shell history:

```bash
cd ~/AltServer
read -rp "Apple ID: " AID; read -rsp "Password: " APW; echo
USBMUXD_SOCKET_ADDRESS=127.0.0.1:27015 ./AltServer-x86_64 -u <UDID> -a "$AID" -p "$APW" AltStore.ipa
unset APW
```

- Two-factor code: AltServer chooses between the trusted-device prompt and SMS (Fix 7). At
  `Enter two factor code`, type the code. For an SMS that doesn't arrive, type `resend` once.
- Success ends with `Installation Succeeded`.

**The identity file** is `~/.config/AltServer/anisette-v3/new.ani.sidestore.io.json` (mode 600). It
works like a password for this "device":

- **Back it up** somewhere private. Don't share it, and don't put it in a repository.
- **Without it**, Apple sees a new device, and the next sign-in asks for a two-factor code again.

## 7. AltServer as a user service

```bash
mkdir -p ~/.config/systemd/user
cp deploy/altserver.service ~/.config/systemd/user/      # edit ExecStart for AltServer-aarch64
sudo loginctl enable-linger "$USER"                      # run without a login session, start at boot
systemctl --user daemon-reload
systemctl --user enable --now altserver
journalctl --user -u altserver -f                        # Ctrl-C to stop following
avahi-browse -rt _altserver._tcp                         # this host publishes AltServer
```

The unit sets `USBMUXD_SOCKET_ADDRESS=127.0.0.1:27015` (netmuxd) and `ALTSERVER_ANISETTE_SERVER` (the
default server). Leave `ALTSERVER_CLIENT_INFO` unset: Apple requires the anisette server's own client
info (Fix 4).

## 8. AltStore

1. Put the phone on the same Wi-Fi. AltStore finds this AltServer by mDNS.
2. Sign in to AltStore with the same Apple ID. AltStore borrows anisette data from AltServer, so it
   gets the same identity, and Apple doesn't ask for a code again.
3. Refresh with **My Apps → Refresh All**.

Free Apple ID apps last 7 days. AltStore refreshes in the background when it can reach this server.

Do step 6 first. AltStore's own SMS two-factor flow has a bug (altstoreio/AltStore#1844): it can fail
with no code prompt. After step 6, Apple already trusts the identity AltStore borrows.

## 9. The monitor

[`deploy/altserver_monitor.py`](../deploy/altserver_monitor.py) checks the whole chain in one run. Run
it when something fails, for example when an app doesn't refresh. It uses only the Python standard
library.

| Check | What it tells you |
| --- | --- |
| AltServer process | The daemon is running. |
| AltServer advertisement | `_altserver._tcp` is published by this host, browsed from outside with avahi. |
| netmuxd | netmuxd accepts connections. |
| iPhone advertising | The phone offers `_apple-mobdev2._tcp`, so netmuxd can find it. |
| iPhone reachability | The phone is reachable through netmuxd (Wi-Fi) with a valid pairing, or only over USB. |
| Provisioning profiles | Days until the sideloaded apps expire: warning under 2 days, critical when expired. |
| Anisette server | The v3 server answers `/v3/client_info` with Mac client info. Only that static endpoint is used: no provisioning, nothing sent to Apple. |
| Anisette identity | The identity file exists with mode 600. |
| Clock | NTP is synchronised and the clock agrees with the anisette server's. |

Install and run:

```bash
cp deploy/altserver_monitor.py ~/AltServer/
python3 ~/AltServer/altserver_monitor.py
```

A check that isn't OK also prints what to do.

- **Exit code** (Nagios): 0 OK, 1 warning, 2 critical, 3 unknown. A phone that's away from home counts
  as a warning, not critical.
- **Settings**: the monitor reads `USBMUXD_SOCKET_ADDRESS`, `ALTSERVER_ANISETTE_SERVER` and
  `ALTSERVER_ANISETTE_PROTOCOL` from `altserver.service`, so it checks the netmuxd and the anisette server
  that AltServer uses. The Anisette server line shows the server's name. A variable set before the
  command overrides the unit. With more than one iPhone, set `ALTSERVER_MONITOR_UDID` to the phone to
  check; otherwise the first one netmuxd lists is used.

## 10. The netmuxd watchdog

netmuxd removes the phone when it sleeps and adds it again when it wakes. Sometimes netmuxd then stops
seeing the phone: the monitor shows **iPhone advertising OK** but **iPhone reachability CRITICAL**, and
AltStore installs fail with "AltServer could not find the device". A netmuxd restart fixes it.

[`deploy/netmuxd_watchdog.py`](../deploy/netmuxd_watchdog.py) does that restart. It runs every minute as
root and restarts netmuxd after 3 checks in a row in which the phone advertises itself and netmuxd lists
no device. If a restart doesn't bring the phone back, it waits longer before the next one (10 minutes,
doubling up to 2 hours).

```bash
sudo install -m 755 deploy/netmuxd_watchdog.py /usr/local/sbin/netmuxd-watchdog
sudo cp deploy/netmuxd-watchdog.service deploy/netmuxd-watchdog.timer /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable --now netmuxd-watchdog.timer
journalctl -u netmuxd-watchdog                           # restarts and recoveries only
```

With more than one iPhone on the network, set `NETMUXD_WATCHDOG_HOST` in the service to your phone's
mDNS host name (the 7th field of `avahi-browse -rpt _apple-mobdev2._tcp`).

## Upgrading an older setup

If you followed an older guide:

- **The address proxy for netmuxd** (`muxaddr-proxy`, port 27016): not needed (Fix 3). Disable it.
- **A local anisette container on port 6969** (`dadoum/anisette-v3-server`): its Android identity is
  refused since 2026-10-21 (-80046). Remove it, along with any `ExecStartPre` wait for it.
- **An older health script, or the monitor's timer** (`altserver-monitor.timer`): disable it and delete
  its unit files. Run the monitor by hand instead (step 9).

## Troubleshooting

**Protect the account.** Stop after one or two failed sign-ins and find the cause before you try
again.

| Symptom | Meaning and fix |
| --- | --- |
| `-80043` | Apple refuses the anisette server's identity (mac-ani.jkcoxson.com since 2026-11-05). Use another server, for example the default new.ani.sidestore.io. |
| `-80045` | The client info doesn't match the anisette provisioning. Leave `ALTSERVER_CLIENT_INFO` unset (Fix 4). |
| `-80046` after the code | The anisette data isn't from a Mac. Use a Mac anisette server (Fix 5); the monitor's Anisette server check shows the client info. |
| `-20970` "entered incorrectly" | With a build older than Fix 10, or in AltStore on the phone: usually not the password. Apple refuses sign-ins that don't name the client app or send a refused serial number. Update AltServer; until AltStore is updated, install from the command line (step 6). With a build that has Fix 10, check the Apple ID and password. |
| `-29004` "environment mismatch" | Apple refuses the anisette identity, most often a new one (Fix 9). Don't retry in a loop with a real account. |
| "Request canceled by user" before "Signing in" | The anisette server didn't answer. Nothing was sent to Apple, so you can try again later. |
| `-36607` "Try again later" | Often after an account lock or password reset, and it can last days. **Don't retry during that period.** Also check the clock (monitor). |
| `-20209` / account locked | Apple locked the account after failed sign-ins. Unlock it at iforgot.apple.com, or in Settings on an Apple device signed in with it. |
| "still requires two-factor authentication" | The code went the wrong way. Set `ALTSERVER_2FA=sms` (or `trusteddevice`) for the command-line sign-in (Fix 7). |
| Phone not found | Run the monitor. The netmuxd, iPhone advertising and iPhone reachability checks show which link is broken. |
| "AltServer could not find the device" while the phone is awake | netmuxd lost the phone. Run `sudo systemctl restart netmuxd`, then start the install at once. The watchdog (step 10) does this for you. |
| Apps expired | Refresh in AltStore or from the command line (step 6). The monitor's Provisioning profiles check shows the days left. |
