# Meldingen van buiten (FreeToon)

FreeToon kan grote meldingen op het scherm tonen die van buiten komen: van Home Assistant, Homey, Node-RED, een script of MQTT.

Zet het aan via **Instellingen → Meldingen → "Meldingen van buiten toestaan"**. Daar staan ook je **sleutel** (token), de **stille uren** en een knop **Testmelding**.

## Hoe het eruitziet

Een melding vult het hele scherm: een gekleurde balk bovenaan, een icoon, een grote titel, de tekst, de afzender met de tijd, en een grote **OK**-knop. Elke melding komt ook in de **inbox** van de Toon.

| priority | balk | gedrag |
|---|---|---|
| `info` | blauw | alleen als het scherm aan is; anders alleen in de inbox |
| `normal` (standaard) | oranje | maakt het scherm wakker en sluit na `timeout` seconden (standaard 60). In de stille uren blijft een donker scherm donker. |
| `urgent` | rood, knipperend | maakt het scherm altijd wakker, ook in de stille uren; blijft staan tot je op OK tikt |

- **Meerdere meldingen** worden na elkaar getoond, met "+2 wachtend" rechtsboven. Een `urgent`-melding gaat voor.
- **Zelfde `id`:** een melding met hetzelfde `id` vervangt de vorige.
- **Limiet:** maximaal 10 meldingen per minuut.

## De melding (JSON)

```json
{
  "title": "Er staat iemand voor de deur",
  "text": "Voordeur - de pakketbezorger",
  "priority": "normal",
  "icon": "door",
  "timeout": 60,
  "sender": "Home Assistant",
  "id": "deurbel"
}
```

- **Verplicht:** `title` of `text`. De rest mag weg.
- **Regels:** `\n` in de tekst geeft een nieuwe regel.
- **Iconen:**
  - `bell` (standaard)
  - `door`
  - `warning`
  - `water`
  - `fire`
  - `bin`
  - `mail`
  - `power`
  - `ok`
  - `none` (geen icoon)
- **Weghalen:** `{"id":"deurbel","clear":true}` haalt de melding weer van het scherm.
- **Tekens:** accenten worden omgezet naar letters die het scherm kent (é → e); emoji vallen weg.

## Via HTTP

```
POST http://<ip-van-de-toon>:10081/api/notify
X-FreeToon-Token: <sleutel>
Content-Type: application/json

{"title":"Wasmachine klaar","priority":"info","icon":"ok"}
```

- **Sleutel meesturen:** de sleutel mag ook als `Authorization: Bearer <sleutel>` of als `"token"` in de JSON.
- **Alleen het eigen netwerk:** de Toon neemt alleen meldingen aan van adressen in je eigen netwerk (192.168.x.x, 10.x.x.x, 172.16–31.x.x).

**curl:**
```
curl -X POST http://192.168.1.50:10081/api/notify \
  -H "X-FreeToon-Token: 0123abcd..." \
  -d '{"title":"Test","text":"Hallo vanaf de laptop"}'
```

**Antwoorden:**

| code | betekenis |
|---|---|
| 200 | ok |
| 400 | titel of tekst ontbreekt |
| 401 | sleutel ontbreekt of is fout |
| 403 | meldingen staan uit, of het adres is niet uit je eigen netwerk |
| 429 | te veel meldingen in een minuut |

**Home Assistant** (`configuration.yaml`):
```yaml
rest_command:
  toon_melding:
    url: "http://192.168.1.50:10081/api/notify"
    method: POST
    headers:
      X-FreeToon-Token: !secret toon_token
    content_type: "application/json"
    payload: >-
      {{ {"title": title, "text": text | default(""), "priority": priority | default("normal"),
          "icon": icon | default("bell"), "sender": "Home Assistant"} | tojson }}
```

In een automatisering:
```yaml
action: rest_command.toon_melding
data:
  title: "Er staat iemand voor de deur"
  text: "Voordeur"
  icon: door
```

**Homey:** gebruik een HTTP-kaart in een flow (bijvoorbeeld uit de app "HTTP request flow cards"). Kies POST naar de URL hierboven, met de header `X-FreeToon-Token` en de JSON als body.

## Deurbel met camerabeeld

Met dezelfde sleutel kun je ook de deurbelpopup openen, met het beeld van je camera, zonder Home Assistant:

```
POST http://<ip-van-de-toon>:10081/api/doorbell
X-FreeToon-Token: <sleutel>
```

- Zet eerst de **camera-URL** in **Instellingen → Home Assistant → Deurbel → Camera-URL**: een MJPEG-stream (`.../stream.mjpeg`) of een adres dat steeds een nieuwe JPEG geeft (bijvoorbeeld `http://<camera>/current.cgi`). Een gebruikersnaam en wachtwoord kunnen in het adres: `http://gebruiker:wachtwoord@<camera>/current.cgi`. Dat werkt ook met https (ook met een eigen, niet-ondertekend certificaat) en met Basic- en Digest-login, zoals bij Dafang Hacks: `https://gebruiker:wachtwoord@<camera>/cgi-bin/currentpic.cgi`. Staat er een @, : of / in het wachtwoord, schrijf die dan als %40, %3A of %2F.
- De popup ververst het beeld ongeveer elke seconde en sluit na het aantal seconden uit dezelfde instellingen.
- Met Home Assistant werkt het ook nog zoals voorheen: de popup opent zodra de trigger-entiteit "aan" gaat.

