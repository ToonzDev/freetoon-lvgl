# How stock Toon (Eneco HCBv2) handled district heating ("stadsverwarming" / Warmte, GJ)

Research date 2026-12-09. Read-only. Tags: [E] = backed by evidence (file/string/disassembly quoted),
[I] = inferred from evidence, [?] = unknown.

## Sources used
- Stock QML: `C:\Users\joop_\Documents\_Toon_Root\qresource\res\resources-static-base.rcc\`
- Feed pool: `C:\Users\joop_\Documents\_Toon_Root\www\feeds\nxt\POOL\` - extracted into
  `C:\Users\joop_\AppData\Local\Temp\claude\s\587886480234\scratchpad\ipk\`:
  hdrv-p1_1.1114, happ-pwrusage_1.878, hcb-rrd_2.236, hcb-config_1.528, hdrv-zwave_1.1661,
  firmware-ma_1.158, happ-thermstat_1.2432, tenant-eneco-nl_1.157 (strings in `*.str`, disassembly via devkitARM objdump/nm; hdrv_p1 is NOT stripped)
- Real hcb_rrd config from prod Toon 2: `C:\Users\joop_\Documents\_Toon_Root\temp\Toon2Prod_Source\config_hcb_rrd.xml`
- Translations: `C:\Users\joop_\Documents\_Toon_Root\toonsim\firmware\apps\thermostatSettings\lang\lang_nl_NL.ts`
- Web (one search): Odido business blog on Eneco/Odido IoT; Eneco Warmtewijzer 2020.

## 1. Two separate products, both called "warmte"
1. **Basic district heating (`district_heating` product option, NL "Warmte")** - heat metering only. [E]
2. **Smart district heating "SlimmeWarmte"** (`smart_district_heating_basic` / `smart_district_heating_full`) - Toon
   also *controls* the heat delivery set (valve/heat demand) through a Z-Wave module: [E]
   - "SlimmeWarmte (SWB)" = beta = **SlimmeWarmteBox**, a Qubino **ZMNHVD1** (0-10 V dimmer) driving the valve.
   - "SlimmeWarmte (ECM)" = **ECM_MODULE**, NL "slimme warmtemodule", made by "Eneco". happ_thermstat calls it
     `EnecoConnectionModule` (src/SmartDistrictHeating/domain/EnecoConnectionModule.cpp); public Odido blog calls it
     "Eneco Connected Module" with an IoT SIM that sends heat-meter readings to Eneco.
   Evidence: ThermostatSettingsApp.qml:388 `isHeaterDevice = (dev.name.indexOf("ZMNHVD") >= 0) || (dev.type.indexOf("ECM_MODULE") >= 0)`;
   lang_nl_NL.ts `heatingType-smartDistrictBeta`->"SlimmeWarmte (SWB)", `heatingType-smartDistrict`->"SlimmeWarmte (ECM)", "ECM"->"Slimme warmtemodule";
   happ_thermstat strings "Sending new heat demand status %i to ECM %s", "Sending new position %i to ECM %s",
   "Sending new room temperature %i to ECM %s", "Sending new temperature setpoint %i to ECM %s", "SlimmeWarmteBoxValvePosition", "ZMNHVD1", feature `FT_SmartDistrictHeating_usr`.

## 2. Devices that can MEASURE heat (all handled by hdrv_p1)
hdrv_p1 has device modules dev_mm.cpp (meter adapters), dev_ecm.cpp (ECM), dev_hem.cpp (Aeon HEM), dev_drm.cpp (Qubino DIN-rail). [E]

Device tables dumped from hdrv_p1 `.data` (`mm_supportedDevices` @0x123520, `ecm_init::supportedDevices` @0x12319c): [E]

| hdrv type | svc name | maker | capability word | capabilities [I: byte map below] |
|---|---|---|---|---|
| ZWAVE_HAE_METER_v2 | MeterAdapter | Prodrive | 0x00000101 | p1 + analogGas |
| **ZWAVE_HAE_METER_HEAT** | MeterAdapter | Prodrive | 0x00010001 | p1 + **analogHeat** (no gas) |
| ZWAVE_HAE_METER_v3 | MeterAdapter | Quby | 0x01010101 | p1, analogGas, analogHeat, analogSolar |
| ZWAVE_HAE_METER_v4 | MeterModule | Quby | 0x01010101 | same |
| **ZWAVE_ECM_MODULE** | EcmModule | Eneco | 0x00010101 | p1, analogGas(?), heat |

Byte map from `bxt_action_getMeasureCapabilities` disassembly (custom data bytes): +16 -> p1Elec (+p1Gas when +17 set),
+17 -> analogGas, +18 -> **analogHeat**, +19 -> analogSolar, +20 -> laserElec. That the table word lands on bytes
16..19 is [I] (fits all four entries).

So:
- **Dedicated heat meter adapter** = `HAE_METER_HEAT`, a Prodrive meter-adapter variant (same family as v2) with P1 + an
  "analog" heat sensor (UI text: "Analog sensor connection - Every heat meter", icon gj.svg). The v3 adapter and the v4
  MeterModule also offer analogHeat. "analog" = optical pulse/LED counting on the heat meter [I - same sensor class as analogGas/analogSolar].
- **ECM** advertises (from `ecm_addMeterConfigurationOptionsToXml` disassembly, `sensel_addSensor(xml, resource, sensor, types[])`): [E]
  - resource `gas`, sensor `p1`, type `Import`
  - resource `heat`, sensor **`mbusHeat`**, type `Import`
  - resource `elec`, sensor `p1`, type `ImportExport`
  i.e. ECM reads the smart meter via P1 and the **heat meter via M-Bus** (wired vs wireless M-Bus [?]).
  ECM has an "addon" with own firmware: `firmware_ma/ECM_ADDON/firmware_ecm_addon-1.3.5.gbl` (hardwareVersion `ZWAVE_ECM_MODULE-1`, Silicon Labs GBL, encrypted - no strings) and string "Communication between ECM and addon lost! Addon rebooted to try and fix it!".
  Stock QML heat sensor list only has `analogHeat` (ManualConfigurationScreen.qml:22), so mbusHeat was not user-selectable there [E]; presumably auto-configured [I].
- hdrv_zwave also knows HAE_METER_HEAT and ECM_MODULE in its device table and maps Z-Wave meter reports
  (by meterScale) to svars incl. `HeatQuantityMeter/CurrentHeatQuantity` and `HeatFlowMeter/CurrentHeatFlow` [E: zw.str].
  The exact Meter CC type/scale for heat is [?] (numbers in code, not strings).
- `ecmEndPoints` table (rodata 0xd8518): pairs (subdevType, x) = (7,2)(5,2)(8,2)(6,2)(2,0x20)(1,0x18); heat = subdevType 2 with 0x20 - meaning of x (endpoint? mask?) [?].
- No Kamstrup/other brand names found anywhere [E: negative].

## 3. Data path
```
heat meter --(optical pulses | M-Bus)--> HAE_METER_HEAT / MA v3 / MM v4 / ECM (Z-Wave)
  -> hdrv_zwave: node svc HeatQuantityMeter, var CurrentHeatQuantity (also HeatFlowMeter/CurrentHeatFlow exists)
  -> hdrv_p1: sub-device type 2 "heat" (intAddr "heat"), re-published on its output device as
     HeatQuantityMeter/CurrentHeatQuantity (svars_HeatQuantityMeter); connectedInfo dataset has heat_status, heat_smartMeter
  -> hcb_rrd logger heat_quantity (deviceSvc HeatQuantityMeter, deviceVar CurrentHeatQuantity)
  -> (a) hdrv_p1 "rest"/RestCall insights: /insights/home/district-heat/consumption/quantity/{unit|price}/{hours|days|...}
         = diff(source(heat_quantity.5yrhours,fillNans,fillZeros)) [* tariff for price]
     (b) happ_pwrusage: handleHeatQuantityUpdate -> dataset "heatUsage" (dayUsage, dayCost, avgDayValue, isSmart),
         HeatBilling / gotHeatSJV / gotheatTariff / gotHeatMonthFractions, benchmark heatUser/districtHeat
  -> QML
