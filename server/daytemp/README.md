# Daily temperatures (FreeToon VM)

The average outdoor temperature of every day, for each KNMI station, as plain files. A Toon uses them to
correct gas use for the weather ([docs/DEGREE-DAYS-PLAN.md](../../docs/DEGREE-DAYS-PLAN.md)):

    http://158.178.156.110/freetoon/daytemp/stations.txt
    http://158.178.156.110/freetoon/daytemp/260.txt

`daytemp.py` runs once a day. A station it has no file for gets its history (ten years) once; after that it
asks KNMI for the last 14 days only, one request for all stations together. The files are its only memory. A
failed or strange answer from KNMI changes nothing, and the next day it catches up.

## The files

`stations.txt`: the stations a Toon can choose from, as number, latitude, longitude, name:

```
daytemp-stations 1 33
215 52.141 4.437 Voorschoten
...
end
```

A station is in the list when its newest day is at most 10 days behind and its last two years are 95 % complete.
So a station that stops or moves drops out, and a new one comes in after two years. Files of stations that are
not in the list stay where they are.

`<station>.txt`: station, first day, number of days, then one value per day in 0.1 °C, `-` when KNMI has none:

```
daytemp 1 260 20160101 4012
41 54 69 57 68 ...
end
```

A day runs from 0 to 24 h UTC. The newest day is about two days ago. At most 4018 days, about 14 KB. The Toon's
reader is `dd_parse_temps()` in `lvgl_ui_recovered/src/degday.c`; it refuses a file that is not whole.

## Install on the VM

```sh
sudo mkdir -p /opt/freetoon-daytemp
sudo cp daytemp.py /opt/freetoon-daytemp/
sudo cp freetoon-daytemp.service freetoon-daytemp.timer /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl start freetoon-daytemp.service      # the first run takes under a minute
journalctl -u freetoon-daytemp -n 5
sudo systemctl enable --now freetoon-daytemp.timer
```

To try it without touching the website: `python3 daytemp.py /some/directory`. The test needs no network:
`python3 test_daytemp.py`, or `make test-daytemp` in `lvgl_ui_recovered/src`.

## The source

KNMI, daily observations (`TG`), licence CC BY 4.0: the Toon names KNMI on the screen.

KNMI writes that this way of fetching data [will stop](https://www.knmi.nl/kennis-en-datacentrum/achtergrond/data-ophalen-vanuit-een-script)
and refers to the KNMI Data Platform, which needs a (free) key. By then the history is in the files. Only
`fetch()` and `parse_knmi()` have to change, with the key on the VM, as in `server/weather-en`. The Toons do not
notice.