## Sonos laten spreken (Audiobericht)

Met dezelfde sleutel kun je een Sonos-speaker een tekst laten voorlezen, bijvoorbeeld "De was is klaar" vanuit Home Assistant. Het bericht klinkt over de muziek heen; daarna gaat de muziek gewoon verder.

```
POST http://<ip-van-de-toon>:10081/api/sonos/say
X-FreeToon-Token: <sleutel>
Content-Type: application/json

{"text": "De was is klaar", "room": "Keuken", "volume": 40}
```

- **text** (verplicht): wat de speaker zegt, hoogstens 200 tekens. In het Nederlands, of in het Engels als FreeToon op Engels staat.
- **room**: de ruimte zoals in de Sonos-app (`"Keuken"`), of `"all"` voor alle ruimtes. Zonder `room` is het de ruimte die in de Sonos-app van FreeToon gekozen is.
- **volume**: 1 tot 100, alleen voor dit bericht. Zonder `volume` gebruikt de speaker zijn eigen volume.
- **Antwoord:** `{"ok":true,"rooms":"Keuken"}`. Bestaat de ruimte niet, dan staan in de foutmelding de ruimtes die er wel zijn.
- **Nodig:** de Sonos-app uit de Marketplace (FreeToon vindt de speakers via de speaker die daar gekozen is) en S2-speakers. De spraak komt van Google Translate; de speaker haalt die zelf op, dus hij moet internet hebben.
- Hoogstens 10 berichten per minuut.
- Op de Toon zelf: de knop **Bericht** op het Sonos-scherm.
- Via Telegram: `/zeg De was is klaar` (zie hieronder).

**Home Assistant:**

```yaml
rest_command:
  toon_zeg:
    url: http://<ip-van-de-toon>:10081/api/sonos/say
    method: POST
    headers:
      X-FreeToon-Token: <sleutel>
    content_type: application/json
    payload: '{"text": "{{ tekst }}", "room": "{{ ruimte | default(\'Keuken\') }}"}'
```

Daarna in een automatisering: actie `rest_command.toon_zeg` met `tekst: De was is klaar`.

## Via Telegram

Heb je de FreeToon Telegram-bot ingesteld (Instellingen → Telegram)? Dan kan elke goedgekeurde chat een melding sturen:

```
/melding Pizza is er!
/melding_urgent Waterlekkage!
De meterkast staat onder water
/melding info Wasmachine klaar
```

- **Titel en tekst:** de eerste regel is de titel, de volgende regels zijn de tekst.
- **Prioriteit:** zet `info`, `normal` of `urgent` (of `dringend`) direct na het commando, of als `/melding_urgent`.
- **Afzender:** de melding toont "Telegram: <naam>" als afzender.
- **Engels:** `/notify` werkt ook.
- **Antwoord:** de bot meldt of het gelukt is. Staan de meldingen uit, of zijn het er te veel in een minuut, dan zegt de bot dat.

Een Sonos-speaker iets laten voorlezen:

```
/zeg Het eten is klaar
/zeg_alle Iedereen naar beneden
/zeg_Keuken De was is klaar
/zeg_Woonkamer_boven Bedtijd
/zeg_Keuken 30% Zachtjes: de baby slaapt
```

- **Kamer:** zonder kamer is het de kamer die in de Sonos-app van FreeToon gekozen is; `_alle` is alle kamers; `_Keuken` is die kamer (een `_` voor een spatie in de naam). Bestaat de kamer niet, dan noemt de bot de kamers die er wel zijn.
- **Engels:** `/say`, `/say_all`.
- **Volume:** een eerste woord als `30%` (1 tot 100) is het volume voor dit bericht; zonder gebruikt de speaker zijn eigen volume.
- Verder als `/api/sonos/say` hierboven: hoogstens 200 tekens en 10 berichten per minuut. De meldingen hoeven hiervoor niet aan te staan.

## Via MQTT

FreeToon gebruikt de broker uit `/mnt/data/mqtt.cfg`, dezelfde als de Home Assistant-koppeling over MQTT. Stuur de JSON naar het topic:

```
freetoon/toon/notify
```

Hier is geen sleutel nodig: de broker regelt de toegang. "Meldingen van buiten toestaan" moet wel aan staan.

Home Assistant:
```yaml
action: mqtt.publish
data:
  topic: freetoon/toon/notify
  payload: '{"title":"Waterlekkage!","text":"Meterkast","priority":"urgent","icon":"water"}'
```
