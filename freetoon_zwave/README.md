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
  adapter's setup (its model and parameters read first; configuration
  parameter 5 = 1 on a v3 / v4, none on a v2; a first data request). The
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
- **The meter adapter's configuration** (which meters it reads, the pulse
  settings) is set from FreeToon's Meetadapters screen, by the adapter's
  model (v2 / v3 / v4), with every written parameter read back (section
  below, `zwave_ma.c`). Its readings are labelled by the model's layout and
  the report's rate type.
- **Not done:** S0/S2 security (the meter adapter and the plugs seen so far
  use none).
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

## The meter adapter's models and parameters (from the ReToon developer, 2026-12-09)

The map below is from the ReToon developer (2026-12-09); the v2 part agrees with
the capture above. It replaces the earlier "read-only, parameters unknown"
decision: FreeToon now sets the adapter on the own driver.

**Models** (Manufacturer Specific Report: manufacturer / product type / product id):

| Model | Ids | Seen on |
|---|---|---|
| v2 | 0x0122 or 0x0128 / 0x0000 / 0x0000 | .24 |
| v3 | 0x0130 / 0x0002 / 0x0000 | .18 (endpoints 4 / 6 import) |
| v4 | 0x0130 / 0x0002 / 0x0001 (PN 2000-0000-15-00) | |

**Configuration parameters** (v2's numbers are one lower than v3 / v4's):

| What | v2 | v3 / v4 | Values |
|---|---|---|---|
| input 2 mode | P0 | 1 | 0 off, 1 gas, 2 heat, 3 water (v4 only: a v3 with fw 0.25 does not store 3) |
| input 2 divider | P1 | 2 | gas: always 400 (hdrv_p1); the gas divider is applied on the Toon |
| input 1 mode | P2 | 3 | 0 off, 1 electricity (import), 2 solar (export) |
| input 1 divider | P3 | 4 | 4 x imp/kWh, truncated (4000 = 1000 imp/kWh) |
| digital port | - | 5 | 1 P1 (smart meter), 2 laser |
| laser divider | - | 6 | newer firmware only |

Mode 0 switches an input off (verified by the ReToon developer on v3 / v4, and
on a v2 on 2026-12-10: see "Device test on a v2" below). Dividers are 2 bytes on a v2 (as hdrv_p1 sends them) and 4 bytes on
newer adapters: the driver writes a v3 / v4 divider with the size the adapter
reports in its Configuration Report, and refuses when that size is not known.

**Endpoints** (Meter Table Monitor): v2 (6): 1 gas, 2 analog import, 3 = 1.8.2,
4 = 2.8.2, 5 = 1.8.1, 6 = 2.8.1. v3 (8): 1 gas, 2 analog import, 3 analog export
(solar), 4 = 1.8.2, 5 = 2.8.2, 6 = 1.8.1, 7 = 2.8.1, 8 heat. v4: v3 + 9 water.
OBIS x.8.1 = tariff 1 = low (hcb `elec_quantity_lt`), x.8.2 = normal (confirmed
on .18). Import / export comes from the report's rate type (1 import, 2 export),
not from the endpoint number (as ReToon does).

**What the driver does with it** (`zwave_ma.c`):
- At start (and after an include) it asks the adapter's Manufacturer Specific
  Report and reads that model's parameters (Gets only). No parameter is
  written: writing 5 = 1 at every start (until 1.0.47) switched a pulse meter's
  live power off.
- `GET /ma_config?sensors=...` takes FreeToon's (stock) sensor names
  (`p1Elec`, `analogElec`, `laserElec`, `p1Gas`, `analogGas`, `analogHeat`,
  `analogSolar`, `analogWater`), checks them against the model (laser only
  where parameter 5 exists, water only on a v4, one meter per input / port),
  writes mode then divider per input in hdrv_p1's order (input 1, then
  input 2), switches an input not chosen off (mode 0, unless it reads 0
  already), and reads every written parameter back. The input 1 divider the
  adapter has stays (4000 when none); gas always gets 400. The v3 on .18 needs
  time: 3 still read back 1 within a second of 3 = 0, and 0 at a later look (28
  Dec 2026). So a parameter is read back up to four times in 6 s, the last time
  after a new Set. Mode 1 that still reads back next to the same meter on the P1
  port is no error, the smart meter is taken first everywhere.
- The sensors `/ma_config` reports, without a save from FreeToon: one electricity
  meter. Input 1 in mode 1 may be left over with nothing connected (.18), so
  with a smart meter that counts it is `p1Elec`, else `analogElec`.
- `GET /ma_config?res=elec|solar&divider=D&type=T` writes input 1's divider
  (4 x D, truncated, as hdrv_p1); `res=gas` keeps the divider on the Toon (the
  store's `gas_divider`; taken over from `config_hdrv_p1.xml` at the first
  start when none is set).
