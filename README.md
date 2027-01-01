# AltServer-Linux-NG

**AltServer for Linux. Keep sideloaded iOS apps signed and refreshed from a Linux machine, with no Mac
or Windows PC.**

Apps installed with [AltStore](https://altstore.io) are signed with your Apple ID. With a free Apple ID
the signature expires after **7 days**, and the app must be signed again. Normally AltServer on a Mac
or a Windows PC does this.

This fork runs AltServer on Linux instead: a home server, a NAS, a Raspberry Pi or a virtual machine.
It is a single static binary. After a one-time setup, AltStore on the phone refreshes its apps over
Wi-Fi through this host. The host can also install apps from the command line.

It is a fork of [NyaMisty/AltServer-Linux](https://github.com/NyaMisty/AltServer-Linux), which has
not been maintained since 2023. Its last binary cannot sign apps for current iOS or sign in to Apple.
See [What this fork changes](#what-this-fork-changes).

## What you need

| | |
| --- | --- |
| A Linux host | Ubuntu 24.04 or newer is documented; x86_64 or arm64 (armv7 and i586 binaries also build). On the same network as the phone |
| An iPhone or iPad | With AltStore, or install AltStore from this host |
| A USB cable | **Once**, to pair the phone with the host. After that everything runs over Wi-Fi |
| An Apple ID | **Use a separate one for sideloading**, so an account lock never hits your main account |
| [netmuxd](https://github.com/jkcoxson/netmuxd) | Makes the phone on Wi-Fi look like a plugged-in device to AltServer |

A free Apple ID allows 3 sideloaded apps at a time and 10 new app IDs per week.

**Tested on:** Ubuntu 26.04 (x86_64) with an iPhone on iOS 27 and AltStore Classic, November 2026.

## Limits

- **The first pairing needs a USB cable.**
- **The phone must be on the same network** when a refresh is due.
- **AltStore on the phone may not be able to sign in** (`-20970`, since 25 December 2026), because it signs in
  to Apple itself. It needs AltStore Classic 2.3.5 build 80 or later; until then, install and renew apps
  from the command line ([README-NG.md, Fixes 9 and 10](README-NG.md)).
- **AltJIT is not supported.**
- **One signer per Apple ID.** Do not use the same Apple ID with AltServer on a Mac or PC, Sideloadly
  or Xcode at the same time: each one revokes the other's certificate.

## Get started

1. Download `AltServer-x86_64` or `AltServer-aarch64` from the
   [Releases](https://github.com/jaakkopalvaila/AltServer-Linux/releases) page.
2. Follow **[docs/DEPLOY.md](docs/DEPLOY.md)**. It takes a fresh Ubuntu host to apps that refresh over
   Wi-Fi: packages, netmuxd, the one-time USB pairing, the first sign-in, AltServer as a systemd user
   service, AltStore, and troubleshooting.
3. Optional: install the [health monitor](docs/DEPLOY.md#9-the-monitor). Run it when something fails.
   It checks AltServer, netmuxd, the phone, the days the apps have left, the anisette server and the
   clock in one run.
4. Optional: install the [netmuxd watchdog](docs/DEPLOY.md#10-the-netmuxd-watchdog). It restarts netmuxd
   when netmuxd loses the phone.

**Protect your Apple account.** Repeated failed sign-ins make Apple lock the account, and unlocking can
take days. After one or two failures, stop and read the log before you try again.

## What this fork changes

| | |
| --- | --- |
| iOS 26.4+ / 27 signing | **Fixed.** Signed apps launch again (ldid from AltServer for Windows 1.7.4) |
| Apple sign-in, 2026 blocks | **Fixed.** Mac anisette with the v3 protocol by default, so Apple sees one stable device |
| `-20970` since 25 December 2026, and again since 1 January 2027 | **Fixed** for sign-ins from this host. AltStore on the phone needs its own update |
| Two-factor codes | Trusted-device and **SMS** codes, chosen automatically from the account's settings |
| netmuxd >= 0.3 | **Fixed.** Connects to netmuxd directly; no address-translation proxy |
| Logs | No passwords, codes, tokens or anisette secrets in the output |
| Deployment | A step-by-step guide, systemd unit files, a health monitor and a netmuxd watchdog |

The details, with symptoms, root causes and how each fix was verified, are in
**[README-NG.md](README-NG.md)**.

## Running and configuration

Without arguments, AltServer runs as the daemon that AltStore talks to. With `-u <UDID> -a <apple-id>
-p <password> app.ipa`, it installs one app and exits
([docs/DEPLOY.md, step 6](docs/DEPLOY.md#6-first-sign-in-from-the-command-line)).

| Environment variable | Default | What it does |
| --- | --- | --- |
| `USBMUXD_SOCKET_ADDRESS` | the system usbmuxd socket | netmuxd's address, for example `127.0.0.1:27015` |
| `ALTSERVER_ANISETTE_SERVER` | `https://new.ani.sidestore.io` | The anisette server. It must provide Mac anisette |
| `ALTSERVER_ANISETTE_PROTOCOL` | `auto` | `v3`, `v1` or `auto` (v3 when the server supports it) |
| `ALTSERVER_2FA` | `auto` | `auto`, `sms` or `trusteddevice` |
| `ALTSERVER_SERIAL_NUMBER` | `C02000010000` | Serial number sent to Apple at sign-in (Fix 10) |
| `ALTSERVER_CLIENT_INFO` | the anisette server's own | Override the client info sent to Apple |

The anisette v3 identity is kept in `~/.config/AltServer/anisette-v3/`, readable by its owner only.
Delete the file in it to start over with a new identity.

## Building

Prebuilt static binaries for x86_64, aarch64, armv7 and i586 are on the Releases page, and every push
to `ng` builds them in GitHub Actions. To build them yourself, see
[README-NG.md, Building](README-NG.md#building). Clone with submodules:

```bash
git clone --recursive -b ng https://github.com/jaakkopalvaila/AltServer-Linux
```

## Credits

- [NyaMisty/AltServer-Linux](https://github.com/NyaMisty/AltServer-Linux): the original Linux port.
- [Riley Testut / AltStore](https://github.com/rileytestut/AltServer-Windows): AltServer, AltSign and
  the ldid signing fix.
- [jkcoxson/netmuxd](https://github.com/jkcoxson/netmuxd): Wi-Fi device access.
- [Dadoum/anisette-v3-server](https://github.com/Dadoum/anisette-v3-server) and
  [SideStore](https://github.com/SideStore/anisette-servers): the anisette v3 protocol and the public
  server this fork uses by default.
- [Ben-Diehlci/altserver-linux](https://github.com/Ben-Diehlci/altserver-linux): the monitor's process,
  mDNS and device checks are adapted from its `web/status_checks.py`.

## License

[AGPL-3.0](LICENSE), as upstream.
