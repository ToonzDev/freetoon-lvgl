# FreeToon web API

FreeToon runs a small web server on every Toon, at **port 10081**:

```
http://<toon-ip>:10081/
```

That one server carries the web remote (the page at `/`), the setting pages
(`/ha`, `/agenda`, `/postnl` …), the JSON API below, and the link between a
master Toon and its client Toons. This file lists what is there for your own
scripts, Home Assistant, Node-RED and the like.

- Messages and doorbell from outside: see [NOTIFY.md](NOTIFY.md) (in Dutch), which this file only summarises.
- Sources: `lvgl_ui_recovered/src/pwa_server.c`. The routes are in `dispatch()`.

## Access

There are four kinds of endpoints.

### 1. Normal endpoints: the web login

**Settings → Web → Login** (`pwa_login_enabled`) decides:

- **Login off** (default): every endpoint is open to anyone on your LAN. Keep port 10081 off the internet.
- **Login on**: a request needs the `ft_sess` cookie, which you get as follows:
  ```
  curl -c jar -d 'user=<name>&pass=<password>' http://<toon-ip>:10081/login
  curl -b jar http://<toon-ip>:10081/api/v1/state
  ```
  - A session lasts 30 days. The Toon keeps 8 sessions; a 9th login pushes out the oldest.
  - Without the cookie, a page answers with a redirect to `/login`.
  - Until a password is set, everything redirects to `/set-password`.
  - `/logout` ends the session.

### 2. Token endpoints: messages from outside

`/api/notify`, `/api/doorbell` and `/api/sonos/say` never use the login. They
use the token from **Settings → Meldingen van buiten** instead:

- The feature must be on (`notify_enabled`).
- The caller must have a private IPv4 address (10.x, 172.16–31.x, 192.168.x, 127.x).
- The token goes in one of these places:
  - the header `X-FreeToon-Token: <token>`;
  - the header `Authorization: Bearer <token>`;
  - the JSON body, as `"token":"<token>"`.

A wrong or missing token gets `401`. The feature off, or a caller outside the LAN, gets `403`.

### 3. Local-only endpoints

These are for FreeToon's own processes and peers. The login does not apply,
but the source address is checked:

| Endpoint | Who may call it |
|---|---|
| `/api/v1/solar/source` | loopback only (the solar helper on the Toon itself) |
| `/api/v1/domoticz/device?idx=` | loopback only |
| `/api/v1/boiler/remote` | private IPv4; when this Toon is a client of a master given by IP, only that master |
| `/api/v1/marketplace/...` | open (marketplace app daemons on the Toon post their tile state here) |
| `/logs`, `/log`, `/api/log`, `/diag`, `/ketellog` | open (diagnostics) |
| the stock calls below (`/happ_thermstat` …) | private IPv4, and only with **Toon-API voor Domoticz e.d.** on |

### 4. The original software's calls (Domoticz e.d.)

Tools such as the Domoticz Toon plugin, Home Assistant's toon_climate,
toon_smartmeter and toon_boilerstatus, and the Homey app Open Toon (address
`<toon-ip>:10081`) read and set the thermostat with the
calls of the Toon's original software on port 80. On ReToon those programs
are gone. FreeToon answers the same calls on port 10081, in the same JSON
shape and with the same `Content-Type` (`text/javascript; charset=utf-8`,
`text/plain` for the `.txt`), from its own state. Set the tool's port to 10081.

- Off by default. Switch on in **Settings → Webtoegang → Toon-API voor Domoticz e.d.** (`stock_api=1`).
- No login, as on the original software; only callers with a private IPv4 address. Switched off, the calls get `404`.
- On the original software port 80 keeps working as before; 10081 then gives FreeToon's view of the same data.

