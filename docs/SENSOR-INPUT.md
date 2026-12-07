# Sensor values from outside (MQTT)

A Toon 1 has no air sensor, and many boilers report no flow or return
temperature. If you measure these elsewhere (for example with probes in Home
Assistant), you can send them to the Toon over MQTT. The Toon then shows them
as if they were its own: the air-quality label, the dim screen, the heater
page, the history graphs and the sensors it publishes to Home Assistant.

It uses the broker from **Settings → MQTT** (`/mnt/data/mqtt.cfg`).

| topic | value | accepted |
|---|---|---|
| `freetoon/toon/input/co2` | CO2 in ppm | 300 – 5000 |
| `freetoon/toon/input/tvoc` | TVOC in ppb | 0 – 60000 |
| `freetoon/toon/input/humidity` | humidity in % | 0 – 100 |
| `freetoon/toon/input/flow` | flow (aanvoer) temperature in °C | 0 – 100 |
| `freetoon/toon/input/return` | return (retour) temperature in °C | 0 – 100 |

The payload is a plain number, for example `812` or `41.5`. Values outside the
range are ignored.

- An outside value only fills a gap: the Toon's own sensor, when it has one,
  always wins.
- Send a value at least every 10 minutes. After 10 minutes without an update
  the value is dropped and the Toon shows `--` again, instead of a stale number.

## Home Assistant

One automation that sends each value when it changes, and every 5 minutes so
it does not expire while the value stays the same. Replace the entity ids with
your own sensors.

```yaml
alias: Toon sensor input
mode: queued
triggers:
  - trigger: state
    entity_id:
      - sensor.indoor_co2
      - sensor.indoor_tvoc
      - sensor.indoor_humidity
      - sensor.cv_flow_temperature
      - sensor.cv_return_temperature
  - trigger: time_pattern
    minutes: /5
actions:
  - variables:
      inputs:
        co2: sensor.indoor_co2
        tvoc: sensor.indoor_tvoc
        humidity: sensor.indoor_humidity
        flow: sensor.cv_flow_temperature
        return: sensor.cv_return_temperature
  - repeat:
      for_each: "{{ inputs | list }}"
      sequence:
        - condition: template
          value_template: "{{ states(inputs[repeat.item]) | is_number }}"
        - action: mqtt.publish
          data:
            topic: "freetoon/toon/input/{{ repeat.item }}"
            payload: "{{ states(inputs[repeat.item]) }}"
```

## Test from a shell

```
mosquitto_pub -h <broker> -t freetoon/toon/input/co2 -m 812
```
