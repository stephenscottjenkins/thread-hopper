| Supported Targets | ESP32-C6 (Seeed XIAO ESP32-C6) | ESP32-H2 / ESP32-C5 (untested) |
| ----------------- | ------------------------------ | ------------------------------ |

# Thread Hopper

Firmware that turns an ESP32 with an 802.15.4 radio into a **Thread router** that extends an existing
Thread network, such as one formed by an Apple TV or HomePod. It works at the network layer, so it does not
need to be added to HomeKit or Matter.

**Flash one from your browser: [thread.craftclarity.com](https://thread.craftclarity.com)**

```
Apple TV / HomePod  <-->  this repeater (router)  <-->  sensors, locks, other Thread devices
                                  |
                          USB serial console (`health`, `ot ...`)
```

## What you need

| Part | What to look for |
|---|---|
| Board | Seeed Studio XIAO ESP32-C6 |
| Antenna | 2.4 GHz or dual-band Wi-Fi, **SMA male** |
| Antenna cable | **SMA female to U.FL** (also sold as IPEX1 or MHF1) |
| USB-C cable | Any that carries data, not just power, because flashing needs it |
| USB power block | Safety-certified (UL, ETL or your country's mark) |

There's no soldering. Don't mix SMA with RP-SMA: they screw together but may not connect. Antennas for GPS,
LoRa or 4G are tuned for other frequencies. The board also has a built-in antenna, but it is much weaker.

### Optional case

There are two 3D-printable cases, one for a wall outlet and one for a lamp socket. The
[cases page](https://thread.craftclarity.com/cases.html) has exploded views, assembly steps and a linked parts list
for each. In a case, a small USB-A to USB-C adapter replaces the cable, and the charger has to be Apple's 5 W cube.
The designs haven't been test printed yet, so the STL files aren't available.

## Is it working?

There are four ways to check. The first two need no cable, so the repeater keeps serving its devices.

### 1. Look at the LED (no computer needed)

On the XIAO ESP32-C6 this is the small yellow user LED.

| LED                                   | Meaning                                                                  | What to do |
|---------------------------------------|--------------------------------------------------------------------------|------------|
| **Solid on**                          | **Working, no devices on it yet.** Router linked to the mesh, no children | Nothing; devices move over in hours or days |
| **On, 1 blink off per device**        | **Working, serving that many devices** (1 blink = 1 device, up to 9)      | Nothing |
| Slow even blink (1 per second)        | Joining: attached as a child, or a new router still measuring its links   | Wait |
| Fast flicker                          | Searching for the network                                                 | Check credentials, antenna, distance |
| Off, **1** flash on                   | Problem: link to the rest of the mesh is weak                             | Move it closer to another Thread router, check the antenna |
| Off, **2** flashes on                 | Problem: connected but not repeating (stuck as a child, or no router links) | Run `health` to see why; often the network already has enough routers |
| Off, **3** flashes on                 | Problem: cut off from your home network (alone, or no border router is on) | Check the Apple TV or hub is on; move it closer. It retries by itself |
| Off, **4** flashes on                 | Problem: no network credentials stored                                    | See [Credentials](#credentials) |
| Off                                   | No power, or the firmware crashed                                         | Check USB power; see [Crashes](#crashes-and-reboots) |

Lit means fine; dark means a problem. Counted blinks are 0.5 s each, 0.5 s apart, then a 3 s steady pause,
so count the blinks between pauses. Solid on cannot tell "working, no devices" from a hung LED task; if in doubt,
run `repeater-health` from the Mac. Devices stay with the parent they already have, so after setup it can stay
solid for hours or days before any move over.

### 2. Ask it from your Mac, over the network

```bash
tools/repeater-health
```

This finds every repeater on your network and prints the same report as the `health` command below.
No cable is needed and nothing is disturbed. The request goes from your Mac over Wi-Fi to the Thread
border router (Apple TV or HomePod), then over Thread to the repeater:

```
Mac --Wi-Fi--> Apple TV / HomePod --Thread--> repeater
```

The repeater is the device being asked. It builds the report from OpenThread's own tables (its links, its
children, its radio counters) and sends it back as an ordinary UDP/IPv6 reply. The border router only
forwards the packets and announces the repeater's name on Wi-Fi; Apple border routers expose no Thread
diagnostics of their own. So the report covers what this repeater sees, not the whole network.

- Each repeater registers a name, `thread-hopper-<last 4 hex digits of its chip ID>.local` (for example
  `thread-hopper-9ee8.local`), with the border router. The name keeps working if its address changes.
  `tools/repeater-health thread-hopper-9ee8` asks one repeater.
- `tools/repeater-health --watch` shows a live list of the devices using the repeater (its children),
  refreshed every second. Carry a device next to the repeater or press its button to see which child it is.
- The service is **read-only**. It answers only the exact text `health` on UDP port 4747, at most twice a
  second, and ignores everything else. It cannot change, restart or reset the repeater.
- It needs only `python3`; finding repeaters by name uses macOS's built-in `dns-sd`.
- The `Remote` line in `health` shows the name and whether it is registered. Port, name prefix, and on/off
  are in `idf.py menuconfig` > Thread Hopper > Remote monitoring.
- If it says "No repeaters found", check the Mac is on the same network as the Apple TV. If a name stops
  resolving, the border router may have dropped its registration; the repeater re-registers on its own
  (allow a few minutes after a border router restart). After an erase or a network change the border router
  can keep the old name reserved for up to 14 days, so the repeater adds `-2` (then `-3`, and so on).

### 3. Run `health` in the serial console

```bash
idf.py -p <port> monitor
```
See [Finding the port](#finding-the-port). Then type `health`:

```
=== Thread Hopper health ===
Verdict   : OK: repeating: router linked to 3 router(s) (best -58 dBm), serving 2 child(ren)
Firmware  : 1.0.1 (ESP-IDF v6.1.1)
Uptime    : 3h12m   boots: 4   last reset: power-on
Heap      : 141 KB free, 118 KB lowest since boot
--- Thread ---
Role      : router for 3h10m   RLOC16 0x5c00 (router id 23)
Network   : 'MyHome…'  channel 25  PAN 0xedee  partition 0x1a2b3c4d  leader id 12
Ext addr  : 1a2b3c4d5e6f7081   (find this in your border router's `router table`)
Remote    : thread-hopper-9ee8.local, UDP 4747, name registered
Routers   : 5 in network, 3 linked to this one
Children  : 2 / 20
--- Neighbors (5) ---
RLOC16  Type          AvgRSSI  LastRSSI  LQI  Age
0x3000  router         -58      -57      3   2s
...
```

The first line is the verdict. The rest is the evidence behind it.

| Verdict | Meaning |
|---|---|
| `OK` | Router with at least one router link that isn't weak, in a network with a border router. It is extending your network. |
| `JOINING` | Attached as a child and about to upgrade to router, or just became a router and has no signal reading yet. |
| `SEARCHING` | Detached; looking for the network. |
| `DEGRADED` | Attached but not helping much. The reason says why (weak link, no router neighbors, split partition, no border router, stuck as a child). |
| `NO-CREDENTIALS` | No dataset stored. |

**Signal guide (AvgRSSI):** -50 to -70 dBm is good, -70 to -85 dBm is OK, below -85 dBm is weak.
**LQI** is Thread's own link quality, 0 to 3. A link shows 1 near -94 dBm and 3 from about -84 dBm up.

### 4. Watch the log

Without typing anything, the log shows:

- A **heartbeat** line every 60 s:
  `I health: HEALTH OK | router 0x5c00 | routers 5 | links 3 (best -58 dBm) | children 2/20 | ch 25 | up 3h12m | heap 141k (min 118k)`
- Every **role change** as it happens: `W health: Role changed: child -> router (after 23s)`
- Every **health change** with its reason: `W health: Health OK -> DEGRADED: best router link is weak (-89 dBm)…`

### Bonus: confirm from the network side

On a border router that is on the same network (for example OTBR: `ot-ctl router table`), the repeater's
**Ext addr** from `health` should appear in the router list.

## Credentials

The network's active dataset (hex) goes in `main/thread_dataset.h`. That file is **git-ignored** because it
contains the network key.

```bash
cp main/thread_dataset.h.example main/thread_dataset.h   # then paste your dataset
```

The dataset is written to flash **only on first boot**. After that the device keeps whatever the network
tells it, so channel changes made by your Apple TV survive a reboot. To move the device to a different
network, type `ot factoryreset` in the console. It reboots and re-provisions from `thread_dataset.h`.

You can also provision over the console with no file. The console accepts 256 characters per line, so send long
datasets in pieces. `provision commit` replaces any network already stored:
```
provision begin
provision add <hex>      # repeat for each piece
provision commit
```

## Web flasher

[web/](web/) is a static website: a homepage, a page about the cases (`cases.html`), and an app that flashes a XIAO
ESP32-C6, sends it the network details over USB and shows it joining. The flasher needs Chrome or Edge on Mac,
Windows or Linux.

```bash
cd web && python3 -m http.server 8765 --bind 127.0.0.1   # then open http://127.0.0.1:8765
cd web && npm test                                       # dataset checker, console protocol, LED patterns, page links
cc -Imain test/recovery_policy_test.c -o /tmp/rpt && /tmp/rpt   # recovery policy, from the project folder
```

- **Erase a board** wipes the whole chip, including the stored network key. Use it before giving a board away.
- `flash.html?demo` runs everything with a pretend board. Add `&weak` for a weak signal.
- The page downloads everything as it opens, so people can go offline before pasting their dataset.
- The dataset is checked in the page and sent only over USB. The page's security policy blocks connections to
  other sites, and the log hides long hex strings.
- `tools/build-release` builds the public firmware into `web/firmware/`. It ignores `main/thread_dataset.h` and
  refuses to publish if your credentials appear in the result. **Never share anything from `build/`: that
  firmware contains your network key.**
- `tools/deploy-web` copies a fixed list of pages, so add any new page there and in `web/test/pages.test.js`.
- Printable files go in `web/case/`. Its [README](web/case/README.md) says what to change when they're ready.
- Host it over HTTPS. Browsers allow USB access only there and on localhost.

### Publishing it

The public address is `https://thread.craftclarity.com`: static files in a read-only nginx container on `rack`
(`/opt/thread-hopper-web`), behind that server's Traefik, which provides HTTPS. DNS is at Linode.

```bash
tools/deploy-web              # after committing changes in web/
tools/deploy-web --no-route   # upload, but keep the public address off
```

It runs the tests, refuses to upload if your credentials or home folder path appear in any file, uploads only
the public files, then compares every live file with the local copy. Visitor requests aren't logged by nginx.
To take the site down, run `docker compose down` in that folder on `rack`.

## Build and flash

Requires **ESP-IDF v6.1.1** or later. Version 6.1.0 also builds, but it rates weak links as excellent, which
can attract devices the repeater can barely hear.

```bash
. ~/esp/esp-idf-v6.1.1/export.sh
idf.py set-target esp32c6        # first time only
idf.py -p <port> build flash monitor
```

### Finding the port

Don't use a `/dev/cu.usbmodem*` wildcard. Monitors, audio interfaces and other USB devices also show up as
`usbmodem` ports, so the wildcard can match the wrong device or several at once. List the ports with their
USB vendor IDs and pick the one with Espressif's ID, `0x303a`:

```bash
python -m serial.tools.list_ports -v    # Espressif shows VID:PID=303A:1001
```

`sdkconfig.defaults` is the source of truth. `sdkconfig` is generated from it. After changing defaults,
delete `sdkconfig` (or run `idf.py fullclean`) and rebuild.

Board pins, antenna, LED, heartbeat interval and thresholds are in `idf.py menuconfig` → **Thread Hopper**.

After moving to another ESP-IDF version, delete `build/`, `sdkconfig` and `dependencies.lock` before building.
Otherwise the local lock file keeps using parts of the old version. Component versions are pinned in
`main/idf_component.yml`.

After changing `sdkconfig.defaults` **or `main/Kconfig.projbuild`**, delete `sdkconfig` before building. A build
does not always pick up new options on its own, and can silently keep stale settings.

## Antenna

The XIAO ESP32-C6 has an RF switch between its ceramic antenna and the U.FL connector. Choose the antenna in
menuconfig → Thread Hopper → Board → **Antenna**:

| Option | What it does |
|---|---|
| External (default) | GPIO3 LOW powers the switch, GPIO14 HIGH selects U.FL. Full 20 dBm transmit power. |
| Built-in ceramic | GPIO14 LOW. Transmit power capped at 10 dBm (`REPEATER_INTERNAL_ANT_MAX_TX_DBM`). |
| No RF switch | Leaves the pins alone, for other boards. |

Measured on 2026-12-22 (XIAO ESP32-C6 on a Mac's USB port, same spot):

- The external antenna received the hub at **-58 dBm**. The ceramic antenna received it at -68 to -75 dBm,
  so the external one was 10–17 dB stronger.
- Transmitting at **20 dBm through the ceramic antenna caused brownout resets**, twice out of two tries.
  At 10 dBm it was stable. That's why the ceramic option caps transmit power.

To compare antennas in a new spot, without rebooting:

```
antenna internal          # caps transmit power to 10 dBm first, then switches
ot ping ff02::1 32 20 0.2 # makes the hub reply, so signal readings update quickly
ot neighbor table         # note Avg RSSI
antenna external          # switches back, then restores transmit power
```

These switches last until the next reboot. Add `save` (`antenna internal save`) to keep the choice. A saved
choice overrides menuconfig, and survives `ot factoryreset` and firmware updates.

### Placement

Height helps, but metal hurts. Measured on 2026-12-24 with the repeater in a ceiling light fixture upstairs:
with the antenna inside the fixture's metal housing, the link to the Apple TV downstairs was -88 to -90 dBm
(`DEGRADED`, LED dark with 1 flash). With the antenna moved out of the housing it held **-82 dBm** (`OK`), and
retries fell to under 1%.

- Keep the antenna clear of metal: shades, canopies, electrical boxes, appliances.
- Check the Apple TV or HomePod's own position too. On the same evening the Apple TV had fallen behind the
  speaker it sits on, and the repeater (by then in an upstairs bathroom) read -84 to -86 dBm and dropped out.
  Raising the Apple TV on a small empty plastic container on top of the speaker brought it to **-77 dBm**. If a
  good link turns bad, look there first.
- Floors between the repeater and the border router cost signal, so an upstairs ceiling can be worse than a
  shelf for that link, even though it may be better for devices upstairs.
- Leave some margin. A link in the -80s can look fine and then drop out when something nearby changes, so aim
  for **-75 dBm or better** to the Apple TV or HomePod. That fixture spot was `OK` earlier in the day, and
  the repeater lost the network there the same evening.
- To find the best position, run `tools/repeater-health --watch` (or the plain report every few seconds)
  while you move it. Change one thing at a time and give the average 20 s to settle.
- Keep it away from a hot bulb, and power it from a certified USB supply.

## Crashes and reboots

- If the task watchdog or the OpenThread stall detector fires, the chip **restarts itself**. The stall
  detector fires when OpenThread is unresponsive for 30 s.
- If it is **cut off** from the network (searching, alone in its own partition, or with no router neighbors),
  it restarts Thread after 10 minutes and the chip after 30. If that doesn't help, for example because the
  Apple TV is off, the wait doubles each time up to 8 hours. This also undoes `ot thread stop` after 10
  minutes. Change it in menuconfig > Thread Hopper > Recovery.
- When the firmware restarted itself, `health` has a `Restarted :` line saying why.
- `health` shows the boot count and the last reset reason. A rising boot count, or `CRASH`/`BROWNOUT` there,
  means it is rebooting. `BROWNOUT` usually means a weak USB power supply.
- A crash leaves a core dump in flash. Read it with `idf.py -p <port> coredump-info`.

## Limits

- It serves up to **20 devices** directly. Change `CONFIG_OPENTHREAD_MLE_MAX_CHILDREN` and
  `CONFIG_IEEE802154_PENDING_TABLE_SIZE` together.
- **Updates need a USB cable.** There is one firmware slot, so no wireless updates and no automatic rollback.
- **The network key is stored unencrypted** on the board. Someone holding it could read the key, so erase a
  board before giving it away.
- `health` shows the current state and the last restart only. It keeps no log of past events.

## Useful console commands

| Command | What it shows |
|---|---|
| `health` | Verdict plus full status (this firmware) |
| `antenna [external\|internal] [save]` | Show or switch the antenna; `save` keeps the choice after a reboot (this firmware) |
| `provision begin`, `add <hex>`, `commit` | Join a network without reflashing; see [Credentials](#credentials) (this firmware) |
| `ot state` | Current role |
| `ot router table` | All routers in the network and link quality to each |
| `ot neighbor table` | Direct neighbors with RSSI |
| `ot child table` | Devices using this repeater as their parent |
| `ot counters mac` | Radio counters |
| `ot factoryreset` | Erase Thread settings and reboot |
| `free`, `heap`, `version`, `restart` | System commands |

## How it works

1. Powers the XIAO RF switch (GPIO3 LOW) and selects the antenna (GPIO14 HIGH = external). See [Antenna](#antenna).
2. Starts OpenThread as a router-eligible Full Thread Device.
3. Uses the stored dataset, or provisions from `thread_dataset.h` on first boot.
4. Attaches as a child, then upgrades to router after a random 0–20 s delay (the Thread default is 120 s).
   If the network already has enough routers it stays a child (REED) and does not repeat. `health` reports
   that as `DEGRADED` after 5 minutes.
5. The health task reads OpenThread state every 2 s while holding the OpenThread lock, then drives the LED
   and logs. It also restarts Thread or the chip when the repeater stays cut off; see
   [Crashes and reboots](#crashes-and-reboots).
6. It registers its name and `_repeater-health._udp` service with the border router's SRP server, and
   answers `health` requests on UDP port 4747 with the same report.

| File | Purpose |
|---|---|
| `main/app_main.c` | Start-up |
| `main/board.c` | Antenna switch, saved antenna choice, and status LED GPIO |
| `main/thread_net.c` | Credential provisioning, the `provision` command, and Thread start |
| `main/recovery.c`, `main/recovery_policy.h` | Restarts Thread or the chip when cut off or hung |
| `test/recovery_policy_test.c` | Runs years of the recovery policy on a computer |
| `main/health.c` | Health verdict, LED patterns, heartbeat log, `health` command, stall restart |
| `main/remote.c` | Read-only network health service and name registration |
| `tools/repeater-health` | Mac command that finds repeaters and shows their reports |
| `tools/build-release`, `tools/package-release.py` | Build the public firmware and check it for private data |
| `web/` | Homepage, cases page and web flasher |
| `deploy/`, `tools/deploy-web`, `tools/check-public.py` | Publish the website, after checking it for private data |
| `main/Kconfig.projbuild` | Configurable pins and thresholds |

## License

[MIT](LICENSE). Bundled third-party parts keep their own licenses: esptool-js (Apache 2.0,
`web/vendor/esptool-LICENSE.txt`) and the Onest and Unbounded fonts (OFL 1.1, `web/fonts/`). The built firmware
also contains ESP-IDF (Apache 2.0) and OpenThread (BSD 3-Clause), among other components of ESP-IDF.