| Call | Answer |
|---|---|
| `GET /happ_thermstat?action=getThermostatInfo` | `currentTemp`, `currentSetpoint` (centi-degrees), `programState`, `activeState`, `nextProgram`, `nextState`, `nextTime`, `nextSetpoint`, `burnerInfo` (0 off, 1 heating, 2 hot water, 3 pre-heating), `currentModulationLevel`, `currentInternalBoilerSetpoint`, `otCommError`; all as strings |
| `GET /happ_thermstat?action=setSetpoint&Setpoint=2050` | a temporary setpoint (centi-degrees, 500–3000; decimals such as `2010.0000000000002` are rounded) → `{"result":"ok"}` |
| `GET /happ_pwrusage?action=GetCurrentUsage` | `{"result":"ok","powerUsage":{"value":443,"avgValue":443,"meterReading":<Wh normal>,"meterReadingLow":<Wh low>,"dayUsage":<Wh today>,"dayLowUsage":0,"isSmart":1},"powerProduction":{"value":0,…},"gasUsage":{"value":<L last hour>,"avgValue":…,"meterReading":<litres>,"isSmart":1}}`; `null` where not known. Today is not kept per tariff: all of it is in `dayUsage`. |
| `GET /happ_thermstat?action=changeSchemeState&state=<s>[&temperatureState=<p>]` | `0` program off, `1` program on, `2` with `temperatureState` 0–3 (Comfort, Thuis, Slapen, Weg): that preset until the next program block (in manual mode: the preset's temperature), `3` holiday (Weg until changed) |
| `GET /hcb_config?action=getObjectConfigTree&package=happ_thermstat&internalAddress=thermostatStates` | the preset temperatures: `{"states":[{"state":[{"id":["0"],"tempValue":["2150"],…}]}]}` |
| `GET /hdrv_zwave?action=getDevices.json` | the meter as a meter adapter's devices, on node `<n>` (the real adapter's node, else the lowest from 2 that no plug uses): `<n>.1` gas (`CurrentGasQuantity`, litres); electricity (`CurrentElectricityQuantity` Wh, `CurrentElectricityFlow` W) on Toon 2 (type `HAE_METER_v4_<sub>`) `.4` / `.6` delivered normal / low, `.5` / `.7` received normal / low; on Toon 1 (type `HAE_METER_v2_<sub>`) `.3` / `.5` and `.4` / `.6`. Then this Toon's Z-Wave switches and plugs: `dev_<node>` with `TargetStatus` (0/1) and `CurrentElectricityFlow`. Unknown values are `"NaN"`. A client Toon has no meter totals and lists only its own plugs: point the tool at the master. |
| `POST /hdrv_zwave` (form) | `action=basicCommand&nodeID=<node>&state=0\|1` switches one of this Toon's plugs; `action=GetBasic&nodeID=<node>` is accepted (the list stays current) |
| `GET /hcb_rrd?action=getRrdData&…` | the same as `/api/rrd` below |
| `GET /boilerstatus/boilervalues.txt` | `{"sampleTime":"2026-12-18 10:08:58","boilerPressure":1.40,"boilerSetpoint":41.9,"boilerModulationLevel":0,"boilerOutTemp":41.0,"boilerFlowTemp":41.0,"boilerInTemp":37.5,"boilerReturnTemp":37.5}`: flow and return under both names (the boilerstatus app's and the Domoticz plugin's), known values only |
| `GET /tsc/tscSettings.userSettings.json` | `404`, as on a Toon without it |

### Conventions

- Request bodies are JSON (`Content-Type: application/json`). The form pages under the HTML pages section are the exception.
- Responses:
  - `/api/v1/...` answers `{"ok":true}` or `{"error":"..."}`, with a proper HTTP status.
  - The older `/api/...` endpoints answer `{"ok":1}` or `{"err":"..."}`.
- Every JSON response carries `Access-Control-Allow-Origin: *`, and `OPTIONS` preflight is answered. A browser page on another host can therefore call the API, but only when the login is off.
- Temperatures in the v1 API are degrees as floats (`20.5`). The older endpoints sometimes use centi-degrees (`2050`); that is said where it applies.
- The thermostat states have the same numbers everywhere:

| Number | State |
|---|---|
| `0` | Comfort |
| `1` | Home (Thuis) |
| `2` | Sleep (Slapen) |
| `3` | Away (Weg) |
| `-1` | Manual (no program state) |

---

## Status: the v1 API

The stable part of the API. Use this one in new integrations.

### `GET /api/v1/state`

Everything at once:

```json
{
  "system":     {"version":"1.0.34","hardware":"toon2","theme":"dark"},
  "thermostat": { ... as /api/v1/thermostat ... },
  "boiler":     { ... as /api/v1/boiler ... },
  "sensors":    { ... as /api/v1/sensors ... },
  "energy":     { ... as /api/v1/energy/live ... }
}
```

### `GET /api/v1/thermostat`

```json
{"room_temp":20.31,"setpoint":20.50,"ch_setpoint":38.00,
 "active_state":1,"program_state":1,"burner_on":1,"dhw_on":0,
 "connected":1,"ot_comm_error":0}
```

- `active_state`: the state as listed under Conventions.
- `program_state`: 1 when the weekly program runs, 0 when it does not.
- `ch_setpoint`: the flow temperature the boiler was asked for.

