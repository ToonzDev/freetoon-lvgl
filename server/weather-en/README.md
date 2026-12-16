# English weather report (FreeToon VM)

Buienradar publishes its weather report (weerbericht) in Dutch only. A Toon in English mode shows a
Google translation of it, made once per report on the FreeToon VM and served as a plain file:

    http://158.178.156.110/freetoon/weatherreport_en.json

The Toon (`weather.c`) uses it only when its `published` time equals the report it fetched from
Buienradar itself; otherwise, or when the VM cannot be reached, it shows the Dutch text. The forecast
screen then names both sources: "Source: www.buienradar.nl · Translated by Google".

## Install on the VM

```sh
sudo mkdir -p /opt/freetoon-weather-en /etc/freetoon
sudo cp weather_en.py /opt/freetoon-weather-en/
sudo cp freetoon-weather-en.service freetoon-weather-en.timer /etc/systemd/system/
echo 'YOUR-GOOGLE-API-KEY' | sudo tee /etc/freetoon/google_translate.key >/dev/null
sudo chmod 600 /etc/freetoon/google_translate.key
sudo systemctl daemon-reload
sudo systemctl enable --now freetoon-weather-en.timer
sudo systemctl start freetoon-weather-en.service; journalctl -u freetoon-weather-en -n 5
```

The key: Google Cloud project with the Cloud Translation API enabled; restrict the key to that API
and to the VM's IP address. The report changes a few times a day and is translated only then
(~2,200 characters per report, about 4 a day: ~300,000 a month; Google's free tier is 500,000).

Monthly limit: the characters sent are counted per calendar month (UTC) in
`/var/lib/freetoon-weather-en/usage.json`. Past 450,000 (`MONTHLY_LIMIT` in the script) it stops
translating until the next month and logs "monthly limit" once per report; the Toons show Dutch.
This month so far: `sudo cat /var/lib/freetoon-weather-en/usage.json`.

If the count gets close to the limit (fallback, not built): translate on the VM itself with
Argos Translate (open source, offline, nl->en model; the Oracle ARM VM has enough memory).
No key, no limit, no cost; slightly less polished than Google. Only `translate()` in
`weather_en.py` would change (and "translator" in the output; the Toon's attribution line says
"Translated by Google", see screen_forecast.c). Do not use a second Google account for another
free tier: the free tier is per billing account, and extra accounts to stretch it break Google
Cloud's terms.

Without a key the script logs "no key" and leaves the output alone; the Toons keep showing Dutch.