- Readings get a role (`elec` with tariff normal / low, `elec_analog`,
  `solar`, `gas`, `water`, `heat`) from the model's layout and the rate type.
  Analog gas is shown as hdrv_p1 does: the adapter counts with 400 / 4 = 100
  pulses per m3, so the value is multiplied by 100 / the Toon-side divider
  (`raw` keeps the adapter's value). **Only after an explicit save with
  `analogGas` from FreeToon** (`ma_sensors=` in the store, written by
  `?sensors=`; a save without it clears it) and with input 2 reading back
  as gas. P0 = 1 read back or a divider in `config_hdrv_p1.xml` alone do not
  count: hdrv_p1 never turns P0 off, and .24's v2 has P0 = 1 and divider 108
  left over from a test while its gas comes from the smart meter. Without the
  save, endpoint 1 gas is the meter's own m3 (factor 1), also in the sensors
  `/ma_config` reports (`p1Gas` when gas readings come in). The imported
  divider is kept, ready for when analog gas is chosen.
- Without a known model (no Manufacturer Specific Report) nothing is written
  and FreeToon's screen stays read-only.
- In FreeToon a `water` reading (m3, and m3/h for the flow) is the second
  water source of `energy.h` (`water_source()`: after a HomeWizard / ToonWater
  meter, before Eneco's own water reader): the home and dim water tiles, the
  thermostat screen, Stats, the state frame for the web page and client Toons
  and `/api/v1/energy` show it, and the own history store keeps it as
  `water_quantity` / `water_flow`.

**Device test on a v2 (.24, Toon 1 on ReToon 1.103, FreeToon 1.0.33, 2026-12-10):**
the model was found by its id (manufacturer 0x0128 / 0 / 0). Every set below was
written and read back from the adapter (Configuration Report), a few seconds each:

| sensors | P0 | P1 | P2 | P3 | gas factor |
|---|---|---|---|---|---|
| analogElec | 0 (off) | 400 | 1 | 5999 | 1 |
| p1Elec, p1Gas | 0 | 400 | 0 (off) | 5999 | 1 |
| p1Elec, analogGas | 1 | 400 | 0 | 5999 | 0.926 (100 / 108) |
| analogSolar, p1Gas | 0 | 400 | 2 (export, solar) | 5999 | 1 |
| p1Elec, analogHeat | 2 (heat) | 400 | 0 | 5999 | 1 |

Refused before anything was written: analogWater on a v2, analogElec together with
analogSolar (one input). FreeToon's Meetadapters > Meters screen offered exactly the
v2's choices (no laser, no water), refused analog gas together with analog heat
(shared input), saved p1Elec + analogGas, and "Meters instellen" set the Toon-side
gas divider (10 L/puls: divider 100, factor 1; the adapter's P1 stays 400, as with
hdrv_p1). Afterwards the adapter was set back to P0 1, P1 400, P2 1, P3 5999.

**Still unverified on a device:** analog readings with a real meter or pulse
source (the scale of endpoint 2 / 1 vs. the dividers, and so the gas factor
above), the heat meter's units and dataset, and where a laser's readings arrive
(needs a v3 / v4). The raw `GET /ma_config?param=P&size=S&value=V` (with read
back) stays for device tests.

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
| `GET /nodes` | `{"nodes":[{node, uuid, name, generic, specific, listening, state, power_w, has_meter, meter_adapter, mfr_id, prod_type, prod_id, model}]}` (model `v2`..`v4` or `""`) |
| `GET /meters` | `{"readings":[{node, ep, type, rate, unit, value, age_s[, role, tariff, raw]}], meter_node, model}`; role / tariff / raw for the meter adapter with a known model; type `heat` for its heat input |
| `GET /ma_config` | the meter adapter: `{node, model, mfr_id, prod_type, prod_id, params:[{param, size, value}], sensors, caps, in1_divider, gas_divider, gas_divider_type, gas_factor}`; read-only, also in the probe (in driver mode it reads the model first while unknown, at most every 5 min) |
| `GET /ma_config?sensors=a,b` | driver mode only: set the sensors (FreeToon names), read back; the state above with `"ok":1\|0,"err":"..."` |
| `GET /ma_config?res=elec\|solar\|gas&divider=D&type=T` | idem: an analog meter's pulses (elec / solar in the adapter, gas on the Toon) |
| `GET /ma_config?refresh=1` | idem: read the model and parameters again |
| `GET /mgmt` | `{"mode", "result", "node"}` of include / exclude |
| `GET /switch?node=N&on=0\|1` | `{"ok":1}`; driver mode only (403 in the probe) |
| `GET /rename?node=N&name=X` | idem (URL-encoded name) |
| `GET /heal`, `/include?start=1\|0`, `/exclude?start=1\|0` | idem |
| `GET /remove_failed?node=N` | idem; `{"ok":0,"err":"alive"}` when the node answers. Blocks the driver up to ~40 s |
| `GET /ma_config?param=P&size=S&value=V` | idem; one configuration parameter raw (v2 0..3, v3 / v4 1..6; sizes 1 / 2 / 4), read back (device tests) |

## Store (`/mnt/data/freetoon_zwave.cfg`)

    meter=6                     # the meter adapter's node
    imported=1                  # the Eneco names were taken over
    gas_divider=108|10          # analog gas: pulses per m3 | stock unit id (applied on the Toon)
    ma_sensors=p1Elec,analogGas # the sensors last set from FreeToon
    3|zw-d48b470e-003|Wasmachine|1     # node|uuid|name|state when saved

## Files

| File | What |
|---|---|
| `zwave_serial.c` | framing (SOF / ACK / NAK / CAN, checksum), retransmission, request / response |
| `zwave_proto.c` | controller and node info, node list sync, Basic Set with transmit status, include / exclude, heal, remove failed node, meter adapter choice, report decoding |
| `zwave_import.c` | the one-time import of the Eneco names and meter adapter; hdrv_p1's gas divider |
| `zwave_ma.c` | the meter adapter: model, configuration (set + read back), readings by role |
| `zwave_bxt.c` | the experimental BoxTalk front (`--bxt`) |
| `zwave_store.c` | node names, meter adapter, import marker, gas divider, sensors |
| `zwave_api.c` | FreeToon's local HTTP API |
| `bench.c` | self-test with a mock chip (host only) |