### `GET /api/v1/boiler`

```json
{"protocol":"opentherm","modulation_pct":32.0,"inlet_temp":41.20,
 "outlet_temp":48.75,"water_pressure":1.62,"burner_on":1,"dhw_on":0,
 "comm_error":0}
```

### `GET /api/v1/sensors`

These are the Toon 2's own sensors:

```json
{"humidity":48.0,"eco2":612,"tvoc":85,"air_quality":"good"}
```

### `GET /api/v1/energy/live`

```json
{"power_w":412.0,"kwh_import_t1":10234.512,"kwh_import_t2":9876.003,
 "kwh_import_total":20110.515,"kwh_export_total":3021.200,
 "gas_m3":4321.123,"gas_hour_m3":0.120,"voltage_l1":231.4,
 "current_l1":2.10,"tariff":2,"connected":1,
 "water_connected":1,"water_lpm":0.00,"water_m3":512.345,"water_today_l":143}
```

- `tariff`: 1 = low, 2 = normal.
- `t1` and `t2` follow the meter's own numbering.

### `GET /api/v1/events` (Server-Sent Events)

A live stream:

- Right after you connect, one `state` event carries the full `/api/v1/state`.
- After that, an event comes only for a part that changed, at most once a second. Each carries that part's JSON:
  - `thermostat`
  - `boiler`
  - `sensors`
  - `energy`

```
event: thermostat
data: {"room_temp":20.31,"setpoint":21.00,...}
```

```js
const es = new EventSource('http://<toon-ip>:10081/api/v1/events');
es.addEventListener('thermostat', e => console.log(JSON.parse(e.data)));
```

### Control (v1)

| Request | Body | Effect |
|---|---|---|
| `POST /api/v1/thermostat/setpoint` | `{"value":20.5}` | Sets the temperature (a manual change, like turning the dial). |
| `POST /api/v1/thermostat/state` | `{"state":1}` | Switches to a state; `-1` is manual. |
| `POST /api/v1/boiler/mode` | `{"mode":0}` | `0` = OpenTherm, `1` = on/off. |

```
curl -X POST -H 'Content-Type: application/json' \
     -d '{"value":20.5}' http://<toon-ip>:10081/api/v1/thermostat/setpoint
```

---

## Thermostat: program, presets, schedule, heating

These are the endpoints the web remote uses. They follow the home screen
closely.

### `POST /api/setpoint`

`{"value":20.5}`: the same as the v1 setpoint.

### `POST /api/program`

Give exactly one of the four keys:

| Body | Effect |
|---|---|
| `{"resume":1}` | Back to the weekly program. |
| `{"hold":0..3}` | Hold a state; it stays until you change it. |
| `{"preset":0..3}` | Tap a preset, as the buttons on the home tile do: a temporary change until the next program switch. |
| `{"state":0..3}` or `{"state":-1}` | Set the state directly. |

### `GET /api/presets`, `POST /api/presets`

The temperatures of Comfort, Home, Sleep and Away, in centi-degrees:

- `GET` answers `{"presets":[2000,1900,1600,1500]}`. A `-1` means the thermostat gave no value.
- `POST {"state":0..3,"centi":500..3000}` sets one of them.

### `GET /api/schedule`, `POST /api/schedule`

The weekly program, as a list of blocks:

```json
[{"state":1,"start_day":0,"start_hour":6,"start_min":30,
  "end_day":0,"end_hour":8,"end_min":0}, ...]
```

- Days run from 0 (Monday) to 6 (Sunday).
- `POST` replaces the whole list in one go. Send it back in the same form.
- The on-screen program editor uses the same data, so a change shows on the Toon at once.

### `POST /api/heating`

Give one or more of these keys:

| Key | Values |
|---|---|
| `offset` | `-6`..`6` (temperature offset) |
| `preheat` | `0` or `1` (smart preheat) |
| `ch_type` | `3` = OpenTherm, `0` = on/off |
| `ch_max` | maximum flow temperature |
| `ch_rate` | heating rate |

A client Toon answers `409`: send this to the master.

### `POST /api/hvac` (ReToon only)

`{"on":0|1}` turns the heating off or on as a whole.

---

## Energy and history

### `GET /api/rrd?<query>`

History from the Toon's loggers, in the format of `hcb_rrd`, with the same
parameters:

