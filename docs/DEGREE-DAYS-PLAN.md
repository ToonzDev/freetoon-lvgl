# Gas use corrected for the weather (degree days)

Status: steps 1 (calculation, server) and 2 (the Toon fetches the temperatures) built 28 Dec 2026; no screen uses
them yet. For FreeToon developers.

## Why

Statistieken shows gas in m³. A mild winter always looks economical and a cold one wasteful, so the chart
cannot answer the question people have: did the new boiler setting, the insulation or the lower setpoint
help?

Dividing the gas by how cold it was answers it. An example with made-up numbers:

| Winter | Gas | Weighted degree days | m³ per degree day |
|---|---|---|---|
| 2024/2025 | 1000 m³ | 2500 | 0.40 |
| 2025/2026 | 1050 m³ (+5 %) | 2800 | 0.375 (**-6 %**) |

More gas was used, but the house did better.

## What the user sees

In **Statistieken → Gas** a third button next to **Verbruik** and **Euro**: **Per graaddag**. With it on:

- **Dit jaar** becomes **Deze winter**: October to April, this winter in colour next to last winter in grey,
  the same picture as Dit jaar has now. The arrows go back one winter at a time.
- **Jaren** becomes **Winters**: one bar per winter.
- The other periods are greyed out. A single day or week says too little (see "How far to trust it").
- On the left: the figure so far, last winter's figure over the same dates, and the difference.

```
Gas per graaddag
Okt t/m 25 dec
0,38 m³
[Verbruik] [Euro] [Per graaddag]
Zelfde periode vorige winter:
0,40 m³ (-5%)
Bron temperatuur: KNMI, De Bilt
```

A tap on the figure explains it in one sentence: "Zoveel gas gebruikt je huis voor elke graad dat het
buiten kouder is dan 18 °C, per dag. Lager is zuiniger."

The running winter is always compared with the same dates of last winter, never with the whole of it.

## The calculation

For each day, with `T` the average outdoor temperature of that day:

```
degree days          = max(0, 18 - T)
weighted degree days = degree days x 1.1 (Nov-Feb), 1.0 (Mar, Oct), 0.8 (Apr-Sep)
```

These are the usual Dutch weighted degree days. The weight accounts for the sun, which helps less in winter.

For a period:

```
figure = (gas used - baseload x days) / sum of weighted degree days
```

- **Baseload** is hot water and cooking: the average gas per day in the July and August before that winter.
  When that summer is not complete, the nearest one that is. Without any complete summer it is 0 for every winter,
  so a comparison stays fair.
- **Gas used** is added up between one meter reading (`gas_quantity`, `10yrdays`) and the next. A stretch only
  counts when every day in it has a temperature. A gap, or a meter that was replaced, so drops out of the gas
  **and** the degree days, and does not bend the figure. Days on which the Toon was off do count, as soon as there
  is a reading after them.
- **Days line up.** The history's day bins are aligned to UTC, and KNMI's days run from 0 to 24 UT. Each bin
  is labelled with its **end**, so the bin of 26 Dec 00:00 UTC belongs to KNMI's 25 Dec.
- A month with fewer than 60 weighted degree days, or of which less than 80 % counts, shows no bar.

### Checked against real data

Tried on one house with eight winters of gas history in FreeToon, with the temperatures of De Bilt. The share
of the week-to-week difference in gas use that each variant explains (R²):

| Variant | All weeks | October to March |
|---|---|---|
| Plain degree days, base 18 °C | 0.91 | 0.81 |
| **Weighted degree days, base 18 °C** | **0.95** | **0.85** |
| Temperature corrected for wind, base 18 °C | 0.91 | 0.86 |

Other base temperatures (14 to 21 °C) change little. Weighted degree days are the simplest variant that does
well, and people can compare the result with their energy company's figures. One house is thin evidence:
try a few more before release (see step 1).

## How far to trust it

The figure also moves with sun, wind, visitors, a week away or a wood stove. In the same house, the figure of
the weeks before a date was compared with that of the weeks after it, for every possible date in November to
March:

| Weeks before and after | Half of the differences were below | 90 % were below |
|---|---|---|
| 2 | 8 % | 20 % |
| 4 | 6 % | 15 % |
| 8 | 6 % | 10 % |

So "6 % better since 1 December" means nothing after four weeks. Rules that follow from this:

- No figure per day or per week.
- No percentage until the running winter has 8 weeks of data. Before that: "Nog te kort om te vergelijken".
- No colours or praise for a difference under 10 %: the text is then "ongeveer gelijk".

## Where the temperature comes from

FreeToon has no usable history of the outdoor temperature. `templogger.c` keeps the last 24 hours, and stores
the "feels like" temperature when that is what the user chose to show. So the daily averages have to be fetched,
which has one big advantage: the feature works from day one, for all the gas history already on the Toon.