```
Evidence: hdrv_p1 strings 4128-4130 (query formulas), 4145 `district-heat`, 4463-4464, 4634-4635, 13775;
happ_pwrusage strings 822/3416 `handleHeatQuantityUpdate`, 3776 `heatUsage`, 4121/4139/4140;
EnergyInsights.qml builds `/insights/home/<utility>/<origin>/<type>/<unit|price>/<interval>` and sends BxtMessage ACTION_INVOKE to hdrv_p1 service `rest`, action `RestCall`. [E]
The hdrv_zwave->hdrv_p1 hop for heat specifically is [I] (it is the same mechanism as gas/elec).

Subdevice enum (from `ut_intAddrToSubdevType` / `ut_subdevTypeToIntAddr`): 1 gas, **2 heat**, 3 solar, 4 water,
5 elec_received_nt, 6 elec_received_lt, 7 elec_delivered_nt, 8 elec_delivered_lt, 9 elec_house_nt,
10 elec_house_lt, 11 elec_delivered_total, 12 elec_received, 13 elec_delivered. [E]

## 4. hcb_rrd logger (real, from prod Toon 2 config_hcb_rrd.xml lines 133-152) [E]
```
<name>heat_quantity</name> <internalAddress>heat_quantity</internalAddress>
<deviceUuid>placeholder</deviceUuid> <deviceVar>CurrentHeatQuantity</deviceVar> <deviceSvc>HeatQuantityMeter</deviceSvc>
<sampleType>integer</sampleType> <sampleOffset>60</sampleOffset>
rra 5yrhours: binLength 3600, bins 43830, consolidator last
rra 10yrdays: binLength 86400, bins 3653, consolidator last
```
- Identical shape to gas_quantity. Exists even on a gas customer, bound to `placeholder` (hdrv_p1 rrd.c "Create missing RRD for key=%s", then SetObjectConfig/SetRrdDeviceUuid to bind) [E strings, I flow].
- **No heat_flow logger** in the config, and insights only queries heat *quantity*, so the hour tile uses hourly quantity diffs (like gas with smart meter) [E].

## 5. Units and dividers
- Stored value is a cumulative counter, integer; QML divides every non-cost insights value by 1000
  (GraphApp.qml:536 `x.value / 1000`), and GraphHeatTodayTile.qml:20 `dayUsage / 1000 + " GJ"`, HeatRecoveryApp.qml:49 `amount / 1000 ... " GJ"`. So **heat_quantity is in MJ, displayed as GJ** [I, strong: same /1000 gives Wh->kWh and litre->m3 for elec/gas].
- Default divider from `ut_getDefaultDividerByType` float table @0xe6508: gas 100.0, **heat 1000.0**, solar 10000.0, water 1000.0, else 1000.0 [E].
  `ut_getDefaultDividerTypeByType`: gas/water 10, solar 4, heat 0 (= pulses per unit) [E]. So analog heat = 1000 pulses/GJ = 1 pulse per MJ [I].
- `mm_getDividerConfigurable` returns 0 for heat [E]; QML Constants.js `cValueUnits` has no "heat" entry [E] -> **heat divider not user-configurable** in stock.
- Rounding: hour tiles 3 decimals when < 1 GJ (GraphApp.qml:567); status-usage screen 2 decimals for heat [E].
- Divider is sent to the adapter firmware ("Sending divider with size=4 for new HAE_METER_v3 / HAE_METER_v4 firmware") [E]; whether the HAE_METER_HEAT/ECM report already-scaled MJ is [I].

## 6. Config keys / feature flags
- Product options (from happ_scsync): `district_heating`, `smart_district_heating_basic`, `smart_district_heating_full` [E: Globals.qml:256-258, GraphApp.qml:25, hdrv_p1 4702-4704].
  hdrv_p1 logs "Variants of district heating --> distHeat=%i | sdhFull=%i sdhBasic=%i", "Drv_context po_districtHeat --> %i";
  happ_pwrusage "po_districtHeat". "AUTODETECT invalid MA for product option heat" = meter-adapter autodetect checks the adapter can do heat [E].
- Agreement: StatusUsageApp `agreementDetailsDistrictHeating` switches secondary energy gas->heat [E].
- Heating source type (thermstat): `heatingType-district`, `heatingType-smartDistrictBeta`, `heatingType-smartDistrict` [E]. Choosing SlimmeWarmte can only be undone by factory reset (lang text) [E].
- Sensor config (hdrv_p1 SetSensorConfiguration / GetSensorConfiguration): sensor `analogHeat` (or `mbusHeat` on ECM), resource `heat`; per-resource `meterType`, `divider`, `dividerType` [E].
- hdrv_p1 data-sync keys `qttyDataSyncTime%02i` / `flowDataSyncTime%02i` exist (generic) [E].
- No config_hdrv_p1.xml from a heat customer available [?].
- happ_thermstat feature `FT_SmartDistrictHeating_usr` [E].

## 7. UI screens (stock QML)
- graph: GraphHeatTodayTile, GraphEuroHeatTodayTile, GraphHeatDayTile (unit "GJ"), GraphEuroHeatDayTile, GraphHeatHourTile;
  GraphScreen heat tab (`heatTabButton.visible = app.hasDistrictHeating`, energy button "GJ", restArgs.utility "district-heat") [E].
- statusUsage: GasOrHeatEuroTile, StatusUsageScreen (`heat:"GJ"`), uses `data["district-heat"]` [E].
- eMetersSettings: heat meter in overview (icon gj.svg, "Heat meter"), ManualConfigurationScreen heat page (only analogHeat), CONFIG_STATUS.HEAT bit 3 [E].
- benchmark: GJ mode, `heatUser` [E].
- thermostatSettings: DistrictHeatingTypeSelectScreen, DistrictHeatingRemoveDeviceScreen, AddDeviceScreen state "smartHeatModule" ("Install ECM"), HeatingFrame [E].
- thermostat: smart-heat popups ("Waarom staat de verwarming al aan?" - Eneco staggers district-heat start); heatingOverview "Smart heating" score app [E].
- Colors `graphGasDistrictHeat(Selected)` shared with gas [E].

## 8. Still unknown
- Physical form of the "analog" heat sensor on HAE_METER_HEAT (optical LED pulse? reed?), and pulses per MJ on real meters.
- Whether ECM M-Bus is wired M-Bus or wireless M-Bus (OMS); which heat-meter brands (Eneco manuals mention e.g. Landis+Gyr Ultraheat 2WR5 for manual reading only).
- Z-Wave product/manufacturer IDs of HAE_METER_HEAT and ECM_MODULE (numeric, not in strings; need hdrv_zwave table disassembly).
- Z-Wave Meter CC type/scale used for heat (likely Meter type 4 "heating", but unverified).
- Meaning of `ecmEndPoints` second column (0x20 for heat, 0x18 gas, 0x2 elec).
- Whether CurrentHeatFlow was ever logged/shown (no logger, no QML use found).
- How ECM valve commands are encoded on Z-Wave (happ_thermstat EnecoConnectionModule::SendValvePosition / SendHeatDemandStatus / FixedPoint) - out of scope here.