| Parameter | Meaning |
|---|---|
| `loggerName` | e.g. `elec_quantity_nt_orig`, `gas_quantity`, `thermstat_realTemp` |
| `rra` | resolution: `5min`, `10yrhours`, `10yrdays`, `5yrhours`, `30days` … |
| `from`, `to` | Unix time in seconds; `from` without `to` = up to now |
| `samples` | maximum number of points |
| `readableTime` | `1` for date strings as keys instead of seconds |

```
GET /api/rrd?loggerName=gas_quantity&rra=10yrdays&from=1733000000&to=1733900000&readableTime=1
→ {"2026-12-01 00:00:00": 4310.2, ...}
```

- On ReToon and on Toons with FreeToon's own history store, FreeToon answers itself.
- On stock firmware, the request goes to the Toon's `hcb_rrd` unchanged.

### `GET /api/daytemp`

The average outdoor temperature of every day, ten years back, of the KNMI station nearest to the weather location (the Toon uses
them for **Gas → Per graaddag** and the monthly report). Plain text:

```
daytemp-toon 1 1 0 260 De Bilt
daytemp 1 260 20160101 4012
41 54 69 57 68 ...
end
```

- First line: version, state, busy, station, name. State: `0` nothing yet, `1` fine, `2` no weather location, `3` no
  station within 75 km, `4` the server could not be reached. Busy `1`: the Toon is fetching them now, ask again in a
  few seconds.
- Then, when there are temperatures: version, station, first day, number of days, and one value per day in 0.1 °C (`-` =
  none). A day runs from 0 to 24 h UTC.
- The Toon only fetches them when something asks. Source: KNMI, CC BY 4.0.

### `GET /api/plugs`

The smart plugs, as the Stats screen lists them:

```json
{"plugs":[{"logger":"...","q":"...","dev":"...","name":"Wasmachine",
           "hw":0,"w":3.2,"hp":0}]}
```

- This covers Z-Wave plugs and HomeWizard sockets that have a history logger.
- `w` is the live power in watts.

---

## Devices and switches

| Request | Body | Effect |
|---|---|---|
| `POST /api/zwave/switch` | `{"uuid":"...","on":1}` | Switches a Z-Wave plug. |
| `POST /api/hw/socket` | `{"i":0,"on":1}` | Switches a HomeWizard socket (index as in the settings). |
| `POST /api/ha/toggle` | `{"id":"light.kitchen"}` | Toggles a Home Assistant entity. Only entities added in the device manager are accepted. |
| `POST /api/dz/toggle` | `{"idx":12}` | Toggles a Domoticz device. |
| `POST /api/homey/toggle` | `{"id":"..."}` | Toggles a Homey device. |
| `POST /api/curtain` | `{"action":"open"}` | `open`, `close` or `stop` for the curtain entity from the settings. |
| `POST /api/vent` | `{"speed":0..255}` or `{"cmd":"low"}` | Controls the ventilation. `cmd` is one of `low`, `medium`, `high`, `auto`, `timer1`, `timer2`, `timer3`. |

---

## Messages, doorbell, Sonos (token)

This is a summary; see [NOTIFY.md](NOTIFY.md) for all fields and examples.

| Request | Body | Effect |
|---|---|---|
| `POST /api/notify` | `{"title":"...","text":"...","priority":"normal","icon":"door","timeout":60,"id":"x"}` | Shows a message on the screen. `{"id":"x","clear":true}` removes it again. |
| `POST /api/doorbell` | (empty) | Opens the doorbell popup with the camera image from the settings. |
| `POST /api/sonos/say` | `{"text":"...","room":"Keuken","volume":30}` | A Sonos speaker reads the text out loud. |

Details of `/api/sonos/say`:

- `room` and `volume` may be left out.
  - Without `room`, every room speaks.
  - `volume` runs from 0 to 100.
- Answers:
  - `200 {"ok":true,"rooms":"Keuken"}`;
  - `409` for an unknown room, with the known rooms listed;
  - `502` when no speaker can be reached.
- It takes at most 10 requests a minute.

### `POST /api/inbox/delete`

`POST /api/inbox/delete {"uuid":"..."}` removes a message from the Toon's
inbox.

---

## Marketplace apps

| Request | Body | Effect |
|---|---|---|
| `POST /api/install` | `{"id":"sonos"}` | Installs a marketplace app. It runs in the background; the new tile shows up in the next `/api/state/stream` frame. |
| `POST /api/uninstall` | `{"id":"sonos"}` | Removes it. |
| `POST /api/v1/marketplace/apps/<id>/state` | `{"value":"21.3","subtitle":"...","alert":"...","title":"..."}` | Sets what the app's home tile shows. Every field may be left out. App daemons use this; your own script may too. With the web login on, a script that does not run on the Toon itself needs a session (log in first). |

