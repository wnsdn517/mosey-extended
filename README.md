# Quick Share AirDrop for Galaxy S10

AirDrop through the stock Samsung Quick Share on a Galaxy S10, with the phone's own Broadcom Wi-Fi.

> [!CAUTION]
> **USE IT AT YOUR OWN RISK!** Experimental. It replaces the Wi-Fi firmware, preloads code into a root
> daemon and edits Google Play services flags. Back up your data and know how to start your root
> manager's safe mode (KernelSU: volume down during boot) **before** installing.

> [!WARNING]
> This project is independent and not affiliated with, authorized or endorsed by Google LLC, Apple Inc.
> or Samsung. All trademarks belong to their respective owners.

[![Download](https://img.shields.io/github/v/release/wnsdn517/mosey-extended?label=download&style=for-the-badge&color=2ea44f)](https://github.com/wnsdn517/mosey-extended/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/wnsdn517/mosey-extended/total?style=for-the-badge&label=downloads)](https://github.com/wnsdn517/mosey-extended/releases)

[Changelog](s10e-nexmon/CHANGELOG.md) · [Original project's README](README_UPSTREAM.md)

## Table of Contents

1. [What is this?](#1-what-is-this)
2. [How AirDrop works here: the full stack](#2-how-airdrop-works-here-the-full-stack)
3. [What a share session does](#3-what-a-share-session-does)
4. [Full modification tree](#4-full-modification-tree)
5. [Firmware patches](#5-firmware-patches)
6. [Supported devices](#6-supported-devices)
7. [Install and use](#7-install-and-use)
8. [Settings](#8-settings)
9. [Logs and troubleshooting](#9-logs-and-troubleshooting)
10. [Key files](#10-key-files)
11. [Build](#11-build)
12. [Known limitations](#12-known-limitations)

---

## 1. What is this?

Google ships its AirDrop implementation for Quick Share as a native daemon, **`mosey_server`**, with a
companion app, **MoseyApp**. The daemon speaks the whole protocol itself: AWDL (Apple's peer-to-peer
layer on top of Wi-Fi), discovery and the file transfer. What it cannot do is create the radio access it
needs. On a Pixel the Wi-Fi driver provides it. The [original project](README_UPSTREAM.md) transplants
the pieces to other phones and works out what such a driver has to offer.

The Galaxy S10 has a Broadcom BCM4375B1. Its stock driver and firmware cannot send or receive raw
802.11 frames. This port gets them there from three sides, without changing the kernel or the driver:

1. **Firmware** patched with [nexmon](https://github.com/seemoo-lab/nexmon): monitor mode, frame
   injection and a few additions of our own.
2. **A preloaded library**, `libmoseynex.so`, that sits between `mosey_server` and the system and
   presents the interface the daemon expects.
3. **Module scripts** that put the daemon, MoseyApp and their permissions in place and turn on the
   feature in Google Play services and Samsung Quick Share.

## 2. How AirDrop works here: the full stack

```
Samsung Quick Share            share sheet, accept dialog
 └─ Google Play services       Nearby Share; asks "external providers" (MoseyApp)
     └─ MoseyApp               leaves Wi-Fi, picks the channel, starts discovery, stores files
         └─ mosey_server       AWDL sync and peers, mDNS, discovery / ask / upload over IPv6
             │  creates mosey0 (TUN): the AirDrop connection is ordinary IPv6 on it
             │  opens "radiotap0": raw 802.11 frames with radiotap headers
             └─ libmoseynex.so          LD_PRELOAD: maps radiotap0 to wlan0
                 └─ bcmdhd (stock)      ioctls and the normal network transmit path
                     └─ BCM4375B1 + nexmon patches ── channel 149 ── Apple device
```

### What the daemon asks for, and who answers

| `mosey_server` does | On this phone |
|---|---|
| Opens the interface `radiotap0` | A placeholder `radiotap0` exists; the library redirects to `wlan0` |
| Looks the interface up over nl80211 | The library adds a copy of the `wlan0` entry named `radiotap0` |
| Sends `ART_*` private commands (channel, MAC address, rate) | The library answers them with nexmon ioctls |
| Sends frames on a packet socket | The library hands them to the firmware to inject |
| Receives through a `TPACKET_V3` ring | Frames from monitor mode; the library enlarges the ring |

### From boot

```
Boot
 └─ post-fs-data.sh   bind the patched firmware over the stock file, mount MoseyApp, its permissions,
 │                    the service declaration; set the One UI version value; count the boot
 └─ service.sh        create radiotap0, keep mosey_server running with the library preloaded
 │                    after the first unlock: enable the Google Play services flag
 └─ helpers           monitor-mode watchdog, module status, received-video tools
```

Nothing uses the radio until a share session starts.

## 3. What a share session does

1. **Wake.** You open Quick Share, or a sender's Bluetooth announcement wakes MoseyApp.
2. **Leave Wi-Fi.** AirDrop needs the radio on its own channel, so the phone disconnects. If MoseyApp
   lacks the permission to stop autojoin (seen on a ROM with its own copy of the app), the library does
   it itself.
3. **Arm.** The library waits 2 s, tunes to channel 149 at 80 MHz, stops Android's Wi-Fi scans and arms
   monitor mode. Armed sooner after the disconnect, the radio delivered mostly damaged frames. Scans
   would pull it off the channel: the peer would not appear, or a transfer would stall every second. If
   nothing at all arrives, the radio is armed again.
4. **Find each other.** The daemon joins the AWDL schedule, creates `mosey0` and advertises over mDNS.
   On one measurement the iPhone appeared about 3.7 s after the search began.
5. **Transfer** over IPv6 on `mosey0`.

   **Receiving.** The firmware passes every frame on the channel to the host and the daemon picks out
   AWDL. Before an Apple device aggregates frames (A-MPDU) it asks for a Block Ack agreement. Monitor
   mode drops that request before the firmware's own code sees it, so the library reads it and hands it
   back to the firmware, which creates an entry for the peer and answers. This is done only while data
   comes in: done during sending, it stalled the transfer. The app's capture ring is raised from 4 to
   64 MiB, and the app is moved out of its memory cgroup, where memory pressure shrank the TCP window
   for about a second at a time.

   **Sending.** The stock driver only queues packets for a connected interface, so the firmware reports
   a link to it (an event Android ignores). A firmware hook takes the packets from the normal transmit
   path and injects them. The driver rejects packets over 1600 bytes, so a bundle of up to seven
   (A-MSDU) is cut into normal-sized pieces by the library and chained back together by the firmware.
   Every 0.3 s the library compares acknowledgements with the peer's replies to transmit requests and
   raises or lowers the rate (up to VHT MCS 9) and the bundle size.
6. **End.** Monitor mode is disarmed, scans are allowed again and the MAC address restored. A few
   seconds later, if no new session has started, the last network is joined again.

### Received videos

MoseyApp writes a received iPhone video again in full to add the location in the form Android reads. On
a large video that outlasted Quick Share's patience and the transfer "failed" at 100 %. `videoflag`
switches the rewrite off in the flag file the app reads, and `mp4loc` adds the location by appending a
new index (`moov`) to the file, leaving the media data in place.

## 4. Full modification tree

Everything the module changes, from feature flags down to the radio. Nothing is written to a system
partition or the kernel.

```
├─ [0] Feature switches
│   ├─ Google Play services flag 45704091 (com.google.android.gms.nearby)   mosey_flag.sh
│   ├─ MoseyApp flag 45832977 off (video rewrite)                           tools/videoflag.c
│   ├─ ro.build.version.sep -> 180500, so Quick Share offers Apple sharing  post-fs-data.sh
│   └─ Pixel experience feature files                                       payload/
├─ [1] Apps
│   ├─ MoseyApp as a privileged app, with its permission allowlists
│   └─ Google Play services and Samsung Quick Share: used as installed
├─ [2] Daemon
│   └─ mosey_server: radiotap backend selected; retaa -> ret and ldapr -> ldar so that it runs
│      on the S10's CPU                                                     patch_mosey_server.py
├─ [3] Service and policy
│   ├─ supervised by service.sh (not by init), in the root manager's SELinux domain
│   ├─ vendor_service_contexts: this device's file plus one line for IMoseyService
│   ├─ VINTF manifest fragment
│   └─ sepolicy.rule
├─ [4] Library                                                              moseynex.c
├─ [5] Wi-Fi firmware                                                       nexmon/
└─ [6] Kernel and Wi-Fi driver: unchanged
```

## 5. Firmware patches

Built on nexmon's patches for BCM4375B1 18.41.117 STA (monitor mode, injection).

| Patch | Adds |
|---|---|
| `inject-rate.patch` | The rate given with each injected frame is used, on the voice queue |
| `datapath.patch` | Frames from the normal transmit path are injected while monitor mode is on; two packets become one A-MSDU; a link report so the driver queues them |
| `ampdu.patch` | ioctl `0x631`: Block Ack frames from the host reach the firmware; a station entry for the peer, removed when monitor mode ends |

Monitor mode is switched with ioctl `0x613`. The patched image is bound over
`/vendor/firmware/bcmdhd_sta.bin_b1` at boot and only if the stock file matches.

## 6. Supported devices

| Device | Wi-Fi | State |
|---|---|---|
| Galaxy S10e (SM-G970N), ArtisanROM + ArtisanKRNL 3.1.5 | BCM4375B1 | The one device these releases are tried on |
| Galaxy S10 / S10+ / S10 5G, Exynos 9820 | BCM4375B1 | Untested; should need the same firmware |
| Galaxy S20 series with BCM4375B1 18.41.117, including SM8250 | BCM4375B1 | Not in these releases. Worked on in [ssch71's fork](https://github.com/ssch71/mosey-extended/tree/s20-support) (`s20-support`); not verified here |
| Snapdragon Galaxy S10 | Qualcomm | Cannot work: the patches are for the Broadcom chip |
| Pixel and others | | See the [original project](README_UPSTREAM.md) |

Required: Android 16 or newer with One UI, the stock 18.41.117 STA firmware, KernelSU (tested with
KernelSU Next), Google Play services and a Samsung Quick Share with Apple sharing (tested: 13.9.10.5).
The installer checks these and stops without changing anything if one fails.

**Want support for another device?** Open a [GitHub issue](https://github.com/wnsdn517/mosey-extended/issues) with the module's bug report.
Flashing the zip is enough to make one: when the installation stops, the installer saves
`Download/mosey-report.tar.gz`. Attach that file (see
[Logs and troubleshooting](#9-logs-and-troubleshooting)). Please note that **not every device can be
made to work**.

## 7. Install and use

1. Flash the zip from the [latest release](https://github.com/wnsdn517/mosey-extended/releases/latest)
   and reboot.
2. In Quick Share settings, turn on **Share with Apple devices**.
3. Set AirDrop on the Apple device to receive from everyone, with its screen on.
4. **Send:** share a file, choose the Apple device, accept on it. **Receive:** open Quick Share, then
   AirDrop to the phone. Files arrive in `Download/Quick Share`.

The module list shows `[working]` when every part is running (not that a transfer has been checked), or
`[waiting:…]` until the first unlock.

**Speed**, one S10e and one iPhone, about 108 MB, mostly one run each: sending about 9 MB/s and
receiving up to about 12 MB/s with the iPhone off its router; about 3.5 MB/s sending with it on a 5 GHz
router. Leave the router with the Wi-Fi button in the iPhone's Control Center (not by turning Wi-Fi off
in Settings): a connected iPhone listens on the AirDrop channel only part of the time.

**Uninstall:** remove the module and reboot. After the first unlock it also removes the Play services
flag it set, the battery exemption it gave MoseyApp, and its own files.

## 8. Settings

**You do not need any of these.** Everything works with no file at all. They are for when something goes
wrong, or for testing.

Each setting is a file in `/data/adb/mosey-extended/`. Create it to switch it on, delete it to go back.
In a root shell:

```sh
cd /data/adb/mosey-extended
touch no_rx_ampdu         # on
rm no_rx_ampdu            # off
echo off > amsdu          # a setting that holds a value
```

A change takes effect from the next share session at the latest, without a reboot.

### When something is wrong

| If | Create | What changes |
|---|---|---|
| Receiving from an Apple device fails or stalls, or sending right after receiving is slow | `no_rx_ampdu` | No aggregated receiving (A-MPDU): frames arrive one by one, as before 0.10, so expect lower receive speed |
| Wi-Fi misbehaves after sharing | `no_fast_rejoin` | The last network is not joined directly; the phone only scans and waits for Android, about 2 seconds slower |

If the phone goes down during a share session, the module sets three files itself at the next boot:
`slow_mode` (the slow sending method; also removed by a kernel update), `no_rx_ampdu`, and `off` in
`amsdu`. Delete them to try the fast way again; installing the module again also removes them.

### For testing

Leave these alone unless you are measuring something.

| File | Default without it | With it |
|---|---|---|
| `amsdu` | Packets per bundle and data rate chosen automatically | `off` for no bundling, or a fixed number of packets per bundle (`2`-`7`). Either one also ends the automatic rate |
| `tx_rate` | The rate chosen automatically, or by MoseyApp | A rate such as `VHT 7 2` (MCS 7, 2 streams; an MCS below 5 counts as 5). While the rate is automatic the MCS number is ignored: also set `amsdu` |
| `settle_ms` | A wait of 2000 ms before the radio starts, after leaving Wi-Fi | Another wait, `0`-`5000`. Do not go lower: up to 0.7 s after leaving, most received frames were broken; from 1.5 s on they were clean |
| `no_video_tag` | Received videos get their location tag in place; MoseyApp's rewrite is off | The module stops doing both. The rewrite stays off until Google Play services writes the app's flags again, so until then new videos get no location tag Android reads. After that, large videos can fail at 100 % |
| `rx_ring` | Receive buffer of at least 64 MiB | A smaller minimum, in MiB up to `64`; `0` keeps the app's own 4 MiB, which lost frames |
| `keep_memcg` | MoseyApp is moved out of its memory cgroup in a session | It stays; receiving can then pause for a second at a time when memory is short |
| `irq_cpu` | The Wi-Fi interrupt is not moved | Moved to that CPU core while sharing, e.g. `4`. No speed gain has been shown |
| `no_monwatch` | The monitor-mode watchdog runs | Paused, for using monitor mode by hand |
| `tx_ampdu` | Frames are injected | Experiment, never tried against a real device: sent through the firmware so that it can aggregate. Transfers may fail |

**Sent frames in the receive buffer.** While sending, the phone also receives a copy of what it sends. It
is useless and only costs work, so some of it is dropped:

| File | Copies dropped |
|---|---|
| none (default) | The large ones, which are the file data |
| `tx_filter` | All of them. Receiving lost more frames this way in two runs |
| `no_tx_filter` | None; the daemon logs an error for each large one. Wins over `tx_filter` |

### Module folder switches

In `/data/adb/modules/mosey-s10e/`, read at boot and removed when the module is installed again:

| File | Effect |
|---|---|
| `no_hide_rom_app` | Keeps a ROM's own MoseyApp visible. The module creates it itself after a boot that did not finish with the app hidden |
| `no_watchdog` | Turns off the 10 minute boot watchdog |
| `no_bootloop_guard` | Turns off all boot protection: the module is never disabled for failed boots, there is no watchdog, and a ROM's app stays hidden even after a boot that did not finish. A phone that cannot boot then needs safe mode |
| `no_sep_spoof` | Leaves the One UI version value alone |
| `sep_value` | The value to report instead of `180500` |
| `no_nexmon` | Keeps the stock Wi-Fi firmware (no AirDrop) |
| `no_overlay` | Mounts nothing but the firmware (no AirDrop) |

### Safety nets

- Google Play services is stopped only to write the module's flag: once for each of its experiment
  states, and at most three times per boot.
- Two boots in a row that go down before they complete, or within 2 minutes after: at the next one the
  module disables itself, and saves `Download/mosey-report.tar.gz` after the first unlock.
- A boot not complete after 10 minutes: the module disables itself, saves `bootloop-report.tar.gz` in
  `/data/adb/mosey-extended/` and reboots.
- Monitor mode left on with nobody capturing, which would break normal Wi-Fi: turned off.
- A crash during a transfer: slow sending method, with bundling and aggregated receiving off (see above).
- A ROM's own MoseyApp is hidden while the module is active (nothing deleted), so that the bundled one
  gets its permissions. Not confirmed on such a device.

## 9. Logs and troubleshooting

If it does not work, open a [GitHub issue](https://github.com/wnsdn517/mosey-extended/issues) with your model, ROM, kernel and what happened.

For the bug report, tap the module's **Action** button, best while a share sheet is open: it saves
`Download/mosey-report.tar.gz`. An installation that stops saves the same file by itself and says where.

> [!IMPORTANT]
> **Attach the whole archive to the issue.** It holds `report.txt`, the module's logs and your phone's
> Wi-Fi firmware files. Issues are public: the usual identifiers in the text files are masked, but not
> necessarily everything (file names of received videos stay, for example), so look through them if that
> matters to you.

Logs on the phone, in `/data/adb/mosey-extended/`: `moseynex.log` (each session), `service.log`,
`mp4loc.log`, `videoflag.log`.

| In `moseynex.log` | Meaning |
|---|---|
| `associated=1` | The phone did not leave Wi-Fi |
| `monitor=0x80000000` | Monitor mode is not on |
| `received=0` | Nothing arrived from the radio or driver |
| `awdl_devices=0` | No Apple device was heard |
| `awdl_devices=1` or more, still not listed | The radio works; the problem is further up |

| Problem | Try |
|---|---|
| Apple device not listed | AirDrop set to everyone, screen on, new share sheet |
| Fails right after "connecting" | New share sheet, another copy of the file |
| Receive popup stops partway on a large file | Samsung's popup can lag; wait for the sender, then check `Download/Quick Share` |
| Wi-Fi does not come back | Close Quick Share completely, then toggle Wi-Fi |
| Phone does not boot | Safe mode, then remove the module |
| Installation stops with `Abort` | The message names the check that failed. Open an issue with the report it saved |
| Anything else, or the above does not help | Open a [GitHub issue](https://github.com/wnsdn517/mosey-extended/issues) as described above |

## 10. Key files

| Path | Role |
|---|---|
| `s10e-nexmon/moseynex.c` | The preloaded library |
| `s10e-nexmon/nexmon/` | Firmware patches and `build_fw.sh` |
| `s10e-nexmon/module/` | Installer, boot, service, flag, watchdog, status and report scripts |
| `s10e-nexmon/patch_mosey_server.py` | Daemon patches |
| `s10e-nexmon/tools/wlmon.c` | Firmware ioctl tool |
| `s10e-nexmon/tools/mp4loc.c`, `videoflag.c` | Received-video handling |
| `s10e-nexmon/tools/rejoin/` | Joins the last network again |
| `system/`, `payload/` | Daemon, MoseyApp and related files taken from the original module |

## 11. Build

| Step | Where | Command |
|---|---|---|
| Firmware | Linux / WSL | `bash s10e-nexmon/nexmon/build_fw.sh` |
| Module zip | PowerShell, with the Android NDK, SDK and a JDK | `pwsh s10e-nexmon/build.ps1` |

The zip is written to `s10e-nexmon/out/mosey-s10e.zip`. `tools/wlmon` is included prebuilt. A newer
MoseyApp placed in `s10e-nexmon/moseyapp/` (not in the repository) replaces the one from `system/`.

To publish an update: raise `version` and `versionCode` in `module/module.prop`, release the zip, then
point `update.json` and `CHANGELOG.md` at it.

## 12. Known limitations

- Tried on one S10e only.
- Wi-Fi is disconnected for the length of a session.
- The Apple device decides when it listens on the AirDrop channel.
- Frames sent by the phone are not aggregated (A-MPDU), so speeds between two Apple devices are out of
  reach. The branch `s10e-ampdu-send` holds an untested experiment.
- Receiving aggregated frames right before sending in the same session may slow the sending.
- Large receives are limited by the phone's storage speed.

## Credits

[lok1s/mosey-extended](https://github.com/thelok1s/mosey-extended) (the original project, GPL
[license](LICENSE)) · [nexmon](https://github.com/seemoo-lab/nexmon) by the Secure Mobile Networking Lab
