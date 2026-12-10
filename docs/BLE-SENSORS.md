# Bluetooth sensors (Toon 2 under ReToon)

A Toon 2 has a combined WiFi/Bluetooth chip. Under ReToon its Bluetooth
works (`hci0`, BlueZ). FreeToon can listen to Bluetooth LE sensors nearby:
temperature, humidity, battery, window/door, motion and buttons. A Toon 1
has no Bluetooth, and the original Eneco software does not use it, so the
feature is only there on a Toon 2 running ReToon. It is off by default.

**Instellingen → Bluetooth-sensoren**: switch *Luisteren* on, wait a few
seconds, pick the sensors you want with their switch and give each a name
(the room). A picked sensor can then go on a tile (Instellingen → Tegels,
or the tile picker on the stock home), and a BTHome sensor gets an
*Acties* window.

## Listen only

FreeToon never pairs, never connects and sends nothing to a sensor. The only
thing it sends is to the Toon's own Bluetooth controller: "scan passively"
(no scan requests on the air). Everything comes from the advertisements the
sensors broadcast anyway.

## Supported sensors

| sensor | format | values |
|---|---|---|
| BTHome v2 (Shelly BLU H&T / Button / RC Button 4 / Door-Window / Motion, ESPHome, PVVX in BTHome mode, ...) | service data 0xFCD2, unencrypted | temperature, humidity, battery, illuminance, pressure, CO2, voltage, window, door, opening, motion, occupancy, buttons |
| Xiaomi LYWSD03MMC with ATC firmware | 0x181A, ATC1441 format | temperature, humidity, battery |
| same, PVVX firmware | 0x181A, PVVX custom format | temperature, humidity, battery |
| Govee H5075 (H5072, H5101, H5102, H5177) | manufacturer data 0xEC88 | temperature, humidity, battery |
| Govee H5179 | manufacturer data 01 88 EC (layout from the Theengs decoder, not tried on a real one) | temperature, humidity, battery |
| SwitchBot Meter / Meter Plus | service data 0xFD3D / 0x0D00 | temperature, humidity, battery |

Encrypted BTHome sensors are listed as *versleuteld* without values (there is
no place yet to enter a key). Everything else is listed under *Andere
apparaten* with its address, maker (when the advertisement tells: Apple,
Microsoft, Google, Sonos, Samsung, iBeacon, ...), signal and age.

## Actions (BTHome)

Each is opt-in, per picked sensor, in its *Acties* window:

- **Buttons**: per button (up to 4) an action for *drukken*, *dubbel* and
  *lang*: Niets, Boost (on/off, as the Boost button), Comfort, Thuis,
  Slapen, Weg (as the preset buttons on the home screen), Programma (on/off)
  or Scherm aan (wake the screen).
- **Motion**: wake the screen.
- **Window / door open for N minutes** (2/5/10/15/30, default 5): the
  thermostat goes to *Weg*, held. When the window closes again the program
  runs again, or the previous temperature comes back when the program was
  off. Both moments put a message in the Inbox. If FreeToon restarts during
  such a pause, it remembers it (`/mnt/data/freetoon_ble_pause`) and ends it
  once every window is closed (or none was heard for 10 minutes).

Thermostat actions go through `thermostat.h`, so on ReToon to toon-boilerd.
In client mode they are not carried out (the master decides); waking the
screen still works. The temperature the thermostat regulates on is never
taken from a Bluetooth sensor: the values are only shown.

A sensor repeats every packet in several advertisements. A button press is
handled once: by the BTHome packet id when there is one, otherwise once per
2 seconds per button (`ble_events.c`, tested in `tests/ble_decode_test.c`).

Note: an unencrypted BTHome advertisement can be imitated by anyone within
radio range. Do not give a button an action that can do harm.

## Settings (`/mnt/data/toonui.cfg`)

```
ble_enabled=1
ble_sensors=7CC6B6612A10,Woonkamer,000000000000,0,0;38398F70112C,Knop hal,150000000000,0,0;38398F705A91,Raam keuken,000000000000,0,5
```

Per sensor: address, name, 12 action digits (button 1 press/double/long,
button 2 ..., 0 = Niets, 1 Boost, 2 Comfort, 3 Thuis, 4 Slapen, 5 Weg,
6 Programma, 7 Scherm aan), motion-wakes 0/1, window minutes (0 = off).
Tiles bind to `local:ble1` .. `local:ble8` (the picks in order).

## How the advertisements are read, and why this way

Two ways were possible without new binaries on ReToon:

1. a raw HCI socket (`AF_BLUETOOTH`, `BTPROTO_HCI`, `HCI_CHANNEL_RAW`) in
   FreeToon itself, or
2. `hcitool lescan --passive --duplicates` plus `hcidump --raw` as child
   processes and parsing hcidump's text.

FreeToon does (1), in a thread (`blesens.c`):