---

## Packages

The package list that feeds the PostNL/DHL tile.

| Request | Effect |
|---|---|
| `GET /api/packages` | The list, as JSON. |
| `POST /api/packages` | Adds one (see below). |
| `POST /api/packages/<id>/receive` | Marks one as received: `{"actual_place":"keuken"}`. |
| `DELETE /api/packages/<id>` | Removes one. |
| `POST /api/email` | Reads an order e-mail and adds the package found in it (see below). |

`POST /api/packages` takes these fields; all of them may be left out:

```json
{"label":"Schoenen","eta":"2026-12-12","url":"...","place":"brievenbus",
 "source":"manual","tracking":"3S...","postal_code":"1234AB",
 "merchant":"Zalando","order_id":"...","status":"pending"}
```

- A new package also shows a message on the screen.
- `source` defaults to `manual` and `status` to `pending`.

`POST /api/email` takes `{"from":"...","subject":"...","body":"..."}`, as
Home Assistant's `imap_content` event gives it:

- FreeToon passes it to `/mnt/data/parse_email.py`.
- That script finds the merchant, the order and the status, and posts the result to `/api/packages`.
- The script's output comes back as the answer.

---

## Settings and updates

### `GET /api/settings`, `POST /api/settings`

- `GET` gives the settings as one flat JSON object, for example:
  - `auto_dim_enabled`, `active_brightness`, `dim_brightness`;
  - `weather_location`;
  - `mqtt_host`, `ha_host`;
  - `doorbell_camera`;
  - `calendar_ics_url`;
  - `tile_rotate_members` (the web remote's single list = page 2, tile 1; the other tiles are set on the Toon, in Tegelindeling);
  - `client_mode`, `master_host`;
  - `home_theme`.
- `POST` takes any subset of the same keys, stores it, and applies it at once.
- Passwords and tokens are never in the `GET` output. They can only be written.

### `GET /api/update/status`

```json
{"build":"1.0.34","available":1,"latest":"1.0.35","channel":0,"last_check_ok":1}
```

`last_check_ok` is 1 when the last check got a release from GitHub. When it is 0, `available` and `latest` are from an earlier check.

### `POST /api/update`

Starts the update to the newest release now, the same as **Update now** on
the Toon. It runs in the background; the answer comes at once.

---

## The older status stream (web remote)

The web remote and client Toons use these. They stay, but the v1 API above is
the better choice for new work.

- `GET /api/state`: one large JSON snapshot of the home screen, including tiles, weather, integrations and the agenda.
- `GET /api/state/stream`: Server-Sent Events. It sends `data: {...}` with that snapshot whenever it changes, and `: keepalive` every ~10 s.
- `GET /api/radar.gif`: the latest rain radar GIF (Buienradar), as the weather screen shows it.
- `GET /api/tile?z=&x=&y=`: OpenStreetMap map tiles, fetched through the Toon (for the Life360 map).
- `GET /api/animation?effect=balloons&duration=25`, or `POST /api/animation {"effect":"balloons","duration":25}`: shows a screen animation. `{"action":"stop"}` (or `?stop=1`) stops it.

---

## HTML pages and diagnostics

These are meant for a browser, not for scripts:

| Path | What |
|---|---|
| `/` | the web remote |
| `/maand`, `/maand?m=2026-11` | the monthly report, a page to read and print (`month_report.c`); Dutch or English as the Toon |
| `/jaar`, `/jaar?j=2026` | the yearly report: the same for a year, per month and next to the year before |
| `/ha`, `/homey`, `/client`, `/agenda`, `/postnl`, `/solar`, `/schema`, `/telegram` | setting pages; their forms post back to the same path, and only from the same origin |
| `/foto` | the own photo for behind the dim screen: the browser cuts it to the size of the screen and sends it to `POST /api/dimphoto` (body: a JPEG of at most 2 MB; answers `{"ok":true}` or `{"ok":false,"error":"..."}`; only from the same origin). `GET /api/dimphoto` gives that photo back (404: there is none) |
| `/logs` | log viewer |
| `/log?file=...` | raw log: `toonui.log`, `toonui.log.1`, `ui_launcher.log`, or `integration-<id>.log` for a marketplace app |
| `/diag` | diagnostics page |
| `/ketellog` | boiler log; start and stop it with `POST /ketellog/start` and `POST /ketellog/stop` |
