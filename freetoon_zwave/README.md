# freetoon_zwave

FreeToon's own Z-Wave Serial API driver: part of backlog #121 (FreeToon without
Eneco's software), as the replacement for `hdrv_zwave`. Status and plan:
`docs/ENECO-INVENTORY.md` (sections 3, 5 and 6 C/D, and the Progress list).

## Status (2026-12-07)

- **Usable now: a read-only probe.** It reads the controller (version, HomeID,
  node list, node types) and then logs every report the network sends, with
  meter values decoded (Multi Channel, meter type, import/export, unit and
  precision). It sends nothing that changes the chip or the network.
- **Not a replacement for hdrv_zwave yet.** The BoxTalk front (`--bxt`) is
  experimental: it registers under the stock UUID `<host>:hdrv_zwave`, but
  its protocol is not hdrv_zwave's (FreeToon switches plugs with
  `SwitchPower:SetTarget` on the device's own UUID and reads
  `getDevices.json`; the stock device UUIDs end in `dev_N`). The meter
  adapter's data does not reach happ_pwrusage / hdrv_p1. The intended route
  is FreeToon talking to this driver directly (a `zwave.h` interface with
  hdrv_zwave and this driver as its two implementations), not imitating
  hdrv_zwave.
- **What the meter adapter sends** (captured from hdrv_zwave on .24 and .18):
  all its traffic is wrapped in CRC-16 Encapsulation (CC 0x56) around Multi
  Channel; its readings are Meter Table Monitor Current Data Reports (CC 0x3D,
  command 0x0D), sent unasked every ~10 s. Endpoint 1 = gas (m3, m3/h),
  4 = electricity normal tariff (kWh, kW), 6 = low tariff, 5 / 7 = export of
  those two. All decoded here (`zw_parse_mtm_current`, tested with frames
  from .18 that match its hcb_rrd counters exactly). hdrv_zwave also writes
  the controller's node information, makes itself SUC and sets configuration
  parameter 5 of the meter adapter at start; this driver does not (yet).

## Safety

- Refuses to start while `hdrv_zwave` runs (`--force` overrides; never
  needed). The port is opened with `TIOCEXCL`.
- No default port except `/dev/ttymxc2` on the Toon 1 build; a Toon 2 needs
  `-d` (its Z-Wave port is not known yet).
- Include / exclude always end: on success, on failure, and after their
  time (60 s default), with the Serial API's STOP; also when the driver stops.
- Heal goes one node at a time and waits for each callback.
- A switch counts only after the chip reports delivery.
- Never sends SetDefault or writes the chip's memory.

## Use

    make TARGET=host test     # self-test against a mock chip (PTY)
    make TARGET=toon1         # build/toon1/freetoon_zwave-toon1 (+ ABI check)
    make TARGET=toon2         # build/toon2/freetoon_zwave       (+ ABI check)

On a test Toon, with hdrv_zwave stopped and kept from respawning:

    freetoon_zwave-toon1 --list          # controller and nodes, then exit
    freetoon_zwave-toon1                 # probe: log reports until SIGTERM
    freetoon_zwave-toon1 --api           # probe + FreeToon's API (read-only)
    freetoon_zwave-toon1 --driver --api  # the driver: hdrv_zwave's start-up, API read + write
    ... --driver --meter-adapter 6       # also the meter adapter's setup (node 6)

Keeping hdrv_zwave off on a test Toon, RAM only (inittab then restarts a
`sleep` instead of it; remove the file and stop that sleep to go back):

    echo '[ "$XTRAARG" = hdrv_zwave ] && exec sleep 900' > /tmp/etc-default-HCBv2
    killall hdrv_zwave            # Toon 1: kill $(pidof hdrv_zwave)

FreeToon uses this driver instead of hdrv_zwave when
`/mnt/data/freetoon_zwave_use` exists at its start (`zwave.c`,
`zwave_own.c`); remove the file and restart the UI to go back.

## API (127.0.0.1:10082, loopback only)

| Request | Answer |
|---|---|
| `GET /nodes` | `{"nodes":[{node, uuid, name, generic, specific, listening, state, power_w, has_meter}]}` |
| `GET /meters` | `{"readings":[{node, ep, type, rate, unit, value, age_s}]}` |
| `GET /mgmt` | `{"mode", "result", "node"}` of include / exclude |
| `GET /switch?node=N&on=0\|1` | `{"ok":1}`; driver mode only (403 in the probe) |
| `GET /rename?node=N&name=X` | idem (URL-encoded name) |
| `GET /heal`, `/include?start=1\|0`, `/exclude?start=1\|0` | idem |

## Files

| File | What |
|---|---|
| `zwave_serial.c` | framing (SOF / ACK / NAK / CAN, checksum), retransmission, request / response |
| `zwave_proto.c` | controller and node info, Basic Set with transmit status, include / exclude, heal, report decoding |
| `zwave_bxt.c` | the experimental BoxTalk front (`--bxt`) |
| `zwave_store.c` | node names (`/mnt/data/freetoon_zwave.cfg`) |
| `zwave_api.c` | FreeToon's local HTTP API |
| `bench.c` | self-test with a mock chip (host only) |