- **One process, no text.** hcidump formats every HCI packet as hex text and
  FreeToon would parse it back; two children have to be started, watched and
  killed (no `pkill` on the Toons), and `hcitool lescan` just exits when the
  controller resets. The socket reads the same bytes directly.
- **Filtered in the kernel.** An `HCI_FILTER` on the socket passes only
  command results and LE Meta events, so nothing else wakes the thread. With
  the 23 devices of the test capture that is about 70 reports a second; each
  is a few hundred bytes of parsing. Unknown devices cost a compare and a
  table update.
- **Next to bluetoothd.** bluetoothd owns the controller through the mgmt
  interface; a raw socket next to it is what hcitool and hcidump use too. A
  raw socket receives every event of the controller, so if bluetoothd (or
  the kernel) runs its own scan, its reports reach FreeToon as well: when
  enabling the scan is refused with *Command Disallowed* (0x0C), FreeToon
  logs it and keeps listening.
- **Recovery.** No report for 60 seconds: the scan is set up again (someone
  may have stopped it). A failed read (controller reset, rfkill): the socket
  is reopened after 5 s. A controller that is down (`ENETDOWN`) is brought up
  once a minute at most, as `hciconfig hci0 up` does. Setup failures back
  off from 5 s to 5 minutes. The status line on the page shows any error.
- **Scan parameters.** Passive, 60 ms interval, 30 ms window: the radio
  listens half the time, so the WiFi on the same chip keeps the other half;
  a sensor advertising every few seconds is still heard within a few of its
  adverts. No duplicate filter: values and button presses come in repeated
  advertisements of the same device.
- **No new library symbols.** The few BlueZ structs and constants are defined
  in `blesens.c`; it needs only `socket`, `bind`, `setsockopt`, `ioctl`,
  `poll`, `read`, `write`, all in the ABI baseline. The HCI code is only
  compiled into the Toon 2 binary; the Toon 1 binary has the page code but
  the feature never shows (`blesens_available()` is 0).

## The capture from .16 (2026-12-10)

`hcitool lescan --passive --duplicates` with `hcidump --raw`, 15 s: 1112
packets, 1110 advertising reports, 23 devices, **none of them a sensor**
FreeToon knows. By maker: 4 Sonos speakers (0xFE07 / 0x05A7), 8 Apple
(Find My, Nearby), 1 iBeacon, 1 Microsoft (Swift Pair), 1 Samsung, 5 Google
(0xFEF3 / 0xFE9F / 0xFCF1), 1 HID remote (public address 00:04:4B, NVIDIA),
2 unknown. So the tests use the frames of the BTHome specification and of
the ATC/PVVX, Govee and SwitchBot formats, plus a few of the real
non-sensor frames that must not decode as a sensor.

`make test-ble BLE_DUMP=<capture>` classifies a whole capture (the capture
itself is not in the repository: it holds the neighbours' addresses).

## Device test (Toon 2 on ReToon)

ReToon has no sftp server, so copy with `ssh ... cat`:

```
# the build, next to the running one (keep the old one as a backup)
ssh root@<toon> 'cat > /mnt/data/toonui.new' < lvgl_ui_recovered/build/toonui
ssh root@<toon> 'cd /mnt/data && cp -p toonui toonui.bak-pre-ble && chmod 755 toonui.new && mv -f toonui.new toonui && kill $(pidof toonui)'
# the boot script (99-freetoon.sh) starts it again within seconds
ssh root@<toon> 'sleep 15; pidof toonui; grep blesens /var/volatile/tmp/toonui.log'
```

Then Instellingen -> Bluetooth-sensoren -> Luisteren on, and:

```
ssh root@<toon> 'grep blesens /var/volatile/tmp/toonui.log | tail -20'   # "passive scan on hci0 ..."
ssh root@<toon> 'top -b -n 1 | grep -E "toonui|bluetoothd"'              # CPU
ssh root@<toon> 'grep ble_ /mnt/data/toonui.cfg'                          # the picks
```

Rollback: `ssh root@<toon> 'cd /mnt/data && cp -p toonui.bak-pre-ble toonui && kill $(pidof toonui)'`,
or just switch *Luisteren* off (`ble_enabled=0`). A window pause left behind
is in `/mnt/data/freetoon_ble_pause` (delete it, then set the program).

## Sim

```
SIM_RETOON=1 SIM_BLE=<hcidump --raw capture> SIM_BLE_SYNTH=1 \
  toonui-sim ble out.ppm [ble:rename] [ble:actions:<n>]
```

`SIM_BLE_SYNTH=1` adds sensors of every kind (H&T, ATC, PVVX, Govee,
SwitchBot, Button, RC Button 4, Door/Window, Motion, an encrypted one, one
heard 2 hours ago). The sim feeds them once, with their ages, and never runs
their actions. A `freetoon_ble_pause` file in `TOONUI_DATA_DIR` shows the
paused state.