| Source | For | Against |
|---|---|---|
| KNMI daily data, fetched by each Toon | official, 47 stations, no key, 5 years is 41 KB | KNMI announces that automatic bulk access to this service will stop; the replacement needs a key |
| Open-Meteo, fetched by each Toon | no key, exact place, up to today | free for non-commercial use only, with a limit per day; gets every user's coordinates |
| **KNMI through the FreeToon server** | two requests a day for all Toons together; the key stays on the server; one place to change when KNMI changes | the feature stops updating when the server is gone |

**Chosen: KNMI through the FreeToon server**, the one that already makes the English weather report
(`server/weather-en`). When it is unreachable nothing breaks: the Toon has its own copy, and only the newest
days are missing. Open-Meteo is the fallback if KNMI or the server ever goes away.

**On the server** (`server/daytemp/`, a daily timer):
- It fetches the ten years of history from KNMI **once**. After that it asks for the last 14 days only, once a
  day for all stations together, which also picks up KNMI's later corrections. It uses the KNMI Data Platform
  with a free key, which stays on the server.
- `stations.txt`: number, latitude, longitude and name of every station a Toon can choose: 33 now. A station needs
  two nearly complete years, so one that moved (Arcen to Horst, 2025) drops out and its successor comes in later.
- `<station>.txt`: the first date, then one number per day in 0.1 °C, ten years in 14 KB.

The exact format is in [server/daytemp/README.md](../server/daytemp/README.md).

**On the Toon** (`daytemp.c`):
- It picks the station nearest to the weather location itself, and stays with it for as long as the server offers
  it. Its coordinates are not sent; the server only sees which station is asked for.
- **Only when a screen asks.** A Toon whose user never opens this view fetches and writes nothing. When the view
  opens and the copy is behind, it fetches a new one on a worker thread, at most once an hour, and keeps it as
  `/mnt/data/freetoon_daytemp.txt` (15 KB). The view shows the copy at once.
- The answer comes over plain HTTP, so it is checked: whole, the right station, every value between -30 and
  +40 °C, no days still to come. A file that fails is dropped and the old one stays.
- KNMI's data runs about two days behind. The figure is calculated up to the last day that has both a
  temperature and a gas reading, and the screen shows that date.
- KNMI's licence (CC BY 4.0) asks for its name: "Bron temperatuur: KNMI" on the screen and in the manual.

## When it is not shown

- **No gas history** (all-electric, district heating): no button.
- **Hybrid heat pump:** it works, but covers the gas part only. The explanation says so.
- **No station within 75 km** of the weather location: the button explains why there is no figure.
- **Less than one winter of history:** the figure is shown, without a comparison.
- **A jump in the gas counter** after a meter change is left out when the counter goes down, or up by more than
  250 m³ a day. A smaller jump up does bend the figure, as it does the m³ chart; "Grafiek nakijken..." repairs both.
- **A client Toon** reads its master's gas history, as Statistieken does now, and fetches the temperatures itself.

## Left out on purpose

**A forecast of this month's gas.** It sounds attractive, but was no better than what **Dit jaar** does now.
Over 41 winter months in the test house, predicted on the first day of the month:

| Method | Average error |
|---|---|
| Dit jaar (last year's month x this year's trend) | 15 % |
| Degree days, with average weather for that month | 15 % |
| Degree days, if the weather were known exactly | 10 % |

The unknown weather is the problem, not the method, and a 14-day forecast covers only half a month.

## Steps

1. **Calculation and server. Built, and running on the server.** `degday.c` (only the maths, no LVGL or network), host test
   `make test-degday`; `server/daytemp/daytemp.py`, test `make test-daytemp`. On the history of the test house the C
   code gives the same nine winters as a separate calculation in Python, and another station (Den Helder, Maastricht, Groningen instead
   of De Bilt) moves a winter by about 4 % at most. Still to do: try
   `degday_test <station file> <readings>` on the history of two or three other users who offer theirs.
2. **On the Toon. Built.** `daytemp.c`: nearest station, fetch, check, store; `make test-daytemp-toon` (also with
   ThreadSanitizer), and `net_broken.sh` asks for the files too.
3. **Statistieken.** The button, Deze winter and Winters, on Toon 1 and Toon 2. All reading and calculating on a
   worker thread; the Toon 1 has no FPU, so measure it there.
   The web version of Statistieken needs the temperatures through the Toon (an endpoint on port 10081).
4. **Manual**, and a line in the release notes that explains the figure.
5. **Later, if people use step 3:** "Wat heeft het geholpen?". The user marks a date ("nieuwe ketelinstelling")
   and gets the figure before and after it, but only with 8 weeks on both sides and always with the margin.

No new libraries or imports are needed, so the ABI check should stay as it is.

## Open questions

- Is **Per graaddag** clear enough as a button, or is **Weer-gecorrigeerd** better?
- October to April, or October to March? April has few degree days, but people do heat then.
- Does the button fit next to Verbruik and Euro on the Toon 1, or does it need a row of its own?
