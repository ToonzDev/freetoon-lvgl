# freetoon_zwave

FreeToon's own Z-Wave Serial API driver: part of backlog #121 (FreeToon without
Eneco's software), as the replacement for `hdrv_zwave`. Status and plan:
`docs/ENECO-INVENTORY.md` (sections 3, 5 and 6 C/D, and the Progress list).

## Status (2026-12-09)

- **On ReToon it is FreeToon's Z-Wave driver** (`--driver --api
  --meter-adapter auto --import`, started by `scripts/retoon/99-freetoon.sh`).
  FreeToon uses it there by itself; on the original software it stays
  opt-in (`/mnt/data/freetoon_zwave_use`) and hdrv_zwave stays the driver.
- **Driver mode does hdrv_zwave's start-up**: the controller's node
  information, the SUC role (not on a secondary controller), and the meter
  adapter's setup (configuration parameter 5 = 1, a first data request). The
  frames equal hdrv_zwave's on .18 byte for byte.
- **The meter adapter is found by itself** (`--meter-adapter auto`): the node
  the store or hdrv_zwave's config names, else the only node of the meter
  class (generic 0x31), else the node whose Meter Table Monitor readings come
  in first; a meter adapter added through include becomes it too. Kept in
  the store (`meter=N`).
- **One-time import** (`--import`) of what the Eneco software knew: names
  from `config_hdrv_zwave.xml`, `config_happ_smartplug.xml` (both in
  `/mnt/data/qmf/config`) and FreeToon's `toonui_zwave_names.cfg`, and the
  meter adapter (hdrv_zwave's device of type `HAE_METER...`). FreeToon's names
  win over the stock UI's, which win over hdrv_zwave's; a node that already
  has a name of its own keeps it. hdrv_zwave gives each device a random uuid
  (node in `<internalAddress>`); happ_smartplug and FreeToon's names refer to
  that uuid, so it is the key (stale names are ignored). A taken-over node
  also keeps hdrv_zwave's uuid as its uuid, so FreeToon's names file and plug
  loggers keep matching. The store remembers the import (`imported=1`).
  `--import-show` prints what would be taken over, without the chip.
- **Add / remove**: include / exclude with a time limit and STOP; after each,
  the node list is read again from the chip (GetInitData), so an exclude of
  another network's device (a meter adapter reset from an old Toon) cannot
  drop one of ours. Removing a device that is gone (`/remove_failed`) works
  only for a node the chip marks as failed (after one NOP that fails).
- **What the meter adapter sends** (captured from hdrv_zwave on .24 and .18):
  all its traffic is wrapped in CRC-16 Encapsulation (CC 0x56) around Multi
  Channel; its readings are Meter Table Monitor Current Data Reports (CC 0x3D,
  command 0x0D), sent unasked every ~10 s. Endpoint 1 = gas (m3, m3/h),
  4 = electricity normal tariff (kWh, kW), 6 = low tariff, 5 / 7 = export of
  those two. All decoded here (`zw_parse_mtm_current`).
- **Not done:** setting the meter adapter's configuration from FreeToon (which
  meters it reads, pulse settings): the frames for analog electricity / gas are
  known now (section below), but not enough to offer it safely. No S0/S2
  security (the meter adapter and the plugs seen so far use none).
- The BoxTalk front (`--bxt`) stays experimental and unused.

## The meter adapter's configuration (capture on .24, 2026-12-09)

hdrv_zwave's serial line on .24 (Toon 1, original software, meter adapter node
6 `HAE_METER_v2`, HomeID FDC92B0B), tapped while the meters were changed in
FreeToon's Meetadapters screen (through hdrv_p1). Every write is a CRC-16
encapsulated Configuration Set `70 04 <param> <size> <value>` to the node itself:

| FreeToon / hdrv_p1 request | Frames to the adapter |
|---|---|
| SetSensorConfiguration p1Elec (none -> smart meter) | none; only Manufacturer Specific / Device Specific Get (`72 06`), `7A 01`, and MTM capability / status / data gets on endpoints 3, 5, 4, 6 |
| analogElec | P2 = 1 (1 byte), P3 = 4000 (2 bytes) |
| SetMeterConfiguration elec 0.6666667 Wh/imp (divider 1499.99925, type 4) | P3 = 5999 |
| analogElec + p1Gas | P2 = 1, P3 = 5999; nothing for p1Gas |
| analogElec + analogGas | P2 = 1, P3 = 5999, P0 = 1 (1 byte), P1 = 400 (2 bytes) |
| SetMeterConfiguration gas 12 L/puls (120, type 11), later 108 rev/m3 (type 10) | only P0 = 1 again; P1 stays 400 |
| analogGas only (electricity -> none) | P0 = 1, P1 = 400; **no frame turns analog electricity off** (P2 stays 1) |

What follows from it:
- **P2 / P0 switch analog electricity / gas on.** No frame ever turned them off
  (not when going back to "smart meter" or "none"). So either the adapter reads
  both inputs anyway, or hdrv_p1 never turns them off.
- **P3 = 4 x imp/kWh, truncated** (4000 = the default 1000 imp/kWh; 4 x 1499.99925
  = 5999.997 -> 5999).
- **The gas divider is applied by hdrv_p1 on the Toon,** not in the adapter.
  P1 = 400 (4 x 100 pulses/m3, i.e. the 10 L/puls default) never follows the
  divider. hdrv_p1 keeps the divider per usage in `config_hdrv_p1.xml`
  (`<name>gas.<adapter>`: `<divider>108.00</divider><divider_type>10</divider_type>`;
  `elec_delivered_total...`: `1500.00`, type 4).
- **Endpoints on this adapter:** analog electricity is read on **endpoint 2**
  (Current Data Get dataset 0x11: counter + power), gas on **endpoint 1** (dataset
  0x03, for p1Gas and analogGas alike). The smart-meter electricity endpoints 3 / 5
  report rate 0x81 (import) and 4 / 6 rate 0x82 (export). **On .18, 4 / 6 were
  import** (checked against hcb_rrd), so the layout differs between adapters (.24's
  is older and frozen). FreeToon therefore uses a counter only when the report's
  direction matches the endpoint (`meteradapter_own.c`), and takes endpoint 2 as
  the counter when 4 / 6 give nothing.
- All readings in analog mode were 0 (no meter attached), so the scaling of analog
  readings is not seen yet. hdrv_zwave also polls MTM Status (`3D 09`) on the
  active endpoints every minute.

**Decision (2026-12-09): the settings stay read-only in FreeToon on the own
driver.** The Dutch explanation behind "Meters" stays. Reasons:
- there is no known way back (no "off" frame);
- analog readings were never seen with a real meter, so their scale (and how
  hdrv_p1's Toon-side gas divider applies) is unverified;
- laser, heat and solar were not captured.

For device tests the driver can already send exactly hdrv_p1's frames:
`GET /ma_config?param=P&size=S&value=V` (driver mode, the meter adapter only,
parameters 0..3; the self-test checks the frames against the capture byte for
byte). To turn the screens on we need, on a Toon with a real analog meter or a
pulse source:
- the adapter's reports on endpoint 2 / 1 with pulses counted (scale vs. P3 / P1);
- what P2 = 0 / P0 = 0 does;
- hdrv_p1's divider handling for gas (pulses x divider vs. the adapter's m3).

## Safety

- Refuses to start while `hdrv_zwave` or ReToon's `toon-zwaved` runs
  (`--force` overrides; never needed). The port is opened with `TIOCEXCL`.
- Default port: Toon 1 `/dev/ttymxc2`, Toon 2 `/dev/ttymxc1` (where
  hdrv_zwave and toon-zwaved talk to the chip).
- Include / exclude always end: on success, on failure, and after their
  time (60 s default), with the Serial API's STOP; also when the driver stops,
  and (driver mode) at start, for one a killed run left behind.
- Heal goes one node at a time and waits for each callback.
- A switch counts only after the chip reports delivery.
- Never sends SetDefault or writes the chip's memory.
- The driver does not log every reading (its log is in RAM); the probe does.

## Use

    make TARGET=host test     # self-test against a mock chip (PTY)
    make TARGET=toon1         # build/toon1/freetoon_zwave-toon1 (+ ABI check)
    make TARGET=toon2         # build/toon2/freetoon_zwave       (+ ABI check)

On ReToon `scripts/retoon/99-freetoon.sh` starts it (as
`/mnt/data/freetoon_zwave`, the build for that Toon) after ReToon's
`toon-zwaved` is stopped. `install.sh` and the self-update put it there,
on the original software too, from the release assets `freetoon_zwave`
(Toon 2) and `freetoon_zwave-toon1` (docs/RETOON.md, "Installing FreeToon
for ReToon"). By hand, with hdrv_zwave / toon-zwaved stopped:

    freetoon_zwave --list          # controller and nodes, then exit
    freetoon_zwave                 # probe: log reports until SIGTERM
    freetoon_zwave --api           # probe + FreeToon's API (read-only)
    freetoon_zwave --driver --api  # the driver: hdrv_zwave's start-up, API read + write
    ... --driver --meter-adapter 6       # the meter adapter is node 6
    ... --driver --meter-adapter auto --import   # as on ReToon
    freetoon_zwave --import-show   # what --import would take over; no chip, no writes

Keeping hdrv_zwave off on a test Toon with the original software, RAM only
(inittab then restarts a `sleep` instead of it; remove the file and stop that
sleep to go back):

    echo '[ "$XTRAARG" = hdrv_zwave ] && exec sleep 900' > /tmp/etc-default-HCBv2
    killall hdrv_zwave            # Toon 1: kill $(pidof hdrv_zwave)

FreeToon uses this driver instead of hdrv_zwave on ReToon, and on the
original software when `/mnt/data/freetoon_zwave_use` exists at its start
(`zwave.c`, `zwave_own.c`).

## API (127.0.0.1:10082, loopback only)

| Request | Answer |
|---|---|
| `GET /nodes` | `{"nodes":[{node, uuid, name, generic, specific, listening, state, power_w, has_meter, meter_adapter}]}` |
| `GET /meters` | `{"readings":[{node, ep, type, rate, unit, value, age_s}]}` |
| `GET /mgmt` | `{"mode", "result", "node"}` of include / exclude |
| `GET /switch?node=N&on=0\|1` | `{"ok":1}`; driver mode only (403 in the probe) |
| `GET /rename?node=N&name=X` | idem (URL-encoded name) |
| `GET /heal`, `/include?start=1\|0`, `/exclude?start=1\|0` | idem |
| `GET /remove_failed?node=N` | idem; `{"ok":0,"err":"alive"}` when the node answers. Blocks the driver up to ~40 s |
| `GET /ma_config?param=P&size=S&value=V` | idem; one configuration parameter (0..3) of the meter adapter, as hdrv_p1 sets it (device tests) |

## Store (`/mnt/data/freetoon_zwave.cfg`)

    meter=6                     # the meter adapter's node
    imported=1                  # the Eneco names were taken over
    3|zw-d48b470e-003|Wasmachine|1     # node|uuid|name|state when saved

## Files

| File | What |
|---|---|
| `zwave_serial.c` | framing (SOF / ACK / NAK / CAN, checksum), retransmission, request / response |
| `zwave_proto.c` | controller and node info, node list sync, Basic Set with transmit status, include / exclude, heal, remove failed node, meter adapter choice, report decoding |
| `zwave_import.c` | the one-time import of the Eneco names and meter adapter |
| `zwave_bxt.c` | the experimental BoxTalk front (`--bxt`) |
| `zwave_store.c` | node names, meter adapter, import marker |
| `zwave_api.c` | FreeToon's local HTTP API |
| `bench.c` | self-test with a mock chip (host only) |
